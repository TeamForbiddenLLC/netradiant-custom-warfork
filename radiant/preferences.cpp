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
// User preferences
//
// Leonardo Zide (leo@lokigames.com)
//

#include "preferences.h"
#include "gtkmisc.h"
#include "environment.h"

#include "debugging/debugging.h"

#include "generic/callback.h"
#include "string/string.h"
#include "stream/stringstream.h"
#include "os/file.h"
#include "os/path.h"
#include "os/dir.h"
#include "gtkutil/messagebox.h"
#include "commandlib.h"

#include "error.h"
#include "xywindow.h"
#include "mainframe.h"
#include "camwindow.h"
#include "gtkdlgs.h"
#include "theme.h"
#include "shell/shell.h"



void Global_constructPreferences( PreferencesPage& page ){
}

void Interface_constructPreferences( PreferencesPage& page ){
	page.appendPathEntry( "Shader Editor Command", g_TextEditor_editorCommand, false );
	DialogItem* fontSize = page.appendSpinner( "Input widgets font size", g_GuiFontOffset, 0, 8 );
	fontSize->tooltip = "Point-size offset from the theme/default font. 0 keeps the theme size.";
	fontSize->suffix = "pt";
	page.appendSpinner( "Context menu hold delay", g_camwindow_globals.m_contextMenuHoldDelayMs, 25, 1000 );
}

/*!
   =========================================================
   Games selection dialog
   =========================================================
 */

inline const char* xmlAttr_getName( xmlAttrPtr attr ){
	return reinterpret_cast<const char*>( attr->name );
}

inline const char* xmlAttr_getValue( xmlAttrPtr attr ){
	return reinterpret_cast<const char*>( attr->children->content );
}

CGameDescription::CGameDescription( xmlDocPtr pDoc, const CopiedString& gameFile ){
	// read the user-friendly game name
	xmlNodePtr pNode = pDoc->children;

	while ( pNode != 0 && strcmp( (const char*)pNode->name, "game" ) )
	{
		pNode = pNode->next;
	}
	if ( !pNode ) {
		Error( "Didn't find 'game' node in the game description file '%s'\n", pDoc->URL );
	}

	for ( xmlAttrPtr attr = pNode->properties; attr != 0; attr = attr->next )
	{
		m_gameDescription.insert( GameDescription::value_type( xmlAttr_getName( attr ), xmlAttr_getValue( attr ) ) );
	}

	mGameToolsPath = StringStream( AppPath_get(), "gamepacks/", gameFile, '/' );

	ASSERT_MESSAGE( file_exists( mGameToolsPath.c_str() ), "game directory not found: " << Quoted( mGameToolsPath ) );

	mGameFile = gameFile;

	{
		GameDescription::iterator i = m_gameDescription.find( "type" );
		if ( i == m_gameDescription.end() ) {
			globalWarningStream() << "Warning, 'type' attribute not found in " << SingleQuoted( reinterpret_cast<const char*>( pDoc->URL ) ) << '\n';
			// default
			mGameType = "q3";
		}
		else
		{
			mGameType = ( *i ).second.c_str();
		}
	}
}

void CGameDescription::Dump(){
	globalOutputStream() << "game description file: " << Quoted( mGameFile ) << '\n';
	for ( const auto& [ key, value ] : m_gameDescription )
	{
		globalOutputStream() << key << " = " << Quoted( value ) << '\n';
	}
}

CGameDescription *g_pGameDescription;


#include "stream/textfilestream.h"
#include "xml/xmlparser.h"
#include "xml/xmlwriter.h"

#include "preferencedictionary.h"
#include "stringio.h"

constexpr const char* PREFERENCES_VERSION = "1.0";

