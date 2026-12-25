// netradiant-mcp — native stdio MCP server for NetRadiant.
//
// Launched by any MCP host (OpenCode, Claude Desktop, Cursor, ...) as a child
// process; speaks MCP (JSON-RPC 2.0, newline-delimited) on stdin/stdout and
// forwards tool calls to the in-editor bridge over a private loopback-TCP
// protocol (see studies/mcp_support_study.md §4.4/§9). No Python required.
//
// stdout carries MCP frames only; all logging goes to stderr. The tool
// catalog is static (mcp_tool_catalog.h), so tools/list works with the
// editor closed; calls then fail with a clean no_bridge isError result.

#include <QtCore>
#include <QtNetwork>

#include <atomic>
#include <cstdio>
#include <functional>
#include <mutex>
#include <thread>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

#include "mcp_tool_catalog.h"

namespace {

using McpCatalog::kTools;
using McpCatalog::kResources;

constexpr std::size_t kMaxFrameBytes = 16 * 1024 * 1024;
constexpr std::size_t kMaxTextBytes = 256 * 1024;

void logStderr(const char* text) {
	std::fputs(text, stderr);
	std::fputc('\n', stderr);
	std::fflush(stderr);
}

QString compactJson(const QJsonObject& obj) {
	return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

QString idKey(const QJsonValue& id) {
	if (id.isString()) {
		return QLatin1String("s:") + id.toString();
	}
	if (id.isDouble()) {
		return QLatin1String("n:") + QString::number(id.toDouble(), 'g', 17);
	}
	return QLatin1String("null");
}

QJsonObject makeErrorReply(const char* code, const QString& message, const QString& hint = {}) {
	QJsonObject err;
	err["code"] = code;
	err["message"] = message;
	if (!hint.isEmpty()) {
		err["hint"] = hint;
	}
	QJsonObject reply;
	reply["ok"] = false;
	reply["error"] = err;
	return reply;
}

struct Opts {
	QString discoveryDir; // env RADIANT_MCP_DISCOVERY or --discovery-dir (dir containing bridge-*.json)
	int pid = 0;          // 0 = any
	bool mock = false;
	bool selfTest = false;
	bool checkBridge = false;
	bool printConfig = false;
	bool showVersion = false;
};

// ---------------- mock tool behaviors (shared by fake + socket mock) ----------------

struct MockReply {
	QJsonObject reply;
	bool deferred = false; // _slow: reply produced later by caller
};

MockReply mockDispatch(const QString& tool, const QJsonObject& args, const QString& callToken,
                       const std::function<void(int, int, const QString&)>& onProgress) {
	QJsonObject data;
	QJsonObject reply;
	reply["ok"] = true;
	reply["log"] = QJsonObject{{"info", ""}, {"warn", ""}, {"error", ""}};
	reply["undo"] = QJsonObject{{"before", 0}, {"after", 0}, {"added", 0}};

	if (tool == QLatin1String("_fail")) {
		return { makeErrorReply("invalid_args", "mock failure", "this is the hint"), false };
	}
	if (tool == QLatin1String("_slow")) {
		data["slow"] = true;
		reply["data"] = data;
		(void)callToken;
		return { reply, true };
	}
	if (tool == QLatin1String("_progress")) {
		for (int i = 1; i <= 3; ++i) {
			onProgress(i, 3, QStringLiteral("step %1").arg(i));
		}
		data["done"] = true;
		reply["data"] = data;
		return { reply, false };
	}
	if (tool == QLatin1String("_image")) {
		// 1x1 transparent PNG.
		const QByteArray png = QByteArray::fromBase64(
			"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8Xw8AAwMCAO+ip1sAAAAASUVORK5CYII=");
		QJsonObject img;
		img["mimeType"] = "image/png";
		img["data"] = QString::fromLatin1(png.toBase64());
		img["width"] = 1;
		img["height"] = 1;
		img["caption"] = "mock image";
		reply["images"] = QJsonArray{ img };
		data["width"] = 1;
		data["height"] = 1;
		reply["data"] = data;
		reply["text"] = "Mock screenshot";
		return { reply, false };
	}
	if (tool == QLatin1String("_echo")) {
		data["echo"] = args;
		data["tool"] = tool;
		reply["data"] = data;
		return { reply, false };
	}
	// Any catalog tool against the mock: succeed with a marker payload.
	data["mock"] = true;
	data["tool"] = tool;
	reply["data"] = data;
	return { reply, false };
}

QStringList mockToolNames() {
	QStringList names;
	for (const auto& t : kTools) {
		names << t.name;
	}
	names << "_echo" << "_fail" << "_progress" << "_image" << "_slow";
	return names;
}

std::vector<McpCatalog::ToolDef> mockToolDefs() {
	std::vector<McpCatalog::ToolDef> defs(std::begin(kTools), std::end(kTools));
	defs.push_back({ "_echo", "Mock echo", "Mock tool: returns its arguments.",
	                 R"({"type":"object","properties":{},"additionalProperties":true})", true, false, true });
	defs.push_back({ "_fail", "Mock fail", "Mock tool: always fails.",
	                 R"({"type":"object","properties":{},"additionalProperties":false})", true, false, true });
	defs.push_back({ "_progress", "Mock progress", "Mock tool: emits progress then succeeds.",
	                 R"({"type":"object","properties":{},"additionalProperties":false})", true, false, true });
	defs.push_back({ "_image", "Mock image", "Mock tool: returns a 1x1 PNG image with caption.",
	                 R"({"type":"object","properties":{},"additionalProperties":false})", true, false, true });
	defs.push_back({ "_slow", "Mock slow", "Mock tool: replies after a delay (cancellation test).",
	                 R"({"type":"object","properties":{},"additionalProperties":false})", true, false, true });
	return defs;
}

// ---------------- bridge interface ----------------

class BridgeIface {
public:
	virtual ~BridgeIface() = default;
	using ReplyFn = std::function<void(const QJsonObject&)>;
	using ProgressFn = std::function<void(int, int, const QString&)>;
	virtual void call(const QString& tool, const QJsonObject& args, const QString& callToken,
	                  ProgressFn onProgress, ReplyFn onReply) = 0;
	virtual void cancel(const QString& callToken) = 0;
	virtual bool available() = 0;
	virtual QStringList supportedTools() = 0;
	virtual QString unavailableText() = 0;
};

// In-process fake bridge for --self-test.
class FakeBridge : public BridgeIface {
public:
	bool available() override { return true; }
	QStringList supportedTools() override { return mockToolNames(); }
	QString unavailableText() override { return "fake bridge is always available"; }

	void call(const QString& tool, const QJsonObject& args, const QString& callToken,
	          ProgressFn onProgress, ReplyFn onReply) override {
		if (tool == QLatin1String("_slow")) {
			auto* timer = new QTimer();
			timer->setSingleShot(true);
			QObject::connect(timer, &QTimer::timeout, timer, [timer, onReply]() {
				QJsonObject data;
				data["slow"] = true;
				QJsonObject reply;
				reply["ok"] = true;
				reply["data"] = data;
				reply["log"] = QJsonObject{{"info", ""}, {"warn", ""}, {"error", ""}};
				reply["undo"] = QJsonObject{{"before", 0}, {"after", 0}, {"added", 0}};
				onReply(reply);
				timer->deleteLater();
			});
			timer->start(1200);
			(void)callToken;
			return;
		}
		MockReply r = mockDispatch(tool, args, callToken, onProgress);
		onReply(r.reply);
	}

	void cancel(const QString& callToken) override { (void)callToken; }
};

// ---------------- discovery ----------------

struct BridgeCandidate {
	int port = 0;
	QString token;
	int pid = 0;
	QString filePath;
	QJsonObject file;
};

QStringList discoveryDirs(const Opts& opts) {
	QStringList dirs;
	if (!opts.discoveryDir.isEmpty()) {
		dirs << opts.discoveryDir;
		return dirs;
	}
	const QString envDir = qEnvironmentVariable("RADIANT_MCP_DISCOVERY");
	if (!envDir.isEmpty()) {
		dirs << envDir;
		return dirs;
	}
	const QString exeDir = QCoreApplication::applicationDirPath();
	const auto addGlobs = [&dirs](const QString& base) {
		QDir d(base);
		if (!d.exists()) {
			return;
		}
		const QStringList subs = d.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
		for (const QString& s : subs) {
			dirs << QDir(base).filePath(s + "/mcp");
		}
		// Also allow the base itself to be the mcp dir.
		dirs.prepend(base);
	};
	addGlobs(QDir(exeDir).filePath("settings")); // portable install
	const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
	if (!appData.isEmpty()) {
		addGlobs(appData); // %APPDATA%/NetRadiantSettings/<ver>/mcp on Windows
	}
	const QString home = QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
	if (!home.isEmpty()) {
		addGlobs(QDir(home).filePath(".netradiant"));
	}
	dirs.removeDuplicates();
	return dirs;
}

QList<BridgeCandidate> scanCandidates(const QStringList& dirs, int pidFilter) {
	QList<BridgeCandidate> out;
	for (const QString& dir : dirs) {
		QDir d(dir);
		if (!d.exists()) {
			continue;
		}
		const QStringList files = d.entryList({ "bridge-*.json" }, QDir::Files);
		for (const QString& f : files) {
			QFile file(d.filePath(f));
			if (!file.open(QIODevice::ReadOnly)) {
				continue;
			}
			const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
			if (!doc.isObject()) {
				continue;
			}
			const QJsonObject obj = doc.object();
			BridgeCandidate c;
			c.port = obj["port"].toInt();
			c.token = obj["token"].toString();
			c.pid = obj["pid"].toInt();
			c.filePath = d.filePath(f);
			c.file = obj;
			if (c.port <= 0 || c.token.isEmpty()) {
				continue;
			}
			if (pidFilter > 0 && c.pid != pidFilter) {
				continue;
			}
			out << c;
		}
	}
	return out;
}

// ---------------- real bridge client (loopback TCP) ----------------

class BridgeClient : public QObject, public BridgeIface {
public:
	explicit BridgeClient(const Opts& opts) : m_opts(opts) {}

	bool available() override { return m_state == State::Ready; }
	QStringList supportedTools() override { return m_supported; }
	QString unavailableText() override { return m_unavailable; }

	void call(const QString& tool, const QJsonObject& args, const QString& callToken,
	          ProgressFn onProgress, ReplyFn onReply) override {
		Pending p;
		p.callToken = callToken;
		p.onProgress = std::move(onProgress);
		p.onReply = std::move(onReply);
		p.tool = tool;
		p.args = args;
		m_waiting.push_back(std::move(p));
		ensureConnected();
	}

	void cancel(const QString& callToken) override {
		for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
			if (it.value().callToken == callToken) {
				const int id = it.key();
				sendFrame(QJsonObject{
					{ "jsonrpc", "2.0" }, { "id", id }, { "method", "cancel" },
					{ "params", QJsonObject{{ "id", id }} },
				});
				Pending p = it.value();
				m_pending.erase(it);
				m_tokenToId.remove(callToken);
				if (p.onReply) {
					p.onReply(makeErrorReply("cancelled", "call cancelled"));
				}
				return;
			}
		}
	}

	// For --check-bridge: ensure connected (if possible), then invoke cb.
	void ensureReady(std::function<void(bool)> cb) {
		m_readyCallbacks.push_back(std::move(cb));
		ensureConnected();
	}

private:
	enum class State { Disconnected, Connecting, HelloSent, Ready };

	struct Pending {
		QString callToken;
		QString tool;
		QJsonObject args;
		ProgressFn onProgress;
		ReplyFn onReply;
	};

	Opts m_opts;
	QTcpSocket* m_socket = nullptr;
	State m_state = State::Disconnected;
	QByteArray m_buffer;
	QList<BridgeCandidate> m_candidates;
	int m_candidateIndex = 0;
	QMap<int, Pending> m_pending;
	QMap<QString, int> m_tokenToId;
	QList<Pending> m_waiting;
	int m_nextId = 100;
	int m_helloId = 1;
	QStringList m_supported;
	QString m_unavailable = "not connected";
	std::function<void(bool)> m_helloCb;
	QList<std::function<void(bool)>> m_readyCallbacks;

	void sendFrame(const QJsonObject& obj) {
		if (m_socket && m_socket->state() == QAbstractSocket::ConnectedState) {
			m_socket->write(compactJson(obj).toUtf8() + '\n');
		}
	}

	void ensureConnected() {
		if (m_state == State::Ready) {
			flushWaiting();
			return;
		}
		if (m_state == State::Connecting || m_state == State::HelloSent) {
			return;
		}
		m_dirsSearched = discoveryDirs(m_opts);
		m_candidates = scanCandidates(m_dirsSearched, m_opts.pid);
		m_candidateIndex = 0;
		if (m_candidates.isEmpty()) {
			m_unavailable = noBridgeReply()["error"].toObject()["message"].toString();
			failWaiting(noBridgeReply());
			notifyReady(false);
			return;
		}
		tryNextCandidate();
	}

	QStringList m_dirsSearched;

	QJsonObject noBridgeReply() const {
		return makeErrorReply("no_bridge",
			"No running NetRadiant bridge. Start Radiant and enable MCP in Preferences "
			"(MCP tab, then restart), then retry. Looked in: " +
				m_dirsSearched.join(", "));
	}

	void failWaiting(const QJsonObject& reply) {
		QList<Pending> waiting = m_waiting;
		m_waiting.clear();
		for (auto& p : waiting) {
			if (p.onReply) {
				p.onReply(reply);
			}
		}
	}

	void notifyReady(bool ok) {
		auto cbs = m_readyCallbacks;
		m_readyCallbacks.clear();
		for (auto& cb : cbs) {
			cb(ok);
		}
	}

	void tryNextCandidate() {
		if (m_candidateIndex >= m_candidates.size()) {
			m_state = State::Disconnected;
			m_unavailable = noBridgeReply()["error"].toObject()["message"].toString();
			failWaiting(noBridgeReply());
			notifyReady(false);
			return;
		}
		const BridgeCandidate c = m_candidates[m_candidateIndex];
		m_state = State::Connecting;
		if (m_socket) {
			QTcpSocket* old = m_socket;
			m_socket = nullptr;
			old->disconnect(this);
			old->abort();
			old->deleteLater();
		}
		m_socket = new QTcpSocket(this);
		QTcpSocket* sock = m_socket;
		m_buffer.clear();
		connect(sock, &QTcpSocket::connected, this, [this, sock, c]() {
			if (sock != m_socket) {
				return;
			}
			m_state = State::HelloSent;
			m_helloId = m_nextId++;
			QJsonObject hello;
			hello["jsonrpc"] = "2.0";
			hello["id"] = m_helloId;
			hello["method"] = "hello";
			hello["params"] = QJsonObject{
				{ "token", c.token }, { "protocol", 1 }, { "client", "netradiant-mcp/1.0" },
			};
			sendFrame(hello);
		});
		connect(sock, &QTcpSocket::errorOccurred, this,
		        [this, sock](QAbstractSocket::SocketError) {
			        if (sock == m_socket) {
				        onSocketError();
			        }
		        });
		connect(sock, &QTcpSocket::disconnected, this, [this, sock]() {
			if (sock == m_socket) {
				onDisconnected();
			}
		});
		connect(sock, &QTcpSocket::readyRead, this, [this, sock]() {
			if (sock == m_socket) {
				onReadyRead();
			}
		});
		// Per-candidate timeout: a stale discovery file must never stall
		// connection setup (connect errors on Windows can also arrive late).
		QTimer::singleShot(2000, this, [this, sock]() {
			if (sock == m_socket && m_state != State::Ready) {
				++m_candidateIndex;
				tryNextCandidate();
			}
		});
		sock->connectToHost(QHostAddress::LocalHost, static_cast<quint16>(c.port));
	}

	void onSocketError() {
		if (m_state == State::Connecting || m_state == State::HelloSent) {
			++m_candidateIndex;
			tryNextCandidate();
		}
	}

	void onDisconnected() {
		const bool wasReady = (m_state == State::Ready);
		m_state = State::Disconnected;
		m_supported.clear();
		m_unavailable = "connection to NetRadiant lost";
		if (wasReady || !m_pending.isEmpty()) {
			const QJsonObject reply = makeErrorReply("connection_lost",
				"connection to NetRadiant lost - state unknown, re-query before retrying "
				"(see radiant-crash.log / radiant.log in the editor settings dir)");
			QMap<int, Pending> pending = m_pending;
			m_pending.clear();
			m_tokenToId.clear();
			for (auto& p : pending) {
				if (p.onReply) {
					p.onReply(reply);
				}
			}
			notifyReady(false);
		}
	}

	void onReadyRead() {
		m_buffer += m_socket->readAll();
		while (true) {
			const int nl = m_buffer.indexOf('\n');
			if (nl < 0) {
				break;
			}
			const QByteArray line = m_buffer.left(nl);
			m_buffer.remove(0, nl + 1);
			if (!line.trimmed().isEmpty()) {
				handleLine(QString::fromUtf8(line));
			}
		}
		if (m_buffer.size() > static_cast<int>(kMaxFrameBytes)) {
			m_socket->close();
		}
	}

	void handleLine(const QString& line) {
		const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8());
		if (!doc.isObject()) {
			return;
		}
		const QJsonObject obj = doc.object();
		const QString method = obj["method"].toString();
		if (method == QLatin1String("event")) {
			const QJsonObject params = obj["params"].toObject();
			if (params["type"].toString() == QLatin1String("progress")) {
				const QString token = params["call"].toString();
				const auto it = m_tokenToId.find(token);
				if (it != m_tokenToId.end() && m_pending.contains(it.value())) {
					Pending& p = m_pending[it.value()];
					if (p.onProgress) {
						p.onProgress(params["current"].toInt(), params["total"].toInt(),
						             params["message"].toString());
					}
				}
			}
			return;
		}
		const int id = obj["id"].toInt(-1);
		if (id == m_helloId && m_state == State::HelloSent) {
			const QJsonObject result = obj["result"].toObject();
			if (result.isEmpty() || obj.contains("error")) {
				++m_candidateIndex;
				if (m_socket) {
					m_socket->disconnect();
					m_socket->close();
				}
				tryNextCandidate();
				return;
			}
			m_supported.clear();
			for (const QJsonValue& v : result["supported_tools"].toArray()) {
				m_supported << v.toString();
			}
			m_state = State::Ready;
			flushWaiting();
			notifyReady(true);
			return;
		}
		auto it = m_pending.find(id);
		if (it == m_pending.end()) {
			return;
		}
		Pending p = it.value();
		m_pending.erase(it);
		m_tokenToId.remove(p.callToken);
		if (p.onReply) {
			p.onReply(obj["result"].toObject());
		}
	}

