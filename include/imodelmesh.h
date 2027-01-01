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

#include "generic/constant.h"

#include <cstddef>
#include <vector>

/// \brief Read-only access to the mesh data of a loaded model (the same data
/// used for visualization).
/// Implemented as a scene::Node cast by model loader plugins (assmodel's
/// PicoModelNode). Geometry is in the model's local space; the surface shader
/// is the material/surface name before any entity _remap keys are applied.
struct ModelMeshVertex
{
	float m_position[3];
	float m_normal[3];
	float m_texcoord[2];
};

struct ModelMeshSurfaceData
{
	std::vector<ModelMeshVertex> m_vertices;
	// Triangle list: 3 indices per face into m_vertices.
	std::vector<unsigned int> m_indices;
	bool m_hasNormals = false;
	bool m_hasTexCoords = false;
};

class ModelMesh
{
public:
	INTEGER_CONSTANT( Version, 1 );
	STRING_CONSTANT( Name, "ModelMesh" );

	virtual ~ModelMesh(){
	}

	virtual std::size_t meshSurfaceCount() const = 0;
	// Raw surface material/surface shader name (before entity _remap keys).
	virtual const char* meshSurfaceShader( std::size_t index ) const = 0;
	// Copies the surface's vertices and triangle indices into \p out.
	virtual void meshSurfaceGeometry( std::size_t index, ModelMeshSurfaceData& out ) const = 0;
};
