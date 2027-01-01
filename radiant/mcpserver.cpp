/*
   MCP bridge: in-editor half of the NetRadiant MCP support.

   A QTcpServer on 127.0.0.1 (ephemeral port, per-launch token in a discovery
   file under the settings path) serves the native netradiant-mcp shim,
   which translates MCP stdio traffic to the private newline-JSON protocol
   documented in studies/mcp_support_study.md (§4.4). All bridge code runs
   on the GUI thread; handlers reply synchronously except explicitly
   deferred developer test tools.

   Normal mode (MCP/developer off, the shipped product path) never involves
   Python. Developer mode additionally accepts the tools/mcp/dev/ Python
   harness and exposes the _bridge_ and _test_ debugging tools.
*/

#include "mcpserver.h"

#include "debugging/debugging.h"

#include <QtCore>
#include <QtNetwork>
#include <QCheckBox>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <set>

#include "ieclass.h"
#include "ientity.h"
#include "iselection.h"
#include "ishaders.h"
#include "iscenegraph.h"
#include "iundo.h"
#include "plugin.h"
#include "stream/memstream.h"
#include "watchbsp.h"
#include <QBuffer>
#include <QImage>
#include "preferencesystem.h"
#include "string/string.h"
#include "stringio.h"
#include "eclasslib.h"
#include "generic/callback.h"
#include "math/aabb.h"
#include "scenelib.h"
#include "signal/isignal.h"

#include "../tools/mcp/mcp_tool_names.h"

#include "brush.h"
#include "brushmanip.h"
#include "brushnode.h"
#include "build.h"
#include "camwindow.h"
#include "commands.h"
#include "console.h"
#include "csg.h"
#include "entity.h"
#include "feedback.h"
#include "texturelib.h"
#include "grid.h"
#include "mainframe.h"
#include "map.h"
#include "patch.h"
#include "patchmanip.h"
#if defined(__has_include) && __has_include("trisoup.h")
#define MCP_HAS_TRISOUP 1
#include "trisoup.h"
#else
#define MCP_HAS_TRISOUP 0
#endif
#include "preferences.h"
#include "select.h"
#include "tools.h"
#include "math/quaternion.h"

// Defined in brushmanip.cpp / csg.cpp without header declarations.
void Brush_ConstructCuboid( class Brush& brush, const AABB& bounds, const char* shader, const class TextureProjection& projection );
void CSG_Subtract();
void CSG_Merge();
void CSG_Intersect();

namespace {

// Off by default for end users; enable in Preferences -> MCP.
bool g_mcpEnable = false;
bool g_mcpDeveloper = false;

constexpr std::size_t kMaxFrameBytes = 16 * 1024 * 1024;
constexpr std::size_t kMaxLogCaptureBytes = 64 * 1024;
constexpr int kMaxConnections = 4;

QString compactJson( const QJsonObject& obj ){
	return QString::fromUtf8( QJsonDocument( obj ).toJson( QJsonDocument::Compact ) );
}

QJsonObject errReply( const char* code, const QString& message, const QString& hint = {} ){
	QJsonObject err;
	err["code"] = code;
	err["message"] = message;
	if ( !hint.isEmpty() ){
		err["hint"] = hint;
	}
	QJsonObject reply;
	reply["ok"] = false;
	reply["error"] = err;
	return reply;
}

QJsonObject okReply( QJsonObject data, const QString& text = {} ){
	QJsonObject reply;
	reply["ok"] = true;
	reply["data"] = std::move( data );
	if ( !text.isEmpty() ){
		reply["text"] = text;
	}
	return reply;
}

QJsonArray vec3Json( const Vector3& v ){
	return { v[0], v[1], v[2] };
}

QJsonObject boundsJson( const AABB& aabb ){
	QJsonObject obj;
	obj["mins"] = vec3Json( Vector3( aabb.origin[0] - aabb.extents[0], aabb.origin[1] - aabb.extents[1], aabb.origin[2] - aabb.extents[2] ) );
	obj["maxs"] = vec3Json( Vector3( aabb.origin[0] + aabb.extents[0], aabb.origin[1] + aabb.extents[1], aabb.origin[2] + aabb.extents[2] ) );
	return obj;
}

bool finiteNumber( double value ){
	return value == value && value != std::numeric_limits<double>::infinity() && value != -std::numeric_limits<double>::infinity();
}

struct LogLine {
	qint64 seq = 0;
	QString level;
	QString text;
};

class Bridge;

struct CallCtx {
	Bridge* bridge = nullptr;
	QTcpSocket* socket = nullptr;
	int requestId = -1;
	QString callToken;
	bool cancelled = false;
	void progress( int current, int total, const QString& message );
};

// ---------------------------------------------------------------------------
// Log capture: Sys_Print observer -> ring buffer + per-call delta.
// ---------------------------------------------------------------------------

class LogCapture {
public:
	void attach(){
		if ( m_observerId < 0 ){
			m_observerId = Sys_AddPrintObserver( &LogCapture::onSysPrintStatic );
		}
	}
	void detach(){
		if ( m_observerId >= 0 ){
			Sys_RemovePrintObserver( m_observerId );
			m_observerId = -1;
		}
	}

	static LogCapture*& instanceRef(){
		static LogCapture* instance = nullptr;
		return instance;
	}

	void beginCapture(){
		m_capturing = true;
		m_capInfo.clear();
		m_capWarn.clear();
		m_capError.clear();
	}
	QJsonObject endCapture(){
		flushPartials( true );
		m_capturing = false;
		QJsonObject log;
		log["info"] = m_capInfo.left( static_cast<int>( kMaxLogCaptureBytes ) );
		log["warn"] = m_capWarn.left( static_cast<int>( kMaxLogCaptureBytes ) );
		log["error"] = m_capError.left( static_cast<int>( kMaxLogCaptureBytes ) );
		return log;
	}

	void setRingCap( std::size_t lines ){
		m_ringCap = lines;
		while ( m_ring.size() > m_ringCap ){
			m_ring.pop_front();
		}
	}
	std::size_t ringCap() const { return m_ringCap; }
	std::size_t ringSize() const { return m_ring.size(); }
	qint64 latestSeq() const { return m_nextSeq - 1; }

	QJsonArray tail( int lines, qint64 sinceSeq ) const {
		QJsonArray out;
		int taken = 0;
		for ( auto it = m_ring.rbegin(); it != m_ring.rend() && taken < lines; ++it, ++taken ){
			if ( sinceSeq > 0 && it->seq <= sinceSeq ){
				break;
			}
		}
		// Collect in forward order.
		QVector<const LogLine*> picked;
		for ( const LogLine& line : m_ring ){
			if ( sinceSeq > 0 && line.seq <= sinceSeq ){
				continue;
			}
			picked.push_back( &line );
		}
		if ( static_cast<int>( picked.size() ) > lines ){
			picked.erase( picked.begin(), picked.end() - lines );
		}
		for ( const LogLine* line : picked ){
			QJsonObject obj;
			obj["seq"] = static_cast<double>( line->seq );
			obj["level"] = line->level;
			obj["text"] = line->text;
			out.append( obj );
		}
		return out;
	}

private:
	static void onSysPrintStatic( int level, const char* buf, std::size_t length ){
		if ( LogCapture* self = instanceRef() ){
			self->onSysPrint( level, buf, length );
		}
	}

	const char* levelName( int level ) const {
		switch ( level ){
		case SYS_WRN: return "warn";
		case SYS_ERR: return "error";
		default: return "info";
		}
	}

	QString& captureString( int level ){
		switch ( level ){
		case SYS_WRN: return m_capWarn;
		case SYS_ERR: return m_capError;
		default: return m_capInfo;
		}
	}

	QString& partial( int level ){
		switch ( level ){
		case SYS_WRN: return m_partialWarn;
		case SYS_ERR: return m_partialError;
		default: return m_partialInfo;
		}
	}

	void onSysPrint( int level, const char* buf, std::size_t length ){
		// Never call Sys_Print (or anything that might) from here.
		QString chunk = QString::fromUtf8( buf, static_cast<int>( length ) );
		QString& pending = partial( level );
		pending += chunk;
		int nl;
		while ( ( nl = pending.indexOf( '\n' ) ) >= 0 ){
			const QString line = pending.left( nl );
			pending.remove( 0, nl + 1 );
			appendLine( level, line );
		}
	}

	void flushPartials( bool toCapture ){
		for ( int level : { SYS_STD, SYS_WRN, SYS_ERR } ){
			QString& pending = partial( level );
			if ( !pending.isEmpty() ){
				appendLine( level, pending, toCapture );
				pending.clear();
			}
		}
	}

	void appendLine( int level, const QString& line, bool forceCapture = false ){
		LogLine entry;
		entry.seq = m_nextSeq++;
		entry.level = levelName( level );
		entry.text = line;
		m_ring.push_back( entry );
		while ( m_ring.size() > m_ringCap ){
			m_ring.pop_front();
		}
		if ( m_capturing || forceCapture ){
			QString& cap = captureString( level );
			if ( cap.size() < static_cast<int>( kMaxLogCaptureBytes ) ){
				cap += line + '\n';
			}
		}
	}

	int m_observerId = -1;
	std::deque<LogLine> m_ring;
	std::size_t m_ringCap = 2000;
	qint64 m_nextSeq = 1;
	bool m_capturing = false;
	QString m_capInfo, m_capWarn, m_capError;
	QString m_partialInfo, m_partialWarn, m_partialError;
};

// Runs fn() inside a single undo scope named "mcp: <tool>". The QByteArray
// keeps the command string alive for the scope's duration (finish() copies
// it, but the const char* must stay valid until then).
template<typename F>
auto withUndo( const char* toolName, F&& fn ) -> decltype( fn() ){
	const QByteArray command = QByteArray( "mcp: " ) + toolName;
	UndoableCommand undo( command.constData() );
	return fn();
}

bool vec3FromJson( const QJsonValue& value, Vector3& out ){
	const QJsonArray arr = value.toArray();
	if ( arr.size() != 3 ){
		return false;
	}
	for ( int i = 0; i < 3; ++i ){
		if ( !arr[i].isDouble() || !finiteNumber( arr[i].toDouble() ) ){
			return false;
		}
		out[i] = static_cast<float>( arr[i].toDouble() );
	}
	return true;
}

// Shader-name collection for toolSearchShaders. A free function +
// makeCallbackF is used on purpose: binding a local functor through
// makeCallback crashed in this Callback implementation.
QVector<QString>* g_shaderSink = nullptr;
QString g_shaderFilter;

void collectShaderName( const char* name ){
	if ( g_shaderSink != nullptr &&
	     ( g_shaderFilter.isEmpty() || QString( name ).contains( g_shaderFilter, Qt::CaseInsensitive ) ) ){
		g_shaderSink->push_back( name );
	}
}

// ---------------------------------------------------------------------------
// Bridge
// ---------------------------------------------------------------------------

struct HandleEntry {
	scene::Path path;
	scene::Instance* instance = nullptr;
	quint64 generation = 0;
};

struct DeferredReply {
	QTimer* timer = nullptr;
	std::function<QJsonObject()> build;
};

class Bridge : public QObject {
public:
	explicit Bridge( QObject* parent = nullptr ) : QObject( parent ){
		LogCapture::instanceRef() = &m_log;
		m_log.attach();
		registerHandlers();
	}

	~Bridge() override {
		m_log.detach();
		LogCapture::instanceRef() = nullptr;
		stop();
	}

	// --- lifecycle ---------------------------------------------------------

	void startDeferred(){
		QTimer::singleShot( 0, this, [this](){ start(); } );
	}

	void start(){
		if ( m_server != nullptr || !g_mcpEnable ){
			return;
		}
		m_server = new QTcpServer( this );
		connect( m_server, &QTcpServer::newConnection, this, [this](){ onNewConnection(); } );
		if ( !m_server->listen( QHostAddress::LocalHost, 0 ) ){
			globalWarningStream() << "MCP bridge: failed to listen on 127.0.0.1 (" << m_server->errorString().toLatin1().constData() << ")\n";
			delete m_server;
			m_server = nullptr;
			return;
		}
		m_token = makeToken();
		writeDiscoveryFile();
		globalOutputStream() << "MCP bridge listening on 127.0.0.1:" << m_server->serverPort() << " (pid " << static_cast<int>( QCoreApplication::applicationPid() ) << ")\n";
	}

	void stop(){
		if ( m_build.process != nullptr ){
			m_build.process->kill();
			m_build.process = nullptr;
		}
		if ( m_build.logFile != nullptr ){
			m_build.logFile->close();
			delete m_build.logFile;
			m_build.logFile = nullptr;
		}
		m_build.waiters.clear();
		for ( QTcpSocket* sock : m_sockets ){
			sock->close();
			sock->deleteLater();
		}
		m_sockets.clear();
		m_buffers.clear();
		m_helloed.clear();
		if ( m_server ){
			m_server->close();
			delete m_server;
			m_server = nullptr;
		}
		for ( auto it = m_deferred.begin(); it != m_deferred.end(); ++it ){
			if ( it.value().timer ){
				it.value().timer->stop();
				it.value().timer->deleteLater();
			}
		}
		m_deferred.clear();
		removeDiscoveryFile();
	}

	bool developerMode() const { return g_mcpDeveloper; }
	LogCapture& logCapture(){ return m_log; }

	void progressEvent( QTcpSocket* sock, const QString& callToken, int current, int total, const QString& message ){
		QJsonObject params;
		params["type"] = "progress";
		params["call"] = callToken;
		params["current"] = current;
		params["total"] = total;
		params["message"] = message;
		sendFrame( sock, QJsonObject{
			{ "jsonrpc", "2.0" }, { "method", "event" }, { "params", params },
		} );
	}

	QStringList supportedToolNames() const {
		QStringList names;
		for ( const auto& [name, handler] : m_handlers ){
			(void)handler;
			if ( isDeveloperTool( name ) && !developerMode() ){
				continue;
			}
			names << name;
		}
		return names;
	}

	// --- handles -----------------------------------------------------------

	QString registerHandle( scene::Instance& instance ){
		const QString handle = QStringLiteral( "h%1" ).arg( m_nextHandle++ );
		HandleEntry entry;
		entry.path = instance.path();
		entry.instance = &instance;
		entry.generation = m_generation;
		m_handles[handle] = entry;
		return handle;
	}

	scene::Instance* resolveHandle( const QString& handle, QString& error ){
		auto it = m_handles.find( handle );
		if ( it == m_handles.end() ){
			error = QStringLiteral( "unknown handle: %1" ).arg( handle );
			return nullptr;
		}
		if ( it.value().generation != m_generation ){
			error = QStringLiteral( "stale handle: %1" ).arg( handle );
			return nullptr;
		}
		scene::Instance* found = GlobalSceneGraph().find( it.value().path );
		if ( found != it.value().instance ){
			error = QStringLiteral( "stale handle: %1" ).arg( handle );
			return nullptr;
		}
		return found;
	}

	quint64 generation() const { return m_generation; }
	void bumpGeneration(){
		++m_generation;
		m_handles.clear();
	}

	// --- descriptors -------------------------------------------------------

	QString instanceKind( scene::Instance& instance ){
#if MCP_HAS_TRISOUP
		if ( InstanceTypeCast<TriSoupInstance>::cast( instance ) != nullptr ){
			return "trisoup";
		}
#endif
		if ( Instance_getBrush( instance ) != nullptr ){
			return "brush";
		}
		if ( Instance_getPatch( instance ) != nullptr ){
			return "patch";
		}
		if ( Node_getEntity( instance.path().top() ) != nullptr ){
			return "entity";
		}
		return "other";
	}

	QString brushShader( Brush& brush ){
		class FirstFaceShader : public BrushVisitor {
		public:
			mutable QString shader;
			void visit( Face& face ) const override {
				if ( shader.isEmpty() ){
					shader = face.getShader().getShader();
				}
			}
		} visitor;
		brush.forEachFace( visitor );
		return visitor.shader;
	}

	QJsonObject describeInstance( scene::Instance& instance ){
		QJsonObject desc;
		desc["handle"] = registerHandle( instance );
		const QString kind = instanceKind( instance );
		desc["kind"] = kind;

		if ( kind == QLatin1String( "entity" ) ){
			if ( Entity* entity = Node_getEntity( instance.path().top() ) ){
				desc["classname"] = entity->getClassName();
				desc["child_count"] = childInstanceCount( instance );
			}
		} else if ( kind == QLatin1String( "brush" ) ){
			if ( BrushInstance* brushInstance = Instance_getBrush( instance ) ){
				const QString shader = brushShader( brushInstance->getBrush() );
				if ( !shader.isEmpty() ){
					desc["shader"] = shader;
				}
			}
		} else if ( kind == QLatin1String( "patch" ) ){
			if ( PatchInstance* patchInstance = Instance_getPatch( instance ) ){
				desc["shader"] = patchInstance->getPatch().GetShader();
			}
		}

		const AABB& aabb = instance.worldAABB();
		if ( aabb_valid( aabb ) ){
			desc["bounds"] = boundsJson( aabb );
		}
		return desc;
	}

	int childInstanceCount( scene::Instance& instance ){
		class Counter : public scene::Graph::Walker {
		public:
			mutable int count = 0;
			mutable std::size_t targetSize = 0;
			bool pre( const scene::Path& path, scene::Instance& ) const override {
				if ( path.size() == targetSize ){
					++count;
				}
				return true;
			}
		} walker;
		walker.targetSize = instance.path().size() + 1;
		GlobalSceneGraph().traverse_subgraph( walker, instance.path() );
		return walker.count;
	}

	QJsonArray childDescriptors( scene::Instance& instance, int limit ){
		class Collector : public scene::Graph::Walker {
		public:
			Bridge* bridge = nullptr;
			mutable QJsonArray out;
			mutable std::size_t targetSize = 0;
			mutable int limit = 0;
			bool pre( const scene::Path& path, scene::Instance& inst ) const override {
				if ( path.size() == targetSize && out.size() < limit ){
					out.append( bridge->describeInstance( inst ) );
				}
				return true;
			}
		} walker;
		walker.bridge = this;
		walker.targetSize = instance.path().size() + 1;
		walker.limit = limit;
		GlobalSceneGraph().traverse_subgraph( walker, instance.path() );
		return walker.out;
	}

	// --- Phase 2 helpers -----------------------------------------------------

	scene::Instance* findWorldspawnInstance(){
		scene::Node* node = Map_GetWorldspawn( g_map );
		if ( node == nullptr ){
			return nullptr;
		}
		class Finder : public scene::Graph::Walker {
		public:
			scene::Node* wanted = nullptr;
			mutable scene::Instance* found = nullptr;
			bool pre( const scene::Path& path, scene::Instance& instance ) const override {
				if ( &path.top().get() == wanted ){
					found = &instance;
					return false;
				}
				return true;
			}
		} finder;
		finder.wanted = node;
		GlobalSceneGraph().traverse( finder );
		return finder.found;
	}

	scene::Instance* resolvePathIndices( const QJsonArray& indices, QString& error ){
		scene::Path path;
		path.push( makeReference( GlobalSceneGraph().root() ) );
		scene::Node* current = &GlobalSceneGraph().root();
		for ( const QJsonValue& indexValue : indices ){
			if ( !indexValue.isDouble() || indexValue.toInt() < 0 ){
				error = "path indices must be non-negative integers";
				return nullptr;
			}
			scene::Traversable* traversable = Node_getTraversable( *current );
			if ( traversable == nullptr ){
				error = "path descends into a node without children";
				return nullptr;
			}
			class ChildCollector : public scene::Traversable::Walker {
			public:
				mutable QVector<scene::Node*> nodes;
				bool pre( scene::Node& node ) const override {
					nodes.push_back( &node );
					return true;
				}
			} collector;
			traversable->traverse( collector );
			const int index = indexValue.toInt();
			if ( index >= collector.nodes.size() ){
				error = QStringLiteral( "path index %1 out of range (%2 children)" ).arg( index ).arg( collector.nodes.size() );
				return nullptr;
			}
			current = collector.nodes[index];
			path.push( makeReference( *current ) );
		}
		scene::Instance* instance = GlobalSceneGraph().find( path );
		if ( instance == nullptr ){
			error = "path does not resolve to an instance";
		}
		return instance;
	}

	// Resolves {handle} or {path} from args. On failure returns nullptr and
	// sets errorReplyOut to a ready-to-return error reply.
	scene::Instance* resolveTarget( const QJsonObject& args, QJsonObject& errorReplyOut ){
		const QString handle = args["handle"].toString();
		if ( !handle.isEmpty() ){
			QString error;
			scene::Instance* instance = resolveHandle( handle, error );
			if ( instance == nullptr ){
				errorReplyOut = errReply( "stale_handle", error, "call get_selected or query_scene to refresh handles" );
			}
			return instance;
		}
		if ( args["path"].isArray() ){
			QString error;
			scene::Instance* instance = resolvePathIndices( args["path"].toArray(), error );
			if ( instance == nullptr ){
				errorReplyOut = errReply( "not_found", error );
			}
			return instance;
		}
		errorReplyOut = errReply( "invalid_args", "handle or path is required" );
		return nullptr;
	}

	bool shaderKnown( const QString& name ){
		if ( name.isEmpty() ){
			return false;
		}
		// Membership in the shader definition list (real .shader definitions
		// plus loose textures picked up by the scan). getShaderForName
		// alone cannot validate: it manufactures a default shader for any
		// requested name, bogus or not.
		QVector<QString> all;
		g_shaderSink = &all;
		g_shaderFilter.clear();
		GlobalShaderSystem().foreachShaderName( makeCallbackF( &collectShaderName ) );
		g_shaderSink = nullptr;
		for ( const QString& candidate : all ){
			if ( candidate.compare( name, Qt::CaseInsensitive ) == 0 ){
				return true;
			}
		}
		return false;
	}

	// Validates an optional parent handle: empty -> worldspawn (may be
	// nullptr on an empty map), otherwise resolves and requires an entity.
	scene::Instance* resolveParent( const QJsonObject& args, QJsonObject& errorReplyOut ){
		const QString handle = args["parent"].toString();
		if ( handle.isEmpty() ){
			return findWorldspawnInstance();
		}
		QString error;
		scene::Instance* instance = resolveHandle( handle, error );
		if ( instance == nullptr ){
			errorReplyOut = errReply( "stale_handle", error, "call get_worldspawn or query_scene to refresh handles" );
			return nullptr;
		}
		if ( Node_getEntity( instance->path().top() ) == nullptr ){
			errorReplyOut = errReply( "precondition", "parent handle does not refer to an entity" );
			return nullptr;
		}
		return instance;
	}

	static QJsonObject texdefJson( const TextureProjection& projection ){
		texdef_t texdef;
		ShiftScaleRotate_fromFace( texdef, projection );
		QJsonObject obj;
		obj["shift"] = QJsonArray{ texdef.shift[0], texdef.shift[1] };
		obj["scale"] = QJsonArray{ texdef.scale[0], texdef.scale[1] };
		obj["rotate"] = texdef.rotate;
		return obj;
	}

private:
	using Handler = std::function<QJsonObject( const QJsonObject& args, CallCtx& ctx )>;

	QTcpServer* m_server = nullptr;
	QString m_token;
	QString m_discoveryPath;
	QSet<QTcpSocket*> m_sockets;
	QMap<QTcpSocket*, QByteArray> m_buffers;
	QMap<QTcpSocket*, bool> m_helloed;
	QMap<int, CallCtx> m_calls; // by bridge request id (global ids unique enough for cancel bookkeeping)
	QMap<int, DeferredReply> m_deferred;
	LogCapture m_log;
	std::deque<QString> m_trace;
	QMap<QString, HandleEntry> m_handles;
	int m_nextHandle = 1;
	quint64 m_generation = 1;
	std::map<QString, Handler> m_handlers;
	QJsonObject m_emptyImgs;

	static bool isDeveloperTool( const QString& name ){
		return name.startsWith( QLatin1String( "_" ) );
	}

	QString makeToken(){
		quint64 a = QRandomGenerator::system()->generate64();
		quint64 b = QRandomGenerator::system()->generate64();
		return QStringLiteral( "%1%2" ).arg( a, 16, 16, QLatin1Char( '0' ) ).arg( b, 16, 16, QLatin1Char( '0' ) );
	}

	void writeDiscoveryFile(){
		const QString dirPath = QString( SettingsPath_get() ) + "mcp/";
		QDir().mkpath( dirPath );
		m_discoveryPath = dirPath + QStringLiteral( "bridge-%1.json" ).arg( QCoreApplication::applicationPid() );
		QJsonObject obj;
		obj["protocol"] = 1;
		obj["port"] = m_server->serverPort();
		obj["token"] = m_token;
		obj["pid"] = static_cast<int>( QCoreApplication::applicationPid() );
		obj["started"] = QDateTime::currentDateTimeUtc().toString( Qt::ISODateWithMs );
		obj["map"] = Map_Name( g_map );
		obj["version"] = RADIANT_VERSION;
		obj["settings_path"] = SettingsPath_get();
		QFile file( m_discoveryPath );
		if ( file.open( QIODevice::WriteOnly | QIODevice::Truncate ) ){
			file.write( QJsonDocument( obj ).toJson( QJsonDocument::Compact ) );
		}
	}

	void removeDiscoveryFile(){
		if ( !m_discoveryPath.isEmpty() ){
			QFile::remove( m_discoveryPath );
			m_discoveryPath.clear();
		}
	}