	void flushWaiting() {
		QList<Pending> waiting = m_waiting;
		m_waiting.clear();
		for (auto& p : waiting) {
			if (!m_supported.contains(p.tool)) {
				if (p.onReply) {
					p.onReply(makeErrorReply("unsupported",
						QStringLiteral("tool %1 is not available in this editor build (shim %2, bridge supports %3 tools)")
							.arg(p.tool, McpCatalog::kServerVersion)
							.arg(m_supported.size()),
						"update NetRadiant or the MCP shim so their versions match"));
				}
				continue;
			}
			sendCall(p);
		}
	}

	void sendCall(Pending& p) {
		const int id = m_nextId++;
		m_tokenToId[p.callToken] = id;
		m_pending[id] = p;
		QJsonObject frame;
		frame["jsonrpc"] = "2.0";
		frame["id"] = id;
		frame["method"] = "call";
		frame["params"] = QJsonObject{
			{ "tool", p.tool }, { "args", p.args }, { "call", p.callToken },
		};
		sendFrame(frame);
	}
};

// ---------------- socket mock bridge (for --mock) ----------------

class MockBridgeServer : public QObject {
public:
	explicit MockBridgeServer(QObject* parent = nullptr) : QObject(parent) {
		connect(&m_server, &QTcpServer::newConnection, this, [this]() {
			while (m_server.hasPendingConnections()) {
				auto* sock = m_server.nextPendingConnection();
				connect(sock, &QTcpSocket::readyRead, this, [this, sock]() { onReadyRead(sock); });
				connect(sock, &QTcpSocket::disconnected, sock, &QTcpSocket::deleteLater);
				m_buffers[sock] = {};
				m_helloed[sock] = false;
			}
		});
	}

