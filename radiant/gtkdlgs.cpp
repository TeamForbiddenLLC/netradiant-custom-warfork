/*
   Copyright (c) 2001, Loki software, inc.
   All rights reserved.

   Redistribution and use in source and binary forms, with or without modification,
   are permitted provided that the following conditions are met:

   Redistributions of source code must retain the above copyright notice, this list
   of conditions and the following disclaimer.

   Redistributions in binary form must reproduce the above copyright notice, this
   list of conditions and the following disclaimer in the documentation and/or
   other materials provided with the distribution.

   Neither the name of Loki software nor the names of its contributors may be used
   to endorse or promote products derived from this software without specific prior
   written permission.

   THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS ``AS IS''
   AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
   IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
   DISCLAIMED. IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE FOR ANY
   DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
   (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
   LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
   ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
   (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
   SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

//
// Some small dialogs that don't need much
//
// Leonardo Zide (leo@lokigames.com)
//

#include "gtkdlgs.h"

#include "debugging/debugging.h"
#include "version.h"
#include "aboutmsg.h"

#include "iscenegraph.h"

#include "os/path.h"
#include "generic/static.h"
#include "stream/stringstream.h"
#include "gtkutil/messagebox.h"
#include "shell/shell.h"

#include "gtkmisc.h"
#include "brushmanip.h"
#include "dialog.h"
#include "panel.h"
#include "qe3.h"
#include "texwindow.h"
#include "xywindow.h"
#include "mainframe.h"
#include "preferences.h"
#include "url.h"
#include "commandlib.h"

#include "qerplugin.h"
#include "os/file.h"

#include <filesystem>
#include <fstream>
#include <iterator>


// =============================================================================
// Common parts of small dialogs

int ButtonDialog_run( const char* title, int width, int rows, std::span<const char* const> buttons, const std::function<void( ui::Ui& )>& build ){
	ui::Ui& ui = shell::globalShell().ui();
	int result = -1;
	bool open = true, opened = true;
	ui.runModal( [&]{
		// text fields use these keys too, but they always close the dialog, except while a list is open
		if ( !ui.popupOpen() ) {
			for ( const ui::Event& event : ui.events() )
				if ( event.type == ui::Event::KeyDown && !event.consumed && ( event.key.mods & ~ui::ModKeypad ) == 0 ) {
					if ( event.key.code == ui::KeyReturn || event.key.code == ui::KeyEnter ) {
						result = 0;
						open = false;
					}
					else if ( event.key.code == ui::KeyEscape ) {
						result = -1;
						open = false;
					}
				}
		}
		ui::beginDialog( ui, title, width, 24 + 22 + rows * 28 + 30 );
		ui::Rect area = ui::inset( mu_get_current_container( &ui.mu() )->body, ui.px( 6 ) );
		ui::Rect bar = ui::cutBottom( area, ui.px( 26 ) );
		ui::cutBottom( area, ui.px( 4 ) );
		if ( std::exchange( opened, false ) ) {
			ui.field.focusNext = true;
		}
		ui::beginRegion( ui, "!content", area, false );
		build( ui );
		ui::endRegion( ui );
		ui.field.focusNext = ui.field.focusNext && ui.field.id != 0; // not for the fields of the main window
		for ( int i = int( buttons.size() ) - 1; i >= 0; --i )
		{
			mu_layout_set_next( &ui.mu(), ui::cutRight( bar, std::max( ui.px( 80 ), ui.font().width( buttons[i] ) + ui.px( 20 ) ) ), 0 );
			ui::cutRight( bar, ui.px( 6 ) );
			if ( ui::button( ui, buttons[i] ) ) {
				result = i;
				open = false;
			}
		}
		ui::endDialog( ui );
		return open;
	} );
	return result;
}

bool DialogSpinner_build( ui::Ui& ui, const char* label, double& value, const SpinnerOptions& options ){
	ui::row( ui, { ui.px( c_dialogLabelWidth ), -1 } );
	ui::label( ui, label );
	const bool changed = Spinner_build( ui, label, value, options, ui.mu().last_rect );
	value = std::clamp( value, options.min, options.max );
	return changed;
}


// =============================================================================
// Project settings dialog

class GameComboConfiguration
{
public:
	const char* basegame_dir;
	const char* basegame;
	const char* known_dir;
	const char* known;
	const char* custom;

	GameComboConfiguration() :
		basegame_dir( g_pGameDescription->getRequiredKeyValue( "basegame" ) ),
		basegame( g_pGameDescription->getRequiredKeyValue( "basegamename" ) ),
		known_dir( g_pGameDescription->getKeyValue( "knowngame" ) ),
		known( g_pGameDescription->getKeyValue( "knowngamename" ) ),
		custom( g_pGameDescription->getRequiredKeyValue( "unknowngamename" ) ){
	}
};

typedef LazyStatic<GameComboConfiguration> LazyStaticGameComboConfiguration;

inline GameComboConfiguration& globalGameComboConfiguration(){
	return LazyStaticGameComboConfiguration::instance();
}


struct gamecombo_t
{
	gamecombo_t( int _game, const char* _fs_game, bool _sensitive )
		: game( _game ), fs_game( _fs_game ), sensitive( _sensitive )
	{}
	int game;
	const char* fs_game;
	bool sensitive;
};

gamecombo_t gamecombo_for_dir( const char* dir ){
	if ( path_equal( dir, globalGameComboConfiguration().basegame_dir ) ) {
		return gamecombo_t( 0, dir, false );
	}
	else if ( path_equal( dir, globalGameComboConfiguration().known_dir ) ) {
		return gamecombo_t( 1, dir, false );
	}
	else
	{
		return gamecombo_t( string_empty( globalGameComboConfiguration().known_dir ) ? 1 : 2, dir, true );
	}
}

gamecombo_t gamecombo_for_gamename( const char* gamename ){
	if ( string_empty( gamename ) || string_equal( gamename, globalGameComboConfiguration().basegame ) ) {
		return gamecombo_t( 0, globalGameComboConfiguration().basegame_dir, false );
	}
	else if ( string_equal( gamename, globalGameComboConfiguration().known ) ) {
		return gamecombo_t( 1, globalGameComboConfiguration().known_dir, false );
	}
	else
	{
		return gamecombo_t( string_empty( globalGameComboConfiguration().known_dir ) ? 1 : 2, "", true );
	}
}


class MappingMode
{
public:
	bool do_mapping_mode;
	const char* sp_mapping_mode;
	const char* mp_mapping_mode;

	MappingMode() :
		do_mapping_mode( !string_empty( g_pGameDescription->getKeyValue( "show_gamemode" ) ) ),
		sp_mapping_mode( "Single Player mapping mode" ),
		mp_mapping_mode( "Multiplayer mapping mode" ){
	}
};

typedef LazyStatic<MappingMode> LazyStaticMappingMode;

inline MappingMode& globalMappingMode(){
	return LazyStaticMappingMode::instance();
}


struct GameCombo
{
	DialogItem* game_select{};
	DialogItem* fsgame_entry{};
	void select( const gamecombo_t& gamecombo ){
		fsgame_entry->string = gamecombo.fs_game;
		fsgame_entry->disabled = !gamecombo.sensitive;
	}
};
static GameCombo s_gameCombo;


void GameModeImport( int value ){
	gamemode_set( value == 0? "sp" : "mp" );
}
typedef FreeCaller<void(int), GameModeImport> GameModeImportCaller;

void GameModeExport( const IntImportCallback& importer ){
	const char *gamemode = gamemode_get();
	importer( ( string_empty( gamemode ) || string_equal( gamemode, "sp" ) )? 0 : 1 );
}
typedef FreeCaller<void(const IntImportCallback&), GameModeExport> GameModeExportCaller;


void FSGameImport( const char* value ){
}
typedef FreeCaller<void(const char*), FSGameImport> FSGameImportCaller;

void FSGameExport( const StringImportCallback& importer ){
}
typedef FreeCaller<void(const StringImportCallback&), FSGameExport> FSGameExportCaller;


void GameImport( int value ){
	const std::string& dir = s_gameCombo.fsgame_entry->string;

	const char* new_gamename = dir.empty()
	                           ? globalGameComboConfiguration().basegame_dir
	                           : dir.c_str();

	if ( !path_equal( new_gamename, gamename_get() ) ) {
		if ( ConfirmModified( "Edit Project Settings" ) ) {
			ScopeDisableScreenUpdates disableScreenUpdates( "Processing...", "Changing Game Name" );

			EnginePath_Unrealise();

			gamename_set( new_gamename );

			EnginePath_Realise();
		}
	}
}
typedef FreeCaller<void(int), GameImport> GameImportCaller;

void GameExport( const IntImportCallback& importer ){
	const gamecombo_t gamecombo = gamecombo_for_dir( gamename_get() );

	importer( gamecombo.game );
	s_gameCombo.select( gamecombo );
}
typedef FreeCaller<void(const IntImportCallback&), GameExport> GameExportCaller;


void Game_constructPreferences( PreferencesPage& page ){
	{
		s_gameCombo.game_select = page.appendCombo(
			"Select mod",
			StringArrayRange(),
			IntImportCallback( GameImportCaller() ),
			IntExportCallback( GameExportCaller() )
		);
		auto& games = s_gameCombo.game_select->options;
		games.push_back( globalGameComboConfiguration().basegame );
		if ( !string_empty( globalGameComboConfiguration().known ) )
			games.push_back( globalGameComboConfiguration().known );
		games.push_back( globalGameComboConfiguration().custom );
	}
	{
		s_gameCombo.fsgame_entry = page.appendEntry(
			"fs_game",
			StringImportCallback( FSGameImportCaller() ),
			StringExportCallback( FSGameExportCaller() )
		);
		std::error_code err; // use func version with error handling, since other throws error on non-existing directory
		for( const auto& entry : std::filesystem::directory_iterator( EnginePath_get(), std::filesystem::directory_options::skip_permission_denied, err ) )
			if( entry.is_directory( err ) )
				s_gameCombo.fsgame_entry->options.push_back( entry.path().filename().string() );
	}
	s_gameCombo.game_select->changed = []( const DialogItem& item ){
		s_gameCombo.select( gamecombo_for_gamename( item.options[item.index].c_str() ) );
	};

	if( globalMappingMode().do_mapping_mode ){
		page.appendCombo(
			"Mapping mode",
			(const char*[]){ globalMappingMode().sp_mapping_mode, globalMappingMode().mp_mapping_mode },
			IntImportCallback( GameModeImportCaller() ),
			IntExportCallback( GameModeExportCaller() )
		);
	}
}

// =============================================================================
// Arbitrary Sides dialog

void DoSides( EBrushPrefab type ){
	const char* label = "Sides:";
	double sides = 0;
	SpinnerOptions options{ .min = 0, .max = 99, .step = 1 };
	bool option = false;
	switch ( type )
	{
	case EBrushPrefab::Prism :
	case EBrushPrefab::Cone :
		sides = 8;
		options.min = 3;
		options.max = 1022;
		break;
	case EBrushPrefab::Sphere :
		sides = 8;
		options.min = 3;
		options.max = 31;
		break;
	case EBrushPrefab::Rock :
		sides = 32;
		options.min = 10;
		options.max = 1000;
		break;
	case EBrushPrefab::Icosahedron :
		sides = 1;
		options.max = 2; //possible with 3, but buggy
		label = "Subdivisions:";
		break;
	default:
		break;
	}

	const bool accepted = ButtonDialog_run( "Arbitrary sides", 240, type == EBrushPrefab::Icosahedron ? 2 : 1, c_buttonsOkCancel, [&]( ui::Ui& ui ){
		DialogSpinner_build( ui, label, sides, options );
		if ( type == EBrushPrefab::Icosahedron ) {
			ui::label( ui, "" );
			ui::checkbox( ui, "Truncate", option );
		}
	} ) == 0;

	if ( accepted ) {
		Scene_BrushConstructPrefab( GlobalSceneGraph(), type, int( sides ), option, TextureBrowser_GetSelectedShader() );
	}
}

// =============================================================================
// About dialog (no program is complete without one)

void DoAbout(){
	ui::Ui& ui = shell::globalShell().ui();
	const RIPhysicalAdapter& adapter = shell::globalShell().device().ri().physicalAdapter;
	const std::string memory = std::to_string( adapter.videoMemorySize >> 20 ) + " MiB";
#if defined( __APPLE__ )
	const char* const api = "Metal";
#else
	const char* const api = "Vulkan";
#endif
	bool open = true;
	ui.runModal( [&]{
		ui::beginDialog( ui, "About NetRadiant", 560, 316 );
		ui::Rect area = ui::inset( mu_get_current_container( &ui.mu() )->body, ui.px( 8 ) );
		ui::Rect details = ui::cutBottom( area, ui.px( 104 ) );
		ui::Rect buttons = ui::cutRight( area, ui.px( 90 ) );
		ui.drawIcon( ui::cutLeft( area, ui.px( 128 ) ), "logo.png", ui.px( 128 ) );
		ui::cutLeft( area, ui.px( 12 ) );
		ui::cutRight( area, ui.px( 12 ) );
		ui::beginRegion( ui, "!text", area, false );
		ui::paragraph( ui, "NetRadiant " RADIANT_VERSION "\n"
		                   __DATE__ "\n\n"
		                   RADIANT_ABOUTMSG "\n\n"
		                   "This program is free software\n"
		                   "licensed under the GNU GPL.\n" );
		ui::endRegion( ui );

		const auto button = [&]( const char* text, bool enabled = true ){
			mu_layout_set_next( &ui.mu(), ui::cutTop( buttons, ui.px( 26 ) ), 0 );
			ui::cutTop( buttons, ui.px( 6 ) );
			return ui::button( ui, text, enabled );
		};
		if ( button( "OK" ) ) {
			open = false;
		}
		if ( button( "Credits", false ) ) {
			ui.post( []{ OpenURL( StringStream( AppPath_get(), "credits.html" ) ); } );
		}
		if ( button( "Changelog" ) ) {
			ui.post( []{ OpenURL( StringStream( AppPath_get(), "docs/changelog-custom.txt" ) ); } );
		}

		ui::beginRegion( ui, "!details", details, false );
		ui::heading( ui, "Graphics Properties" );
		const auto line = [&ui]( const char* name, const char* value ){
			ui::row( ui, { ui.px( 80 ), -1 }, ui.px( 18 ) );
			ui::label( ui, name );
			ui::label( ui, value );
		};
		line( "Renderer:", adapter.name );
		line( "API:", api );
		line( "Memory:", memory.c_str() );
		ui::endRegion( ui );

		if ( ui.keyPressed( { ui::KeyReturn } ) || ui.keyPressed( { ui::KeyEnter } ) || ui.keyPressed( { ui::KeyEscape } ) ) {
			open = false;
		}
		ui::endDialog( ui );
		return open;
	} );
}


// =============================================================================
// Light Intensity dialog

static bool g_dontDoLightIntensityDlg = false;

bool DoLightIntensityDlg( int *intensity ){
	if( g_dontDoLightIntensityDlg )
		return true;

	double value = *intensity;
	const bool accepted = ButtonDialog_run( "Set Light intensity", 330, 3, c_buttonsOkCancel, [&]( ui::Ui& ui ){
		ui::row( ui, { -1 } );
		ui::label( ui, "Tip: ESC for default, ENTER to validate" );
		DialogSpinner_build( ui, "Intensity:", value, { .min = -99999, .max = 99999, .step = 1 } );
		ui::row( ui, { -1 } );
		ui::checkbox( ui, "Don't show this dialog until restart", g_dontDoLightIntensityDlg );
	} ) == 0;

	if ( accepted ) {
		*intensity = int( value );
	}
	return accepted;
}

void DoShaderInfoDlg( const char* name, const char* filename, const char* title ){
	const auto text = StringStream(
		"  The selected shader\n",
		name, "\n"
		"  is located in file\n",
		filename
	);
	message_box( text, title );
}

// =============================================================================
// Install dev files dialog

namespace
{
class InstallDevFilesDialog
{
	const std::vector<std::filesystem::path>& m_files; // relative source files paths
	const std::filesystem::path m_sourceBase, m_targetBase;
	std::vector<std::string> m_names;
	std::vector<bool> m_copied;
	std::vector<std::string> m_description;
	int m_selected{ -1 };
	bool m_copying{}, m_open{ true };

	static int ask( const char* title, const std::string& text, std::span<const char* const> buttons ){
		return ButtonDialog_run( title, 560, 3, buttons, [&]( ui::Ui& ui ){ ui::paragraph( ui, text ); } );
	}
	/// \return error or empty
	static std::string copyFile( const std::filesystem::path& source, const std::filesystem::path& target ){
		std::error_code err;
		if( std::filesystem::exists( target, err ) ){
			if( !std::filesystem::remove( target, err ) ){
				return err.message();
			}
		}
		else if( err ){
			return err.message();
		}
		std::filesystem::create_directories( target.parent_path(), err );
		if( err )
			return err.message();
		// std::filesystem::copy_options::overwrite_existing is broken in libstdc++ on windows, thus using std::filesystem::remove
		return std::filesystem::copy_file( source, target, std::filesystem::copy_options::none, err ) ? std::string() : err ? err.message() : "unknown error";
	}
	void copy(){
		enum { Yes, YesToAll, No, NoToAll, Abort };
		constexpr const char* overwriteButtons[] = { "Yes", "Yes to All", "No", "No to All", "Abort" };
		enum { Retry, Ignore };
		constexpr const char* failButtons[] = { "Retry", "Ignore", "Abort" };
		ui::Ui& ui = shell::globalShell().ui();
		m_copying = true;
		int overwrite = Yes;
		size_t copiedN = 0;
		bool aborted = false;
		for( size_t i = 0; i < m_files.size() && !aborted; ++i ){
			const auto source = m_sourceBase / m_files[i];
			const auto target = m_targetBase / m_files[i];
			std::error_code err;
			if( ( std::filesystem::exists( target, err ) || err ) && overwrite != YesToAll ){
				if( overwrite == NoToAll ) continue;
				overwrite = ask( "File exists", "File \"" + target.string() + "\" exists.\nOverwrite it?", overwriteButtons );
				if( overwrite == Abort || overwrite < 0 ) break;
				if( overwrite == NoToAll || overwrite == No ) continue;
			}

			std::string error;
			while( !( error = copyFile( source, target ) ).empty() ){
				const int ret = ask( "Fail", "Failed to write \"" + target.string() + "\"\n" + error, failButtons );
				if( ret != Retry ){
					aborted = ret != Ignore;
					break;
				}
			}
			if( !error.empty() )
				continue;
			m_copied[i] = true;
			m_selected = int( i );
			ui.requestRedraw();
			shell::globalShell().processEvents();
			++copiedN;
		}

		if( copiedN == m_files.size() )
			message_box( "All files have been copied.", "Great Success!" );
		else if( copiedN != 0 )
			message_box( StringStream<64>( copiedN, '/', m_files.size(), " files have been copied." ), "Moderate Success!" );
		else
			message_box( "No files have been copied.", "Boo!" );

		m_copying = false;
		m_open = false;
		ui.requestRedraw();
	}
	bool build( ui::Ui& ui ){
		const int descriptionHeight = m_description.empty() ? 0 : std::min( int( m_description.size() ) * 20 + 34, 260 );
		ui::beginDialog( ui, "Install Map Developer's Files", 680, 340 + descriptionHeight );
		ui::Rect area = ui::inset( mu_get_current_container( &ui.mu() )->body, ui.px( 8 ) );
		ui.drawText( ui::cutTop( area, ui.rowHeight() ), "Would you like to install the following files recommended for fluent map development", ui.theme().text, MU_OPT_ALIGNCENTER );
		ui.drawText( ui::cutTop( area, ui.rowHeight() ), "to " + m_targetBase.string() + "?", ui.theme().text, MU_OPT_ALIGNCENTER );
		ui::Rect bar = ui::cutBottom( area, ui.px( 26 ) );
		ui::cutBottom( area, ui.px( 6 ) );
		if ( descriptionHeight != 0 ) {
			ui::Rect rect = ui::cutBottom( area, ui.px( descriptionHeight ) );
			ui.drawText( ui::cutTop( rect, ui.rowHeight() ), ".description", ui.theme().text );
			int width = 0;
			for ( const std::string& line : m_description )
				width = std::max( width, ui.font().width( line ) + ui.px( 10 ) );
			int none = -1;
			ui::list( ui, "!description", rect, int( m_description.size() ), none, [&]( const ui::ListRow& row ){
				ui.drawText( { row.rect.x + ui.px( 5 ), row.rect.y, row.rect.w, row.rect.h }, m_description[row.index], ui.theme().text );
			}, 0, width );
			ui::cutBottom( area, ui.px( 6 ) );
		}
		if ( m_selected >= 0 ) { // copied last
			ui::listScrollTo( ui, "!files", m_selected );
		}
		int none = -1;
		ui::list( ui, "!files", area, int( m_names.size() ), none, [&]( const ui::ListRow& row ){
			ui::Rect rect = row.rect;
			const ui::Rect mark = ui::cutLeft( rect, ui.px( 24 ) );
			if ( m_copied[row.index] ) {
				ui.drawIcon( mark, ":check", ui.px( 14 ), ui.theme().accent );
			}
			ui.drawText( rect, m_names[row.index], ui.theme().text );
		} );
		mu_layout_set_next( &ui.mu(), ui::cutRight( bar, ui.px( 80 ) ), 0 );
		const bool cancel = ui::button( ui, "Cancel", !m_copying ) || ui.keyPressed( { ui::KeyEscape } );
		ui::cutRight( bar, ui.px( 6 ) );
		mu_layout_set_next( &ui.mu(), ui::cutRight( bar, ui.px( 80 ) ), 0 );
		const bool accept = ui::button( ui, "OK", !m_copying ) || ui.keyPressed( { ui::KeyReturn } ) || ui.keyPressed( { ui::KeyEnter } );
		if ( !m_copying ) {
			if ( cancel ) {
				m_open = false;
			}
			else if ( accept ) {
				m_copying = true;
				ui.post( [this]{ copy(); } );
			}
		}
		ui::endDialog( ui );
		return m_open;
	}
public:
	InstallDevFilesDialog( const std::vector<std::filesystem::path>& files, const std::filesystem::path& sourceBase, const std::filesystem::path& targetBase, const std::string& description )
		: m_files( files ), m_sourceBase( sourceBase ), m_targetBase( targetBase ), m_copied( files.size() ){
		for( const auto& file : files )
			m_names.push_back( file.string() );
		std::istringstream lines( description );
		for( std::string line; std::getline( lines, line ); )
			m_description.push_back( line );
	}
	void run(){
		ui::Ui& ui = shell::globalShell().ui();
		ui.runModal( [&]{ return build( ui ); } );
	}
};
}

void DoInstallDevFilesDlg( const char *enginePath ){
	if( shell::globalShell().offscreen() && g_pParentWnd == nullptr ) // nobody can answer, scripts are not running yet
		return;
	std::vector<std::filesystem::path> files; // relative source files paths
	const auto sourceBase = std::filesystem::path( g_pGameDescription->mGameToolsPath.c_str() ) / "install/";
	const auto targetBase = std::filesystem::path( enginePath ) / basegame_get();
	std::string description;
	{
		std::error_code err;
		std::filesystem::recursive_directory_iterator dirIter( sourceBase, err );
		if( err ){
			globalErrorStream() << err.message().c_str() << ' ' << sourceBase.string().c_str() << '\n';
			return;
		}
		for( const auto& dirEntry : dirIter ) {
			if( err ){
				globalErrorStream() << err.message().c_str() << '\n';
				break;
			}
			if( dirEntry.is_regular_file( err ) && !err ){
				if( dirIter.depth() == 0 && dirEntry.path().filename() == ".description" ){
					std::ifstream f( dirEntry.path() );
					description.assign( std::istreambuf_iterator<char>( f ), {} );
					std::erase( description, '\r' );
				}
				else{
					files.push_back( std::filesystem::relative( dirEntry.path(), sourceBase, err ) );
				}
			}
		}
	}
	if( !files.empty() ){
		InstallDevFilesDialog( files, sourceBase, targetBase, description ).run();
	}
}


// =============================================================================
// Shader Editor

/*
	force dark background, bright foreground
?save font size
	ctrl+d duplicate line, selection
	find and replace
	f3, shift+f3, ctrl+f
	ctrl+s
	move selected text block with alt+arrows
	move line up/dn too
	ctrl+x to cut whole line
	ctrl+c to copy whole line
?paste these on new line: put cursor to start 1st
	url to manual
	hl bug: when \n} is deleted, then undone //was paste=state -1->hl -1 = unchanged = hl break
	complete tex paths from radiant's VFS
separate shader path completion
?complete shader name from tex paths?
	shader templates in completion; on {
	color3f display
	suggest common prefix, e.g. q3map_ for q3 input
?ctrl+bs del to _
	sort fix \d completion
	animmap fix completion
	map $lightmap etc
	skyparms nearbox '-' completion is wanted
	skyparms farbox '-' completion is wanted
sensible default num values on completion
num values description on completion //?in comment
?complete continuous num sequences at once
no next token completion in the middle, if line is complete
no completion on undo, paste? //atm on adding undo, not on removing
QStringLiteral optimization
QCompleter inactive entry in list // because is wrapAround()
	check %p %t lengths in hl
	display line numbers, exremely useful for error messages handling
*/

