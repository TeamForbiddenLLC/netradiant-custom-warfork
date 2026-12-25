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
#pragma once

/// \file
/// \brief Places of the toolbars of the main window. They can be dragged by their handle to each side and out of the bars.

#include "ui/ui.h"

/// \brief Builds the toolbars at the sides of \p area and leaves the rest of it.
/// \return true if they were clicked with the right mouse button
bool ToolBars_build( ui::Ui& ui, ui::Rect& area );
/// \brief Builds what is in front of the rest: floating toolbars, and where a dragged one will land.
/// \return the same as ToolBars_build()
bool ToolBars_buildFloating( ui::Ui& ui );
void ToolBars_resetPlaces();
void ToolBars_registerPreferences();