bool Preferences_Load( PreferenceDictionary& preferences, const char* filename, const char *cmdline_prefix ){
	bool ret = false;
	TextFileInputStream file( filename );
	if ( !file.failed() ) {
		XMLStreamParser parser( file );
		XMLPreferenceDictionaryImporter importer( preferences, PREFERENCES_VERSION );
		parser.exportXML( importer );
		ret = true;
	}
	// set config settings from the command line, e.g.   -global-gamefile q4.game   -q4.game-CamHeight 944
	const size_t len = strlen( cmdline_prefix );
	for ( int i = 1; i < g_argc - 1; ++i )
	{
		if ( g_argv[i][0] == '-' ) {
			if ( strncmp( g_argv[i] + 1, cmdline_prefix, len ) == 0 ) {
				if ( g_argv[i][len + 1] == '-' ) {
					preferences.importPref( g_argv[i] + len + 2, g_argv[i + 1] );
				}
			}
			++i;
		}
	}

	return ret;
}

bool Preferences_Save( PreferenceDictionary& preferences, const char* filename ){
	TextFileOutputStream file( filename );
	if ( !file.failed() ) {
		XMLStreamWriter writer( file );
		XMLPreferenceDictionaryExporter exporter( preferences, PREFERENCES_VERSION );
		exporter.exportXML( writer );
		return true;
	}
	return false;
}

bool Preferences_Save_Safe( PreferenceDictionary& preferences, const char* filename ){
	const auto tmpName = StringStream( filename, "TMP" );
	return Preferences_Save( preferences, tmpName ) && file_move( tmpName, filename );
}


void RegisterGlobalPreferences( PreferenceSystem& preferences ){
	preferences.registerPreference( "gamefile", makeCopiedStringStringImportCallback( LatchedAssignCaller( g_GamesDialog.m_sGameFile ) ), CopiedStringExportStringCaller( g_GamesDialog.m_sGameFile.m_latched ) );
	preferences.registerPreference( "gamePrompt", BoolImportStringCaller( g_GamesDialog.m_bGamePrompt ), BoolExportStringCaller( g_GamesDialog.m_bGamePrompt ) );
	theme_registerGlobalPreference( preferences );
}


PreferenceDictionary g_global_preferences;

void GlobalPreferences_Init(){
	RegisterGlobalPreferences( g_global_preferences );
}

constexpr const char* PREFS_GLOBAL_FILENAME = "global.pref";

void CGameDialog::LoadPrefs(){
	// load global .pref file
	const auto strGlobalPref = StringStream( g_Preferences.m_global_rc_path, PREFS_GLOBAL_FILENAME );

	globalOutputStream() << "loading global preferences from " << Quoted( strGlobalPref ) << '\n';

	if ( !Preferences_Load( g_global_preferences, strGlobalPref, "global" ) ) {
		globalOutputStream() << "failed to load global preferences from " << strGlobalPref << '\n';
	}
}

void CGameDialog::SavePrefs(){
	const auto strGlobalPref = StringStream( g_Preferences.m_global_rc_path, PREFS_GLOBAL_FILENAME );

	globalOutputStream() << "saving global preferences to " << strGlobalPref << '\n';

	if ( !Preferences_Save_Safe( g_global_preferences, strGlobalPref ) ) {
		globalOutputStream() << "failed to save global preferences to " << strGlobalPref << '\n';
	}
}

void CGameDialog::DoGameDialog(){
	// show the UI
	DoModal();

	// we save the prefs file
	SavePrefs();
}

CGameDescription* CGameDialog::GameDescriptionForComboItem(){
	return ( m_nComboSelect >= 0 && m_nComboSelect < static_cast<int>( mGames.size() ) )?
	       *std::next( mGames.begin(), m_nComboSelect )
	       : 0; // not found
}

void CGameDialog::GameFileAssign( int value ){
	m_nComboSelect = value;
	// use value to set m_sGameFile
	if( CGameDescription* iGame = GameDescriptionForComboItem() )
		m_sGameFile.assign( iGame->mGameFile );
}

void CGameDialog::GameFileImport( int value ){
	m_nComboSelect = value;
	// use value to set m_sGameFile
	if( CGameDescription* iGame = GameDescriptionForComboItem() )
		m_sGameFile.import( iGame->mGameFile );
}