#include <set>
#include "stringio.h"
#include "plugin.h"
#include "ifilesystem.h"
#include "ifiletypes.h"

static const struct{ const char *name; const char *text; } c_shaderTemplates[] = {
	{
		"%map",
R"(
	{
		map $lightmap
		rgbGen identity
	}
	{
		map textures/
		blendFunc GL_DST_COLOR GL_ZERO
		rgbGen identity
	}
}
)"
	},
	{
		"%map-vertex",
R"(
	surfaceparm nolightmap
	{
		map textures/
		rgbGen exactVertex
	}
}
)"
	},
	{
		"%mask",
R"(
	cull none
	{
		map textures/
		alphaFunc GE128
		depthWrite
	}
	{
		map $lightmap
		rgbGen identity
		depthFunc equal
	}
	{
		// same texture once more
		map textures/
		blendFunc GL_DST_COLOR GL_ZERO
		rgbGen identity
		depthFunc equal
	}
}
)"
	},
	{
		"%mask-vertex",
R"(
	surfaceparm nolightmap
	cull none
	{
		map textures/
		alphaFunc GE128
		depthWrite
		rgbGen exactVertex
	}
}
)"
	},
	{
		"%blend",
R"(
	cull none
	{
		map textures/
		blendFunc GL_SRC_ALPHA GL_ONE_MINUS_SRC_ALPHA
	}
	{
		map $lightmap
		blendFunc GL_DST_COLOR GL_ZERO
		rgbGen identity
	}
}
)"
	},
	{
		"%remap",
R"(
	// compile time parameter
	surfaceparm slick
	qer_editorimage textures/
	// remap back to original shader
	q3map_remapShader textures/
}
)"
	},
	{
		"%skybox",
R"(
	qer_editorImage env/
	surfaceparm noimpact
	surfaceparm nolightmap
	surfaceparm sky
	q3map_sunExt 1 1 1 85 -43 60 2 16
	q3map_LightMapFilterRadius 0 8
	q3map_skylight 70 4
	nopicmip
	// path without _bk.tga suffix
	skyparms env/
}
)"
	},
};


