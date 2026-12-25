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

//
// Main Window for Q3Radiant
//
// Leonardo Zide (leo@lokigames.com)
//

#include "mainframe.h"

#include "debugging/debugging.h"
#include "version.h"

#include "ifilesystem.h"
#include "ientity.h"
#include "ishaders.h"
#include "ieclass.h"
#include "irender.h"
#include "moduleobserver.h"

#include <ctime>

#include <cmath>

#include "commandlib.h"
#include "scenelib.h"
#include "stream/stringstream.h"
#include "signal/isignal.h"
#include "os/path.h"
#include "os/file.h"
#include <glib.h>
#include "moduleobservers.h"

#include "gtkutil/filechooser.h"
#include "gtkutil/messagebox.h"
#include "gtkutil/widget.h"

#include "autosave.h"
#include "build.h"
#include "brushmanip.h"
#include "camwindow.h"
#include "csg.h"
#include "viewwidget.h"
#include "commands.h"
#include "console.h"
#include "entity.h"
#include "entityinspector.h"
#include "entitylist.h"
#include "filters.h"
#include "findtexturedialog.h"
#include "grid.h"
#include "groupdialog.h"
#include "gtkdlgs.h"
#include "gtkmisc.h"
#include "help.h"
#include "map.h"
#include "mru.h"
#include "patchmanip.h"
#include "plugin.h"
#include "pluginmanager.h"
#include "pluginmenu.h"
#include "plugintoolbar.h"
#include "preferences.h"
#include "qe3.h"
#include "select.h"
#include "selection.h"
#include "server.h"
#include "surfacedialog.h"
#include "textures.h"
#include "texwindow.h"
#include "modelwindow.h"
#include "prefabwindow.h"
#include "layerswindow.h"
#include "url.h"
#include "xywindow.h"
#include "windowobservers.h"
#include "renderstate.h"
#include "feedback.h"
#include "referencecache.h"
#include "issuebrowser.h"

#include "colors.h"
#include "detachedmenu.h"
#include "tools.h"
#include "toolbars.h"
#include "filterbar.h"


// VFS
class VFSModuleObserver : public ModuleObserver
{
	std::size_t m_unrealised;
public:
	VFSModuleObserver() : m_unrealised( 1 ){
	}
	void realise() override {
		if ( --m_unrealised == 0 ) {
			QE_InitVFS();
			GlobalFileSystem().initialise();
		}
	}
	void unrealise() override {
		if ( ++m_unrealised == 1 ) {
			GlobalFileSystem().shutdown();
		}
	}
};

VFSModuleObserver g_VFSModuleObserver;

void VFS_Construct(){
	Radiant_attachHomePathsObserver( g_VFSModuleObserver );
}
void VFS_Destroy(){
	Radiant_detachHomePathsObserver( g_VFSModuleObserver );
}

// Home Paths

#ifdef WIN32
#include <shlobj.h>
#include <objbase.h>
const GUID qFOLDERID_SavedGames = {0x4C5C32FF, 0xBB9D, 0x43b0, {0xB5, 0xB4, 0x2D, 0x72, 0xE5, 0x4E, 0xAA, 0xA4}};
#define qREFKNOWNFOLDERID GUID
#define qKF_FLAG_CREATE 0x8000
#define qKF_FLAG_NO_ALIAS 0x1000
typedef HRESULT ( WINAPI qSHGetKnownFolderPath_t )( qREFKNOWNFOLDERID rfid, DWORD dwFlags, HANDLE hToken, PWSTR *ppszPath );
static qSHGetKnownFolderPath_t *qSHGetKnownFolderPath;
#endif
void HomePaths_Realise(){
	do
	{
		const char* prefix = g_pGameDescription->getKeyValue( "prefix" );
		if ( !string_empty( prefix ) ) {
			StringOutputStream path( 256 );

#if defined( __APPLE__ )
			path( DirectoryCleaned( g_get_home_dir() ), "Library/Application Support", ( prefix + 1 ), '/' );
			if ( file_is_directory( path ) ) {
				g_qeglobals.m_userEnginePath = path;
				break;
			}
			path( DirectoryCleaned( g_get_home_dir() ), prefix, '/' );
#endif

#if defined( WIN32 )
			TCHAR mydocsdir[MAX_PATH + 1];
			wchar_t *mydocsdirw;
			HMODULE shfolder = LoadLibrary( "shfolder.dll" );
			if ( shfolder ) {
				qSHGetKnownFolderPath = (qSHGetKnownFolderPath_t *) GetProcAddress( shfolder, "SHGetKnownFolderPath" );
			}
			else{
				qSHGetKnownFolderPath = nullptr;
			}
			CoInitializeEx( nullptr, COINIT_APARTMENTTHREADED );
			if ( qSHGetKnownFolderPath && qSHGetKnownFolderPath( qFOLDERID_SavedGames, qKF_FLAG_CREATE | qKF_FLAG_NO_ALIAS, nullptr, &mydocsdirw ) == S_OK ) {
				memset( mydocsdir, 0, sizeof( mydocsdir ) );
				wcstombs( mydocsdir, mydocsdirw, sizeof( mydocsdir ) - 1 );
				CoTaskMemFree( mydocsdirw );
				path( DirectoryCleaned( mydocsdir ), ( prefix + 1 ), '/' );
				if ( file_is_directory( path ) ) {
					g_qeglobals.m_userEnginePath = path;
					CoUninitialize();
					FreeLibrary( shfolder );
					break;
				}
			}
			CoUninitialize();
			if ( shfolder ) {
				FreeLibrary( shfolder );
			}
			if ( SUCCEEDED( SHGetFolderPath( nullptr, CSIDL_PERSONAL, nullptr, 0, mydocsdir ) ) ) {
				path( DirectoryCleaned( mydocsdir ), "My Games/", ( prefix + 1 ), '/' );
				// win32: only add it if it already exists
				if ( file_is_directory( path ) ) {
					g_qeglobals.m_userEnginePath = path;
					break;
				}
			}
#endif

#if defined( POSIX )
			path( DirectoryCleaned( g_get_home_dir() ), prefix, '/' );
			g_qeglobals.m_userEnginePath = path;
			break;
#endif
		}

		g_qeglobals.m_userEnginePath = EnginePath_get();
	}
	while ( false );

	Q_mkdir( g_qeglobals.m_userEnginePath.c_str() );

	g_qeglobals.m_userGamePath = StringStream( g_qeglobals.m_userEnginePath, gamename_get(), '/' );
	ASSERT_MESSAGE( !g_qeglobals.m_userGamePath.empty(), "HomePaths_Realise: user-game-path is empty" );
	Q_mkdir( g_qeglobals.m_userGamePath.c_str() );
}

ModuleObservers g_homePathObservers;

void Radiant_attachHomePathsObserver( ModuleObserver& observer ){
	g_homePathObservers.attach( observer );
}

void Radiant_detachHomePathsObserver( ModuleObserver& observer ){
	g_homePathObservers.detach( observer );
}

class HomePathsModuleObserver : public ModuleObserver
{
	std::size_t m_unrealised;
public:
	HomePathsModuleObserver() : m_unrealised( 1 ){
	}
	void realise() override {
		if ( --m_unrealised == 0 ) {
			HomePaths_Realise();
			g_homePathObservers.realise();
		}
	}
	void unrealise() override {
		if ( ++m_unrealised == 1 ) {
			g_homePathObservers.unrealise();
		}
	}
};

HomePathsModuleObserver g_HomePathsModuleObserver;

void HomePaths_Construct(){
	Radiant_attachEnginePathObserver( g_HomePathsModuleObserver );
}
void HomePaths_Destroy(){
	Radiant_detachEnginePathObserver( g_HomePathsModuleObserver );
}


// Engine Path

CopiedString g_strEnginePath;
ModuleObservers g_enginePathObservers;
std::size_t g_enginepath_unrealised = 1;

void Radiant_attachEnginePathObserver( ModuleObserver& observer ){
	g_enginePathObservers.attach( observer );
}

void Radiant_detachEnginePathObserver( ModuleObserver& observer ){
	g_enginePathObservers.detach( observer );
}


void EnginePath_Realise(){
	if ( --g_enginepath_unrealised == 0 ) {
		g_enginePathObservers.realise();
	}
}


const char* EnginePath_get(){
	ASSERT_MESSAGE( g_enginepath_unrealised == 0, "EnginePath_get: engine path not realised" );
	return g_strEnginePath.c_str();
}

void EnginePath_Unrealise(){
	if ( ++g_enginepath_unrealised == 1 ) {
		g_enginePathObservers.unrealise();
	}
}

static CopiedString g_installedDevFilesPath; // track last engine path, where dev files installation occured, to prompt again when changed

static void installDevFiles(){
	if( !path_equal( g_strEnginePath.c_str(), g_installedDevFilesPath.c_str() ) ){
		ASSERT_MESSAGE( g_enginepath_unrealised != 0, "installDevFiles: engine path realised" );
		DoInstallDevFilesDlg( g_strEnginePath.c_str() );
		g_installedDevFilesPath = g_strEnginePath;
	}
}

void setEnginePath( CopiedString& self, const char* value ){
	const auto buffer = StringStream( DirectoryCleaned( value ) );
	if ( !path_equal( buffer, self.c_str() ) ) {
#if 0
		while ( !ConfirmModified( "Paths Changed" ) )
		{
			if ( Map_Unnamed( g_map ) ) {
				Map_SaveAs();
			}
			else
			{
				Map_Save();
			}
		}
		Map_RegionOff();
#endif

		ScopeDisableScreenUpdates disableScreenUpdates( "Processing...", "Changing Engine Path" );

		EnginePath_Unrealise();

		self = buffer;

		installDevFiles();

		EnginePath_Realise();
	}
}
typedef ReferenceCaller<CopiedString, void(const char*), setEnginePath> EnginePathImportCaller;


// Extra Resource Path

std::array<CopiedString, 5> g_strExtraResourcePaths;