void CGameDialog::GameFileExport( const IntImportCallback& importCallback ) const {
	// use m_sGameFile to set value
	if( const auto found = std::ranges::find( mGames, m_sGameFile.m_latched, &CGameDescription::mGameFile ); found != mGames.cend() )
		m_nComboSelect = std::distance( mGames.cbegin(), found );
	importCallback( m_nComboSelect );
}

void CGameDialog::CreateGlobalFrame( PreferencesPage& page, bool global ){
	std::vector<const char*> games;
	games.reserve( mGames.size() );
	for ( const auto *game : mGames )
	{
		games.push_back( game->getRequiredKeyValue( "name" ) );
	}
	page.appendCombo(
	    "Select the game",
	    StringArrayRange( games ),
	    global?
	    IntImportCallback( MemberCaller<CGameDialog, void(int), &CGameDialog::GameFileAssign>( *this ) ):
	    IntImportCallback( MemberCaller<CGameDialog, void(int), &CGameDialog::GameFileImport>( *this ) ),
	    ConstMemberCaller<CGameDialog, void(const IntImportCallback&), &CGameDialog::GameFileExport>( *this )
	);
	page.appendCheckBox( "Startup", "Show Global Preferences", m_bGamePrompt );
}

void CGameDialog::BuildDialog(){
	title = "Global Preferences";
	PreferencesPage preferencesPage( *this, addForm( "Game settings" ) );
	Global_constructPreferences( preferencesPage );
	CreateGlobalFrame( preferencesPage, true );
}

void CGameDialog::ScanForGames(){
	const auto path = StringStream( AppPath_get(), "gamepacks/games/" );

	globalOutputStream() << "Scanning for game description files: " << path << '\n';

	/*!
	   \todo FIXME LINUX:
	   do we put game description files below AppPath, or in ~/.radiant
	   i.e. read only or read/write?
	   my guess .. readonly cause it's an install
	   we will probably want to add ~/.radiant/<version>/games/ scanning on top of that for developers
	   (if that's really needed)
	 */

	Directory_forEach( path, matchFileExtension( "game", [&]( const char *name ){
		const auto strPath = StringStream( path, name );
		globalOutputStream() << strPath << '\n';

		xmlDocPtr pDoc = xmlParseFile( strPath );
		if ( pDoc ) {
			mGames.push_back( new CGameDescription( pDoc, name ) );
			xmlFreeDoc( pDoc );
		}
		else
		{
			globalErrorStream() << "XML parser failed on " << SingleQuoted( strPath ) << '\n';
		}
	}));
}

void CGameDialog::InitGlobalPrefPath(){
	g_Preferences.m_global_rc_path = SettingsPath_get();
}

void CGameDialog::Reset(){
	if ( g_Preferences.m_global_rc_path.empty() ) {
		InitGlobalPrefPath();
	}

	file_remove( StringStream( g_Preferences.m_global_rc_path, PREFS_GLOBAL_FILENAME ) );
}

void CGameDialog::Init(){
	InitGlobalPrefPath();
	LoadPrefs();
	theme_construct(); // after global prefs, b4 any normal windows
	ScanForGames();
	if ( mGames.empty() ) {
		Error( "Didn't find any valid game file descriptions, aborting\n" );
	}
	else
	{
		mGames.sort( []( const CGameDescription* one, const CGameDescription* another ){
			return one->mGameFile < another->mGameFile;
		} );
	}

	CGameDescription* currentGameDescription = 0;

	if ( !m_bGamePrompt ) {
		// search by .game name
		if( auto found = std::ranges::find( mGames, m_sGameFile.m_value, &CGameDescription::mGameFile ); found != mGames.end() )
			currentGameDescription = *found;
	}
	if ( !currentGameDescription ) {
		if ( shell::globalShell().offscreen() ) { // as if the dialog was confirmed
			GameFileExport( IntImportCallback( MemberCaller<CGameDialog, void(int), &CGameDialog::GameFileAssign>( *this ) ) );
		}
		else{
			DoGameDialog();
			Destroy();
		}
		// use m_nComboSelect to identify the game to run as and set the globals
		currentGameDescription = GameDescriptionForComboItem();
		ASSERT_NOTNULL( currentGameDescription );
	}
	g_pGameDescription = currentGameDescription;

	g_pGameDescription->Dump();
}

