/*
   Copyright (C) 2001-2006, William Joseph.
   All Rights Reserved.

   This file is part of GtkRadiant.

   GtkRadiant is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   GtkRadiant is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with GtkRadiant; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "iprefab.h"

#include "debugging/debugging.h"
#include "imap.h"
#include "iscenegraph.h"
#include "ifilesystem.h"
#include "ifiletypes.h"
#include "ientity.h"
#include "ibrush.h"
#include "scenelib.h"
#include "instancelib.h"
#include "traverselib.h"
#include "transformlib.h"
#include "selectionlib.h"
#include "maplib.h"
#include "qerplugin.h"
#include "modulesystem/singletonmodule.h"
#include "modulesystem/moduleregistry.h"

#include "brushnode.h"
#include "filetypes.h"
#include "stream/textfilestream.h"
#include "stream/stringstream.h"
#include "os/path.h"

#include <cstring>
#include <cstdio>
#include <string>
#include <vector>
#include <set>
#include <atomic>
#include <chrono>
#include <algorithm>

MapModules& Radiant_getMapModules();

namespace
{

class PrefabFragmentNode final :
	public scene::Node::Symbiot,
	public scene::Instantiable,
	public scene::Cloneable,
	public scene::Traversable::Observer
{
	class TypeCasts
	{
		NodeTypeCastTable m_casts;
	public:
		TypeCasts(){
			NodeStaticCast<PrefabFragmentNode, scene::Instantiable>::install( m_casts );
			NodeStaticCast<PrefabFragmentNode, scene::Cloneable>::install( m_casts );
			NodeContainedCast<PrefabFragmentNode, scene::Traversable>::install( m_casts );
			NodeContainedCast<PrefabFragmentNode, TransformNode>::install( m_casts );
		}
		NodeTypeCastTable& get(){
			return m_casts;
		}
	};

	scene::Node m_node;
	InstanceSet m_instances;
	TraversableNodeSet m_traverse;
	IdentityTransform m_transform;

	void construct(){
		m_traverse.attach( this );
	}
	void destroy(){
		m_traverse.detach( this );
	}

public:
	typedef LazyStatic<TypeCasts> StaticTypeCasts;

	scene::Traversable& get( NullType<scene::Traversable> ){
		return m_traverse;
	}
	TransformNode& get( NullType<TransformNode> ){
		return m_transform;
	}

	PrefabFragmentNode() :
		m_node( this, this, StaticTypeCasts::instance().get(), nullptr ){
		construct();
	}
	PrefabFragmentNode( const PrefabFragmentNode& other ) :
		scene::Node::Symbiot( other ),
		scene::Instantiable( other ),
		scene::Cloneable( other ),
		scene::Traversable::Observer( other ),
		m_node( this, this, StaticTypeCasts::instance().get(), nullptr ){
		construct();
	}
	~PrefabFragmentNode(){
		destroy();
	}

	void release() override {
		delete this;
	}
	scene::Node& node(){
		return m_node;
	}
	scene::Node& clone() const override {
		return ( new PrefabFragmentNode( *this ) )->node();
	}

	void insert( scene::Node& child ) override {
		m_instances.insert( child );
	}
	void erase( scene::Node& child ) override {
		m_instances.erase( child );
	}

	scene::Instance* create( const scene::Path& path, scene::Instance* parent ) override {
		return new SelectableInstance( path, parent );
	}
	void forEachInstance( const scene::Instantiable::Visitor& visitor ) override {
		m_instances.forEachInstance( visitor );
	}
	void insert( scene::Instantiable::Observer* observer, const scene::Path& path, scene::Instance* instance ) override {
		m_instances.insert( observer, path, instance );
	}
	scene::Instance* erase( scene::Instantiable::Observer* observer, const scene::Path& path ) override {
		return m_instances.erase( observer, path );
	}
};

inline scene::Node& NewPrefabFragmentRoot(){
	return ( new PrefabFragmentNode )->node();
}

// Parser-only container: traversable + layers, not a live scene node.
class PrefabParseContainer final : public scene::Node::Symbiot
{
	class TypeCasts
	{
		NodeTypeCastTable m_casts;
	public:
		TypeCasts(){
			NodeContainedCast<PrefabParseContainer, scene::Traversable>::install( m_casts );
			NodeContainedCast<PrefabParseContainer, Layers>::install( m_casts );
		}
		NodeTypeCastTable& get(){
			return m_casts;
		}
	};

	scene::Node m_node;
	TraversableNodeSet m_traverse;
	Layers m_layers;
public:
	typedef LazyStatic<TypeCasts> StaticTypeCasts;

	scene::Traversable& get( NullType<scene::Traversable> ){
		return m_traverse;
	}
	Layers& get( NullType<Layers> ){
		return m_layers;
	}

	PrefabParseContainer() : m_node( this, this, StaticTypeCasts::instance().get(), nullptr ){
	}
	void release() override {
		delete this;
	}
	scene::Node& node(){
		return m_node;
	}
};

inline scene::Node& NewPrefabParseContainer(){
	return ( new PrefabParseContainer )->node();
}

class Convert_Faces
{
	const TexdefTypeId _in, _out;
public:
	Convert_Faces( TexdefTypeId in, TexdefTypeId out )
		: _in( in ), _out( out ){
	}
	void operator()( Face& face ) const {
		face.Convert( _in, _out );
	}
};

class Convert_Brushes : public scene::Traversable::Walker
{
	const Convert_Faces _convert_faces;
public:
	Convert_Brushes( TexdefTypeId in, TexdefTypeId out )
		: _convert_faces( in, out ){
	}
	bool pre( scene::Node& node ) const override {
		if ( node.isRoot() ) {
			return false;
		}
		Brush* brush = Node_getBrush( node );
		if ( brush ) {
			Brush_forEachFace( *brush, _convert_faces );
		}
		return true;
	}
	void post( scene::Node& node ) const override {
	}
};

class DirectChildrenCollector : public scene::Traversable::Walker
{
	std::vector<scene::Node*>& m_nodes;
public:
	DirectChildrenCollector( std::vector<scene::Node*>& nodes ) : m_nodes( nodes ){
	}
	bool pre( scene::Node& node ) const override {
		m_nodes.push_back( &node );
		return false;
	}
	void post( scene::Node& node ) const override {
	}
};

class PrefabMarkWalker : public scene::Traversable::Walker
{
public:
	bool pre( scene::Node& node ) const override {
		node.enable( scene::Node::ePrefabContent );
		node.m_layer = nullptr;
		Entity* entity = Node_getEntity( node );
		if ( entity != 0 && string_equal( entity->getClassName(), "misc_model" ) ) {
			return false;
		}
		return true;
	}
	void post( scene::Node& node ) const override {
	}
};

// Only target/targetname matter for compiler-only prefab content. Chain-of-events
// target variants (killtarget, target2, targetN) are not supported.
inline bool prefab_key_allowed( const char* key ){
	if ( string_equal( key, "killtarget" ) ) {
		return false;
	}
	if ( string_equal_n( key, "target", 6 ) && key[6] >= '0' && key[6] <= '9' ) {
		return false;
	}
	return true;
}

struct KeyNameCollector : public Entity::Visitor
{
	std::vector<std::string> m_keys;
	void visit( const char* key, const char* value ) override {
		m_keys.emplace_back( key );
	}
};

struct KeyValueCollector : public Entity::Visitor
{
	std::vector<std::pair<std::string, std::string>> m_values;
	void visit( const char* key, const char* value ) override {
		m_values.emplace_back( key, value );
	}
};

std::set<std::string>& reportedFilteredKeys(){
	static std::set<std::string> keys;
	return keys;
}

void reportFilteredKey( const char* source, const char* classname, const char* key ){
	std::string id = std::string( classname ) + ":" + key;
	if ( reportedFilteredKeys().insert( id ).second ) {
		globalOutputStream() << "prefab " << Quoted( source ) << ": filtered key " << classname << ":" << key << '\n';
	}
}

void filter_entity_keys( const char* source, Entity& entity ){
	const char* classname = entity.getClassName();
	KeyNameCollector collector;
	entity.forEachKeyValue( collector );
	for ( const std::string& key : collector.m_keys ) {
		if ( !prefab_key_allowed( key.c_str() ) ) {
			entity.setKeyValue( key.c_str(), "" );
			reportFilteredKey( source, classname, key.c_str() );
		}
	}
}

bool prefab_class_allowed( const char* classname ){
	return string_equal( classname, "func_group" )
	       || string_equal( classname, "func_trisoup" )
	       || string_equal( classname, "func_trim" )
	       || string_equal( classname, "func_light" )
	       || string_equal( classname, "light" )
	       || string_equal( classname, "_decal" )
	       || string_equal( classname, "misc_model" )
	       || string_equal( classname, "misc_decal" )
	       || string_equal( classname, "misc_text_decal" )
	       || string_equal( classname, "target_position" )
	       || string_equal( classname, "info_notnull" );
}

bool prefab_namespace_in_use( const char* prefix ){
	class ValueSearch : public Entity::Visitor
	{
		const char* m_prefix;
	public:
		bool found = false;
		explicit ValueSearch( const char* prefix ) : m_prefix( prefix ){
		}
		void visit( const char* key, const char* value ) override {
			if ( !found && std::strstr( value, m_prefix ) != nullptr ) {
				found = true;
			}
		}
	};
	class ScanWalker : public scene::Graph::Walker
	{
		const char* m_prefix;
	public:
		bool found = false;
		explicit ScanWalker( const char* prefix ) : m_prefix( prefix ){
		}
		bool pre( const scene::Path& path, scene::Instance& instance ) const override {
			Entity* entity = Node_getEntity( path.top().get() );
			if ( entity != nullptr ) {
				ValueSearch search( m_prefix );
				entity->forEachKeyValue( search );
				if ( search.found ) {
					const_cast<ScanWalker*>( this )->found = true;
					return false;
				}
			}
			return true;
		}
	};
	ScanWalker walker( prefix );
	GlobalSceneGraph().traverse( walker );
	return walker.found;
}

std::string make_prefab_namespace_prefix(){
	static const unsigned long long nonce = static_cast<unsigned long long>(
		std::chrono::steady_clock::now().time_since_epoch().count() );
	static std::atomic<unsigned> counter{ 0 };
	for (;; ) {
		char buffer[64];
		std::snprintf( buffer, sizeof( buffer ), "_pf%llx_%u_", nonce & 0xffffffffULL, counter.fetch_add( 1 ) );
		if ( !prefab_namespace_in_use( buffer ) ) {
			return std::string( buffer );
		}
	}
}

// Namespace internal names per prefab instance; external target connections are dropped.
void namespace_fragment_entities( const std::vector<scene::Node*>& entityNodes, const char* prefix, const char* source ){
	std::vector<Entity*> entities;
	std::set<std::string> internalTargetNames;
	for ( scene::Node* node : entityNodes ) {
		Entity* entity = Node_getEntity( *node );
		if ( entity == nullptr ) {
			continue;
		}
		entities.push_back( entity );
		const char* name = entity->getKeyValue( "targetname" );
		if ( string_not_empty( name ) ) {
			internalTargetNames.insert( name );
		}
	}

	const std::string pref( prefix );
	for ( Entity* entity : entities ) {
		KeyValueCollector collector;
		entity->forEachKeyValue( collector );
		for ( const auto& [ key, value ] : collector.m_values ) {
			if ( key == "targetname" || key == "modelgroup" || key == "modelsgroup" || key == "decalgroup" || key == "smoothgroup" ) {
				if ( !value.empty() ) {
					std::string namespaced = pref + value;
					entity->setKeyValue( key.c_str(), namespaced.c_str() );
				}
			}
			else if ( key == "target" ) {
				if ( value.empty() ) {
					continue;
				}
				if ( internalTargetNames.find( value ) != internalTargetNames.end() ) {
					std::string namespaced = pref + value;
					entity->setKeyValue( key.c_str(), namespaced.c_str() );
				}
				else {
					globalErrorStream() << "prefab " << Quoted( source ) << ": dropping external target " << Quoted( value.c_str() ) << " on " << entity->getClassName() << '\n';
					entity->setKeyValue( "target", "" );
				}
			}
		}
	}
}

inline bool prefab_shader_is_caulk( const char* shader ){
	return string_equal_nocase( shader, "textures/common/caulk" )
	    || string_equal_nocase( shader, "common/caulk" );
}

inline bool prefab_shader_is_fog( const char* shader ){
	return string_equal_nocase( shader, "textures/common/fog" )
	    || string_equal_nocase( shader, "common/fog" );
}

// Drop helper brushes that carry no visible prefab geometry: all-caulk hull
// brushes and all-fog (CONTENTS_FOG) brushes.
bool prefab_brush_is_all_helper_shader( scene::Node& node ){
	Brush* brush = Node_getBrush( node );
	if ( brush == nullptr ) {
		return false;
	}
	bool anyFace = false;
	for ( Brush::const_iterator i = brush->begin(); i != brush->end(); ++i ) {
		anyFace = true;
		const char* shader = ( *i )->GetShader();
		if ( !prefab_shader_is_caulk( shader ) && !prefab_shader_is_fog( shader ) ) {
			return false;
		}
	}
	return anyFace;
}

// Drop all-caulk / all-fog helper brushes (for example exported-world hulls) from a kept entity's direct children.
void prefab_prune_helper_brushes( scene::Node& entityNode ){
	scene::Traversable* traversable = Node_getTraversable( entityNode );
	if ( traversable == nullptr ) {
		return;
	}
	std::vector<scene::Node*> children;
	traversable->traverse( DirectChildrenCollector( children ) );
	for ( scene::Node* child : children ) {
		if ( prefab_brush_is_all_helper_shader( *child ) ) {
			traversable->erase( *child );
		}
	}
}

void log_prefab_skip( const char* source, const char* classname ){
	globalOutputStream() << "prefab " << Quoted( source ) << ": skipping " << classname << '\n';
}

class PrefabLoaderImpl final : public PrefabLoader
{
public:
	scene::Node* loadFragment( const char* path, bool& success ) override {
		success = false;
		scene::Node& root = NewPrefabFragmentRoot();
		root.enable( scene::Node::ePrefabContent );

		if ( string_empty( path ) ) {
			return &root;
		}

		StringOutputStream cleanedStream( 1024 );
		cleanedStream << PathCleaned( path );
		const char* cleaned = cleanedStream.c_str();

		std::string fullpath;
		if ( path_is_absolute( cleaned ) ) {
			fullpath = cleaned;
		}
		else {
			const char* rootArchive = GlobalFileSystem().findFile( cleaned );
			if ( string_empty( rootArchive ) ) {
				globalErrorStream() << "prefab load failed: file not found: " << Quoted( path ) << '\n';
				return &root;
			}
			std::string archive( rootArchive );
			if ( !archive.empty() && archive.back() != '/' && archive.back() != '\\' ) {
				archive += '/';
			}
			fullpath = archive + ( cleaned[0] == '/' || cleaned[0] == '\\' ? cleaned + 1 : cleaned );
		}

		TextFileInputStream file( fullpath.c_str() );
		if ( file.failed() ) {
			globalErrorStream() << "prefab load failed: unable to read " << Quoted( fullpath.c_str() ) << '\n';
			return &root;
		}

		const char* extension = path_get_extension( fullpath.c_str() );
		const char* moduleName = findModuleName( GetFileTypeRegistry(), MapFormat::Name, extension );
		const MapFormat* format = string_not_empty( moduleName ) ? Radiant_getMapModules().findModule( moduleName ) : nullptr;
		if ( format == nullptr ) {
			globalErrorStream() << "prefab load failed: unsupported map format for " << Quoted( fullpath.c_str() ) << '\n';
			return &root;
		}

		NodeSmartReference container( NewPrefabParseContainer() );
		const EBrushType brush_type = GlobalBrushCreator().getFormat();
		format->readGraph( container, file, GlobalEntityCreator() );
		if ( brush_type != GlobalBrushCreator().getFormat() ) {
			Node_getTraversable( container )->traverse( Convert_Brushes( BrushType_getTexdefType( GlobalBrushCreator().getFormat() ), BrushType_getTexdefType( brush_type ) ) );
			GlobalBrushCreator().toggleFormat( brush_type );
		}

		scene::Traversable* rootTraverse = Node_getTraversable( root );
		std::vector<scene::Node*> topNodes;
		Node_getTraversable( container )->traverse( DirectChildrenCollector( topNodes ) );

		// Pre-collect raw target names so func_trim can require an internal target.
		std::set<std::string> rawTargetNames;
		for ( scene::Node* node : topNodes ) {
			Entity* entity = Node_getEntity( *node );
			if ( entity == nullptr ) {
				continue;
			}
			const char* classname = entity->getClassName();
			if ( prefab_class_allowed( classname ) ) {
				const char* name = entity->getKeyValue( "targetname" );
				if ( string_not_empty( name ) ) {
					rawTargetNames.insert( name );
				}
			}
		}

		std::size_t kept = 0;
		std::vector<scene::Node*> keptEntityNodes;
		for ( scene::Node* node : topNodes ) {
			Entity* entity = Node_getEntity( *node );
			if ( entity == nullptr ) {
				continue;
			}
			const char* classname = entity->getClassName();
			if ( string_equal( classname, "worldspawn" ) ) {
				std::vector<scene::Node*> primitives;
				if ( scene::Traversable* trav = Node_getTraversable( *node ) ) {
					trav->traverse( DirectChildrenCollector( primitives ) );
				}
				for ( scene::Node* primitive : primitives ) {
					if ( prefab_brush_is_all_helper_shader( *primitive ) ) {
						continue;
					}
					rootTraverse->insert( *primitive );
					++kept;
				}
			}
			else if ( prefab_class_allowed( classname ) ) {
				filter_entity_keys( fullpath.c_str(), *entity );
				if ( string_equal( classname, "misc_model" ) ) {
					const char* model = entity->getKeyValue( "model" );
					if ( string_empty( model ) || path_extension_is( model, "map" ) ) {
						log_prefab_skip( fullpath.c_str(), "misc_model without a valid model" );
						continue;
					}
				}
				else {
					if ( string_equal( classname, "func_trim" ) ) {
						const char* target = entity->getKeyValue( "target" );
						if ( string_empty( target ) || rawTargetNames.find( target ) == rawTargetNames.end() ) {
							log_prefab_skip( fullpath.c_str(), "func_trim without an internal target" );
							continue;
						}
					}
					prefab_prune_helper_brushes( *node );
				}
				rootTraverse->insert( *node );
				keptEntityNodes.push_back( node );
				++kept;
			}
			else if ( string_equal( classname, "misc_prefab" ) ) {
				log_prefab_skip( fullpath.c_str(), "nested misc_prefab" );
			}
			else {
				log_prefab_skip( fullpath.c_str(), classname );
			}
		}

		if ( !keptEntityNodes.empty() ) {
			std::string prefix = make_prefab_namespace_prefix();
			namespace_fragment_entities( keptEntityNodes, prefix.c_str(), fullpath.c_str() );
		}

		{
			PrefabMarkWalker marker;
			scene::Traversable* rootTrav = Node_getTraversable( root );
			if ( rootTrav != nullptr ) {
				rootTrav->traverse( marker );
			}
		}

		if ( kept == 0 ) {
			globalErrorStream() << "prefab " << Quoted( fullpath.c_str() ) << ": no supported content\n";
		}
		success = kept != 0;
		return &root;
	}
};

PrefabLoaderImpl g_prefabLoader;

} // namespace

class PrefabDependencies :
	public GlobalRadiantModuleRef,
	public GlobalFileSystemModuleRef,
	public GlobalFiletypesModuleRef
{
};

class PrefabAPI : public TypeSystemRef
{
	PrefabLoader* m_loader;
public:
	typedef PrefabLoader Type;
	STRING_CONSTANT( Name, "*" );

	PrefabAPI(){
		m_loader = &g_prefabLoader;
	}
	~PrefabAPI(){
	}
	PrefabLoader* getTable(){
		return m_loader;
	}
};

typedef SingletonModule<PrefabAPI, PrefabDependencies> PrefabModule;
typedef Static<PrefabModule> StaticPrefabModule;
StaticRegisterModule staticRegisterPrefab( StaticPrefabModule::instance() );
