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
#include <set>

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

void TriSoup_appendTriangle( std::vector<TriSoupTriangle>& triangles, TriSoupId sourceFace, TriSoupId i0, TriSoupId i1, TriSoupId i2 ){
	triangles.emplace_back( sourceFace, std::array<TriSoupId, 3>{ i0, i1, i2 } );
}

void TriSoup_buildIndices( const std::vector<TriSoupTriangle>& triangles, std::vector<RenderIndex>& indices ){
	indices.clear();
	indices.reserve( triangles.size() * 3 );
	for ( const auto& triangle : triangles )
	{
		indices.push_back( triangle.m_vertices[0] );
		indices.push_back( triangle.m_vertices[triangle.m_reversed ? 2 : 1] );
		indices.push_back( triangle.m_vertices[triangle.m_reversed ? 1 : 2] );
	}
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

void TriSoup::rebuildTriangleLookup(){
	m_faceIndices.clear();
	for ( std::size_t i = 0; i != m_faces.size(); ++i )
	{
		m_faceIndices.emplace( m_faces[i].m_id, i );
	}
	m_faceTriangles.clear();
	for ( std::size_t i = 0; i != m_triangles.size(); ++i )
	{
		m_faceTriangles[m_triangles[i].m_sourceFace].push_back( i );
	}
}

void TriSoup::tessellate(){
	m_triangles.clear();
	m_indices.clear();

	for ( const auto& face : m_faces )
	{
		const auto& loop = face.m_vertices;
		if ( loop.size() < 3 ) {
			continue;
		}

		if ( loop.size() == 3 ) {
			TriSoup_appendTriangle( m_triangles, face.m_id, loop[0], loop[1], loop[2] );
		}
		else if ( loop.size() == 4 && face.m_diagonal == 1 ) {
			TriSoup_appendTriangle( m_triangles, face.m_id, loop[1], loop[2], loop[3] );
			TriSoup_appendTriangle( m_triangles, face.m_id, loop[1], loop[3], loop[0] );
		}
		else if ( loop.size() == 4 ) {
			TriSoup_appendTriangle( m_triangles, face.m_id, loop[0], loop[1], loop[2] );
			TriSoup_appendTriangle( m_triangles, face.m_id, loop[0], loop[2], loop[3] );
		}
		else
		{
			// Only convex n-gons may use this simple fan. Concave n-gons need a
			// dedicated triangulator before topology operations create them.
			for ( std::size_t i = 1; i + 1 < loop.size(); ++i )
			{
				TriSoup_appendTriangle( m_triangles, face.m_id, loop[0], loop[i], loop[i + 1] );
			}
		}
	}

	rebuildTriangleLookup();
	TriSoup_buildIndices( m_triangles, m_indices );
}

void TriSoup::rebuildEdges(){
	m_edges.clear();
	m_edgeAdjacency.clear();

	std::map<std::pair<TriSoupId, TriSoupId>, std::size_t> uniqueEdges;
	auto appendEdge = [this, &uniqueEdges]( TriSoupId first, TriSoupId second, bool tessellationOnly ){
		if ( first == second
		  || m_vertexIndices.find( first ) == m_vertexIndices.end()
		  || m_vertexIndices.find( second ) == m_vertexIndices.end() ) {
			return;
		}
		if ( second < first ) {
			std::swap( first, second );
		}

		const auto key = std::make_pair( first, second );
		const auto inserted = uniqueEdges.emplace( key, m_edges.size() );
		if ( inserted.second ) {
			m_edges.emplace_back( first, second, tessellationOnly );
		}
		else if ( !tessellationOnly ) {
			m_edges[inserted.first->second].m_tessellationOnly = false;
		}
	};

	for ( const auto& face : m_faces )
	{
		const auto& loop = face.m_vertices;
		if ( loop.empty() ) {
			continue;
		}
		for ( std::size_t corner = 0; corner != loop.size(); ++corner )
		{
			const TriSoupId first = loop[corner];
			const TriSoupId second = loop[( corner + 1 ) % loop.size()];
			appendEdge( first, second, false );
			if ( first != second
			  && m_vertexIndices.find( first ) != m_vertexIndices.end()
			  && m_vertexIndices.find( second ) != m_vertexIndices.end() ) {
				m_edgeAdjacency[TriSoup_edgeKey( first, second )].emplace_back( face.m_id, corner );
			}
		}
	}

	for ( std::size_t i = 0; i + 2 < m_indices.size(); i += 3 )
	{
		for ( std::size_t corner = 0; corner != 3; ++corner )
		{
			appendEdge( m_indices[i + corner], m_indices[i + ( corner + 1 ) % 3], true );
		}
	}
}

void TriSoup::constructPrefab( const AABB& aabb, ETriSoupPrefab prefab, int axis ){
	m_vertices.clear();
	m_faces.clear();
	m_triangles.clear();
	m_indices.clear();
	m_nextId = 0;

	if ( !aabb_valid( aabb ) ) {
		tessellate();
		topologyChanged();
		return;
	}

	const std::array<Vector3, 8> corners = aabb_corners( aabb );

	if ( prefab == ETriSoupPrefab::Box ) {
		for ( std::size_t i = 0; i != corners.size(); ++i )
		{
			m_vertices.emplace_back( static_cast<TriSoupId>( i ), corners[i] );
		}
		m_nextId = static_cast<TriSoupId>( m_vertices.size() );
		for ( const auto& quad : g_triSoupBoxQuads )
		{
			m_faces.emplace_back( m_nextId++, std::vector<TriSoupId>{ quad[0], quad[1], quad[2], quad[3] } );
		}
		tessellate();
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
		tessellate();
		topologyChanged();
		return;
	}

	const unsigned int* quad = g_triSoupBoxQuads[face];
	m_vertices.reserve( 4 );
	for ( std::size_t i = 0; i != 4; ++i )
	{
		m_vertices.emplace_back( static_cast<TriSoupId>( i ), corners[quad[i]] );
	}
	m_nextId = static_cast<TriSoupId>( m_vertices.size() );
	m_faces.emplace_back( m_nextId++, std::vector<TriSoupId>{ 0, 1, 2, 3 } );
	tessellate();
	topologyChanged();
}

bool TriSoup::flipFaceDiagonal( TriSoupId faceId ){
	const auto faceFound = m_faceIndices.find( faceId );
	if ( faceFound == m_faceIndices.end() ) {
		return false;
	}

	TriSoupFace& face = m_faces[faceFound->second];
	if ( face.m_vertices.size() != 4 ) {
		return false;
	}

	const auto triangleFound = m_faceTriangles.find( faceId );
	if ( triangleFound == m_faceTriangles.end() || triangleFound->second.size() != 2 ) {
		return false;
	}

	const std::size_t oldFirst = triangleFound->second[0];
	const std::size_t oldSecond = triangleFound->second[1];
	const bool firstReversed = m_triangles[oldFirst].m_reversed;
	const bool secondReversed = m_triangles[oldSecond].m_reversed;

	face.m_diagonal = face.m_diagonal == 1 ? 0 : 1;
	const auto& loop = face.m_vertices;
	std::array<TriSoupId, 3> corners0;
	std::array<TriSoupId, 3> corners1;
	if ( face.m_diagonal == 1 ) {
		corners0 = { loop[1], loop[2], loop[3] };
		corners1 = { loop[1], loop[3], loop[0] };
	}
	else
	{
		corners0 = { loop[0], loop[1], loop[2] };
		corners1 = { loop[0], loop[2], loop[3] };
	}

	m_triangles[oldFirst] = TriSoupTriangle( faceId, corners0, firstReversed );
	m_triangles[oldSecond] = TriSoupTriangle( faceId, corners1, secondReversed );
	if ( m_trianglesTransformed.size() == m_triangles.size() ) {
		m_trianglesTransformed[oldFirst] = m_triangles[oldFirst];
		m_trianglesTransformed[oldSecond] = m_triangles[oldSecond];
	}

	const auto writeIndices = [this]( std::size_t triangle ){
		const TriSoupTriangle& source = m_triangles[triangle];
		m_indices[triangle * 3] = source.m_vertices[0];
		m_indices[triangle * 3 + 1] = source.m_vertices[source.m_reversed ? 2 : 1];
		m_indices[triangle * 3 + 2] = source.m_vertices[source.m_reversed ? 1 : 2];
	};
	writeIndices( oldFirst );
	writeIndices( oldSecond );

	if ( m_trianglesTransformed.size() == m_triangles.size() && m_indicesTransformed.size() == m_indices.size() ) {
		updateTriangleIndices( oldFirst );
		updateTriangleIndices( oldSecond );
	}

	rebuildTriangleLookup();
	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();
	return true;
}

std::size_t TriSoup::deleteFaces( const std::set<TriSoupId>& faceIds ){
	if ( faceIds.empty() ) {
		return 0;
	}

	std::vector<TriSoupFace> faces;
	faces.reserve( m_faces.size() );
	for ( auto& face : m_faces )
	{
		if ( faceIds.find( face.m_id ) == faceIds.end() ) {
			faces.push_back( std::move( face ) );
		}
	}
	m_faces = std::move( faces );

	// Preserve the winding overrides of the remaining derived triangles.
	std::map<TriSoupId, std::vector<bool>> reversedByFace;
	for ( const auto& triangle : m_triangles )
	{
		reversedByFace[triangle.m_sourceFace].push_back( triangle.m_reversed );
	}

	m_triangles.clear();
	for ( const auto& face : m_faces )
	{
		const auto& loop = face.m_vertices;
		if ( loop.size() < 3 ) {
			continue;
		}

		const auto reversedFound = reversedByFace.find( face.m_id );
		const std::vector<bool>* reversed = reversedFound != reversedByFace.end() ? &reversedFound->second : 0;
		std::size_t triangleIndex = 0;
		auto appendTriangle = [&]( TriSoupId i0, TriSoupId i1, TriSoupId i2 ){
			const bool triangleReversed = reversed != 0 && triangleIndex < reversed->size() && ( *reversed )[triangleIndex];
			m_triangles.emplace_back( face.m_id, std::array<TriSoupId, 3>{ i0, i1, i2 }, triangleReversed );
			++triangleIndex;
		};

		if ( loop.size() == 3 ) {
			appendTriangle( loop[0], loop[1], loop[2] );
		}
		else if ( loop.size() == 4 && face.m_diagonal == 1 ) {
			appendTriangle( loop[1], loop[2], loop[3] );
			appendTriangle( loop[1], loop[3], loop[0] );
		}
		else if ( loop.size() == 4 ) {
			appendTriangle( loop[0], loop[1], loop[2] );
			appendTriangle( loop[0], loop[2], loop[3] );
		}
		else
		{
			for ( std::size_t i = 1; i + 1 < loop.size(); ++i )
			{
				appendTriangle( loop[0], loop[i], loop[i + 1] );
			}
		}
	}

	rebuildTriangleLookup();

	m_indices.clear();
	m_indices.reserve( m_triangles.size() * 3 );
	for ( const auto& triangle : m_triangles )
	{
		m_indices.push_back( triangle.m_vertices[0] );
		m_indices.push_back( triangle.m_vertices[triangle.m_reversed ? 2 : 1] );
		m_indices.push_back( triangle.m_vertices[triangle.m_reversed ? 1 : 2] );
	}

	m_trianglesTransformed = m_triangles;
	m_indicesTransformed = m_indices;

	rebuildVertexLookup();
	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();
	return faceIds.size();
}

std::size_t TriSoup::subdivideQuads( const std::set<TriSoupId>& faceIds, TriSoupCreatedFaces& createdFaces ){
	createdFaces.clear();
	if ( faceIds.empty() ) {
		return 0;
	}

	struct Plan
	{
		TriSoupId m_id;
		std::array<TriSoupId, 4> m_loop;
		std::array<TriSoupId, 4> m_midpoints;
		TriSoupId m_center;
		std::uint8_t m_diagonal;
		bool m_reversed;
		std::array<TriSoupId, 4> m_children;
	};

	std::map<TriSoupId, std::vector<bool>> oldReversedByFace;
	for ( const auto& triangle : m_triangles )
	{
		oldReversedByFace[triangle.m_sourceFace].push_back( triangle.m_reversed );
	}

	std::map<std::uint64_t, TriSoupId> midpointIds;
	auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
		return m_vertices[m_vertexIndices.at( id )].m_position;
	};
	auto midpointFor = [this, &midpointIds, &vertexPosition]( TriSoupId first, TriSoupId second ) -> TriSoupId {
		const std::uint64_t key = TriSoup_edgeKey( first, second );
		const auto found = midpointIds.find( key );
		if ( found != midpointIds.end() ) {
			return found->second;
		}

		const Vector3 position = vector3_mid( vertexPosition( first ), vertexPosition( second ) );
		const TriSoupId id = m_nextId++;
		m_vertices.emplace_back( id, position );
		midpointIds.emplace( key, id );
		return id;
	};

	std::vector<Plan> plans;
	plans.reserve( faceIds.size() );
	for ( const TriSoupId faceId : faceIds )
	{
		const auto faceFound = m_faceIndices.find( faceId );
		if ( faceFound == m_faceIndices.end() ) {
			continue;
		}

		const TriSoupFace& face = m_faces[faceFound->second];
		if ( face.m_vertices.size() != 4 ) {
			continue;
		}

		const std::set<TriSoupId> uniqueVertices( face.m_vertices.begin(), face.m_vertices.end() );
		if ( uniqueVertices.size() != 4 ) {
			continue;
		}

		bool verticesExist = true;
		for ( const TriSoupId id : face.m_vertices )
		{
			if ( m_vertexIndices.find( id ) == m_vertexIndices.end() ) {
				verticesExist = false;
				break;
			}
		}
		if ( !verticesExist ) {
			continue;
		}

		Plan plan;
		plan.m_id = faceId;
		for ( std::size_t corner = 0; corner != 4; ++corner )
		{
			plan.m_loop[corner] = face.m_vertices[corner];
		}
		plan.m_diagonal = face.m_diagonal;

		const auto reversedFound = oldReversedByFace.find( faceId );
		plan.m_reversed = reversedFound != oldReversedByFace.end()
		               && !reversedFound->second.empty()
		               && reversedFound->second.front();

		plan.m_midpoints = {
			midpointFor( plan.m_loop[0], plan.m_loop[1] ),
			midpointFor( plan.m_loop[1], plan.m_loop[2] ),
			midpointFor( plan.m_loop[2], plan.m_loop[3] ),
			midpointFor( plan.m_loop[3], plan.m_loop[0] ),
		};

		Vector3 center( 0, 0, 0 );
		for ( const TriSoupId id : plan.m_loop )
		{
			vector3_add( center, vertexPosition( id ) );
		}
		plan.m_center = m_nextId++;
		m_vertices.emplace_back( plan.m_center, vector3_scaled( center, 0.25 ) );

		for ( std::size_t child = 0; child != 4; ++child )
		{
			plan.m_children[child] = m_nextId++;
		}

		plans.push_back( plan );
	}

	if ( plans.empty() ) {
		return 0;
	}

	std::map<TriSoupId, const Plan*> plansById;
	for ( const Plan& plan : plans )
	{
		plansById.emplace( plan.m_id, &plan );
	}

	std::vector<TriSoupFace> faces;
	faces.reserve( m_faces.size() + plans.size() * 3 );
	for ( auto& face : m_faces )
	{
		const auto planFound = plansById.find( face.m_id );
		if ( planFound == plansById.end() ) {
			faces.push_back( std::move( face ) );
			continue;
		}

		const Plan& plan = *planFound->second;
		const std::array<TriSoupId, 4>& loop = plan.m_loop;
		const std::array<TriSoupId, 4>& midpoint = plan.m_midpoints;
		const TriSoupId center = plan.m_center;
		faces.emplace_back( plan.m_children[0], std::vector<TriSoupId>{ loop[0], midpoint[0], center, midpoint[3] }, plan.m_diagonal );
		faces.emplace_back( plan.m_children[1], std::vector<TriSoupId>{ loop[1], midpoint[1], center, midpoint[0] }, plan.m_diagonal );
		faces.emplace_back( plan.m_children[2], std::vector<TriSoupId>{ loop[2], midpoint[2], center, midpoint[1] }, plan.m_diagonal );
		faces.emplace_back( plan.m_children[3], std::vector<TriSoupId>{ loop[3], midpoint[3], center, midpoint[2] }, plan.m_diagonal );
	}
	m_faces = std::move( faces );

	rebuildVertexLookup();
	tessellate();

	std::map<TriSoupId, bool> childReversed;
	for ( const Plan& plan : plans )
	{
		for ( const TriSoupId child : plan.m_children )
		{
			childReversed.emplace( child, plan.m_reversed );
		}
	}

	for ( const TriSoupFace& face : m_faces )
	{
		const auto trianglesFound = m_faceTriangles.find( face.m_id );
		if ( trianglesFound == m_faceTriangles.end() ) {
			continue;
		}

		const auto childFound = childReversed.find( face.m_id );
		if ( childFound != childReversed.end() ) {
			for ( const std::size_t triangle : trianglesFound->second )
			{
				m_triangles[triangle].m_reversed = childFound->second;
			}
			continue;
		}

		const auto oldFound = oldReversedByFace.find( face.m_id );
		if ( oldFound == oldReversedByFace.end() ) {
			continue;
		}

		const std::vector<bool>& oldFlags = oldFound->second;
		for ( std::size_t local = 0; local != trianglesFound->second.size(); ++local )
		{
			m_triangles[trianglesFound->second[local]].m_reversed = local < oldFlags.size() ? oldFlags[local] : false;
		}
	}

	TriSoup_buildIndices( m_triangles, m_indices );

	rebuildEdges();
	m_verticesTransformed = m_vertices;
	m_trianglesTransformed = m_triangles;
	m_indicesTransformed = m_indices;
	UpdateCachedData();
	SceneChangeNotify();

	for ( const Plan& plan : plans )
	{
		createdFaces.emplace( plan.m_id, std::vector<TriSoupId>( plan.m_children.begin(), plan.m_children.end() ) );
	}

	return plans.size();
}

