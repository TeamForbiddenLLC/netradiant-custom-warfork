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
#include "toolbars.h"

#include "gtkutil/toolbar.h"
#include "panel.h"
#include "preferencesystem.h"
#include "shell/shell.h"
#include "stream/textstream.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace
{
constexpr int c_barCount = 3;
constexpr int c_border = 2; ///< of floating toolbars, in units of the interface
const char* const c_names[c_barCount] = { "Main", "Filter", "Plugin" }; // in the preferences

enum Side { eTop, eBottom, eLeft, eRight, c_sideCount };
const char* const c_sides[c_sideCount] = { "top", "bottom", "left", "right" };

bool isVertical( int side ){
	return side == eLeft || side == eRight;
}

/// \brief Place of a toolbar. Lengths are in units of the interface.
struct Bar
{
	int index;
	int offset{}; ///< from the start of the line. Other toolbars may push it further
	bool floating{}; ///< it still has its place in the line, to return there
	bool vertical{}; ///< while it is floating
	int x{}, y{}; ///< while it is floating
};
typedef std::vector<Bar> Line;
/// \brief Lines of each side, the outermost first.
struct Places
{
	std::vector<Line> sides[c_sideCount];

	static Places defaults(){
		Places places;
		places.sides[eTop] = { { { .index = 0 } } };
		places.sides[eRight] = { { { .index = 1 }, { .index = 2 } } };
		return places;
	}
	template<typename Functor>
	void forEach( const Functor& functor ){
		for ( int side = 0; side < c_sideCount; ++side )
			for ( Line& line : sides[side] )
				for ( Bar& bar : line )
					functor( side, bar );
	}
	/// \param index has to exist
	std::pair<int, Bar&> find( int index ){
		int foundSide = 0;
		Bar* found = nullptr;
		forEach( [&]( int side, Bar& bar ){
			if ( bar.index == index ) {
				foundSide = side;
				found = &bar;
			}
		} );
		return { foundSide, *found };
	}
};
Places g_places = Places::defaults();

/// \brief A toolbar that is being dragged.
struct Drag
{
	int index{ -1 };
	bool moved{}; ///< far enough, else it is only a click
	int x{}, y{}; ///< where the mouse was pressed
	int along{}, across{}; ///< the same from the start of the toolbar
	Places places; ///< if it is dropped now
} g_drag;

FloatingWindow g_windows[c_barCount] = {
	{ "!mainToolbar", {}, { .title = false, .resizable = false, .saved = false } },
	{ "!filterToolbar", {}, { .title = false, .resizable = false, .saved = false } },
	{ "!pluginToolbar", {}, { .title = false, .resizable = false, .saved = false } },
};

/// \return null if it isn't shown
ToolBar* findShown( int index ){
	const std::string title = std::string( c_names[index] ) + " Toolbar";
	for ( ToolBar* toolbar : ToolBar::all() )
		if ( toolbar->title == title ) {
			return toolbar->visible && !toolbar->actions.empty() ? toolbar : nullptr;
		}
	return nullptr;
}

int handleSize( ui::Ui& ui ){
	return ui.px( 10 );
}
int wantedLength( ui::Ui& ui, int index ){
	return handleSize( ui ) + ToolBar_length( ui, *findShown( index ) );
}
int toUnits( int pixels ){
	return int( std::lround( pixels / shell::globalShell().scale() ) );
}
ui::Rect cut( ui::Rect& rect, int side, int size ){
	return side == eTop ? ui::cutTop( rect, size ) : side == eBottom ? ui::cutBottom( rect, size ) : side == eLeft ? ui::cutLeft( rect, size ) : ui::cutRight( rect, size );
}

struct Layout
{
	std::vector<ui::Rect> lines[c_sideCount]; ///< empty if nothing is shown in them
	ui::Rect bars[c_barCount]{};
	ui::Rect rest;
};

Layout layout( ui::Ui& ui, const Places& places, const ui::Rect& area ){
	Layout layout;
	layout.rest = area;
	for ( int side = 0; side < c_sideCount; ++side )
		for ( const Line& line : places.sides[side] )
		{
			struct Part
			{
				const Bar* bar;
				int wanted, size;
			};
			std::vector<Part> parts;
			int all = 0, least = 0;
			for ( const Bar& bar : line )
				if ( !bar.floating && findShown( bar.index ) != nullptr ) {
					const int wanted = wantedLength( ui, bar.index );
					const int minimum = std::min( wanted, handleSize( ui ) + ui.px( 45 ) ); // a button, and the one that shows the rest
					parts.push_back( { &bar, wanted, minimum } );
					all += wanted;
					least += minimum;
				}
			if ( parts.empty() ) {
				layout.lines[side].push_back( {} );
				continue;
			}
			const ui::Rect rect = cut( layout.rest, side, ToolBar_size( ui ) );
			layout.lines[side].push_back( rect );
			const bool vertical = isVertical( side );
			const int length = vertical ? rect.h : rect.w;
			int extra = std::max( 0, length - least ); // the first ones get it
			int position = 0;
			for ( Part& part : parts )
			{
				const int grow = std::min( extra, part.wanted - part.size );
				part.size += grow;
				extra -= grow;
				if ( all <= length ) { // there may be gaps, as long as the following ones have their space
					position = std::min( std::max( position, ui.px( part.bar->offset ) ), length - all );
					all -= part.wanted;
				}
				ui::Rect& place = layout.bars[part.bar->index];
				place = rect;
				( vertical ? place.y : place.x ) += position;
				( vertical ? place.h : place.w ) = std::min( part.size, std::max( 0, length - position ) );
				position += part.size;
			}
		}
	return layout;
}

/// \return the places if the dragged toolbar is dropped now
Places drop( ui::Ui& ui, const ui::Rect& area ){
	const Layout now = layout( ui, g_places, area );
	const mu_Vec2 mouseAt = shell::globalShell().mouseInMain();
	const int x = std::clamp( mouseAt.x, area.x, area.x + std::max( 0, area.w - 1 ) );
	const int y = std::clamp( mouseAt.y, area.y, area.y + std::max( 0, area.h - 1 ) );
	Places places = g_places;
	const auto [ oldSide, old ] = places.find( g_drag.index );
	const bool wasVertical = old.floating ? old.vertical : isVertical( oldSide );

	int side = 0;
	size_t line = 0;
	bool found = false;
	for ( int i = 0; i < c_sideCount && !found; ++i )
		for ( size_t j = 0; j < now.lines[i].size() && !found; ++j )
			if ( ui::contains( now.lines[i][j], x, y ) ) {
				side = i;
				line = j;
				found = true;
			}
	if ( !found ) { // a new line at the closest side
		const ui::Rect& rest = now.rest;
		const int distances[c_sideCount] = { y - rest.y, rest.y + rest.h - 1 - y, x - rest.x, rest.x + rest.w - 1 - x };
		side = int( std::min_element( distances, distances + c_sideCount ) - distances );
		if ( distances[side] < ui.px( 40 ) ) {
			line = places.sides[side].size();
			found = true;
		}
	}
	if ( !found ) {
		old.vertical = wasVertical;
		old.floating = true;
		old.x = toUnits( mouseAt.x - ( wasVertical ? g_drag.across : g_drag.along ) ) - c_border;
		old.y = toUnits( mouseAt.y - ( wasVertical ? g_drag.along : g_drag.across ) ) - c_border;
		return places;
	}

	const bool vertical = isVertical( side );
	const int mouse = vertical ? y : x;
	Bar bar{ .index = g_drag.index, .offset = std::max( 0, toUnits( mouse - ( vertical ? now.rest.y : area.x ) - g_drag.along ) ) };
	if ( bar.offset < 8 ) {
		bar.offset = 0;
	}
	old.index = -1; // removed below
	std::vector<Line>& lines = places.sides[side];
	if ( line == lines.size() ) {
		bar.offset = 0;
		lines.push_back( { bar } );
	}
	else{
		const auto next = std::ranges::find_if( lines[line], [&]( const Bar& other ){
			if ( other.index == -1 || other.floating || findShown( other.index ) == nullptr ) {
				return false;
			}
			const ui::Rect& rect = now.bars[other.index];
			return ( vertical ? rect.y + rect.h / 2 : rect.x + rect.w / 2 ) > mouse;
		} );
		lines[line].insert( next, bar );
	}
	for ( auto& lines : places.sides )
	{
		for ( Line& line : lines )
			std::erase_if( line, []( const Bar& bar ){ return bar.index == -1; } );
		std::erase_if( lines, []( const Line& line ){ return line.empty(); } );
	}
	return places;
}

/// \brief Follows the mouse. The places only change when the toolbar is dropped.
void updateDrag( ui::Ui& ui, const ui::Rect& area ){
	if ( g_drag.index == -1 ) {
		return;
	}
	const bool focusLost = std::ranges::any_of( ui.events(), []( const ui::Event& event ){ return event.type == ui::Event::FocusLost; } );
	if ( focusLost || ui.modal() || findShown( g_drag.index ) == nullptr || ui.keyPressed( { ui::KeyEscape } ) ) {
		g_drag.index = -1;
		return;
	}
	const mu_Vec2 mouseAt = shell::globalShell().mouseInMain();
	g_drag.moved |= std::abs( mouseAt.x - g_drag.x ) + std::abs( mouseAt.y - g_drag.y ) > ui.px( 6 );
	if ( g_drag.moved ) {
		g_drag.places = drop( ui, area );
		shell::globalShell().setCursor( shell::Shell::Cursor::Move );
		if ( !shell::globalShell().offscreen() ) {
			ui.requestRedraw(); // no events tell that the mouse has moved together with the window
		}
	}
	if ( ( ui.mu().mouse_down & MU_MOUSE_LEFT ) == 0 ) {
		if ( g_drag.moved ) {
			ui.post( [places = g_drag.places, index = g_drag.index]{
				g_places = places;
				if ( g_places.find( index ).second.floating ) {
					g_windows[index].raise();
				}
			} );
		}
		g_drag.index = -1;
	}
}

/// \return true if it was clicked with the right mouse button
bool buildBar( ui::Ui& ui, int index, const ui::Rect& rect, bool vertical, bool floating ){
	ui::Rect area = rect;
	const ui::Rect handle = vertical ? ui::cutTop( area, handleSize( ui ) ) : ui::cutLeft( area, handleSize( ui ) );
	mu_push_id( &ui.mu(), c_names[index], int( strlen( c_names[index] ) ) );
	const ui::Id id = ui.id( "!move" );
	mu_update_control( &ui.mu(), id, handle, 0 );
	if ( ui.pressed( id ) ) {
		if ( floating && ui.clicks() == 2 ) {
			ui.post( [index]{ g_places.find( index ).second.floating = false; } );
		}
		else{
			const mu_Vec2 mouseAt = shell::globalShell().mouseInMain();
			g_drag = { .index = index, .x = mouseAt.x, .y = mouseAt.y,
			           .along = vertical ? ui.mouseY() - rect.y : ui.mouseX() - rect.x, .across = vertical ? ui.mouseX() - rect.x : ui.mouseY() - rect.y };
		}
	}
	const bool hovered = ui.mu().hover == id || g_drag.index == index;
	if ( hovered ) {
		shell::globalShell().setCursor( shell::Shell::Cursor::Move );
	}
	ui.drawRect( handle, hovered ? ui.theme().buttonHover : ui.theme().panel );
	const int dot = ui.px( 2 );
	for ( int i = -2; i <= 2; ++i )
		for ( const int side : { -dot, dot } )
		{
			const int along = i * dot * 2, x = handle.x + ( handle.w - dot ) / 2, y = handle.y + ( handle.h - dot ) / 2;
			ui.drawRect( { x + ( vertical ? along : side ), y + ( vertical ? side : along ), dot, dot }, ui.theme().textDisabled );
		}
	if ( ui.onShown ) {
		ui.onShown( std::string( "!move" ) + c_names[index], handle );
	}
	const bool menu = ToolBar_build( ui, "!buttons", *findShown( index ), area, vertical );
	mu_pop_id( &ui.mu() );
	return menu;
}

/// \brief Takes a right click in \p rect that no widget has used.
bool rightClicked( ui::Ui& ui, const ui::Rect& rect ){
	for ( ui::Event& event : ui.events() )
		if ( event.type == ui::Event::MouseDown && event.button == ui::MouseRight && !event.consumed && !ui.popupOpen() && mu_mouse_over( &ui.mu(), rect ) ) {
			event.consumed = true;
			return true;
		}
	return false;
}

/// \brief Marks the place where the dragged toolbar will be.
void buildMark( ui::Ui& ui, const ui::Rect& rect ){
	mu_Context& mu = ui.mu();
	const mu_Vec2 mouse = std::exchange( mu.mouse_pos, { -0x100000, -0x100000 } ); // only a picture
	mu_Container* container = mu_get_container( &mu, "!toolbarMark" );
	container->rect = rect;
	mu_bring_to_front( &mu, container );
	mu_begin_window_ex( &mu, "!toolbarMark", rect, MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL | MU_OPT_NOFRAME );
	ui::Color colour = ui.theme().accent;
	ui.drawBox( rect, colour );
	ui.drawBox( ui::inset( rect, 1 ), colour );
	colour.a = 90;
	ui.drawRect( rect, colour );
	if ( ui.onShown ) {
		ui.onShown( "!mark", rect );
	}
	mu_end_window( &mu );
	mu.mouse_pos = mouse;
}

ui::Rect g_area; ///< of the last ToolBars_build()

ui::Rect floatingRect( ui::Ui& ui, int index, bool vertical, int x, int y ){
	const int length = int( std::ceil( wantedLength( ui, index ) / shell::globalShell().scale() ) ) + 1 + c_border * 2;
	const int size = toUnits( ToolBar_size( ui ) ) + c_border * 2;
	return { x, y, vertical ? size : length, vertical ? length : size };
}
}

