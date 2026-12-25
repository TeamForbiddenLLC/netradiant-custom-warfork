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
// Commands in menus and toolbars
//

#include "gtkmisc.h"

#include "commands.h"
#include "generic/vector.h"
#include "shell/shell.h"
#include "stream/stringstream.h"
#include "stream/textstream.h"
#include "string/string.h"
#include "toolbars.h"

#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>


void process_gui(){
	shell::globalShell().processEvents();
}

bool color_dialog( Vector3& color, const char* title ){
	ui::Ui& ui = shell::globalShell().ui();
	float rgb[3] = { color[0], color[1], color[2] };
	std::string hex;
	const auto toHex = [&rgb]{
		char text[8];
		snprintf( text, sizeof( text ), "#%02x%02x%02x", int( rgb[0] * 255 + .5f ), int( rgb[1] * 255 + .5f ), int( rgb[2] * 255 + .5f ) );
		return std::string( text );
	};
	hex = toHex();
	bool running = true, accepted = false;
	ui.runModal( [&]{
		// text fields use these keys too
		bool accept = false, reject = false;
		for ( const ui::Event& event : ui.events() )
			if ( event.type == ui::Event::KeyDown && !event.consumed && ( event.key.mods & ~ui::ModKeypad ) == 0 ) {
				accept |= event.key.code == ui::KeyReturn || event.key.code == ui::KeyEnter;
				reject |= event.key.code == ui::KeyEscape;
			}
		ui::beginDialog( ui, title, 380, 365 );
		ui::row( ui, { -1 }, ui.px( 240 ) );
		bool changed = ui::colourPicker( ui, "!colour", rgb );
		ui::row( ui, { ui.px( 14 ), ui.px( 62 ), ui.px( 14 ), ui.px( 62 ), ui.px( 14 ), ui.px( 62 ), -1 } );
		constexpr const char* channels[] = { "R", "G", "B" };
		for ( int i = 0; i < 3; ++i )
		{
			ui::label( ui, channels[i] );
			double value = int( rgb[i] * 255 + .5f );
			mu_push_id( &ui.mu(), &i, sizeof( i ) );
			if ( ui::spinBox( ui, "!channel", value, { .min = 0, .max = 255 } ) ) {
				rgb[i] = value / 255;
				changed = true;
			}
			mu_pop_id( &ui.mu() );
		}
		if ( changed ) {
			hex = toHex();
		}
		if ( ui::textField( ui, "!hex", hex ) & ui::Changed ) {
			const char* digits = hex.c_str() + ( hex.starts_with( '#' ) ? 1 : 0 );
			unsigned value;
			int length = 0;
			if ( strlen( digits ) == 6 && sscanf( digits, "%6x%n", &value, &length ) == 1 && length == 6 ) {
				rgb[0] = ( value >> 16 & 255 ) / 255.f;
				rgb[1] = ( value >> 8 & 255 ) / 255.f;
				rgb[2] = ( value & 255 ) / 255.f;
			}
		}
		ui::row( ui, { ui.px( -170 ), ui.px( -85 ), -1 } );
		ui::label( ui, "" );
		accept |= ui::button( ui, "OK" );
		reject |= ui::button( ui, "Cancel" );
		ui::endDialog( ui );
		if ( accept || reject ) {
			running = false;
			accepted = !reject;
		}
		return running;
	} );
	if ( accepted ) {
		color = Vector3( rgb[0], rgb[1], rgb[2] );
	}
	return accepted;
}

// =============================================================================
// shortcuts

// connected commands by name; the shortcut is looked up in the command, as it can change
static std::map<CopiedString, const Command*> g_connected;

static const Command& command_connect( const char* name ){
	GlobalShortcuts_register( name, 1 );
	const Command& command = GlobalCommands_find( name );
	g_connected[name] = &command;
	return command;
}

static const Toggle& toggle_connect( const char* name ){
	GlobalShortcuts_register( name, 2 );
	const Toggle& toggle = GlobalToggles_find( name );
	g_connected[name] = &toggle.m_command;
	return toggle;
}

void command_connect_accelerator( const char* name ){
	command_connect( name );
}

void command_disconnect_accelerator( const char* name ){
	g_connected.erase( name );
}

void toggle_add_accelerator( const char* name ){
	toggle_connect( name );
}

void toggle_remove_accelerator( const char* name ){
	g_connected.erase( name );
}

static bool shortcut_activate( const Accelerator& accelerator ){
	for ( const auto& [ name, command ] : g_connected )
		if ( command->m_accelerator == accelerator ) {
			const Callback<void()> callback = command->m_callback; // it may change the shortcuts
			callback();
			return true;
		}
	return false;
}

/// \brief The character that Shift makes of the key of \p character.
static uint16_t shifted( uint16_t character ){
	const SDL_Scancode scancode = SDL_GetScancodeFromKey( character, nullptr );
	const SDL_Keycode key = scancode == SDL_SCANCODE_UNKNOWN ? SDLK_UNKNOWN : SDL_GetKeyFromScancode( scancode, SDL_KMOD_SHIFT, false );
	return key > ' ' && key < 0x100 ? key : 0;
}