	bool listen() { return m_server.listen(QHostAddress::LocalHost, 0); }
	int port() const { return m_server.serverPort(); }
	QString token() const { return m_token; }

private:
	QTcpServer m_server;
	QString m_token = "mock-token-0123456789abcdef";
	QMap<QTcpSocket*, QByteArray> m_buffers;
	QMap<QTcpSocket*, bool> m_helloed;

	void send(QTcpSocket* sock, const QJsonObject& obj) {
		sock->write(compactJson(obj).toUtf8() + '\n');
	}

	void onReadyRead(QTcpSocket* sock) {
		m_buffers[sock] += sock->readAll();
		while (true) {
			const int nl = m_buffers[sock].indexOf('\n');
			if (nl < 0) {
				break;
			}
			const QByteArray line = m_buffers[sock].left(nl);
			m_buffers[sock].remove(0, nl + 1);
			if (!line.trimmed().isEmpty()) {
				handle(sock, QString::fromUtf8(line));
			}
		}
	}

	void handle(QTcpSocket* sock, const QString& line) {
		const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8());
		if (!doc.isObject()) {
			return;
		}
		const QJsonObject obj = doc.object();
		const int id = obj["id"].toInt(-1);
		const QString method = obj["method"].toString();
		const QJsonObject params = obj["params"].toObject();

