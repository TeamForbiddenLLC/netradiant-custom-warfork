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

#if defined( __APPLE__ )
#include <objc/message.h>
#include <objc/runtime.h>
#endif

#include "commands.h"
#include "generic/vector.h"
#include "preferencesystem.h"
#include "shell/shell.h"
#include "stream/stringstream.h"
#include "stream/textstream.h"
#include "string/string.h"
#include "toolbars.h"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>


void process_gui(){
	shell::globalShell().processEvents();
}

namespace
{
/// \brief Colours, which the user has saved in the colour dialog.
ui::Color g_customColours[16];
int g_nextCustomColour;

struct CustomColours
{
	static void importString( const char* string ){
		int count = 0, length = 0;
		for ( unsigned value; count < int( std::size( g_customColours ) ) && sscanf( string, "%6x %n", &value, &length ) == 1; string += length )
			g_customColours[count++] = ui::rgb( value >> 16 & 255, value >> 8 & 255, value & 255 );
		g_nextCustomColour = count % int( std::size( g_customColours ) );
	}
	static void exportString( const StringImportCallback& importer ){
		std::string text;
		for ( const ui::Color& colour : g_customColours )
			if ( colour.a != 0 ) { // used
				char hex[8];
				snprintf( hex, sizeof( hex ), "%02x%02x%02x ", colour.r, colour.g, colour.b );
				text += hex;
			}
		importer( text.c_str() );
	}
};

/// \brief Colour that the user picks anywhere on the screen, while the colour dialog stays open.
struct ScreenColour
{
	bool picked{};
	float rgb[3];
};

#if defined( __APPLE__ ) && defined( __BLOCKS__ )
template<typename Result = id, typename... Arguments>
Result objc_send( id object, const char* name, Arguments... arguments ){
	return reinterpret_cast<Result ( * )( id, SEL, Arguments... )>( objc_msgSend )( object, sel_registerName( name ), arguments... );
}

bool ScreenColour_supported(){
	return objc_getClass( "NSColorSampler" ) != nullptr; // since macOS 10.15
}

void ScreenColour_pick( const std::shared_ptr<ScreenColour>& result ){
	const id sampler = objc_send( objc_send( reinterpret_cast<id>( objc_getClass( "NSColorSampler" ) ), "alloc" ), "init" );
	objc_send<void>( sampler, "showSamplerWithSelectionHandler:", ^( id colour ){ // in the main thread; nil if cancelled
		if ( colour != nullptr ) {
			colour = objc_send( colour, "colorUsingColorSpace:", objc_send( reinterpret_cast<id>( objc_getClass( "NSColorSpace" ) ), "sRGBColorSpace" ) );
		}
		if ( colour != nullptr ) {
			int i = 0;
			for ( const char* component : { "redComponent", "greenComponent", "blueComponent" } )
				result->rgb[i++] = std::clamp( float( objc_send<double>( colour, component ) ), 0.f, 1.f );
			result->picked = true;
			shell::globalShell().ui().requestRedraw();
			SDL_Event wake{};
			wake.type = SDL_EVENT_USER;
			SDL_PushEvent( &wake );
		}
		objc_send<void>( sampler, "release" );
	} );
}
#else
bool ScreenColour_supported(){
	return false;
}
void ScreenColour_pick( const std::shared_ptr<ScreenColour>& result ){
}
#endif
}

void ColorDialog_registerPreferences( PreferenceSystem& preferences ){
	preferences.registerPreference( "CustomColors", makeCallbackF( CustomColours::importString ), makeCallbackF( CustomColours::exportString ) );
}