	void onNewConnection(){
		while ( m_server->hasPendingConnections() ){
			QTcpSocket* sock = m_server->nextPendingConnection();
			if ( m_sockets.size() >= kMaxConnections ){
				sock->close();
				sock->deleteLater();
				continue;
			}
			m_sockets.insert( sock );
			m_buffers[sock] = {};
			m_helloed[sock] = false;
			connect( sock, &QTcpSocket::readyRead, this, [this, sock](){ onReadyRead( sock ); } );
			connect( sock, &QTcpSocket::disconnected, this, [this, sock](){ onDisconnected( sock ); } );
			QTimer::singleShot( 2000, this, [this, sock](){
				if ( m_sockets.contains( sock ) && !m_helloed.value( sock, false ) ){
					sock->close();
				}
			} );
		}
	}

	void onDisconnected( QTcpSocket* sock ){
		m_sockets.remove( sock );
		m_buffers.remove( sock );
		m_helloed.remove( sock );
		sock->deleteLater();
	}

	void onReadyRead( QTcpSocket* sock ){
		m_buffers[sock] += sock->readAll();
		while ( true ){
			const int nl = m_buffers[sock].indexOf( '\n' );
			if ( nl < 0 ){
				break;
			}
			const QByteArray line = m_buffers[sock].left( nl );
			m_buffers[sock].remove( 0, nl + 1 );
			if ( !line.trimmed().isEmpty() ){
				handleLine( sock, QString::fromUtf8( line ) );
			}
		}
		if ( m_buffers[sock].size() > static_cast<int>( kMaxFrameBytes ) ){
			sock->close();
		}
	}

	void traceFrame( const QString& frame ){
		if ( !developerMode() ){
			return;
		}
		m_trace.push_back( frame.left( 512 ) );
		while ( m_trace.size() > 500 ){
			m_trace.pop_front();
		}
	}

	void sendFrame( QTcpSocket* sock, const QJsonObject& obj ){
		if ( sock == nullptr || sock->state() != QAbstractSocket::ConnectedState ){
			return;
		}
		const QString frame = compactJson( obj );
		traceFrame( "-> " + frame );
		sock->write( frame.toUtf8() + '\n' );
	}

	void handleLine( QTcpSocket* sock, const QString& line ){
		traceFrame( "<- " + line );
		QJsonParseError parseError;
		const QJsonDocument doc = QJsonDocument::fromJson( line.toUtf8(), &parseError );
		if ( parseError.error != QJsonParseError::NoError || !doc.isObject() ){
			sendFrame( sock, QJsonObject{
				{ "jsonrpc", "2.0" }, { "id", QJsonValue::Null },
				{ "error", QJsonObject{{ "code", -32700 }, { "message", "parse error" }} },
			} );
			return;
		}
		const QJsonObject obj = doc.object();
		const int id = obj["id"].toInt( -1 );
		const QString method = obj["method"].toString();
		const QJsonObject params = obj["params"].toObject();

		if ( method == QLatin1String( "hello" ) ){
			handleHello( sock, id, params );
			return;
		}
		if ( !m_helloed.value( sock, false ) ){
			sock->close();
			return;
		}
		if ( method == QLatin1String( "call" ) ){
			handleCall( sock, id, params );
		} else if ( method == QLatin1String( "cancel" ) ){
			handleCancel( params["id"].toInt( -1 ) );
		} else {
			sendFrame( sock, QJsonObject{
				{ "jsonrpc", "2.0" }, { "id", id },
				{ "error", QJsonObject{{ "code", -32601 }, { "message", QStringLiteral( "method not found: %1" ).arg( method ) }} },
			} );
		}
	}

	void handleHello( QTcpSocket* sock, int id, const QJsonObject& params ){
		const QString client = params["client"].toString();
		const bool devClient = client.startsWith( QLatin1String( "netradiant-mcp-dev" ) );
		if ( params["token"].toString() != m_token || params["protocol"].toInt( 0 ) != 1 ||
		     ( devClient && !developerMode() ) ){
			sock->close();
			return;
		}
		m_helloed[sock] = true;
		QJsonArray tools;
		for ( const QString& name : supportedToolNames() ){
			tools.append( name );
		}
		QJsonObject editor;
		editor["version"] = RADIANT_VERSION;
		editor["map"] = Map_Name( g_map );
		QJsonObject result;
		result["protocol"] = 1;
		result["editor"] = editor;
		result["supported_tools"] = tools;
		sendFrame( sock, QJsonObject{{ "jsonrpc", "2.0" }, { "id", id }, { "result", result } } );
	}

	void handleCancel( int bridgeId ){
		auto it = m_calls.find( bridgeId );
		if ( it != m_calls.end() ){
			it->cancelled = true;
		}
		// A cancelled build wait just stops waiting; the build keeps running.
		for ( auto wit = m_build.waiters.begin(); wit != m_build.waiters.end(); ++wit ){
			if ( wit->reqId == bridgeId ){
				if ( wit->timer ){
					wit->timer->deleteLater();
				}
				m_build.waiters.erase( wit );
				break;
			}
		}
	}

	// --- build runner ---------------------------------------------------------

	struct BuildWaiter {
		int reqId = -1;
		QTcpSocket* socket = nullptr;
		QString callToken;
		QTimer* timer = nullptr;
	};

	struct BuildRun {
		bool running = false;
		bool cancelled = false;
		int outputId = 0;
		int nextOutputId = 1;
		QString buildName;
		QStringList commands;
		int currentStep = -1; // 0-based index of running/last step
		QVector<int> exitCodes;
		QString output;
		QString outputPath;
		QDateTime startedUtc;
		QProcess* process = nullptr;
		QFile* logFile = nullptr;
		QList<BuildWaiter> waiters;
	};

	BuildRun m_build;

	QStringList parseBuildErrors( const QString& output, int& warningsCount ){
		QStringList errors;
		warningsCount = 0;
		const QStringList lines = output.split( '\n' );
		for ( const QString& line : lines ){
			const QString trimmed = line.trimmed();
			if ( trimmed.contains( "WARNING", Qt::CaseInsensitive ) ){
				++warningsCount;
			}
			if ( errors.size() < 100 &&
			     ( trimmed.contains( "ERROR", Qt::CaseInsensitive ) ||
			       trimmed.contains( "leaked", Qt::CaseInsensitive ) ) ){
				errors << trimmed;
			}
		}
		return errors;
	}

	QJsonObject buildResultJson( const QString& stateOverride = {} ){
		QJsonObject data;
		QString state;
		if ( !stateOverride.isEmpty() ){
			state = stateOverride;
		} else if ( m_build.running ){
			state = "running";
		} else if ( m_build.cancelled ){
			state = "cancelled";
		} else if ( m_build.outputId == 0 ){
			state = "idle";
		} else {
			state = "done";
		}
		data["state"] = state;
		data["output_id"] = m_build.outputId;
		data["build"] = m_build.buildName;
		data["step"] = m_build.currentStep + 1;
		data["total_steps"] = static_cast<double>( m_build.commands.size() );
		data["elapsed_ms"] = static_cast<double>( m_build.startedUtc.isValid()
			? m_build.startedUtc.msecsTo( QDateTime::currentDateTimeUtc() ) : 0 );
		QJsonArray steps;
		for ( int i = 0; i < m_build.commands.size(); ++i ){
			QJsonObject step;
			step["index"] = i;
			step["command"] = m_build.commands[i];
			if ( i < m_build.exitCodes.size() ){
				step["exit_code"] = m_build.exitCodes[i];
			}
			steps.append( step );
		}
		data["steps"] = steps;
		if ( !m_build.exitCodes.isEmpty() ){
			data["exit_code"] = m_build.exitCodes.back();
		}
		int warnings = 0;
		const QStringList errors = parseBuildErrors( m_build.output, warnings );
		QJsonArray errorArray;
		for ( const QString& e : errors ){
			errorArray.append( e );
		}
		data["errors"] = errorArray;
		data["warnings_count"] = warnings;
		data["output_bytes"] = static_cast<double>( m_build.output.toUtf8().size() );
		const QString tail = m_build.output.right( 8000 );
		data["output_tail"] = tail;
		data["output_path"] = m_build.outputPath;
		if ( state == QLatin1String( "running" ) ){
			data["hint"] = "call wait_build or get_build_status";
		}
		return data;
	}

	void buildAppendOutput( const QString& text ){
		m_build.output += text;
		// Cap in-memory buffer (the full log is on disk).
		const int cap = 8 * 1024 * 1024;
		if ( m_build.output.size() > cap ){
			m_build.output = m_build.output.right( cap / 2 );
		}
		if ( m_build.logFile != nullptr && m_build.logFile->isOpen() ){
			m_build.logFile->write( text.toUtf8() );
			m_build.logFile->flush();
		}
	}

	void buildEmitProgress(){
		for ( const BuildWaiter& waiter : m_build.waiters ){
			progressEvent( waiter.socket, waiter.callToken, m_build.currentStep + 1,
			               m_build.commands.size(),
			               m_build.commands.value( m_build.currentStep ).left( 120 ) );
		}
	}

	void buildReplyWaiter( const BuildWaiter& waiter, QJsonObject data ){
		if ( waiter.timer ){
			waiter.timer->deleteLater();
		}
		completeDeferred( waiter.reqId, okReply( std::move( data ) ) );
	}

	void buildFinishWaiters(){
		QList<BuildWaiter> waiters = m_build.waiters;
		m_build.waiters.clear();
		const QJsonObject data = buildResultJson();
		for ( const BuildWaiter& waiter : waiters ){
			buildReplyWaiter( waiter, data );
		}
	}

	void buildRegisterWaiter( const CallCtx& ctx, int waitMs ){
		BuildWaiter waiter;
		waiter.reqId = ctx.requestId;
		waiter.socket = ctx.socket;
		waiter.callToken = ctx.callToken;
		if ( waitMs > 0 ){
			waiter.timer = new QTimer( this );
			waiter.timer->setSingleShot( true );
			const int reqId = ctx.requestId;
			connect( waiter.timer, &QTimer::timeout, this, [this, reqId]() {
				for ( auto it = m_build.waiters.begin(); it != m_build.waiters.end(); ++it ){
					if ( it->reqId == reqId ){
						BuildWaiter mine = *it;
						m_build.waiters.erase( it );
						if ( mine.timer ){
							mine.timer->deleteLater();
							mine.timer = nullptr;
						}
						completeDeferred( reqId, okReply( buildResultJson( "running" ) ) );
						break;
					}
				}
			} );
			waiter.timer->start( waitMs );
		}
		m_build.waiters.push_back( waiter );
		buildEmitProgress();
	}

	void buildStartStep(){
		if ( m_build.currentStep + 1 >= m_build.commands.size() ){
			buildFinish();
			return;
		}
		++m_build.currentStep;
		const QString command = m_build.commands[m_build.currentStep];
		globalOutputStream() << "MCP build step " << ( m_build.currentStep + 1 ) << "/" << m_build.commands.size() << ": " << command.toLatin1().constData() << '\n';
		buildEmitProgress();

		auto* process = new QProcess( this );
		m_build.process = process;
		process->setProcessChannelMode( QProcess::MergedChannels );
		connect( process, &QProcess::readyRead, this, [this, process]() {
			buildAppendOutput( QString::fromUtf8( process->readAll() ) );
		} );
		connect( process, qOverload<int, QProcess::ExitStatus>( &QProcess::finished ), this,
		         [this, process]( int exitCode, QProcess::ExitStatus status ) {
			         buildAppendOutput( QString::fromUtf8( process->readAll() ) );
			         const int code = ( status == QProcess::CrashExit ) ? -1 : exitCode;
			         m_build.exitCodes.push_back( code );
			         process->deleteLater();
			         if ( m_build.process == process ){
				         m_build.process = nullptr;
			         }
			         if ( m_build.cancelled || code != 0 ){
				         buildFinish();
			         } else {
				         buildStartStep();
			         }
		         } );
#ifdef Q_OS_WIN
		// Build commands are plain tool invocations with editor-style
		// quoting ("exe" "arg with spaces"); QProcess' QString overload
		// parses them with native CreateProcess rules. Routing through
		// cmd.exe /C would re-quote and mangle the inner quotes.
		process->start( command );
#else
		process->setProgram( "/bin/sh" );
		process->setArguments( { "-c", command } );
		process->start();
#endif
	}

	void buildFinish(){
		m_build.running = false;
		if ( m_build.logFile != nullptr ){
			m_build.logFile->close();
			delete m_build.logFile;
			m_build.logFile = nullptr;
		}
		buildFinishWaiters();
	}

public:
	void onMapValidChanged(){
		bumpGeneration();
		// Refresh discovery file contents (map name may have changed).
		if ( m_server != nullptr ){
			writeDiscoveryFile();
		}
	}

private:

	void handleCall( QTcpSocket* sock, int id, const QJsonObject& params ){
		const QString tool = params["tool"].toString();
		const QJsonObject args = params["args"].toObject();
		const QString callToken = params["call"].toString();

		CallCtx ctx;
		ctx.bridge = this;
		ctx.socket = sock;
		ctx.requestId = id;
		ctx.callToken = callToken;
		m_calls[id] = ctx;

		auto it = m_handlers.find( tool );
		if ( it == m_handlers.end() || ( isDeveloperTool( tool ) && !developerMode() ) ){
			m_calls.remove( id );
			sendFrame( sock, QJsonObject{
				{ "jsonrpc", "2.0" }, { "id", id },
				{ "result", errReply( "unsupported", QStringLiteral( "tool not available: %1" ).arg( tool ),
				                       "update NetRadiant or the MCP shim so their versions match" ) },
			} );
			return;
		}

		const std::size_t undoBefore = GlobalUndoSystem().size();
		m_log.beginCapture();
		QJsonObject reply = it->second( args, ctx );
		QJsonObject log = m_log.endCapture();
		const std::size_t undoAfter = GlobalUndoSystem().size();

		if ( reply.value( "__deferred" ).toBool( false ) ){
			// Handler arranged a delayed reply (developer test tools); keep
			// the pending record so cancel can suppress it.
			return;
		}

		m_calls.remove( id );
		reply["log"] = log;
		reply["undo"] = QJsonObject{
			{ "before", static_cast<double>( undoBefore ) },
			{ "after", static_cast<double>( undoAfter ) },
			{ "added", static_cast<double>( undoAfter >= undoBefore ? undoAfter - undoBefore : 0 ) },
		};
		sendFrame( sock, QJsonObject{{ "jsonrpc", "2.0" }, { "id", id }, { "result", reply } } );
	}

	// Called by deferred developer tools to deliver their reply.
	void completeDeferred( int id, QJsonObject reply ){
		auto ctxIt = m_calls.find( id );
		if ( ctxIt == m_calls.end() || ctxIt->cancelled ){
			m_calls.remove( id );
			m_deferred.remove( id );
			return;
		}
		QTcpSocket* sock = ctxIt->socket;
		if ( !reply.contains( "log" ) ){
			reply["log"] = QJsonObject{{ "info", "" }, { "warn", "" }, { "error", "" } };
		}
		if ( !reply.contains( "undo" ) ){
			reply["undo"] = QJsonObject{{ "before", 0 }, { "after", 0 }, { "added", 0 } };
		}
		m_calls.remove( id );
		m_deferred.remove( id );
		sendFrame( sock, QJsonObject{{ "jsonrpc", "2.0" }, { "id", id }, { "result", reply } } );
	}

	void armDeferred( int id, int delayMs, std::function<QJsonObject()> build ){
		auto* timer = new QTimer( this );
		timer->setSingleShot( true );
		m_deferred[id] = DeferredReply{ timer, build };
		connect( timer, &QTimer::timeout, this, [this, id](){
			auto it = m_deferred.find( id );
			if ( it != m_deferred.end() ){
				auto buildFn = it.value().build;
				it.value().timer->deleteLater();
				completeDeferred( id, buildFn() );
			}
		} );
		timer->start( delayMs );
	}

friend struct CallCtxAccess;
public:
	void emitProgressFor( CallCtx& ctx, int current, int total, const QString& message ){
		progressEvent( ctx.socket, ctx.callToken, current, total, message );
	}
	void armDeferredFor( CallCtx& ctx, int delayMs, std::function<QJsonObject()> build ){
		armDeferred( ctx.requestId, delayMs, std::move( build ) );
	}

private:
	// --- handlers ----------------------------------------------------------

	void registerHandlers(){
		m_handlers.insert( { McpTools::kGetEditorInfo, [this]( const QJsonObject& args, CallCtx& ){ return toolGetEditorInfo( args ); } } );
		m_handlers.insert( { McpTools::kGetSelectionSummary, [this]( const QJsonObject& args, CallCtx& ){ return toolGetSelectionSummary( args ); } } );
		m_handlers.insert( { McpTools::kGetSelected, [this]( const QJsonObject& args, CallCtx& ){ return toolGetSelected( args ); } } );
		m_handlers.insert( { McpTools::kGetSceneSummary, [this]( const QJsonObject& args, CallCtx& ){ return toolGetSceneSummary( args ); } } );
		m_handlers.insert( { McpTools::kQueryScene, [this]( const QJsonObject& args, CallCtx& ){ return toolQueryScene( args ); } } );
		m_handlers.insert( { McpTools::kGetEntity, [this]( const QJsonObject& args, CallCtx& ){ return toolGetEntity( args ); } } );
		m_handlers.insert( { McpTools::kListEntityClasses, [this]( const QJsonObject& args, CallCtx& ){ return toolListEntityClasses( args ); } } );
		m_handlers.insert( { McpTools::kGetEntityClass, [this]( const QJsonObject& args, CallCtx& ){ return toolGetEntityClass( args ); } } );
		m_handlers.insert( { McpTools::kSearchShaders, [this]( const QJsonObject& args, CallCtx& ){ return toolSearchShaders( args ); } } );
		m_handlers.insert( { McpTools::kGetConsoleTail, [this]( const QJsonObject& args, CallCtx& ){ return toolGetConsoleTail( args ); } } );
		m_handlers.insert( { McpTools::kGetUndoDepth, [this]( const QJsonObject& args, CallCtx& ){ return toolGetUndoDepth( args ); } } );
		m_handlers.insert( { McpTools::kGetCamera, [this]( const QJsonObject& args, CallCtx& ){ return toolGetCamera( args ); } } );
		m_handlers.insert( { McpTools::kGetGridSize, [this]( const QJsonObject& args, CallCtx& ){ return toolGetGridSize( args ); } } );
		m_handlers.insert( { McpTools::kListBuilds, [this]( const QJsonObject& args, CallCtx& ){ return toolListBuilds( args ); } } );
		m_handlers.insert( { McpTools::kGetWorldspawn, [this]( const QJsonObject& args, CallCtx& ){ return toolGetWorldspawn( args ); } } );
		m_handlers.insert( { McpTools::kListCommands, [this]( const QJsonObject& args, CallCtx& ){ return toolListCommands( args ); } } );
		m_handlers.insert( { McpTools::kUndo, [this]( const QJsonObject& args, CallCtx& ){ return toolUndo( args ); } } );
		m_handlers.insert( { McpTools::kRedo, [this]( const QJsonObject& args, CallCtx& ){ return toolRedo( args ); } } );
		m_handlers.insert( { McpTools::kExecuteCommand, [this]( const QJsonObject& args, CallCtx& ){ return toolExecuteCommand( args ); } } );
		m_handlers.insert( { McpTools::kClearUndo, [this]( const QJsonObject& args, CallCtx& ){ return toolClearUndo( args ); } } );
		m_handlers.insert( { McpTools::kSelectInstance, [this]( const QJsonObject& args, CallCtx& ){ return toolSelectInstance( args ); } } );
		m_handlers.insert( { McpTools::kSelectByKeyValue, [this]( const QJsonObject& args, CallCtx& ){ return toolSelectByKeyValue( args ); } } );
		m_handlers.insert( { McpTools::kSelectByShader, [this]( const QJsonObject& args, CallCtx& ){ return toolSelectByShader( args ); } } );
		m_handlers.insert( { McpTools::kSelectFaces, [this]( const QJsonObject& args, CallCtx& ){ return toolSelectFaces( args ); } } );
		m_handlers.insert( { McpTools::kClearSelection, [this]( const QJsonObject& args, CallCtx& ){ return toolClearSelection( args ); } } );
		m_handlers.insert( { McpTools::kSelectAll, [this]( const QJsonObject& args, CallCtx& ){ return toolSelectAll( args ); } } );
		m_handlers.insert( { McpTools::kSetSelectionMode, [this]( const QJsonObject& args, CallCtx& ){ return toolSetSelectionMode( args ); } } );
		m_handlers.insert( { McpTools::kCreateEntity, [this]( const QJsonObject& args, CallCtx& ){ return toolCreateEntity( args, false ); } } );
		m_handlers.insert( { McpTools::kCreateBrushEntity, [this]( const QJsonObject& args, CallCtx& ){ return toolCreateEntity( args, true ); } } );
		m_handlers.insert( { McpTools::kSetEntityKeyvalues, [this]( const QJsonObject& args, CallCtx& ){ return toolSetEntityKeyvalues( args ); } } );
		m_handlers.insert( { McpTools::kSetEntityClassname, [this]( const QJsonObject& args, CallCtx& ){ return toolSetEntityClassname( args ); } } );
		m_handlers.insert( { McpTools::kConnectEntities, [this]( const QJsonObject& args, CallCtx& ){ return toolConnectEntities( args ); } } );
		m_handlers.insert( { McpTools::kSetSpawnflags, [this]( const QJsonObject& args, CallCtx& ){ return toolSetSpawnflags( args ); } } );
		m_handlers.insert( { McpTools::kDeleteInstances, [this]( const QJsonObject& args, CallCtx& ){ return toolDeleteInstances( args ); } } );
		m_handlers.insert( { McpTools::kDuplicateInstances, [this]( const QJsonObject& args, CallCtx& ){ return toolDuplicateInstances( args ); } } );
		m_handlers.insert( { McpTools::kCreateBrushCuboid, [this]( const QJsonObject& args, CallCtx& ){ return toolCreateBrushCuboid( args ); } } );
		m_handlers.insert( { McpTools::kCreateBrushFromPlanes, [this]( const QJsonObject& args, CallCtx& ){ return toolCreateBrushFromPlanes( args ); } } );
		m_handlers.insert( { McpTools::kCreatePatch, [this]( const QJsonObject& args, CallCtx& ){ return toolCreatePatch( args ); } } );
		m_handlers.insert( { McpTools::kTransformSelection, [this]( const QJsonObject& args, CallCtx& ){ return toolTransformSelection( args ); } } );
		m_handlers.insert( { McpTools::kCsgSubtract, [this]( const QJsonObject& args, CallCtx& ){ return toolCsg( args, McpTools::kCsgSubtract ); } } );
		m_handlers.insert( { McpTools::kCsgMerge, [this]( const QJsonObject& args, CallCtx& ){ return toolCsg( args, McpTools::kCsgMerge ); } } );
		m_handlers.insert( { McpTools::kCsgIntersect, [this]( const QJsonObject& args, CallCtx& ){ return toolCsg( args, McpTools::kCsgIntersect ); } } );
		m_handlers.insert( { McpTools::kGetBrush, [this]( const QJsonObject& args, CallCtx& ){ return toolGetBrush( args ); } } );
		m_handlers.insert( { McpTools::kGetPatch, [this]( const QJsonObject& args, CallCtx& ){ return toolGetPatch( args ); } } );
		m_handlers.insert( { McpTools::kSetPatchShader, [this]( const QJsonObject& args, CallCtx& ){ return toolSetPatchShader( args ); } } );
		m_handlers.insert( { McpTools::kSetPatchSubdivisions, [this]( const QJsonObject& args, CallCtx& ){ return toolSetPatchSubdivisions( args ); } } );
		m_handlers.insert( { McpTools::kValidateMap, [this]( const QJsonObject& args, CallCtx& ){ return toolValidateMap( args ); } } );
		m_handlers.insert( { McpTools::kSetTexture, [this]( const QJsonObject& args, CallCtx& ){ return toolSetTexture( args ); } } );
		m_handlers.insert( { McpTools::kGetTexture, [this]( const QJsonObject& args, CallCtx& ){ return toolGetTexture( args ); } } );
		m_handlers.insert( { McpTools::kFitTexture, [this]( const QJsonObject& args, CallCtx& ){ return toolFitTexture( args ); } } );
		m_handlers.insert( { McpTools::kSetTexdef, [this]( const QJsonObject& args, CallCtx& ){ return toolSetTexdef( args ); } } );
		m_handlers.insert( { McpTools::kExportMapText, [this]( const QJsonObject& args, CallCtx& ){ return toolExportMapText( args ); } } );
		m_handlers.insert( { McpTools::kLoadMap, [this]( const QJsonObject& args, CallCtx& ){ return toolLoadMap( args ); } } );
		m_handlers.insert( { McpTools::kNewMap, [this]( const QJsonObject& args, CallCtx& ){ return toolNewMap( args ); } } );
		m_handlers.insert( { McpTools::kSaveMap, [this]( const QJsonObject& args, CallCtx& ){ return toolSaveMap( args ); } } );
		m_handlers.insert( { McpTools::kSaveMapAs, [this]( const QJsonObject& args, CallCtx& ){ return toolSaveMapAs( args ); } } );
		m_handlers.insert( { McpTools::kRunBuild, [this]( const QJsonObject& args, CallCtx& ctx ){ return toolRunBuild( args, ctx ); } } );
		m_handlers.insert( { McpTools::kWaitBuild, [this]( const QJsonObject& args, CallCtx& ctx ){ return toolWaitBuild( args, ctx ); } } );
		m_handlers.insert( { McpTools::kGetBuildOutput, [this]( const QJsonObject& args, CallCtx& ){ return toolGetBuildOutput( args ); } } );
		m_handlers.insert( { McpTools::kGetBuildStatus, [this]( const QJsonObject& args, CallCtx& ){ return toolGetBuildStatus( args ); } } );
		m_handlers.insert( { McpTools::kCancelBuild, [this]( const QJsonObject& args, CallCtx& ){ return toolCancelBuild( args ); } } );
		m_handlers.insert( { McpTools::kSetCamera, [this]( const QJsonObject& args, CallCtx& ){ return toolSetCamera( args ); } } );
		m_handlers.insert( { McpTools::kScreenshot, [this]( const QJsonObject& args, CallCtx& ){ return toolScreenshot( args ); } } );
		m_handlers.insert( { McpTools::kGetPatchUv, [this]( const QJsonObject& args, CallCtx& ){ return toolGetPatchUv( args ); } } );
		m_handlers.insert( { McpTools::kSetPatchUv, [this]( const QJsonObject& args, CallCtx& ){ return toolSetPatchUv( args ); } } );
		m_handlers.insert( { McpTools::kTransformPatchUv, [this]( const QJsonObject& args, CallCtx& ){ return toolTransformPatchUv( args ); } } );
		m_handlers.insert( { McpTools::kTransformFaceUv, [this]( const QJsonObject& args, CallCtx& ){ return toolTransformFaceUv( args ); } } );
		m_handlers.insert( { McpTools::kNaturalizePatchUv, [this]( const QJsonObject& args, CallCtx& ){ return toolNaturalizePatchUv( args ); } } );
		m_handlers.insert( { McpTools::kLookAt, [this]( const QJsonObject& args, CallCtx& ){ return toolLookAt( args ); } } );
		m_handlers.insert( { McpTools::kGetMapFeedback, [this]( const QJsonObject& args, CallCtx& ){ return toolGetMapFeedback( args ); } } );
		m_handlers.insert( { McpTools::kHighlightFeedback, [this]( const QJsonObject& args, CallCtx& ){ return toolHighlightFeedback( args ); } } );
		m_handlers.insert( { McpTools::kSetMcpDeveloperMode, [this]( const QJsonObject& args, CallCtx& ){ return toolSetMcpDeveloperMode( args ); } } );
#if MCP_HAS_TRISOUP
		m_handlers.insert( { McpTools::kGetTrisoup, [this]( const QJsonObject& args, CallCtx& ){ return toolGetTrisoup( args ); } } );
		m_handlers.insert( { McpTools::kSelectTrisoupVertices, [this]( const QJsonObject& args, CallCtx& ){ return toolSelectTrisoupVertices( args ); } } );
		m_handlers.insert( { McpTools::kSelectTrisoupFaces, [this]( const QJsonObject& args, CallCtx& ){ return toolSelectTrisoupFaces( args ); } } );
		m_handlers.insert( { McpTools::kSelectTrisoupEdges, [this]( const QJsonObject& args, CallCtx& ){ return toolSelectTrisoupEdges( args ); } } );
		m_handlers.insert( { McpTools::kTrisoupAutoUV, [this]( const QJsonObject& args, CallCtx& ){ return toolTrisoupAutoUV( args ); } } );
		m_handlers.insert( { McpTools::kSetTrisoupUVs, [this]( const QJsonObject& args, CallCtx& ){ return toolSetTrisoupUVs( args ); } } );
		m_handlers.insert( { McpTools::kTransformTrisoupUVs, [this]( const QJsonObject& args, CallCtx& ){ return toolTransformTrisoupUVs( args ); } } );
		m_handlers.insert( { McpTools::kSetTrisoupFlags, [this]( const QJsonObject& args, CallCtx& ){ return toolSetTrisoupFlags( args ); } } );
#endif
		m_handlers.insert( { "_bridge_info", [this]( const QJsonObject& args, CallCtx& ){ return toolBridgeInfo( args ); } } );
		m_handlers.insert( { "_bridge_trace", [this]( const QJsonObject& args, CallCtx& ){ return toolBridgeTrace( args ); } } );
		m_handlers.insert( { "_set_log_level", [this]( const QJsonObject& args, CallCtx& ){ return toolSetLogLevel( args ); } } );
		m_handlers.insert( { "_test_slow", [this]( const QJsonObject& args, CallCtx& ctx ){ return toolTestSlow( args, ctx ); } } );
		m_handlers.insert( { "_test_progress", [this]( const QJsonObject& args, CallCtx& ctx ){ return toolTestProgress( args, ctx ); } } );
		m_handlers.insert( { "_test_image", [this]( const QJsonObject& args, CallCtx& ){ return toolTestImage( args ); } } );
	}

