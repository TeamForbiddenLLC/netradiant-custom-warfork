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

#include <string>
#include <vector>

bool FloatingWindow::build( ui::Ui& ui, const char* title, const std::function<void( const ui::Rect& )>& content ){
	mu_Context& mu = ui.mu();
	mu_Container& container = *mu_get_container( &mu, m_name );
	if ( container.rect.w == 0 ) {
		container.rect = { ui.px( m_default.x ), ui.px( m_default.y ), ui.px( m_default.w ), ui.px( m_default.h ) };
	}
	// keep it reachable
	container.rect.w = std::clamp( container.rect.w, std::min( ui.px( 160 ), ui.width() ), ui.width() );
	container.rect.h = std::clamp( container.rect.h, std::min( ui.px( 100 ), ui.height() ), ui.height() );
	container.rect.x = std::clamp( container.rect.x, 0, ui.width() - container.rect.w );
	container.rect.y = std::clamp( container.rect.y, 0, ui.height() - container.rect.h );
	container.open = 1;
	if ( std::exchange( m_raise, false ) ) {
		mu_bring_to_front( &mu, &container );
	}
	const ui::Rect rect = container.rect;
	mu_begin_window_ex( &mu, m_name, rect, MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL );
	ui::Rect area = rect;
	const ui::Rect bar = ui::cutTop( area, ui.rowHeight() );
	ui::Rect caption = bar;
	const ui::Rect closeRect = ui::cutRight( caption, bar.h );

	const ui::Id move = ui.id( "!move" );
	mu_update_control( &mu, move, caption, 0 );
	if ( mu.focus == move && mu.mouse_down == MU_MOUSE_LEFT ) {
		container.rect.x += mu.mouse_delta.x;
		container.rect.y += mu.mouse_delta.y;
	}
	ui.drawRect( bar, ui.theme().title );
	ui.drawText( ui::inset( caption, ui.px( 4 ) ), title, ui.theme().text );
	mu_layout_set_next( &mu, closeRect, 0 );
	const bool closed = ui::iconButton( ui, ":close", "Close" );

	// the border resizes the window
	const int edge = ui.px( 5 );
	const ui::Rect right{ rect.x + rect.w - edge, area.y, edge, area.h - edge }, bottom{ rect.x, rect.y + rect.h - edge, rect.w - edge * 3, edge };
	const ui::Rect corner{ rect.x + rect.w - edge * 3, rect.y + rect.h - edge, edge * 3, edge };
	const auto resize = [&]( const char* name, const ui::Rect& handle, bool x, bool y ){
		const ui::Id id = ui.id( name );
		mu_update_control( &mu, id, handle, 0 );
		if ( mu.focus == id && mu.mouse_down == MU_MOUSE_LEFT ) {
			container.rect.w += x ? mu.mouse_delta.x : 0;
			container.rect.h += y ? mu.mouse_delta.y : 0;
		}
		if ( mu.hover == id || mu.focus == id ) {
			using Cursor = shell::Shell::Cursor;
			shell::globalShell().setCursor( x && y ? Cursor::SizeNWSE : x ? Cursor::SizeH : Cursor::SizeV );
		}
	};
	resize( "!right", right, true, false );
	resize( "!bottom", bottom, false, true );
	resize( "!corner", corner, true, true );
	ui::cutRight( area, edge );
	ui::cutBottom( area, edge );
	ui::cutLeft( area, edge );

	content( area );
	ui.drawBox( rect, ui.theme().border );
	mu_end_window( &mu );
	return !closed;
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
	ui::tabs( ui, "!pages", labels, g_current );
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
