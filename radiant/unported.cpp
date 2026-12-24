/*
   Copyright (C) 1999-2006 Id Software, Inc. and contributors.
   For a list of contributors, see the accompanying CONTRIBUTORS file.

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

#include "unported.h"

#include "build.h"
#include "commands.h"
#include "entity.h"
#include "entityinspector.h"
#include "entitylist.h"
#include "findtexturedialog.h"
#include "gtkdlgs.h"
#include "gtkutil/menu.h"
#include "gtkutil/messagebox.h"
#include "gtkutil/widget.h"
#include "issuebrowser.h"
#include "layerswindow.h"
#include "mainframe.h"
#include "modelwindow.h"
#include "panel.h"
#include "prefabwindow.h"
#include "preferences.h"
#include "preferencesystem.h"
#include "qe3.h"
#include "shaderlib.h"
#include "signal/signal.h"
#include "stream/stringstream.h"
#include "stringio.h"
#include "surfacedialog.h"
#include "texwindow.h"
#include "treemodel.h"
#include "ientity.h"
#include "ishaders.h"
#include "moduleobserver.h"

#include <list>

void Unported_show( const char* name ){
	globalWarningStream() << name << " is not ported yet\n";
	message_box( StringStream( "'", name, "' is not available yet in this version." ), "Not ported yet" );
}

class UnportedPanel final : public Panel
{
	const char* m_name;
public:
	UnportedPanel( const char* name ) : m_name( name ){
	}
	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		ui.drawText( rect, m_name + std::string( " is not ported yet" ), ui.theme().textDisabled, MU_OPT_ALIGNCENTER );
	}
};

struct UnportedCommand
{
	const char* name;
	void show() const {
		Unported_show( name );
	}
	void notActive( const BoolImportCallback& importer ) const {
		importer( false );
	}
};
static std::list<UnportedCommand> g_unportedCommands;

static void unportedCommand( const char* name, const Accelerator& accelerator = {} ){
	g_unportedCommands.push_back( { name } );
	GlobalCommands_insert( name, ConstMemberCaller<UnportedCommand, void(), &UnportedCommand::show>( g_unportedCommands.back() ), accelerator );
}
static void unportedToggle( const char* name, const Accelerator& accelerator = {} ){
	g_unportedCommands.push_back( { name } );
	GlobalToggles_insert( name, ConstMemberCaller<UnportedCommand, void(), &UnportedCommand::show>( g_unportedCommands.back() ),
	                      ConstMemberCaller<UnportedCommand, void(const BoolImportCallback&), &UnportedCommand::notActive>( g_unportedCommands.back() ), accelerator );
}

static void Unported_registerCommands(){
	// texwindow.cpp
	unportedCommand( "TagSearchUntagged" );
	unportedCommand( "TagSearch" );
	unportedCommand( "TagAdd" );
	unportedCommand( "TagRename" );
	unportedCommand( "TagDelete" );
	unportedCommand( "TagCopy" );
	unportedCommand( "TagPaste" );
	unportedCommand( "RefreshShaders" );
	unportedToggle( "ShowInUse", Accelerator( "U" ) );
	unportedCommand( "ShowAllTextures", Accelerator( "Ctrl+A" ) );
	unportedCommand( "ToggleTextures", Accelerator( "T" ) );
	unportedToggle( "ToggleShowShaders" );
	unportedToggle( "ToggleShowTextures" );
	unportedToggle( "ToggleShowShaderlistOnly" );
	unportedToggle( "FixedSize" );
	unportedToggle( "FilterNotex" );
	unportedToggle( "EnableAlpha" );
	unportedToggle( "TagsToggleGui" );
	unportedToggle( "SearchFromStart" );
	// findtexturedialog.cpp
	unportedCommand( "FindReplaceTextures" );
	// layerswindow.cpp
	unportedCommand( "ExpandSelectionToLayers", Accelerator( "Ctrl+Q" ) );
	unportedCommand( "LayersMenu", Accelerator( "Shift+Q" ) );
	// surfacedialog.cpp
	unportedCommand( "SurfaceInspector", Accelerator( "S" ) );
}

// 3A: entity inspector and list

Panel* EntityInspector_constructWindow(){
	static UnportedPanel panel( "Entity inspector" );
	GlobalEntityCreator().setKeyValueChangedFunc( []{} ); // must be set
	return &panel;
}
void EntityInspector_construct(){
}
void EntityInspector_destroy(){
}
std::string EntityInspector_selectedColorKey(){
	return {};
}
void EntityList_Construct(){
}
void EntityList_Destroy(){
}
void EntityList_toggleShown(){
	Unported_show( "Entity List" );
}
class GraphTreeModel* graph_tree_model_new(){
	return nullptr;
}
void graph_tree_model_delete( GraphTreeModel* model ){
}
void graph_tree_model_insert( GraphTreeModel* model, const scene::Instance& instance ){
}
void graph_tree_model_erase( GraphTreeModel* model, const scene::Instance& instance ){
}

// 3B: texture browser

Panel* g_page_textures;

static CopiedString g_selectedShader;
static Vector3 g_textureBackground( .25f, .25f, .25f );
static Signal0 g_activeShadersChanged;
static Signal0 g_shadersRealised;

void TextureClipboard_textureSelected( const char* shader );

class UnportedShadersObserver : public ModuleObserver
{
public:
	void realise() override {
		g_shadersRealised();
	}
	void unrealise() override {
	}
};
static UnportedShadersObserver g_shadersObserver;

const char* TextureBrowser_GetSelectedShader(){
	return g_selectedShader.c_str();
}
void TextureBrowser_SetSelectedShader( const char* shader ){
	g_selectedShader = shader;
}
Panel* TextureBrowser_constructWindow(){
	static UnportedPanel panel( "Texture browser" );
	return &panel;
}
void TextureBrowser_destroyWindow(){
}
void TextureBrowser_show(){
}
void TextureBrowser_exportTitle( const StringImportCallback& importer ){
	importer( "Textures" );
}
const Vector3& TextureBrowser_getBackgroundColour(){
	return g_textureBackground;
}
void TextureBrowser_setBackgroundColour( const Vector3& colour ){
	g_textureBackground = colour;
}
void TextureBrowser_addActiveShadersChangedCallback( const SignalHandler& handler ){
	g_activeShadersChanged.connectLast( handler );
}
void TextureBrowser_addShadersRealiseCallback( const SignalHandler& handler ){
	g_shadersRealised.connectLast( handler );
}
void TextureBrowser_Construct(){
	g_selectedShader = texdef_name_default();
	GlobalShaderSystem().attach( g_shadersObserver );
	GlobalPreferenceSystem().registerPreference( "ColorTexBroBackground", Vector3ImportStringCaller( g_textureBackground ), Vector3ExportStringCaller( g_textureBackground ) );
	Unported_registerCommands();
}
void TextureBrowser_Destroy(){
	GlobalShaderSystem().detach( g_shadersObserver );
}
void FindTextureDialog_Construct(){
}
void FindTextureDialog_Destroy(){
}

// 3C: surface inspector

si_globals_t g_si_globals;

void SurfaceInspector_Construct(){
	TextureTools_registerCommands();
	FaceTextureClipboard_setDefault();

	GlobalPreferenceSystem().registerPreference( "SI_SurfaceTexdef_Scale1", FloatImportStringCaller( g_si_globals.scale[0] ), FloatExportStringCaller( g_si_globals.scale[0] ) );
	GlobalPreferenceSystem().registerPreference( "SI_SurfaceTexdef_Scale2", FloatImportStringCaller( g_si_globals.scale[1] ), FloatExportStringCaller( g_si_globals.scale[1] ) );
	GlobalPreferenceSystem().registerPreference( "SI_SurfaceTexdef_Shift1", FloatImportStringCaller( g_si_globals.shift[0] ), FloatExportStringCaller( g_si_globals.shift[0] ) );
	GlobalPreferenceSystem().registerPreference( "SI_SurfaceTexdef_Shift2", FloatImportStringCaller( g_si_globals.shift[1] ), FloatExportStringCaller( g_si_globals.shift[1] ) );
	GlobalPreferenceSystem().registerPreference( "SI_SurfaceTexdef_Rotate", FloatImportStringCaller( g_si_globals.rotate ), FloatExportStringCaller( g_si_globals.rotate ) );
}
void SurfaceInspector_Destroy(){
}

// 3D: model and prefab browsers

#define UNPORTED_BROWSER( Name, Setting ) \
static Vector3 g_background##Name( .25f, .25f, .25f ); \
void Name##Browser_Construct(){ \
	GlobalPreferenceSystem().registerPreference( Setting, Vector3ImportStringCaller( g_background##Name ), Vector3ExportStringCaller( g_background##Name ) ); \
} \
void Name##Browser_Destroy(){ \
} \
Panel* Name##Browser_constructWindow(){ \
	static UnportedPanel panel( #Name " browser" ); \
	return &panel; \
} \
void Name##Browser_destroyWindow(){ \
} \
void Name##Browser_flushReferences(){ \
} \
const Vector3& Name##Browser_getBackgroundColour(){ \
	return g_background##Name; \
} \
void Name##Browser_setBackgroundColour( const Vector3& colour ){ \
	g_background##Name = colour; \
}
UNPORTED_BROWSER( Model, "ColorModBroBackground" )
UNPORTED_BROWSER( Prefab, "ColorPrefabBroBackground" )

// 3E: layers and issues

Panel* LayersBrowser_constructWindow(){
	static UnportedPanel panel( "Layers browser" );
	return &panel;
}
void LayersBrowser_destroyWindow(){
}
Menu* LayersBrowser_createMoveSelectionMenu( Menu* parent ){
	return parent->addMenu( "Move to layer" );
}
void Layers_registerCommands(){
}
void Layers_registerShortcuts(){
}
Panel* IssueBrowser_constructWindow(){
	static UnportedPanel panel( "Issue browser" );
	return &panel;
}
void IssueBrowser_destroyWindow(){
}

// 3F: dialogs and build menu

CopiedString g_TextEditor_editorCommand;
Menu* g_bsp_menu;

bool DoLightIntensityDlg( int *intensity ){
	Unported_show( "Light intensity" );
	return false;
}
void DoShaderInfoDlg( const char* name, const char* filename, const char* title ){
	Unported_show( title );
}
void DoShaderView( const char *shaderFileName, const char *shaderName, bool external_editor ){
	Unported_show( "Shader View" );
}
void DoInstallDevFilesDlg( const char *enginePath ){
}
void Game_constructPreferences( PreferencesPage& page ){
}
void DoSides( EBrushPrefab type ){
	Unported_show( "Arbitrary sides" );
}
void DoAbout(){
	message_box( "NetRadiant-Custom " RADIANT_VERSION "\n" __DATE__ "\n\n" RADIANT_ABOUTMSG, "About NetRadiant" );
}
void DoCommandListDlg(){
	Unported_show( "Command list" );
}
void build_set_variable( const char* name, const char* value ){
}
std::vector<CopiedString> build_construct_commands( size_t buildIdx, bool* allowRunEngine ){
	return {};
}
void DoBuildMenu(){
	Unported_show( "Build menu" );
}
void BuildMenu_Construct(){
}
void BuildMenu_Destroy(){
}
void Build_constructMenu( Menu* menu ){
}
void Build_runRecentExecutedBuild(){
	Unported_show( "Build menu" );
}
