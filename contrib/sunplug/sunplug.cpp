/*
   Sunplug plugin for GtkRadiant
   Copyright (C) 2004 Topsun
   Thanks to SPoG for help!

   This library is free software; you can redistribute it and/or
   modify it under the terms of the GNU Lesser General Public
   License as published by the Free Software Foundation; either
   version 2.1 of the License, or (at your option) any later version.

   This library is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
   Lesser General Public License for more details.

   You should have received a copy of the GNU Lesser General Public
   License along with this library; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include "ipluginui.h"
#include "sunplug.h"

#include "debugging/debugging.h"

#include "iplugin.h"

#include "string/string.h"
#include "stream/stringstream.h"
#include "modulesystem/singletonmodule.h"

#include "iundo.h"       // declaration of undo system
#include "ientity.h"     // declaration of entity system
#include "iscenegraph.h" // declaration of datastructure of the map

#include "scenelib.h"    // declaration of datastructure of the map
#include "qerplugin.h"   // declaration to use other interfaces as a plugin

#include "generic/vector.h"



void about_plugin_window();
void MapCoordinator();


class SunPlugPluginDependencies :
	public GlobalRadiantModuleRef,  // basic class for all other module refs
	public GlobalUndoModuleRef,     // used to say radiant that something has changed and to undo that
	public GlobalSceneGraphModuleRef, // necessary to handle data in the mapfile (change, retrieve data)
	public GlobalEntityModuleRef    // to access and modify the entities
{
public:
	SunPlugPluginDependencies() :
		GlobalEntityModuleRef( GlobalRadiant().getRequiredGameDescriptionKeyValue( "entities" ) ){ //,
	}
};

//  *************************
// ** standard plugin stuff **
//  *************************
namespace SunPlug
{
char MenuList[100] = "";

const char* init( void* hApp, void* pMainWidget ){
	return "Initializing SunPlug for GTKRadiant";
}
const char* getName(){
	return "SunPlug"; // name that is shown in the menue
}
const char* getCommandList(){
	const char about[] = "About...";
	const char etMapCoordinator[] = ";ET-MapCoordinator";

	strcat( MenuList, about );
//.	if ( strncmp( GlobalRadiant().getGameName(), "etmain", 6 ) == 0 ) {
		strcat( MenuList, etMapCoordinator );
//.	}
	return (const char*)MenuList;
}
const char* getCommandTitleList(){
	return "";
}
void dispatch( const char* command, float* vMin, float* vMax, bool bSingleBrush ){ // message processing
	if ( string_equal( command, "About..." ) ) {
		about_plugin_window();
	}
	if ( string_equal( command, "ET-MapCoordinator" ) ) {
		MapCoordinator();
	}
}
} // namespace

class SunPlugModule : public TypeSystemRef
{
	_QERPluginTable m_plugin;
public:
	typedef _QERPluginTable Type;
	STRING_CONSTANT( Name, "SunPlug" );

	SunPlugModule(){
		m_plugin.m_pfnQERPlug_Init = &SunPlug::init;
		m_plugin.m_pfnQERPlug_GetName = &SunPlug::getName;
		m_plugin.m_pfnQERPlug_GetCommandList = &SunPlug::getCommandList;
		m_plugin.m_pfnQERPlug_GetCommandTitleList = &SunPlug::getCommandTitleList;
		m_plugin.m_pfnQERPlug_Dispatch = &SunPlug::dispatch;
	}
	_QERPluginTable* getTable(){
		return &m_plugin;
	}
};

typedef SingletonModule<SunPlugModule, SunPlugPluginDependencies> SingletonSunPlugModule;

SingletonSunPlugModule g_SunPlugModule;


extern "C" void RADIANT_DLLEXPORT Radiant_RegisterModules( ModuleServer& server ){
	initialiseModule( server );

	g_SunPlugModule.selfRegister();
}



//  **************************
// ** find entities by class **  from radiant/map.cpp
//  **************************
class EntityFindByClassname : public scene::Graph::Walker
{
	const char* m_name;
	Entity*& m_entity;
public:
	EntityFindByClassname( const char* name, Entity*& entity ) : m_name( name ), m_entity( entity ){
		m_entity = 0;
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( m_entity == 0 ) {
			Entity* entity = Node_getEntity( path.top() );
			if ( entity != 0
			     && string_equal( m_name, entity->getClassName() ) ) {
				m_entity = entity;
			}
		}
		return true;
	}
};

Entity* Scene_FindEntityByClass( const char* name ){
	Entity* entity;
	GlobalSceneGraph().traverse( EntityFindByClassname( name, entity ) );
	return entity;
}

//  ************
// ** my stuff **
//  ************

// About dialog
void about_plugin_window(){
	GlobalRadiant().m_pfnMessageBox( "SunPlug v1.0 for NetRadiant 1.5\nby Topsun", "About SunPlug", EMessageBoxType::Info, 0 );
}


AABB GetMapBounds(){
	scene::Path path = makeReference( GlobalSceneGraph().root() ); // get the path to the root element of the graph
	scene::Instance* instance = GlobalSceneGraph().find( path ); // find the instance to the given path
	return instance->worldAABB(); // get the bounding box of the level
}

// get the current bounding box and return the optimal coordinates
auto GetOptimalCoordinates(){
	const AABB bounds = GetMapBounds();
	const float max = std::max( { bounds.extents.x(), bounds.extents.y(), 175.f } ); // the square must be at least 350x350 units
	return std::pair( BasicVector2<int>( bounds.origin.vec2() - Vector2( max, max ) ),
	                  BasicVector2<int>( bounds.origin.vec2() + Vector2( max, max ) ) );
}


// MapCoordinator dialog window
void MapCoordinator(){
	// find the entity worldspawn
	if ( Entity *theWorldspawn = Scene_FindEntityByClass( "worldspawn" ) ) { // need to have a worldspawn otherwise setting a value crashes the radiant
		// get the current values of the mapcoords
		BasicVector2<int> min( 0, 0 ), max( 0, 0 );
		{
			StringTokeniser tokeniser( theWorldspawn->getKeyValue( "mapcoordsmins" ) ); // upper left corner
			min.x() = atoi( tokeniser.getToken() ); // minimum of x value
			min.y() = atoi( tokeniser.getToken() ); // maximum of y value
		}
		{
			StringTokeniser tokeniser( theWorldspawn->getKeyValue( "mapcoordsmaxs" ) ); // lower right corner
			max.x() = atoi( tokeniser.getToken() ); // maximum of x value
			max.y() = atoi( tokeniser.getToken() ); // minimum of y value
		}

		globalOutputStream() << "SunPlug: calculating optimal coordinates\n"; // write to console that we are calculating the coordinates
		const auto [ calc_min, calc_max ] = GetOptimalCoordinates(); // calculate optimal mapcoords with the dimensions of the level bounding box
		globalOutputStream() << "SunPlug: advised mapcoordsmins=" << calc_min.x() << ' ' << calc_max.y() << '\n'; // console info about mapcoordsmins
		globalOutputStream() << "SunPlug: advised mapcoordsmaxs=" << calc_max.x() << ' ' << calc_min.y() << '\n'; // console info about mapcoordsmaxs

		double minX = min.x(), minY = min.y(), maxX = max.x(), maxY = max.y();
		constexpr const char* buttons[] = { "Set", "Cancel" };
		const bool accepted = GlobalPluginUi().runDialog( "ET-MapCoordinator", 340, 3, buttons, [&, calc_min = calc_min, calc_max = calc_max]( ui::Ui& ui ){
			ui::row( ui, { ui.px( 100 ), -1 } );
			ui::label( ui, "" );
			if ( ui::button( ui, "Get optimal mapcoords" ) ) {
				minX = calc_min.x();
				minY = calc_max.y();
				maxX = calc_max.x();
				maxY = calc_min.y();
				ui.field.id = 0; // a field that is edited would keep its text
			}
			const auto line = [&ui]( const char* name, double& x, double& y ){
				const int label = ui.px( 14 ), width = ui.px( 90 );
				ui::row( ui, { ui.px( 100 ), label, width, label, width } );
				ui::label( ui, name );
				mu_push_id( &ui.mu(), name, int( strlen( name ) ) );
				for ( const auto& [ axis, value ] : { std::pair<const char*, double*>( "X:", &x ), { "Y:", &y } } )
				{
					ui::label( ui, axis );
					GlobalPluginUi().spinner( ui, axis, *value, { .min = -65536, .max = 65536, .step = 1 }, ui.mu().last_rect );
				}
				mu_pop_id( &ui.mu() );
			};
			line( "MapCoordsMins", minX, minY );
			line( "MapCoordsMaxs", maxX, maxY );
		} ) == 0;

		if ( accepted ) {
			UndoableCommand undo( "SunPlug.entitySetMapcoords" );
			theWorldspawn->setKeyValue( "mapcoordsmins", StringStream<64>( int( minX ), ' ', int( minY ) ) );
			theWorldspawn->setKeyValue( "mapcoordsmaxs", StringStream<64>( int( maxX ), ' ', int( maxY ) ) );
		}
	}
	else {
		globalErrorStream() << "SunPlug: no worldspawn found!\n"; // output error to console

		GlobalRadiant().m_pfnMessageBox( "No worldspawn was found in the map!\nIn order to use this tool the map must have at least one brush in the worldspawn.",
			"ET-MapCoordinator", EMessageBoxType::Error, 0 );
	}
}