bool ToolBars_build( ui::Ui& ui, ui::Rect& area ){
	g_area = area;
	updateDrag( ui, area );
	const Layout places = layout( ui, g_places, area );
	area = places.rest;
	for ( const auto& lines : places.lines )
		for ( const ui::Rect& line : lines )
			ui.drawRect( line, ui.theme().panel );
	bool menu = false;
	g_places.forEach( [&]( int side, const Bar& bar ){
		if ( !bar.floating && findShown( bar.index ) != nullptr ) {
			menu |= buildBar( ui, bar.index, places.bars[bar.index], isVertical( side ), false );
		}
	} );
	for ( const auto& lines : places.lines )
		for ( const ui::Rect& line : lines )
			menu |= rightClicked( ui, line );
	return menu;
}

bool ToolBars_buildFloating( ui::Ui& ui ){
	bool menu = false;
	const bool dragged = g_drag.index != -1 && g_drag.moved;
	g_places.forEach( [&]( int, const Bar& bar ){
		if ( bar.floating && findShown( bar.index ) != nullptr ) {
			ui::Rect rect = floatingRect( ui, bar.index, bar.vertical, bar.x, bar.y );
			if ( dragged && g_drag.index == bar.index ) {
				const mu_Vec2 mouseAt = shell::globalShell().mouseInMain();
				rect.x = toUnits( mouseAt.x - ( bar.vertical ? g_drag.across : g_drag.along ) ) - c_border;
				rect.y = toUnits( mouseAt.y - ( bar.vertical ? g_drag.along : g_drag.across ) ) - c_border;
			}
			FloatingWindow& window = g_windows[bar.index];
			window.setRect( rect );
			window.build( ui, "", [&]( const ui::Rect& rect ){
				const ui::Rect area = ui::inset( rect, ui.px( c_border ) );
				menu |= buildBar( ui, bar.index, area, bar.vertical, true );
				menu |= rightClicked( ui, rect );
			} );
		}
	} );
	if ( dragged && ( ui.mu().mouse_down & MU_MOUSE_LEFT ) != 0 ) {
		const Bar& bar = g_drag.places.find( g_drag.index ).second;
		if ( !bar.floating ) {
			buildMark( ui, layout( ui, g_drag.places, g_area ).bars[bar.index] );
		}
		else if ( !g_places.find( g_drag.index ).second.floating ) { // else the window itself follows the mouse
			const ui::Rect rect = floatingRect( ui, bar.index, bar.vertical, bar.x, bar.y );
			buildMark( ui, { ui.px( rect.x ), ui.px( rect.y ), ui.px( rect.w ), ui.px( rect.h ) } );
		}
	}
	return menu;
}

