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

#include <cstddef>
#include <utility>
#include <vector>
#include "string/string.h"

void build_set_variable( const char* name, const char* value );

/// \brief Marker produced by the [NoAutoRun] build variable. A command that
/// evaluates to exactly this marker is removed from the build and suppresses
/// the "Run Engine After Compile" preference for that build only.
inline constexpr const char* RADIANT_NO_AUTO_RUN_MARKER = "$RADIANT_NO_AUTO_RUN$";

/// \brief Evaluates the selected build. If allowRunEngine is not null it is set
/// to false when the build contains the [NoAutoRun] marker.
std::vector<CopiedString> build_construct_commands( size_t buildIdx, bool* allowRunEngine = nullptr );

/// \brief (name, step_count) for every entry of the build project, in menu order.
std::vector<std::pair<CopiedString, std::size_t>> Build_listEntries();

void DoBuildMenu();

void BuildMenu_Construct();
void BuildMenu_Destroy();

void Build_constructMenu( class QMenu* menu );
extern QMenu* g_bsp_menu;

void Build_runRecentExecutedBuild();
