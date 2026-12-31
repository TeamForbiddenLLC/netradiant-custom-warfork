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

#include "trisoup.h"

ComponentSelectionState TriSoup_remapFaceChildrenSelection( TriSoup& triSoup, const ComponentSelectionState& selection, const TriSoupCreatedFaces& createdFaces );

void TriSoup_registerCommands();
void TriSoup_constructMenu( class QMenu* menu );
bool TriSoup_DeleteSelectedFaces();
void TriSoup_ComponentModeChanged();

// Clipper integration: slice selected trisoup primitives by a world-space
// plane. `split` keeps both sides; clip keeps the back/on side.
void TriSoup_SliceSelectedByPlane( scene::Graph& graph, const Plane3& plane, bool split );
// Sets (or clears, with an invalid plane) the clipper cut-line preview on
// selected visible trisoup instances.
void TriSoup_SetClipPlane( scene::Graph& graph, const Plane3& plane );
// Auto UV with explicit settings: face-aligned (axisMode=false) or world-axis
// (axisMode=true; axis -1 = dominant normal axis, 0/1/2 = X/Y/Z) and scale
// multipliers over the default texture scale. Undoable; no-op when unchanged.
void TriSoup_AutoUVSelected( bool axisMode, int axis, float scaleU, float scaleV );
// Texture assignment: sets the shader of every selected visible trisoup
// primitive (whole primitive, one shader per surface).
void Scene_TriSoupSetShader_Selected( scene::Graph& graph, const char* name );
// Reports the shader of the first selected visible trisoup primitive; returns
// true when at least one selected trisoup exists.
bool Scene_TriSoupGetShader_Selected( scene::Graph& graph, CopiedString& name );