bool GlobalShortcuts_activate( const Accelerator& accelerator ){
	if ( !accelerator.valid() ) {
		return false;
	}
	if ( shortcut_activate( accelerator ) ) {
		return true;
	}
	// like Qt: shortcuts may name the character that is typed with Shift, and keys of the keypad may stand for the others
	Accelerator key = accelerator;
	if ( ( key.mods & ui::ModShift ) != 0 && ( key.mods & ui::ModKeypad ) == 0 && key.code > ' ' && key.code < 0x100 && !( key.code >= 'A' && key.code <= 'Z' ) ) {
		if ( const uint16_t character = shifted( key.code ) ) {
			key.code = character;
			if ( shortcut_activate( key ) ) {
				return true;
			}
			key.mods &= ~ui::ModShift;
			if ( shortcut_activate( key ) ) {
				return true;
			}
		}
	}
	if ( ( accelerator.mods & ui::ModKeypad ) != 0 ) {
		key = accelerator;
		key.mods &= ~ui::ModKeypad;
		return shortcut_activate( key );
	}
	return false;
}

// =============================================================================
// menus

static void action_set_command( Action& action, const char* name, const Command& command ){
	action.commandName = name;
	action.accelerator = &command.m_accelerator;
	action.triggered = [callback = command.m_callback]{ callback(); };
}

static void action_set_toggle( Action& action, const char* name, const Toggle& toggle ){
	action_set_command( action, name, toggle.m_command );
	action.checked = [&toggle]{ return toggle.active(); };
}

Action* create_check_menu_item_with_mnemonic( Menu* menu, const char* mnemonic, const char* commandName ){
	Action* action = menu->addAction( mnemonic );
	action_set_toggle( *action, commandName, toggle_connect( commandName ) );
	return action;
}

Action* create_menu_item_with_mnemonic( Menu *menu, const char *mnemonic, const char* commandName ){
	Action* action = menu->addAction( mnemonic );
	action_set_command( *action, commandName, command_connect( commandName ) );
	return action;
}

// =============================================================================
// toolbars

CopiedString g_toolbarHiddenButtons =
	"%OpenMap%"
	"%SaveMap%"
	"%Undo%"
	"%Redo%"
	"%SelectTouching%"
	"%SelectInside%"
	"%NextView%"
	"%ToggleCubicClip%"
	"%CapCurrentCurve%"
	"%ToggleEntityInspector%"
	"%ToggleConsole%"
	"%ToggleTextures%"
	"%RefreshReferences%"
	"%bobToolz::PolygonBuilder%"
	"%bobToolz::TreePlanter%"
	"%bobToolz::PlotSplines%"
	"%bobToolz::DropEntity%"
	"%bobToolz::FlipTerrain%";

// modify particular entries, so that layout dependent entries will not be wiped, when toggling buttons visibility in different layout
static void toolbar_exportState( const char *commandName, bool enable ){
	auto& entries = g_toolbarHiddenButtons;
	const auto entry = StringStream<64>( '%', commandName, '%' );
	const char *found = strstr( entries.c_str(), entry );
	if( enable && found != nullptr ) // enable = wipe
		entries = StringStream( StringRange( entries.c_str(), found ), found + string_length( entry ) );
	if( !enable && found == nullptr ) // disable = add
		entries = StringStream( entries, entry );
}

void toolbar_importState( const char *commandNames ){
	for ( ToolBar* toolbar : ToolBar::all() )
	{
		toolbar->visible = strstr( commandNames, StringStream<64>( '%', toolbar->title.c_str(), '%' ) ) == nullptr;
		for ( const auto& action : toolbar->actions )
			if ( !action->commandName.empty() ) {
				action->visible = strstr( commandNames, StringStream<64>( '%', action->commandName.c_str(), '%' ) ) == nullptr;
			}
	}
}

void toolbar_construct_control_menu( Menu *menu ){
	menu->aboutToShow = [menu]{
		menu->clear();
		for ( ToolBar* toolbar : ToolBar::all() )
		{
			Action* item = menu->addAction( "" );
			item->text = toolbar->title;
			item->checked = [toolbar]{ return toolbar->visible; };
			item->keepOpen = []( uint8_t ){ return true; };
			item->triggered = [toolbar]{
				toolbar->visible = !toolbar->visible;
				toolbar_exportState( toolbar->title.c_str(), toolbar->visible );
			};
		}
		menu->addSeparator();
		menu->addAction( "Reset toolbars", ToolBars_resetPlaces );
		for ( ToolBar* toolbar : ToolBar::all() )
		{
			menu->addSeparator(); // separate different toolbars
			for ( const auto& action : toolbar->actions )
				if ( !action->commandName.empty() ) {
					Action* item = menu->addAction( "" );
					item->text = action->commandName;
					item->icon = action->icon;
					item->checked = [button = action.get()]{ return button->visible; };
					item->keepOpen = []( uint8_t ){ return true; };
					item->triggered = [button = action.get()]{
						button->visible = !button->visible;
						toolbar_exportState( button->commandName.c_str(), button->visible );
					};
				}
		}
	};
}

Action* toolbar_append_button( ToolBar* toolbar, const char* description, const char* icon, const char* commandName ){
	Action* action = toolbar->addAction( icon, description, {} );
	action_set_command( *action, commandName, command_connect( commandName ) );
	return action;
}

Action* toolbar_append_toggle_button( ToolBar* toolbar, const char* description, const char* icon, const char* commandName ){
	Action* action = toolbar->addAction( icon, description, {} );
	action_set_toggle( *action, commandName, toggle_connect( commandName ) );
	return action;
}

void toolbar_append_separator( ToolBar* toolbar ){
	toolbar->addSeparator();
}