const std::array<CopiedString, 5>& ExtraResourcePaths_get(){
	return g_strExtraResourcePaths;
}


// App Path

CopiedString g_strAppPath;                 ///< holds the full path of the executable

const char* AppPath_get(){
	return g_strAppPath.c_str();
}

/// the path to the local rc-dir
const char* LocalRcPath_get(){
	static CopiedString rc_path;
	if ( rc_path.empty() ) {
		rc_path = StringStream( GlobalRadiant().getSettingsPath(), g_pGameDescription->mGameFile, '/' );
	}
	return rc_path.c_str();
}

/// directory for temp files
/// NOTE: on *nix this is were we check for .pid
CopiedString g_strSettingsPath;
const char* SettingsPath_get(){
	return g_strSettingsPath.c_str();
}


/*!
   points to the game tools directory, for instance
   C:/Program Files/Quake III Arena/GtkRadiant
   (or other games)
   this is one of the main variables that are configured by the game selection on startup
   [GameToolsPath]/plugins
   [GameToolsPath]/modules
   and also q3map, bspc
 */
CopiedString g_strGameToolsPath;           ///< this is set by g_GamesDialog

const char* GameToolsPath_get(){
	return g_strGameToolsPath.c_str();
}


void Paths_constructPreferences( PreferencesPage& page ){
	page.appendPathEntry( "Engine Path", true,
	                      StringImportCallback( EnginePathImportCaller( g_strEnginePath ) ),
	                      StringExportCallback( StringExportCaller( g_strEnginePath ) )
	                    );
}
void Paths_constructPage( PreferenceGroup& group ){
	PreferencesPage page( group.createPage( "Paths", "Path Settings" ) );
	Paths_constructPreferences( page );
	for( auto& extraPath : g_strExtraResourcePaths )
		page.appendPathEntry( "Extra Resource Path", true,
		                      StringImportCallback( EnginePathImportCaller( extraPath ) ),
		                      StringExportCallback( StringExportCaller( extraPath ) )
		                    );
}
void Paths_registerPreferencesPage(){
	PreferencesDialog_addGamePage( makeCallbackF( Paths_constructPage ) );
}


class PathsDialog : public Dialog
{
	std::string m_text;
public:
	void BuildDialog() override {
		title = "Engine Path Configuration";
		width = 620;
		height = 150;
		const char* engine;
#if defined( WIN32 )
		engine = g_pGameDescription->getKeyValue( "engine_win32" );
#elif defined( __linux__ ) || defined ( __FreeBSD__ )
		engine = g_pGameDescription->getKeyValue( "engine_linux" );
#elif defined( __APPLE__ )
		engine = g_pGameDescription->getKeyValue( "engine_macos" );
#else
#error "unsupported platform"
#endif
		m_text = "Select directory, where game executable sits";
		if ( !string_empty( engine ) ) { // not every game names it for every system
			m_text += StringStream( " (typically ", Quoted( engine ), ")" ).c_str();
		}
		PreferencesPage page( *this, addForm( "Path settings" ) );
		Paths_constructPreferences( page );
	}
	void build( ui::Ui& ui ) override {
		ui::paragraph( ui, m_text );
		for ( const auto& form : forms() )
			form->build( ui );
		ui::row( ui, { ui.px( -90 ), -1 } );
		ui::label( ui, "" );
		if ( ui::button( ui, "OK" ) ) {
			EndModal( DialogCode::Accepted );
		}
	}
};

PathsDialog g_PathsDialog;

static bool g_strEnginePath_was_empty_1st_start = false;

void EnginePath_verify(){
	if ( !file_exists( g_strEnginePath.c_str() ) || g_strEnginePath_was_empty_1st_start ) {
		g_installedDevFilesPath = ""; // trigger install for non existing engine path case
		if ( !shell::globalShell().offscreen() ) {
			g_PathsDialog.Create();
			g_PathsDialog.DoModal();
			g_PathsDialog.Destroy();
		}
	}
	installDevFiles(); // try this anytime, as engine path may be set via command line or -gamedetect
}

namespace
{
CopiedString g_gamename;
CopiedString g_gamemode;
ModuleObservers g_gameNameObservers;
ModuleObservers g_gameModeObservers;
}

void Radiant_attachGameNameObserver( ModuleObserver& observer ){
	g_gameNameObservers.attach( observer );
}

void Radiant_detachGameNameObserver( ModuleObserver& observer ){
	g_gameNameObservers.detach( observer );
}

const char* basegame_get(){
	return g_pGameDescription->getRequiredKeyValue( "basegame" );
}

const char* gamename_get(){
	if ( g_gamename.empty() ) {
		return basegame_get();
	}
	return g_gamename.c_str();
}

void gamename_set( const char* gamename ){
	if ( !string_equal( gamename, g_gamename.c_str() ) ) {
		g_gameNameObservers.unrealise();
		g_gamename = gamename;
		g_gameNameObservers.realise();
	}
}

void Radiant_attachGameModeObserver( ModuleObserver& observer ){
	g_gameModeObservers.attach( observer );
}

void Radiant_detachGameModeObserver( ModuleObserver& observer ){
	g_gameModeObservers.detach( observer );
}

const char* gamemode_get(){
	return g_gamemode.c_str();
}

void gamemode_set( const char* gamemode ){
	if ( !string_equal( gamemode, g_gamemode.c_str() ) ) {
		g_gameModeObservers.unrealise();
		g_gamemode = gamemode;
		g_gameModeObservers.realise();
	}
}

#include "os/dir.h"

const char* const c_library_extension =
#if defined( WIN32 )
    "dll"
#elif defined ( __APPLE__ )
    "dylib"
#elif defined( __linux__ ) || defined ( __FreeBSD__ )
    "so"
#endif
    ;

void Radiant_loadModules( const char* path ){
	Directory_forEach( path, matchFileExtension( c_library_extension, [&]( const char *name ){
		char fullname[1024];
		ASSERT_MESSAGE( strlen( path ) + strlen( name ) < 1024, "" );
		strcpy( fullname, path );
		strcat( fullname, name );
		globalOutputStream() << "Found " << SingleQuoted( fullname ) << '\n';
		GlobalModuleServer_loadModule( fullname );
	}));
}

void Radiant_loadModulesFromRoot( const char* directory ){
	Radiant_loadModules( StringStream( directory, g_pluginsDir ) );

	if ( !string_equal( g_pluginsDir, g_modulesDir ) ) {
		Radiant_loadModules( StringStream( directory, g_modulesDir ) );
	}
}


class WorldspawnColourEntityClassObserver : public ModuleObserver
{
	std::size_t m_unrealised;
public:
	WorldspawnColourEntityClassObserver() : m_unrealised( 1 ){
	}
	void realise() override {
		if ( --m_unrealised == 0 ) {
			SetWorldspawnColour( g_xywindow_globals.color_brushes );
		}
	}
	void unrealise() override {
		if ( ++m_unrealised == 1 ) {
		}
	}
};

WorldspawnColourEntityClassObserver g_WorldspawnColourEntityClassObserver;


ModuleObservers g_gameToolsPathObservers;

void Radiant_attachGameToolsPathObserver( ModuleObserver& observer ){
	g_gameToolsPathObservers.attach( observer );
}

void Radiant_detachGameToolsPathObserver( ModuleObserver& observer ){
	g_gameToolsPathObservers.detach( observer );
}

void Radiant_Initialise(){
	GlobalModuleServer_Initialise();

	Radiant_loadModulesFromRoot( AppPath_get() );

	Preferences_Load();

	bool success = Radiant_Construct( GlobalModuleServer_get() );
	ASSERT_MESSAGE( success, "module system failed to initialise - see radiant.log for error messages" );

	g_gameToolsPathObservers.realise();
	g_gameModeObservers.realise();
	g_gameNameObservers.realise();
}

void Radiant_Shutdown(){
	g_gameNameObservers.unrealise();
	g_gameModeObservers.unrealise();
	g_gameToolsPathObservers.unrealise();

	if ( !g_preferences_globals.disable_ini ) {
		globalOutputStream() << "Start writing prefs\n";
		Preferences_Save();
		globalOutputStream() << "Done prefs\n";
	}

	Radiant_Destroy();

	GlobalModuleServer_Shutdown();
}

void Exit(){
	if ( ConfirmModified( "Exit Radiant" ) ) {
		shell::globalShell().quit();
	}
}

#include "environment.h"

#ifdef WIN32
#include <process.h>
#else
#include <spawn.h>
/* According to the Single Unix Specification, environ is not
 * in any system header, although unistd.h often declares it.
 */
extern char **environ;
#endif
void Radiant_Restart(){
	if( ConfirmModified( "Restart Radiant" ) ){
		const auto mapname = StringStream( Quoted( Map_Name( g_map ) ) );

		char *argv[] = { string_clone( environment_get_app_filepath() ),
	                     Map_Unnamed( g_map )? nullptr : string_clone( mapname ),
	                     nullptr };
#ifdef WIN32
		const int status = !_spawnv( P_NOWAIT, argv[0], argv );
#else
		const int status = posix_spawn( nullptr, argv[0], nullptr, nullptr, argv, environ );
#endif

		// quit if radiant successfully started
		if ( status == 0 ) {
			shell::globalShell().quit();
		}
	}
}


void Restart(){
	PluginsMenu_clear();
	PluginToolbar_clear();

	Radiant_Shutdown();
	Radiant_Initialise();

	PluginsMenu_populate();

	PluginToolbar_populate();
}


void OpenUpdateURL(){
	OpenURL( "https://github.com/Garux/netradiant-custom/releases/latest" );
#if 0
	// build the URL
	StringOutputStream URL( 256 );
	URL << "http://www.icculus.org/netradiant/?cmd=update&data=dlupdate&query_dlup=1";
#ifdef WIN32
	URL << "&OS_dlup=1";
#elif defined( __APPLE__ )
	URL << "&OS_dlup=2";
#else
	URL << "&OS_dlup=3";
#endif
	URL << "&Version_dlup=" RADIANT_VERSION;
	g_GamesDialog.AddPacksURL( URL );
	OpenURL( URL );
#endif
}

