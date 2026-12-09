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

#include "selection_.h"
#include "trisoup.h"

class TriSoupCutManipulator : public Manipulator
{
public:
	virtual void cancel() = 0;
};

TriSoupCutManipulator* New_TriSoupCutManipulator();
bool TriSoupCut_Begin( TriSoupInstance& instance, TriSoupId face );
bool TriSoupCut_BeginPath( TriSoupInstance& instance, const std::set<TriSoupId>& faces, const ComponentSelectionState& selection );
void TriSoupCut_Cancel();
bool TriSoupCut_IsActive();
// Returns true when Enter/Backspace/Delete was consumed by the active path tool.
bool TriSoupCut_HandleKey( int key );
// Removes the last path point. Returns true whenever the cut tool consumed the
// delete request, so ordinary component deletion never runs during a cut.
bool TriSoupCut_HandleDeleteKey();