static const char c_pageGen[] = "general-directives.html#";
static const char c_pageGlob[] = "q3map-global-directives.html#";
static const char c_pageSurf[] = "q3map-surface-parameter-directives.html$";
static const char c_pageQER[] = "quake-editor-radiant-directives.html#";
static const char c_pageStage[] = "stage-directives.html#";

static constexpr ui::Color c_colorForeground = ui::rgb( 255, 255, 255 );
static constexpr ui::Color c_colorBackground = ui::rgb( 46, 52, 54 );

static constexpr ui::Color c_colorComment = ui::rgb( 128, 128, 128 );
static constexpr ui::Color c_colorShaderName = ui::rgb( 249, 174, 88 );
static constexpr ui::Color c_colorBrace = ui::rgb( 248, 228, 0 );
static constexpr ui::Color c_colorBraceLv1 = ui::rgb( 248, 228, 0 );
static constexpr ui::Color c_colorBraceLv2 = ui::rgb( 236, 44, 215 );
static constexpr ui::Color c_colorNumbers = ui::rgb( 172, 214, 167 );
static constexpr ui::Color c_colorColor3f{}; // invalid color to pass info that it's color3f
static constexpr ui::Color c_colorKeyLv1 = ui::rgb( 95, 141, 187 );  // build time keys
static constexpr ui::Color c_colorKeyLv1E = ui::rgb( 85, 111, 214 ); // engine runtime keys
static constexpr ui::Color c_colorKeyLv2 = ui::rgb( 77, 172, 179 );  // stages
static constexpr ui::Color c_colorValue = ui::rgb( 196, 146, 188 );
static constexpr ui::Color c_colorPath = ui::rgb( 178, 168, 96 );