CGameDialog::~CGameDialog(){
	// free all the game descriptions
	for ( auto& game : mGames )
	{
		delete std::exchange( game, nullptr );
	}
}

inline const char* GameDescription_getIdentifier( const CGameDescription& gameDescription ){
	const char* identifier = gameDescription.getKeyValue( "index" );
	if ( string_empty( identifier ) ) {
		identifier = "1";
	}
	return identifier;
}

void CGameDialog::AddPacksURL( StringOutputStream &URL ){
	// add the URLs for the list of game packs installed
	// FIXME: this is kinda hardcoded for now..
	for ( const CGameDescription *iGame : mGames )
	{
		URL << "&Games_dlup%5B%5D=" << GameDescription_getIdentifier( *iGame );
	}
}

CGameDialog g_GamesDialog;


// =============================================================================
// Widget callbacks for PrefsDlg

static void OnButtonClean( PrefsDlg *dlg ){
	// make sure this is what the user wants
	if ( message_box( "This will close Radiant and clean the corresponding registry entries.\n"
	                     "Next time you start Radiant it will be good as new. Do you wish to continue?",
	                     "Reset Registry", EMessageBoxType::Warning, eIDYES | eIDNO ) == eIDYES ) {
		dlg->EndModal( DialogCode::Rejected );

		g_preferences_globals.disable_ini = true;
		Preferences_Reset();
		shell::globalShell().quit();
	}
}

// =============================================================================
// PrefsDlg class

/*
   ========

   very first prefs init deals with selecting the game and the game tools path
   then we can load .ini stuff

   using prefs / ini settings:
   those are per-game

   look in ~/.radiant/<version>/gamename
   ========
 */

constexpr const char* PREFS_LOCAL_FILENAME = "local.pref";

void PrefsDlg::Init(){
	// m_global_rc_path has been set above
	// m_rc_path is for game specific preferences
	// takes the form: global-pref-path/gamename/prefs-file

	// this is common to win32 and Linux init now
	// game sub-dir
	m_rc_path = StringStream( m_global_rc_path, g_pGameDescription->mGameFile.c_str(), '/' );
	Q_mkdir( m_rc_path.c_str() );

	// then the ini file
	m_inipath = StringStream( m_rc_path, PREFS_LOCAL_FILENAME );
}


typedef std::list<PreferenceGroupCallback> PreferenceGroupCallbacks;

inline void PreferenceGroupCallbacks_constructGroup( const PreferenceGroupCallbacks& callbacks, PreferenceGroup& group ){
	for ( const auto& cb : callbacks )
	{
		cb( group );
	}
}


inline void PreferenceGroupCallbacks_pushBack( PreferenceGroupCallbacks& callbacks, const PreferenceGroupCallback& callback ){
	callbacks.push_back( callback );
}

typedef std::list<PreferencesPageCallback> PreferencesPageCallbacks;

inline void PreferencesPageCallbacks_constructPage( const PreferencesPageCallbacks& callbacks, PreferencesPage& page ){
	for ( const auto& cb : callbacks )
	{
		cb( page );
	}
}

inline void PreferencesPageCallbacks_pushBack( PreferencesPageCallbacks& callbacks, const PreferencesPageCallback& callback ){
	callbacks.push_back( callback );
}

