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

#include "commands.h"

#include "debugging/debugging.h"

#include <map>
#include "versionlib.h"
#include "gtkutil/accelerator.h"
#include "gtkmisc.h"
#include "mainframe.h"
#include "shell/shell.h"
#include "string/string.h"

#include <algorithm>
#include <fstream>

struct ShortcutValue{
	Accelerator accelerator;
	const Accelerator accelerator_default;
	int type; // 0 = !isRegistered, 1 = command, 2 = toggle
	ShortcutValue( const Accelerator& a ) : accelerator( a ), accelerator_default( a ), type( 0 ){
	}
};
typedef std::map<CopiedString, ShortcutValue> Shortcuts;

Shortcuts g_shortcuts;

const Accelerator& GlobalShortcuts_insert( const char* name, const Accelerator& accelerator ){
	return ( *g_shortcuts.insert( Shortcuts::value_type( name, ShortcutValue( accelerator ) ) ).first ).second.accelerator;
}

template<typename Functor>
void GlobalShortcuts_foreach( Functor& functor ){
	for ( auto& [name, shortcut] : g_shortcuts )
		functor( name.c_str(), shortcut.accelerator );
}

void GlobalShortcuts_register( const char* name, int type ){
	Shortcuts::iterator i = g_shortcuts.find( name );
	if ( i != g_shortcuts.end() ) {
		( *i ).second.type = type;
	}
}

void GlobalShortcuts_reportUnregistered(){
	for ( const auto& [name, shortcut] : g_shortcuts )
		if ( !shortcut.accelerator.isEmpty() && shortcut.type == 0 )
			globalWarningStream() << "shortcut not registered: " << name << '\n';
}

typedef std::map<CopiedString, Command> Commands;

Commands g_commands;

void GlobalCommands_insert( const char* name, const Callback<void()>& callback, const Accelerator& accelerator ){
	bool added = g_commands.insert( Commands::value_type( name, Command( callback, GlobalShortcuts_insert( name, accelerator ) ) ) ).second;
	ASSERT_MESSAGE( added, "command already registered: " << Quoted( name ) );
}

const Command& GlobalCommands_find( const char* command ){
	Commands::iterator i = g_commands.find( command );
	ASSERT_MESSAGE( i != g_commands.end(), "failed to lookup command " << Quoted( command ) );
	return ( *i ).second;
}

const Command* GlobalCommands_tryFind( const char* command ){
	const auto i = g_commands.find( command );
	return i == g_commands.end() ? nullptr : &i->second;
}

typedef std::map<CopiedString, Toggle> Toggles;


Toggles g_toggles;

void GlobalToggles_insert( const char* name, const Callback<void()>& callback, const BoolExportCallback& exportCallback, const Accelerator& accelerator ){
	bool added = g_toggles.insert( Toggles::value_type( name, Toggle( callback, GlobalShortcuts_insert( name, accelerator ), exportCallback ) ) ).second;
	ASSERT_MESSAGE( added, "toggle already registered: " << Quoted( name ) );
}
const Toggle& GlobalToggles_find( const char* name ){
	Toggles::iterator i = g_toggles.find( name );
	ASSERT_MESSAGE( i != g_toggles.end(), "failed to lookup toggle " << Quoted( name ) );
	return ( *i ).second;
}

const Toggle* GlobalToggles_tryFind( const char* name ){
	const auto i = g_toggles.find( name );
	return i == g_toggles.end() ? nullptr : &i->second;
}

typedef std::map<CopiedString, KeyEvent> KeyEvents;


KeyEvents g_keyEvents;

void GlobalKeyEvents_insert( const char* name, const Callback<void()>& keyDown, const Callback<void()>& keyUp, const Accelerator& accelerator ){
	bool added = g_keyEvents.insert( KeyEvents::value_type( name, KeyEvent( GlobalShortcuts_insert( name, accelerator ), keyDown, keyUp ) ) ).second;
	ASSERT_MESSAGE( added, "command already registered: " << Quoted( name ) );
}
const KeyEvent& GlobalKeyEvents_find( const char* name ){
	KeyEvents::iterator i = g_keyEvents.find( name );
	ASSERT_MESSAGE( i != g_keyEvents.end(), "failed to lookup keyEvent " << Quoted( name ) );
	return ( *i ).second;
}




