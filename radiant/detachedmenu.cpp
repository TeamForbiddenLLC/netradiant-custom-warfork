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
#include "detachedmenu.h"

#include "gtkutil/menu.h"
#include "panel.h"
#include "preferencesystem.h"
#include "shell/shell.h"
#include "stringio.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace
{
class DetachedMenu final : public ToolWindow
{
	Menu* m_menu{};
	std::weak_ptr<const void> m_alive; ///< of m_menu
	bool m_hovered{};

	static int toUnits( int pixels ){
		return int( std::ceil( pixels / shell::globalShell().scale() ) );
	}
	/// \brief Fits the window to the items, which may change.
	void updateSize(){
		ui::Ui& ui = shell::globalShell().ui();
		const mu_Vec2 size = Menu_size( ui, *m_menu );
		const int width = std::max( size.x, ui.font().width( title ) + ui.rowHeight() + ui.px( 12 ) );
		ui::Rect rect = window().rect();
		rect.w = toUnits( width );
		rect.h = toUnits( size.y + ui.rowHeight() ) + 1;
		if ( rect.w != window().rect().w || rect.h != window().rect().h ) {
			window().setRect( rect );
			ui.requestRedraw();
		}
	}
	void refresh() const {
		if ( m_menu->aboutToShow ) {
			m_menu->aboutToShow();
		}
	}
public:
	explicit DetachedMenu( const char* name ) : ToolWindow( name, "", {}, { .resizable = false, .saved = false } ){
	}
	bool isFor( const Menu& menu ) const {
		return shown() && m_menu == &menu && !m_alive.expired();
	}
	void open( Menu& menu, const ui::Rect& place ){
		m_menu = &menu;
		m_alive = menu.alive;
		m_hovered = true;
		title = menu.title;
		refresh();
		int x = place.x, y = place.y;
		shell::globalShell().toMain( x, y );
		window().setRect( { toUnits( x ), toUnits( y ), 0, 0 } );
		updateSize();
		show();
	}
protected:
	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		if ( m_alive.expired() ) {
			ui.post( [this]{
				if ( m_alive.expired() ) {
					hide();
				}
			} );
			return;
		}
		const bool hovered = mu_mouse_over( &ui.mu(), rect );
		if ( hovered && !std::exchange( m_hovered, hovered ) ) {
			ui.post( [this, alive = m_alive]{
				if ( !alive.expired() ) {
					refresh();
				}
			} );
		}
		m_hovered = hovered;
		updateSize();
		ui::beginRegion( ui, "!items", rect );
		Menu_buildDetached( ui, *m_menu );
		ui::endRegion( ui );
	}
};

std::vector<std::unique_ptr<DetachedMenu>> g_windows; // hidden ones are used again

void detach( Menu& menu, const mu_Rect& place ){
	for ( const auto& window : g_windows )
		if ( window->isFor( menu ) ) {
			window->show();
			return;
		}
	auto window = std::ranges::find_if( g_windows, []( const auto& window ){ return !window->shown(); } );
	if ( window == g_windows.end() ) {
		window = g_windows.insert( g_windows.end(), std::make_unique<DetachedMenu>( ( "!detachedMenu" + std::to_string( g_windows.size() ) ).c_str() ) );
	}
	( *window )->open( menu, place );
}
}

void DetachedMenus_construct(){
	g_menuTearOff.detach = detach;
}

void DetachedMenus_registerPreferences(){
	GlobalPreferenceSystem().registerPreference( "DetachableMenus", BoolImportStringCaller( g_menuTearOff.enabled ), BoolExportStringCaller( g_menuTearOff.enabled ) );
}