	// command policy (execution) -------------------------------------------
	struct CommandPolicyEntry {
		bool mutating = false;
		const char* note = "";
	};

	const std::map<QString, CommandPolicyEntry>& commandPolicy() const {
		static const std::map<QString, CommandPolicyEntry> policy = {
			{ "Undo", { true, "undo" } }, { "Redo", { true, "redo" } },
			{ "UnSelectSelection", { false, "" } }, { "UnSelectSelection2", { false, "" } },
			{ "InvertSelection", { false, "" } },
			{ "ExpandSelectionToEntities", { false, "" } },
			{ "ExpandSelectionToPrimitives", { false, "" } },
			{ "SelectAllOfType", { false, "" } },
			{ "CloneSelection", { true, "" } },
			{ "DeleteSelection", { true, "undoable" } },
			{ "CSGSubtract", { true, "" } }, { "CSGMerge", { true, "" } },
			{ "CSGIntersect", { true, "" } }, { "CSGWrapMerge", { true, "" } },
			{ "CameraFocusOnSelected", { false, "" } },
			{ "CenterView", { false, "" } }, { "CenterXYView", { false, "" } },
			{ "XYFocusOnSelected", { false, "" } },
			{ "LookThroughSelected", { false, "" } },
			{ "ZoomIn", { false, "" } }, { "ZoomOut", { false, "" } }, { "Zoom100", { false, "" } },
			{ "ViewFront", { false, "" } }, { "ViewSide", { false, "" } }, { "ViewTop", { false, "" } },
			{ "GridUp", { false, "" } }, { "GridDown", { false, "" } },
			{ "SetGrid0.125", { false, "" } }, { "SetGrid0.25", { false, "" } },
			{ "SetGrid0.5", { false, "" } }, { "SetGrid1", { false, "" } },
			{ "SetGrid2", { false, "" } }, { "SetGrid4", { false, "" } },
			{ "SetGrid8", { false, "" } }, { "SetGrid16", { false, "" } },
			{ "SetGrid32", { false, "" } }, { "SetGrid64", { false, "" } },
			{ "SetGrid128", { false, "" } }, { "SetGrid256", { false, "" } },
			{ "SetGrid512", { false, "" } }, { "SetGrid1024", { false, "" } },
			{ "SelectNudgeUp", { true, "" } }, { "SelectNudgeDown", { true, "" } },
			{ "SelectNudgeLeft", { true, "" } }, { "SelectNudgeRight", { true, "" } },
			{ "SnapToGrid", { true, "" } },
#if MCP_HAS_TRISOUP
			// Trisoup commands (self-undoing, dialog-free; operate on the
			// current selection / workzone). CutFace/CutFacesTool excluded:
			// they enter the interactive cut tool instead of completing.
			{ "TriSoupPlane", { true, "creates trisoup plane at workzone" } },
			{ "TriSoupBox", { true, "creates trisoup box at workzone" } },
			{ "TriSoupFlipDiagonal", { true, "needs selected trisoup faces" } },
			{ "TriSoupSubdivide", { true, "needs selected trisoup instance" } },
			{ "TriSoupExtrudeEdges", { true, "needs selected trisoup edges" } },
			{ "TriSoupExtrudeFaces", { true, "needs selected trisoup faces" } },
			{ "TriSoupFill", { true, "needs selected trisoup edges" } },
			{ "TriSoupMergeVertices", { true, "needs >=2 selected trisoup vertices" } },
			{ "TriSoupWeldVertices", { true, "welds coincident vertices in selected trisoups" } },
			{ "TriSoupDeleteFaces", { true, "deletes selected trisoup faces" } },
			{ "TriSoupDeleteUnusedVertices", { true, "removes vertices no face references" } },
			{ "TriSoupAutoUVPlanarFace", { true, "generates face-aligned planar UVs for selected trisoups" } },
			{ "TriSoupAutoUVPlanarAxis", { true, "generates world-axis planar UVs for selected trisoups" } },
			{ "TriSoupSetNormalsToFace", { true, "sets selected/all trisoup face corners to face normals" } },
			{ "TriSoupAverageNormals", { true, "averages face normals across selected/all trisoup faces" } },
			{ "TriSoupCollisionNone", { true, "sets selected trisoups collision type to None (render-only)" } },
			{ "TriSoupCollisionObject", { true, "sets selected trisoups collision type to Object" } },
			{ "TriSoupCollisionWrap", { true, "sets selected trisoups collision type to Wrap" } },
			{ "TriSoupCollisionTerrain", { true, "sets selected trisoups collision type to Terrain" } },
			{ "TriSoupCollisionExtrude", { true, "sets selected trisoups collision type to Extrude" } },
			{ "TriSoupCollisionObjectDetail", { true, "sets selected trisoups collision type to Object Detail" } },
			{ "TriSoupCollisionWrapDetail", { true, "sets selected trisoups collision type to Wrap Detail" } },
			{ "TriSoupCutFace", { true, "midpoint-cuts the selected trisoup face between two selected edges; otherwise starts the interactive cut tool" } },
			{ "ConvertMiscModelToTrisoups", { true, "bakes selected misc_model entities into func_group(s) of trisoup primitives" } },
#endif
		};
		return policy;
	}

	// --- tool implementations ----------------------------------------------

	QJsonObject toolGetEditorInfo( const QJsonObject& ){
		QJsonObject data;
		data["version"] = RADIANT_VERSION;
		if ( g_pGameDescription != nullptr ){
			data["game_file"] = g_pGameDescription->mGameFile.c_str();
			data["game_type"] = g_pGameDescription->mGameType.c_str();
		}
		data["map"] = Map_Name( g_map );
		data["unnamed"] = Map_Unnamed( g_map );
		data["modified"] = Map_Modified( g_map );
		data["grid_size"] = GetGridSize();
		data["region_active"] = g_region_active;
		data["bridge_protocol"] = 1;
		data["developer_mode"] = developerMode();
		data["enabled"] = g_mcpEnable;
		data["settings_path"] = SettingsPath_get();
		data["app_path"] = AppPath_get();
		return okReply( data );
	}

	const char* modeName( SelectionSystem::EMode mode ){
		switch ( mode ){
		case SelectionSystem::eEntity: return "entity";
		case SelectionSystem::ePrimitive: return "primitive";
		case SelectionSystem::eComponent: return "component";
		}
		return "unknown";
	}
	const char* componentModeName( SelectionSystem::EComponentMode mode ){
		switch ( mode ){
		case SelectionSystem::eDefault: return "default";
		case SelectionSystem::eVertex: return "vertex";
		case SelectionSystem::eEdge: return "edge";
		case SelectionSystem::eFace: return "face";
		}
		return "unknown";
	}
	const char* manipulatorModeName( SelectionSystem::EManipulatorMode mode ){
		switch ( mode ){
		case SelectionSystem::eTranslate: return "translate";
		case SelectionSystem::eRotate: return "rotate";
		case SelectionSystem::eScale: return "scale";
		case SelectionSystem::eSkew: return "skew";
		case SelectionSystem::eDrag: return "drag";
		case SelectionSystem::eClip: return "clip";
		case SelectionSystem::eBuild: return "build";
		case SelectionSystem::eUV: return "uv";
		}
		return "unknown";
	}

	QJsonObject toolGetSelectionSummary( const QJsonObject& ){
		SelectionSystem& sel = GlobalSelectionSystem();
		std::size_t brushes = 0, patches = 0, entities = 0;
		sel.countSelectedStuff( brushes, patches, entities );
		QJsonObject data;
		data["mode"] = modeName( sel.Mode() );
		data["component_mode"] = componentModeName( sel.ComponentMode() );
		data["manipulator_mode"] = manipulatorModeName( sel.ManipulatorMode() );
		data["counts"] = QJsonObject{
			{ "entities", static_cast<double>( entities ) },
			{ "brushes", static_cast<double>( brushes ) },
			{ "patches", static_cast<double>( patches ) },
			{ "components", static_cast<double>( sel.countSelectedComponents() ) },
			{ "selected", static_cast<double>( sel.countSelected() ) },
		};
		if ( sel.countSelected() > 0 ){
			Vector3 mins, maxs;
			Select_GetBounds( mins, maxs );
			data["bounds"] = QJsonObject{{ "mins", vec3Json( mins ) }, { "maxs", vec3Json( maxs ) }};
		}
		QJsonArray handles;
		class HandleCollector : public SelectionSystem::Visitor {
		public:
			Bridge* bridge = nullptr;
			mutable QJsonArray handles;
			void visit( scene::Instance& instance ) const override {
				if ( handles.size() < 500 ){
					handles.append( bridge->registerHandle( instance ) );
				}
			}
		} collector;
		collector.bridge = this;
		sel.foreachSelected( collector );
		data["handles"] = collector.handles;
		data["patch_mode"] = false; // refined in Phase 2 (patch selection mode)
		return okReply( data );
	}

	QJsonObject toolGetSelected( const QJsonObject& args ){
		int limit = args["limit"].toInt( 50 );
		if ( limit < 1 ) limit = 1;
		if ( limit > 500 ) limit = 500;
		class Collector : public SelectionSystem::Visitor {
		public:
			Bridge* bridge = nullptr;
			mutable QJsonArray out;
			mutable int limit = 50;
			void visit( scene::Instance& instance ) const override {
				if ( out.size() < limit ){
					out.append( bridge->describeInstance( instance ) );
				}
			}
		} collector;
		collector.bridge = this;
		collector.limit = limit;
		GlobalSelectionSystem().foreachSelected( collector );
		QJsonObject data;
		data["selected"] = collector.out;
		data["total"] = static_cast<double>( GlobalSelectionSystem().countSelected() );
		return okReply( data );
	}

	QJsonObject toolGetSceneSummary( const QJsonObject& ){
		class SummaryWalker : public scene::Graph::Walker {
		public:
			Bridge* bridge = nullptr;
			mutable long entities = 0, brushes = 0, patches = 0;
			mutable QMap<QString, int> histogram;
			mutable AABB bounds;
			mutable bool haveBounds = false;
			mutable scene::Instance* worldspawn = nullptr;
			bool pre( const scene::Path&, scene::Instance& instance ) const override {
				const QString kind = bridge->instanceKind( instance );
				if ( kind == QLatin1String( "entity" ) ){
					++entities;
					if ( Entity* entity = Node_getEntity( instance.path().top() ) ){
						const QString classname = entity->getClassName();
						histogram[classname] = histogram.value( classname, 0 ) + 1;
						if ( classname == QLatin1String( "worldspawn" ) && worldspawn == nullptr ){
							worldspawn = &instance;
						}
					}
				} else if ( kind == QLatin1String( "brush" ) ){
					++brushes;
				} else if ( kind == QLatin1String( "patch" ) ){
					++patches;
				}
				const AABB& aabb = instance.worldAABB();
				if ( aabb_valid( aabb ) ){
					aabb_extend_by_aabb_safe( bounds, aabb );
					haveBounds = true;
				}
				return true;
			}
		} walker;
		walker.bridge = this;
		GlobalSceneGraph().traverse( walker );

		QJsonObject histJson;
		for ( auto it = walker.histogram.begin(); it != walker.histogram.end(); ++it ){
			histJson[it.key()] = it.value();
		}
		QJsonObject data;
		data["counts"] = QJsonObject{
			{ "entities", static_cast<double>( walker.entities ) },
			{ "brushes", static_cast<double>( walker.brushes ) },
			{ "patches", static_cast<double>( walker.patches ) },
		};
		data["classname_histogram"] = histJson;
		if ( walker.haveBounds ){
			data["world_bounds"] = boundsJson( walker.bounds );
		}
		if ( walker.worldspawn != nullptr ){
			data["worldspawn_handle"] = registerHandle( *walker.worldspawn );
		}
		return okReply( data );
	}

	QJsonObject toolQueryScene( const QJsonObject& args ){
		const QString classnameF = args["classname"].toString();
		const QString keyF = args["key"].toString();
		const QString valueF = args["value"].toString();
		const QString shaderF = args["shader"].toString();
		const QString kindF = args["kind"].toString();
		int limit = args["limit"].toInt( 50 );
		if ( limit < 1 ) limit = 1;
		if ( limit > 500 ) limit = 500;
		int offset = args["cursor"].toString().toInt();

		bool haveOverlap = false;
		AABB overlap;
		if ( args["bounds_overlap"].isObject() ){
			const QJsonObject bo = args["bounds_overlap"].toObject();
			const QJsonArray mins = bo["mins"].toArray();
			const QJsonArray maxs = bo["maxs"].toArray();
			if ( mins.size() == 3 && maxs.size() == 3 ){
				const Vector3 mn( static_cast<float>( mins[0].toDouble() ), static_cast<float>( mins[1].toDouble() ), static_cast<float>( mins[2].toDouble() ) );
				const Vector3 mx( static_cast<float>( maxs[0].toDouble() ), static_cast<float>( maxs[1].toDouble() ), static_cast<float>( maxs[2].toDouble() ) );
				for ( int i = 0; i < 3; ++i ){
					if ( !finiteNumber( mn[i] ) || !finiteNumber( mx[i] ) ){
						return errReply( "invalid_args", "bounds_overlap values must be finite numbers" );
					}
				}
				overlap = aabb_for_minmax( mn, mx );
				haveOverlap = true;
			}
		}

		class QueryWalker : public scene::Graph::Walker {
		public:
			Bridge* bridge = nullptr;
			mutable QStringList matches; // handles, capped later via offset/limit slicing on descriptors
			mutable QJsonArray descriptors;
			mutable long total = 0;
			mutable int offset = 0;
			mutable int limit = 50;
			QString classnameF, keyF, valueF, shaderF, kindF;
			bool haveOverlap = false;
			AABB overlap;
			bool pre( const scene::Path&, scene::Instance& instance ) const override {
				const QString kind = bridge->instanceKind( instance );
				if ( !kindF.isEmpty() && kind != kindF ){
					return true;
				}
				Entity* entity = ( kind == QLatin1String( "entity" ) ) ? Node_getEntity( instance.path().top() ) : nullptr;
				if ( !classnameF.isEmpty() ){
					if ( entity == nullptr || classnameF != entity->getClassName() ){
						return true;
					}
				}
				if ( !keyF.isEmpty() ){
					if ( entity == nullptr ){
						return true;
					}
					const char* v = entity->getKeyValue( keyF.toLatin1().constData() );
					if ( v == nullptr || ( !valueF.isEmpty() && valueF != v ) ){
						return true;
					}
				}
				if ( !shaderF.isEmpty() ){
					QString shader;
					if ( kind == QLatin1String( "brush" ) ){
						if ( BrushInstance* bi = Instance_getBrush( instance ) ){
							shader = bridge->brushShader( bi->getBrush() );
						}
					} else if ( kind == QLatin1String( "patch" ) ){
						if ( PatchInstance* pi = Instance_getPatch( instance ) ){
							shader = pi->getPatch().GetShader();
						}
					}
					if ( shader != shaderF ){
						return true;
					}
				}
				if ( haveOverlap ){
					const AABB& aabb = instance.worldAABB();
					if ( !aabb_valid( aabb ) || !aabb_intersects_aabb( aabb, overlap ) ){
						return true;
					}
				}
				if ( total >= offset && descriptors.size() < limit ){
					descriptors.append( bridge->describeInstance( instance ) );
				}
				++total;
				return true;
			}
		} walker;
		walker.bridge = this;
		walker.classnameF = classnameF;
		walker.keyF = keyF;
		walker.valueF = valueF;
		walker.shaderF = shaderF;
		walker.kindF = kindF;
		walker.haveOverlap = haveOverlap;
		walker.overlap = overlap;
		walker.offset = offset;
		walker.limit = limit;
		GlobalSceneGraph().traverse( walker );

		QJsonObject data;
		data["matches"] = walker.descriptors;
		data["total"] = static_cast<double>( walker.total );
		if ( offset + walker.descriptors.size() < walker.total ){
			data["next_cursor"] = QString::number( offset + static_cast<int>( walker.descriptors.size() ) );
		}
		return okReply( data );
	}

	QJsonObject toolGetEntity( const QJsonObject& args ){
		const QString handle = args["handle"].toString();
		if ( handle.isEmpty() ){
			return errReply( "invalid_args", "handle is required" );
		}
		QString error;
		scene::Instance* instance = resolveHandle( handle, error );
		if ( instance == nullptr ){
			return errReply( "stale_handle", error, "call get_selected or query_scene to refresh handles" );
		}
		Entity* entity = Node_getEntity( instance->path().top() );
		if ( entity == nullptr ){
			return errReply( "precondition", "handle does not refer to an entity" );
		}
		class KVCollector : public Entity::Visitor {
		public:
			mutable QJsonObject kv;
			void visit( const char* key, const char* value ) override {
				kv[key] = value;
			}
		} collector;
		entity->forEachKeyValue( collector );

		QJsonObject data = describeInstance( *instance );
		data["classname"] = entity->getClassName();
		data["keyvalues"] = collector.kv;
		data["children"] = childDescriptors( *instance, 500 );
		return okReply( data );
	}

	QJsonObject eclassToJson( EntityClass* eclass, bool withAttributes ){
		QJsonObject obj;
		obj["classname"] = eclass->name();
		obj["fixedsize"] = eclass->fixedsize;
		obj["mins"] = vec3Json( eclass->mins );
		obj["maxs"] = vec3Json( eclass->maxs );
		obj["modelpath"] = eclass->modelpath();
		QJsonArray flags;
		for ( int i = 0; i < MAX_FLAGS; ++i ){
			if ( eclass->flagnames[i][0] != '\0' ){
				flags.append( eclass->flagnames[i] );
			}
		}
		obj["spawnflags"] = flags;
		if ( withAttributes ){
			obj["comments"] = eclass->comments();
			QJsonArray attrs;
			for ( const auto& [key, attr] : eclass->m_attributes ){
				QJsonObject a;
				a["key"] = key.c_str();
				a["type"] = attr.m_type.c_str();
				a["name"] = EntityClassAttributePair_getName( { key, attr } );
				a["default"] = attr.m_value.c_str();
				a["description"] = EntityClassAttributePair_getDescription( { key, attr } );
				attrs.append( a );
			}
			obj["attributes"] = attrs;
		}
		return obj;
	}

	QJsonObject toolListEntityClasses( const QJsonObject& args ){
		const QString filter = args["filter"].toString();
		int limit = args["limit"].toInt( 200 );
		if ( limit < 1 ) limit = 1;
		if ( limit > 500 ) limit = 500;
		int offset = args["cursor"].toString().toInt();

		class Collector : public EntityClassVisitor {
		public:
			QString filter;
			mutable QVector<EntityClass*> all;
			void visit( EntityClass* eclass ) override {
				if ( filter.isEmpty() || QString( eclass->name() ).contains( filter, Qt::CaseInsensitive ) ){
					all.push_back( eclass );
				}
			}
		} collector;
		collector.filter = filter;
		GlobalEntityClassManager().forEach( collector );

		QJsonArray classes;
		for ( int i = offset; i < collector.all.size() && classes.size() < limit; ++i ){
			classes.append( eclassToJson( collector.all[i], false ) );
		}
		QJsonObject data;
		data["classes"] = classes;
		data["total"] = static_cast<double>( collector.all.size() );
		if ( offset + classes.size() < collector.all.size() ){
			data["next_cursor"] = QString::number( offset + static_cast<int>( classes.size() ) );
		}
		return okReply( data );
	}

	QJsonObject toolGetEntityClass( const QJsonObject& args ){
		const QString classname = args["classname"].toString();
		if ( classname.isEmpty() ){
			return errReply( "invalid_args", "classname is required" );
		}
		class Finder : public EntityClassVisitor {
		public:
			QString wanted;
			mutable EntityClass* found = nullptr;
			void visit( EntityClass* eclass ) override {
				if ( found == nullptr && wanted == eclass->name() ){
					found = eclass;
				}
			}
		} finder;
		finder.wanted = classname;
		GlobalEntityClassManager().forEach( finder );
		if ( finder.found == nullptr ){
			// case-insensitive fallback
			class FinderNC : public EntityClassVisitor {
			public:
				QString wanted;
				mutable EntityClass* found = nullptr;
				void visit( EntityClass* eclass ) override {
					if ( found == nullptr && wanted.compare( eclass->name(), Qt::CaseInsensitive ) == 0 ){
						found = eclass;
					}
				}
			} finderNC;
			finderNC.wanted = classname;
			GlobalEntityClassManager().forEach( finderNC );
			finder.found = finderNC.found;
		}
		if ( finder.found == nullptr ){
			return errReply( "not_found", QStringLiteral( "entity class not found: %1" ).arg( classname ) );
		}
		return okReply( eclassToJson( finder.found, true ) );
	}

