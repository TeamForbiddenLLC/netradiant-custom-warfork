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

#pragma once

/// \file
/// \brief The side panel with tabs. It is a part of the main window or floats in front of it.

#include "generic/callback.h"
#include "panel.h"

void GroupDialog_Construct();
void GroupDialog_Destroy();

inline void RawStringExport( const char* string, const StringImportCallback& importer ){
	importer( string );
}
typedef ConstPointerCaller<char, void(const StringImportCallback&), RawStringExport> RawStringExportCaller;

/// \brief \p panel is not owned.
/// \return \p panel
Panel* GroupDialog_addPage( const char* tabLabel, Panel* panel, const StringExportCallback& title );
void GroupDialog_removePages();

void GroupDialog_show();
bool GroupDialog_isShown();
/// \brief Shows the page. If it is shown already, hides the side panel.
void GroupDialog_showPage( Panel* page );
void GroupDialog_updatePageTitle( Panel* page );

/// \brief Builds the side panel as a part of the main window.
void GroupDialog_build( ui::Ui& ui, const ui::Rect& rect );
/// \brief Builds it as a floating window, if it is shown.
void GroupDialog_buildFloating( ui::Ui& ui );