		if (method == QLatin1String("hello")) {
			if (params["token"].toString() != m_token) {
				sock->close();
				return;
			}
			m_helloed[sock] = true;
			QJsonArray tools;
			for (const QString& t : mockToolNames()) {
				tools.append(t);
			}
			send(sock, QJsonObject{
				{ "jsonrpc", "2.0" }, { "id", id },
				{ "result", QJsonObject{
					{ "protocol", 1 },
					{ "editor", QJsonObject{{ "version", "mock" }, { "map", "" }} },
					{ "supported_tools", tools },
				} },
			});
			return;
		}
		if (!m_helloed.value(sock, false)) {
			sock->close();
			return;
		}
		if (method == QLatin1String("cancel")) {
			return;
		}
		if (method == QLatin1String("call")) {
			const QString tool = params["tool"].toString();
			const QJsonObject args = params["args"].toObject();
			const QString callToken = params["call"].toString();
			auto progress = [this, sock, callToken](int current, int total, const QString& msg) {
				send(sock, QJsonObject{
					{ "jsonrpc", "2.0" }, { "method", "event" },
					{ "params", QJsonObject{
						{ "type", "progress" }, { "call", callToken },
						{ "current", current }, { "total", total }, { "message", msg },
					} },
				});
			};
			if (tool == QLatin1String("_slow")) {
				QTimer::singleShot(1200, this, [this, sock, id]() {
					QJsonObject data;
					data["slow"] = true;
					QJsonObject reply;
					reply["ok"] = true;
					reply["data"] = data;
					reply["log"] = QJsonObject{{"info", ""}, {"warn", ""}, {"error", ""}};
					reply["undo"] = QJsonObject{{"before", 0}, {"after", 0}, {"added", 0}};
					if (sock->state() == QAbstractSocket::ConnectedState) {
						send(sock, QJsonObject{{ "jsonrpc", "2.0" }, { "id", id }, { "result", reply } });
					}
				});
				return;
			}
			MockReply r = mockDispatch(tool, args, callToken, progress);
			send(sock, QJsonObject{{ "jsonrpc", "2.0" }, { "id", id }, { "result", r.reply } });
		}
	}
};

// ---------------- result formatting ----------------

QJsonObject formatToolResult(const QJsonObject& reply, const QString& negotiatedVersion) {
	QJsonObject result;
	if (!reply["ok"].toBool(false)) {
		const QJsonObject err = reply["error"].toObject();
		QString text = err["code"].toString() + ": " + err["message"].toString();
		if (!err["hint"].toString().isEmpty()) {
			text += " - " + err["hint"].toString();
		}
		result["content"] = QJsonArray{ QJsonObject{{ "type", "text" }, { "text", text }} };
		result["isError"] = true;
		return result;
	}

	QStringList parts;
	const QString summary = reply["text"].toString();
	if (!summary.isEmpty()) {
		parts << summary;
	}
	const QJsonValue data = reply["data"];
	if (!data.isUndefined() && !data.isNull()) {
		QString pretty;
		QJsonDocument doc;
		if (data.isObject()) {
			doc = QJsonDocument(data.toObject());
		} else if (data.isArray()) {
			doc = QJsonDocument(data.toArray());
		} else {
			doc = QJsonDocument(QJsonObject{{ "value", data }});
		}
		pretty = QString::fromUtf8(doc.toJson(QJsonDocument::Indented));
		if (pretty.toUtf8().size() > static_cast<int>(kMaxTextBytes)) {
			pretty = pretty.left(static_cast<int>(kMaxTextBytes)) + "\n...[truncated]";
		}
		parts << pretty;
	}
	const int added = reply["undo"].toObject()["added"].toInt(0);
	if (added > 0) {
		parts << QStringLiteral("undo: +%1").arg(added);
	}
	const QJsonObject log = reply["log"].toObject();
	QStringList logLines;
	for (const char* level : { "info", "warn", "error" }) {
		const QString text = log[level].toString();
		if (!text.isEmpty()) {
			for (const QString& ln : text.split('\n')) {
				if (!ln.isEmpty()) {
					logLines << QStringLiteral("[%1] %2").arg(level, ln);
				}
			}
		}
	}
	if (!logLines.isEmpty()) {
		parts << "--- editor log ---";
		parts << logLines.join('\n');
	}

	QJsonArray content;
	QJsonArray images = reply["images"].toArray();
	for (const QJsonValue& iv : images) {
		const QJsonObject img = iv.toObject();
		const QString caption = img["caption"].toString();
		if (!caption.isEmpty()) {
			parts << QStringLiteral("Image: %1 (%2x%3)")
			               .arg(caption)
			               .arg(img["width"].toInt())
			               .arg(img["height"].toInt());
		}
	}
	content.append(QJsonObject{{ "type", "text" }, { "text", parts.join('\n') }});
	for (const QJsonValue& iv : images) {
		const QJsonObject img = iv.toObject();
		content.append(QJsonObject{
			{ "type", "image" },
			{ "data", img["data"].toString() },
			{ "mimeType", img["mimeType"].toString("image/png") },
		});
	}
	result["content"] = content;
	result["isError"] = false;
	if (data.isObject() && negotiatedVersion >= QLatin1String(McpCatalog::kStructuredContentSince)) {
		result["structuredContent"] = data;
	}
	return result;
}

// ---------------- generic schema check (required/types/enum/extra) ----------------

bool typeMatches(const QJsonValue& v, const QString& type) {
	if (type == QLatin1String("string")) return v.isString();
	if (type == QLatin1String("number")) return v.isDouble();
	if (type == QLatin1String("integer")) return v.isDouble();
	if (type == QLatin1String("boolean")) return v.isBool();
	if (type == QLatin1String("object")) return v.isObject();
	if (type == QLatin1String("array")) return v.isArray();
	return true;
}

QString checkArgsAgainstSchema(const QJsonObject& schema, const QJsonObject& args) {
	const QJsonArray required = schema["required"].toArray();
	for (const QJsonValue& rv : required) {
		if (!args.contains(rv.toString())) {
			return QStringLiteral("missing required argument: %1").arg(rv.toString());
		}
	}
	const QJsonObject props = schema["properties"].toObject();
	const bool allowExtra = schema["additionalProperties"].toBool(true);
	for (auto it = args.begin(); it != args.end(); ++it) {
		if (!props.contains(it.key())) {
			if (!allowExtra) {
				return QStringLiteral("unknown argument: %1").arg(it.key());
			}
			continue;
		}
		const QJsonObject prop = props[it.key()].toObject();
		const QString type = prop["type"].toString();
		if (!type.isEmpty() && !typeMatches(it.value(), type)) {
			return QStringLiteral("argument %1 must be of type %2").arg(it.key(), type);
		}
		if (type == QLatin1String("integer") && it.value().isDouble() &&
		    it.value().toDouble() != static_cast<double>(it.value().toInt())) {
			return QStringLiteral("argument %1 must be an integer").arg(it.key());
		}
		const QJsonArray enumVals = prop["enum"].toArray();
		if (!enumVals.isEmpty() && !enumVals.contains(it.value())) {
			return QStringLiteral("argument %1 has an unsupported value").arg(it.key());
		}
		if (type == QLatin1String("array")) {
			const int minItems = prop["minItems"].toInt(-1);
			const int maxItems = prop["maxItems"].toInt(-1);
			const int count = it.value().toArray().size();
			if (minItems >= 0 && count < minItems) {
				return QStringLiteral("argument %1 needs at least %2 items").arg(it.key()).arg(minItems);
			}
			if (maxItems >= 0 && count > maxItems) {
				return QStringLiteral("argument %1 allows at most %2 items").arg(it.key()).arg(maxItems);
			}
		}
	}
	return {};
}

// ---------------- protocol core ----------------