// open the Q3Rad manual
void OpenHelpURL(){
	// at least on win32, AppPath + "docs/index.html"
	OpenURL( StringStream( AppPath_get(), "docs/index.html" ) );
}

void OpenBugReportURL(){
	// OpenURL( "http://www.icculus.org/netradiant/?cmd=bugs" );
	OpenURL( "https://github.com/Garux/netradiant-custom/issues" );
}


Panel* g_page_console;

void Console_ToggleShow(){
	GroupDialog_showPage( g_page_console );
}

Panel* g_page_entity;

void EntityInspector_ToggleShow(){
	GroupDialog_showPage( g_page_entity );
}

Panel* g_page_models;

void ModelBrowser_ToggleShow(){
	GroupDialog_showPage( g_page_models );
}

Panel* g_page_prefabs;

void PrefabBrowser_ToggleShow(){
	GroupDialog_showPage( g_page_prefabs );
}

Panel* g_page_layers;

void LayersBrowser_ToggleShow(){
	GroupDialog_showPage( g_page_layers);
}

Panel* g_page_issues;

void IssueBrowser_ToggleShow(){
	GroupDialog_showPage( g_page_issues );
}


static shell::CallbackTimer s_qe_every_second_timer( []{
	if ( !shell::globalShell().mouseDown() ) {
		QE_CheckAutoSave();
	}
}, 1000, true );


namespace
{
clock_t g_lastRedrawTime = 0;
const clock_t c_redrawInterval = clock_t( CLOCKS_PER_SEC / 10 );

bool redrawRequired(){
	clock_t currentTime = std::clock();
	if ( currentTime - g_lastRedrawTime >= c_redrawInterval ) {
		g_lastRedrawTime = currentTime;
		return true;
	}
	return false;
}
}

typedef std::list<CopiedString> StringStack;
StringStack g_wait_stack;
static std::string g_wait_title, g_wait_text; // empty if there is no wait dialog

/// \brief Shown in front of everything while the editor is busy.
static void WaitDialog_build( ui::Ui& ui ){
	if ( g_wait_stack.empty() || ui.modalDepth() != 0 ) { // not over a question, for example whether to install files
		return;
	}
	const int width = std::max( ui.px( 240 ), std::max( ui.font().width( g_wait_text ), ui.font().width( g_wait_title ) ) + ui.px( 40 ) );
	const ui::Rect rect{ ( ui.width() - width ) / 2, ( ui.height() - ui.rowHeight() * 3 ) / 2, width, ui.rowHeight() * 3 };
	ui.closePopups();
	mu_begin_window_ex( &ui.mu(), "!wait", rect, MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL );
	mu_Container& container = *mu_get_current_container( &ui.mu() );
	container.rect = rect;
	mu_bring_to_front( &ui.mu(), &container );
	ui::Rect area = rect;
	const ui::Rect title = ui::cutTop( area, ui.rowHeight() );
	ui.drawRect( title, ui.theme().title );
	ui.drawText( title, g_wait_title, ui.theme().text, MU_OPT_ALIGNCENTER );
	ui.drawText( area, g_wait_text, ui.theme().text, MU_OPT_ALIGNCENTER );
	ui.drawBox( rect, ui.theme().accent );
	mu_end_window( &ui.mu() );
}

bool ScreenUpdates_Enabled(){
	return g_wait_stack.empty();
}

void ScreenUpdates_process(){
	if ( redrawRequired() ) {
		process_gui();
	}
}


void ScreenUpdates_Disable( const char* message, const char* title ){
	const bool first = g_wait_stack.empty();
	if ( first ) {
		s_qe_every_second_timer.stop();
		process_gui();
	}
	g_wait_title = title;
	g_wait_text = message;
	g_wait_stack.push_back( message );
	shell::globalShell().ui().requestRedraw();
	first ? process_gui() : ScreenUpdates_process();
}

void ScreenUpdates_Enable(){
	ASSERT_MESSAGE( !ScreenUpdates_Enabled(), "screen updates already enabled" );
	g_wait_stack.pop_back();
	shell::globalShell().ui().requestRedraw();
	if ( g_wait_stack.empty() ) {
		s_qe_every_second_timer.start();
	}
	else {
		g_wait_text = g_wait_stack.back().c_str();
		ScreenUpdates_process();
	}
}



void GlobalCamera_UpdateWindow(){
	if ( g_pParentWnd != 0 ) {
		CamWnd_Update( *g_pParentWnd->GetCamWnd() );
	}
}

void XY_UpdateAllWindows(){
	if ( g_pParentWnd != 0 ) {
		g_pParentWnd->forEachXYWnd( []( XYWnd* xywnd ){
			XYWnd_Update( *xywnd );
		} );
	}
}

void UpdateAllWindows(){
	GlobalCamera_UpdateWindow();
	XY_UpdateAllWindows();
}


LatchedInt g_Layout_viewStyle( 0, "Window Layout" );
LatchedBool g_Layout_builtInGroupDialog( false, "Built-In Group Dialog" );



void create_file_menu( MenuBar *menubar ){
	// File menu
	Menu *menu = menubar->addMenu( "&File" );
	menu->tearOff = true;

	create_menu_item_with_mnemonic( menu, "&New Map", "NewMap" );
	menu->addSeparator();

	create_menu_item_with_mnemonic( menu, "&Open...", "OpenMap" );
	create_menu_item_with_mnemonic( menu, "&Import...", "ImportMap" );
	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "&Save", "SaveMap" );
	create_menu_item_with_mnemonic( menu, "Save &as...", "SaveMapAs" );
	create_menu_item_with_mnemonic( menu, "Save s&elected...", "SaveSelected" );
	create_menu_item_with_mnemonic( menu, "Save re&gion...", "SaveRegion" );
	create_menu_item_with_mnemonic( menu, "Save Selected as Pre&fab...", "SaveSelectedAsPrefab" );
	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "&Insert Prefab...", "InsertPrefab" );
	create_menu_item_with_mnemonic( menu, "&Reload Prefabs", "ReloadPrefabs" );
	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "&Pointfile", "TogglePointfile" );
	menu->addSeparator();
	MRU_constructMenu( menu );
	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "E&xit", "Exit" );
}

void create_edit_menu( MenuBar *menubar ){
	// Edit menu
	Menu *menu = menubar->addMenu( "&Edit" );
	menu->tearOff = true;

	create_menu_item_with_mnemonic( menu, "&Undo", "Undo" );
	create_menu_item_with_mnemonic( menu, "&Redo", "Redo" );
	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "&Copy", "Copy" );
	create_menu_item_with_mnemonic( menu, "&Paste", "Paste" );
	create_menu_item_with_mnemonic( menu, "P&aste To Camera", "PasteToCamera" );
	create_menu_item_with_mnemonic( menu, "Move To Camera", "MoveToCamera" );
	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "&Duplicate", "CloneSelection" );
	create_menu_item_with_mnemonic( menu, "Duplicate, make uni&que", "CloneSelectionAndMakeUnique" );
	create_menu_item_with_mnemonic( menu, "D&elete", "DeleteSelection" );
	//create_menu_item_with_mnemonic( menu, "Pa&rent", "ParentSelection" );
	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "C&lear Selection", "UnSelectSelection" );
	create_menu_item_with_mnemonic( menu, "&Invert Selection", "InvertSelection" );
	create_menu_item_with_mnemonic( menu, "Select i&nside", "SelectInside" );
	create_menu_item_with_mnemonic( menu, "Select &touching", "SelectTouching" );

	menu->addSeparator();

	create_menu_item_with_mnemonic( menu, "Select All Of Type", "SelectAllOfType" );
	create_menu_item_with_mnemonic( menu, "Select Textured", "SelectTextured" );
	create_menu_item_with_mnemonic( menu, "&Expand Selection To Primitives", "ExpandSelectionToPrimitives" );
	create_menu_item_with_mnemonic( menu, "&Expand Selection To Entities", "ExpandSelectionToEntities" );
	create_menu_item_with_mnemonic( menu, "&Expand Selection To Layers", "ExpandSelectionToLayers" );
	create_menu_item_with_mnemonic( menu, "Select Connected Entities", "SelectConnectedEntities" );

	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "&Shortcuts...", "Shortcuts" );
	create_menu_item_with_mnemonic( menu, "Pre&ferences...", "Preferences" );
}