void ToolBars_resetPlaces(){
	g_places = Places::defaults();
	shell::globalShell().ui().requestRedraw();
}

/// \brief For each toolbar: name, side, line, position in the line, offset, whether it is floating, whether it is vertical then, x, y.
static void Places_exportString( const StringImportCallback& importer ){
	std::ostringstream out;
	for ( int side = 0; side < c_sideCount; ++side )
		for ( size_t line = 0; line < g_places.sides[side].size(); ++line )
			for ( size_t i = 0; i < g_places.sides[side][line].size(); ++i )
			{
				const Bar& bar = g_places.sides[side][line][i];
				const ui::Rect rect = bar.floating ? g_windows[bar.index].currentRect() : ui::Rect{ bar.x, bar.y, 0, 0 };
				out << c_names[bar.index] << ' ' << c_sides[side] << ' ' << line << ' ' << i << ' ' << bar.offset << ' '
				    << bar.floating << ' ' << bar.vertical << ' ' << rect.x << ' ' << rect.y << ' ';
			}
	importer( out.str().c_str() );
}

static bool Places_parse( const char* string, Places& places ){
	std::istringstream in( string );
	std::map<std::tuple<int, int, int>, Bar> bars; // by side, line and position
	bool known[c_barCount]{};
	for ( int i = 0; i < c_barCount; ++i )
	{
		std::string name, sideName;
		int line, position;
		Bar bar{};
		in >> name >> sideName >> line >> position >> bar.offset >> bar.floating >> bar.vertical >> bar.x >> bar.y;
		const int index = int( std::ranges::find( c_names, name ) - c_names );
		const int side = int( std::ranges::find( c_sides, sideName ) - c_sides );
		constexpr int limit = 100000;
		if ( in.fail() || index == c_barCount || side == c_sideCount || std::exchange( known[index], true )
		  || line < 0 || position < 0 || bar.offset < 0 || bar.offset > limit || std::abs( bar.x ) > limit || std::abs( bar.y ) > limit ) {
			return false;
		}
		bar.index = index;
		if ( !bars.emplace( std::tuple( side, line, position ), bar ).second ) {
			return false;
		}
	}
	places = {};
	std::pair<int, int> last( -1, -1 );
	for ( const auto& [ key, bar ] : bars )
	{
		const auto [ side, line, position ] = key;
		if ( std::exchange( last, { side, line } ) != std::pair( side, line ) ) {
			places.sides[side].emplace_back();
		}
		places.sides[side].back().push_back( bar );
	}
	return true;
}

static void Places_importString( const char* string ){
	if ( !Places_parse( string, g_places ) ) {
		globalWarningStream() << "Places of the toolbars are not valid: they are reset.\n";
		g_places = Places::defaults();
	}
}

void ToolBars_registerPreferences(){
	GlobalPreferenceSystem().registerPreference( "ToolbarPlaces", makeCallbackF( Places_importString ), makeCallbackF( Places_exportString ) );
}
