// Developer self-test for the prefab system. Loads the map via normal startup,
// inspects the live scene and saves a round-trip copy for scripted inspection.

#include "prefab_test.h"

#include "map.h"
#include "brush.h"
#include "ientity.h"
#include "iscenegraph.h"
#include "iselection.h"
#include "scenelib.h"
#include "selectable.h"
#include "traverselib.h"

#include <cstdio>
#include <fstream>
#include <sstream>

bool Map_SaveSelectedAsPrefabFile( const char* filename );
#include <string>
#include <vector>

namespace
{

struct Report
{
	std::ofstream out;
	int failures = 0;
	bool ok = true;
	explicit Report( const char* path ) : out( path ){
	}
	void line( const char* status, const std::string& msg ){
		out << status << " " << msg << '\n';
		out.flush();
		std::printf( "%s %s\n", status, msg.c_str() );
	}
	void check( bool cond, const std::string& name, const std::string& detail = "" ){
		if ( cond ) {
			line( "PASS", name + ( detail.empty() ? "" : ": " + detail ) );
		}
		else {
			++failures;
			line( "FAIL", name + ( detail.empty() ? "" : ": " + detail ) );
		}
	}
};

class DirectChildren : public scene::Traversable::Walker
{
public:
	std::vector<scene::Node*> nodes;
	bool pre( scene::Node& node ) const override {
		const_cast<DirectChildren*>( this )->nodes.push_back( &node );
		return false;
	}
	void post( scene::Node& node ) const override {
	}
};

class ContentCheckWalker : public scene::Traversable::Walker
{
	Report& m_report;
	const char* m_prefab;
public:
	int ownedNodes = 0;
	int unflaggedNodes = 0;
	ContentCheckWalker( Report& report, const char* prefab ) : m_report( report ), m_prefab( prefab ){
	}
	bool pre( scene::Node& node ) const override {
		ContentCheckWalker* self = const_cast<ContentCheckWalker*>( this );
		if ( Node_isPrefabContent( node ) ) {
			++self->ownedNodes;
		}
		else {
			++self->unflaggedNodes;
			m_report.line( "FAIL", std::string( "unflagged fragment node under " ) + m_prefab + " classname=" + ( Node_getEntity( node ) ? Node_getEntity( node )->getClassName() : "<primitive>" ) );
			++const_cast<ContentCheckWalker*>( this )->m_report.failures;
		}
		Entity* entity = Node_getEntity( node );
		if ( entity != nullptr && string_equal( entity->getClassName(), "misc_model" ) ) {
			return false; // shared model resource children are intentionally unflagged
		}
		return true;
	}
	void post( scene::Node& node ) const override {
	}
};

class PrefabInspectWalker : public scene::Graph::Walker
{
	Report& m_report;
public:
	int prefabEntities = 0;
	int fragments = 0;
	int contentInstances = 0;
	int contentSelectableViolations = 0;
	int prefabSelectableViolations = 0;
	int groupViolations = 0;
	PrefabInspectWalker( Report& report ) : m_report( report ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		PrefabInspectWalker* self = const_cast<PrefabInspectWalker*>( this );
		scene::Node& node = path.top().get();
		Entity* entity = Node_getEntity( node );
		if ( Instance_isPrefabContent( instance ) ) {
			++self->contentInstances;
			if ( Instance_getSelectable( instance ) != nullptr ) {
				++self->contentSelectableViolations;
			}
			return true;
		}
		if ( entity != nullptr && string_equal( entity->getClassName(), "misc_prefab" ) ) {
			++self->prefabEntities;
			if ( Instance_getSelectable( instance ) == nullptr ) {
				++self->prefabSelectableViolations;
			}
			if ( node_is_group( node ) ) {
				++self->groupViolations;
			}
			DirectChildren children;
			if ( scene::Traversable* trav = Node_getTraversable( node ) ) {
				trav->traverse( children );
			}
			if ( !children.nodes.empty() ) {
				++self->fragments;
				ContentCheckWalker check( m_report, entity->getKeyValue( "prefab" ) );
				for ( scene::Node* child : children.nodes ) {
					if ( scene::Traversable* trav = Node_getTraversable( *child ) ) {
						trav->traverse( check );
					}
					else {
						// primitive root child
						if ( Node_isPrefabContent( *child ) ) {
							++check.ownedNodes;
						}
					}
				}
				self->m_report.line( "INFO", std::string( "fragment " ) + entity->getKeyValue( "prefab" ) + ": owned=" + std::to_string( check.ownedNodes ) + " unflagged=" + std::to_string( check.unflaggedNodes ) );
			}
		}
		return true;
	}
};

}

int Prefab_RunSelfTest( const char* reportPath ){
	Report report( reportPath );
	PrefabInspectWalker walker( report );
	GlobalSceneGraph().traverse( walker );

	report.check( walker.prefabEntities > 0, "prefab entities found", std::to_string( walker.prefabEntities ) );
	report.check( walker.fragments == walker.prefabEntities, "every prefab has a fragment root", std::to_string( walker.fragments ) + "/" + std::to_string( walker.prefabEntities ) );
	report.check( walker.prefabSelectableViolations == 0, "prefab entities are selectable", std::to_string( walker.prefabSelectableViolations ) + " violations" );
	report.check( walker.groupViolations == 0, "prefab entities are not groups", std::to_string( walker.groupViolations ) + " violations" );
	report.check( walker.contentSelectableViolations == 0, "prefab content is not selectable", std::to_string( walker.contentSelectableViolations ) + " of " + std::to_string( walker.contentInstances ) + " content instances" );

	// Save-selected-as-prefab must always write brush primitives (brushDef), even from a non-BP host format.
	{
		class SelectFirstBrush : public scene::Graph::Walker
		{
		public:
			bool found = false;
			bool pre( const scene::Path& path, scene::Instance& instance ) const override {
				SelectFirstBrush* self = const_cast<SelectFirstBrush*>( this );
				if ( !self->found && !Instance_isPrefabContent( instance ) && Instance_getBrush( instance ) != nullptr ) {
					Instance_setSelected( instance, true );
					self->found = true;
					return false;
				}
				return true;
			}
		};
		SelectFirstBrush selector;
		GlobalSceneGraph().traverse( selector );
		if ( selector.found ) {
			std::string bpMap = std::string( reportPath ) + ".prefab-bp.map";
			const bool bpSaved = Map_SaveSelectedAsPrefabFile( bpMap.c_str() );
			std::ifstream in( bpMap );
			std::stringstream ss;
			ss << in.rdbuf();
			const std::string text = ss.str();
			report.check( bpSaved && text.find( "brushDef" ) != std::string::npos, "save selected as prefab writes brush primitives", bpMap );
			GlobalSelectionSystem().setSelectedAll( false );
		}
		else {
			report.line( "INFO", "no ordinary brush available for brush-primitives save check" );
		}
	}

	std::string outMap = std::string( reportPath ) + ".roundtrip.map";
	bool saved = Map_SaveFile( outMap.c_str() );
	report.check( saved, "map save round-trip", outMap );
	report.check( walker.prefabEntities > 0 && walker.contentInstances > 0, "prefab content was instantiated", std::to_string( walker.contentInstances ) + " content instances" );

	report.line( "SUMMARY", std::to_string( report.failures ) + " failures" );
	return report.failures == 0 ? 0 : 1;
}