class ProtocolCore {
public:
	using WriteFn = std::function<void(const QJsonObject&)>;
	ProtocolCore(BridgeIface* bridge, WriteFn write, std::vector<McpCatalog::ToolDef> extraTools)
		: m_bridge(bridge), m_write(std::move(write)), m_extraTools(std::move(extraTools)) {}

	void handleLine(const QString& line) {
		QJsonParseError parseErr;
		const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8(), &parseErr);
		if (parseErr.error != QJsonParseError::NoError || doc.isNull()) {
			sendError(QJsonValue::Null, -32700, "parse error");
			return;
		}
		if (doc.isArray()) {
			sendError(QJsonValue::Null, -32600, "invalid request: batching is not supported");
			return;
		}
		if (!doc.isObject()) {
			sendError(QJsonValue::Null, -32600, "invalid request");
			return;
		}
		const QJsonObject obj = doc.object();
		const bool hasId = obj.contains("id");
		const QJsonValue id = obj["id"];
		const QString method = obj["method"].toString();

		if (method.isEmpty() || !obj["method"].isString()) {
			if (hasId) {
				sendError(id, -32600, "invalid request: missing method");
			}
			return;
		}
		if (method.startsWith("notifications/")) {
			if (method == QLatin1String("notifications/cancelled")) {
				handleCancelled(obj["params"].toObject());
			}
			return; // other notifications ignored (incl. notifications/initialized)
		}
		if (!hasId) {
			sendError(QJsonValue::Null, -32600, "invalid request: request without id");
			return;
		}
		const QJsonObject params = obj["params"].isObject() ? obj["params"].toObject() : QJsonObject{};

		if (method == QLatin1String("initialize")) {
			handleInitialize(id, params);
		} else if (method == QLatin1String("ping")) {
			sendResult(id, QJsonObject{});
		} else if (method == QLatin1String("tools/list")) {
			handleToolsList(id);
		} else if (method == QLatin1String("tools/call")) {
			handleToolsCall(id, params, false);
		} else if (method == QLatin1String("resources/list")) {
			handleResourcesList(id);
		} else if (method == QLatin1String("resources/read")) {
			handleToolsCall(id, params, true);
		} else {
			sendError(id, -32601, QStringLiteral("method not found: %1").arg(method));
		}
	}

	QString negotiatedVersion() const { return m_version; }

private:
	struct PendingMcp {
		QJsonValue id;
		QString progressToken;
		bool hasProgress = false;
		QString bridgeCall;
		bool isResource = false;
		QString uri;
	};

	BridgeIface* m_bridge;
	WriteFn m_write;
	std::vector<McpCatalog::ToolDef> m_extraTools;
	QString m_version = McpCatalog::kLatestProtocolVersion;
	QMap<QString, PendingMcp> m_pending; // key: idKey(id)
	int m_callCounter = 0;

	const McpCatalog::ToolDef* findTool(const QString& name) const {
		for (const auto& t : kTools) {
			if (name == QLatin1String(t.name)) {
				return &t;
			}
		}
		for (const auto& t : m_extraTools) {
			if (name == QLatin1String(t.name)) {
				return &t;
			}
		}
		return nullptr;
	}

	void send(const QJsonObject& obj) {
		if (m_write) {
			m_write(obj);
		}
	}

	void sendResult(const QJsonValue& id, const QJsonObject& result) {
		QJsonObject obj;
		obj["jsonrpc"] = "2.0";
		obj["id"] = id;
		obj["result"] = result;
		send(obj);
	}

	void sendError(const QJsonValue& id, int code, const QString& message) {
		QJsonObject obj;
		obj["jsonrpc"] = "2.0";
		obj["id"] = id;
		obj["error"] = QJsonObject{{ "code", code }, { "message", message }};
		send(obj);
	}

	void sendToolErrorResult(const QJsonValue& id, const char* code, const QString& message,
	                         const QString& hint = {}) {
		sendResult(id, formatToolResult(makeErrorReply(code, message, hint), m_version));
	}

	void handleInitialize(const QJsonValue& id, const QJsonObject& params) {
		const QString requested = params["protocolVersion"].toString();
		bool found = false;
		for (const char* v : McpCatalog::kSupportedProtocolVersions) {
			if (requested == QLatin1String(v)) {
				found = true;
				break;
			}
		}
		m_version = found ? requested : QString::fromLatin1(McpCatalog::kLatestProtocolVersion);
		QJsonObject result;
		result["protocolVersion"] = m_version;
		result["capabilities"] = QJsonObject{
			{ "tools", QJsonObject{{ "listChanged", false }} },
			{ "resources", QJsonObject{{ "subscribe", false }, { "listChanged", false }} },
		};
		result["serverInfo"] = QJsonObject{
			{ "name", McpCatalog::kServerName }, { "version", McpCatalog::kServerVersion },
		};
		result["instructions"] = McpCatalog::kMcpInstructions;
		sendResult(id, result);
	}

	void handleToolsList(const QJsonValue& id) {
		QJsonArray tools;
		const auto appendDef = [&tools](const McpCatalog::ToolDef& t) {
			QJsonDocument schemaDoc = QJsonDocument::fromJson(QString::fromLatin1(t.inputSchemaJson).toUtf8());
			QJsonObject def;
			def["name"] = t.name;
			if (t.title[0] != '\0') {
				def["title"] = t.title;
			}
			def["description"] = t.description;
			def["inputSchema"] = schemaDoc.isObject() ? schemaDoc.object() : QJsonObject{{ "type", "object" }};
			def["annotations"] = QJsonObject{
				{ "readOnlyHint", t.readOnly },
				{ "destructiveHint", t.destructive },
				{ "idempotentHint", t.idempotent },
			};
			tools.append(def);
		};
		for (const auto& t : kTools) {
			appendDef(t);
		}
		for (const auto& t : m_extraTools) {
			appendDef(t);
		}
		sendResult(id, QJsonObject{{ "tools", tools }});
	}

	void handleResourcesList(const QJsonValue& id) {
		QJsonArray resources;
		for (const auto& r : kResources) {
			QJsonObject def;
			def["uri"] = r.uri;
			def["name"] = r.name;
			def["description"] = r.description;
			def["mimeType"] = r.mimeType;
			resources.append(def);
		}
		sendResult(id, QJsonObject{{ "resources", resources }});
	}

	void handleCancelled(const QJsonObject& params) {
		const QString key = idKey(params["requestId"]);
		auto it = m_pending.find(key);
		if (it == m_pending.end()) {
			return;
		}
		const QString bridgeCall = it.value().bridgeCall;
		m_pending.erase(it);
		if (m_bridge) {
			m_bridge->cancel(bridgeCall);
		}
	}

	void handleToolsCall(const QJsonValue& id, const QJsonObject& params, bool isResource) {
		QString toolName;
		QJsonObject args;
		QString uri;
		if (isResource) {
			uri = params["uri"].toString();
			const McpCatalog::ResourceDef* res = nullptr;
			for (const auto& r : kResources) {
				if (uri == QLatin1String(r.uri)) {
					res = &r;
					break;
				}
			}
			if (!res) {
				sendError(id, -32002, QStringLiteral("resource not found: %1").arg(uri));
				return;
			}
			toolName = res->toolName;
			args = QJsonObject{};
		} else {
			toolName = params["name"].toString();
			args = params["arguments"].isObject() ? params["arguments"].toObject() : QJsonObject{};
			if (params.contains("arguments") && !params["arguments"].isObject() &&
			    !params["arguments"].isUndefined()) {
				sendError(id, -32602, "invalid params: arguments must be an object");
				return;
			}
		}

		const McpCatalog::ToolDef* def = findTool(toolName);
		if (!def) {
			sendError(id, -32602, QStringLiteral("unknown tool: %1").arg(toolName));
			return;
		}
		if (!isResource) {
			const QJsonDocument schemaDoc =
				QJsonDocument::fromJson(QString::fromLatin1(def->inputSchemaJson).toUtf8());
			if (schemaDoc.isObject()) {
				const QString err = checkArgsAgainstSchema(schemaDoc.object(), args);
				if (!err.isEmpty()) {
					sendToolErrorResult(id, "invalid_args", err);
					return;
				}
			}
		}

		// No synchronous availability/support pre-check here: connecting is
		// asynchronous. The bridge queues the call, connects, and replies
		// no_bridge / unsupported itself (FakeBridge is always ready).
		if (!m_bridge) {
			sendToolErrorResult(id, "no_bridge", "no bridge configured");
			return;
		}

		const QJsonObject meta = params["_meta"].toObject();
		PendingMcp pending;
		pending.id = id;
		pending.hasProgress = meta.contains("progressToken");
		pending.progressToken = meta["progressToken"].toVariant().toString();
		if (meta["progressToken"].isString()) {
			pending.progressToken = meta["progressToken"].toString();
		} else if (meta["progressToken"].isDouble()) {
			pending.progressToken = QString::number(meta["progressToken"].toDouble(), 'g', 17);
		}
		pending.isResource = isResource;
		pending.uri = uri;
		pending.bridgeCall = QStringLiteral("c%1").arg(++m_callCounter);
		const QString key = idKey(id);
		m_pending[key] = pending;
		const QString callToken = pending.bridgeCall;
		const QJsonValue origId = id;
		const QString origUri = uri;
		const bool resourceCall = isResource;

		m_bridge->call(toolName, args, callToken,
			[this, key](int current, int total, const QString& message) {
				auto it = m_pending.find(key);
				if (it == m_pending.end() || !it.value().hasProgress) {
					return;
				}
				QJsonObject notif;
				notif["jsonrpc"] = "2.0";
				notif["method"] = "notifications/progress";
				QJsonObject p;
				p["progressToken"] = it.value().progressToken;
				p["progress"] = current;
				if (total > 0) {
					p["total"] = total;
				}
				if (!message.isEmpty()) {
					p["message"] = message;
				}
				notif["params"] = p;
				send(notif);
			},
			[this, key, origId, origUri, resourceCall](const QJsonObject& reply) {
				auto it = m_pending.find(key);
				if (it == m_pending.end()) {
					return; // cancelled: no response (per MCP spec)
				}
				m_pending.erase(it);
				if (resourceCall) {
					if (!reply["ok"].toBool(false)) {
						const QJsonObject err = reply["error"].toObject();
						sendError(origId, -32603,
							err["code"].toString() + ": " + err["message"].toString());
						return;
					}
					QString text;
					const QJsonValue data = reply["data"];
					if (data.isObject() || data.isArray()) {
						const QJsonDocument doc = data.isObject() ? QJsonDocument(data.toObject())
						                                          : QJsonDocument(data.toArray());
						text = QString::fromUtf8(doc.toJson(QJsonDocument::Indented));
					} else {
						text = data.toString();
					}
					const McpCatalog::ResourceDef* res = nullptr;
					for (const auto& r : kResources) {
						if (origUri == QLatin1String(r.uri)) {
							res = &r;
							break;
						}
					}
					QJsonObject contents;
					contents["uri"] = origUri;
					contents["mimeType"] = res ? res->mimeType : "text/plain";
					contents["text"] = text;
					sendResult(origId, QJsonObject{{ "contents", QJsonArray{ contents } }});
					return;
				}
				sendResult(origId, formatToolResult(reply, m_version));
			});
	}
};

