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

static void theme_set( ETheme theme ){
	s_theme = theme;
	switch ( theme )
	{
	case ETheme::Default:
	case ETheme::Fusion:
	case ETheme::BlenderLight:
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

void theme_construct_menu( Menu *menu ){
	Menu* submenu = menu->addMenu( "GUI Theme" );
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
}

void theme_registerGlobalPreference( class PreferenceSystem& preferences ){
	preferences.registerPreference( "GUITheme", makeIntStringImportCallback( ThemeImportCaller() ), makeIntStringExportCallback( ThemeExportCaller() ) );
	preferences.registerPreference( "GUIFontOffset", IntImportStringCaller( g_GuiFontOffset ), IntExportStringCaller( g_GuiFontOffset ) );
}
