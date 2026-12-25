/*
   PrtView plugin for GtkRadiant
   Copyright (C) 2001 Geoffrey Dewan, Loki software and qeradiant.com

   This library is free software; you can redistribute it and/or
   modify it under the terms of the GNU Lesser General Public
   License as published by the Free Software Foundation; either
   version 2.1 of the License, or (at your option) any later version.

   This library is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
   Lesser General Public License for more details.

   You should have received a copy of the GNU Lesser General Public
   License along with this library; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include "ConfigDialog.h"

#include "iscenegraph.h"
#include "ipluginui.h"

#include "prtview.h"
#include "portals.h"

#include <cmath>


static void OnColor( PackedColour& clr ){
	Vector3 color( RGB_UNPACK_R( clr ) / 255.f, RGB_UNPACK_G( clr ) / 255.f, RGB_UNPACK_B( clr ) / 255.f );
	if ( GlobalRadiant().m_pfnColorDialog( color, "Choose Color" ) )
	{
		clr = RGB_PACK( color[0] * 255, color[1] * 255, color[2] * 255 );
		Portals_shadersChanged();
		SceneChangeNotify();
	}
}

namespace
{
const std::string c_zbuffer[] = {
	"Z-Buffer Test and Write (recommended for solid or no polygons)",
	"Z-Buffer Test Only (recommended for transparent polygons)",
	"Z-Buffer Off",
};

class ConfigWindow final : public PluginWindow
{
	/// \brief Content of a group, which is disabled while the group is not checked.
	struct Group
	{
		ui::Rect rect;
		bool enabled;
	};

	static void changed( ui::Ui& ui, bool changeShaders ){
		ui.post( [changeShaders]{
			if ( changeShaders )
				Portals_shadersChanged();
			SceneChangeNotify();
		} );
	}
	static ui::Rect line( ui::Ui& ui, Group& group ){
		const ui::Rect rect = ui::cutTop( group.rect, ui.rowHeight() );
		ui::cutTop( group.rect, ui.px( 4 ) );
		return rect;
	}
	/// \brief Shows that a widget is disabled. It has got a copy of the value.
	static void fade( ui::Ui& ui, const ui::Rect& rect ){
		ui::Color color = ui.theme().window;
		color.a = 150;
		ui.drawRect( rect, color );
	}
	static bool check( ui::Ui& ui, const ui::Rect& rect, const char* name, bool& param, bool enabled ){
		bool value = param;
		mu_layout_set_next( &ui.mu(), rect, 0 );
		ui::checkbox( ui, name, value );
		if ( !enabled ) {
			fade( ui, rect );
			return false;
		}
		return std::exchange( param, value ) != value;
	}
	/// \param lines of the content
	static Group add_group( ui::Ui& ui, Group& parent, const char *name, bool& param, float lines, bool changeShaders ){
		ui::Rect frame = ui::cutTop( parent.rect, int( lines * ( ui.rowHeight() + ui.px( 4 ) ) ) + ui.rowHeight() + ui.px( 4 ) );
		ui::cutTop( parent.rect, ui.px( 4 ) );
		ui.drawBox( frame, ui.theme().border );
		frame = ui::inset( frame, ui.px( 6 ) );
		frame.y -= ui.px( 4 );
		if ( check( ui, ui::cutTop( frame, ui.rowHeight() ), name, param, parent.enabled ) ) {
			changed( ui, changeShaders );
		}
		return { frame, parent.enabled && param };
	}
	static void add_color( ui::Ui& ui, Group& group, PackedColour& color ){
		ui::Rect rect = line( ui, group );
		mu_layout_set_next( &ui.mu(), ui::cutRight( rect, ui.px( 80 ) ), 0 );
		mu_push_id( &ui.mu(), &color, sizeof( &color ) );
		if ( ui::button( ui, "Color", group.enabled ) ) {
			ui.post( [&color]{ OnColor( color ); } );
		}
		mu_pop_id( &ui.mu() );
	}
	static void add_slider( ui::Ui& ui, Group& group, int& param, int min, int max, const char *prefix, const char *suffix, bool changeShaders ){
		ui::Rect rect = line( ui, group );
		ui::Rect label = ui::cutLeft( rect, ui.px( 120 ) );
		ui.drawText( label, prefix + std::to_string( param ) + suffix, group.enabled ? ui.theme().text : ui.theme().textDisabled );
		float number = param;
		mu_push_id( &ui.mu(), &param, sizeof( &param ) );
		mu_layout_set_next( &ui.mu(), rect, 0 );
		ui::slider( ui, "!slider", number, min, max, "" );
		mu_pop_id( &ui.mu() );
		if ( !group.enabled ) {
			fade( ui, rect );
			return;
		}
		int value = std::lround( number );
		for ( ui::Event& event : ui.events() )
			if ( event.type == ui::Event::Wheel && !event.consumed && event.wheel != 0 && mu_mouse_over( &ui.mu(), rect ) ) {
				event.consumed = true;
				value = std::clamp( value + ( event.wheel > 0 ? 3 : -3 ), min, max );
			}
		if ( std::exchange( param, value ) != value ) {
			changed( ui, changeShaders );
		}
	}

	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		Group dialog{ ui::inset( rect, ui.px( 6 ) ), true };
		{
			Group view = add_group( ui, dialog, "3D View", portals.show_3d, 10.6, false );
			{
				Group group = add_group( ui, view, "Lines", portals.lines, 2, false );
				add_slider( ui, group, portals.width_3d, 1, 10, "Width = ", "", true );
				add_color( ui, group, portals.color_3d );
			}
			{
				Group group = add_group( ui, view, "Polygons", portals.polygons, 1, false );
				add_slider( ui, group, portals.opacity_3d, 0, 100, "Opacity = ", "%", false );
			}
			{
				Group group = add_group( ui, view, "Fog", portals.fog, 1, true );
				add_color( ui, group, portals.color_fog );
			}
			{
				Group group = add_group( ui, view, "Cubic clipper", portals.clip, 1, false );
				add_slider( ui, group, portals.clip_range, 64, 8192, "Clip range = ", "", false );
			}
			mu_layout_set_next( &ui.mu(), line( ui, view ), 0 );
			if ( view.enabled ) {
				if ( ui::combo( ui, "!zbuffer", portals.zbuffer, c_zbuffer ) ) {
					changed( ui, true );
				}
			}
			else {
				std::string text = c_zbuffer[portals.zbuffer];
				ui::textField( ui, "!zbuffer", text, { .enabled = false } );
			}
		}
		for ( const auto& [ name, param ] : { std::pair<const char*, bool*>( "Draw Hint Portals", &portals.draw_hints ), { "Draw Regular Portals", &portals.draw_nonhints } } )
		{
			ui::Rect rect = line( ui, dialog );
			const int width = ui.font().width( name ) + ui.px( 24 );
			ui::cutLeft( rect, ( rect.w - width ) / 2 );
			if ( check( ui, ui::cutLeft( rect, width ), name, *param, true ) ) {
				changed( ui, false );
			}
		}
		{
			Group group = add_group( ui, dialog, "2D View Lines", portals.show_2d, 2, false );
			add_slider( ui, group, portals.width_2d, 1, 10, "Width = ", "", true );
			add_color( ui, group, portals.color_2d );
		}
	}
};
ConfigWindow g_configWindow;
}

void DoConfigDialog(){
	static IToolWindow& window = GlobalPluginUi().createWindow( g_configWindow, "!prtview", "Portal Viewer Configuration", { 300, 60, 450, 516 } );
	window.show();
}