PreferencesPageCallbacks g_gamePreferences;
void PreferencesDialog_addGamePreferences( const PreferencesPageCallback& callback ){
	PreferencesPageCallbacks_pushBack( g_gamePreferences, callback );
}
PreferenceGroupCallbacks g_gameCallbacks;
void PreferencesDialog_addGamePage( const PreferenceGroupCallback& callback ){
	PreferenceGroupCallbacks_pushBack( g_gameCallbacks, callback );
}

PreferencesPageCallbacks g_interfacePreferences;
void PreferencesDialog_addInterfacePreferences( const PreferencesPageCallback& callback ){
	PreferencesPageCallbacks_pushBack( g_interfacePreferences, callback );
}
PreferenceGroupCallbacks g_interfaceCallbacks;
void PreferencesDialog_addInterfacePage( const PreferenceGroupCallback& callback ){
	PreferenceGroupCallbacks_pushBack( g_interfaceCallbacks, callback );
}

PreferencesPageCallbacks g_displayPreferences;
void PreferencesDialog_addDisplayPreferences( const PreferencesPageCallback& callback ){
	PreferencesPageCallbacks_pushBack( g_displayPreferences, callback );
}
PreferenceGroupCallbacks g_displayCallbacks;
void PreferencesDialog_addDisplayPage( const PreferenceGroupCallback& callback ){
	PreferenceGroupCallbacks_pushBack( g_displayCallbacks, callback );
}

PreferencesPageCallbacks g_settingsPreferences;
void PreferencesDialog_addSettingsPreferences( const PreferencesPageCallback& callback ){
	PreferencesPageCallbacks_pushBack( g_settingsPreferences, callback );
}
PreferenceGroupCallbacks g_settingsCallbacks;
void PreferencesDialog_addSettingsPage( const PreferenceGroupCallback& callback ){
	PreferenceGroupCallbacks_pushBack( g_settingsCallbacks, callback );
}

void Widget_connectToggleDependency( DialogItem* self, const DialogItem* toggleButton ){
	self->dependsOn = toggleButton;
}


DialogForm* PrefsDlg::addPage( const char* treeName, const char* frameName, bool child ){
	m_pages.push_back( { treeName, child } );
	return addForm( frameName );
}

class PreferenceTreeGroup : public PreferenceGroup
{
	PrefsDlg& m_dialog;
public:
	PreferenceTreeGroup( PrefsDlg& dialog ) : m_dialog( dialog ){
	}
	PreferencesPage createPage( const char* treeName, const char* frameName ) override {
		return PreferencesPage( m_dialog, m_dialog.addPage( treeName, frameName, true ) );
	}
};

void PrefsDlg::BuildDialog(){
	PreferencesDialog_addInterfacePreferences( makeCallbackF( Interface_constructPreferences ) );

	title = "NetRadiant Preferences";
	width = 860;
	height = 620;
	m_pages.clear();

	{
		PreferencesPage page( *this, addPage( "Global", "Global Preferences", false ) );
		Global_constructPreferences( page );
		PreferencesPage gamePage( *this, addPage( "Game", "Game", true ) );
		g_GamesDialog.CreateGlobalFrame( gamePage, false );
	}
	PreferenceTreeGroup group( *this );
	{
		PreferencesPage page( *this, addPage( "Game", "Game Settings", false ) );
		Game_constructPreferences( page );
		PreferencesPageCallbacks_constructPage( g_gamePreferences, page );
		PreferenceGroupCallbacks_constructGroup( g_gameCallbacks, group );
	}
	const auto add = [&]( const char* treeName, const char* frameName, const PreferencesPageCallbacks& pageCallbacks, const PreferenceGroupCallbacks& groupCallbacks ){
		PreferencesPage page( *this, addPage( treeName, frameName, false ) );
		PreferencesPageCallbacks_constructPage( pageCallbacks, page );
		PreferenceGroupCallbacks_constructGroup( groupCallbacks, group );
	};
	add( "Interface", "Interface Preferences", g_interfacePreferences, g_interfaceCallbacks );
	add( "Display", "Display Preferences", g_displayPreferences, g_displayCallbacks );
	add( "Settings", "General Settings", g_settingsPreferences, g_settingsCallbacks );
}

