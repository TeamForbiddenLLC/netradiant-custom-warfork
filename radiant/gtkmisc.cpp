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

#include <map>


void process_gui(){
	shell::globalShell().processEvents();
}

bool color_dialog( Vector3& color, const char* title ){
	shell::Shell& shell = shell::globalShell();
	if ( shell.offscreen() ) {
		return false; // nobody can answer
	}
	ui::Ui& ui = shell.ui();
	float rgb[3] = { color[0], color[1], color[2] };
	bool running = true, accepted = false;
	ui.runModal( [&]{
		ui::beginDialog( ui, title, 320, 330 );
		ui::row( ui, { -1 }, ui.px( 240 ) );
		ui::colourPicker( ui, "!colour", rgb );
		ui::row( ui, { ui.px( -170 ), ui.px( -85 ), -1 } );
		ui::label( ui, "" );
		if ( ui::button( ui, "OK" ) || ui.keyPressed( { ui::KeyReturn } ) || ui.keyPressed( { ui::KeyEnter } ) ) {
			running = false;
			accepted = true;
		}
		if ( ui::button( ui, "Cancel" ) || ui.keyPressed( { ui::KeyEscape } ) ) {
			running = false;
		}
		ui::endDialog( ui );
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

bool GlobalShortcuts_activate( const Accelerator& accelerator ){
	if ( accelerator.valid() ) {
		for ( const auto& [ name, command ] : g_connected )
			if ( command->m_accelerator == accelerator ) {
				const Callback<void()> callback = command->m_callback; // it may change the shortcuts
				callback();
				return true;
			}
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
		for ( const auto& action : toolbar->actions )
			if ( !action->commandName.empty() ) {
				action->visible = strstr( commandNames, StringStream<64>( '%', action->commandName.c_str(), '%' ) ) == nullptr;
			}
}

void toolbar_construct_control_menu( Menu *menu ){
	menu->aboutToShow = [menu]{
		menu->clear();
		for ( ToolBar* toolbar : ToolBar::all() )
		{
			menu->addSeparator(); // separate different toolbars
			for ( const auto& action : toolbar->actions )
				if ( !action->commandName.empty() ) {
					Action* item = menu->addAction( "" );
					item->text = action->commandName;
					item->icon = action->icon;
					item->checked = [button = action.get()]{ return button->visible; };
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