struct ShaderFormat{
	const char * const key;
	const char * const page;
	const ui::Color color{};
	std::vector<const char *> values{};
	const ui::Color valuesColor = c_colorValue;
};
/* Legend:
%s = one of $values, generic string, if $values is empty //latter possibly not supported in completer
%t = texture path
%p = generic path
%f = float
%с = float of color3f
%i = int
*/
static const std::vector<ShaderFormat> g_shaderGeneralFormats{
	{
		"surfaceparm %s", c_pageSurf, c_colorKeyLv1, {
			"alphashadow",
			"antiportal",
			"areaportal",
			"botclip",
			"clusterportal",
			"detail",
			"donotenter",
			"dust",
			"flesh",
			"fog",
			"hint",
			"ladder",
			"lava",
			"lightfilter",
			"lightgrid",
			"metalsteps",
			"monsterclip",
			"nodamage",
			"nodraw",
			"nodrop",
			"noimpact",
			"nolightmap",
			"nosteps",
			"nonsolid",
			"origin",
			"playerclip",
			"pointlight",
			"skip",
			"sky",
			"slick",
			"slime",
			"structural",
			"trans",
			"trigger",
			"water",
		}
	},
	{
		"surfaceparm %s", c_pageSurf, c_colorKeyLv1E, { // these take effect w/o bsp rebuild
			"nodlight",
			"nomarks",
		}
	},
	{
		"cull %s", c_pageGen, c_colorKeyLv1E, {
			"none",
			"disable",
			"twosided",
			"backsided",
			"backside",
			"back", //this last, so it doesn't take precendence, while matching longer version
		}
	},
	{
		"noPicMip", c_pageGen, c_colorKeyLv1E
	},
	{
		"noMipMaps", c_pageGen, c_colorKeyLv1E
	},
	{
		"polygonOffset", c_pageGen, c_colorKeyLv1E
	},
	{
		"portal", c_pageGen, c_colorKeyLv1E
	},
	{
		"skyParms %t %i -", c_pageGen, c_colorKeyLv1E
	},
	{
		"skyParms %t - -", c_pageGen, c_colorKeyLv1E
	},
	{
		"skyParms - %i -", c_pageGen, c_colorKeyLv1E
	},
	{
		"skyParms - - -", c_pageGen, c_colorKeyLv1E
	},
	{
		"fogParms ( %c %c %c ) %i", c_pageGen, c_colorKeyLv1E
	},
	{
		"sort %s", c_pageGen, c_colorKeyLv1E, {
			"portal",
			"Sky",
			"Opaque",
			"Decal",
			"SeeThrough",
			"Banner",
			"Underwater",
			"Additive",
			"Nearest",
		}
	},
	{
		"sort %i", c_pageGen, c_colorKeyLv1E
	},
	{
		"deformVertexes wave %f %s %f %f %f %f", c_pageGen, c_colorKeyLv1E, {
			"sin",
			"triangle",
			"square",
			"sawtooth",
			"inversesawtooth",
		}
	},
	{
		"deformVertexes move %f %f %f %s %f %f %f %f", c_pageGen, c_colorKeyLv1E, {
			"sin",
			"triangle",
			"square",
			"sawtooth",
			"inversesawtooth",
		}
	},
	{
		"deformVertexes %s %f %f", c_pageGen, c_colorKeyLv1E, {
			"normal",
		}
	},
	{
		"deformVertexes %s %f %f %f", c_pageGen, c_colorKeyLv1E, {
			"bulge",
		}
	},
	{
		"deformVertexes %s", c_pageGen, c_colorKeyLv1E, {
			"autosprite2",
			"autosprite", //this last, so it doesn't take precendence, while matching longer version
		}
	},
	{
		"qer_editorImage %t", c_pageQER, c_colorKeyLv1
	},
	{
		"qer_trans %f", c_pageQER, c_colorKeyLv1
	},
	{
		"qer_alphaFunc %s %f", c_pageQER, c_colorKeyLv1, {
			"equal",
			"greater",
			"less",
			"gequal",
			"lequal",
		}
	},
	{
		"light %p", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_alphaGen const %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_colorGen const ( %c %c %c )", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_alphaMod %s ( %f %f %f )", c_pageGlob, c_colorKeyLv1, {
			"dotproduct",
			"dotproduct2",
		}
	},
	{
		"q3map_alphaMod %s ( %f %f %f %f %f )", c_pageGlob, c_colorKeyLv1, {
			"dotproductScale",
			"dotproduct2Scale",
		}
	},
	{
		"q3map_alphaMod %s %f", c_pageGlob, c_colorKeyLv1, {
			"scale",
			"set",
		}
	},
	{
		"q3map_alphaMod %s", c_pageGlob, c_colorKeyLv1, {
			"volume",
		}
	},
	{
		"q3map_colorMod %s ( %f %f %f )", c_pageGlob, c_colorKeyLv1, {
			"dotproduct",
			"dotproduct2",
		}
	},
	{
		"q3map_colorMod %s ( %f %f %f %f %f )", c_pageGlob, c_colorKeyLv1, {
			"dotproductScale",
			"dotproduct2Scale",
		}
	},
	{
		"q3map_colorMod %s ( %c %c %c )", c_pageGlob, c_colorKeyLv1, {
			"scale",
			"set",
		}
	},
	{
		"q3map_colorMod %s", c_pageGlob, c_colorKeyLv1, {
			"volume",
		}
	},
	{
		"q3map_backShader %p", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_backSplash %f %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_baseShader %p", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_bounceScale %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_clipModel", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_cloneShader %p", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_deprecateShader %p", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_flare %p", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_flareShader %p", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_floodLight %c %c %c %f %f %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_fogDir ( %f %f %f )", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_foliage %p %f %f %f %i", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_forceMeta", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_fur %i %f %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_globalTexture", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_indexed", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_invert", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_lightImage %t", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_lightmapAxis %s", c_pageGlob, c_colorKeyLv1, {
			"x",
			"y",
			"z",
		}
	},
	{
		"q3map_lightmapBrightness %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_lightmapFilterRadius %f %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_lightmapMergable", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_lightmapSampleOffset %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_lightmapSampleSize %i", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_lightmapSize %i %i", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_lightRGB %c %c %c", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_lightStyle %i", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_lightSubdivide %i", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_noClip", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_noDirty", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_noFast", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_noFog", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_nonPlanar", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_normalImage %t", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_noTJunc", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_noVertexLight", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_offset %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_remapShader %p", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_shadeAngle %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_skylight %f %i %f %f %i", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_skylight %f %i", c_pageGlob, c_colorKeyLv1 //this last, so it doesn't take precendence, while matching longer version
	},
	{
		"q3map_splotchFix", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_styleMarker2", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_styleMarker", c_pageGlob, c_colorKeyLv1 //this last, so it doesn't take precendence, while matching longer version
	},
	{
		"q3map_sun %c %c %c %f %f %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_sunExt %c %c %c %f %f %f %f %i", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_surfaceLight %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_surfaceModel %p %f %f %f %f %f %f %i", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_tcGen %s ( %f %f %f ) ( %f %f %f )", c_pageGlob, c_colorKeyLv1, {
			"vector",
			"ivector",
		}
	},
	{
		"q3map_tcMod %s %f", c_pageGlob, c_colorKeyLv1, {
			"rotate",
		}
	},
	{
		"q3map_tcMod %s %f %f", c_pageGlob, c_colorKeyLv1, {
			"scale",
			"translate",
			"shift",
			"offset",
		}
	},
	{
		"q3map_terrain", c_pageGlob, c_colorKeyLv1
	},
	{
		"q3map_tessSize %f", c_pageGlob, c_colorKeyLv1
	},
	{
		"tessSize %f", "q3map-global-directives.html#q3map_tessSize", c_colorKeyLv1
	},
	{
		"q3map_vertexScale %f", c_pageGlob, c_colorKeyLv1
	},
};

static const std::vector<ShaderFormat> g_shaderStageFormats{
	{
		"map %s", c_pageStage, c_colorKeyLv2, {
			"$lightmap", // these do not work for highlighting, $ is special
			"$whiteimage", // next rule highlights and this works for completion - acceptable
		}
	},
	{
		"map %t", c_pageStage, c_colorKeyLv2
	},
	{
		"clampMap %t", c_pageStage, c_colorKeyLv2
	},
	{
		"videoMap %p", c_pageStage, c_colorKeyLv2
	},
	{
		"animMap %f %t %t %t %t %t %t %t %t", c_pageStage, c_colorKeyLv2
	},
	{
		"blendFunc %s", c_pageStage, c_colorKeyLv2, {
			"add",
			"filter",
			"blend",
		}
	},
	{
		"blendFunc %s %s", c_pageStage, c_colorKeyLv2, {
			"GL_DST_COLOR", //fixme this only in src blend
			"GL_SRC_COLOR", //fixme this only in dst blend
			"GL_ONE_MINUS_DST_COLOR", //fixme this only in src blend
			"GL_ONE_MINUS_SRC_COLOR", //fixme this only in dst blend
			"GL_SRC_ALPHA",
			"GL_ONE_MINUS_SRC_ALPHA",
			"GL_ONE", //this last, so it doesn't take precendence, while matching longer version
			"GL_ZERO", //this last, so it doesn't take precendence, while matching longer version
		}
	},
	{
		"rgbGen %s", c_pageStage, c_colorKeyLv2, {
			"identityLighting",
			"identity", //this last, so it doesn't take precendence, while matching longer version
			"vertex",
			"oneMinusVertex",
			"exactVertex",
			"entity",
			"oneMinusEntity",
			"lightingDiffuse",
		}
	},
	{
		"rgbGen wave %s %f %f %f %f", c_pageStage, c_colorKeyLv2, {
			"sin",
			"triangle",
			"square",
			"sawtooth",
			"inversesawtooth",
			"noise",
		}
	},
	{
		"rgbGen const ( %c %c %c )", c_pageStage, c_colorKeyLv2
	},
	{
		"alphaGen %s", c_pageStage, c_colorKeyLv2, {
			"lightingSpecular",
			"entity",
			"oneMinusEntity",
			"vertex",
			"oneMinusVertex",
		}
	},
	{
		"alphaGen wave %s %f %f %f %f", c_pageStage, c_colorKeyLv2, {
			"sin",
			"triangle",
			"square",
			"sawtooth",
			"inversesawtooth",
		}
	},
	{
		"alphaGen %s %f", c_pageStage, c_colorKeyLv2, {
			"const",
			"portal",
		}
	},
	{
		"tcGen %s", c_pageStage, c_colorKeyLv2, {
			"base",
			"lightmap",
			"environment",
		}
	},
	{
		"tcGen vector ( %f %f %f ) ( %f %f %f )", c_pageStage, c_colorKeyLv2
	},
	{
		"tcMod rotate %f", c_pageStage, c_colorKeyLv2
	},
	{
		"tcMod %s %f %f", c_pageStage, c_colorKeyLv2, {
			"scale",
			"scroll",
		}
	},
	{
		"tcMod stretch %s %f %f %f %f", c_pageStage, c_colorKeyLv2, {
			"sin",
			"triangle",
			"square",
			"sawtooth",
			"inversesawtooth",
			"noise",
		}
	},
	{
		"tcMod transform %f %f %f %f %f %f", c_pageStage, c_colorKeyLv2
	},
	{
		"tcMod turb %f %f %f %f", c_pageStage, c_colorKeyLv2
	},
	{
		"depthFunc %s", c_pageStage, c_colorKeyLv2, {
			"equal",
			"lequal",
		}
	},
	{
		"depthWrite", c_pageStage, c_colorKeyLv2
	},
	{
		"detail", c_pageStage, c_colorKeyLv2
	},
	{
		"alphaFunc %s", c_pageStage, c_colorKeyLv2, {
			"GT0",
			"LT128",
			"GE128",
		}
	},
};