void PrefsDlg::build( ui::Ui& ui ){
	ui::Rect area = ui::inset( mu_get_current_container( &ui.mu() )->body, ui.px( 6 ) );
	const ui::Rect tree = ui::cutLeft( area, ui.px( 160 ) );
	ui::cutLeft( area, ui.px( 6 ) );
	ui::Rect buttons = ui::cutBottom( area, ui.px( 26 ) );
	ui::cutBottom( area, ui.px( 6 ) );

	int page = m_page; // changes after the current one has taken what was typed
	mu_push_id( &ui.mu(), "!pages", 6 );
	const ui::Id list = ui.id( "!rows" );
	mu_pop_id( &ui.mu() );
	if ( std::exchange( m_opened, false ) ) { // to have it immediately available for text search
		ui.field.focusRequest = list;
		ui.requestRedraw();
	}
	if ( ui.mu().focus == list ) {
		for ( ui::Event& event : ui.events() )
			if ( event.type == ui::Event::Text && !event.consumed ) {
				event.consumed = true;
				page = findPage( event.text );
			}
	}
	ui::list( ui, "!pages", tree, int( m_pages.size() ), page, [&]( const ui::ListRow& row ){
		ui::Rect rect = row.rect;
		ui::cutLeft( rect, ui.px( m_pages[row.index].child ? 22 : 6 ) );
		ui.drawText( rect, m_pages[row.index].name, ui.theme().text );
	}, ui.rowHeight() );

	mu_push_id( &ui.mu(), &m_page, sizeof( m_page ) ); // own scroll position
	ui::beginRegion( ui, "!page", area );
	ui::heading( ui, forms()[m_page]->title );
	forms()[m_page]->build( ui );
	ui::endRegion( ui );
	mu_pop_id( &ui.mu() );

	const auto button = [&]( const char* text, bool left ){
		mu_layout_set_next( &ui.mu(), left ? ui::cutLeft( buttons, ui.px( 80 ) ) : ui::cutRight( buttons, ui.px( 80 ) ), 0 );
		ui::cutRight( buttons, ui.px( 6 ) );
		return ui::button( ui, text );
	};
	if ( button( "Clean", true ) ) {
		ui.post( [this]{ OnButtonClean( this ); } );
	}
	if ( button( "Cancel", false ) ) {
		EndModal( DialogCode::Rejected );
	}
	if ( button( "OK", false ) ) {
		EndModal( DialogCode::Accepted );
	}
	if ( std::exchange( m_page, page ) != page ) {
		ui.requestRedraw();
	}
}

/// \brief Page whose name begins with what was typed in quick succession.
int PrefsDlg::findPage( const std::string& typed ){
	const auto now = std::chrono::steady_clock::now();
	if ( now - m_searched > std::chrono::seconds( 1 ) ) {
		m_search.clear();
	}
	m_searched = now;
	const bool again = !m_search.empty() && m_search == typed; // the same letter goes to the next one
	if ( !again ) {
		m_search += typed;
	}
	const int count = int( m_pages.size() );
	for ( int i = 0; i < count; ++i )
	{
		const int page = ( m_page + i + ( m_search.size() == typed.size() ? 1 : 0 ) ) % count;
		if ( string_equal_nocase_n( m_pages[page].name.c_str(), m_search.c_str(), m_search.size() ) ) {
			return page;
		}
	}
	return m_page;
}

preferences_globals_t g_preferences_globals;

PrefsDlg g_Preferences;               // global prefs instance


PreferenceDictionary g_preferences;

PreferenceSystem& GetPreferenceSystem(){
	return g_preferences;
}

class PreferenceSystemAPI
{
	PreferenceSystem* m_preferencesystem;
public:
	typedef PreferenceSystem Type;
	STRING_CONSTANT( Name, "*" );