void create_view_menu( MenuBar *menubar, MainFrame::EViewStyle style ){
	// View menu
	Menu *menu = menubar->addMenu( "Vie&w" );
	menu->tearOff = true;

	if ( style == MainFrame::eFloating ) {
		create_check_menu_item_with_mnemonic( menu, "Camera View", "ToggleCamera" );
		create_check_menu_item_with_mnemonic( menu, "XY (Top) View", "ToggleView" );
		create_check_menu_item_with_mnemonic( menu, "XZ (Front) View", "ToggleFrontView" );
		create_check_menu_item_with_mnemonic( menu, "YZ (Side) View", "ToggleSideView" );
	}
	if ( style != MainFrame::eRegular && style != MainFrame::eRegularLeft ) {
		create_menu_item_with_mnemonic( menu, "Console", "ToggleConsole" );
	}
	if ( ( style != MainFrame::eRegular && style != MainFrame::eRegularLeft ) || g_Layout_builtInGroupDialog.m_value ) {
		create_menu_item_with_mnemonic( menu, "Texture Browser", "ToggleTextures" );
	}
	create_menu_item_with_mnemonic( menu, "Model Browser", "ToggleModelBrowser" );
	create_menu_item_with_mnemonic( menu, "Prefab Browser", "TogglePrefabBrowser" );
	create_menu_item_with_mnemonic( menu, "Entity Inspector", "ToggleEntityInspector" );
	create_menu_item_with_mnemonic( menu, "Layers Browser", "ToggleLayersBrowser" );
	create_menu_item_with_mnemonic( menu, "Issue Browser", "ToggleIssueBrowser" );
	create_menu_item_with_mnemonic( menu, "&Surface Inspector", "SurfaceInspector" );
	create_menu_item_with_mnemonic( menu, "Entity List", "ToggleEntityList" );

	menu->addSeparator();
	{
		Menu* submenu = menu->addMenu( "Camera" );
		submenu->tearOff = true;

		create_menu_item_with_mnemonic( submenu, "Focus on Selected", "CameraFocusOnSelected" );
		create_menu_item_with_mnemonic( submenu, "&Center", "CenterView" );
		create_menu_item_with_mnemonic( submenu, "&Up Floor", "UpFloor" );
		create_menu_item_with_mnemonic( submenu, "&Down Floor", "DownFloor" );
		submenu->addSeparator();
		create_menu_item_with_mnemonic( submenu, "Far Clip Plane In", "CubicClipZoomIn" );
		create_menu_item_with_mnemonic( submenu, "Far Clip Plane Out", "CubicClipZoomOut" );
		submenu->addSeparator();
		create_menu_item_with_mnemonic( submenu, "Next leak spot", "NextLeakSpot" );
		create_menu_item_with_mnemonic( submenu, "Previous leak spot", "PrevLeakSpot" );
		//cameramodel is not implemented in instances, thus useless
//		submenu->addSeparator();
//		create_menu_item_with_mnemonic( submenu, "Look Through Selected", "LookThroughSelected" );
//		create_menu_item_with_mnemonic( submenu, "Look Through Camera", "LookThroughCamera" );
	}
	menu->addSeparator();
	{
		Menu* submenu = menu->addMenu( "Orthographic" );
		submenu->tearOff = true;

		if ( style == MainFrame::eRegular || style == MainFrame::eRegularLeft || style == MainFrame::eFloating ) {
			create_menu_item_with_mnemonic( submenu, "&Next (XY, XZ, YZ)", "NextView" );
			create_menu_item_with_mnemonic( submenu, "XY (Top)", "ViewTop" );
			create_menu_item_with_mnemonic( submenu, "XZ (Front)", "ViewFront" );
			create_menu_item_with_mnemonic( submenu, "YZ (Side)", "ViewSide" );
			submenu->addSeparator();
		}
		else{
			create_menu_item_with_mnemonic( submenu, "Center on Selected", "NextView" );
		}

		create_menu_item_with_mnemonic( submenu, "Focus on Selected", "XYFocusOnSelected" );
		create_menu_item_with_mnemonic( submenu, "Center on Selected", "CenterXYView" );
		submenu->addSeparator();
		create_menu_item_with_mnemonic( submenu, "&XY 100%", "Zoom100" );
		create_menu_item_with_mnemonic( submenu, "XY Zoom &In", "ZoomIn" );
		create_menu_item_with_mnemonic( submenu, "XY Zoom &Out", "ZoomOut" );
	}

	menu->addSeparator();

	{
		Menu* submenu = menu->addMenu( "Show" );
		submenu->tearOff = true;

		create_check_menu_item_with_mnemonic( submenu, "Show Entity &Angles", "ShowAngles" );
		create_check_menu_item_with_mnemonic( submenu, "Show Entity &Names", "ShowNames" );
		create_check_menu_item_with_mnemonic( submenu, "Show Light Radiuses", "ShowLightRadiuses" );
		create_check_menu_item_with_mnemonic( submenu, "Show Entity Boxes", "ShowBboxes" );
		create_check_menu_item_with_mnemonic( submenu, "Show Entity Connections", "ShowConnections" );

		submenu->addSeparator();

		create_check_menu_item_with_mnemonic( submenu, "Show 2D Size Info", "ShowSize2d" );
		create_check_menu_item_with_mnemonic( submenu, "Show 3D Size Info", "ShowSize3d" );
		create_check_menu_item_with_mnemonic( submenu, "Show Crosshair", "ToggleCrosshairs" );
		create_check_menu_item_with_mnemonic( submenu, "Show Grid", "ToggleGrid" );
		create_check_menu_item_with_mnemonic( submenu, "Show Blocks", "ShowBlocks" );
		create_check_menu_item_with_mnemonic( submenu, "Show C&oordinates", "ShowCoordinates" );
		create_check_menu_item_with_mnemonic( submenu, "Show Window Outline", "ShowWindowOutline" );
		create_check_menu_item_with_mnemonic( submenu, "Show Axes", "ShowAxes" );
		create_check_menu_item_with_mnemonic( submenu, "Show 2D Workzone", "ShowWorkzone2d" );
		create_check_menu_item_with_mnemonic( submenu, "Show 3D Workzone", "ShowWorkzone3d" );
		create_check_menu_item_with_mnemonic( submenu, "Show Renderer Stats", "ShowStats" );
	}

	{
		Menu* submenu = menu->addMenu( "Filter" );
		submenu->tearOff = true;

		Filters_constructMenu( submenu );
	}
	menu->addSeparator();
	{
		create_check_menu_item_with_mnemonic( menu, "Hide Selected", "HideSelected" );
		create_menu_item_with_mnemonic( menu, "Show Hidden", "ShowHidden" );
	}
	menu->addSeparator();
	{
		Menu* submenu = menu->addMenu( "Region" );
		submenu->tearOff = true;

		create_menu_item_with_mnemonic( submenu, "&Off", "RegionOff" );
		create_menu_item_with_mnemonic( submenu, "&Set XY", "RegionSetXY" );
		create_menu_item_with_mnemonic( submenu, "Set &Brush", "RegionSetBrush" );
		create_check_menu_item_with_mnemonic( submenu, "Set Se&lection", "RegionSetSelection" );
	}

	//command_connect_accelerator( "CenterXYView" );
}

void create_selection_menu( MenuBar *menubar ){
	// Selection menu
	Menu *menu = menubar->addMenu( "M&odify" );
	menu->tearOff = true;

	{
		Menu* submenu = menu->addMenu( "Components" );
		submenu->tearOff = true;

		create_check_menu_item_with_mnemonic( submenu, "&Edges", "DragEdges" );
		create_check_menu_item_with_mnemonic( submenu, "&Vertices", "DragVertices" );
		create_check_menu_item_with_mnemonic( submenu, "&Faces", "DragFaces" );
	}

	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "Snap To Grid", "SnapToGrid" );

	menu->addSeparator();

	{
		Menu* submenu = menu->addMenu( "Nudge" );
		submenu->tearOff = true;

		create_menu_item_with_mnemonic( submenu, "Nudge Left", "SelectNudgeLeft" );
		create_menu_item_with_mnemonic( submenu, "Nudge Right", "SelectNudgeRight" );
		create_menu_item_with_mnemonic( submenu, "Nudge Up", "SelectNudgeUp" );
		create_menu_item_with_mnemonic( submenu, "Nudge Down", "SelectNudgeDown" );
		submenu->addSeparator();
		create_menu_item_with_mnemonic( submenu, "Nudge +Z", "MoveSelectionUP" );
		create_menu_item_with_mnemonic( submenu, "Nudge -Z", "MoveSelectionDOWN" );
	}
	{
		Menu* submenu = menu->addMenu( "Rotate" );
		submenu->tearOff = true;

		create_menu_item_with_mnemonic( submenu, "Rotate X", "RotateSelectionX" );
		create_menu_item_with_mnemonic( submenu, "Rotate Y", "RotateSelectionY" );
		create_menu_item_with_mnemonic( submenu, "Rotate Z", "RotateSelectionZ" );
		submenu->addSeparator();
		create_menu_item_with_mnemonic( submenu, "Rotate Clockwise", "RotateSelectionClockwise" );
		create_menu_item_with_mnemonic( submenu, "Rotate Anticlockwise", "RotateSelectionAnticlockwise" );
	}
	{
		Menu* submenu = menu->addMenu( "Flip" );
		submenu->tearOff = true;

		create_menu_item_with_mnemonic( submenu, "Flip &X", "MirrorSelectionX" );
		create_menu_item_with_mnemonic( submenu, "Flip &Y", "MirrorSelectionY" );
		create_menu_item_with_mnemonic( submenu, "Flip &Z", "MirrorSelectionZ" );
		submenu->addSeparator();
		create_menu_item_with_mnemonic( submenu, "Flip Horizontally", "MirrorSelectionHorizontally" );
		create_menu_item_with_mnemonic( submenu, "Flip Vertically", "MirrorSelectionVertically" );
	}
	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "Arbitrary rotation...", "ArbitraryRotation" );
	create_menu_item_with_mnemonic( menu, "Arbitrary scale...", "ArbitraryScale" );
	menu->addSeparator();
	{
		Menu* submenu = menu->addMenu( "Repeat" );
		submenu->tearOff = true;

		create_menu_item_with_mnemonic( submenu, "Repeat Transforms", "RepeatTransforms" );

		using SetTextCB = PointerCaller<Action, void(const char*), +[]( Action *action, const char *text ){ action->text = text; }>;
		const auto addItem = [submenu]<SelectionSystem::EManipulatorMode mode>() -> SetTextCB {
			return SetTextCB( create_menu_item_with_mnemonic( submenu, "", makeCallbackF( +[](){ GlobalSelectionSystem().resetTransforms( mode ); } ) ) );
		};
		SelectionSystem_connectTransformsCallbacks( { addItem.operator()<SelectionSystem::eTranslate>(),
		                                              addItem.operator()<SelectionSystem::eRotate>(),
		                                              addItem.operator()<SelectionSystem::eScale>(),
		                                              addItem.operator()<SelectionSystem::eSkew>() } );
		GlobalSelectionSystem().resetTransforms(); // init texts immediately

		create_menu_item_with_mnemonic( submenu, "Reset Transforms", "ResetTransforms" );
	}
}

void create_bsp_menu( MenuBar *menubar ){
	// BSP menu
	Menu *menu = menubar->addMenu( "&Build" );
	menu->tearOff = true;

	create_menu_item_with_mnemonic( menu, "Customize...", "BuildMenuCustomize" );
	create_menu_item_with_mnemonic( menu, "Run recent build", "Build_runRecentExecutedBuild" );

	menu->addSeparator();

	Build_constructMenu( menu );

	g_bsp_menu = menu;
}