// ---------------- stdio transport ----------------
// No moc in this codebase, so the stdin reader thread hands complete lines to
// the main thread through a mutex-protected queue drained by a QTimer poll.

class ShimController : public QObject {
public:
	ShimController(BridgeIface* bridge, std::vector<McpCatalog::ToolDef> extraTools) {
		m_core = new ProtocolCore(bridge,
			[this](const QJsonObject& obj) { writeLine(obj); }, std::move(extraTools));
	}

	ProtocolCore* core() { return m_core; }

	// Called from the reader thread.
	void enqueueLine(QString line) {
		std::lock_guard<std::mutex> lock(m_mutex);
		m_queue.push_back(std::move(line));
	}
	void setEof() { m_eofSignalled.store(true); }
	void setFrameTooLarge() { m_tooLarge.store(true); }

	// Called from a QTimer on the main thread.
	void poll() {
		if (m_tooLarge.exchange(false)) {
			QJsonObject err;
			err["jsonrpc"] = "2.0";
			err["id"] = QJsonValue::Null;
			err["error"] = QJsonObject{{ "code", -32700 }, { "message", "parse error: frame too large" }};
			writeLine(err);
			QCoreApplication::quit();
			return;
		}
		QVector<QString> lines;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			lines.swap(m_queue);
		}
		for (const QString& line : lines) {
			m_core->handleLine(line);
		}
		if (m_eofSignalled.load()) {
			QCoreApplication::quit();
		}
	}

private:
	ProtocolCore* m_core;
	std::mutex m_mutex;
	QVector<QString> m_queue;
	std::atomic<bool> m_eofSignalled{ false };
	std::atomic<bool> m_tooLarge{ false };

	void writeLine(const QJsonObject& obj) {
		const QByteArray bytes = compactJson(obj).toUtf8() + '\n';
		const char* data = bytes.constData();
		int remaining = bytes.size();
		while (remaining > 0) {
#ifdef Q_OS_WIN
			const int n = _write(_fileno(stdout), data, remaining);
#else
			const ssize_t n = ::write(1, data, static_cast<std::size_t>(remaining));
#endif
			if (n <= 0) {
				break;
			}
			data += n;
			remaining -= n;
		}
	}
};

} // namespace