enum EShaderDepth
{
	eShaderDepth0 = 0, //shader names
	eShaderDepth1 = 1, //general directives
	eShaderDepth2 = 2, //stages
};

/// \brief Finds out what the parts of shader files are, line by line.
class ShaderParser
{
public:
	struct State ///< at the end of a line
	{
		int depth{ eShaderDepth0 };
		bool comment{}; ///< unclosed
	};
	/// \brief Gets the colours of the line; the last one is valid. c_colorColor3f: the text is a colour itself.
	using Paint = std::function<void( std::size_t begin, std::size_t end, const ui::Color& colour )>;

	/// \param shaderFormat receives what the line contains, null for nothing known
	static State parse( const std::string_view text, State state, const Paint& paint = {}, const ShaderFormat** shaderFormat = nullptr );
	/// \brief Whether \p text is one valid value for %f, %c or %i.
	static bool isNumber( const std::string_view text, bool integer ){
		return number( text, 0, integer ) == text.size() && !text.empty();
	}
private:
	struct Part
	{
		std::size_t begin, end;
		ui::Color colour;
	};
	static bool isSpace( char c ){
		return c == ' ' || ( c >= '\t' && c <= '\r' );
	}
	static std::size_t spaces( const std::string_view text, std::size_t at ){
		while( at < text.size() && isSpace( text[at] ) )
			++at;
		return at;
	}
	static std::size_t digits( const std::string_view text, std::size_t at ){
		while( at < text.size() && text[at] >= '0' && text[at] <= '9' )
			++at;
		return at;
	}
	/// \return end of the number, or \p at if there is none
	static std::size_t number( const std::string_view text, const std::size_t at, bool integer ){
		std::size_t begin = at;
		if( begin < text.size() && ( text[begin] == '+' || text[begin] == '-' ) )
			++begin;
		const std::size_t end = digits( text, begin );
		if( !integer && end < text.size() && text[end] == '.' ){
			if( const std::size_t fraction = digits( text, end + 1 ); fraction != end + 1 )
				return fraction;
		}
		return end != begin ? end : at;
	}
	/// \return end of a path, or \p at if there is none
	static std::size_t path( const std::string_view text, const std::size_t at ){
		std::size_t end = at;
		while( end < text.size() && !isSpace( text[end] ) && end - at < 63 )
			++end;
		return end;
	}
	static bool match( const ShaderFormat& format, const char* key, const std::string_view text, std::size_t at, std::vector<Part>& parts );
};

/// \brief Matches the rest \p key of the format with \p text from \p at.
bool ShaderParser::match( const ShaderFormat& format, const char* key, const std::string_view text, std::size_t at, std::vector<Part>& parts ){
	if( *key == '\0' ){
		return true;
	}
	if( *key == ' ' ){
		const std::size_t next = spaces( text, at );
		return next != at && match( format, key + 1, text, next, parts );
	}
	const auto next = [&]( const char *key, std::size_t end, const ui::Color& colour ){
		if( end == at ){
			return false;
		}
		parts.push_back( { at, end, colour } );
		if( match( format, key, text, end, parts ) ){
			return true;
		}
		parts.pop_back();
		return false;
	};
	if( string_equal_prefix( key, "%s" ) ){ // string
		if( format.values.empty() ){  // no predefined list = generic string
			std::size_t end = at;
			while( end < text.size() && !isSpace( text[end] ) )
				++end;
			return next( key + 2, end, format.valuesColor );
		}
		return std::ranges::any_of( format.values, [&]( const char *value ){
			const std::size_t length = strlen( value );
			return text.size() - at >= length && string_equal_nocase_n( text.data() + at, value, length ) && next( key + 2, at + length, format.valuesColor );
		} );
	}
	if( string_equal_prefix( key, "%t" ) ){ // texture path
		std::size_t end = path( text, at );
		if( string_equal_prefix_nocase( format.key, "animMap" ) ){ // special case... variable num of paths
			int count = end != at;
			for( std::size_t begin; begin = spaces( text, end ), begin != end && begin != text.size(); ++count )
				end = path( text, begin );
			return count > 1 && next( "", end, c_colorPath );
		}
		return next( key + 2, end, c_colorPath );
	}
	if( string_equal_prefix( key, "%p" ) ){ // generic path
		return next( key + 2, path( text, at ), c_colorPath );
	}
	if( string_equal_prefix( key, "%f" ) ){ // float
		return next( key + 2, number( text, at, false ), c_colorNumbers );
	}
	if( string_equal_prefix( key, "%c %c %c" ) ){ // color3f
		std::size_t end = at;
		for( int i = 0; i < 3; ++i ){
			const std::size_t begin = i == 0 ? end : spaces( text, end );
			if( i != 0 && begin == end )
				return false;
			end = number( text, begin, false );
			if( end == begin )
				return false;
		}
		return next( key + strlen( "%c %c %c" ), end, c_colorColor3f );
	}
	if( string_equal_prefix( key, "%i" ) ){ // int
		return next( key + 2, number( text, at, true ), c_colorNumbers );
	}
	if( *key == '(' || *key == ')' ){
		return at < text.size() && text[at] == *key && next( key + 1, at + 1, c_colorBrace );
	}
	// word
	const std::size_t length = strcspn( key, " " );
	return text.size() - at >= length && string_equal_nocase_n( text.data() + at, key, length ) && next( key + length, at + length, format.color );
}

ShaderParser::State ShaderParser::parse( const std::string_view text, State state, const Paint& paint, const ShaderFormat** shaderFormat ){
	std::size_t start = 0;
	const auto setFormat = [&]( std::size_t begin, std::size_t end, const ui::Color& colour ){
		if( paint )
			paint( begin, end, colour );
	};

	const auto parse_normal = [&]( const std::string_view str ){
		if( start >= str.size() )
			return;
		if( state.depth == eShaderDepth0 ){
			setFormat( start, str.size(), c_colorShaderName );
		}
		else if( ( state.depth == eShaderDepth1 || state.depth == eShaderDepth2 ) && ( paint || shaderFormat != nullptr ) ){
			for( const ShaderFormat& format : state.depth == eShaderDepth1 ? g_shaderGeneralFormats : g_shaderStageFormats ){
				std::vector<Part> parts;
				if( match( format, format.key, str, spaces( str, start ), parts ) ){
					for( const Part& part : parts )
						setFormat( part.begin, part.end, part.colour );
					if( shaderFormat != nullptr )
						*shaderFormat = &format;
					break;
				}
			}
		}
	};

	const auto parse_blocks = [&]( const std::string_view str ){
		while( start < str.size() ){
			const std::size_t brace = str.find_first_of( "{}", start );
			if( brace == str.npos ){
				parse_normal( str );
				start = str.size();
				break;
			}
			parse_normal( str.substr( 0, brace ) );
			const bool opening = str[brace] == '{';
			const int inner = opening ? ++state.depth : state.depth--;
			if( inner == eShaderDepth1 )
				setFormat( brace, brace + 1, c_colorBraceLv1 );
			else if( inner == eShaderDepth2 )
				setFormat( brace, brace + 1, c_colorBraceLv2 );
			start = brace + 1;
		}
	};

	/// \param from where the end may be
	const auto parse_block_comment = [&]( std::size_t from ){
		const std::size_t end = text.find( "*/", from );
		state.comment = end == text.npos;
		const std::size_t commentEnd = state.comment ? text.size() : end + 2;
		setFormat( start, commentEnd, c_colorComment );
		start = commentEnd;
	};

	if( shaderFormat != nullptr )
		*shaderFormat = nullptr;
	if( state.comment ) // prev line is unclosed multiline comment
		parse_block_comment( 0 );

	while( start < text.size() ){
		const std::size_t matchBlock = text.find( "/*", start );
		const std::size_t matchInline = text.find( "//", start );
		if( matchBlock < matchInline ){
			parse_blocks( text.substr( 0, matchBlock ) );
			start = matchBlock;
			parse_block_comment( start + 2 );
		}
		else if( matchInline < matchBlock ){
			parse_blocks( text.substr( 0, matchInline ) );
			setFormat( matchInline, text.size(), c_colorComment );
			start = text.size();
		}
		else{
			parse_blocks( text );
		}
	}
	return state;
}


class TexTree
{
public:
	struct Prefix{ const char *prefix; };
	struct Compare{
		using is_transparent = void;

		bool operator()( const TexTree& texTree, const TexTree& texTree2 ) const {
			return string_less_nocase( texTree.m_name.c_str(), texTree2.m_name.c_str() );
		}
		bool operator()( const TexTree& texTree, const char *name ) const {
			return string_less_nocase( texTree.m_name.c_str(), name );
		}
		bool operator()( const char *name, const TexTree& texTree ) const {
			return string_less_nocase( name, texTree.m_name.c_str() );
		}
		bool operator()( const TexTree& texTree, const Prefix prefix ) const {
			return string_compare_nocase_n( texTree.m_name.c_str(), prefix.prefix, strlen( prefix.prefix ) ) < 0;
		}
		bool operator()( const Prefix prefix, const TexTree& texTree ) const {
			return string_compare_nocase_n( texTree.m_name.c_str(), prefix.prefix, strlen( prefix.prefix ) ) > 0;
		}
		bool operator()( const TexTree& texTree, const StringRange range ) const {
			return string_compare_nocase_n( texTree.m_name.c_str(), range.data(), range.size() ) < 0;
		}
		bool operator()( const StringRange range, const TexTree& texTree ) const {
			return string_compare_nocase_n( texTree.m_name.c_str(), range.data(), range.size() ) > 0;
		}
	};