#include "stream/textfilestream.h"
#include "stream/stringstream.h"

#include "profile/profile2.h"

static void disconnect_accelerator( const char *name ){
	Shortcuts::iterator i = g_shortcuts.find( name );
	if ( i != g_shortcuts.end() ) {
		switch ( ( *i ).second.type )
		{
		case 1:
			// command
			command_disconnect_accelerator( name );
			break;
		case 2:
			// toggle
			toggle_remove_accelerator( name );
			break;
		}
	}
}

static void connect_accelerator( const char *name ){
	Shortcuts::iterator i = g_shortcuts.find( name );
	if ( i != g_shortcuts.end() ) {
		switch ( ( *i ).second.type )
		{
		case 1:
			// command
			command_connect_accelerator( name );
			break;
		case 2:
			// toggle
			toggle_add_accelerator( name );
			break;
		}
	}
}

/// \brief Values of shortcuts.ini that are not understood. They are kept until the shortcut is changed.
static std::map<CopiedString, CopiedString> g_unknownKeys;

/// \brief Entries of shortcuts.ini without a command.
static std::map<CopiedString, CopiedString> g_otherShortcuts;

static void shortcut_set( const char* name, ShortcutValue& shortcut, const Accelerator& accelerator ){
	// clear the ACTUAL accelerator first
	disconnect_accelerator( name );
	shortcut.accelerator = accelerator;
	g_unknownKeys.erase( name );
	if ( accelerator.valid() ) {
		// set the ACTUAL accelerator too!
		connect_accelerator( name );
	}
}

// note: ideally this should also consider some shortcuts being KeyEvent and thus enabled by occasion
// so technically they do not definitely clash with Command/Toggle with the same shortcut
/// \brief Asks what to do with other commands that have the same key.
/// \return false if cancelled
static bool shortcut_verifyNotTaken( const char* commandName, const Accelerator& accelerator ){
	constexpr const char* buttons[] = { "Yes", "No", "Cancel" };
	for ( auto& [ name, shortcut ] : g_shortcuts )
	{
		if ( !accelerator.valid() || !( shortcut.accelerator == accelerator ) || string_equal( name.c_str(), commandName ) ) {
			continue;
		}
		const auto msg = StringStream( "The command ", name, " is already assigned to the key ", accelerator, ".\n\n",
		                               "Do you want to unassign ", name, " first?" );
		const int answer = ui::messageBox( shell::globalShell().ui(), "Key already used", msg.c_str(), buttons );
		if ( answer == 0 ) {
			shortcut_set( name.c_str(), shortcut, {} );
		}
		else if ( answer != 1 ) { // aborted
			return false;
		}
		// No: keep duplicate key
	}
	return true;
}

static bool is_modifier( uint16_t code ){
	return code == ui::KeyShift || code == ui::KeyControl || code == ui::KeyAlt || code == ui::KeyMeta;
}

class CommandListDialog
{
	std::string m_commandFilter, m_keyFilter;
	std::vector<Shortcuts::value_type*> m_rows;
	bool m_filter{ true }; // the rows have to be found again
	int m_sorted{}; // column
	bool m_descending{};
	int m_selected{ -1 };
	Shortcuts::value_type* m_edited{}; // waits for its new key

