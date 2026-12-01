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

#include "trisoup.h"

#include <array>
#include <map>

namespace
{
constexpr const char* g_triSoupColour = "(0.5 0.5 0.5)";

// Same outward winding as aabb_draw_flatshade() and aabb_testselect().
const unsigned int g_triSoupBoxQuads[6][4] = {
	{ 2, 1, 5, 6 }, // +X
	{ 1, 0, 4, 5 }, // +Y
	{ 0, 1, 2, 3 }, // +Z
	{ 0, 3, 7, 4 }, // -X
	{ 3, 2, 6, 7 }, // -Y
	{ 7, 6, 5, 4 }, // -Z
};

void TriSoup_appendQuadIndices( std::vector<RenderIndex>& indices, RenderIndex i0, RenderIndex i1, RenderIndex i2, RenderIndex i3 ){
	indices.push_back( i0 );
	indices.push_back( i1 );
	indices.push_back( i2 );
	indices.push_back( i0 );
	indices.push_back( i2 );
	indices.push_back( i3 );
}
}

Shader* TriSoup::m_state_fill = 0;
Shader* TriSoup::m_state_wire = 0;
Shader* TriSoup::m_state_point = 0;
Shader* TriSoup::m_state_bigpoint = 0;
Shader* TriSoup::m_state_facewire = 0;
Shader* TriSoup::m_state_highlight = 0;

void TriSoup_Construct(){
	TriSoup::m_state_fill = GlobalShaderCache().capture( g_triSoupColour );
	TriSoup::m_state_wire = GlobalShaderCache().capture( "<1 1 1>" );
	TriSoup::m_state_point = GlobalShaderCache().capture( "$POINT" );
	TriSoup::m_state_bigpoint = GlobalShaderCache().capture( "$BIGPOINT" );
	TriSoup::m_state_facewire = GlobalShaderCache().capture( "$LATTICE" );
	TriSoup::m_state_highlight = GlobalShaderCache().capture( "$CAM_HIGHLIGHT" );
}

void TriSoup_Destroy(){
	GlobalShaderCache().release( "$CAM_HIGHLIGHT" );
	GlobalShaderCache().release( "$LATTICE" );
	GlobalShaderCache().release( "$BIGPOINT" );
	GlobalShaderCache().release( "$POINT" );
	GlobalShaderCache().release( "<1 1 1>" );
	GlobalShaderCache().release( g_triSoupColour );
	TriSoup::m_state_highlight = 0;
	TriSoup::m_state_facewire = 0;
	TriSoup::m_state_bigpoint = 0;
	TriSoup::m_state_point = 0;
	TriSoup::m_state_wire = 0;
	TriSoup::m_state_fill = 0;
}

void TriSoup::rebuildEdges(){
	m_edges.clear();

	std::map<std::pair<RenderIndex, RenderIndex>, std::size_t> uniqueEdges;
	for ( std::size_t i = 0; i + 2 < m_indices.size(); i += 3 )
	{
		for ( std::size_t corner = 0; corner != 3; ++corner )
		{
			RenderIndex first = m_indices[i + corner];
			RenderIndex second = m_indices[i + ( corner + 1 ) % 3];
			if ( first == second || first >= m_vertices.size() || second >= m_vertices.size() ) {
				continue;
			}
			if ( second < first ) {
				std::swap( first, second );
			}

			const auto edge = std::make_pair( first, second );
			if ( uniqueEdges.emplace( edge, m_edges.size() ).second ) {
				m_edges.emplace_back( first, second );
			}
		}
	}
}

void TriSoup::constructPrefab( const AABB& aabb, ETriSoupPrefab prefab, int axis ){
	m_vertices.clear();
	m_indices.clear();

	if ( !aabb_valid( aabb ) ) {
		topologyChanged();
		return;
	}

	const std::array<Vector3, 8> corners = aabb_corners( aabb );

	if ( prefab == ETriSoupPrefab::Box ) {
		m_vertices.assign( corners.begin(), corners.end() );
		m_indices.reserve( 36 );
		for ( const auto& quad : g_triSoupBoxQuads )
		{
			TriSoup_appendQuadIndices( m_indices, quad[0], quad[1], quad[2], quad[3] );
		}
		topologyChanged();
		return;
	}

	std::size_t face;
	switch ( axis )
	{
	case 2: // XY: the +Z face of the work zone.
		face = 2;
		break;
	case 1: // XZ: the -Y face of the work zone, towards the XZ viewer.
		face = 4;
		break;
	case 0: // YZ: the -X face of the work zone, towards the YZ viewer.
		face = 3;
		break;
	default:
		ERROR_MESSAGE( "invalid view-type" );
		topologyChanged();
		return;
	}

	const unsigned int* quad = g_triSoupBoxQuads[face];
	m_vertices.reserve( 4 );
	m_indices.reserve( 6 );
	for ( std::size_t i = 0; i != 4; ++i )
	{
		m_vertices.push_back( corners[quad[i]] );
	}
	TriSoup_appendQuadIndices( m_indices, 0, 1, 2, 3 );
	topologyChanged();
}

void TriSoup::UpdateCachedData(){
	for ( auto *observer : m_observers )
	{
		observer->geometryChanged();
	}

	m_renderVertices.clear();
	m_aabb_local = AABB();

	if ( m_verticesTransformed.empty()
	  || m_indicesTransformed.empty()
	  || m_indicesTransformed.size() % 3 != 0 ) {
		return;
	}

	for ( const auto& vertex : m_verticesTransformed )
	{
		aabb_extend_by_point_safe( m_aabb_local, vertex );
	}

	m_renderVertices.reserve( m_indicesTransformed.size() );
	for ( std::size_t i = 0; i < m_indicesTransformed.size(); i += 3 )
	{
		const RenderIndex i0 = m_indicesTransformed[i];
		const RenderIndex i1 = m_indicesTransformed[i + 1];
		const RenderIndex i2 = m_indicesTransformed[i + 2];
		if ( i0 >= m_verticesTransformed.size()
		  || i1 >= m_verticesTransformed.size()
		  || i2 >= m_verticesTransformed.size() ) {
			m_renderVertices.clear();
			m_aabb_local = AABB();
			return;
		}

		const Vector3& p0 = m_verticesTransformed[i0];
		const Vector3& p1 = m_verticesTransformed[i1];
		const Vector3& p2 = m_verticesTransformed[i2];

		// Radiant uses clockwise OpenGL front faces, hence the reversed cross.
		Vector3 normal = vector3_cross( vector3_subtracted( p2, p0 ), vector3_subtracted( p1, p0 ) );
		if ( vector3_length_squared( normal ) > 1e-12 ) {
			vector3_normalise( normal );
		}
		else
		{
			normal = Vector3( 0, 0, 0 );
		}

		m_renderVertices.emplace_back( p0, normal );
		m_renderVertices.emplace_back( p1, normal );
		m_renderVertices.emplace_back( p2, normal );
	}

	if ( !m_transformChanged ) {
		SceneChangeNotify();
	}
}