void create_grid_menu( MenuBar *menubar ){
	// Grid menu
	Menu *menu = menubar->addMenu( "&Grid" );
	menu->tearOff = true;

	Grid_constructMenu( menu );
}

void create_misc_menu( MenuBar *menubar ){
	// Misc menu
	Menu *menu = menubar->addMenu( "M&isc" );
	menu->tearOff = true;

#if 0
	create_menu_item_with_mnemonic( menu, "&Benchmark", makeCallbackF( GlobalCamera_Benchmark ) );
#endif
	create_colours_menu( menu );

	create_menu_item_with_mnemonic( menu, "Find Entity/Brush...", "FindBrush" );
	create_menu_item_with_mnemonic( menu, "Map Info...", "MapInfo" );
	create_menu_item_with_mnemonic( menu, "&Refresh models", "RefreshReferences" );
	create_menu_item_with_mnemonic( menu, "Set 2D &Background image...", makeCallbackF( WXY_SetBackgroundImage ) );
	create_menu_item_with_mnemonic( menu, "Fullscreen", "Fullscreen" );
	create_menu_item_with_mnemonic( menu, "Maximize view", "MaximizeView" );
}

void create_entity_menu( MenuBar *menubar ){
	// Entity menu
	Menu *menu = menubar->addMenu( "E&ntity" );
	menu->tearOff = true;

	Entity_constructMenu( menu );
}

void create_brush_menu( MenuBar *menubar ){
	// Brush menu
	Menu *menu = menubar->addMenu( "Brush" );
	menu->tearOff = true;

	Brush_constructMenu( menu );
}

void create_patch_menu( MenuBar *menubar ){
	// Curve menu
	Menu *menu = menubar->addMenu( "&Curve" );
	menu->tearOff = true;

	Patch_constructMenu( menu );
}

void create_help_menu( MenuBar *menubar ){
	// Help menu
	Menu *menu = menubar->addMenu( "&Help" );
	menu->tearOff = true;

//	create_menu_item_with_mnemonic( menu, "Manual", "OpenManual" );

	// this creates all the per-game drop downs for the game pack helps
	// it will take care of hooking the Sys_OpenURL calls etc.
	create_game_help_menu( menu );

	create_menu_item_with_mnemonic( menu, "Bug report", makeCallbackF( OpenBugReportURL ) );
	create_menu_item_with_mnemonic( menu, "Check for NetRadiant update", "CheckForUpdate" ); // FIXME
	create_menu_item_with_mnemonic( menu, "&About", makeCallbackF( DoAbout ) );
}

void create_main_menu( MenuBar *menubar, MainFrame::EViewStyle style ){
	create_file_menu( menubar );
 	create_edit_menu( menubar );
	create_view_menu( menubar, style );
	create_selection_menu( menubar );
	create_bsp_menu( menubar );
	create_grid_menu( menubar );
	create_misc_menu( menubar );
	create_entity_menu( menubar );
	create_brush_menu( menubar );
	if ( !string_equal( g_pGameDescription->getKeyValue( "no_patch" ), "1" ) )
		create_patch_menu( menubar );
	create_plugins_menu( menubar );
	create_help_menu( menubar );
}


void Patch_registerShortcuts(){
	command_connect_accelerator( "InvertCurveTextureX" );
	command_connect_accelerator( "InvertCurveTextureY" );
	command_connect_accelerator( "PatchInsertInsertColumn" );
	command_connect_accelerator( "PatchInsertInsertRow" );
	command_connect_accelerator( "PatchDeleteLastColumn" );
	command_connect_accelerator( "PatchDeleteLastRow" );
	command_connect_accelerator( "NaturalizePatch" );
}

void Manipulators_registerShortcuts(){
	command_connect_accelerator( "MouseRotateOrScale" );
	command_connect_accelerator( "MouseDragOrTransform" );
}

void TexdefNudge_registerShortcuts(){
	command_connect_accelerator( "TexRotateClock" );
	command_connect_accelerator( "TexRotateCounter" );
	command_connect_accelerator( "TexScaleUp" );
	command_connect_accelerator( "TexScaleDown" );
	command_connect_accelerator( "TexScaleLeft" );
	command_connect_accelerator( "TexScaleRight" );
	command_connect_accelerator( "TexShiftUp" );
	command_connect_accelerator( "TexShiftDown" );
	command_connect_accelerator( "TexShiftLeft" );
	command_connect_accelerator( "TexShiftRight" );
}

void SelectNudge_registerShortcuts(){
	command_connect_accelerator( "MoveSelectionDOWN" );
	command_connect_accelerator( "MoveSelectionUP" );
	command_connect_accelerator( "SelectNudgeLeft" );
	command_connect_accelerator( "SelectNudgeRight" );
	command_connect_accelerator( "SelectNudgeUp" );
	command_connect_accelerator( "SelectNudgeDown" );
}

void SnapToGrid_registerShortcuts(){
	command_connect_accelerator( "SnapToGrid" );
}

void SelectByType_registerShortcuts(){
	command_connect_accelerator( "SelectAllOfType" );
}

void SurfaceInspector_registerShortcuts(){
	command_connect_accelerator( "FitTexture" );
	command_connect_accelerator( "FitTextureWidth" );
	command_connect_accelerator( "FitTextureHeight" );
	command_connect_accelerator( "FitTextureWidthOnly" );
	command_connect_accelerator( "FitTextureHeightOnly" );
	command_connect_accelerator( "TextureProjectAxial" );
	command_connect_accelerator( "TextureProjectOrtho" );
	command_connect_accelerator( "TextureProjectCam" );
}

void TexBro_registerShortcuts(){
	toggle_add_accelerator( "SearchFromStart" );
}

void Misc_registerShortcuts(){
	command_connect_accelerator( "Redo2" );
	command_connect_accelerator( "UnSelectSelection2" );
	command_connect_accelerator( "DeleteSelection2" );
	command_connect_accelerator( "DeleteSelection3" );
}


void register_shortcuts(){
//	Patch_registerShortcuts();
	Grid_registerShortcuts();
//	XYWnd_registerShortcuts();
	CamWnd_registerShortcuts();
	Manipulators_registerShortcuts();
	SurfaceInspector_registerShortcuts();
	TexdefNudge_registerShortcuts();
//	SelectNudge_registerShortcuts();
//	SnapToGrid_registerShortcuts();
//	SelectByType_registerShortcuts();
	TexBro_registerShortcuts();
	Misc_registerShortcuts();
	Entity_registerShortcuts();
	Layers_registerShortcuts();
}

void File_constructToolbar( ToolBar* toolbar ){
	toolbar_append_button( toolbar, "Open an existing map", "file_open.png", "OpenMap" );
	toolbar_append_button( toolbar, "Save the active map", "file_save.png", "SaveMap" );
}

void UndoRedo_constructToolbar( ToolBar* toolbar ){
	toolbar_append_button( toolbar, "Undo", "undo.png", "Undo" );
	toolbar_append_button( toolbar, "Redo", "redo.png", "Redo" );
}

void RotateFlip_constructToolbar( ToolBar* toolbar ){
//	toolbar_append_button( toolbar, "x-axis Flip", "brush_flipx.png", "MirrorSelectionX" );
//	toolbar_append_button( toolbar, "x-axis Rotate", "brush_rotatex.png", "RotateSelectionX" );
//	toolbar_append_button( toolbar, "y-axis Flip", "brush_flipy.png", "MirrorSelectionY" );
//	toolbar_append_button( toolbar, "y-axis Rotate", "brush_rotatey.png", "RotateSelectionY" );
//	toolbar_append_button( toolbar, "z-axis Flip", "brush_flipz.png", "MirrorSelectionZ" );
//	toolbar_append_button( toolbar, "z-axis Rotate", "brush_rotatez.png", "RotateSelectionZ" );
	toolbar_append_button( toolbar, "Flip Horizontally", "brush_flip_hor.png", "MirrorSelectionHorizontally" );
	toolbar_append_button( toolbar, "Flip Vertically", "brush_flip_vert.png", "MirrorSelectionVertically" );

	toolbar_append_button( toolbar, "Rotate Anticlockwise", "brush_rotate_anti.png", "RotateSelectionAnticlockwise" );
	toolbar_append_button( toolbar, "Rotate Clockwise", "brush_rotate_clock.png", "RotateSelectionClockwise" );
}

void Select_constructToolbar( ToolBar* toolbar ){
	toolbar_append_button( toolbar, "Select touching", "selection_selecttouching.png", "SelectTouching" );
	toolbar_append_button( toolbar, "Select inside", "selection_selectinside.png", "SelectInside" );
}

void CSG_constructToolbar( ToolBar* toolbar ){
	toolbar_append_button( toolbar, "CSG Subtract", "selection_csgsubtract.png", "CSGSubtract" );
	toolbar_append_button( toolbar, "CSG Wrap Merge", "selection_csgmerge.png", "CSGWrapMerge" );
	toolbar_append_button( toolbar, "Room", "selection_makeroom.png", "CSGroom" );
	toolbar_append_button( toolbar, "CSG Tool", "ellipsis.png", "CSGTool" );
}

void ComponentModes_constructToolbar( ToolBar* toolbar ){
	toolbar_append_toggle_button( toolbar, "Select Vertices", "modify_vertices.png", "DragVertices" );
	toolbar_append_toggle_button( toolbar, "Select Edges", "modify_edges.png", "DragEdges" );
	toolbar_append_toggle_button( toolbar, "Select Faces", "modify_faces.png", "DragFaces" );
}

void XYWnd_constructToolbar( ToolBar* toolbar ){
	toolbar_append_button( toolbar, "Change views", "view_change.png", "NextView" );
}