	void filter(){
		const Shortcuts::value_type* selected = current();
		const auto contains = []( const std::string& text, const std::string& part ){
			return std::ranges::search( text, part, []( char a, char b ){ return tolower( static_cast<unsigned char>( a ) ) == tolower( static_cast<unsigned char>( b ) ); } ).begin() != text.end() || part.empty();
		};
		m_rows.clear();
		for ( auto& row : g_shortcuts )
			if ( contains( row.first.c_str(), m_commandFilter ) && contains( row.second.accelerator.toString(), m_keyFilter ) ) {
				m_rows.push_back( &row );
			}
		const auto less = [this]( const Shortcuts::value_type* one, const Shortcuts::value_type* other ){
			const std::string a = m_sorted == 0 ? one->first.c_str() : one->second.accelerator.toString();
			const std::string b = m_sorted == 0 ? other->first.c_str() : other->second.accelerator.toString();
			return m_descending ? string_compare_nocase( b.c_str(), a.c_str() ) < 0 : string_compare_nocase( a.c_str(), b.c_str() ) < 0;
		};
		std::ranges::stable_sort( m_rows, less );
		const auto found = std::ranges::find( m_rows, selected );
		m_selected = found == m_rows.end() ? -1 : int( found - m_rows.begin() );
	}
	Shortcuts::value_type* current() const {
		return m_selected >= 0 && m_selected < int( m_rows.size() ) ? m_rows[m_selected] : nullptr;
	}
	/// \param accelerator invalid: reset to default
	void alter( Shortcuts::value_type& row, const Accelerator& accelerator ){
		const Accelerator key = accelerator.valid() ? accelerator : row.second.accelerator_default;
		if ( shortcut_verifyNotTaken( row.first.c_str(), key ) ) {
			shortcut_set( row.first.c_str(), row.second, key );
		}
	}
	void resetAll(){
		constexpr const char* buttons[] = { "Yes", "No" };
		if ( ui::messageBox( shell::globalShell().ui(), "Boo!", "Surely reset all shortcuts now?", buttons ) == 0 ) {
			for ( auto& [ name, shortcut ] : g_shortcuts )
				if ( !( shortcut.accelerator == shortcut.accelerator_default ) ) {
					shortcut_set( name.c_str(), shortcut, shortcut.accelerator_default );
				}
		}
	}
	/// \brief Takes the next key for the edited command, whatever it is.
	void capture( ui::Ui& ui ){
		ui.claimKeyboard();
		if ( ui.mu().mouse_pressed != 0 ) {
			m_edited = nullptr;
			return;
		}
		for ( ui::Event& event : ui.events() )
		{
			if ( event.type == ui::Event::Text || event.type == ui::Event::KeyDown ) {
				if ( event.type == ui::Event::KeyDown && !event.consumed && m_edited != nullptr && !is_modifier( event.key.code ) ) {
					ui.post( [this, row = m_edited, key = Accelerator( event.key )]{ alter( *row, key ); } );
					m_edited = nullptr;
				}
				event.consumed = true;
			}
		}
	}
	void header( ui::Ui& ui, const ui::Rect& rect, const char* title, int column ){
		const ui::Id id = ui.id( title );
		mu_update_control( &ui.mu(), id, rect, 0 );
		ui.drawRect( rect, ui.mu().hover == id ? ui.theme().buttonHover : ui.theme().title );
		ui.drawBox( rect, ui.theme().border );
		ui::Rect text = ui::inset( rect, ui.px( 4 ) );
		const ui::Rect mark = ui::cutRight( text, ui.px( 14 ) );
		ui.drawText( text, title, ui.theme().text );
		if ( m_sorted == column ) {
			ui.drawIcon( mark, m_descending ? ":down" : ":up", ui.px( 12 ), ui.theme().accent );
		}
		if ( ui.pressed( id ) ) {
			m_descending = m_sorted == column && !m_descending;
			m_sorted = column;
			m_filter = true;
			ui.requestRedraw();
		}
	}
public:
	/// \return false when closed
	bool build( ui::Ui& ui ){
		const bool editing = m_edited != nullptr;
		if ( editing ) {
			capture( ui );
		}
		bool open = true, enter = false;
		for ( const ui::Event& event : ui.events() )
			if ( event.type == ui::Event::KeyDown && !event.consumed && ( event.key.mods & ~ui::ModKeypad ) == 0 ) {
				open &= event.key.code != ui::KeyEscape;
				enter |= event.key.code == ui::KeyReturn || event.key.code == ui::KeyEnter;
			}
		if ( std::exchange( m_filter, false ) ) {
			filter();
		}

		ui::beginDialog( ui, "Mapped Commands", 580, 660 );
		ui::Rect area = ui::inset( mu_get_current_container( &ui.mu() )->body, ui.px( 8 ) );
		ui::Rect buttons = ui::cutRight( area, ui.px( 90 ) );
		ui::cutRight( area, ui.px( 8 ) );
		ui::Rect line = ui::cutTop( area, ui.rowHeight() );
		ui::cutTop( buttons, ui.rowHeight() + ui.px( 6 ) );
		ui::cutTop( area, ui.px( 6 ) );
		const int nameWidth = area.w * 3 / 5;

		const auto search = [&]( ui::Rect rect, const char* name, const char* placeholder, std::string& value ){
			ui.drawIcon( ui::cutLeft( rect, ui.px( 24 ) ), "search.png", ui.px( 16 ) );
			if ( !value.empty() ) {
				mu_push_id( &ui.mu(), name, int( strlen( name ) ) );
				mu_layout_set_next( &ui.mu(), ui::cutRight( rect, rect.h ), 0 );
				if ( ui::iconButton( ui, ":close", "Clear" ) ) {
					value.clear();
					m_filter = true;
				}
				mu_pop_id( &ui.mu() );
			}
			mu_layout_set_next( &ui.mu(), rect, 0 );
			if ( ui::textField( ui, name, value, { .placeholder = placeholder } ) & ui::Changed ) {
				m_filter = true;
			}
		};
		search( ui::cutLeft( line, nameWidth - ui.px( 6 ) ), "!command", "by command name", m_commandFilter );
		ui::cutLeft( line, ui.px( 6 ) );
		search( line, "!keys", "by keys", m_keyFilter );

		ui::Rect titles = ui::cutTop( area, ui.rowHeight() );
		header( ui, ui::cutLeft( titles, nameWidth ), "Command", 0 );
		header( ui, titles, "Key", 1 );

		const ui::ListEvent event = ui::list( ui, "!list", area, int( m_rows.size() ), m_selected, [&]( const ui::ListRow& row ){
			const auto& [ name, shortcut ] = *m_rows[row.index];
			ui::Rect rect = row.rect;
			ui::Rect left = ui::cutLeft( rect, nameWidth );
			ui::cutLeft( left, ui.px( 4 ) );
			ui.drawText( left, name.c_str(), ui.theme().text );
			if ( m_edited == m_rows[row.index] ) {
				ui.drawRect( rect, ui.theme().fieldFocus );
				ui.drawBox( rect, ui.theme().accent );
				ui::cutLeft( rect, ui.px( 4 ) );
				ui.drawText( rect, "Press shortcut", ui.theme().textDisabled );
				return;
			}
			ui::cutLeft( rect, ui.px( 4 ) );
			if ( !( shortcut.accelerator == shortcut.accelerator_default ) ) {
				ui.drawIcon( ui::cutLeft( rect, ui.px( 18 ) ), ":dot", ui.px( 14 ), ui.theme().accent );
			}
			ui.drawText( rect, shortcut.accelerator.toString(), ui.theme().text );
		} );

		const auto button = [&]( const char* text ){
			mu_layout_set_next( &ui.mu(), ui::cutTop( buttons, ui.px( 26 ) ), 0 );
			ui::cutTop( buttons, ui.px( 4 ) );
			return ui::button( ui, text );
		};
		const bool edit = button( "Edit" ), clear = button( "Clear" ), reset = button( "Reset" ), all = button( "Reset All" );
		ui::cutTop( buttons, ui.px( 12 ) );
		open &= !button( "Close" );
		if ( Shortcuts::value_type* row = current() ) {
			if ( edit || enter || ( event.clicked >= 0 && event.clicks == 2 && event.button != ui::MouseRight ) ) {
				m_edited = row;
				mu_set_focus( &ui.mu(), 0 );
				ui.requestRedraw();
			}
			if ( clear ) {
				ui.post( [row]{ shortcut_set( row->first.c_str(), row->second, {} ); } );
			}
			if ( reset ) {
				ui.post( [this, row]{ alter( *row, {} ); } );
			}
		}
		if ( all ) {
			ui.post( [this]{ resetAll(); } );
		}
		if ( m_filter ) {
			ui.requestRedraw();
		}
		ui::endDialog( ui );
		return open;
	}
};

