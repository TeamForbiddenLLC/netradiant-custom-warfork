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

#include "groupdialog.h"

#include "gtkutil/widget.h"
#include "preferencesystem.h"
#include "stringio.h"

#include <algorithm>
#include <map>
#include <sstream>
#include <string>
#include <vector>

static std::vector<FloatingWindow*>& floatingWindows(){
	static std::vector<FloatingWindow*> windows; // constructed by the first static window
	return windows;
}

/// \brief Also those whose places are not saved.
static std::vector<FloatingWindow*>& allWindows(){
	static std::vector<FloatingWindow*> windows;
	return windows;
}

/// \brief Loaded places of windows that don't exist, like those of plugins, which are created later or not at all.
static std::map<std::string, ui::Rect>& unusedPlaces(){
	static std::map<std::string, ui::Rect> places;
	return places;
}

static std::map<std::string, shell::Shell::WindowPlace>& unusedSystemPlaces(){
	static std::map<std::string, shell::Shell::WindowPlace> places;
	return places;
}

FloatingWindow* FloatingWindow::s_active;

FloatingWindow::FloatingWindow( const char* name, const ui::Rect& rect, const FloatingWindowOptions& options ) : m_options( options ), m_name( name ), m_rect( rect ){
	allWindows().push_back( this );
	if ( !m_options.saved ) {
		return;
	}
	if ( const auto place = unusedPlaces().extract( m_name ) ) {
		m_rect = place.mapped();
	}
	if ( const auto place = unusedSystemPlaces().extract( m_name ) ) {
		m_place = place.mapped();
	}
	floatingWindows().push_back( this );
}
FloatingWindow::~FloatingWindow(){
	std::erase( floatingWindows(), this );
	std::erase( allWindows(), this );
	deactivate();
}

void FloatingWindow::registerPreferences(){
	struct Places
	{
		static void importString( const char* string ){
			for ( std::istringstream in( string ); ; )
			{
				std::string name;
				ui::Rect rect;
				if ( !( in >> name >> rect.x >> rect.y >> rect.w >> rect.h ) ) {
					break;
				}
				if ( rect.w <= 0 || rect.h <= 0 ) {
					continue;
				}
				const auto window = std::ranges::find( floatingWindows(), name, &FloatingWindow::m_name );
				( window != floatingWindows().end() ? ( *window )->m_rect : unusedPlaces()[name] ) = rect;
			}
		}
		static void exportString( const StringImportCallback& importer ){
			std::ostringstream out;
			const auto write = [&out]( const std::string& name, const ui::Rect& rect ){
				out << name << ' ' << rect.x << ' ' << rect.y << ' ' << rect.w << ' ' << rect.h << ' ';
			};
			for ( const FloatingWindow* window : floatingWindows() )
				write( window->m_name, window->m_rect );
			for ( const auto& [ name, rect ] : unusedPlaces() )
				write( name, rect );
			importer( out.str().c_str() );
		}
	};
	struct SystemPlaces
	{
		static void importString( const char* string ){
			std::istringstream in( string );
			shell::Shell::WindowPlace place;
			for ( std::string name; in >> name >> place.x >> place.y >> place.width >> place.height; )
			{
				if ( place.width <= 0 || place.height <= 0 || std::max( place.width, place.height ) > 0x8000 ) {
					continue;
				}
				const auto window = std::ranges::find( floatingWindows(), name, &FloatingWindow::m_name );
				( window != floatingWindows().end() ? ( *window )->m_place : unusedSystemPlaces()[name] ) = place;
			}
		}
		static void exportString( const StringImportCallback& importer ){
			std::ostringstream out;
			const auto write = [&out]( const std::string& name, const shell::Shell::WindowPlace& place ){
				out << name << ' ' << place.x << ' ' << place.y << ' ' << place.width << ' ' << place.height << ' ';
			};
			for ( const FloatingWindow* window : floatingWindows() )
				if ( window->m_place.width > 0 ) {
					write( window->m_name, window->m_place );
				}
			for ( const auto& [ name, place ] : unusedSystemPlaces() )
				write( name, place );
			importer( out.str().c_str() );
		}
	};
	GlobalPreferenceSystem().registerPreference( "SystemWindows", makeCallbackF( SystemPlaces::importString ), makeCallbackF( SystemPlaces::exportString ) );
	GlobalPreferenceSystem().registerPreference( "FloatingWindows", makeCallbackF( Places::importString ), makeCallbackF( Places::exportString ) );
}