void Manipulators_constructToolbar( ToolBar* toolbar ){
	toolbar_append_toggle_button( toolbar, "Resize (Q)", "select_mouseresize.png", "MouseDrag" ); // hardcoded shortcut tip of "MouseDragOrTransform"...
	toolbar_append_toggle_button( toolbar, "Clipper", "select_clipper.png", "ToggleClipper" );
	toolbar_append_toggle_button( toolbar, "Translate", "select_mousetranslate.png", "MouseTranslate" );
	toolbar_append_toggle_button( toolbar, "Rotate", "select_mouserotate.png", "MouseRotate" );
	toolbar_append_toggle_button( toolbar, "Scale", "select_mousescale.png", "MouseScale" );
	toolbar_append_toggle_button( toolbar, "Transform (Q)", "select_mousetransform.png", "MouseTransform" ); // hardcoded shortcut tip of "MouseDragOrTransform"...
//	toolbar_append_toggle_button( toolbar, "Build", "select_mouserotate.png", "MouseBuild" );
	toolbar_append_toggle_button( toolbar, "UV Tool", "select_mouseuv.png", "MouseUV" );
}

extern CopiedString g_toolbarHiddenButtons;

void create_main_toolbar( ToolBar *toolbar,  MainFrame::EViewStyle style ){
 	File_constructToolbar( toolbar );
	toolbar_append_separator( toolbar );

	UndoRedo_constructToolbar( toolbar );
	toolbar_append_separator( toolbar );

	RotateFlip_constructToolbar( toolbar );
	toolbar_append_separator( toolbar );

	Select_constructToolbar( toolbar );
	toolbar_append_separator( toolbar );

	CSG_constructToolbar( toolbar );
	toolbar_append_separator( toolbar );

	ComponentModes_constructToolbar( toolbar );
	toolbar_append_separator( toolbar );

	if ( style != MainFrame::eSplit ) {
		XYWnd_constructToolbar( toolbar );
		toolbar_append_separator( toolbar );
	}

	CamWnd_constructToolbar( toolbar );
	toolbar_append_separator( toolbar );

	Manipulators_constructToolbar( toolbar );
	toolbar_append_separator( toolbar );

	if ( !string_equal( g_pGameDescription->getKeyValue( "no_patch" ), "1" ) ) {
		Patch_constructToolbar( toolbar );
		toolbar_append_separator( toolbar );
	}

	toolbar_append_toggle_button( toolbar, "Texture Lock", "texture_lock.png", "TogTexLock" );
	toolbar_append_toggle_button( toolbar, "Texture Vertex Lock", "texture_vertexlock.png", "TogTexVertexLock" );
	toolbar_append_separator( toolbar );

	toolbar_append_button( toolbar, "Entities", "entities.png", "ToggleEntityInspector" );
	// disable the console and texture button in the regular layouts
	if ( style != MainFrame::eRegular && style != MainFrame::eRegularLeft ) {
		toolbar_append_button( toolbar, "Console", "console.png", "ToggleConsole" );
	}
	if ( ( style != MainFrame::eRegular && style != MainFrame::eRegularLeft ) || g_Layout_builtInGroupDialog.m_value ) {
		toolbar_append_button( toolbar, "Texture Browser", "texture_browser.png", "ToggleTextures" );
	}

	// TODO: call light inspector
	//QAction* g_view_lightinspector_button = toolbar_append_button( toolbar, "Light Inspector", "lightinspector.png", "ToggleLightInspector" );

	toolbar_append_separator( toolbar );
	toolbar_append_button( toolbar, "Refresh Models", "refresh_models.png", "RefreshReferences" );
}


SignalHandlerId XYWindowDestroyed_connect( const SignalHandler& handler ){
	return g_pParentWnd->GetXYWnd()->onDestroyed.connectFirst( handler );
}

void XYWindowDestroyed_disconnect( SignalHandlerId id ){
	g_pParentWnd->GetXYWnd()->onDestroyed.disconnect( id );
}

MouseEventHandlerId XYWindowMouseDown_connect( const MouseEventHandler& handler ){
	return g_pParentWnd->GetXYWnd()->onMouseDown.connectFirst( handler );
}

void XYWindowMouseDown_disconnect( MouseEventHandlerId id ){
	g_pParentWnd->GetXYWnd()->onMouseDown.disconnect( id );
}

// =============================================================================
// MainFrame class

MainFrame* g_pParentWnd = 0;

MainFrame::MainFrame(){
	Create();
}

MainFrame::~MainFrame(){
	Shutdown();
}

void MainFrame::SetActiveXY( XYWnd* p ){
	if ( m_pActiveXY ) {
		m_pActiveXY->SetActive( false );
	}

	m_pActiveXY = p;

	if ( m_pActiveXY ) {
		m_pActiveXY->SetActive( true );
	}
}

void MainFrame_toggleFullscreen(){
	shell::globalShell().toggleFullscreen();
}

// parts of the size, which the first of two areas gets
static float g_hSplit = .4f, g_vSplit = .95f, g_vSplit2 = .625f, g_groupSplit = .75f;
static bool g_maximized; // only the area that had the mouse is shown
static ui::Id g_maximizedView;

void Maximize_View(){
	g_maximized = !g_maximized;
	g_maximizedView = 0; // chosen while building
	shell::globalShell().ui().requestRedraw();
}


void user_shortcuts_init(){
	const auto path = StringStream( SettingsPath_get(), g_pGameDescription->mGameFile, '/' );
	LoadCommandMap( path );
	SaveCommandMap( path );
}

void user_shortcuts_save(){
	const auto path = StringStream( SettingsPath_get(), g_pGameDescription->mGameFile, '/' );
	SaveCommandMap( path );
}


namespace
{
/// \brief A part of the main area.
struct ViewPart
{
	const char* name;
	std::function<void( const ui::Rect& )> build;
};

FloatingWindow g_floatingCamera( "!floatingCamera", { 50, 100, 400, 300 } );
FloatingWindow g_floatingXY( "!floatingXY", { 500, 100, 400, 300 } );
FloatingWindow g_floatingXZ( "!floatingXZ", { 500, 450, 400, 300 } );
FloatingWindow g_floatingYZ( "!floatingYZ", { 50, 450, 400, 300 } );
}

struct ViewArea
{
	ui::Rect rect;
};

void MainFrame::Create(){
	/* GlobalCommands_insert plugins commands */
	GetPlugInMgr().Init();
	/* then load shortcuts cfg */
	user_shortcuts_init();

	register_shortcuts();

	m_nCurrentStyle = (EViewStyle)g_Layout_viewStyle.m_value;

	m_menuBar = std::make_unique<MenuBar>();
	create_main_menu( m_menuBar.get(), CurrentStyle() );
	DetachedMenus_construct();

	m_toolbar = std::make_unique<ToolBar>( "Main Toolbar" );
	create_main_toolbar( m_toolbar.get(), CurrentStyle() );
	m_filterToolbar = std::make_unique<ToolBar>( "Filter Toolbar" );
	create_filter_toolbar( m_filterToolbar.get() );
	m_pluginToolbar = std::make_unique<ToolBar>( "Plugin Toolbar" );
	create_plugin_toolbar( m_pluginToolbar.get() );
	m_toolbarMenu = std::make_unique<Menu>();
	toolbar_construct_control_menu( m_toolbarMenu.get() );

	m_console = Console_constructWindow();
	m_textures = TextureBrowser_constructWindow();

	g_page_entity = GroupDialog_addPage( "Entities", EntityInspector_constructWindow(), RawStringExportCaller( "Entities" ) );
	if ( FloatingGroupDialog() ) {
		g_page_console = GroupDialog_addPage( "Console", m_console, RawStringExportCaller( "Console" ) );
	}
	if ( FloatingGroupDialog() ) {
		g_page_textures = GroupDialog_addPage( "Textures", m_textures, TextureBrowserExportTitleCaller() );
	}
	g_page_models = GroupDialog_addPage( "Models", ModelBrowser_constructWindow(), RawStringExportCaller( "Models" ) );
	g_page_prefabs = GroupDialog_addPage( "Prefabs", PrefabBrowser_constructWindow(), RawStringExportCaller( "Prefabs" ) );
	g_page_layers = GroupDialog_addPage( "Layers", LayersBrowser_constructWindow(), RawStringExportCaller( "Layers" ) );
	g_page_issues = GroupDialog_addPage( "Issues", IssueBrowser_constructWindow(), RawStringExportCaller( "Issues" ) );
	if ( !FloatingGroupDialog() && g_Layout_builtInGroupDialog.m_value ) {
		g_page_textures = GroupDialog_addPage( "Textures", m_textures, TextureBrowserExportTitleCaller() );
	}

	m_pCamWnd = NewCamWnd();
	GlobalCamera_setCamWnd( *m_pCamWnd );
	m_pXYWnd = new XYWnd();
	m_pXYWnd->SetViewType( XY );
	if ( FloatingGroupDialog() ) {
		m_pXZWnd = new XYWnd();
		m_pXZWnd->SetViewType( XZ );
		m_pYZWnd = new XYWnd();
		m_pYZWnd->SetViewType( YZ );
	}
	if ( CurrentStyle() == eFloating || g_Layout_builtInGroupDialog.m_value ) {
		GroupDialog_show();
	}

	SetActiveXY( m_pXYWnd );

	AddGridChangeCallback( SetGridStatusCaller( *this ) );
	AddGridChangeCallback( FreeCaller<void(), XY_UpdateAllWindows>() );

	s_qe_every_second_timer.start();

	toolbar_importState( g_toolbarHiddenButtons.c_str() );

	shell::Shell& shell = shell::globalShell();
	shell.onClose = []{
		shell::globalShell().ui().post( Exit ); // asks for unsaved changes, and quits
		return false;
	};
	shell.onRender = ViewWidget::renderAll;
	shell.onFocusLost = []{
		GlobalPressedKeys_releaseAll();
		GlobalWindowObservers_updateModifiers( Modifiers() );
		ViewWidget::focusLost();
	};
	shell.onWindowFocus = FloatingWindow::focusChanged;
	shell.ui().openLink = []( const std::string& address ){ OpenURL( address.c_str() ); };
	shell.ui().onKey = []( ui::Key key, bool down ){
		// the state of modifiers follows from the key itself for modifier keys
		const auto modifier = []( uint16_t code ){
			return code == ui::KeyShift ? ui::ModShift : code == ui::KeyControl ? ui::ModCtrl : code == ui::KeyAlt ? ui::ModAlt : 0;
		};
		if ( const int changed = modifier( key.code ) ) {
			const uint8_t mods = down ? key.mods | changed : key.mods & ~changed;
			shell::globalShell().ui().post( [mods]{
				GlobalWindowObservers_updateModifiers( Modifiers( uint8_t( ( mods & ui::ModShift ? Modifiers::Shift : 0 )
				                                                         | ( mods & ui::ModCtrl ? Modifiers::Control : 0 )
				                                                         | ( mods & ui::ModAlt ? Modifiers::Alt : 0 ) ) ) );
			} );
			return true;
		}
		shell::globalShell().ui().post( [key, down]{
			if ( !GlobalPressedKeys_key( key, down ) && down && !shell::globalShell().mouseDown() ) { // no shortcuts while mouse buttons are pressed
				if ( GlobalShortcuts_activate( key ) || g_pParentWnd == nullptr ) {
					return;
				}
				if ( key.mods == ui::ModAlt ) {
					g_pParentWnd->openMenu( key.code );
				}
#if defined( __APPLE__ )
				else if ( key == ui::Key{ ',', ui::ModCtrl } ) { // usual there
					PreferencesDialog_showDialog();
				}
#endif
			}
		} );
		return true;
	};
	shell.setBuild( [this]{ Build( shell::globalShell().ui() ); } );

	//GlobalShortcuts_reportUnregistered();
}