	QJsonObject toolSearchShaders( const QJsonObject& args ){
		const QString pattern = args["pattern"].toString();
		int limit = args["limit"].toInt( 200 );
		if ( limit < 1 ) limit = 1;
		if ( limit > 500 ) limit = 500;
		int offset = args["cursor"].toString().toInt();

		QVector<QString> all;
		g_shaderSink = &all;
		g_shaderFilter = pattern;
		GlobalShaderSystem().foreachShaderName( makeCallbackF( &collectShaderName ) );
		g_shaderSink = nullptr;
		g_shaderFilter.clear();

		QJsonArray names;
		for ( int i = offset; i < all.size() && names.size() < limit; ++i ){
			QJsonObject obj;
			obj["name"] = all[i];
			names.append( obj );
		}
		QJsonObject data;
		data["shaders"] = names;
		data["total"] = static_cast<double>( all.size() );
		if ( offset + names.size() < all.size() ){
			data["next_cursor"] = QString::number( offset + static_cast<int>( names.size() ) );
		}
		return okReply( data );
	}

	QJsonObject toolGetConsoleTail( const QJsonObject& args ){
		int lines = args["lines"].toInt( 200 );
		if ( lines < 1 ) lines = 1;
		if ( lines > 2000 ) lines = 2000;
		qint64 sinceSeq = static_cast<qint64>( args["since_seq"].toDouble( 0 ) );
		QJsonObject data;
		data["lines"] = m_log.tail( lines, sinceSeq );
		data["latest_seq"] = static_cast<double>( m_log.latestSeq() );
		return okReply( data );
	}

	QJsonObject toolGetUndoDepth( const QJsonObject& ){
		QJsonObject data;
		data["undo_depth"] = static_cast<double>( GlobalUndoSystem().size() );
		return okReply( data );
	}

	QJsonObject toolGetCamera( const QJsonObject& ){
		CamWnd* cam = ( g_pParentWnd != nullptr ) ? g_pParentWnd->GetCamWnd() : nullptr;
		if ( cam == nullptr ){
			return errReply( "precondition", "camera window is not available" );
		}
		QJsonObject data;
		data["origin"] = vec3Json( Camera_getOrigin( *cam ) );
		data["angles"] = vec3Json( Camera_getAngles( *cam ) );
		return okReply( data );
	}

	QJsonObject toolGetGridSize( const QJsonObject& ){
		QJsonObject data;
		data["grid_size"] = GetGridSize();
		data["snap_grid_size"] = GetSnapGridSize();
		return okReply( data );
	}

	QJsonObject toolListBuilds( const QJsonObject& ){
		QJsonArray builds;
		int index = 0;
		for ( const auto& [name, steps] : Build_listEntries() ){
			QJsonObject obj;
			obj["index"] = index++;
			obj["name"] = name.c_str();
			obj["step_count"] = static_cast<double>( steps );
			builds.append( obj );
		}
		QJsonObject data;
		data["builds"] = builds;
		return okReply( data );
	}

	QJsonObject toolGetWorldspawn( const QJsonObject& ){
		scene::Node* node = Map_GetWorldspawn( g_map );
		if ( node == nullptr ){
			return errReply( "not_found", "no worldspawn in the current map" );
		}
		class Finder : public scene::Graph::Walker {
		public:
			scene::Node* wanted = nullptr;
			mutable scene::Instance* found = nullptr;
			bool pre( const scene::Path& path, scene::Instance& instance ) const override {
				if ( &path.top().get() == wanted ){
					found = &instance;
					return false;
				}
				return true;
			}
		} finder;
		finder.wanted = node;
		GlobalSceneGraph().traverse( finder );
		if ( finder.found == nullptr ){
			return errReply( "not_found", "worldspawn instance not found in scene graph" );
		}
		QJsonObject data = describeInstance( *finder.found );
		if ( Entity* entity = Node_getEntity( finder.found->path().top() ) ){
			class KVCollector : public Entity::Visitor {
			public:
				mutable QJsonObject kv;
				void visit( const char* key, const char* value ) override {
					kv[key] = value;
				}
			} collector;
			entity->forEachKeyValue( collector );
			data["keyvalues"] = collector.kv;
		}
		return okReply( data );
	}

	QJsonObject toolListCommands( const QJsonObject& ){
		QJsonArray commands;
		const auto& policy = commandPolicy();
		struct ListCtx {
			QJsonArray* commands;
			const std::map<QString, CommandPolicyEntry>* policy;
			const char* kind;
		};
		const auto lister = []( const char* name, const QKeySequence& accel, void* data ){
			auto* ctx = static_cast<ListCtx*>( data );
			QJsonObject obj;
			obj["name"] = name;
			obj["kind"] = ctx->kind;
			if ( !accel.isEmpty() ){
				obj["accelerator"] = accel.toString();
			}
			const auto pit = ctx->policy->find( name );
			obj["callable"] = pit != ctx->policy->end();
			if ( pit != ctx->policy->end() ){
				obj["mutating"] = pit->second.mutating;
			}
			ctx->commands->append( obj );
		};
		ListCtx ctx{ &commands, &policy, "command" };
		GlobalCommands_foreach( lister, &ctx );
		ctx.kind = "toggle";
		GlobalToggles_foreach( lister, &ctx );
		ctx.kind = "keyevent";
		GlobalKeyEvents_foreach( lister, &ctx );
		QJsonObject data;
		data["commands"] = commands;
		data["total"] = static_cast<double>( commands.size() );
		data["allowlisted"] = static_cast<double>( policy.size() );
		return okReply( data );
	}

	QJsonObject toolUndo( const QJsonObject& ){
		if ( GlobalUndoSystem().size() == 0 ){
			return errReply( "precondition", "nothing to undo" );
		}
		GlobalUndoSystem().undo();
		QJsonObject data;
		data["undo_depth"] = static_cast<double>( GlobalUndoSystem().size() );
		return okReply( data, "Undid last operation" );
	}

	QJsonObject toolRedo( const QJsonObject& ){
		GlobalUndoSystem().redo();
		QJsonObject data;
		data["undo_depth"] = static_cast<double>( GlobalUndoSystem().size() );
		return okReply( data, "Redid operation" );
	}

	QJsonObject toolExecuteCommand( const QJsonObject& args ){
		const QString name = args["name"].toString();
		if ( name.isEmpty() ){
			return errReply( "invalid_args", "name is required" );
		}
		const auto& policy = commandPolicy();
		const auto pit = policy.find( name );
		if ( pit == policy.end() ){
			if ( GlobalCommand_exists( name.toLatin1().constData() ) ){
				return errReply( "precondition",
					QStringLiteral( "command is not on the MCP allowlist: %1" ).arg( name ),
					QStringLiteral( "%1 commands are allowlisted; call list_commands to see which are callable" ).arg( policy.size() ) );
			}
			return errReply( "not_found", QStringLiteral( "unknown command: %1" ).arg( name ) );
		}
		GlobalCommands_find( name.toLatin1().constData() ).m_callback();
		QJsonObject data;
		data["executed"] = name;
		data["mutating"] = pit->second.mutating;
		return okReply( data, QStringLiteral( "Executed %1" ).arg( name ) );
	}

	// --- Phase 2: undo / selection -------------------------------------------

	QJsonObject toolClearUndo( const QJsonObject& args ){
		if ( !args["confirm"].toBool( false ) ){
			return errReply( "precondition", "clear_undo requires confirm:true" );
		}
		GlobalUndoSystem().clear();
		QJsonObject data;
		data["undo_depth"] = 0;
		return okReply( data, "Undo history cleared" );
	}

	QJsonObject toolSelectInstance( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		const QString mode = args["mode"].toString( "set" );
		const bool clear = args["clear"].toBool( false );
		SelectionSystem& sel = GlobalSelectionSystem();
		if ( mode == QLatin1String( "set" ) || clear ){
			sel.setSelectedAll( false );
			sel.setSelectedAllComponents( false );
		}
		bool selected = true;
		if ( mode == QLatin1String( "remove" ) ){
			selected = false;
		} else if ( mode == QLatin1String( "toggle" ) ){
			selected = !instance->isSelected();
		}
		Instance_setSelected( *instance, selected );
		SceneChangeNotify();
		QJsonObject data;
		data["handle"] = args["handle"].toString().isEmpty() ? registerHandle( *instance ) : args["handle"].toString();
		data["selected"] = selected;
		return okReply( data );
	}

	QJsonObject toolSelectByKeyValue( const QJsonObject& args ){
		const QString key = args["key"].toString();
		if ( key.isEmpty() ){
			return errReply( "invalid_args", "key is required" );
		}
		const QByteArray keyBytes = key.toLatin1();
		if ( args.contains( "value" ) && args["value"].isString() ){
			const QByteArray valueBytes = args["value"].toString().toLatin1();
			Select_EntitiesByKeyValue( keyBytes.constData(), valueBytes.constData() );
		} else {
			Select_EntitiesByKeyValue( keyBytes.constData(), nullptr );
		}
		QJsonObject data;
		data["selected"] = static_cast<double>( GlobalSelectionSystem().countSelected() );
		return okReply( data );
	}

	QJsonObject toolSelectByShader( const QJsonObject& args ){
		const QString shader = args["shader"].toString();
		if ( shader.isEmpty() ){
			return errReply( "invalid_args", "shader is required" );
		}
		GlobalSelectionSystem().setSelectedAll( false );
		const QByteArray shaderBytes = shader.toLatin1();
		if ( args["faces"].toBool( false ) ){
			Select_FacesAndPatchesByShader( shaderBytes.constData() );
		} else {
			Scene_BrushPatchSelectByShader( shaderBytes.constData() );
		}
		QJsonObject data;
		data["selected"] = static_cast<double>( GlobalSelectionSystem().countSelected() );
		data["selected_components"] = static_cast<double>( GlobalSelectionSystem().countSelectedComponents() );
		return okReply( data );
	}

	QJsonObject toolSelectFaces( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		BrushInstance* brushInstance = Instance_getBrush( *instance );
		if ( brushInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a brush" );
		}
		ComponentSelectionTestable* testable = Instance_getComponentSelectionTestable( *instance );
		if ( testable == nullptr ){
			return errReply( "precondition", "brush does not support component selection" );
		}
		std::vector<unsigned char> faceState;
		testable->exportComponentSelection( SelectionSystem::eFace, faceState );
		const QJsonArray indices = args["face_indices"].toArray();
		std::vector<unsigned char> wanted( faceState.size(), 0 );
		for ( const QJsonValue& value : indices ){
			const int index = value.toInt( -1 );
			if ( index < 0 || static_cast<std::size_t>( index ) >= faceState.size() ){
				return errReply( "invalid_args",
					QStringLiteral( "face index %1 out of range (brush has %2 faces)" ).arg( index ).arg( faceState.size() ) );
			}
			wanted[static_cast<std::size_t>( index )] = 1;
		}
		const bool add = args["add"].toBool( false );
		SelectionSystem& sel = GlobalSelectionSystem();
		if ( !add ){
			sel.setSelectedAll( false );
			sel.setSelectedAllComponents( false );
		}
		Instance_setSelected( *instance, true );
		sel.SetMode( SelectionSystem::eComponent );
		sel.SetComponentMode( SelectionSystem::eFace );
		if ( !add ){
			testable->setSelectedComponents( false, SelectionSystem::eFace );
		}
		testable->importComponentSelection( SelectionSystem::eFace, wanted );
		SceneChangeNotify();
		QJsonObject data;
		data["handle"] = registerHandle( *instance );
		data["faces"] = static_cast<double>( faceState.size() );
		data["selected_faces"] = indices.size();
		return okReply( data );
	}

	QJsonObject toolClearSelection( const QJsonObject& ){
		SelectionSystem& sel = GlobalSelectionSystem();
		sel.setSelectedAllComponents( false );
		sel.setSelectedAll( false );
		SceneChangeNotify();
		return okReply( QJsonObject{} );
	}

	QJsonObject toolSelectAll( const QJsonObject& ){
		GlobalSelectionSystem().setSelectedAll( true );
		SceneChangeNotify();
		QJsonObject data;
		data["selected"] = static_cast<double>( GlobalSelectionSystem().countSelected() );
		return okReply( data );
	}

	QJsonObject toolSetSelectionMode( const QJsonObject& args ){
		const QString mode = args["mode"].toString();
		SelectionSystem& sel = GlobalSelectionSystem();
		if ( mode == QLatin1String( "entity" ) ){
			sel.SetMode( SelectionSystem::eEntity );
		} else if ( mode == QLatin1String( "primitive" ) ){
			sel.SetMode( SelectionSystem::ePrimitive );
			sel.SetComponentMode( SelectionSystem::eDefault );
		} else if ( mode == QLatin1String( "component" ) ){
			if ( sel.countSelected() == 0 ){
				return errReply( "precondition", "component mode requires a non-empty selection" );
			}
			const QString compMode = args["component_mode"].toString( "face" );
			sel.SetMode( SelectionSystem::eComponent );
			if ( compMode == QLatin1String( "vertex" ) ){
				sel.SetComponentMode( SelectionSystem::eVertex );
			} else if ( compMode == QLatin1String( "edge" ) ){
				sel.SetComponentMode( SelectionSystem::eEdge );
			} else if ( compMode == QLatin1String( "face" ) || compMode == QLatin1String( "default" ) ){
				sel.SetComponentMode( compMode == QLatin1String( "face" ) ? SelectionSystem::eFace : SelectionSystem::eDefault );
			} else {
				return errReply( "invalid_args", QStringLiteral( "unknown component_mode: %1" ).arg( compMode ) );
			}
		} else {
			return errReply( "invalid_args", QStringLiteral( "unknown mode: %1" ).arg( mode ) );
		}
		SceneChangeNotify();
		QJsonObject data;
		data["mode"] = modeName( sel.Mode() );
		data["component_mode"] = componentModeName( sel.ComponentMode() );
		return okReply( data );
	}

	// --- Phase 2: entities -----------------------------------------------------

	QJsonObject toolCreateEntity( const QJsonObject& args, bool brushEntity ){
		const QString classname = args["classname"].toString();
		if ( classname.isEmpty() ){
			return errReply( "invalid_args", "classname is required" );
		}
		QJsonObject errorReply;
		scene::Instance* parent = resolveParent( args, errorReply );
		if ( args.contains( "parent" ) && parent == nullptr ){
			return errorReply;
		}

		const QByteArray classBytes = classname.toLatin1();
		EntityClass* eclass = GlobalEntityClassManager().findOrInsert( classBytes.constData(), brushEntity );
		if ( brushEntity && eclass->fixedsize ){
			return errReply( "precondition",
				QStringLiteral( "%1 is a fixed-size (point) entity class and cannot hold brushes" ).arg( classname ) );
		}
		if ( !brushEntity && !eclass->fixedsize && !eclass->miscmodel_is ){
			// Creating a group entity through create_entity would insert an
			// empty container; point the caller at create_brush_entity.
			return errReply( "precondition",
				QStringLiteral( "%1 is a brush (container) entity class; use create_brush_entity" ).arg( classname ) );
		}

		Vector3 origin( 0, 0, 0 );
		const bool haveOrigin = args.contains( "origin" );
		if ( haveOrigin && !vec3FromJson( args["origin"], origin ) ){
			return errReply( "invalid_args", "origin must be an array of 3 finite numbers" );
		}

		QJsonObject result = withUndo( brushEntity ? McpTools::kCreateBrushEntity : McpTools::kCreateEntity, [&]() -> QJsonObject {
			NodeSmartReference node( GlobalEntityCreator().createEntity( eclass ) );
			scene::Node* insertUnder = nullptr;
			if ( parent != nullptr && brushEntity ){
				// Brush entities live at the root like all entities; the
				// parent only matters for nested groups. Default (worldspawn
				// or none) -> root.
				insertUnder = &GlobalSceneGraph().root();
				const Entity* parentEntity = Node_getEntity( parent->path().top() );
				if ( parentEntity != nullptr && parentEntity->getClassName() != QLatin1String( "worldspawn" ) &&
				     Node_getTraversable( parent->path().top() ) != nullptr ){
					insertUnder = &parent->path().top().get();
				}
			} else {
				insertUnder = &GlobalSceneGraph().root();
			}
			Node_getTraversable( *insertUnder )->insert( node );

			scene::Path path( makeReference( GlobalSceneGraph().root() ) );
			path.push( makeReference( node.get() ) );
			// Nested case: rebuild path against the actual parent chain.
			if ( insertUnder != &GlobalSceneGraph().root() && parent != nullptr ){
				path = parent->path();
				path.push( makeReference( node.get() ) );
			}
			scene::Instance* instance = GlobalSceneGraph().find( path );
			QJsonObject data;
			if ( instance != nullptr ){
				data = describeInstance( *instance );
				if ( eclass->fixedsize || haveOrigin ){
					if ( Transformable* transform = Instance_getTransformable( *instance ) ){
						transform->setType( TRANSFORM_PRIMITIVE );
						transform->setTranslation( origin );
						transform->freezeTransform();
					}
				}
			}
			if ( Entity* entity = Node_getEntity( node.get() ) ){
				if ( args["kv"].isObject() ){
					const QJsonObject kv = args["kv"].toObject();
					for ( auto it = kv.begin(); it != kv.end(); ++it ){
						entity->setKeyValue( it.key().toLatin1().constData(), it.value().toVariant().toString().toLatin1().constData() );
					}
				}
				if ( instance != nullptr ){
					data = describeInstance( *instance );
					class KVCollector : public Entity::Visitor {
					public:
						mutable QJsonObject kv;
						void visit( const char* key, const char* value ) override {
							kv[key] = value;
						}
					} collector;
					entity->forEachKeyValue( collector );
					data["keyvalues"] = collector.kv;
				}
			}
			SceneChangeNotify();
			return std::move( data );
		} );

		return okReply( result );
	}

