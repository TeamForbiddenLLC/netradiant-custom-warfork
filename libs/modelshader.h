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

#include "string/string.h"
#include "os/path.h"

/// \brief Returns the shader-cache name a model surface should be rendered
/// with. Editor-only helper materials that are not real world shaders (they
/// have no texture anywhere, not even under textures/) are drawn as flat
/// coloured surfaces via hardcoded render states in radiant/renderstate.cpp,
/// like the point entity visuals, instead of the missing-texture checker.
/// Only model surfaces route through here; the original material name is
/// kept on the surface for saving and compiling.
inline const char* model_surface_shader_state( const char* shader ){
	// Model loaders rewrite bare material names to "<model dir>/<name>"
	// ("texture is likely in the folder where model is"), so match on the
	// final path component.
	if ( string_equal_nocase( path_get_filename_start( shader ), "tag_light" ) ) {
		return "$TAG_LIGHT";
	}
	return shader;
}