namespace {

Opts parseArgs(const QStringList& argv, bool& ok) {
	Opts opts;
	ok = true;
	for (int i = 1; i < argv.size(); ++i) {
		const QString& a = argv[i];
		if (a == QLatin1String("--mock")) {
			opts.mock = true;
		} else if (a == QLatin1String("--self-test")) {
			opts.selfTest = true;
		} else if (a == QLatin1String("--check-bridge")) {
			opts.checkBridge = true;
		} else if (a == QLatin1String("--print-config")) {
			opts.printConfig = true;
		} else if (a == QLatin1String("--version")) {
			opts.showVersion = true;
		} else if (a == QLatin1String("--discovery-dir") && i + 1 < argv.size()) {
			opts.discoveryDir = argv[++i];
		} else if (a == QLatin1String("--pid") && i + 1 < argv.size()) {
			opts.pid = argv[++i].toInt();
		} else if (a == QLatin1String("--help") || a == QLatin1String("-h")) {
			opts.showVersion = true; // help revealed alongside version handling below
			opts.selfTest = false;
			std::fprintf(stderr,
				"usage: netradiant-mcp [--discovery-dir <dir>] [--pid <pid>] [--mock] "
				"[--self-test] [--check-bridge] [--print-config] [--version]\n");
		}
		// Unknown arguments are ignored (hosts append their own; Blender-style).
	}
	if (opts.pid == 0 && qEnvironmentVariableIsSet("RADIANT_MCP_PID")) {
		opts.pid = qEnvironmentVariable("RADIANT_MCP_PID").toInt();
	}
	return opts;
}

bool validateCatalog() {
	for (const auto& t : kTools) {
		const QJsonDocument doc = QJsonDocument::fromJson(QString::fromLatin1(t.inputSchemaJson).toUtf8());
		if (!doc.isObject()) {
			std::fprintf(stderr, "netradiant-mcp: invalid input schema for tool %s\n", t.name);
			return false;
		}
	}
	return true;
}

void printConfig() {
	const QString exe = QCoreApplication::applicationFilePath();
	std::printf("netradiant-mcp command:\n  %s\n\n", qPrintable(exe));
	std::printf("OpenCode (opencode.jsonc):\n{\n  \"mcp\": {\n    \"servers\": {\n      \"netradiant\": {\n"
	            "        \"type\": \"local\",\n        \"command\": [\"%s\"]\n      }\n    }\n  }\n}\n\n",
	            qPrintable(exe));
	std::printf("Claude Desktop / Cursor / VS Code / Cline / Zed:\n{ \"command\": \"%s\", \"args\": [] }\n",
	            qPrintable(exe));
	std::printf("\nRequires a running NetRadiant with MCP enabled in Preferences (MCP tab).\n");
}

int runSelfTest() {
	FakeBridge bridge;
	QVector<QJsonObject> out;
	ProtocolCore core(&bridge, [&out](const QJsonObject& o) { out.append(o); }, mockToolDefs());

	int failures = 0;
	const auto check = [&failures](bool cond, const char* what) {
		std::printf("%s %s\n", cond ? "PASS" : "FAIL", what);
		if (!cond) {
			++failures;
		}
	};
	const auto findById = [&out](const QJsonValue& id) -> QJsonObject {
		for (const QJsonObject& o : out) {
			if (o["id"] == id) {
				return o;
			}
		}
		return {};
	};
	const auto clear = [&out]() { out.clear(); };

	// initialize: negotiation echo + fallback.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-03-26","capabilities":{},"clientInfo":{"name":"selftest","version":"1"}}})");
	{
		const QJsonObject r = findById(1)["result"].toObject();
		check(r["protocolVersion"].toString() == QLatin1String("2025-03-26"), "initialize echoes supported revision");
		check(r.contains("instructions"), "initialize carries instructions");
		check(r["capabilities"].toObject().contains("tools"), "initialize advertises tools capability");
	}
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":2,"method":"initialize","params":{"protocolVersion":"2099-01-01"}})");
	check(findById(2)["result"].toObject()["protocolVersion"].toString() == QLatin1String(McpCatalog::kLatestProtocolVersion),
	      "initialize falls back to latest supported revision for unknown revision");

	// ping.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":3,"method":"ping"})");
	check(findById(3).contains("result"), "ping answered");

	// tools/list parses and lists catalog tools.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":4,"method":"tools/list"})");
	{
		const QJsonArray tools = findById(4)["result"].toObject()["tools"].toArray();
		check(tools.size() >= 19, "tools/list returns catalog tools");
		bool schemasOk = !tools.isEmpty();
		for (const QJsonValue& t : tools) {
			if (!t.toObject().contains("inputSchema") || t.toObject()["name"].toString().isEmpty()) {
				schemasOk = false;
			}
		}
		check(schemasOk, "tools/list entries have name + inputSchema");
	}

	// unknown tool -> JSON-RPC -32602.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"no_such_tool","arguments":{}}})");
	check(findById(5)["error"].toObject()["code"].toInt() == -32602, "unknown tool -> -32602");

	// required-arg validation -> isError invalid_args.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"get_entity_class","arguments":{}}})");
	{
		const QJsonObject r = findById(6)["result"].toObject();
		check(r["isError"].toBool(false) &&
		          r["content"].toArray().first().toObject()["text"].toString().startsWith("invalid_args"),
		      "missing required arg -> isError invalid_args");
	}