	QJsonObject toolSetEntityKeyvalues( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		Entity* entity = Node_getEntity( instance->path().top() );
		if ( entity == nullptr ){
			return errReply( "precondition", "handle does not refer to an entity" );
		}
		QJsonObject data = withUndo( McpTools::kSetEntityKeyvalues, [&]() -> QJsonObject {
			if ( args["kv"].isObject() ){
				const QJsonObject kv = args["kv"].toObject();
				for ( auto it = kv.begin(); it != kv.end(); ++it ){
					entity->setKeyValue( it.key().toLatin1().constData(), it.value().toVariant().toString().toLatin1().constData() );
				}
			}
			for ( const QJsonValue& key : args["remove_keys"].toArray() ){
				entity->setKeyValue( key.toString().toLatin1().constData(), "" );
			}
			SceneChangeNotify();
			class KVCollector : public Entity::Visitor {
			public:
				mutable QJsonObject kv;
				void visit( const char* key, const char* value ) override {
					kv[key] = value;
				}
			} collector;
			entity->forEachKeyValue( collector );
			QJsonObject out;
			out["handle"] = registerHandle( *instance );
			out["keyvalues"] = collector.kv;
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolSetEntityClassname( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		if ( Node_getEntity( instance->path().top() ) == nullptr ){
			return errReply( "precondition", "handle does not refer to an entity" );
		}
		const QString classname = args["classname"].toString();
		if ( classname.isEmpty() ){
			return errReply( "invalid_args", "classname is required" );
		}
		const scene::Path targetPath = instance->path();
		GlobalSelectionSystem().setSelectedAll( false );
		Instance_setSelected( *instance, true );
		Scene_EntitySetClassname_Selected( classname.toLatin1().constData() );
		QJsonObject data;
		data["classname"] = classname;
		if ( scene::Instance* found = GlobalSceneGraph().find( targetPath ) ){
			data = describeInstance( *found );
		} else {
			data["note"] = "entity was converted; re-query with query_scene for the new handle";
		}
		return okReply( data );
	}

	QJsonObject toolConnectEntities( const QJsonObject& args ){
		QJsonObject errorReply;
		QJsonObject sourceArgs;
		sourceArgs["handle"] = args["source"].toString();
		scene::Instance* source = resolveTarget( sourceArgs, errorReply );
		if ( source == nullptr ){
			return errorReply;
		}
		QJsonObject targetArgs;
		targetArgs["handle"] = args["target"].toString();
		scene::Instance* target = resolveTarget( targetArgs, errorReply );
		if ( target == nullptr ){
			return errorReply;
		}
		if ( Node_getEntity( source->path().top() ) == nullptr || Node_getEntity( target->path().top() ) == nullptr ){
			return errReply( "precondition", "source and target must both be entities" );
		}
		const scene::Path sourcePath = source->path();
		const scene::Path targetPath = target->path();
		const int index = args["index"].toInt( 0 );
		QJsonObject data = withUndo( McpTools::kConnectEntities, [&]() -> QJsonObject {
			GlobalEntityCreator().connectEntities( sourcePath, targetPath, index );
			SceneChangeNotify();
			QJsonObject out;
			out["source"] = registerHandle( *source );
			out["target"] = registerHandle( *target );
			out["index"] = index;
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolSetSpawnflags( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		Entity* entity = Node_getEntity( instance->path().top() );
		if ( entity == nullptr ){
			return errReply( "precondition", "handle does not refer to an entity" );
		}
		int bits = 0;
		if ( args.contains( "bits" ) ){
			bits = args["bits"].toInt( 0 );
		} else {
			const EntityClass& eclass = entity->getEntityClass();
			for ( const QJsonValue& nameValue : args["names"].toArray() ){
				const QString name = nameValue.toString();
				int bit = -1;
				for ( int i = 0; i < MAX_FLAGS; ++i ){
					if ( name.compare( eclass.flagnames[i], Qt::CaseInsensitive ) == 0 ){
						bit = i;
						break;
					}
				}
				if ( bit < 0 ){
					return errReply( "invalid_args", QStringLiteral( "unknown spawnflag name: %1" ).arg( name ) );
				}
				bits |= ( 1 << bit );
			}
		}
		QJsonObject data = withUndo( McpTools::kSetSpawnflags, [&]() -> QJsonObject {
			entity->setKeyValue( "spawnflags", QString::number( bits ).toLatin1().constData() );
			SceneChangeNotify();
			QJsonObject out;
			out["handle"] = registerHandle( *instance );
			out["spawnflags"] = bits;
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolDeleteInstances( const QJsonObject& args ){
		const QJsonArray handles = args["handles"].toArray();
		if ( handles.isEmpty() ){
			return errReply( "invalid_args", "handles must be a non-empty array" );
		}
		struct ToDelete {
			scene::Path path;
			scene::Instance* instance;
		};
		QVector<ToDelete> targets;
		for ( const QJsonValue& handleValue : handles ){
			QString error;
			scene::Instance* instance = resolveHandle( handleValue.toString(), error );
			if ( instance == nullptr ){
				return errReply( "stale_handle", error, "call get_selected or query_scene to refresh handles" );
			}
			if ( Entity* entity = Node_getEntity( instance->path().top() ) ){
				if ( entity->getClassName() == QLatin1String( "worldspawn" ) ){
					return errReply( "precondition", "refusing to delete worldspawn" );
				}
			}
			targets.push_back( { instance->path(), instance } );
		}
		// Deepest paths first; skip descendants of already-deleted ancestors.
		std::sort( targets.begin(), targets.end(), []( const ToDelete& a, const ToDelete& b ){
			return a.path.size() > b.path.size();
		} );
		QJsonObject data = withUndo( McpTools::kDeleteInstances, [&]() -> QJsonObject {
			QVector<scene::Path> deletedPaths;
			for ( const ToDelete& target : targets ){
				bool covered = false;
				for ( const scene::Path& deleted : deletedPaths ){
					if ( target.path.size() > deleted.size() ){
						// prefix check via iterators
						auto a = target.path.begin();
						auto b = deleted.begin();
						bool prefix = true;
						for ( ; b != deleted.end(); ++a, ++b ){
							if ( &a->get() != &b->get() ){
								prefix = false;
								break;
							}
						}
						if ( prefix ){
							covered = true;
							break;
						}
					}
				}
				if ( covered ){
					continue;
				}
				if ( GlobalSceneGraph().find( target.path ) == target.instance ){
					Path_deleteTop( target.path );
					deletedPaths.push_back( target.path );
				}
			}
			SceneChangeNotify();
			QJsonObject out;
			out["deleted"] = static_cast<double>( deletedPaths.size() );
			return out;
		} );
		// No generation bump: deleted handles fail find() validation on next
		// use; all other handles stay valid (plan §5.1).
		return okReply( data );
	}

	QJsonObject toolDuplicateInstances( const QJsonObject& args ){
		const QJsonArray handles = args["handles"].toArray();
		if ( handles.isEmpty() ){
			return errReply( "invalid_args", "handles must be a non-empty array" );
		}
		QVector<scene::Instance*> targets;
		for ( const QJsonValue& handleValue : handles ){
			QString error;
			scene::Instance* instance = resolveHandle( handleValue.toString(), error );
			if ( instance == nullptr ){
				return errReply( "stale_handle", error, "call get_selected or query_scene to refresh handles" );
			}
			targets.push_back( instance );
		}
		GlobalSelectionSystem().setSelectedAll( false );
		for ( scene::Instance* instance : targets ){
			Instance_setSelected( *instance, true );
		}
		// Editor's own clone (self-undoing); clones end up selected.
		GlobalCommands_find( "CloneSelection" ).m_callback();
		Vector3 offset;
		const bool haveOffset = args.contains( "offset" );
		if ( haveOffset && !vec3FromJson( args["offset"], offset ) ){
			return errReply( "invalid_args", "offset must be an array of 3 finite numbers" );
		}
		if ( haveOffset ){
			withUndo( McpTools::kDuplicateInstances, [&]() -> QJsonObject {
				GlobalSelectionSystem().translateSelected( offset );
				return QJsonObject{};
			} );
		}
		QJsonArray clones;
		class CloneCollector : public SelectionSystem::Visitor {
		public:
			Bridge* bridge = nullptr;
			mutable QJsonArray out;
			void visit( scene::Instance& instance ) const override {
				out.append( bridge->describeInstance( instance ) );
			}
		} collector;
		collector.bridge = this;
		GlobalSelectionSystem().foreachSelected( collector );
		QJsonObject data;
		data["clones"] = collector.out;
		return okReply( data );
	}

	// --- Phase 2: brushes, patches, geometry -----------------------------------

	scene::Instance* insertNodeInstance( scene::Node& node, scene::Instance* parentEntity ){
		scene::Node* parentNode = ( parentEntity != nullptr )
			? &parentEntity->path().top().get()
			: &Map_FindOrInsertWorldspawn( g_map );
		Node_getTraversable( *parentNode )->insert( node );
		scene::Path path;
		if ( parentEntity != nullptr ){
			path = parentEntity->path();
		} else {
			path.push( makeReference( GlobalSceneGraph().root() ) );
			path.push( makeReference( *parentNode ) );
		}
		path.push( makeReference( node ) );
		return GlobalSceneGraph().find( path );
	}

	QJsonObject insertBrushNode( scene::Node& node, scene::Instance* parentEntity ){
		scene::Instance* instance = insertNodeInstance( node, parentEntity );
		SceneChangeNotify();
		return instance != nullptr ? describeInstance( *instance ) : QJsonObject{};
	}

	QJsonObject toolCreateBrushCuboid( const QJsonObject& args ){
		Vector3 mins, maxs;
		if ( !vec3FromJson( args["mins"], mins ) || !vec3FromJson( args["maxs"], maxs ) ){
			return errReply( "invalid_args", "mins and maxs must be arrays of 3 finite numbers" );
		}
		for ( int i = 0; i < 3; ++i ){
			if ( !( mins[i] < maxs[i] ) ){
				return errReply( "invalid_args", "mins must be component-wise smaller than maxs" );
			}
		}
		const QString shader = args["shader"].toString( "common/caulk" );
		if ( !shaderKnown( shader ) ){
			return errReply( "not_found", QStringLiteral( "unknown shader: %1" ).arg( shader ),
				"call search_shaders to find a valid shader name" );
		}
		QJsonObject errorReply;
		scene::Instance* parent = resolveParent( args, errorReply );
		if ( args.contains( "parent" ) && parent == nullptr ){
			return errorReply;
		}
		const QByteArray shaderBytes = shader.toLatin1();
		QJsonObject data = withUndo( McpTools::kCreateBrushCuboid, [&]() -> QJsonObject {
			NodeSmartReference node( GlobalBrushCreator().createBrush() );
			Brush* brush = Node_getBrush( node.get() );
			Brush_ConstructCuboid( *brush, aabb_for_minmax( mins, maxs ), shaderBytes.constData(), TextureProjection() );
			return insertBrushNode( node.get(), parent );
		} );
		return okReply( data, QStringLiteral( "Created brush %1" ).arg( data["handle"].toString() ) );
	}

	QJsonObject toolCreateBrushFromPlanes( const QJsonObject& args ){
		const QJsonArray planes = args["planes"].toArray();
		if ( planes.size() < 4 ){
			return errReply( "invalid_args", "a brush needs at least 4 planes" );
		}
		const QString singleShader = args["shader"].toString( "common/caulk" );
		const QJsonArray shaders = args["shaders"].toArray();
		struct PlaneSpec {
			DoubleVector3 points[3];
			QString shader;
		};
		QVector<PlaneSpec> specs;
		for ( int i = 0; i < planes.size(); ++i ){
			const QJsonArray plane = planes[i].toArray();
			if ( plane.size() != 3 ){
				return errReply( "invalid_args", QStringLiteral( "plane %1 must have exactly 3 points" ).arg( i ) );
			}
			PlaneSpec spec;
			for ( int p = 0; p < 3; ++p ){
				Vector3 v;
				if ( !vec3FromJson( plane[p], v ) ){
					return errReply( "invalid_args", QStringLiteral( "plane %1 point %2 must be 3 finite numbers" ).arg( i ).arg( p ) );
				}
				spec.points[p] = DoubleVector3( v[0], v[1], v[2] );
			}
			spec.shader = ( i < shaders.size() && shaders[i].isString() ) ? shaders[i].toString() : singleShader;
			if ( !shaderKnown( spec.shader ) ){
				return errReply( "not_found", QStringLiteral( "unknown shader: %1" ).arg( spec.shader ) );
			}
			specs.push_back( spec );
		}
		QJsonObject errorReply;
		scene::Instance* parent = resolveParent( args, errorReply );
		if ( args.contains( "parent" ) && parent == nullptr ){
			return errorReply;
		}
		QJsonObject data = withUndo( McpTools::kCreateBrushFromPlanes, [&]() -> QJsonObject {
			NodeSmartReference node( GlobalBrushCreator().createBrush() );
			Brush* brush = Node_getBrush( node.get() );
			brush->clear();
			for ( const PlaneSpec& spec : specs ){
				brush->addPlane( spec.points[0], spec.points[1], spec.points[2],
					spec.shader.toLatin1().constData(), TextureProjection() );
			}
			return insertBrushNode( node.get(), parent );
		} );
		return okReply( data );
	}

	QJsonObject toolCreatePatch( const QJsonObject& args ){
		Vector3 mins, maxs;
		if ( !vec3FromJson( args["mins"], mins ) || !vec3FromJson( args["maxs"], maxs ) ){
			return errReply( "invalid_args", "mins and maxs must be arrays of 3 finite numbers" );
		}
		const QString prefabName = args["prefab"].toString();
		EPatchPrefab prefab;
		if ( prefabName == QLatin1String( "plane" ) ) prefab = EPatchPrefab::Plane;
		else if ( prefabName == QLatin1String( "bevel" ) ) prefab = EPatchPrefab::Bevel;
		else if ( prefabName == QLatin1String( "endcap" ) ) prefab = EPatchPrefab::EndCap;
		else if ( prefabName == QLatin1String( "cylinder" ) ) prefab = EPatchPrefab::Cylinder;
		else if ( prefabName == QLatin1String( "cone" ) ) prefab = EPatchPrefab::Cone;
		else if ( prefabName == QLatin1String( "sphere" ) ) prefab = EPatchPrefab::Sphere;
		else if ( prefabName == QLatin1String( "exact" ) ) prefab = EPatchPrefab::ExactCylinder;
		else {
			return errReply( "invalid_args",
				QStringLiteral( "unknown prefab: %1 (plane|bevel|endcap|cylinder|cone|sphere|exact)" ).arg( prefabName ) );
		}
		const QString shader = args["shader"].toString( "common/caulk" );
		if ( !shaderKnown( shader ) ){
			return errReply( "not_found", QStringLiteral( "unknown shader: %1" ).arg( shader ) );
		}
		QJsonObject errorReply;
		scene::Instance* parent = resolveParent( args, errorReply );
		if ( args.contains( "parent" ) && parent == nullptr ){
			return errorReply;
		}
		const int axis = args["axis"].toInt( 2 );
		const std::size_t width = static_cast<std::size_t>( qMax( 2, args["width"].toInt( 3 ) ) );
		const std::size_t height = static_cast<std::size_t>( qMax( 2, args["height"].toInt( 3 ) ) );
		const QByteArray shaderBytes = shader.toLatin1();
		// Prefab construction divides by extents: expand zero extents like
		// PatchCreator_getBounds does for the workzone.
		Vector3 patchMaxs = maxs;
		for ( int i = 0; i < 3; ++i ){
			if ( patchMaxs[i] <= mins[i] ){
				patchMaxs[i] = mins[i] + 8;
			}
		}
		if ( g_patchCreator == nullptr ){
			return errReply( "precondition", "patch creator is not available in this game configuration" );
		}
		QJsonObject data = withUndo( McpTools::kCreatePatch, [&]() -> QJsonObject {
			// g_patchCreator (not the generic module table): the editor
			// selects the per-game creator implementation there; the module
			// table can resolve to an uninitialised creator for other games.
			NodeSmartReference node( g_patchCreator->createPatch() );
			Patch* patch = Node_getPatch( node.get() );
			// Editor order (Scene_PatchConstructPrefab): insert first, then
			// shader + prefab construction on the instanced patch.
			scene::Instance* instance = insertNodeInstance( node.get(), parent );
			patch->SetShader( shaderBytes.constData() );
			patch->ConstructPrefab( aabb_for_minmax( mins, patchMaxs ), prefab, axis, width, height );
			patch->controlPointsChanged();
			SceneChangeNotify();
			return instance != nullptr ? describeInstance( *instance ) : QJsonObject{};
		} );
		return okReply( data, QStringLiteral( "Created patch %1" ).arg( data["handle"].toString() ) );
	}

	QJsonObject toolTransformSelection( const QJsonObject& args ){
		SelectionSystem& sel = GlobalSelectionSystem();
		if ( sel.countSelected() == 0 && sel.countSelectedComponents() == 0 ){
			return errReply( "precondition", "nothing is selected" );
		}
		const bool hasTranslate = args.contains( "translate" );
		const bool hasRotate = args.contains( "rotate" );
		const bool hasScale = args.contains( "scale" );
		if ( !hasTranslate && !hasRotate && !hasScale ){
			return errReply( "invalid_args", "one of translate, rotate, scale is required" );
		}
		Vector3 translation( 0, 0, 0 );
		if ( hasTranslate && !vec3FromJson( args["translate"], translation ) ){
			return errReply( "invalid_args", "translate must be an array of 3 finite numbers" );
		}
		Quaternion rotation;
		bool haveRotation = false;
		if ( hasRotate ){
			const QJsonObject rot = args["rotate"].toObject();
			if ( rot.contains( "axis" ) ){
				Vector3 axis;
				if ( !vec3FromJson( rot["axis"], axis ) ){
					return errReply( "invalid_args", "rotate.axis must be an array of 3 finite numbers" );
				}
				const double len = std::sqrt( axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2] );
				if ( len < 1e-9 ){
					return errReply( "invalid_args", "rotate.axis must not be zero" );
				}
				axis = Vector3( static_cast<float>( axis[0] / len ), static_cast<float>( axis[1] / len ), static_cast<float>( axis[2] / len ) );
				const double angleDeg = rot["angle_deg"].toDouble( 0 );
				rotation = quaternion_for_axisangle( axis, angleDeg * 3.14159265358979323846 / 180.0 );
				haveRotation = true;
			} else if ( rot.contains( "angles_deg" ) ){
				Vector3 angles;
				if ( !vec3FromJson( rot["angles_deg"], angles ) ){
					return errReply( "invalid_args", "rotate.angles_deg must be an array of 3 finite numbers" );
				}
				const double k = 3.14159265358979323846 / 180.0;
				const Quaternion qx = quaternion_for_x( angles[0] * k );
				const Quaternion qy = quaternion_for_y( angles[1] * k );
				const Quaternion qz = quaternion_for_z( angles[2] * k );
				rotation = quaternion_multiplied_by_quaternion( qz, quaternion_multiplied_by_quaternion( qy, qx ) );
				haveRotation = true;
			} else {
				return errReply( "invalid_args", "rotate needs axis+angle_deg or angles_deg" );
			}
		}
		Vector3 scaling( 1, 1, 1 );
		bool haveScale = false;
		if ( hasScale ){
			const QJsonValue scaleValue = args["scale"];
			if ( scaleValue.isDouble() ){
				scaling = Vector3( static_cast<float>( scaleValue.toDouble() ),
				                    static_cast<float>( scaleValue.toDouble() ),
				                    static_cast<float>( scaleValue.toDouble() ) );
				haveScale = true;
			} else if ( vec3FromJson( scaleValue, scaling ) ){
				haveScale = true;
			} else {
				return errReply( "invalid_args", "scale must be a number or [sx,sy,sz]" );
			}
			for ( int i = 0; i < 3; ++i ){
				if ( scaling[i] == 0 || !finiteNumber( scaling[i] ) ){
					return errReply( "invalid_args", "scale factors must be finite and non-zero" );
				}
			}
		}
		QJsonObject data = withUndo( McpTools::kTransformSelection, [&]() -> QJsonObject {
			if ( hasTranslate ){
				sel.translateSelected( translation );
			}
			if ( haveRotation ){
				sel.rotateSelected( rotation );
			}
			if ( haveScale ){
				sel.scaleSelected( scaling );
			}
			SceneChangeNotify();
			QJsonObject out;
			out["selected"] = static_cast<double>( sel.countSelected() );
			out["selected_components"] = static_cast<double>( sel.countSelectedComponents() );
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolCsg( const QJsonObject&, const char* toolName ){
		std::size_t brushes = 0, patches = 0, entities = 0;
		GlobalSelectionSystem().countSelectedStuff( brushes, patches, entities );
		if ( brushes < 2 ){
			return errReply( "precondition",
				QStringLiteral( "CSG requires at least 2 selected brushes (selected brushes: %1)" ).arg( brushes ) );
		}
		if ( std::string( toolName ) == McpTools::kCsgSubtract ){
			CSG_Subtract();
		} else if ( std::string( toolName ) == McpTools::kCsgMerge ){
			CSG_Merge();
		} else {
			CSG_Intersect();
		}
		QJsonObject data;
		data["tool"] = toolName;
		return okReply( data );
	}

	QJsonObject toolGetBrush( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		BrushInstance* brushInstance = Instance_getBrush( *instance );
		if ( brushInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a brush" );
		}
		class FaceCollector : public BrushVisitor {
		public:
			mutable QJsonArray faces;
			void visit( Face& face ) const override {
				QJsonObject obj;
				const PlanePoints& points = face.getPlane().getPlanePoints();
				QJsonArray planePts;
				for ( const DoubleVector3& p : points ){
					planePts.append( QJsonArray{ p[0], p[1], p[2] } );
				}
				obj["plane"] = planePts;
				obj["shader"] = face.GetShader();
				TextureProjection projection;
				face.GetTexdef( projection );
				obj["texdef"] = texdefJson( projection );
				ContentsFlagsValue flags;
				face.GetFlags( flags );
				obj["content_flags"] = static_cast<double>( flags.m_contentFlags );
				obj["detail"] = flags.m_specified;
				obj["index"] = static_cast<double>( faces.size() );
				faces.append( obj );
			}
		} collector;
		brushInstance->getBrush().forEachFace( collector );
		QJsonObject data = describeInstance( *instance );
		data["faces"] = collector.faces;
		return okReply( data );
	}

	QJsonObject toolGetPatch( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		PatchInstance* patchInstance = Instance_getPatch( *instance );
		if ( patchInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a patch" );
		}
		Patch& patch = patchInstance->getPatch();
		QJsonObject data = describeInstance( *instance );
		data["shader"] = patch.GetShader();
		data["width"] = static_cast<double>( patch.getWidth() );
		data["height"] = static_cast<double>( patch.getHeight() );
		data["patchdef3"] = patch.m_patchDef3;
		data["subdivisions"] = QJsonObject{
			{ "x", static_cast<double>( patch.m_subdivisions_x ) },
			{ "y", static_cast<double>( patch.m_subdivisions_y ) },
		};
		QJsonArray rows;
		for ( std::size_t r = 0; r < patch.getHeight(); ++r ){
			QJsonArray row;
			for ( std::size_t c = 0; c < patch.getWidth(); ++c ){
				const PatchControl& ctrl = patch.ctrlAt( r, c );
				QJsonObject point;
				point["vertex"] = vec3Json( ctrl.m_vertex );
				point["texcoord"] = QJsonArray{ ctrl.m_texcoord[0], ctrl.m_texcoord[1] };
				row.append( point );
			}
			rows.append( row );
		}
		data["control_points"] = rows;
		return okReply( data );
	}

	QJsonObject toolSetPatchShader( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		PatchInstance* patchInstance = Instance_getPatch( *instance );
		if ( patchInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a patch" );
		}
		const QString shader = args["shader"].toString();
		if ( !shaderKnown( shader ) ){
			return errReply( "not_found", QStringLiteral( "unknown shader: %1" ).arg( shader ) );
		}
		const QByteArray shaderBytes = shader.toLatin1();
		QJsonObject data = withUndo( McpTools::kSetPatchShader, [&]() -> QJsonObject {
			patchInstance->getPatch().SetShader( shaderBytes.constData() );
			SceneChangeNotify();
			QJsonObject out;
			out["handle"] = registerHandle( *instance );
			out["shader"] = shader;
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolSetPatchSubdivisions( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		PatchInstance* patchInstance = Instance_getPatch( *instance );
		if ( patchInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a patch" );
		}
		const int x = args["x"].toInt( 0 );
		const int y = args["y"].toInt( 0 );
		if ( x < 0 || x > 32 || y < 0 || y > 32 ){
			return errReply( "invalid_args", "subdivisions must be within 0..32 (0 = editor default)" );
		}
		const bool fixed = args["fixed"].toBool( true );
		QJsonObject data = withUndo( McpTools::kSetPatchSubdivisions, [&]() -> QJsonObject {
			Patch& patch = patchInstance->getPatch();
			patch.undoSave();
			patch.m_patchDef3 = fixed;
			patch.m_subdivisions_x = static_cast<std::size_t>( x );
			patch.m_subdivisions_y = static_cast<std::size_t>( y );
			SceneChangeNotify();
			Patch_textureChanged();
			patch.controlPointsChanged();
			QJsonObject out;
			out["handle"] = registerHandle( *instance );
			out["subdivisions"] = QJsonObject{
				{ "x", static_cast<double>( patch.m_subdivisions_x ) },
				{ "y", static_cast<double>( patch.m_subdivisions_y ) },
			};
			out["fixed"] = fixed;
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolValidateMap( const QJsonObject& ){
		QJsonArray issues;
		class ValidateWalker : public scene::Graph::Walker {
		public:
			Bridge* bridge = nullptr;
			mutable QJsonArray issues;
			mutable bool haveWorldspawn = false;
			bool pre( const scene::Path& path, scene::Instance& instance ) const override {
				const QString kind = bridge->instanceKind( instance );
				if ( kind == QLatin1String( "entity" ) ){
					Entity* entity = Node_getEntity( path.top() );
					if ( entity != nullptr && entity->getClassName() == QLatin1String( "worldspawn" ) ){
						haveWorldspawn = true;
					}
					if ( entity != nullptr && entity->isContainer() && entity->getClassName() != QLatin1String( "worldspawn" ) ){
						if ( bridge->childInstanceCount( instance ) == 0 ){
							QJsonObject issue;
							issue["type"] = "empty_container_entity";
							issue["message"] = QStringLiteral( "container entity %1 has no children" ).arg( entity->getClassName() );
							issue["handle"] = bridge->registerHandle( instance );
							issues.append( issue );
						}
					}
				} else if ( kind == QLatin1String( "brush" ) || kind == QLatin1String( "patch" ) ){
					Entity* parentEntity = ( path.size() > 1 ) ? Node_getEntity( path.parent() ) : nullptr;
					if ( parentEntity == nullptr || !parentEntity->isContainer() ){
						QJsonObject issue;
						issue["type"] = kind == QLatin1String( "brush" ) ? "brush_outside_container" : "patch_outside_container";
						issue["message"] = QStringLiteral( "%1 is not inside a container entity" ).arg( kind );
						issue["handle"] = bridge->registerHandle( instance );
						issues.append( issue );
					}
				}
				return true;
			}
		} walker;
		walker.bridge = this;
		GlobalSceneGraph().traverse( walker );
		if ( !walker.haveWorldspawn ){
			QJsonObject issue;
			issue["type"] = "missing_worldspawn";
			issue["message"] = "no worldspawn entity in the map";
			issues.append( issue );
		}
		QJsonObject data;
		data["valid"] = walker.haveWorldspawn && walker.issues.isEmpty();
		data["issues"] = walker.issues;
		return okReply( data );
	}

	// --- Phase 2: textures -----------------------------------------------------

	// Collects target faces: either handle (+faces) or the current face selection.
	struct FaceTarget {
		Face* face = nullptr;
	};

	QJsonObject forEachTargetFace( const QJsonObject& args, const std::function<void( Face&, BrushInstance* )>& fn,
	                               int& touched, PatchInstance** patchOut ){
		touched = 0;
		*patchOut = nullptr;
		QJsonObject errorReply;
		if ( args.contains( "handle" ) || args.contains( "path" ) ){
			QJsonObject err;
			scene::Instance* instance = resolveTarget( args, err );
			if ( instance == nullptr ){
				return err;
			}
			if ( BrushInstance* brushInstance = Instance_getBrush( *instance ) ){
				class FacePicker : public BrushVisitor {
				public:
					mutable int index = 0;
					QSet<int> wanted; // empty = all
					int touched = 0;
					std::function<void( Face& )> fn;
					void visit( Face& face ) const override {
						if ( wanted.isEmpty() || wanted.contains( index ) ){
							fn( face );
							const_cast<FacePicker*>( this )->touched++;
						}
						const_cast<FacePicker*>( this )->index++;
					}
				} picker;
				picker.fn = [&fn, brushInstance]( Face& face ){ fn( face, brushInstance ); };
				if ( args.contains( "faces" ) ){
					for ( const QJsonValue& v : args["faces"].toArray() ){
						picker.wanted.insert( v.toInt() );
					}
				}
				brushInstance->getBrush().forEachFace( picker );
				touched = picker.touched;
				return QJsonObject{};
			}
			if ( PatchInstance* patchInstance = Instance_getPatch( *instance ) ){
				*patchOut = patchInstance;
				return QJsonObject{};
			}
			return errReply( "precondition", "handle does not refer to a brush or patch" );
		}
		// Selection-based: selected faces (canonical g_SelectedFaceInstances
		// list), falling back to whole selected brushes/patches.
		g_SelectedFaceInstances.foreach( [&fn, &touched]( FaceInstance& faceInstance ){
			fn( faceInstance.getFace(), nullptr );
			++touched;
		} );
		if ( touched == 0 ){
			// No selected faces: fall back to all faces of selected brushes,
			// and the first selected patch (reported via patchOut).
			class WholeWalker : public SelectionSystem::Visitor {
			public:
				std::function<void( Face&, BrushInstance* )> fn;
				mutable int touched = 0;
				mutable PatchInstance* firstPatch = nullptr;
				void visit( scene::Instance& instance ) const override {
					if ( PatchInstance* patchInstance = Instance_getPatch( instance ) ){
						if ( firstPatch == nullptr ){
							firstPatch = patchInstance;
						}
						return;
					}
					BrushInstance* brushInstance = Instance_getBrush( instance );
					if ( brushInstance == nullptr ){
						return;
					}
					class AllFaces : public BrushVisitor {
					public:
						std::function<void( Face& )> fn;
						mutable int touched = 0;
						void visit( Face& face ) const override {
							fn( face );
							touched++;
						}
					} all;
					all.fn = [this, brushInstance]( Face& face ){ fn( face, brushInstance ); };
					brushInstance->getBrush().forEachFace( all );
					const_cast<WholeWalker*>( this )->touched += all.touched;
				}
			} whole;
			whole.fn = fn;
			GlobalSelectionSystem().foreachSelected( whole );
			touched = whole.touched;
			if ( *patchOut == nullptr ){
				*patchOut = whole.firstPatch;
			}
		}
		return QJsonObject{};
	}

	QJsonObject toolSetTexture( const QJsonObject& args ){
		const QString shader = args["shader"].toString();
		if ( shader.isEmpty() ){
			return errReply( "invalid_args", "shader is required" );
		}
		if ( !shaderKnown( shader ) ){
			return errReply( "not_found", QStringLiteral( "unknown shader: %1" ).arg( shader ) );
		}
		const QByteArray shaderBytes = shader.toLatin1();
		int touched = 0;
		PatchInstance* patchInstance = nullptr;
		QJsonObject data = withUndo( McpTools::kSetTexture, [&]() -> QJsonObject {
			QJsonObject out;
			if ( args.contains( "handle" ) || args.contains( "path" ) ){
				QJsonObject targetError;
				if ( scene::Instance* target = resolveTarget( args, targetError ) ){
#if MCP_HAS_TRISOUP
					if ( TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( *target ) ){
						if ( TriSoup* triSoup = Node_getTriSoup( target->path().top().get() ) ){
							triSoup->SetShader( shaderBytes.constData() );
							SceneChangeNotify();
							out["faces_touched"] = 1;
							out["shader"] = shader;
							out["kind"] = "trisoup";
							return out;
						}
					}
#endif
				}
			}
			QJsonObject err = forEachTargetFace( args,
				[&shaderBytes]( Face& face, BrushInstance* ){ face.SetShader( shaderBytes.constData() ); },
				touched, &patchInstance );
			if ( !err.isEmpty() ){
				out["__error"] = err;
				return out;
			}
			if ( patchInstance != nullptr ){
				patchInstance->getPatch().SetShader( shaderBytes.constData() );
				touched = 1;
			}
			SceneChangeNotify();
			out["faces_touched"] = touched;
			out["shader"] = shader;
			return out;
		} );
		if ( data.contains( "__error" ) ){
			return data["__error"].toObject();
		}
		return okReply( data );
	}

	QJsonObject toolGetTexture( const QJsonObject& args ){
		QJsonObject errorReply;
		if ( args.contains( "handle" ) || args.contains( "path" ) ){
			scene::Instance* instance = resolveTarget( args, errorReply );
			if ( instance == nullptr ){
				return errorReply;
			}
#if MCP_HAS_TRISOUP
			if ( TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( *instance ) ){
				if ( TriSoup* triSoup = Node_getTriSoup( instance->path().top().get() ) ){
					QJsonObject data;
					data["shader"] = QString::fromLatin1( triSoup->GetShader() );
					data["kind"] = "trisoup";
					return okReply( data );
				}
			}
#endif
			if ( PatchInstance* patchInstance = Instance_getPatch( *instance ) ){
				QJsonObject data;
				data["shader"] = patchInstance->getPatch().GetShader();
				data["kind"] = "patch";
				return okReply( data );
			}
			BrushInstance* brushInstance = Instance_getBrush( *instance );
			if ( brushInstance == nullptr ){
				return errReply( "precondition", "handle does not refer to a brush or patch" );
			}
			const int faceIndex = args["face"].toInt( 0 );
			class FaceGetter : public BrushVisitor {
			public:
				mutable int index = 0;
				mutable int wanted = 0;
				mutable QString shader;
				mutable TextureProjection texdef;
				mutable bool found = false;
				void visit( Face& face ) const override {
					if ( index == wanted ){
						shader = face.GetShader();
						TextureProjection projection;
						face.GetTexdef( projection );
						const_cast<FaceGetter*>( this )->texdef = projection;
						const_cast<FaceGetter*>( this )->found = true;
					}
					const_cast<FaceGetter*>( this )->index++;
				}
			} getter;
			getter.wanted = faceIndex;
			brushInstance->getBrush().forEachFace( getter );
			if ( !getter.found ){
				return errReply( "not_found", QStringLiteral( "face %1 out of range" ).arg( faceIndex ) );
			}
			QJsonObject data;
			data["shader"] = getter.shader;
			data["texdef"] = texdefJson( getter.texdef );
			data["face"] = faceIndex;
			data["kind"] = "brush";
			return okReply( data );
		}
		// Selection-based: first selected face, else first selected patch,
		// else first face of the first selected brush.
		QString shader;
		TextureProjection texdef;
		bool found = false;
		g_SelectedFaceInstances.foreach( [&shader, &texdef, &found]( FaceInstance& faceInstance ){
			if ( found ){
				return;
			}
			Face& face = faceInstance.getFace();
			shader = face.GetShader();
			TextureProjection projection;
			face.GetTexdef( projection );
			texdef = projection;
			found = true;
		} );
		if ( !found ){
			class Finder : public SelectionSystem::Visitor {
			public:
				mutable QString shader;
				mutable bool found = false;
				void visit( scene::Instance& instance ) const override {
					if ( found ){
						return;
					}
					if ( PatchInstance* patchInstance = Instance_getPatch( instance ) ){
						shader = patchInstance->getPatch().GetShader();
						found = true;
						return;
					}
					if ( BrushInstance* brushInstance = Instance_getBrush( instance ) ){
						class FirstFace : public BrushVisitor {
						public:
							Finder* owner = nullptr;
							mutable bool done = false;
							void visit( Face& face ) const override {
								if ( done ){
									return;
								}
								owner->shader = face.GetShader();
								owner->found = true;
								done = true;
							}
						} first;
						first.owner = const_cast<Finder*>( this );
						brushInstance->getBrush().forEachFace( first );
					}
				}
			} finder;
			GlobalSelectionSystem().foreachSelected( finder );
			shader = finder.shader;
			found = finder.found;
		}
		if ( !found ){
			return errReply( "precondition", "nothing selected and no handle given" );
		}
		QJsonObject data;
		data["shader"] = shader;
		data["texdef"] = texdefJson( texdef );
		return okReply( data );
	}

	QJsonObject toolFitTexture( const QJsonObject& args ){
		float repeatS = 1, repeatT = 1;
		if ( args.contains( "repeat" ) ){
			const QJsonArray rep = args["repeat"].toArray();
			if ( rep.size() != 2 || !rep[0].isDouble() || !rep[1].isDouble() ){
				return errReply( "invalid_args", "repeat must be [s,t] numbers" );
			}
			repeatS = static_cast<float>( rep[0].toDouble() );
			repeatT = static_cast<float>( rep[1].toDouble() );
		}
		int touched = 0;
		PatchInstance* patchInstance = nullptr;
		QJsonObject data = withUndo( McpTools::kFitTexture, [&]() -> QJsonObject {
			QJsonObject err = forEachTargetFace( args,
				[repeatS, repeatT]( Face& face, BrushInstance* ){ face.FitTexture( repeatS, repeatT, false ); },
				touched, &patchInstance );
			QJsonObject out;
			if ( !err.isEmpty() ){
				out["__error"] = err;
				return out;
			}
			if ( patchInstance != nullptr ){
				patchInstance->getPatch().SetTextureRepeat( repeatS, repeatT );
				touched = 1;
			}
			SceneChangeNotify();
			out["faces_touched"] = touched;
			return out;
		} );
		if ( data.contains( "__error" ) ){
			return data["__error"].toObject();
		}
		if ( touched == 0 ){
			return errReply( "precondition", "no target faces (give handle/faces or select faces first)" );
		}
		return okReply( data );
	}

	QJsonObject toolSetTexdef( const QJsonObject& args ){
		const bool hasShift = args.contains( "shift" );
		const bool hasScale = args.contains( "scale" );
		const bool hasRotate = args.contains( "rotate" );
		if ( !hasShift && !hasScale && !hasRotate ){
			return errReply( "invalid_args", "one of shift, scale, rotate is required" );
		}
		float shiftS = 0, shiftT = 0, scaleS = 1, scaleT = 1, rotate = 0;
		if ( hasShift ){
			const QJsonArray arr = args["shift"].toArray();
			if ( arr.size() != 2 || !arr[0].isDouble() || !arr[1].isDouble() ){
				return errReply( "invalid_args", "shift must be [s,t] numbers" );
			}
			shiftS = static_cast<float>( arr[0].toDouble() );
			shiftT = static_cast<float>( arr[1].toDouble() );
		}
		if ( hasScale ){
			const QJsonArray arr = args["scale"].toArray();
			if ( arr.size() != 2 || !arr[0].isDouble() || !arr[1].isDouble() ){
				return errReply( "invalid_args", "scale must be [sx,sy] numbers" );
			}
			scaleS = static_cast<float>( arr[0].toDouble() );
			scaleT = static_cast<float>( arr[1].toDouble() );
			if ( scaleS == 0 || scaleT == 0 || !finiteNumber( scaleS ) || !finiteNumber( scaleT ) ){
				return errReply( "invalid_args", "scale factors must be finite and non-zero" );
			}
		}
		if ( hasRotate ){
			rotate = static_cast<float>( args["rotate"].toDouble() );
		}
		int touched = 0;
		PatchInstance* patchInstance = nullptr;
		QJsonObject data = withUndo( McpTools::kSetTexdef, [&]() -> QJsonObject {
			QJsonObject err = forEachTargetFace( args,
				[hasShift, hasScale, hasRotate, shiftS, shiftT, scaleS, scaleT, rotate]( Face& face, BrushInstance* ){
					if ( hasShift ) face.ShiftTexdef( shiftS, shiftT );
					if ( hasScale ) face.ScaleTexdef( scaleS, scaleT );
					if ( hasRotate ) face.RotateTexdef( rotate );
				},
				touched, &patchInstance );
			QJsonObject out;
			if ( !err.isEmpty() ){
				out["__error"] = err;
				return out;
			}
			if ( patchInstance != nullptr ){
				Patch& patch = patchInstance->getPatch();
				if ( hasShift ) patch.TranslateTexture( shiftS, shiftT );
				if ( hasScale ) patch.ScaleTexture( scaleS, scaleT );
				if ( hasRotate ) patch.RotateTexture( rotate );
				touched = 1;
			}
			SceneChangeNotify();
			out["faces_touched"] = touched;
			return out;
		} );
		if ( data.contains( "__error" ) ){
			return data["__error"].toObject();
		}
		if ( touched == 0 ){
			return errReply( "precondition", "no target faces (give handle/faces or select faces first)" );
		}
		return okReply( data );
	}

	// --- Phase 3: map file I/O ---------------------------------------------------

	QJsonObject toolExportMapText( const QJsonObject& args ){
		const MapFormat* format = nullptr;
		const QString formatName = args["format"].toString();
		if ( !formatName.isEmpty() ){
			format = Radiant_getMapModules().findModule( formatName.toLatin1().constData() );
			if ( format == nullptr ){
				return errReply( "not_found", QStringLiteral( "unknown map format module: %1" ).arg( formatName ) );
			}
		} else {
			format = &Map_getFormat( g_map );
		}
		BufferOutputStream out;
		if ( args["selection_only"].toBool( false ) ){
			Map_ExportSelected( out, *format );
		} else {
			format->writeGraph( GlobalSceneGraph().root(), Map_Traverse, out );
		}
		const std::size_t size = out.size();
		const QString path = args["path"].toString();
		if ( !path.isEmpty() ){
			const QFileInfo info( path );
			QDir().mkpath( info.absolutePath() );
			QFile file( path );
			if ( !file.open( QIODevice::WriteOnly | QIODevice::Truncate ) ){
				return errReply( "internal", QStringLiteral( "failed to write: %1" ).arg( path ) );
			}
			file.write( out.data(), static_cast<qint64>( size ) );
			file.close();
			QJsonObject data;
			data["path"] = path;
			data["bytes"] = static_cast<double>( size );
			return okReply( data );
		}
		int maxBytes = args["max_bytes"].toInt( 256 * 1024 );
		if ( maxBytes < 1024 ){
			maxBytes = 1024;
		}
		if ( size > static_cast<std::size_t>( maxBytes ) ){
			return errReply( "too_large",
				QStringLiteral( "map text is %1 bytes, over the %2 byte inline cap" ).arg( size ).arg( maxBytes ),
				"pass path to write the map to a file instead" );
		}
		QJsonObject data;
		data["text"] = QString::fromUtf8( out.data(), static_cast<int>( size ) );
		data["bytes"] = static_cast<double>( size );
		return okReply( data );
	}

	QJsonObject toolLoadMap( const QJsonObject& args ){
		const QString path = args["path"].toString();
		if ( path.isEmpty() ){
			return errReply( "invalid_args", "path is required" );
		}
		if ( !QFileInfo::exists( path ) ){
			return errReply( "not_found", QStringLiteral( "map file does not exist: %1" ).arg( path ) );
		}
		if ( Map_Modified( g_map ) && !args["discard_unsaved"].toBool( false ) ){
			return errReply( "precondition", "current map has unsaved changes",
				"save_map first, or pass discard_unsaved:true" );
		}
		Map_Free();
		Map_LoadFile( path.toLatin1().constData() );
		bumpGeneration();
		writeDiscoveryFile();
		return toolGetSceneSummary( QJsonObject{} );
	}

	QJsonObject toolNewMap( const QJsonObject& args ){
		if ( Map_Modified( g_map ) && !args["discard_unsaved"].toBool( false ) ){
			return errReply( "precondition", "current map has unsaved changes",
				"save_map first, or pass discard_unsaved:true" );
		}
		Map_Free();
		Map_New();
		bumpGeneration();
		writeDiscoveryFile();
		QJsonObject data;
		data["map"] = Map_Name( g_map );
		data["unnamed"] = Map_Unnamed( g_map );
		return okReply( data );
	}

	QJsonObject toolSaveMap( const QJsonObject& ){
		if ( Map_Unnamed( g_map ) ){
			return errReply( "precondition", "map is unnamed", "call save_map_as with a path first" );
		}
		Map_Save();
		QJsonObject data;
		data["map"] = Map_Name( g_map );
		data["saved"] = true;
		return okReply( data );
	}

	QJsonObject toolSaveMapAs( const QJsonObject& args ){
		const QString path = args["path"].toString();
		if ( path.isEmpty() ){
			return errReply( "invalid_args", "path is required" );
		}
		const QFileInfo info( path );
		QDir().mkpath( info.absolutePath() );
		Map_Rename( path.toLatin1().constData() );
		Map_Save();
		QJsonObject data;
		data["map"] = Map_Name( g_map );
		data["saved"] = true;
		return okReply( data );
	}

	// --- Phase 3: build loop -----------------------------------------------------

	QJsonObject toolRunBuild( const QJsonObject& args, CallCtx& ctx ){
		if ( m_build.running ){
			return errReply( "busy", "a build is already running",
				"call get_build_status, or cancel_build first" );
		}
		if ( Map_Unnamed( g_map ) ){
			return errReply( "precondition", "map is unnamed", "call save_map_as first" );
		}
		if ( args["save"].toBool( true ) && Map_Modified( g_map ) ){
			Map_Save();
		}
		const auto entries = Build_listEntries();
		if ( entries.empty() ){
			return errReply( "not_found", "no builds are configured for this game" );
		}
		int buildIndex = 0;
		QString buildName = entries[0].first.c_str();
		const QJsonValue buildArg = args["build"];
		if ( buildArg.isDouble() ){
			buildIndex = buildArg.toInt();
			if ( buildIndex < 0 || static_cast<std::size_t>( buildIndex ) >= entries.size() ){
				return errReply( "invalid_args", QStringLiteral( "build index out of range (0..%1)" ).arg( entries.size() - 1 ) );
			}
			buildName = entries[static_cast<std::size_t>( buildIndex )].first.c_str();
		} else if ( buildArg.isString() ){
			const QString wanted = buildArg.toString();
			bool found = false;
			for ( std::size_t i = 0; i < entries.size(); ++i ){
				if ( wanted.compare( entries[i].first.c_str(), Qt::CaseInsensitive ) == 0 ){
					buildIndex = static_cast<int>( i );
					buildName = entries[i].first.c_str();
					found = true;
					break;
				}
			}
			if ( !found ){
				return errReply( "not_found", QStringLiteral( "build not found: %1" ).arg( wanted ),
					"call list_builds for valid names" );
			}
		}

		QStringList commands;
		{
			const bool prevWatch = g_WatchBSP_Enabled;
			g_WatchBSP_Enabled = false;
			const auto built = build_construct_commands( static_cast<std::size_t>( buildIndex ) );
			g_WatchBSP_Enabled = prevWatch;
			for ( const CopiedString& cmd : built ){
				commands << cmd.c_str();
			}
		}
		if ( commands.isEmpty() ){
			return errReply( "not_found", QStringLiteral( "build %1 has no commands" ).arg( buildName ) );
		}

		// Reset runner state for the new build.
		m_build.outputId = m_build.nextOutputId++;
		m_build.buildName = buildName;
		m_build.commands = commands;
		m_build.currentStep = -1;
		m_build.exitCodes.clear();
		m_build.output.clear();
		m_build.cancelled = false;
		m_build.startedUtc = QDateTime::currentDateTimeUtc();
		const QString mcpDir = QString( SettingsPath_get() ) + "mcp/";
		QDir().mkpath( mcpDir );
		m_build.outputPath = mcpDir + QStringLiteral( "build-%1-%2.log" )
			.arg( m_build.startedUtc.toString( "yyyyMMdd-HHmmss" ) )
			.arg( m_build.outputId );
		if ( m_build.logFile != nullptr ){
			delete m_build.logFile;
			m_build.logFile = nullptr;
		}
		m_build.logFile = new QFile( m_build.outputPath, this );
		if ( m_build.logFile->open( QIODevice::WriteOnly | QIODevice::Truncate ) ){
			m_build.logFile->write( ( "# MCP build: " + buildName + "\n# map: " + Map_Name( g_map ) + "\n" ).toUtf8() );
		}
		m_build.running = true;
		buildAppendOutput( QStringLiteral( "MCP build %1: %2 steps\n" ).arg( buildName ).arg( commands.size() ) );

		int waitMs = qBound( 0, args["wait_seconds"].toInt( 50 ), 120 ) * 1000;
		if ( waitMs == 0 ){
			buildStartStep();
			return okReply( buildResultJson( "running" ) );
		}
		buildRegisterWaiter( ctx, waitMs );
		buildStartStep();
		QJsonObject deferred;
		deferred["__deferred"] = true;
		return deferred;
	}

	QJsonObject toolWaitBuild( const QJsonObject& args, CallCtx& ctx ){
		if ( args.contains( "output_id" ) && args["output_id"].toInt() != m_build.outputId ){
			return errReply( "not_found", QStringLiteral( "no build with output_id %1 (last: %2)" )
				.arg( args["output_id"].toInt() ).arg( m_build.outputId ) );
		}
		if ( !m_build.running ){
			return okReply( buildResultJson() );
		}
		const int waitMs = qBound( 0, args["wait_seconds"].toInt( 50 ), 120 ) * 1000;
		if ( waitMs == 0 ){
			return okReply( buildResultJson( "running" ) );
		}
		buildRegisterWaiter( ctx, waitMs );
		QJsonObject deferred;
		deferred["__deferred"] = true;
		return deferred;
	}

	QJsonObject toolGetBuildOutput( const QJsonObject& args ){
		if ( args.contains( "output_id" ) && args["output_id"].toInt() != m_build.outputId ){
			return errReply( "not_found", QStringLiteral( "no build output with id %1 (last: %2)" )
				.arg( args["output_id"].toInt() ).arg( m_build.outputId ) );
		}
		if ( m_build.outputId == 0 ){
			return errReply( "not_found", "no build has been run yet" );
		}
		const QByteArray bytes = m_build.output.toUtf8();
		int offset = qMax( 0, args["offset"].toInt( 0 ) );
		int maxBytes = qBound( 256, args["max_bytes"].toInt( 64 * 1024 ), 1024 * 1024 );
		if ( offset > bytes.size() ){
			offset = bytes.size();
		}
		const int take = qMin( maxBytes, static_cast<int>( bytes.size() ) - offset );
		QJsonObject data;
		data["output_id"] = m_build.outputId;
		data["text"] = QString::fromUtf8( bytes.mid( offset, take ) );
		data["offset"] = offset;
		data["next_offset"] = offset + take;
		data["total_bytes"] = static_cast<double>( bytes.size() );
		data["output_path"] = m_build.outputPath;
		return okReply( data );
	}

	QJsonObject toolGetBuildStatus( const QJsonObject& args ){
		if ( args.contains( "output_id" ) && args["output_id"].toInt() != m_build.outputId ){
			return errReply( "not_found", QStringLiteral( "no build with output_id %1 (last: %2)" )
				.arg( args["output_id"].toInt() ).arg( m_build.outputId ) );
		}
		return okReply( buildResultJson() );
	}

	QJsonObject toolCancelBuild( const QJsonObject& args ){
		if ( args.contains( "output_id" ) && args["output_id"].toInt() != m_build.outputId ){
			return errReply( "not_found", QStringLiteral( "no build with output_id %1 (last: %2)" )
				.arg( args["output_id"].toInt() ).arg( m_build.outputId ) );
		}
		if ( !m_build.running ){
			return errReply( "precondition", "no build is running" );
		}
		m_build.cancelled = true;
		if ( m_build.process != nullptr ){
			m_build.process->kill();
		} else {
			buildFinish();
		}
		QJsonObject data;
		data["state"] = "cancelling";
		data["output_id"] = m_build.outputId;
		return okReply( data );
	}

	// --- Phase 3: camera & screenshot ---------------------------------------------

	QJsonObject toolSetCamera( const QJsonObject& args ){
		CamWnd* cam = ( g_pParentWnd != nullptr ) ? g_pParentWnd->GetCamWnd() : nullptr;
		if ( cam == nullptr ){
			return errReply( "precondition", "camera window is not available" );
		}
		Vector3 origin;
		if ( args.contains( "origin" ) ){
			if ( !vec3FromJson( args["origin"], origin ) ){
				return errReply( "invalid_args", "origin must be an array of 3 finite numbers" );
			}
			Camera_setOrigin( *cam, origin );
		}
		Vector3 angles;
		if ( args.contains( "angles" ) ){
			if ( !vec3FromJson( args["angles"], angles ) ){
				return errReply( "invalid_args", "angles must be an array of 3 finite numbers" );
			}
			Camera_setAngles( *cam, angles );
		}
		CamWnd_Update( *cam );
		QJsonObject data;
		data["origin"] = vec3Json( Camera_getOrigin( *cam ) );
		data["angles"] = vec3Json( Camera_getAngles( *cam ) );
		return okReply( data );
	}

	QJsonObject toolScreenshot( const QJsonObject& args ){
		CamWnd* cam = ( g_pParentWnd != nullptr ) ? g_pParentWnd->GetCamWnd() : nullptr;
		if ( cam == nullptr ){
			return errReply( "precondition", "camera window is not available" );
		}
		const int maxSize = qBound( 200, args["max_size"].toInt( 768 ), 2000 );
		QImage image;
		if ( !CamWnd_GrabFrame( *cam, image ) ){
			return errReply( "precondition", "camera frame not available (screen updates off or GL widget not ready)" );
		}
		const int origW = image.width();
		const int origH = image.height();
		const int longest = qMax( origW, origH );
		if ( longest > maxSize ){
			image = image.scaled( maxSize, maxSize, Qt::KeepAspectRatio, Qt::SmoothTransformation );
		}
		QBuffer buffer;
		buffer.open( QIODevice::WriteOnly );
		if ( !image.save( &buffer, "PNG" ) ){
			return errReply( "internal", "failed to encode screenshot as PNG" );
		}
		const QByteArray png = buffer.data();
		const auto fmtVec = []( const Vector3& v ){
			return QStringLiteral( "%1,%2,%3" ).arg( v[0] ).arg( v[1] ).arg( v[2] );
		};
		const QString caption = QStringLiteral( "Camera view, %1x%2 (original %3x%4), origin [%5], angles [%6]" )
			.arg( image.width() ).arg( image.height() ).arg( origW ).arg( origH )
			.arg( fmtVec( Camera_getOrigin( *cam ) ) )
			.arg( fmtVec( Camera_getAngles( *cam ) ) );
		QJsonObject img;
		img["mimeType"] = "image/png";
		img["data"] = QString::fromLatin1( png.toBase64() );
		img["width"] = image.width();
		img["height"] = image.height();
		img["caption"] = caption;
		QJsonObject data;
		data["width"] = image.width();
		data["height"] = image.height();
		data["original_width"] = origW;
		data["original_height"] = origH;
		QJsonObject reply = okReply( data, caption );
		reply["images"] = QJsonArray{ img };
		return reply;
	}

	// --- Phase 4: Surface Inspector UV editing -----------------------------------

	static bool uvVec2FromJson( const QJsonValue& value, Vector2& out ){
		const QJsonArray arr = value.toArray();
		if ( arr.size() != 2 || !arr[0].isDouble() || !arr[1].isDouble() ||
		     !finiteNumber( arr[0].toDouble() ) || !finiteNumber( arr[1].toDouble() ) ){
			return false;
		}
		out = Vector2( static_cast<float>( arr[0].toDouble() ), static_cast<float>( arr[1].toDouble() ) );
		return true;
	}

	// Builds the tile-space (UV) affine for transform_*_uv tools, mirroring
	// the Surface Inspector: scale and texel-space rotation about the pivot,
	// then translation. Rotation is rigid in texel space:
	// p_tex = (u*W, v*H), R_tex = S^-1 R S with S = diag(W,H).
	static bool buildUvTransformMatrix( const QJsonObject& args, const Vector2& defaultPivot,
	                             std::size_t texW, std::size_t texH, Matrix4& out, QString& error ){
		Vector2 translate( 0.0f, 0.0f );
		if ( args.contains( "translate_uv" ) && !uvVec2FromJson( args["translate_uv"], translate ) ){
			error = "translate_uv must be [du,dv] finite numbers";
			return false;
		}
		Vector2 pivot = defaultPivot;
		if ( args.contains( "pivot_uv" ) && !uvVec2FromJson( args["pivot_uv"], pivot ) ){
			error = "pivot_uv must be [u,v] finite numbers";
			return false;
		}
		Vector2 scale( 1.0f, 1.0f );
		if ( args.contains( "scale" ) ){
			const QJsonValue scaleValue = args["scale"];
			if ( scaleValue.isDouble() ){
				const float s = static_cast<float>( scaleValue.toDouble() );
				scale = Vector2( s, s );
			} else if ( !uvVec2FromJson( scaleValue, scale ) ){
				error = "scale must be a number or [su,sv]";
				return false;
			}
			if ( scale.x() == 0.0f || scale.y() == 0.0f || !finiteNumber( scale.x() ) || !finiteNumber( scale.y() ) ){
				error = "scale factors must be finite and non-zero";
				return false;
			}
		}
		const double angleRad = args["rotate_deg"].toDouble( 0.0 ) * 3.14159265358979323846 / 180.0;
		if ( !finiteNumber( angleRad ) ){
			error = "rotate_deg must be a finite number";
			return false;
		}
		if ( args.contains( "rotate_deg" ) && ( texW == 0 || texH == 0 ) ){
			error = "texture has no size; cannot rotate in texel space";
			return false;
		}

		const Vector3 pivot3( pivot.x(), pivot.y(), 0.0f );
		Matrix4 result = matrix4_translation_for_vec3( Vector3( translate.x(), translate.y(), 0.0f ) );

		if ( args.contains( "rotate_deg" ) && angleRad != 0.0 ){
			const float c = static_cast<float>( std::cos( angleRad ) );
			const float s = static_cast<float>( std::sin( angleRad ) );
			Matrix4 rot = g_matrix4_identity;
			rot[0] = c;
			rot[1] = s * static_cast<float>( texW ) / static_cast<float>( texH );
			rot[4] = -s * static_cast<float>( texH ) / static_cast<float>( texW );
			rot[5] = c;
			Matrix4 pivoted = matrix4_translation_for_vec3( pivot3 );
			matrix4_multiply_by_matrix4( pivoted, rot );
			matrix4_translate_by_vec3( pivoted, Vector3( -pivot.x(), -pivot.y(), 0.0f ) );
			matrix4_multiply_by_matrix4( result, pivoted );
		}
		if ( args.contains( "scale" ) ){
			Matrix4 pivotedScale = g_matrix4_identity;
			matrix4_pivoted_scale_by_vec3( pivotedScale, Vector3( scale.x(), scale.y(), 1.0f ), pivot3 );
			matrix4_multiply_by_matrix4( result, pivotedScale );
		}
		out = result;
		return true;
	}

	void patchTextureSize( Patch& patch, std::size_t& width, std::size_t& height ){
		width = 0;
		height = 0;
		IShader* shader = QERApp_Shader_ForName( patch.GetShader() );
		if ( shader != nullptr ){
			if ( qtexture_t* texture = shader->getTexture() ){
				width = texture->width;
				height = texture->height;
			}
			shader->DecRef();
		}
	}

	QJsonObject toolGetPatchUv( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		PatchInstance* patchInstance = Instance_getPatch( *instance );
		if ( patchInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a patch" );
		}
		Patch& patch = patchInstance->getPatch();
		std::size_t texW = 0, texH = 0;
		patchTextureSize( patch, texW, texH );
		QJsonArray uRows, vRows;
		for ( std::size_t r = 0; r < patch.getHeight(); ++r ){
			QJsonArray uRow, vRow;
			for ( std::size_t col = 0; col < patch.getWidth(); ++col ){
				const PatchControl& ctrl = patch.ctrlAt( r, col );
				uRow.append( ctrl.m_texcoord[0] );
				vRow.append( ctrl.m_texcoord[1] );
			}
			uRows.append( uRow );
			vRows.append( vRow );
		}
		QJsonObject data;
		data["handle"] = registerHandle( *instance );
		data["shader"] = patch.GetShader();
		data["width"] = static_cast<double>( patch.getWidth() );
		data["height"] = static_cast<double>( patch.getHeight() );
		data["texture_size"] = QJsonArray{ static_cast<double>( texW ), static_cast<double>( texH ) };
		data["u"] = uRows;
		data["v"] = vRows;
		return okReply( data );
	}

	QJsonObject toolSetPatchUv( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		PatchInstance* patchInstance = Instance_getPatch( *instance );
		if ( patchInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a patch" );
		}
		Patch& patch = patchInstance->getPatch();
		const QJsonArray points = args["points"].toArray();
		if ( points.isEmpty() ){
			return errReply( "invalid_args", "points must be a non-empty array" );
		}
		struct PointEdit {
			std::size_t index;
			Vector2 uv;
		};
		QVector<PointEdit> edits;
		for ( const QJsonValue& pointValue : points ){
			const QJsonObject point = pointValue.toObject();
			const int row = point["row"].toInt( -1 );
			const int col = point["col"].toInt( -1 );
			Vector2 uv;
			if ( row < 0 || col < 0 || static_cast<std::size_t>( row ) >= patch.getHeight() ||
			     static_cast<std::size_t>( col ) >= patch.getWidth() ||
			     !uvVec2FromJson( QJsonArray{ point["u"], point["v"] }, uv ) ){
				return errReply( "invalid_args",
					QStringLiteral( "invalid point (row %1, col %2, u/v): row/col out of range or non-finite uv" ).arg( row ).arg( col ) );
			}
			edits.push_back( { static_cast<std::size_t>( row ) * patch.getWidth() + static_cast<std::size_t>( col ), uv } );
		}
		QJsonObject data = withUndo( McpTools::kSetPatchUv, [&]() -> QJsonObject {
			patch.revertTransform();
			auto& transformed = patch.getControlPointsTransformed();
			for ( const PointEdit& edit : edits ){
				if ( edit.index < transformed.size() ){
					transformed[edit.index].m_texcoord = edit.uv;
				}
			}
			patch.freezeTransform();
			Patch_textureChanged();
			SceneChangeNotify();
			QJsonObject out;
			out["handle"] = registerHandle( *instance );
			out["points_set"] = static_cast<double>( edits.size() );
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolTransformPatchUv( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		PatchInstance* patchInstance = Instance_getPatch( *instance );
		if ( patchInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a patch" );
		}
		Patch& patch = patchInstance->getPatch();
		std::size_t texW = 0, texH = 0;
		patchTextureSize( patch, texW, texH );
		// default pivot: texcoord bounds center
		float minU = FLT_MAX, minV = FLT_MAX, maxU = -FLT_MAX, maxV = -FLT_MAX;
		for ( std::size_t r = 0; r < patch.getHeight(); ++r ){
			for ( std::size_t col = 0; col < patch.getWidth(); ++col ){
				const Vector2& tc = patch.ctrlAt( r, col ).m_texcoord;
				minU = std::min( minU, tc[0] );
				minV = std::min( minV, tc[1] );
				maxU = std::max( maxU, tc[0] );
				maxV = std::max( maxV, tc[1] );
			}
		}
		const Vector2 defaultPivot( ( minU + maxU ) * 0.5f, ( minV + maxV ) * 0.5f );
		Matrix4 transform;
		QString error;
		if ( !buildUvTransformMatrix( args, defaultPivot, texW, texH, transform, error ) ){
			return errReply( "invalid_args", error );
		}
		QJsonObject data = withUndo( McpTools::kTransformPatchUv, [&]() -> QJsonObject {
			patch.revertTransform();
			auto& transformed = patch.getControlPointsTransformed();
			for ( PatchControl& ctrl : transformed ){
				const Vector3 uv = matrix4_transformed_point( transform, Vector3( ctrl.m_texcoord[0], ctrl.m_texcoord[1], 0.0f ) );
				ctrl.m_texcoord = Vector2( uv.x(), uv.y() );
			}
			patch.freezeTransform();
			Patch_textureChanged();
			SceneChangeNotify();
			QJsonObject out;
			out["handle"] = registerHandle( *instance );
			out["points_transformed"] = static_cast<double>( transformed.size() );
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolTransformFaceUv( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		BrushInstance* brushInstance = Instance_getBrush( *instance );
		if ( brushInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a brush" );
		}
		QSet<int> wanted;
		const bool haveFaces = args.contains( "faces" );
		if ( haveFaces ){
			for ( const QJsonValue& v : args["faces"].toArray() ){
				wanted.insert( v.toInt() );
			}
		}
		QString matrixError;
		int touched = 0;
		QJsonObject data = withUndo( McpTools::kTransformFaceUv, [&]() -> QJsonObject {
			class FaceTransformer : public BrushVisitor {
			public:
				const QJsonObject* args = nullptr;
				QSet<int> wanted;
				bool haveFaces = false;
				mutable int index = 0;
				mutable int touched = 0;
				mutable QString error;
				void visit( Face& face ) const override {
					const int myIndex = index;
					const_cast<FaceTransformer*>( this )->index++;
					if ( haveFaces && !wanted.contains( myIndex ) ){
						return;
					}
					const std::size_t width = face.getShader().width();
					const std::size_t height = face.getShader().height();
					if ( width == 0 || height == 0 ){
						return;
					}
					const Plane3& plane = face.plane3();
					Matrix4 local2tex;
					Texdef_Construct_local2tex( face.getTexdef().m_projection, width, height, plane.normal(), local2tex );
					Vector2 defaultPivot( 0.5f, 0.5f );
					{
						const Vector3 uv = matrix4_transformed_point( local2tex, face.centroid() );
						defaultPivot = Vector2( uv.x(), uv.y() );
					}
					Matrix4 tileTransform;
					QString err;
					if ( !buildUvTransformMatrix( *args, defaultPivot, width, height, tileTransform, err ) ){
						const_cast<FaceTransformer*>( this )->error = err;
						return;
					}
					// Mirror of SurfaceTextureView::ApplyUVTransform (offset 0):
					// transform_texdef moves UVs by the inverse, so pass
					// tex2local * T^-1 * local2tex pivoting on the face plane.
					Vector2 pivot = defaultPivot;
					uvVec2FromJson( ( *args )["pivot_uv"], pivot );
					const Matrix4 inverseTransform = matrix4_affine_inverse( tileTransform );
					const Matrix4 tex2local = matrix4_affine_inverse( local2tex );
					const Matrix4 matrix = matrix4_multiplied_by_matrix4(
						matrix4_multiplied_by_matrix4( tex2local, inverseTransform ), local2tex );
					const Vector3 pivotPoint( pivot.x(), pivot.y(), 0.0f );
					const Vector3 a = matrix4_transformed_point( tex2local, pivotPoint );
					const Vector3 dir = matrix4_transformed_direction( tex2local, Vector3( 0.0f, 0.0f, 1.0f ) );
					const float denom = vector3_dot( plane.normal(), dir );
					const Vector3 invariant = std::fabs( denom ) > 1e-6f
						? a + dir * ( ( plane.dist() - vector3_dot( plane.normal(), a ) ) / denom )
						: a;
					face.transform_texdef( matrix, invariant );
					// transform_texdef only writes the transformed copy; the
					// panel commits with freezeTransform() on drag release.
					face.freezeTransform();
					const_cast<FaceTransformer*>( this )->touched++;
				}
			} transformer;
			transformer.args = &args;
			transformer.wanted = wanted;
			transformer.haveFaces = haveFaces;
			brushInstance->getBrush().forEachFace( transformer );
			touched = transformer.touched;
			if ( !transformer.error.isEmpty() ){
				matrixError = transformer.error;
			}
			SceneChangeNotify();
			QJsonObject out;
			out["handle"] = registerHandle( *instance );
			out["faces_touched"] = touched;
			return out;
		} );
		if ( !matrixError.isEmpty() ){
			return errReply( "invalid_args", matrixError );
		}
		if ( touched == 0 ){
			return errReply( "precondition", "no target faces (check faces list / texture size)" );
		}
		return okReply( data );
	}

	QJsonObject toolNaturalizePatchUv( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		PatchInstance* patchInstance = Instance_getPatch( *instance );
		if ( patchInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a patch" );
		}
		QJsonObject data = withUndo( McpTools::kNaturalizePatchUv, [&]() -> QJsonObject {
			patchInstance->getPatch().NaturalTexture();
			SceneChangeNotify();
			QJsonObject out;
			out["handle"] = registerHandle( *instance );
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolLookAt( const QJsonObject& args ){
		CamWnd* cam = ( g_pParentWnd != nullptr ) ? g_pParentWnd->GetCamWnd() : nullptr;
		if ( cam == nullptr ){
			return errReply( "precondition", "camera window is not available" );
		}
		Vector3 point;
		if ( !vec3FromJson( args["point"], point ) ){
			return errReply( "invalid_args", "point must be an array of 3 finite numbers" );
		}
		Vector3 origin = Camera_getOrigin( *cam );
		if ( args.contains( "origin" ) && !vec3FromJson( args["origin"], origin ) ){
			return errReply( "invalid_args", "origin must be an array of 3 finite numbers" );
		}
		Vector3 dir = vector3_subtracted( point, origin );
		const float len = vector3_length( dir );
		if ( len < 1e-6f ){
			return errReply( "invalid_args", "point coincides with the camera origin" );
		}
		dir = Vector3( dir[0] / len, dir[1] / len, dir[2] / len );
		const double yawRad = std::atan2( dir[1], dir[0] );
		const double yawDeg = yawRad * 180.0 / 3.14159265358979323846;
		const double pitchDeg = std::asin( qBound( -1.0, static_cast<double>( dir[2] ), 1.0 ) ) * 180.0 / 3.14159265358979323846;
		const float roll = Camera_getAngles( *cam )[2];

		Camera_setOrigin( *cam, origin );
		// Pitch sign convention is verified empirically against the actual
		// view vector instead of being assumed.
		const auto tryPitch = [cam, yawDeg, roll, &dir]( double pitch ) -> double {
			Camera_setAngles( *cam, Vector3( static_cast<float>( pitch ), static_cast<float>( yawDeg ), roll ) );
			const Vector3 forward = vector3_negated( Camera_getViewVector( *cam ) );
			return vector3_dot( forward, dir );
		};
		const double scoreA = tryPitch( pitchDeg );
		const double scoreB = tryPitch( -pitchDeg );
		if ( scoreB > scoreA ){
			Camera_setAngles( *cam, Vector3( static_cast<float>( -pitchDeg ), static_cast<float>( yawDeg ), roll ) );
		} else {
			Camera_setAngles( *cam, Vector3( static_cast<float>( pitchDeg ), static_cast<float>( yawDeg ), roll ) );
		}
		CamWnd_Update( *cam );
		QJsonObject data;
		data["origin"] = vec3Json( Camera_getOrigin( *cam ) );
		data["angles"] = vec3Json( Camera_getAngles( *cam ) );
		const Vector3 forward = vector3_negated( Camera_getViewVector( *cam ) );
		data["view_vector"] = vec3Json( forward );
		data["alignment"] = qMax( scoreA, scoreB );
		return okReply( data );
	}

	QJsonObject toolGetMapFeedback( const QJsonObject& ){
		QJsonArray messages;
		for ( std::size_t i = 0; i < g_DbgDlg.feedbackCount(); ++i ){
			QJsonObject obj;
			obj["index"] = static_cast<double>( i );
			obj["text"] = g_DbgDlg.feedbackMessage( i );
			messages.append( obj );
		}
		QJsonObject data;
		data["messages"] = messages;
		data["total"] = static_cast<double>( messages.size() );
		return okReply( data );
	}

	QJsonObject toolHighlightFeedback( const QJsonObject& args ){
		const int index = args["index"].toInt( -1 );
		if ( index < 0 || static_cast<std::size_t>( index ) >= g_DbgDlg.feedbackCount() ){
			return errReply( "not_found", QStringLiteral( "no feedback message at index %1 (%2 available)" )
				.arg( index ).arg( g_DbgDlg.feedbackCount() ) );
		}
		g_DbgDlg.highlightFeedback( static_cast<std::size_t>( index ) );
		SceneChangeNotify();
		QJsonObject data;
		data["index"] = index;
		return okReply( data );
	}

#if MCP_HAS_TRISOUP
	QJsonObject toolGetTrisoup( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( *instance );
		if ( triSoupInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a trisoup" );
		}
		TriSoup* triSoup = Node_getTriSoup( instance->path().top().get() );
		if ( triSoup == nullptr ){
			return errReply( "internal", "trisoup instance has no mesh" );
		}
		int limit = args["limit"].toInt( 500 );
		if ( limit < 1 ) limit = 1;
		if ( limit > 5000 ) limit = 5000;
		const std::set<TriSoupId> selectedIds = triSoupInstance->selectedVertexIds();
		QJsonArray vertices;
		const std::size_t total = triSoup->vertexCount();
		for ( std::size_t i = 0; i < total && static_cast<int>( i ) < limit; ++i ){
			const TriSoupId id = triSoup->vertexId( i );
			QJsonObject vertex;
			vertex["index"] = static_cast<double>( i );
			vertex["id"] = static_cast<double>( id );
			vertex["position"] = vec3Json( triSoup->vertexTransformed( id ) );
			vertex["selected"] = selectedIds.contains( id );
			vertices.append( vertex );
		}
		QJsonObject data = describeInstance( *instance );
		data["vertex_count"] = static_cast<double>( total );
		data["edge_count"] = static_cast<double>( triSoup->edgeCount() );
		data["polygon_count"] = static_cast<double>( triSoup->polygonCount() );
		data["face_count"] = static_cast<double>( triSoup->faceCount() );
		data["selected_vertex_count"] = static_cast<double>( selectedIds.size() );
		data["vertices"] = vertices;
		data["vertices_truncated"] = static_cast<double>( total ) > static_cast<double>( vertices.size() );
		// Polygon loops (with the stored quad diagonal) and the derived fan
		// triangles, so clients can inspect triangulation / diagonal flips.
		QJsonArray polygons;
		const std::size_t polygonTotal = triSoup->polygonCount();
		for ( std::size_t i = 0; i != polygonTotal && static_cast<int>( i ) < limit; ++i ){
			const TriSoupFace& face = triSoup->polygon( i );
			QJsonObject polygon;
			polygon["index"] = static_cast<double>( i );
			polygon["id"] = static_cast<double>( face.m_id );
			QJsonArray loop;
			for ( const TriSoupId id : face.m_vertices ){
				loop.append( static_cast<double>( id ) );
			}
			polygon["vertices"] = loop;
			polygon["diagonal"] = static_cast<double>( face.m_diagonal );
			QJsonArray uvs;
			const bool hasUVs = face.hasUVs();
			for ( std::size_t corner = 0; corner != face.m_vertices.size(); ++corner ){
				QJsonArray uv;
				if ( hasUVs ){
					uv.append( static_cast<double>( face.m_uvs[corner].x() ) );
					uv.append( static_cast<double>( face.m_uvs[corner].y() ) );
				}
				uvs.append( uv );
			}
			polygon["uvs"] = uvs;
			QJsonArray normals;
			const bool hasNormals = face.hasNormals();
			for ( std::size_t corner = 0; corner != face.m_vertices.size(); ++corner ){
				QJsonArray normal;
				if ( hasNormals ){
					normal.append( static_cast<double>( face.m_normals[corner].x() ) );
					normal.append( static_cast<double>( face.m_normals[corner].y() ) );
					normal.append( static_cast<double>( face.m_normals[corner].z() ) );
				}
				normals.append( normal );
			}
			polygon["normals"] = normals;
			polygon["has_normals"] = hasNormals;
			const char* uvMode = "unset";
			switch ( face.m_uvMode ){
			case TriSoupUVMode::PlanarFace: uvMode = "planar_face"; break;
			case TriSoupUVMode::PlanarAxis: uvMode = "planar_axis"; break;
			case TriSoupUVMode::Atlas: uvMode = "atlas"; break;
			case TriSoupUVMode::Custom: uvMode = "custom"; break;
			default: break;
			}
			polygon["uv_mode"] = uvMode;
			polygon["uv_axis"] = static_cast<double>( face.m_uvAxis );
			QJsonArray uvScale;
			uvScale.append( static_cast<double>( face.m_uvScaleU ) );
			uvScale.append( static_cast<double>( face.m_uvScaleV ) );
			polygon["uv_scale"] = uvScale;
			polygons.append( polygon );
		}
		data["shader"] = QString::fromLatin1( triSoup->GetShader() );
		data["content_flags"] = static_cast<double>( triSoup->ContentFlags() );
		data["surface_flags"] = static_cast<double>( triSoup->SurfaceFlags() );
		data["collision_type"] = static_cast<double>( triSoup->CollisionType() );
		data["value"] = static_cast<double>( triSoup->CollisionType() ); // legacy alias (3rd flag int)
		data["nonsolid"] = triSoup->IsNonsolid();
		data["polygons"] = polygons;
		data["polygons_truncated"] = static_cast<double>( polygonTotal ) > static_cast<double>( polygons.size() );
		QJsonArray triangles;
		const std::size_t triangleTotal = triSoup->faceCount();
		for ( std::size_t i = 0; i != triangleTotal && static_cast<int>( i ) < limit; ++i ){
			const TriSoupTriangle& triangle = triSoup->triangle( i );
			QJsonObject entry;
			entry["source_face"] = static_cast<double>( triangle.m_sourceFace );
			QJsonArray corners;
			for ( const TriSoupId id : triangle.m_vertices ){
				corners.append( static_cast<double>( id ) );
			}
			entry["vertices"] = corners;
			entry["reversed"] = triangle.m_reversed;
			triangles.append( entry );
		}
		data["triangles"] = triangles;
		data["triangles_truncated"] = static_cast<double>( triangleTotal ) > static_cast<double>( triangles.size() );
		QJsonArray edges;
		const std::size_t edgeTotal = triSoup->edgeCount();
		for ( std::size_t i = 0; i != edgeTotal && static_cast<int>( i ) < limit; ++i ){
			const TriSoupEdge& edge = triSoup->edge( i );
			QJsonObject entry;
			entry["index"] = static_cast<double>( i );
			entry["first"] = static_cast<double>( edge.m_first );
			entry["second"] = static_cast<double>( edge.m_second );
			entry["tessellation_only"] = edge.m_tessellationOnly;
			edges.append( entry );
		}
		data["edges"] = edges;
		data["edges_truncated"] = static_cast<double>( edgeTotal ) > static_cast<double>( edges.size() );
		return okReply( data );
	}

	QJsonObject toolTrisoupAutoUV( const QJsonObject& args ){
		std::vector<TriSoup*> targets;
		if ( args.contains( "handle" ) || args.contains( "path" ) ){
			QJsonObject errorReply;
			scene::Instance* instance = resolveTarget( args, errorReply );
			if ( instance == nullptr ){
				return errorReply;
			}
			TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( *instance );
			if ( triSoupInstance == nullptr ){
				return errReply( "precondition", "handle does not refer to a trisoup" );
			}
			TriSoup* triSoup = Node_getTriSoup( instance->path().top().get() );
			if ( triSoup == nullptr ){
				return errReply( "internal", "trisoup instance has no mesh" );
			}
			targets.push_back( triSoup );
		} else {
			Scene_forEachSelectedTriSoupInstance( [&]( TriSoupInstance& instance ){
				if ( !instance.path().top().get().visible() ){
					return;
				}
				if ( TriSoup* triSoup = Node_getTriSoup( instance.path().top().get() ) ){
					if ( std::find( targets.begin(), targets.end(), triSoup ) == targets.end() ){
						targets.push_back( triSoup );
					}
				}
			} );
			if ( targets.empty() ){
				return errReply( "precondition", "no trisoup selected and no handle given" );
			}
		}

		const QString mode = args["mode"].toString( "planar_face" );
		bool axisMode = false;
		if ( mode == QLatin1String( "planar_face" ) ){
			axisMode = false;
		} else if ( mode == QLatin1String( "planar_axis" ) ){
			axisMode = true;
		} else {
			return errReply( "invalid_args", QStringLiteral( "unknown mode: %1 (use planar_face or planar_axis)" ).arg( mode ) );
		}

		const QString axisName = args["axis"].toString( "auto" );
		int axisValue = -1;
		if ( axisName.isEmpty() || axisName == QLatin1String( "auto" ) || axisName == QLatin1String( "dominant" ) ){
			axisValue = -1;
		} else if ( axisName == QLatin1String( "x" ) ){
			axisValue = 0;
		} else if ( axisName == QLatin1String( "y" ) ){
			axisValue = 1;
		} else if ( axisName == QLatin1String( "z" ) ){
			axisValue = 2;
		} else {
			return errReply( "invalid_args", QStringLiteral( "unknown axis: %1 (use auto, x, y or z)" ).arg( axisName ) );
		}

		float scaleU = 1.0f;
		float scaleV = 1.0f;
		if ( args.contains( "scale" ) ){
			const QJsonValue scale = args["scale"];
			if ( scale.isDouble() ){
				scaleU = scaleV = static_cast<float>( scale.toDouble() );
			} else if ( scale.isArray() && scale.toArray().size() == 2 ){
				scaleU = static_cast<float>( scale.toArray()[0].toDouble() );
				scaleV = static_cast<float>( scale.toArray()[1].toDouble() );
			} else {
				return errReply( "invalid_args", "scale must be a number or [u,v]" );
			}
			if ( !( scaleU > 0.0f ) || !( scaleV > 0.0f ) ){
				return errReply( "invalid_args", "scale values must be positive" );
			}
		}

		QJsonObject data = withUndo( McpTools::kTrisoupAutoUV, [&]() -> QJsonObject {
			std::size_t trisoupsUpdated = 0;
			std::size_t facesUpdated = 0;
			for ( TriSoup* triSoup : targets ){
				const std::size_t dryCount = axisMode
				    ? triSoup->generatePlanarAxisUVs( true, axisValue, scaleU, scaleV )
				    : triSoup->generatePlanarFaceUVs( true, scaleU, scaleV );
				if ( dryCount == 0 ){
					continue;
				}
				triSoup->undoSave();
				if ( axisMode ){
					triSoup->generatePlanarAxisUVs( false, axisValue, scaleU, scaleV );
				} else {
					triSoup->generatePlanarFaceUVs( false, scaleU, scaleV );
				}
				++trisoupsUpdated;
				facesUpdated += dryCount;
			}
			SceneChangeNotify();
			QJsonObject out;
			out["mode"] = mode;
			if ( axisMode ){
				out["axis"] = axisName.isEmpty() ? QStringLiteral( "auto" ) : axisName;
			}
			QJsonArray scale;
			scale.append( static_cast<double>( scaleU ) );
			scale.append( static_cast<double>( scaleV ) );
			out["scale"] = scale;
			out["trisoups_updated"] = static_cast<double>( trisoupsUpdated );
			out["faces_updated"] = static_cast<double>( facesUpdated );
			return out;
		} );
		if ( data.contains( "__error" ) ){
			return data["__error"].toObject();
		}
		return okReply( data );
	}

	void trisoupTextureSize( TriSoup& triSoup, std::size_t& width, std::size_t& height ){
		width = 0;
		height = 0;
		IShader* shader = QERApp_Shader_ForName( triSoup.GetShader() );
		if ( shader != nullptr ){
			if ( qtexture_t* texture = shader->getTexture() ){
				width = texture->width;
				height = texture->height;
			}
			shader->DecRef();
		}
	}

	QJsonObject toolSetTrisoupUVs( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( *instance );
		if ( triSoupInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a trisoup" );
		}
		TriSoup* triSoup = Node_getTriSoup( instance->path().top().get() );
		if ( triSoup == nullptr ){
			return errReply( "internal", "trisoup instance has no mesh" );
		}
		const QJsonArray corners = args["corners"].toArray();
		if ( corners.isEmpty() ){
			return errReply( "invalid_args", "corners must be a non-empty array of {polygon,corner,u,v}" );
		}
		struct CornerEdit {
			std::size_t polygon;
			std::size_t corner;
			Vector2 uv;
		};
		QVector<CornerEdit> edits;
		for ( const QJsonValue& value : corners ){
			if ( !value.isObject() ){
				return errReply( "invalid_args", "each corner must be an object" );
			}
			const QJsonObject obj = value.toObject();
			const int polygon = obj["polygon"].toInt( -1 );
			const int corner = obj["corner"].toInt( -1 );
			if ( polygon < 0 || static_cast<std::size_t>( polygon ) >= triSoup->polygonCount() ){
				return errReply( "invalid_args",
					QStringLiteral( "polygon index %1 out of range (trisoup has %2 polygons)" ).arg( polygon ).arg( triSoup->polygonCount() ) );
			}
			const TriSoupFace& face = triSoup->polygon( static_cast<std::size_t>( polygon ) );
			if ( corner < 0 || static_cast<std::size_t>( corner ) >= face.m_vertices.size() ){
				return errReply( "invalid_args",
					QStringLiteral( "corner index %1 out of range for polygon %2 (%3 corners)" ).arg( corner ).arg( polygon ).arg( face.m_vertices.size() ) );
			}
			Vector2 uv;
			if ( !uvVec2FromJson( QJsonArray{ obj["u"], obj["v"] }, uv ) ){
				return errReply( "invalid_args", QStringLiteral( "invalid u/v for polygon %1 corner %2" ).arg( polygon ).arg( corner ) );
			}
			edits.push_back( { static_cast<std::size_t>( polygon ), static_cast<std::size_t>( corner ), uv } );
		}
		QJsonObject data = withUndo( McpTools::kSetTrisoupUVs, [&]() -> QJsonObject {
			// Build new UV arrays per touched polygon; untextured faces start
			// from zero for the corners not listed.
			std::map<std::size_t, std::vector<Vector2>> updated;
			for ( const CornerEdit& edit : edits ){
				const TriSoupFace& face = triSoup->polygon( edit.polygon );
				auto found = updated.find( edit.polygon );
				if ( found == updated.end() ){
					std::vector<Vector2> uvs = face.hasUVs() ? face.m_uvs : std::vector<Vector2>( face.m_vertices.size(), Vector2( 0.0f, 0.0f ) );
					found = updated.emplace( edit.polygon, std::move( uvs ) ).first;
				}
				found->second[edit.corner] = edit.uv;
			}
			std::vector<std::size_t> changed;
			for ( const auto& entry : updated ){
				const TriSoupFace& face = triSoup->polygon( entry.first );
				bool differs = !face.hasUVs();
				if ( !differs ){
					for ( std::size_t i = 0; i < entry.second.size(); ++i ){
						if ( std::fabs( entry.second[i].x() - face.m_uvs[i].x() ) > 1e-6f ||
						     std::fabs( entry.second[i].y() - face.m_uvs[i].y() ) > 1e-6f ){
							differs = true;
							break;
						}
					}
				}
				if ( differs ){
					changed.push_back( entry.first );
				}
			}
			if ( !changed.empty() ){
				triSoup->undoSave();
				for ( const std::size_t polygon : changed ){
					triSoup->setPolygonUVs( polygon, updated[polygon] );
				}
				triSoup->refreshUVData();
				TriSoup_textureChanged();
				SceneChangeNotify();
			}
			QJsonObject out;
			out["handle"] = registerHandle( *instance );
			out["corners_set"] = static_cast<double>( edits.size() );
			out["faces_changed"] = static_cast<double>( changed.size() );
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolTransformTrisoupUVs( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( *instance );
		if ( triSoupInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a trisoup" );
		}
		TriSoup* triSoup = Node_getTriSoup( instance->path().top().get() );
		if ( triSoup == nullptr ){
			return errReply( "internal", "trisoup instance has no mesh" );
		}
		// Selected corner groups keyed by polygon; empty means whole-trisoup.
		std::map<std::size_t, std::set<std::size_t>> selectedCorners;
		bool explicitSelection = false;
		if ( args.contains( "corners" ) ){
			explicitSelection = true;
			const QJsonArray corners = args["corners"].toArray();
			if ( corners.isEmpty() ){
				return errReply( "invalid_args", "corners must be a non-empty array of {polygon,corner}" );
			}
			for ( const QJsonValue& value : corners ){
				if ( !value.isObject() ){
					return errReply( "invalid_args", "each corner must be an object with polygon and corner" );
				}
				const QJsonObject obj = value.toObject();
				const int polygon = obj["polygon"].toInt( -1 );
				const int corner = obj["corner"].toInt( -1 );
				if ( polygon < 0 || static_cast<std::size_t>( polygon ) >= triSoup->polygonCount() ){
					return errReply( "invalid_args",
						QStringLiteral( "polygon index %1 out of range (trisoup has %2 polygons)" ).arg( polygon ).arg( triSoup->polygonCount() ) );
				}
				const TriSoupFace& face = triSoup->polygon( static_cast<std::size_t>( polygon ) );
				if ( corner < 0 || static_cast<std::size_t>( corner ) >= face.m_vertices.size() ){
					return errReply( "invalid_args",
						QStringLiteral( "corner index %1 out of range for polygon %2 (%3 corners)" ).arg( corner ).arg( polygon ).arg( face.m_vertices.size() ) );
				}
				if ( !face.hasUVs() ){
					return errReply( "precondition",
						QStringLiteral( "polygon %1 has no UVs (run trisoup_auto_uv or set_trisoup_uvs first)" ).arg( polygon ) );
				}
				selectedCorners[static_cast<std::size_t>( polygon )].insert( static_cast<std::size_t>( corner ) );
			}
		} else if ( args.contains( "vertex_id" ) ){
			explicitSelection = true;
			const double vertexValue = args["vertex_id"].toDouble( -1.0 );
			if ( !finiteNumber( vertexValue ) || vertexValue < 0.0 || vertexValue > 4294967295.0 ){
				return errReply( "invalid_args", "vertex_id must be a trisoup vertex id (see get_trisoup)" );
			}
			const TriSoupId vertexId = static_cast<TriSoupId>( vertexValue );
			bool foundId = false;
			for ( std::size_t fi = 0; fi < triSoup->polygonCount(); ++fi ){
				const TriSoupFace& face = triSoup->polygon( fi );
				if ( !face.hasUVs() ){
					continue;
				}
				for ( std::size_t ci = 0; ci < face.m_vertices.size(); ++ci ){
					if ( face.m_vertices[ci] == vertexId ){
						selectedCorners[fi].insert( ci );
						foundId = true;
					}
				}
			}
			if ( !foundId ){
				return errReply( "not_found", QStringLiteral( "no displayed UV corner uses vertex id %1" ).arg( vertexValue ) );
			}
		} else if ( args.contains( "polygon" ) ){
			explicitSelection = true;
			const int polygon = args["polygon"].toInt( -1 );
			if ( polygon < 0 || static_cast<std::size_t>( polygon ) >= triSoup->polygonCount() ){
				return errReply( "invalid_args",
					QStringLiteral( "polygon index %1 out of range (trisoup has %2 polygons)" ).arg( polygon ).arg( triSoup->polygonCount() ) );
			}
			const TriSoupFace& face = triSoup->polygon( static_cast<std::size_t>( polygon ) );
			if ( !face.hasUVs() ){
				return errReply( "precondition",
					QStringLiteral( "polygon %1 has no UVs (run trisoup_auto_uv or set_trisoup_uvs first)" ).arg( polygon ) );
			}
			for ( std::size_t ci = 0; ci < face.m_vertices.size(); ++ci ){
				selectedCorners[static_cast<std::size_t>( polygon )].insert( ci );
			}
		} else {
			for ( std::size_t fi = 0; fi < triSoup->polygonCount(); ++fi ){
				const TriSoupFace& face = triSoup->polygon( fi );
				if ( !face.hasUVs() ){
					continue;
				}
				for ( std::size_t ci = 0; ci < face.m_vertices.size(); ++ci ){
					selectedCorners[fi].insert( ci );
				}
			}
		}
		(void)explicitSelection;
		if ( selectedCorners.empty() ){
			return errReply( "precondition", "trisoup has no UVs (run trisoup_auto_uv or set_trisoup_uvs first)" );
		}
		// Default pivot: bounds center of the affected corners.
		float minU = FLT_MAX, minV = FLT_MAX, maxU = -FLT_MAX, maxV = -FLT_MAX;
		for ( const auto& entry : selectedCorners ){
			const TriSoupFace& face = triSoup->polygon( entry.first );
			for ( const std::size_t corner : entry.second ){
				const Vector2& uv = face.m_uvs[corner];
				minU = std::min( minU, uv.x() );
				minV = std::min( minV, uv.y() );
				maxU = std::max( maxU, uv.x() );
				maxV = std::max( maxV, uv.y() );
			}
		}
		const Vector2 defaultPivot( ( minU + maxU ) * 0.5f, ( minV + maxV ) * 0.5f );
		std::size_t texW = 0, texH = 0;
		trisoupTextureSize( *triSoup, texW, texH );
		Matrix4 transform;
		QString error;
		if ( !buildUvTransformMatrix( args, defaultPivot, texW, texH, transform, error ) ){
			return errReply( "invalid_args", error );
		}
		QJsonObject data = withUndo( McpTools::kTransformTrisoupUVs, [&]() -> QJsonObject {
			std::map<std::size_t, std::vector<Vector2>> updated;
			std::size_t cornersTransformed = 0;
			for ( const auto& entry : selectedCorners ){
				const TriSoupFace& face = triSoup->polygon( entry.first );
				std::vector<Vector2> uvs = face.m_uvs;
				bool differs = false;
				for ( const std::size_t corner : entry.second ){
					const Vector3 transformed = matrix4_transformed_point(
						transform, Vector3( uvs[corner].x(), uvs[corner].y(), 0.0f ) );
					const Vector2 next( transformed.x(), transformed.y() );
					if ( std::fabs( next.x() - uvs[corner].x() ) > 1e-6f ||
					     std::fabs( next.y() - uvs[corner].y() ) > 1e-6f ){
						differs = true;
					}
					uvs[corner] = next;
					++cornersTransformed;
				}
				if ( differs ){
					updated[entry.first] = std::move( uvs );
				}
			}
			if ( !updated.empty() ){
				triSoup->undoSave();
				for ( const auto& entry : updated ){
					triSoup->setPolygonUVs( entry.first, entry.second );
				}
				triSoup->refreshUVData();
				TriSoup_textureChanged();
				SceneChangeNotify();
			}
			QJsonObject out;
			out["handle"] = registerHandle( *instance );
			out["corners_transformed"] = static_cast<double>( cornersTransformed );
			out["faces_changed"] = static_cast<double>( updated.size() );
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolSetTrisoupFlags( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( *instance );
		if ( triSoupInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a trisoup" );
		}
		TriSoup* triSoup = Node_getTriSoup( instance->path().top().get() );
		if ( triSoup == nullptr ){
			return errReply( "internal", "trisoup instance has no mesh" );
		}
		int contentFlags = triSoup->ContentFlags();
		int surfaceFlags = triSoup->SurfaceFlags();
		int collisionType = triSoup->CollisionType();
		const auto readFlagInt = [&args]( const char* name, int& out ) -> QJsonObject {
			if ( !args.contains( name ) ){
				return QJsonObject();
			}
			const double raw = args[name].toDouble();
			if ( !finiteNumber( raw ) || raw < -2147483648.0 || raw > 4294967295.0 || std::floor( raw ) != raw ){
				return errReply( "invalid_args", QStringLiteral( "%1 must be a 32-bit integer" ).arg( name ) );
			}
			// Keep the signed bit pattern for unsigned values >= 2^31 (e.g. CONTENTS_NODROP).
			out = static_cast<int>( static_cast<qint64>( raw > 2147483647.0 ? raw - 4294967296.0 : raw ) );
			return QJsonObject();
		};
		QJsonObject parseError = readFlagInt( "content_flags", contentFlags );
		if ( !parseError.isEmpty() ){
			return parseError;
		}
		parseError = readFlagInt( "surface_flags", surfaceFlags );
		if ( !parseError.isEmpty() ){
			return parseError;
		}
		parseError = readFlagInt( "collision_type", collisionType );
		if ( !parseError.isEmpty() ){
			return parseError;
		}
		// Legacy name for the same third flag int.
		parseError = readFlagInt( "value", collisionType );
		if ( !parseError.isEmpty() ){
			return parseError;
		}
		if ( args.contains( "nonsolid" ) ){
			if ( !args["nonsolid"].isBool() ){
				return errReply( "invalid_args", "nonsolid must be a boolean" );
			}
			collisionType = args["nonsolid"].toBool()
				? static_cast<int>( TriSoupCollisionType::None )
				: static_cast<int>( TriSoupCollisionType::Extrude );
		}
		QJsonObject data = withUndo( McpTools::kSetTrisoupFlags, [&]() -> QJsonObject {
			triSoup->SetFlags( contentFlags, surfaceFlags, collisionType );
			QJsonObject out;
			out["handle"] = registerHandle( *instance );
			out["content_flags"] = static_cast<double>( triSoup->ContentFlags() );
			out["surface_flags"] = static_cast<double>( triSoup->SurfaceFlags() );
			out["collision_type"] = static_cast<double>( triSoup->CollisionType() );
			out["value"] = static_cast<double>( triSoup->CollisionType() ); // legacy alias
			out["nonsolid"] = triSoup->IsNonsolid();
			return out;
		} );
		return okReply( data );
	}

	QJsonObject toolSelectTrisoupFaces( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( *instance );
		if ( triSoupInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a trisoup" );
		}
		TriSoup* triSoup = Node_getTriSoup( instance->path().top().get() );
		if ( triSoup == nullptr ){
			return errReply( "internal", "trisoup instance has no mesh" );
		}
		SelectionSystem& sel = GlobalSelectionSystem();
		if ( !args["add"].toBool( false ) ){
			sel.setSelectedAll( false );
			sel.setSelectedAllComponents( false );
		}
		Instance_setSelected( *instance, true );
		sel.SetMode( SelectionSystem::eComponent );
		sel.SetComponentMode( SelectionSystem::eFace );
		ComponentSelectionState state;
		if ( args["add"].toBool( false ) ){
			state = triSoupInstance->exportComponentSelection();
		}
		for ( const QJsonValue& value : args["indices"].toArray() ){
			const int index = value.toInt( -1 );
			if ( index < 0 || static_cast<std::size_t>( index ) >= triSoup->polygonCount() ){
				return errReply( "invalid_args",
					QStringLiteral( "polygon index %1 out of range (trisoup has %2 polygons)" ).arg( index ).arg( triSoup->polygonCount() ) );
			}
			state.m_faces.push_back( TriSoup_faceKey( triSoup->polygon( static_cast<std::size_t>( index ) ).m_id, c_trisoupPolygonFace ) );
		}
		triSoupInstance->importComponentSelection( state );
		SceneChangeNotify();
		QJsonObject data;
		data["handle"] = registerHandle( *instance );
		data["selected_faces"] = static_cast<double>( triSoupInstance->selectedFaceIds().size() );
		return okReply( data );
	}

	QJsonObject toolSelectTrisoupEdges( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( *instance );
		if ( triSoupInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a trisoup" );
		}
		TriSoup* triSoup = Node_getTriSoup( instance->path().top().get() );
		if ( triSoup == nullptr ){
			return errReply( "internal", "trisoup instance has no mesh" );
		}
		SelectionSystem& sel = GlobalSelectionSystem();
		if ( !args["add"].toBool( false ) ){
			sel.setSelectedAll( false );
			sel.setSelectedAllComponents( false );
		}
		Instance_setSelected( *instance, true );
		sel.SetMode( SelectionSystem::eComponent );
		sel.SetComponentMode( SelectionSystem::eEdge );
		ComponentSelectionState state;
		if ( args["add"].toBool( false ) ){
			state = triSoupInstance->exportComponentSelection();
		}
		for ( const QJsonValue& value : args["indices"].toArray() ){
			const int index = value.toInt( -1 );
			if ( index < 0 || static_cast<std::size_t>( index ) >= triSoup->edgeCount() ){
				return errReply( "invalid_args",
					QStringLiteral( "edge index %1 out of range (trisoup has %2 edges)" ).arg( index ).arg( triSoup->edgeCount() ) );
			}
			const TriSoupEdge& edge = triSoup->edge( static_cast<std::size_t>( index ) );
			state.m_edges.push_back( TriSoup_edgeKey( edge.m_first, edge.m_second ) );
		}
		triSoupInstance->importComponentSelection( state );
		SceneChangeNotify();
		QJsonObject data;
		data["handle"] = registerHandle( *instance );
		data["selected_edges"] = static_cast<double>( triSoupInstance->selectedEdgeKeys().size() );
		return okReply( data );
	}

	QJsonObject toolSelectTrisoupVertices( const QJsonObject& args ){
		QJsonObject errorReply;
		scene::Instance* instance = resolveTarget( args, errorReply );
		if ( instance == nullptr ){
			return errorReply;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( *instance );
		if ( triSoupInstance == nullptr ){
			return errReply( "precondition", "handle does not refer to a trisoup" );
		}
		TriSoup* triSoup = Node_getTriSoup( instance->path().top().get() );
		if ( triSoup == nullptr ){
			return errReply( "internal", "trisoup instance has no mesh" );
		}
		const bool add = args["add"].toBool( false );
		SelectionSystem& sel = GlobalSelectionSystem();
		if ( !add ){
			sel.setSelectedAll( false );
			sel.setSelectedAllComponents( false );
		}
		Instance_setSelected( *instance, true );
		sel.SetMode( SelectionSystem::eComponent );
		sel.SetComponentMode( SelectionSystem::eVertex );
		ComponentSelectionState state;
		if ( add ){
			state = triSoupInstance->exportComponentSelection();
		}
		for ( const QJsonValue& value : args["indices"].toArray() ){
			const int index = value.toInt( -1 );
			if ( index < 0 || static_cast<std::size_t>( index ) >= triSoup->vertexCount() ){
				return errReply( "invalid_args",
					QStringLiteral( "vertex index %1 out of range (trisoup has %2 vertices)" ).arg( index ).arg( triSoup->vertexCount() ) );
			}
			state.m_vertices.push_back( triSoup->vertexId( static_cast<std::size_t>( index ) ) );
		}
		triSoupInstance->importComponentSelection( state );
		SceneChangeNotify();
		QJsonObject data;
		data["handle"] = registerHandle( *instance );
		data["selected_vertices"] = static_cast<double>( triSoupInstance->selectedVertexIds().size() );
		return okReply( data );
	}
#endif

	QJsonObject toolSetMcpDeveloperMode( const QJsonObject& args ){
		const bool enabled = args["enabled"].toBool( false );
		QString pythonPath;
		if ( enabled ){
			pythonPath = QStandardPaths::findExecutable( "python3" );
			if ( pythonPath.isEmpty() ){
				pythonPath = QStandardPaths::findExecutable( "python" );
			}
			if ( pythonPath.isEmpty() ){
				pythonPath = QStandardPaths::findExecutable( "py" );
			}
			if ( pythonPath.isEmpty() ){
				return errReply( "precondition",
					"no Python interpreter found on PATH (python3/python/py)",
					"developer mode requires Python; ask the user before enabling it any other way" );
			}
		}
		g_mcpDeveloper = enabled;
		m_log.setRingCap( enabled ? 20000 : 2000 );
		globalOutputStream() << "MCP developer mode " << ( enabled ? "enabled" : "disabled" )
		                     << " via MCP tool" << '\n';
		QJsonObject data;
		data["developer_mode"] = enabled;
		data["python"] = pythonPath;
		data["log_ring_cap"] = static_cast<double>( m_log.ringCap() );
		return okReply( data, enabled ? "Developer mode enabled (Python tools may now attach)" : "Developer mode disabled" );
	}

	// --- developer tools -----------------------------------------------------

	QJsonObject toolBridgeInfo( const QJsonObject& ){
		QJsonObject data;
		data["connections"] = m_sockets.size();
		data["pending_calls"] = m_calls.size();
		data["deferred"] = m_deferred.size();
		data["log_ring_lines"] = static_cast<double>( m_log.ringSize() );
		data["log_ring_cap"] = static_cast<double>( m_log.ringCap() );
		data["latest_log_seq"] = static_cast<double>( m_log.latestSeq() );
		data["developer_mode"] = developerMode();
		data["enabled"] = g_mcpEnable;
		data["trace_lines"] = static_cast<double>( m_trace.size() );
		data["handles"] = m_handles.size();
		data["generation"] = static_cast<double>( m_generation );
		{
			QJsonArray toolNames;
			for ( const QString& n : supportedToolNames() ){
				toolNames.append( n );
			}
			data["supported_tools"] = toolNames;
		}
		return okReply( data );
	}

	QJsonObject toolBridgeTrace( const QJsonObject& args ){
		int lines = args["lines"].toInt( 100 );
		if ( lines < 1 ) lines = 1;
		if ( lines > 500 ) lines = 500;
		QJsonArray out;
		int skip = static_cast<int>( m_trace.size() ) - lines;
		if ( skip < 0 ) skip = 0;
		for ( std::size_t i = static_cast<std::size_t>( skip ); i < m_trace.size(); ++i ){
			out.append( m_trace[i] );
		}
		QJsonObject data;
		data["trace"] = out;
		return okReply( data );
	}

	QJsonObject toolSetLogLevel( const QJsonObject& args ){
		const int level = args["level"].toInt( 1 );
		m_log.setRingCap( level >= 2 ? 20000 : 2000 );
		QJsonObject data;
		data["level"] = level;
		data["ring_cap"] = static_cast<double>( m_log.ringCap() );
		return okReply( data, QStringLiteral( "log level set to %1" ).arg( level ) );
	}

	QJsonObject toolTestSlow( const QJsonObject& args, CallCtx& ctx ){
		const int delayMs = args["delay_ms"].toInt( 1200 );
		armDeferredFor( ctx, delayMs, [](){
			QJsonObject data;
			data["slow"] = true;
			return okReply( data, "slow test complete" );
		} );
		QJsonObject deferred;
		deferred["__deferred"] = true;
		return deferred;
	}

	QJsonObject toolTestProgress( const QJsonObject&, CallCtx& ctx ){
		for ( int i = 1; i <= 3; ++i ){
			emitProgressFor( ctx, i, 3, QStringLiteral( "step %1" ).arg( i ) );
		}
		QJsonObject data;
		data["done"] = true;
		return okReply( data, "progress test complete" );
	}

	QJsonObject toolTestImage( const QJsonObject& ){
		const QByteArray png = QByteArray::fromBase64(
			"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8Xw8AAwMCAO+ip1sAAAAASUVORK5CYII=" );
		QJsonObject img;
		img["mimeType"] = "image/png";
		img["data"] = QString::fromLatin1( png.toBase64() );
		img["width"] = 1;
		img["height"] = 1;
		img["caption"] = "developer test image (1x1)";
		QJsonObject data;
		data["width"] = 1;
		data["height"] = 1;
		QJsonObject reply = okReply( data, "Developer test image" );
		reply["images"] = QJsonArray{ img };
		return reply;
	}
};

struct CallCtxAccess {};

void CallCtx::progress( int current, int total, const QString& message ){
	if ( bridge != nullptr ){
		bridge->emitProgressFor( *this, current, total, message );
	}
}

Bridge* g_bridge = nullptr;

} // namespace

void Mcp_constructPreferences( PreferencesPage& page ){
	auto* enabled = page.appendCheckBox( "enabled", "MCP/enableBridge", g_mcpEnable );
	enabled->setToolTip( "Listen on 127.0.0.1 for the netradiant-mcp shim. Requires a restart of NetRadiant to take effect." );
	auto* developer = page.appendCheckBox( "developer (requires python)", "MCP/developer", g_mcpDeveloper );
	developer->setToolTip( "Developer mode: allow the tools/mcp/dev Python harness and _bridge_*/_test_* debugging tools. Leave off unless developing MCP itself. Requires a restart." );
	Widget_connectToggleDependency( developer, enabled );
}

namespace {
void onMapValidChangedStatic(){
	if ( g_bridge != nullptr ){
		g_bridge->onMapValidChanged();
	}
}

struct MapValidEnv {
};
inline void onMapValidChangedFree( MapValidEnv& ){
	onMapValidChangedStatic();
}
typedef ReferenceCaller<MapValidEnv, void(), &onMapValidChangedFree> MapValidChangedCaller;
MapValidEnv g_mapValidEnv;
}

void MCPBridge_Construct(){
	GlobalPreferenceSystem().registerPreference( "MCP/enableBridge",
		BoolImportStringCaller( g_mcpEnable ), BoolExportStringCaller( g_mcpEnable ) );
	GlobalPreferenceSystem().registerPreference( "MCP/developer",
		BoolImportStringCaller( g_mcpDeveloper ), BoolExportStringCaller( g_mcpDeveloper ) );
	PreferencesDialog_addMcpPreferences( makeCallbackF( &Mcp_constructPreferences ) );
	Map_addValidCallback( g_map, MapValidChangedCaller( g_mapValidEnv ) );

	g_bridge = new Bridge();
	g_bridge->startDeferred();
}

void MCPBridge_Destroy(){
	if ( g_bridge != nullptr ){
		g_bridge->stop();
		delete g_bridge;
		g_bridge = nullptr;
	}
}