void TriSoup::UpdateCachedData(){
	for ( auto *observer : m_observers )
	{
		observer->geometryChanged();
	}

	m_renderVertices.clear();
	m_selectionIndices.clear();
	m_render_polygonWireframe.clear();
	m_aabb_local = AABB();

	if ( m_verticesTransformed.empty()
	  || m_indicesTransformed.empty()
	  || m_indicesTransformed.size() % 3 != 0 ) {
		return;
	}

	for ( const auto& vertex : m_verticesTransformed )
	{
		aabb_extend_by_point_safe( m_aabb_local, vertex.m_position );
	}

	m_renderVertices.reserve( m_indicesTransformed.size() );
	for ( std::size_t i = 0; i < m_indicesTransformed.size(); i += 3 )
	{
		const TriSoupId i0 = m_indicesTransformed[i];
		const TriSoupId i1 = m_indicesTransformed[i + 1];
		const TriSoupId i2 = m_indicesTransformed[i + 2];
		if ( m_vertexIndices.find( i0 ) == m_vertexIndices.end()
		  || m_vertexIndices.find( i1 ) == m_vertexIndices.end()
		  || m_vertexIndices.find( i2 ) == m_vertexIndices.end() ) {
			m_renderVertices.clear();
			m_selectionIndices.clear();
			m_render_polygonWireframe.clear();
			m_aabb_local = AABB();
			return;
		}

		const Vector3& p0 = vertexTransformed( i0 );
		const Vector3& p1 = vertexTransformed( i1 );
		const Vector3& p2 = vertexTransformed( i2 );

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

	m_selectionIndices.reserve( m_renderVertices.size() );
	for ( RenderIndex i = 0; i != m_renderVertices.size(); ++i )
	{
		m_selectionIndices.push_back( i );
	}

	m_render_polygonWireframe.reserve( m_faces.size() * 8 );
	for ( const auto& face : m_faces )
	{
		const auto& loop = face.m_vertices;
		if ( loop.empty() ) {
			continue;
		}
		for ( std::size_t corner = 0; corner != loop.size(); ++corner )
		{
			const Vector3& first = vertexTransformed( loop[corner] );
			const Vector3& second = vertexTransformed( loop[( corner + 1 ) % loop.size()] );
			m_render_polygonWireframe.push_back( PointVertex( vertex3f_for_vector3( first ) ) );
			m_render_polygonWireframe.push_back( PointVertex( vertex3f_for_vector3( second ) ) );
		}
	}

	if ( !m_transformChanged ) {
		SceneChangeNotify();
	}
}