	// echo success + structuredContent on 2025-06-18+.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":7,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})");
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"_echo","arguments":{"a":1}}})");
	{
		const QJsonObject r = findById(8)["result"].toObject();
		check(!r["isError"].toBool(true), "_echo succeeds");
		check(r.contains("structuredContent"), "structuredContent present on 2025-06-18");
	}
	// structuredContent gated off on older revision.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":9,"method":"initialize","params":{"protocolVersion":"2025-03-26"}})");
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":10,"method":"tools/call","params":{"name":"_echo","arguments":{}}})");
	check(!findById(10)["result"].toObject().contains("structuredContent"),
	      "structuredContent gated off before 2025-06-18");

	// mock failure -> isError with code text.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":11,"method":"tools/call","params":{"name":"_fail","arguments":{}}})");
	{
		const QJsonObject r = findById(11)["result"].toObject();
		check(r["isError"].toBool(false) &&
		          r["content"].toArray().first().toObject()["text"].toString().contains("mock failure"),
		      "_fail -> isError text");
	}

	// image block + caption in text.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":12,"method":"tools/call","params":{"name":"_image","arguments":{}}})");
	{
		const QJsonObject r = findById(12)["result"].toObject();
		const QJsonArray content = r["content"].toArray();
		bool hasImage = false;
		bool hasCaption = false;
		for (const QJsonValue& c : content) {
			if (c.toObject()["type"].toString() == QLatin1String("image")) {
				hasImage = true;
			}
			if (c.toObject()["text"].toString().contains("mock image")) {
				hasCaption = true;
			}
		}
		check(hasImage && hasCaption, "_image -> image content block + caption text");
	}

	// progress only with token.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":13,"method":"tools/call","params":{"name":"_progress","arguments":{}}})");
	{
		bool anyProgress = false;
		for (const QJsonObject& o : out) {
			if (o["method"].toString() == QLatin1String("notifications/progress")) {
				anyProgress = true;
			}
		}
		check(!anyProgress, "no progress notification without token");
	}
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":14,"method":"tools/call","params":{"name":"_progress","arguments":{}, "_meta":{"progressToken":"tok1"}}})");
	{
		int count = 0;
		for (const QJsonObject& o : out) {
			if (o["method"].toString() == QLatin1String("notifications/progress") &&
			    o["params"].toObject()["progressToken"].toString() == QLatin1String("tok1")) {
				++count;
			}
		}
		check(count == 3, "progress notifications forwarded with token");
	}

	// unknown method / parse error / batch.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":15,"method":"no/such"})");
	check(findById(15)["error"].toObject()["code"].toInt() == -32601, "unknown method -> -32601");
	clear();
	core.handleLine("this is not json");
	check(!out.isEmpty() && out.first()["error"].toObject()["code"].toInt() == -32700, "malformed JSON -> -32700");
	clear();
	core.handleLine(R"([{"jsonrpc":"2.0","id":1,"method":"ping"}])");
	check(!out.isEmpty() && out.first()["error"].toObject()["code"].toInt() == -32600, "batch -> -32600");

	// resources/list + read.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":16,"method":"resources/list"})");
	check(findById(16)["result"].toObject()["resources"].toArray().size() == 4, "resources/list returns catalog");
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":17,"method":"resources/read","params":{"uri":"radiant://editor/info"}})");
	{
		const QJsonArray contents = findById(17)["result"].toObject()["contents"].toArray();
		check(!contents.isEmpty() && contents.first().toObject()["uri"].toString() == QLatin1String("radiant://editor/info"),
		      "resources/read returns contents");
	}
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":18,"method":"resources/read","params":{"uri":"radiant://nope"}})");
	check(findById(18)["error"].toObject()["code"].toInt() == -32002, "unknown resource -> -32002");

	// cancellation: _slow cancelled -> no response for that id.
	clear();
	core.handleLine(R"({"jsonrpc":"2.0","id":"slow1","method":"tools/call","params":{"name":"_slow","arguments":{}}})");
	core.handleLine(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":"slow1"}})");
	{
		QEventLoop loop;
		QTimer::singleShot(2500, &loop, &QEventLoop::quit);
		loop.exec();
		// FakeBridge timer (1200 ms) fires during the wait above via nested loop? QEventLoop
		// processes timers, so the reply callback ran and was correctly suppressed.
	}
	bool slowAnswered = false;
	for (const QJsonObject& o : out) {
		if (o["id"].toString() == QLatin1String("slow1")) {
			slowAnswered = true;
		}
	}
	check(!slowAnswered, "cancelled call gets no response");

	std::printf(failures == 0 ? "self-test: all checks passed\n" : "self-test: %d failure(s)\n", failures);
	return failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char* argv[]) {
#ifdef Q_OS_WIN
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(_fileno(stdout), _O_BINARY);
	_setmode(_fileno(stderr), _O_BINARY);
#endif

	QCoreApplication app(argc, argv);
	QCoreApplication::setApplicationName(QStringLiteral("netradiant-mcp"));
	QCoreApplication::setApplicationVersion(QString(McpCatalog::kServerVersion));

	bool parseOk = true;
	const Opts opts = parseArgs(app.arguments(), parseOk);
	if (!parseOk) {
		return 2;
	}
	if (opts.showVersion) {
		std::printf("netradiant-mcp %s\n", McpCatalog::kServerVersion);
		return 0;
	}
	if (opts.printConfig) {
		printConfig();
		return 0;
	}
	if (!validateCatalog()) {
		return 1;
	}
	if (opts.selfTest) {
		return runSelfTest();
	}

	if (opts.checkBridge) {
		BridgeClient client(opts);
		bool finished = false;
		bool ok = false;
		const auto finish = [&finished, &ok](bool ready) {
			if (!finished) {
				finished = true;
				ok = ready;
				QCoreApplication::quit();
			}
		};
		// Defer ensureReady into the event loop: it may complete synchronously
		// (no candidates), and a quit() issued before exec() would be lost.
		QTimer::singleShot(0, &app, [&client, &finish]() { client.ensureReady(finish); });
		QTimer::singleShot(8000, &app, [&finish]() { finish(false); });
		app.exec();
		if (!ok) {
			std::printf("check-bridge: no live bridge (%s)\n", qPrintable(client.unavailableText()));
			return 1;
		}
		const QStringList supported = client.supportedTools();
		QStringList catalog;
		for (const auto& t : kTools) {
			catalog << t.name;
		}
		QStringList missing, extra, devExtra;
		for (const QString& t : catalog) {
			if (!supported.contains(t)) {
				missing << t;
			}
		}
		for (const QString& t : supported) {
			if (!catalog.contains(t)) {
				// Developer-mode bridge tools (_bridge_*, _test_*) are
				// intentionally not in the MCP catalog.
				(t.startsWith(QLatin1Char('_')) ? devExtra : extra) << t;
			}
		}
		if (!missing.isEmpty() || !extra.isEmpty()) {
			std::printf("check-bridge: MISMATCH\n  in shim, not in editor: %s\n  in editor, not in shim: %s\n",
			            qPrintable(missing.join(", ")), qPrintable(extra.join(", ")));
			return 1;
		}
		std::printf("check-bridge: OK (%d tools match%s)\n", static_cast<int>(catalog.size()),
		            devExtra.isEmpty() ? "" : qPrintable(QStringLiteral(", plus %1 developer tools (developer mode on)").arg(devExtra.size())));
		return 0;
	}

	// Normal (and --mock) stdio server mode.
#ifdef Q_OS_WIN
	if (_isatty(_fileno(stdin))) {
#else
	if (isatty(0)) {
#endif
		std::fprintf(stderr, "netradiant-mcp is meant to be launched by an MCP client (stdio).\n");
		return 0;
	}

	MockBridgeServer* mockServer = nullptr;
	BridgeClient* bridge = nullptr;
	std::vector<McpCatalog::ToolDef> extraTools;
	Opts effectiveOpts = opts;

	if (opts.mock) {
		mockServer = new MockBridgeServer(&app);
		if (!mockServer->listen()) {
			std::fprintf(stderr, "netradiant-mcp: mock bridge failed to listen\n");
			return 1;
		}
		static QTemporaryDir tmpDir;
		QTemporaryDir* tmp = &tmpDir;
		if (!tmp->isValid()) {
			std::fprintf(stderr, "netradiant-mcp: mock bridge temp dir failed\n");
			return 1;
		}
		QDir(tmp->path()).mkpath("mcp");
		QJsonObject disc;
		disc["protocol"] = 1;
		disc["port"] = mockServer->port();
		disc["token"] = mockServer->token();
		disc["pid"] = static_cast<int>(QCoreApplication::applicationPid());
		disc["version"] = "mock";
		QFile f(QDir(tmp->path()).filePath("mcp/bridge-mock.json"));
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			std::fprintf(stderr, "netradiant-mcp: mock bridge discovery write failed\n");
			return 1;
		}
		f.write(QJsonDocument(disc).toJson(QJsonDocument::Compact));
		f.close();
		effectiveOpts.discoveryDir = QDir(tmp->path()).filePath("mcp");
		extraTools = mockToolDefs();
		// Drop the catalog tools from the extra list (they are already in the catalog).
		extraTools.erase(extraTools.begin(), extraTools.begin() + static_cast<long>(sizeof(kTools) / sizeof(kTools[0])));
	}

	bridge = new BridgeClient(effectiveOpts);
	ShimController controller(bridge, extraTools);

	auto* pollTimer = new QTimer(&app);
	QObject::connect(pollTimer, &QTimer::timeout, &controller, [&controller]() { controller.poll(); });
	pollTimer->start(5);

	std::thread reader([&controller]() {
		std::string buffer;
		char chunk[4096];
		while (true) {
			// Low-level read(): MSVCRT fread() on a pipe waits to fill the
			// requested count, which would delay lines until EOF.
#ifdef Q_OS_WIN
			const int rn = _read(_fileno(stdin), chunk, static_cast<unsigned int>(sizeof(chunk)));
#else
			const ssize_t rn = ::read(0, chunk, sizeof(chunk));
#endif
			if (rn <= 0) {
				break;
			}
			const std::size_t n = static_cast<std::size_t>(rn);
			buffer.append(chunk, n);
			std::size_t pos;
			while ((pos = buffer.find('\n')) != std::string::npos) {
				std::string line = buffer.substr(0, pos);
				buffer.erase(0, pos + 1);
				if (!line.empty() && line.back() == '\r') {
					line.pop_back();
				}
				controller.enqueueLine(QString::fromUtf8(line.c_str(), static_cast<int>(line.size())));
			}
			if (buffer.size() > kMaxFrameBytes) {
				controller.setFrameTooLarge();
				return;
			}
		}
		controller.setEof();
	});
	reader.detach();

	logStderr("netradiant-mcp: serving on stdio");
	return app.exec();
}