void FloatingWindow::setRect( const ui::Rect& rect ){
	const bool moved = rect.x != m_rect.x || rect.y != m_rect.y;
	if ( !moved && rect.w == m_rect.w && rect.h == m_rect.h ) {
		return;
	}
	m_rect = rect;
	const auto place = systemPlace();
	if ( moved || m_place.width <= 0 ) {
		m_place = {}; // see build()
	}
	else{
		m_place.width = place.width;
		m_place.height = place.height;
	}
}

/// \brief The title bar belongs to the system, so it is not a part of the place.
shell::Shell::WindowPlace FloatingWindow::systemPlace() const {
	ui::Rect rect = m_rect;
	if ( m_options.title ) {
		const int title = shell::globalShell().ui().rowHeight() / shell::globalShell().scale();
		rect.y += title;
		rect.h = std::max( 20, rect.h - title );
	}
	if ( m_options.resizable ) { // neither do the borders. See build()
		rect.x += 5;
		rect.w = std::max( 20, rect.w - 10 );
		rect.h = std::max( 20, rect.h - 5 );
	}
	return shell::globalShell().placeFromMain( rect );
}

void FloatingWindow::focusChanged( const std::string& name ){
	const auto window = std::ranges::find( allWindows(), name, &FloatingWindow::m_name );
	s_active = window == allWindows().end() ? nullptr : *window;
	shell::globalShell().ui().requestRedraw();
}