bool color_dialog( Vector3& color, const char* title ){
	ui::Ui& ui = shell::globalShell().ui();
	float rgb[3] = { color[0], color[1], color[2] };
	double hsv[3]{}; // as in the fields: up to 359, 255, 255
	std::string hex;
	const auto showHex = [&]{
		char text[8];
		snprintf( text, sizeof( text ), "#%02x%02x%02x", int( rgb[0] * 255 + .5f ), int( rgb[1] * 255 + .5f ), int( rgb[2] * 255 + .5f ) );
		hex = text;
	};
	const auto showHsv = [&]{
		float values[3];
		ui::rgbToHsv( rgb, values );
		if ( values[1] > 0 ) { // grey keeps the hue
			hsv[0] = int( values[0] * 360 + .5f ) % 360;
		}
		hsv[1] = int( values[1] * 255 + .5f );
		hsv[2] = int( values[2] * 255 + .5f );
	};
	showHex();
	showHsv();
	const auto screenColour = std::make_shared<ScreenColour>(); // the answer may come after the dialog was closed
	bool running = true, accepted = false;
	ui.runModal( [&]{
		// text fields use these keys too
		bool accept = false, reject = false;
		for ( const ui::Event& event : ui.events() )
			if ( event.type == ui::Event::KeyDown && !event.consumed && ( event.key.mods & ~ui::ModKeypad ) == 0 ) {
				accept |= event.key.code == ui::KeyReturn || event.key.code == ui::KeyEnter;
				reject |= event.key.code == ui::KeyEscape;
			}
		ui::beginDialog( ui, title, 380, 478 );
		ui::row( ui, { -1 }, ui.px( 240 ) );
		bool changed = false; // others than the fields of hue, saturation and value
		if ( ui::colourPicker( ui, "!colour", rgb ) ) {
			changed = true;
			hsv[0] = int( ui.picker.hue * 360 + .5f ) % 360;
		}
		const auto spinner = [&ui]( const char* label, double& value, double max ){
			ui::label( ui, label );
			mu_push_id( &ui.mu(), label, 1 );
			const bool changed = ui::spinBox( ui, "!channel", value, { .min = 0, .max = max } );
			mu_pop_id( &ui.mu() );
			return changed;
		};
		const std::initializer_list<int> widths{ ui.px( 14 ), ui.px( 62 ), ui.px( 14 ), ui.px( 62 ), ui.px( 14 ), ui.px( 62 ), -1 };
		ui::row( ui, widths );
		constexpr const char* names[] = { "H", "S", "V" };
		bool hsvChanged = false;
		for ( int i = 0; i < 3; ++i )
			hsvChanged |= spinner( names[i], hsv[i], i == 0 ? 359 : 255 );
		if ( hsvChanged ) {
			ui::hsvToRgb( { float( hsv[0] / 360 ), float( hsv[1] / 255 ), float( hsv[2] / 255 ) }, rgb );
			ui::setPickerHue( ui, "!colour", hsv[0] / 360 );
			showHex();
		}
		ui::row( ui, widths );
		constexpr const char* channels[] = { "R", "G", "B" };
		for ( int i = 0; i < 3; ++i )
		{
			double value = int( rgb[i] * 255 + .5f );
			if ( spinner( channels[i], value, 255 ) ) {
				rgb[i] = value / 255;
				changed = true;
			}
		}
		const bool typed = ui::textField( ui, "!hex", hex ) & ui::Changed;
		if ( typed ) {
			const char* digits = hex.c_str() + ( hex.starts_with( '#' ) ? 1 : 0 );
			unsigned value;
			int length = 0;
			if ( strlen( digits ) == 6 && sscanf( digits, "%6x%n", &value, &length ) == 1 && length == 6 ) {
				rgb[0] = ( value >> 16 & 255 ) / 255.f;
				rgb[1] = ( value >> 8 & 255 ) / 255.f;
				rgb[2] = ( value & 255 ) / 255.f;
				showHsv();
			}
		}

		const int swatch = ui.px( 41 );
		ui::row( ui, { swatch, swatch, swatch, swatch, swatch, swatch, swatch, swatch } );
		for ( size_t i = 0; i < std::size( g_customColours ); ++i )
		{
			const ui::Color& colour = g_customColours[i];
			const ui::Rect rect = ui::next( ui );
			const ui::Id id = ui.id( "!custom" + std::to_string( i ) );
			ui.control( id, rect, ui::Ui::Control::Button, colour.a != 0 );
			ui.drawRect( rect, colour.a != 0 ? colour : ui.theme().panel );
			ui.drawBox( rect, colour.a != 0 && ui.mu().hover == id ? ui.theme().accent : ui.theme().border );
			ui.drawFocus( id, rect );
			if ( colour.a != 0 && ui.pressed( id ) ) {
				rgb[0] = colour.r / 255.f;
				rgb[1] = colour.g / 255.f;
				rgb[2] = colour.b / 255.f;
				changed = true;
			}
		}
		ui::row( ui, { ui.px( 180 ), -1 } );
		if ( ui::button( ui, "Add to Custom Colors" ) ) {
			g_customColours[g_nextCustomColour] = ui::rgb( int( rgb[0] * 255 + .5f ), int( rgb[1] * 255 + .5f ), int( rgb[2] * 255 + .5f ) );
			g_nextCustomColour = ( g_nextCustomColour + 1 ) % int( std::size( g_customColours ) );
			ui.requestRedraw();
		}
		static const bool canPick = ScreenColour_supported();
		if ( !canPick ) {
			ui::label( ui, "" );
		}
		else if ( ui::button( ui, "Pick Screen Color", !shell::globalShell().offscreen() ) ) {
			ui.post( [screenColour]{ ScreenColour_pick( screenColour ); } );
		}
		if ( std::exchange( screenColour->picked, false ) ) {
			std::ranges::copy( screenColour->rgb, rgb );
			changed = true;
		}
		if ( changed ) {
			showHsv();
			showHex();
			ui.requestRedraw(); // the fields are already built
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