	const CopiedString m_name;
	TexTree() = default;
	TexTree( const StringRange range ) : m_name( range ){
	}
	TexTree( const char *name ) : m_name( name ){
	}
	mutable std::set<TexTree, Compare> m_children;
	void insert( const char* filepath ) const {
		if( const char* slash = strchr( filepath, '/' ) ){
			m_children.emplace( StringRange( filepath, slash ) ).first->insert( slash + 1 );
		}
		else{
			m_children.emplace( filepath );
		}
	}

	std::pair<decltype( m_children )::const_iterator, decltype( m_children )::const_iterator>
	find( const char *filepath ) const {
		if( const char* slash = strchr( filepath, '/' ) ){
			if( const auto it = m_children.find( StringRange( filepath, slash ) ); it != m_children.cend() ){
				return it->find( ++slash );
			}
			else{
				return { m_children.cend(), m_children.cend() };
			}
		}
		else{
			return m_children.equal_range( Prefix{ filepath } );
		}
	}

	bool isLeaf() const {
		return m_children.empty();
	}
};


/// \brief Proposes what can follow in a line of a shader.
class ShaderCompletion
{
	TexTree m_texTree;

	static bool isSpace( char c ){
		return c == ' ' || ( c >= '\t' && c <= '\r' );
	}
	static std::vector<std::string> split( const std::string_view text ){
		std::vector<std::string> words;
		for( std::size_t at = 0; at < text.size(); ){
			const std::size_t begin = std::find_if_not( text.begin() + at, text.end(), isSpace ) - text.begin();
			at = std::find_if( text.begin() + begin, text.end(), isSpace ) - text.begin();
			if( at != begin )
				words.emplace_back( text.substr( begin, at - begin ) );
		}
		return words;
	}
	void texTree_construct(){
		class LoadTexturesByTypeVisitor : public ImageModules::Visitor
		{
			const char* m_dirstring;
			TexTree& m_texTree;
			mutable StringOutputStream m_stringStream;
		public:
			void insert( const char *name ) const {
				m_texTree.insert( m_stringStream( m_dirstring, PathExtensionless( name ) ) );
			}
			typedef ConstMemberCaller<LoadTexturesByTypeVisitor, void(const char*), &LoadTexturesByTypeVisitor::insert> InsertCaller;
			LoadTexturesByTypeVisitor( const char* dirstring, TexTree& texTree ) :
				m_dirstring( dirstring ), m_texTree( texTree ), m_stringStream( 64 )
			{}
			void visit( const char* minor, const _QERPlugImageTable& table ) const override {
				GlobalFileSystem().forEachFile( m_dirstring, minor, InsertCaller( *this ), 99 );
			}
		};

		Radiant_getImageModules().foreachModule( LoadTexturesByTypeVisitor( "textures/", m_texTree ) );
		Radiant_getImageModules().foreachModule( LoadTexturesByTypeVisitor( "models/", m_texTree ) );
		Radiant_getImageModules().foreachModule( LoadTexturesByTypeVisitor( "env/", m_texTree ) );
	}
	auto texTree_find_completion( const char *path ){
		if( m_texTree.m_children.empty() )
			texTree_construct();

		return m_texTree.find( path );
	}
public:
	std::vector<std::string> list;
	std::size_t replaced{}; ///< number of characters before the cursor that are replaced by the chosen text

	/// \param text from the start of the line to the cursor
	/// \param depth at the end of the line
	void update( const std::string& text, const int depth ){
		list.clear();
		replaced = 0;
		const std::vector<std::string> line = split( text );
		if( line.empty() )
			return;
		const auto list_push = [this]( const std::string& string ){
			if( std::ranges::none_of( list, [&string]( const std::string& other ){ return string_equal_nocase( other.c_str(), string.c_str() ); } ) )
				list.push_back( string );
		};
		const auto starts_with = []( const std::string& string, const std::string& prefix ){
			return string_equal_nocase_n( string.c_str(), prefix.c_str(), prefix.size() );
		};

		const bool wordEnded = isSpace( text.back() );
		if( depth == eShaderDepth1 && line.back() == "{" ){
			for( const auto& shader : c_shaderTemplates )
				list.push_back( shader.name );
		}
		else if( depth == eShaderDepth1 || depth == eShaderDepth2 ){
			const auto& shaderFormats = ( depth == eShaderDepth1 )? g_shaderGeneralFormats : g_shaderStageFormats;
			for( const auto& format : shaderFormats ){
				const std::vector<std::string> tokens = split( format.key );
				if( line.size() > tokens.size() ) // line too long, nothing to match
					continue;
				for( std::size_t i = 0; i < line.size(); ++i ){
					const std::string& word = line[i];
					const std::string& token = tokens[i];

					const auto complete_tex_path = [&]( const char *path ){
						const auto range = texTree_find_completion( path );
						for( auto it = range.first; it != range.second; ++it ){
							std::string str( it->m_name.c_str() );
							if( it->isLeaf() ){
								str += ".tga";
								if( i + 1 < tokens.size() ) // there is next token, add space
									str += ' ';
							}
							else{
								str += '/';
							}
							list_push( str );
						}
					};

					const auto push_next_token = [&](){
						++i; // advance to the next token
						const auto push_token = [&]( std::string token ){
							if( i + 1 < tokens.size() ) // there is next token, add space
								token += ' ';
							if( text.back() != ' ' ) // no space after matched word, add one
								token.insert( 0, 1, ' ' );
							list_push( token );
						};
						if( i < tokens.size() ){ // token is available
							if( tokens[i] == "%s" ){
								for( const auto *value : format.values ){
									push_token( value );
								}
							}
							else if( tokens[i] == "%f" || tokens[i] == "%c" ){
								push_token( ".0" );
							}
							else if( tokens[i] == "%i" ){
								push_token( "1" );
							}
							else if( tokens[i] == "%t" ){
								if( wordEnded )
									complete_tex_path( "" );
							}
							else if( tokens[i] == "%p" ){
								push_token( "textures/" ); // isn't textures/ every time, but mostly
							}
							else{
								push_token( tokens[i] );
							}
						}
					};

					const auto values_contain = [&]( const std::string& string ){
						return std::ranges::any_of( format.values, [&string]( const char *value ){
							return string_equal_nocase( string.c_str(), value );
						} );
					};

					if( i == line.size() - 1 ){ // last word, partial match is okay
						if( token == "%s" ){
							if( values_contain( word ) ){ // exact match, grab next token
								push_next_token();
							}
							else if( !wordEnded ){ // partial match
								for( const auto *v : format.values ){
									std::string value( v );
									if( starts_with( value, word ) ){
										if( i + 1 < tokens.size() ) // there is next token, add space
											value += ' ';
										replaced = word.size();
										list_push( value );
									}
								}
							}
						}
						else if( token == "%f" || token == "%c" ){
							if( ShaderParser::isNumber( word, false ) )
								push_next_token();
						}
						else if( token == "%i" ){
							if( ShaderParser::isNumber( word, true ) )
								push_next_token();
						}
						else if( token == "%t" ){ //any string is fine
							if( wordEnded ){
								push_next_token();
							}
							else{
								complete_tex_path( word.c_str() );
								if( !list.empty() )
									replaced = word.size() - ( word.rfind( '/' ) + 1 ); // npos + 1 is 0
							}
						}
						else if( token == "%p" ){ //any string is fine
							push_next_token();
						}
						else if( string_equal_nocase( token.c_str(), word.c_str() ) ){ // exact match, grab next token
							push_next_token();
						}
						else if( starts_with( token, word ) ){ // partial match
							if( !wordEnded ){
								replaced = word.size();
								if( i + 1 < tokens.size() ) // there is next token, add space
									list_push( token + ' ' );
								else
									list_push( token );
							}
						}
					}
					else{ // midway, want exact match
						if( token == "%s" ){
							if( values_contain( word ) )
								continue;
						}
						else if( token == "%f" || token == "%c" ){
							if( ShaderParser::isNumber( word, false ) )
								continue;
						}
						else if( token == "%i" ){
							if( ShaderParser::isNumber( word, true ) )
								continue;
						}
						else if( token == "%t" || token == "%p" ){
							continue; //any string is fine
						}
						else if( string_equal_nocase( token.c_str(), word.c_str() ) ){
							continue;
						}
						break; // no match
					}
				}
			}
		}
		if( list.size() > 3 ){ // try to find long enough common prefix to reduce typing
			std::size_t len = list[0].size();
			for( const std::string& string : list ){
				std::size_t same = 0;
				while( same < std::min( len, string.size() ) && std::tolower( list[0][same] ) == std::tolower( string[same] ) )
					++same;
				len = same;
			}
			const std::size_t postSlashId = line.back().rfind( '/' ) + 1; // npos + 1 is 0
			if( len >= line.back().size() - postSlashId + 2 ){ // two or more chars may be completed, cool
				std::string prefix = list[0].substr( 0, len );
				list = { prefix };
			}
		}
	}
};

/// \brief Window with a shader file.
class TextEditor final : public ToolWindow
{
	ui::Editor m_editor;
	std::string m_saved; ///< text of the file
	bool m_modified{};
	bool m_editable{};
	unsigned m_revision{};
	CopiedString m_filename;
	std::vector<ShaderParser::State> m_states; ///< at the end of each line

	std::string m_search;
	bool m_focusEditor{}, m_focusSearch{};
	int m_scrollToCursor{};
	bool m_escape{};

	ShaderCompletion m_completion;
	int m_completionIndex{};
	std::size_t m_completionCursor{};

	std::string m_linkCaption, m_link;
	std::size_t m_linkCursor{};

