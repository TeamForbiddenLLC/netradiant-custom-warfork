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

#include "theme.h"

#include "gtkutil/menu.h"
#include "mainframe.h"
#include "preferences.h"
#include "preferencesystem.h"
#include "shell/shell.h"
#include "stringio.h"

enum class ETheme{
	Default = 0,
	Fusion,
	Dark,
	Darker,
	GreyBlue2,
	BlenderDark,
	BlenderLight,
};

static ETheme s_theme = ETheme::Dark;
int g_GuiFontOffset = 0;

// colours of the original style sheets
static ui::Theme theme_greyBlue2(){
	using ui::rgb;
	return {
		.text = rgb( 220, 220, 220 ), .textDisabled = rgb( 140, 140, 140 ), .border = rgb( 114, 114, 114 ),
		.window = rgb( 84, 84, 84 ), .title = rgb( 48, 48, 48 ), .panel = rgb( 64, 64, 64 ),
		.button = rgb( 48, 48, 48 ), .buttonHover = rgb( 74, 74, 74 ), .buttonActive = rgb( 71, 114, 179 ),
		.field = rgb( 38, 38, 38 ), .fieldHover = rgb( 48, 48, 48 ), .fieldFocus = rgb( 29, 29, 29 ),
		.scrollBase = rgb( 64, 64, 64 ), .scrollThumb = rgb( 100, 100, 100 ),
		.accent = rgb( 96, 155, 243 ), .selection = rgb( 71, 114, 179 ), .tooltip = rgb( 29, 29, 29 ),
	};
}

static ui::Theme theme_blenderDark(){
	using ui::rgb;
	return {
		.text = rgb( 230, 230, 230 ), .textDisabled = rgb( 130, 130, 130 ), .border = rgb( 0, 0, 0 ),
		.window = rgb( 48, 48, 48 ), .title = rgb( 24, 24, 24 ), .panel = rgb( 61, 61, 61 ),
		.button = rgb( 84, 84, 84 ), .buttonHover = rgb( 101, 101, 101 ), .buttonActive = rgb( 122, 89, 61 ),
		.field = rgb( 40, 40, 40 ), .fieldHover = rgb( 48, 48, 48 ), .fieldFocus = rgb( 32, 32, 32 ),
		.scrollBase = rgb( 64, 64, 64 ), .scrollThumb = rgb( 101, 101, 101 ),
		.accent = rgb( 225, 146, 46 ), .selection = rgb( 150, 98, 34 ), .tooltip = rgb( 29, 29, 29 ),
	};
}

static ui::Theme theme_blenderLight(){
	using ui::rgb;
	return {
		.text = rgb( 26, 26, 26 ), .textDisabled = rgb( 110, 110, 110 ), .border = rgb( 77, 77, 77 ),
		.window = rgb( 179, 179, 179 ), .title = rgb( 153, 153, 153 ), .panel = rgb( 192, 192, 192 ),
		.button = rgb( 219, 219, 219 ), .buttonHover = rgb( 241, 241, 241 ), .buttonActive = rgb( 158, 196, 255 ),
		.field = rgb( 204, 204, 204 ), .fieldHover = rgb( 230, 230, 230 ), .fieldFocus = rgb( 240, 240, 240 ),
		.scrollBase = rgb( 140, 140, 140 ), .scrollThumb = rgb( 90, 90, 90 ),
		.accent = rgb( 50, 92, 160 ), .selection = rgb( 130, 170, 230 ), .tooltip = rgb( 230, 230, 230 ),
	};
}

static void theme_set( ETheme theme ){
	s_theme = theme;
	switch ( theme )
	{
	case ETheme::GreyBlue2:
		shell::globalShell().ui().setTheme( theme_greyBlue2() );
		break;
	case ETheme::BlenderDark:
		shell::globalShell().ui().setTheme( theme_blenderDark() );
		break;
	case ETheme::BlenderLight:
		shell::globalShell().ui().setTheme( theme_blenderLight() );
		break;
	case ETheme::Default:
	case ETheme::Fusion:
		shell::globalShell().ui().setTheme( ui::Theme::light() );
		break;
	case ETheme::Darker:
		shell::globalShell().ui().setTheme( ui::Theme::darker() );
		break;
	default:
		shell::globalShell().ui().setTheme( ui::Theme::dark() );
		break;
	}
}

static void font_setSize(){
	ui::Ui& ui = shell::globalShell().ui();
	const int size = ui.px( 15 + g_GuiFontOffset );
	ui.font().setSize( size );
	ui.monoFont().setSize( size );
	ui.requestRedraw();
}

void gui_font_apply(){
	// the interface sets its own size when the window comes to a display with another scale
	static int s_scale; // 0 before the first frame
	static shell::CallbackTimer s_timer( []{
		const int scale = shell::globalShell().ui().px( 1000 );
		if ( std::exchange( s_scale, scale ) != scale ) {
			font_setSize();
		}
	}, 200, true );
	static bool s_changed;
	if ( g_GuiFontOffset != 0 || s_changed ) {
		s_changed = true;
		s_scale = shell::globalShell().ui().px( 1000 );
		if ( s_scale != 0 ) {
			font_setSize();
		}
		s_timer.start();
	}
}

void theme_construct_menu( Menu *menu ){
	Menu* submenu = menu->addMenu( "GUI Theme" );
	submenu->tearOff = true;
	int index = 0;
	for( const auto *name : { "Default", "Fusion", "Dark", "Darker", "GreyBlue2", "BlenderDark", "BlenderLight" } )
	{
		const ETheme theme = static_cast<ETheme>( index++ );
		submenu->addAction( name, [theme]{ theme_set( theme ); } )->checked = [theme]{ return s_theme == theme; };
	}
}

void ThemeImport( int value ){
	s_theme = static_cast<ETheme>( value );
}
typedef FreeCaller<void(int), ThemeImport> ThemeImportCaller;

void ThemeExport( const IntImportCallback& importer ){
	importer( static_cast<int>( s_theme ) );
}
typedef FreeCaller<void(const IntImportCallback&), ThemeExport> ThemeExportCaller;


void theme_construct(){
	theme_set( s_theme ); // set theme here, not in importer, so it's set on the very 1st start too (when there is no preference to load)
	gui_font_apply();
}

void theme_registerGlobalPreference( class PreferenceSystem& preferences ){
	preferences.registerPreference( "GUITheme", makeIntStringImportCallback( ThemeImportCaller() ), makeIntStringExportCallback( ThemeExportCaller() ) );
	preferences.registerPreference( "GUIFontOffset", IntImportStringCaller( g_GuiFontOffset ), IntExportStringCaller( g_GuiFontOffset ) );
}