void DoCommandListDlg(){
	{
		const auto path = StringStream( SettingsPath_get(), "commandlist.txt" );
		globalOutputStream() << "Writing the command list to " << path << '\n';

		TextFileOutputStream commandList( path );
		if ( !commandList.failed() ) {
			for ( const auto& [ name, value ] : g_shortcuts )
			{
				int l = strlen( name.c_str() );
				commandList << name.c_str();
				while ( l++ < 32 )
					commandList << ' ';
				commandList << value.accelerator << '\n';
			}
		}
	}

	CommandListDialog dialog;
	ui::Ui& ui = shell::globalShell().ui();
	ui.runModal( [&]{ return dialog.build( ui ); } );
}


const char* const COMMANDS_VERSION = "1.0-gtk-accelnames";

void SaveCommandMap( const char* path ){
	const auto strINI = StringStream( path, "shortcuts.ini" );

	// shortcuts of commands that don't exist now, like those of a plugin that isn't there, are kept
	std::map<CopiedString, CopiedString> values = g_otherShortcuts;
	for ( const auto& [ name, shortcut ] : g_shortcuts )
		values[name] = shortcut.accelerator.toString().c_str();
	for ( const auto& [ name, value ] : g_unknownKeys )
		values[name] = value;

	TextFileOutputStream file( strINI );
	if ( !file.failed() ) {
		file << "[Version]\n";
		file << "number=" << COMMANDS_VERSION << '\n';
		file << '\n';
		file << "[Commands]\n";
		for ( const auto& [ name, value ] : values )
			file << name << '=' << value << '\n';
	}
}