void MainFrame::Shutdown(){
	shell::Shell& shell = shell::globalShell();
	shell.setBuild( {} );
	shell.onRender = {};
	shell.onClose = {};
	shell.onFocusLost = {};
	shell.onWindowFocus = {};
	shell.ui().onKey = {};

	s_qe_every_second_timer.stop();

	GroupDialog_removePages();

	delete std::exchange( m_pXYWnd, nullptr );
	delete std::exchange( m_pYZWnd, nullptr );
	delete std::exchange( m_pXZWnd, nullptr );

	ModelBrowser_destroyWindow();
	PrefabBrowser_destroyWindow();
	LayersBrowser_destroyWindow();
	IssueBrowser_destroyWindow();
	TextureBrowser_destroyWindow();

	DeleteCamWnd( m_pCamWnd );
	m_pCamWnd = 0;

	user_shortcuts_save();
}

void MainFrame::BuildViews( ui::Ui& ui, const ViewArea& area ){
	const auto camera = [&]( const ui::Rect& rect ){ CamWnd_getWidget( *m_pCamWnd ).build( ui, rect ); };
	const auto view = [&]( XYWnd* xywnd ){
		return [&ui, xywnd]( const ui::Rect& rect ){ xywnd->GetWidget().build( ui, rect ); };
	};
	const auto panel = [&]( Panel* panel, const char* name ){
		return [&ui, panel, name]( const ui::Rect& rect ){
			mu_push_id( &ui.mu(), name, int( strlen( name ) ) );
			panel->build( ui, rect );
			mu_pop_id( &ui.mu() );
		};
	};

	if ( CurrentStyle() == eFloating ) {
		const auto floating = [&]( FloatingWindow& window, ToggleShown& shown, const char* title, const std::function<void( const ui::Rect& )>& build ){
			if ( shown.active() && !window.build( ui, title, build ) ) {
				shown.set( false );
			}
		};
		floating( g_floatingCamera, g_camera_shown, "Camera", camera );
		floating( g_floatingXY, g_xy_top_shown, ViewType_getTitle( m_pXYWnd->GetViewType() ), view( m_pXYWnd ) );
		floating( g_floatingXZ, g_xz_front_shown, ViewType_getTitle( m_pXZWnd->GetViewType() ), view( m_pXZWnd ) );
		floating( g_floatingYZ, g_yz_side_shown, ViewType_getTitle( m_pYZWnd->GetViewType() ), view( m_pYZWnd ) );
		return;
	}

	ui::Rect rect = area.rect;
	const bool group = g_Layout_builtInGroupDialog.m_value;
	std::vector<ViewPart> left, right;
	if ( CurrentStyle() == eSplit ) {
		left = { { "camera", camera }, { "yz", view( m_pYZWnd ) } };
		right = { { "xy", view( m_pXYWnd ) }, { "xz", view( m_pXZWnd ) } };
	}
	else{
		left = { { "xy", view( m_pXYWnd ) }, { "console", panel( m_console, "console" ) } };
		right = { { "camera", camera } };
		if ( !group ) {
			right.push_back( { "textures", panel( m_textures, "textures" ) } );
		}
	}
	// the ratios belong to the columns, so mirror the layout only when placing them
	const bool mirrored = CurrentStyle() == eRegularLeft;

	if ( group && !g_maximized && GroupDialog_isShown() ) {
		const ui::Split split = ui::splitter( ui, "!group", rect, true, g_groupSplit );
		GroupDialog_build( ui, split.second );
		rect = split.first;
	}

	static float s_crossRatios[3] = { .5f, .5f, .5f }; // the layout with 4 views always starts with equal sizes
	float* const regularRatios[3] = { &g_hSplit, &g_vSplit, &g_vSplit2 };
	const auto ratio = [&]( int index ) -> float& {
		return CurrentStyle() == eSplit ? s_crossRatios[index] : *regularRatios[index];
	};
	float hSplit = mirrored ? 1 - ratio( 0 ) : ratio( 0 );
	const ui::Split columns = g_maximized ? ui::Split{ rect, rect } : ui::splitter( ui, "!columns", rect, true, hSplit );
	if ( !g_maximized ) {
		ratio( 0 ) = mirrored ? 1 - hSplit : hSplit;
	}
	const auto column = [&]( const std::vector<ViewPart>& parts, const ui::Rect& place, const char* name, float& size ){
		if ( parts.size() == 1 ) {
			parts[0].build( place );
			return;
		}
		const ui::Split split = ui::splitter( ui, name, place, false, size );
		parts[0].build( split.first );
		parts[1].build( split.second );
	};
	if ( g_maximized ) {
		if ( g_maximizedView == 0 ) { // the part below the mouse, by its place in the normal layout
			const bool inFirst = ui.mouseX() < rect.x + rect.w * hSplit;
			const bool inLeft = inFirst != mirrored;
			const bool upper = ui.mouseY() < rect.y + rect.h * ( inLeft ? ratio( 1 ) : ratio( 2 ) );
			g_maximizedView = 1 + ( inLeft ? 0 : 2 ) + ( upper ? 0 : 1 );
		}
		const std::vector<ViewPart>& parts = g_maximizedView <= 2 ? left : right;
		parts[std::min<size_t>( ( g_maximizedView - 1 ) % 2, parts.size() - 1 )].build( rect );
		return;
	}
	column( left, mirrored ? columns.second : columns.first, "!left", ratio( 1 ) );
	column( right, mirrored ? columns.first : columns.second, "!right", ratio( 2 ) );
}

void MainFrame::BuildStatusBar( ui::Ui& ui, const ViewArea& area ){
	ui::Rect bar = area.rect;
	ui.drawRect( bar, ui.theme().panel );
	const int pad = ui.px( 6 );
	const ui::Color colour = ui.theme().text;

	const char* grid = m_status[c_status_grid].c_str();
	const ui::Rect gridRect = ui::cutRight( bar, ui.font().width( grid ) + pad * 2 );
	ui.drawText( gridRect, grid, colour );
	if ( ui::contains( gridRect, ui.mouseX(), ui.mouseY() ) ) {
		ui.tooltip( "G: Grid size\nF: map Format\nC: camera Clip distance\nL: texture Lock" );
	}

	// text, position and texture share what the counters leave
	const int counter = ui.px( 20 ) + ui.font().width( "99999" ) + pad;
	const int third = std::max( 0, ( bar.w - counter * 3 ) / 3 );
	ui.drawText( ui::cutLeft( bar, third ), m_status[c_status_command].c_str(), colour );
	ui.drawText( ui::cutLeft( bar, third ), m_status[c_status_position].c_str(), colour );
	const char* icons[3] = { "status_brush.png", "status_patch.png", "status_entity.png" };
	for ( int i = 0; i < 3; ++i )
	{
		ui::Rect rect = ui::cutLeft( bar, counter );
		ui.drawIcon( ui::cutLeft( rect, ui.px( 20 ) ), icons[i], ui.px( 16 ) );
		ui.drawText( rect, m_status[c_status_brushcount + i].c_str(), colour );
	}
	ui.drawText( bar, m_status[c_status_texture].c_str(), colour );
}

void MainFrame::Build( ui::Ui& ui ){
	ui::Rect area = ui.screen();
	bool toolbarMenu = MenuBar_build( ui, *m_menuBar, ui::cutTop( area, ui.rowHeight() ) ); // the way back if all toolbars are hidden
	BuildStatusBar( ui, { ui::cutBottom( area, ui.rowHeight() ) } );
	toolbarMenu |= ToolBars_build( ui, area );
	BuildViews( ui, { area } );
	if ( !g_Layout_builtInGroupDialog.m_value || CurrentStyle() == eFloating ) {
		GroupDialog_buildFloating( ui );
	}
	ToolWindow::buildAll( ui );
	toolbarMenu |= ToolBars_buildFloating( ui );
	if ( toolbarMenu ) {
		ui.post( [this]{ Menu_popup( *m_toolbarMenu ); } );
	}
	Menu_buildPopup( ui );
	WaitDialog_build( ui );
}

void MainFrame::openMenu( uint16_t key ){
	MenuBar_open( *m_menuBar, key );
}

void MainFrame::SetStatusText( int status_n, const char* status ){
	m_status[status_n] = status;
	shell::globalShell().ui().requestRedraw();
}

void Sys_Status( const char* status ){
	if ( g_pParentWnd )
		g_pParentWnd->SetStatusText( c_status_command, status );
}