	ui::TextEdit& edit(){
		return m_editor.edit;
	}
	void textChanged(){
		m_revision = edit().revision();
		m_modified = edit().text() != m_saved;
		title = ( m_modified ? "*" : "" ) + std::string( m_filename.c_str() );
		m_states.resize( edit().lineCount() );
		ShaderParser::State state;
		for( int i = 0; i < edit().lineCount(); ++i )
			m_states[i] = state = ShaderParser::parse( edit().line( i ), state );
	}
	void highlight( int line, std::vector<ui::Editor::Span>& spans ){
		if( line >= int( m_states.size() ) ) // changed right now, drawn again with the new states
			return;
		const std::string_view text = edit().line( line );
		ShaderParser::parse( text, line == 0 ? ShaderParser::State() : m_states[line - 1], [&]( std::size_t begin, std::size_t end, const ui::Color& colour ){
			if( colour.a != 0 ){
				spans.push_back( { begin, end, colour } );
				return;
			}
			// c_colorColor3f
			Vector3 clr( 0 );
			string_parse_colour( std::string( text.substr( begin, end - begin ) ).c_str(), clr );
			if( const auto max = vector3_max_component( clr ); max > 0 ) // normalise color
				clr /= max;
			const auto component = []( float value ){
				return int( std::clamp( value, 0.f, 1.f ) * 255 + .5f );
			};
			const int red = component( clr[0] ), green = component( clr[1] ), blue = component( clr[2] );
			spans.push_back( { begin, end, ui::rgb( 255 - red, 255 - green, 255 - blue ), ui::rgb( red, green, blue ) } );
		} );
	}
	void updateCompletion(){
		const int line = edit().lineAt( edit().cursor() );
		m_completion.update( edit().text().substr( edit().lineStart( line ), edit().cursor() - edit().lineStart( line ) ), m_states[line].depth );
		m_completionIndex = 0;
		m_completionCursor = edit().cursor();
	}
	void insertCompletion( const std::string str ){
		const std::size_t cursor = edit().cursor();
		edit().select( cursor - m_completion.replaced, cursor );
		for( const auto& shader : c_shaderTemplates ){
			if( shader.name == str ){
				edit().insert( shader.text );
				return;
			}
		}
		edit().insert( str );
	}
	/// \brief Finds the page of the manual about the line with the cursor.
	void updateLink(){
		m_linkCursor = edit().cursor();
		m_linkCaption.clear();
		const int line = edit().lineAt( edit().cursor() );
		const std::string_view text = edit().line( line );
		const ShaderFormat *shaderFormat = nullptr;
		ShaderParser::parse( text, line == 0 ? ShaderParser::State() : m_states[line - 1], {}, &shaderFormat );
		if( shaderFormat == nullptr )
			return;
		const auto wordCharacter = []( char c ){
			return std::isalnum( static_cast<unsigned char>( c ) ) || c == '_';
		};
		std::string page( shaderFormat->page );
		if( page.back() == '#' ){ // no explicit id, id = 1st word
			for( const char *c = shaderFormat->key; wordCharacter( *c ); ++c )
				page += *c;
		}
		else if( page.back() == '$' ){ // no explicit id, id = one of values
			page.back() = '#';
			for( const auto *value : shaderFormat->values ){
				const std::size_t at = text.find( value ), end = at + strlen( value );
				if( at != text.npos && ( at == 0 || !wordCharacter( text[at - 1] ) ) && ( end == text.size() || !wordCharacter( text[end] ) ) ){
					page += value;
					break;
				}
			}
		}
		m_linkCaption = page;
		m_link = StringStream( "file://", AppPath_get()[0] == '/' ? "" : "/", AppPath_get(), "docs/shaderManual/", page.c_str() ).c_str();
	}

	void search( bool reverse = false ){
		edit().find( m_search, reverse );
	}

	// each of these is one step for undo

	void cutLine( const ui::Clipboard& clipboard ){
		const int line = edit().lineAt( edit().cursor() );
		const std::size_t begin = edit().lineStart( line ), end = begin + edit().line( line ).size();
		if( line + 1 < edit().lineCount() )
			edit().select( begin, end + 1 );
		else if( line > 0 ) //no next line, yes prev line
			edit().select( begin - 1, end );
		else //single line left
			edit().select( begin, end );
		clipboard.set( edit().selected() );
		edit().insert( {} );
	}
	void copyLine( const ui::Clipboard& clipboard ){
		const int line = edit().lineAt( edit().cursor() );
		clipboard.set( std::string( edit().line( line ) ) + ( line + 1 < edit().lineCount() ? "\n" : "" ) );
	}
	void replaceLines( std::size_t begin, std::size_t end, const std::string& text, std::size_t selectionBegin, std::size_t selectionEnd ){
		edit().select( begin, end );
		edit().insert( text );
		edit().select( selectionBegin, selectionEnd );
	}
	void moveLinesDown(){
		const std::string& text = edit().text();
		const std::size_t begin = edit().lineStart( edit().lineAt( edit().selectionBegin() ) );
		std::size_t end = edit().selectionEnd();
		if( const int line = edit().lineAt( end ); !edit().hasSelection() || end != edit().lineStart( line ) ){
			if( line + 1 == edit().lineCount() ) // ensure there is next line
				return;
			end = edit().lineStart( line + 1 );
		}
		const int next = edit().lineAt( end );
		const std::string nextLine( edit().line( next ) );
		std::string block = text.substr( begin, end - begin );
		if( next + 1 < edit().lineCount() ){
			replaceLines( begin, end + nextLine.size() + 1, nextLine + '\n' + block, begin + nextLine.size() + 1, begin + nextLine.size() + 1 + block.size() );
		}
		else{
			block.pop_back(); // the line break is needed in front of it
			replaceLines( begin, end + nextLine.size(), nextLine + '\n' + block, begin + nextLine.size() + 1, begin + nextLine.size() + 1 + block.size() );
		}
	}
	void moveLinesUp(){
		const std::string& text = edit().text();
		const int first = edit().lineAt( edit().selectionBegin() );
		if( first == 0 ) // ensure there is prev line
			return;
		const std::size_t begin = edit().lineStart( first ), previous = edit().lineStart( first - 1 );
		std::size_t end = edit().selectionEnd();
		const int last = edit().lineAt( end );
		if( edit().hasSelection() && end == edit().lineStart( last ) )
			--end; // without trailing line break
		else // select line to the end
			end = edit().lineStart( last ) + edit().line( last ).size();
		const std::string previousLine( edit().line( first - 1 ) );
		const std::string block = text.substr( begin, end - begin );
		replaceLines( previous, end, block + '\n' + previousLine, previous, previous + block.size() + 1 );
	}
	void duplicate(){
		const std::size_t cursor = edit().cursor(), begin = edit().selectionBegin(), end = edit().selectionEnd();
		if( begin != end ){
			const std::string text = edit().selected();
			edit().setCursor( begin );
			edit().insert( text );
			edit().select( begin + text.size(), end + text.size() );
		}
		else{
			const int line = edit().lineAt( cursor );
			const std::string text = std::string( edit().line( line ) ) + '\n';
			edit().setCursor( edit().lineStart( line ) );
			edit().insert( text );
			edit().setCursor( cursor + text.size() );
		}
	}

	/// \brief Handles what the text editor of the interface doesn't know, before it sees the events.
	void editorEvents( ui::Ui& ui ){
		const bool completing = !m_completion.list.empty();
		for( ui::Event& event : ui.events() ){
			if( event.consumed )
				continue;
			if( event.type == ui::Event::Text ){
				event.consumed = !m_editable;
				continue;
			}
			if( event.type != ui::Event::KeyDown )
				continue;
			const std::uint16_t code = event.key.code;
			const std::uint8_t mods = event.key.mods & ~ui::ModKeypad;
			bool used = true;
			if( completing && !m_completion.list.empty() && mods == 0 && ( code == ui::KeyDown || code == ui::KeyUp ) ){
				const int count = int( m_completion.list.size() );
				m_completionIndex = ( m_completionIndex + ( code == ui::KeyDown ? 1 : count - 1 ) ) % count;
			}
			else if( completing && !m_completion.list.empty() && mods == 0 && ( code == ui::KeyReturn || code == ui::KeyEnter || code == ui::KeyTab ) )
				insertCompletion( m_completion.list[m_completionIndex] );
			else if( completing && code == ui::KeyEscape )
				m_completion.list.clear();
			else if( mods == ui::ModCtrl && code == 'C' && !edit().hasSelection() )
				copyLine( ui.clipboard );
			else if( !m_editable ) // whatever would change the text
				used = code == ui::KeyBackspace || code == ui::KeyDelete || code == ui::KeyReturn || code == ui::KeyEnter || code == ui::KeyTab
				    || ( ( mods & ui::ModCtrl ) && ( code == 'X' || code == 'V' || code == 'Z' || code == 'Y' || code == 'D' ) )
				    || ( mods == ui::ModAlt && ( code == ui::KeyUp || code == ui::KeyDown ) );
			else if( mods == ui::ModCtrl && code == 'X' && !edit().hasSelection() )
				cutLine( ui.clipboard );
			else if( mods == ui::ModAlt && code == ui::KeyDown )
				moveLinesDown();
			else if( mods == ui::ModAlt && code == ui::KeyUp )
				moveLinesUp();
			else if( mods == ui::ModCtrl && code == 'D' )
				duplicate();
			else
				used = false;
			event.consumed = used;
		}
	}
	/// \brief Keys that work in the whole window.
	void windowKeys( ui::Ui& ui ){
		if( ui.keyPressed( { 'S', ui::ModCtrl } ) ){
			if( m_modified )
				ui.post( [this]{ editor_save(); } );
		}
		if( ui.keyPressed( { 'F', ui::ModCtrl } ) ){
			if( edit().hasSelection() )
				m_search = edit().selected();
			m_focusSearch = true;
			ui.requestRedraw();
		}
		if( ui.keyPressed( { ui::KeyF1 + 2 } ) || ui.keyPressed( { 'G', ui::ModCtrl } ) )
			search();
		if( ui.keyPressed( { ui::KeyF1 + 2, ui::ModShift } ) || ui.keyPressed( { 'G', ui::ModCtrl | ui::ModShift } ) )
			search( true );
	}
	/// \param line place of the line with the cursor, up to the cursor
	void buildCompletion( ui::Ui& ui, const ui::Id editorId, const ui::Rect& line ){
		const ui::Id popup = editorId ^ 0x5b9e33d1;
		if( m_completion.list.empty() ){
			if( ui.isPopupOpen( popup ) )
				ui.closeSubPopups();
			return;
		}
		if( !ui.isPopupOpen( popup ) )
			ui.openPopup( popup, line );
		if( !ui.beginPopup( popup, ui.px( 80 ) ) )
			return;
		constexpr int c_rows = 12;
		const int count = int( m_completion.list.size() );
		const int first = std::clamp( m_completionIndex - c_rows / 2, 0, std::max( 0, count - c_rows ) );
		int clicked = -1;
		for( int i = first; i < std::min( count, first + c_rows ); ++i ){
			ui::row( ui, { -1 } );
			const ui::Rect item = ui::next( ui );
			ui.popupContentWidth( ui.font().width( m_completion.list[i] ) + ui.px( 12 ) );
			if( mu_mouse_over( &ui.mu(), item ) ){
				ui.drawRect( item, ui.theme().buttonHover );
				if( ui.mu().mouse_pressed == ui::MouseLeft )
					clicked = i;
			}
			if( i == m_completionIndex )
				ui.drawRect( item, ui.theme().selection );
			ui.drawText( { item.x + ui.px( 5 ), item.y, item.w - ui.px( 10 ), item.h }, m_completion.list[i], ui.theme().text );
		}
		ui.endPopup();
		if( clicked >= 0 ){
			insertCompletion( m_completion.list[clicked] );
			m_focusEditor = true;
			ui.requestRedraw();
		}
	}
	void buildSearch( ui::Ui& ui, const ui::Rect& rect ){
		const ui::Id id = ui.id( "!search" );
		if( ui.field.id == id ){
			windowKeys( ui );
			if( !m_search.empty() )
				for( ui::Event& event : ui.events() ){
					if( event.type != ui::Event::KeyDown || event.consumed )
						continue;
					const bool enter = event.key.code == ui::KeyReturn || event.key.code == ui::KeyEnter;
					if( enter || event.key.code == ui::KeyUp || event.key.code == ui::KeyDown ){
						event.consumed = true;
						search( event.key.code == ui::KeyUp || ( enter && ( event.key.mods & ( ui::ModCtrl | ui::ModShift ) ) ) );
					}
				}
		}
		if( std::exchange( m_focusSearch, false ) )
			ui.field.focusNext = true;
		mu_layout_set_next( &ui.mu(), rect, 0 );
		if( ui::textField( ui, "!search", m_search ) & ui::Changed ){
			// when typing, we do not want jumping to next occurence on each letter input, set cursor to selection start
			edit().setCursor( edit().selectionBegin() );
			search();
			ui.requestRedraw();
		}
	}
	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		m_escape = std::ranges::any_of( ui.events(), []( const ui::Event& event ){ return event.type == ui::Event::KeyDown && event.key.code == ui::KeyEscape; } );