	PreferenceSystemAPI() : m_preferencesystem( &GetPreferenceSystem() ){
	}
	PreferenceSystem* getTable(){
		return m_preferencesystem;
	}
};

#include "modulesystem/singletonmodule.h"
#include "modulesystem/moduleregistry.h"

typedef SingletonModule<PreferenceSystemAPI> PreferenceSystemModule;
typedef Static<PreferenceSystemModule> StaticPreferenceSystemModule;
StaticRegisterModule staticRegisterPreferenceSystem( StaticPreferenceSystemModule::instance() );

void Preferences_Load(){
	g_GamesDialog.LoadPrefs();

	globalOutputStream() << "loading local preferences from " << g_Preferences.m_inipath << '\n';

	if ( !Preferences_Load( g_preferences, g_Preferences.m_inipath.c_str(), g_GamesDialog.m_sGameFile.m_value.c_str() ) ) {
		globalWarningStream() << "failed to load local preferences from " << g_Preferences.m_inipath << '\n';
	}
}

void Preferences_Save(){
	if ( g_preferences_globals.disable_ini ) {
		return;
	}

	g_GamesDialog.SavePrefs();

	globalOutputStream() << "saving local preferences to " << g_Preferences.m_inipath << '\n';

	if ( !Preferences_Save_Safe( g_preferences, g_Preferences.m_inipath.c_str() ) ) {
		globalWarningStream() << "failed to save local preferences to " << g_Preferences.m_inipath << '\n';
	}
}

void Preferences_Reset(){
	file_remove( g_Preferences.m_inipath.c_str() );
}


void PrefsDlg::PostModal( DialogCode code ){
	if ( code == DialogCode::Accepted ) {
		Preferences_Save();
		gui_font_apply();
		UpdateAllWindows();
	}
}

std::vector<const char*> g_restart_required;

void PreferencesDialog_restartRequired( const char* staticName ){
	g_restart_required.push_back( staticName );
}

void PreferencesDialog_showDialog(){
	//if ( ConfirmModified( "Edit Preferences" ) && g_Preferences.DoModal() == eIDOK ) {
	if ( g_Preferences.DoModal() == DialogCode::Accepted ) {
		if ( !g_restart_required.empty() ) {
			auto message = StringStream( "Preference changes require a restart:\n\n" );
			for ( const auto *i : g_restart_required )
				message << i << '\n';
			g_restart_required.clear();
			message << "\nRestart now?";

			if( message_box( message, "Restart is required", EMessageBoxType::Question ) == eIDYES )
				Radiant_Restart();
		}
	}
}





void GameName_importString( const char* value ){
	gamename_set( value );
}
typedef FreeCaller<void(const char*), GameName_importString> GameNameImportStringCaller;
void GameName_exportString( const StringImportCallback& importer ){
	importer( gamename_get() );
}
typedef FreeCaller<void(const StringImportCallback&), GameName_exportString> GameNameExportStringCaller;

void GameMode_importString( const char* value ){
	gamemode_set( value );
}
typedef FreeCaller<void(const char*), GameMode_importString> GameModeImportStringCaller;
void GameMode_exportString( const StringImportCallback& importer ){
	importer( gamemode_get() );
}
typedef FreeCaller<void(const StringImportCallback&), GameMode_exportString> GameModeExportStringCaller;


void RegisterPreferences( PreferenceSystem& preferences ){
	preferences.registerPreference( "CustomShaderEditorCommand", CopiedStringImportStringCaller( g_TextEditor_editorCommand ), CopiedStringExportStringCaller( g_TextEditor_editorCommand ) );

	preferences.registerPreference( "GameName", GameNameImportStringCaller(), GameNameExportStringCaller() );
	preferences.registerPreference( "GameMode", GameModeImportStringCaller(), GameModeExportStringCaller() );
	ColorDialog_registerPreferences( preferences );
}

void Preferences_Init(){
	RegisterPreferences( GetPreferenceSystem() );
}