class ReadCommandMap
{
	const IniFile& m_ini;
	std::size_t m_count;
public:
	ReadCommandMap( const IniFile& ini ) : m_ini( ini ), m_count( 0 ){
	}
	void operator()( const char* name, Accelerator& accelerator ){
		if ( auto value = m_ini.getValue( "Commands", name ) ) {
			if ( string_empty( *value ) ) {
				accelerator = {};
			}
			else{
				accelerator = Accelerator( *value );
				if ( accelerator.valid() ) {
					++m_count;
				}
				else
				{
					g_unknownKeys[name] = *value;
					globalWarningStream() << "WARNING: failed to parse user command " << Quoted( name ) << ": unknown key " << Quoted( *value ) << '\n';
				}
			}
		}
	}
	std::size_t count() const {
		return m_count;
	}
};

static void readOtherShortcuts( const char* filename ){
	std::ifstream file( filename );
	bool commands = false;
	for ( std::string line; std::getline( file, line ); )
	{
		while ( !line.empty() && static_cast<unsigned char>( line.back() ) <= ' ' )
			line.pop_back();
		const std::size_t equals = line.find( '=' );
		if ( line.starts_with( '[' ) ) {
			commands = line == "[Commands]";
		}
		else if ( const std::string name = line.substr( 0, equals ); commands && equals != std::string::npos && !name.empty() && name[0] != ';' && !g_shortcuts.contains( name.c_str() ) ) {
			g_otherShortcuts[name.c_str()] = line.c_str() + equals + 1;
		}
	}
}

void LoadCommandMap( const char* path ){
	const auto strINI = StringStream( path, "shortcuts.ini" );

	if ( IniFile ini; ini.read( strINI ) ) {
		globalOutputStream() << "loading custom shortcuts list from " << Quoted( strINI ) << '\n';

		const Version version = version_parse( COMMANDS_VERSION );
		const Version dataVersion = version_parse( ini.getValue( "Version", "number" ).value_or( "" ) );

		if ( version_compatible( version, dataVersion ) ) {
			globalOutputStream() << "commands import: data version " << dataVersion << " is compatible with code version " << version << '\n';
			ReadCommandMap visitor( ini );
			GlobalShortcuts_foreach( visitor );
			readOtherShortcuts( strINI );
			globalOutputStream() << "parsed " << visitor.count() << " custom shortcuts\n";
		}
		else
		{
			globalWarningStream() << "commands import: data version " << dataVersion << " is not compatible with code version " << version << '\n';
		}
	}
	else
	{
		globalWarningStream() << "failed to load custom shortcuts from " << Quoted( strINI ) << '\n';
	}
}