		ui::Rect area = rect;
		ui::Rect bar = ui::cutBottom( area, ui.px( 30 ) );

		mu_Context& mu = ui.mu();
		mu_push_id( &mu, "!shader", 7 );
		const ui::Id editorId = ui.id( "!text" );
		if( std::exchange( m_focusEditor, false ) )
			mu_set_focus( &mu, editorId );
		if( mu.mouse_pressed == ui::MouseRight )
			m_completion.list.clear(); // makes place for the menu
		m_editor.readOnly = !m_editable;
		if( mu.focus == editorId ){
			windowKeys( ui );
			editorEvents( ui );
		}
		else if( mu.mouse_pressed != 0 && !ui.popupOpen() ){
			m_completion.list.clear();
		}
		mu_Container& container = *mu_get_container( &mu, "!lines" );
		mu_pop_id( &mu );

		ui::textEditor( ui, "!shader", area, m_editor );

		if( m_revision != edit().revision() ){
			textChanged();
			updateCompletion();
			updateLink();
			ui.requestRedraw();
		}
		else{
			if( m_completionCursor != edit().cursor() )
				m_completion.list.clear();
			if( m_linkCursor != edit().cursor() ){
				updateLink();
				ui.requestRedraw();
			}
		}
		if( m_scrollToCursor != 0 ){ // needs the size of the content, which is known after the first time
			--m_scrollToCursor;
			container.scroll.y = std::max( 0, edit().lineAt( edit().cursor() ) - 1 ) * m_editor.cursor.h;
			ui.requestRedraw();
		}
		buildCompletion( ui, editorId, m_editor.cursor );

		bar = ui::inset( bar, ui.px( 3 ) );
		mu_layout_set_next( &mu, ui::cutLeft( bar, ui.px( 80 ) ), 0 );
		if( ui::button( ui, "Save", m_modified ) )
			ui.post( [this]{ editor_save(); } );
		ui::cutLeft( bar, ui.px( 8 ) );
		buildSearch( ui, ui::cutRight( bar, std::min( ui.px( 190 ), bar.w / 2 ) ) );
		ui.drawIcon( ui::cutRight( bar, ui.px( 24 ) ), "search.png", ui.px( 16 ) );
		if( !m_linkCaption.empty() ){
			const ui::Id id = ui.id( "!link" );
			bar.w = std::min( bar.w, ui.font().width( m_linkCaption ) );
			mu_update_control( &mu, id, bar, 0 );
			ui.drawText( bar, m_linkCaption, ui.theme().accent );
			if( mu.hover == id ){
				ui.drawRect( { bar.x, bar.y + ( bar.h + ui.font().height() ) / 2, bar.w, std::max( 1, ui.px( 1 ) ) }, ui.theme().accent );
				shell::globalShell().setCursor( shell::Shell::Cursor::Pointing );
			}
			if( ui.pressed( id ) )
				ui.post( [this]{ OpenURL( m_link.c_str() ); } );
		}
	}
	void close() override {
		if( std::exchange( m_escape, false ) ) // it is for the completion and the search
			return;
		if( ensure_saved() )
			hide();
	}
	void editor_save(){
		FILE *f = fopen( m_filename.c_str(), "wt" );

		if ( f == nullptr ) {
			globalErrorStream() << "Error saving file" << Quoted( m_filename ) << '\n';
			return;
		}

		fwrite( edit().text().data(), 1, edit().text().size(), f );
		fclose( f );

		m_saved = edit().text();
		textChanged();
		shell::globalShell().ui().requestRedraw();
	}
	// returns true, if document modifications got saved or user decided to discard them
	bool ensure_saved(){
		if( m_modified ) {
			const auto ret = message_box( "Document has been modified.\nSave it?", "Save", EMessageBoxType::Question,
				EMessageBoxReturn::eIDYES | EMessageBoxReturn::eIDNO | EMessageBoxReturn::eIDCANCEL );
			if( ret == EMessageBoxReturn::eIDYES ){
				editor_save();
			}
			else if( ret == EMessageBoxReturn::eIDNO ){ // discard changes
				m_modified = false; // avoid messagebox on next opening
			}
			else if( ret == EMessageBoxReturn::eIDCANCEL ){
				return false;
			}
		}
		return true;
	}
	void findShader( const char* shaderName ){
		const auto starts = []( const std::string_view line ){
			return std::ranges::find_if_not( line, []( char c ){ return std::isspace( static_cast<unsigned char>( c ) ); } ) - line.begin();
		};
		const std::string name( shaderName );
		int found = -1;
		for( int i = 0; i < edit().lineCount(); ++i ){
			const std::string line( edit().line( i ).substr( starts( edit().line( i ) ) ) );
			if( found < 0 ){
				if( string_equal_nocase( line.c_str(), name.c_str() ) || string_equal_nocase( line.c_str(), ( name + ":q3map" ).c_str() ) )
					found = i;
			}
			else if( !line.empty() && line[0] == '{' ){
				edit().select( edit().lineStart( found ), edit().lineStart( found ) + edit().line( found ).size() );
				break;
			}
		}
	}
public:
	TextEditor() : ToolWindow( "!shaderEditor", "", { 300, 40, 550, 700 } ){
		m_editor.text = c_colorForeground;
		m_editor.background = c_colorBackground;
		m_editor.highlight = [this]( int line, std::vector<ui::Editor::Span>& spans ){ highlight( line, spans ); };
	}
	void DoGtkTextEditor( const char* text, const char* shaderName, const char* filename, const bool editable ){
		if( !ensure_saved() )
			return;

		m_filename = filename;
		m_editable = editable;
		edit().reset( text );
		m_saved = edit().text(); // without \r
		textChanged();
		m_completion.list.clear();

		show();
		findShader( shaderName );
		m_completionCursor = edit().cursor();
		updateLink();
		m_scrollToCursor = 2;
		m_focusEditor = true;
	}
};

static TextEditor g_textEditor;

CopiedString g_TextEditor_editorCommand;

#include "ifilesystem.h"
#include "iarchive.h"
#include "idatastream.h"

void DoShaderView( const char *shaderFileName, const char *shaderName, bool external_editor ){
	const char* pathRoot = GlobalFileSystem().findFile( shaderFileName );
	const bool pathEmpty = string_empty( pathRoot );
	const bool pathIsDir = !pathEmpty && file_is_directory( pathRoot );

	const auto pathFull = StringStream( pathRoot, ( pathIsDir? "" : "::" ), shaderFileName );

	if( pathEmpty ){
		globalErrorStream() << "Failed to load shader file " << shaderFileName << '\n';
	}
	else if( external_editor && pathIsDir ){
		if( g_TextEditor_editorCommand.empty() ){
#ifdef WIN32
			OpenURL( pathFull ); // with the program that is registered for the type
#else
			globalWarningStream() << "Failed to open " << SingleQuoted( pathFull ) << "\nSet Shader Editor Command in preferences\n";
#endif
		}
		else{
			auto command = StringStream( g_TextEditor_editorCommand, ' ', Quoted( pathFull ) );
			globalOutputStream() << "Launching: " << command << '\n';
			// note: linux does not return false if the command failed so it will assume success
			if ( !Q_Exec( 0, command.c_str(), 0, true, false ) )
				globalErrorStream() << "Failed to execute " << command << '\n';
		}
	}
	else if( ArchiveFile* file = GlobalFileSystem().openFile( shaderFileName ) ){
		const std::size_t size = file->size();
		char* text = ( char* )malloc( size + 1 );
		file->getInputStream().read( ( InputStream::byte_type* )text, size );
		text[size] = 0;
		file->release();

		g_textEditor.DoGtkTextEditor( text, shaderName, pathFull, pathIsDir );
		free( text );
	}
}