bool FloatingWindow::build( ui::Ui& ui, const char* title, const std::function<void( const ui::Rect& )>& content ){
	mu_Context& mu = ui.mu();
	mu_Container& container = *mu_get_container( &mu, m_name.c_str() );
	if ( shell::Shell& shell = shell::globalShell(); shell.hasWindows() ) {
		if ( !shell.ready() ) {
			return true;
		}
		if ( m_place.width <= 0 ) {
			m_place = systemPlace();
		}
		const auto [ area, closed ] = shell.window( m_name, title, m_place, { .title = m_options.title, .resizable = m_options.resizable, .raise = std::exchange( m_raise, false ) } );
		container.rect = area;
		container.open = 1;
		mu_begin_window_ex( &mu, m_name.c_str(), area, MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL );
		if ( mu.mouse_pressed != 0 && m_options.title ) {
			if ( mu.hover_root == &container ) {
				s_active = this;
			}
			else if ( !ui.popupHovered() ) {
				deactivate();
			}
		}
		if ( ui.onShown ) {
			ui.onShown( title, { area.x, area.y, area.w, 1 } ); // drawn by the system
		}
		content( area );
		if ( !m_options.title ) {
			ui.drawBox( area, ui.theme().border );
		}
		mu_end_window( &mu );
		return !closed;
	}
	// keep it reachable. The place is only changed by the user, so it comes back when the main window grows
	container.rect = { ui.px( m_rect.x ), ui.px( m_rect.y ), ui.px( m_rect.w ), ui.px( m_rect.h ) };
	const int minWidth = m_options.resizable ? ui.px( 100 ) : 0, minHeight = m_options.resizable ? ui.px( 60 ) : 0;
	container.rect.w = std::clamp( container.rect.w, std::min( minWidth, ui.width() ), ui.width() );
	container.rect.h = std::clamp( container.rect.h, std::min( minHeight, ui.height() ), ui.height() );
	container.rect.x = std::clamp( container.rect.x, 0, ui.width() - container.rect.w );
	container.rect.y = std::clamp( container.rect.y, 0, ui.height() - container.rect.h );
	container.open = 1;
	if ( std::exchange( m_raise, false ) ) {
		mu_bring_to_front( &mu, &container );
	}
	const ui::Rect rect = container.rect;
	mu_begin_window_ex( &mu, m_name.c_str(), rect, MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL );
	ui::Rect area = rect;

	if ( mu.mouse_pressed != 0 ) {
		if ( mu.hover_root == &container ) {
			s_active = this;
		}
		else{
			deactivate();
		}
	}
	// the distance is measured from the press, so nothing is lost by rounding
	const float scale = shell::globalShell().scale();
	static ui::Rect s_pressedRect;
	static int s_pressedX, s_pressedY;
	const auto dragged = [&]( ui::Id id ){
		if ( mu.focus != id || mu.mouse_down != MU_MOUSE_LEFT ) {
			return false;
		}
		if ( mu.mouse_pressed != 0 ) {
			s_pressedRect = { int( rect.x / scale ), int( rect.y / scale ), int( rect.w / scale ), int( rect.h / scale ) };
			s_pressedX = mu.mouse_pos.x;
			s_pressedY = mu.mouse_pos.y;
		}
		return mu.mouse_pos.x != s_pressedX || mu.mouse_pos.y != s_pressedY || mu.mouse_delta.x != 0 || mu.mouse_delta.y != 0;
	};
	const auto distance = [&]( int from, int to ){
		return int( ( to - from ) / scale );
	};
	bool closed = false;
	if ( m_options.title ) {
		const ui::Rect bar = ui::cutTop( area, ui.rowHeight() );
		ui::Rect caption = bar;
		const ui::Rect closeRect = ui::cutRight( caption, bar.h );
		const ui::Id move = ui.id( "!move" );
		mu_update_control( &mu, move, caption, 0 );
		if ( dragged( move ) ) {
			m_rect = s_pressedRect;
			m_rect.x += distance( s_pressedX, mu.mouse_pos.x );
			m_rect.y += distance( s_pressedY, mu.mouse_pos.y );
		}
		ui.drawRect( bar, ui.theme().title );
		ui.drawText( ui::inset( caption, ui.px( 4 ) ), title, ui.theme().text );
		mu_layout_set_next( &mu, closeRect, 0 );
		closed = ui::iconButton( ui, ":close", "Close" );
	}

	// the border resizes the window
	const int edge = ui.px( 5 );
	const ui::Rect right{ rect.x + rect.w - edge, area.y, edge, area.h - edge }, bottom{ rect.x, rect.y + rect.h - edge, rect.w - edge * 3, edge };
	const ui::Rect corner{ rect.x + rect.w - edge * 3, rect.y + rect.h - edge, edge * 3, edge };
	const auto resize = [&]( const char* name, const ui::Rect& handle, bool x, bool y ){
		const ui::Id id = ui.id( name );
		mu_update_control( &mu, id, handle, 0 );
		if ( dragged( id ) ) {
			m_rect = s_pressedRect;
			m_rect.w += x ? distance( s_pressedX, mu.mouse_pos.x ) : 0;
			m_rect.h += y ? distance( s_pressedY, mu.mouse_pos.y ) : 0;
		}
		if ( mu.hover == id || mu.focus == id ) {
			using Cursor = shell::Shell::Cursor;
			shell::globalShell().setCursor( x && y ? Cursor::SizeNWSE : x ? Cursor::SizeH : Cursor::SizeV );
		}
	};
	if ( m_options.resizable ) {
		resize( "!right", right, true, false );
		resize( "!bottom", bottom, false, true );
		resize( "!corner", corner, true, true );
		ui::cutRight( area, edge );
		ui::cutBottom( area, edge );
		ui::cutLeft( area, edge );
	}

	content( area );
	ui.drawBox( rect, active() && m_options.title ? ui.theme().accent : ui.theme().border );
	mu_end_window( &mu );
	return !closed;
}

static std::vector<ToolWindow*>& toolWindows(){
	static std::vector<ToolWindow*> windows;
	return windows;
}

ToolWindow::ToolWindow( const char* name, const char* title, const ui::Rect& rect, const FloatingWindowOptions& options ) : m_window( name, rect, options ), title( title ){
	toolWindows().push_back( this );
}
ToolWindow::~ToolWindow(){
	std::erase( toolWindows(), this );
}

void ToolWindow::show(){
	m_shown = true;
	m_focusField = startsWithField();
	if ( m_focusField ) {
		shell::globalShell().ui().field.id = 0; // it may still have the text of the last time
	}
	m_window.raise();
	shell::globalShell().ui().requestRedraw();
	shownChanged();
}
void ToolWindow::hide(){
	if ( std::exchange( m_shown, false ) ) {
		m_window.deactivate();
		shell::globalShell().ui().requestRedraw();
		shownChanged();
	}
}