void brushCountChanged( const Selectable& selectable ){
	QE_brushCountChanged();
}

//int getRotateIncrement(){
//	return static_cast<int>( g_si_globals.rotate );
//}

int getFarClipDistance(){
	return g_camwindow_globals.m_nCubicScale;
}

float ( *GridStatus_getGridSize )() = GetGridSize;
//int ( *GridStatus_getRotateIncrement )() = getRotateIncrement;
int ( *GridStatus_getFarClipDistance )() = getFarClipDistance;
bool ( *GridStatus_getTextureLockEnabled )();
const char* ( *GridStatus_getTexdefTypeIdLabel )();

void MainFrame::SetGridStatus(){
	StringOutputStream status( 64 );
	const char* lock = ( GridStatus_getTextureLockEnabled() ) ? "ON   " : "OFF  ";
	status << ( GetSnapGridSize() > 0 ? "G:" : "g:" ) << GridStatus_getGridSize()
	       << "  F:" << GridStatus_getTexdefTypeIdLabel()
	       << "  C:" << GridStatus_getFarClipDistance()
	       << "  L:" << lock;
	SetStatusText( c_status_grid, status );
}

void GridStatus_changed(){
	if ( g_pParentWnd != 0 ) {
		g_pParentWnd->SetGridStatus();
	}
}

void GlobalDraw_created(){
	ShaderCache_extensionsInitialised();

	GlobalShaderCache().realise();
	Textures_Realise();
}

void GlobalDraw_destroyed(){
	Textures_Unrealise();
	GlobalShaderCache().unrealise();
}


void Layout_constructPreferences( PreferencesPage& page ){
	{
		const char* layouts[] = { "window1.png", "window2.png", "window3.png", "window4.png" };
		page.appendRadioIcons(
		    "Window Layout",
		    StringArrayRange( layouts ),
		    LatchedImportCaller( g_Layout_viewStyle ),
		    IntExportCaller( g_Layout_viewStyle.m_latched )
		);
	}
	page.appendCheckBox( "", "Detachable Menus", g_menuTearOff.enabled );
	page.appendCheckBox(
	    "", "Built-In Group Dialog",
	    LatchedImportCaller( g_Layout_builtInGroupDialog ),
	    BoolExportCaller( g_Layout_builtInGroupDialog.m_latched )
	);
}

void Layout_constructPage( PreferenceGroup& group ){
	PreferencesPage page( group.createPage( "Layout", "Layout Preferences" ) );
	Layout_constructPreferences( page );
}

void Layout_registerPreferencesPage(){
	PreferencesDialog_addInterfacePage( makeCallbackF( Layout_constructPage ) );
}


void FocusAllViews(){
	XY_Centralize(); //using centralizing here, not focusing function
	GlobalCamera_FocusOnSelected();
}

#include "preferencesystem.h"
#include "stringio.h"

static void MainWindow_importString( const char* string ){
	shell::Shell::Placement place;
	int maximized, fullscreen;
	if ( sscanf( string, "%d %d %d %d %d %d", &place.x, &place.y, &place.width, &place.height, &maximized, &fullscreen ) == 6 ) {
		place.maximized = maximized;
		place.fullscreen = fullscreen;
		shell::globalShell().setPlacement( place );
	}
}
static void MainWindow_exportString( const StringImportCallback& importer ){
	const shell::Shell::Placement& place = shell::globalShell().placement();
	char text[100];
	snprintf( text, sizeof( text ), "%d %d %d %d %d %d", place.x, place.y, place.width, place.height, place.maximized, place.fullscreen );
	importer( text );
}

void MainFrame_Construct(){
	GlobalCommands_insert( "OpenManual", makeCallbackF( OpenHelpURL ), Accelerator( "F1" ) );

	GlobalCommands_insert( "RefreshReferences", makeCallbackF( RefreshReferences ) );
	GlobalCommands_insert( "CheckForUpdate", makeCallbackF( OpenUpdateURL ) );
	GlobalCommands_insert( "Exit", makeCallbackF( Exit ) );

	GlobalCommands_insert( "Shortcuts", makeCallbackF( DoCommandListDlg ), Accelerator( "Ctrl+Shift+P" ) );
	GlobalCommands_insert( "Preferences", makeCallbackF( PreferencesDialog_showDialog ), Accelerator( "P" ) );

	GlobalCommands_insert( "ToggleConsole", makeCallbackF( Console_ToggleShow ), Accelerator( "O" ) );
	GlobalCommands_insert( "ToggleEntityInspector", makeCallbackF( EntityInspector_ToggleShow ), Accelerator( "N" ) );
	GlobalCommands_insert( "ToggleModelBrowser", makeCallbackF( ModelBrowser_ToggleShow ), Accelerator( "/" ) );
	GlobalCommands_insert( "TogglePrefabBrowser", makeCallbackF( PrefabBrowser_ToggleShow ) );
	GlobalCommands_insert( "ToggleLayersBrowser", makeCallbackF( LayersBrowser_ToggleShow ), Accelerator( "L" ) );
	GlobalCommands_insert( "ToggleIssueBrowser", makeCallbackF( IssueBrowser_ToggleShow ) );
	GlobalCommands_insert( "ToggleEntityList", makeCallbackF( EntityList_toggleShown ), Accelerator( "Shift+L" ) );

	Select_registerCommands();
	Layers_registerCommands();

	Tools_registerCommands();

	GlobalCommands_insert( "BuildMenuCustomize", makeCallbackF( DoBuildMenu ) );
	GlobalCommands_insert( "Build_runRecentExecutedBuild", makeCallbackF( Build_runRecentExecutedBuild ), Accelerator( "F5" ) );

	Colors_registerCommands();

	GlobalCommands_insert( "Fullscreen", makeCallbackF( MainFrame_toggleFullscreen ), Accelerator( "F11" ) );
	GlobalCommands_insert( "MaximizeView", makeCallbackF( Maximize_View ), Accelerator( "F12" ) );

	CSG_registerCommands();

	Grid_registerCommands();

	Patch_registerCommands();
	XYShow_registerCommands();

	FloatingWindow::registerPreferences();
	ToolBars_registerPreferences();
	DetachedMenus_registerPreferences();
	shell::globalShell().setPlacement( { .maximized = true } ); // at the first start
	GlobalPreferenceSystem().registerPreference( "MainWindow", makeCallbackF( MainWindow_importString ), makeCallbackF( MainWindow_exportString ) );
	for ( const auto& [ name, ratio ] : { std::pair( "SplitColumns", &g_hSplit ), std::pair( "SplitLeft", &g_vSplit ), std::pair( "SplitRight", &g_vSplit2 ), std::pair( "SplitGroupDialog", &g_groupSplit ) } )
		GlobalPreferenceSystem().registerPreference( name, FloatImportStringCaller( *ratio ), FloatExportStringCaller( *ratio ) );
	GlobalPreferenceSystem().registerPreference( "QE4StyleWindows", makeIntStringImportCallback( LatchedAssignCaller( g_Layout_viewStyle ) ), IntExportStringCaller( g_Layout_viewStyle.m_latched ) );
	GlobalPreferenceSystem().registerPreference( "BuiltInGroupDialog", makeBoolStringImportCallback( LatchedAssignCaller( g_Layout_builtInGroupDialog ) ), BoolExportStringCaller( g_Layout_builtInGroupDialog.m_latched ) );
	GlobalPreferenceSystem().registerPreference( "ToolbarHiddenButtons", CopiedStringImportStringCaller( g_toolbarHiddenButtons ), CopiedStringExportStringCaller( g_toolbarHiddenButtons ) );

	for( size_t i = 0; i < g_strExtraResourcePaths.size(); ++i )
		GlobalPreferenceSystem().registerPreference( StringStream<32>( "ExtraResourcePath", i ),
			CopiedStringImportStringCaller( g_strExtraResourcePaths[i] ), CopiedStringExportStringCaller( g_strExtraResourcePaths[i] ) );

	GlobalPreferenceSystem().registerPreference( "EnginePath", CopiedStringImportStringCaller( g_strEnginePath ), CopiedStringExportStringCaller( g_strEnginePath ) );
	GlobalPreferenceSystem().registerPreference( "InstalledDevFilesPath", CopiedStringImportStringCaller( g_installedDevFilesPath ), CopiedStringExportStringCaller( g_installedDevFilesPath ) );
	if ( g_strEnginePath.empty() )
	{
		g_strEnginePath_was_empty_1st_start = true;
		const char* ENGINEPATH_ATTRIBUTE =
#if defined( WIN32 )
		    "enginepath_win32"
#elif defined( __APPLE__ )
		    "enginepath_macos"
#elif defined( __linux__ ) || defined ( __FreeBSD__ )
		    "enginepath_linux"
#else
#error "unknown platform"
#endif
		    ;
		g_strEnginePath = StringStream( DirectoryCleaned( g_pGameDescription->getRequiredKeyValue( ENGINEPATH_ATTRIBUTE ) ) );
	}


	Layout_registerPreferencesPage();
	Paths_registerPreferencesPage();

	g_brushCount.setCountChangedCallback( makeCallbackF( QE_brushCountChanged ) );
	g_patchCount.setCountChangedCallback( makeCallbackF( QE_brushCountChanged ) );
	g_entityCount.setCountChangedCallback( makeCallbackF( QE_brushCountChanged ) );
	GlobalEntityCreator().setCounter( &g_entityCount );
	GlobalSelectionSystem().addSelectionChangeCallback( FreeCaller<void(const Selectable&), brushCountChanged>() );

	GlobalEntityClassManager().attach( g_WorldspawnColourEntityClassObserver );
}

void MainFrame_Destroy(){
	GlobalEntityClassManager().detach( g_WorldspawnColourEntityClassObserver );

	GlobalEntityCreator().setCounter( 0 );
	g_entityCount.setCountChangedCallback( Callback<void()>() );
	g_patchCount.setCountChangedCallback( Callback<void()>() );
	g_brushCount.setCountChangedCallback( Callback<void()>() );
}