void ToolWindow::buildAll( ui::Ui& ui ){
	const std::vector<ToolWindow*> windows = toolWindows();
	for ( ToolWindow* window : windows )
	{
		if ( !window->m_shown ) {
			continue;
		}
		if ( window->m_window.active() && !ui.popupOpen() ) { // before text fields, which use these keys too
			for ( const ui::Event& event : ui.events() )
			{
				if ( event.type != ui::Event::KeyDown || event.consumed || ( event.key.mods & ~ui::ModKeypad ) != 0 ) {
					continue;
				}
				if ( event.key.code == ui::KeyEscape ) {
					ui.claimKeyboard(); // no shortcut
					ui.post( [window]{ window->close(); } );
				}
				else if ( ( event.key.code == ui::KeyReturn || event.key.code == ui::KeyEnter ) && window->usesReturn() ) {
					ui.claimKeyboard();
					ui.post( [window]{ window->accept(); } );
				}
			}
		}
		// the request must not reach fields of other windows
		const bool requested = std::exchange( window->m_focusField, false );
		const bool other = std::exchange( ui.field.focusNext, requested );
		const bool open = window->m_window.build( ui, window->title.c_str(), [&]( const ui::Rect& rect ){
			if ( window->m_window.active() ) { // else Tab and Space are shortcuts
				ui.beginNavigation();
			}
			window->build( ui, rect );
			ui.endNavigation();
		} );
		if ( std::exchange( ui.field.focusNext, other ) && !requested ) {
			window->m_focusField = true;
			ui.requestRedraw();
		}
		if ( !open ) {
			ui.post( [window]{ window->close(); } );
		}
	}
}

bool ToolWindow::closeByTitle( std::string_view title ){
	for ( ToolWindow* window : toolWindows() )
		if ( window->m_shown && window->title.find( title ) != std::string::npos ) {
			window->close();
			return true;
		}
	return false;
}

namespace
{
struct Page
{
	std::string label;
	Panel* panel;
	StringExportCallback title;
};
std::vector<Page> g_pages;
int g_current;
bool g_shown;
FloatingWindow g_window( "!groupDialog", { 900, 60, 444, 777 } );
}

Panel* GroupDialog_addPage( const char* tabLabel, Panel* panel, const StringExportCallback& title ){
	g_pages.push_back( { tabLabel, panel, title } );
	return panel;
}

void GroupDialog_removePages(){
	g_pages.clear();
	g_current = 0;
}

void GroupDialog_show(){
	g_shown = true;
	g_window.raise();
	shell::globalShell().ui().requestRedraw();
}

bool GroupDialog_isShown(){
	return g_shown;
}

void GroupDialog_showPage( Panel* page ){
	for ( size_t i = 0; i < g_pages.size(); ++i )
		if ( g_pages[i].panel == page ) {
			if ( g_current == int( i ) && g_shown ) {
				g_shown = false;
				shell::globalShell().ui().requestRedraw();
			}
			else{
				g_current = int( i );
				GroupDialog_show();
			}
		}
}

void GroupDialog_updatePageTitle( Panel* page ){
	shell::globalShell().ui().requestRedraw(); // asked for each time
}

void GroupDialog_build( ui::Ui& ui, const ui::Rect& rect ){
	if ( g_pages.empty() ) {
		return;
	}
	ui::Rect area = rect;
	ui.drawRect( rect, ui.theme().panel );
	std::vector<const char*> labels;
	for ( const Page& page : g_pages )
		labels.push_back( page.label.c_str() );
	mu_layout_set_next( &ui.mu(), ui::cutBottom( area, ui.rowHeight() ), 0 );
	int page = g_current;
	ui::tabs( ui, "!pages", labels, page );
	if ( page != g_current ) { // text fields of the old page still have to notice that they are left
		ui.post( [page]{
			if ( page < int( g_pages.size() ) ) {
				g_current = page;
			}
		} );
	}
	mu_push_id( &ui.mu(), labels[g_current], int( strlen( labels[g_current] ) ) );
	g_pages[g_current].panel->build( ui, area );
	mu_pop_id( &ui.mu() );
}

void GroupDialog_buildFloating( ui::Ui& ui ){
	if ( !g_shown || g_pages.empty() ) {
		return;
	}
	std::string title;
	const auto import = [&title]( const char* text ){ title = text; };
	g_pages[g_current].title( ConstMemberCaller<decltype( import ), void(const char*), &decltype( import )::operator()>( import ) );
	if ( !g_window.build( ui, title.c_str(), [&ui]( const ui::Rect& rect ){ GroupDialog_build( ui, rect ); } ) ) {
		g_shown = false;
	}
}

void GroupDialog_Construct(){
}
void GroupDialog_Destroy(){
}
