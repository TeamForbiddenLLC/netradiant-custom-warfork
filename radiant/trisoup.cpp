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

#include <algorithm>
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

TriSoup::TriSoupWindingOverrides TriSoup::captureWindingOverrides() const {
	TriSoupWindingOverrides overrides;
	for ( const auto& triangle : m_triangles )
	{
		overrides[triangle.m_sourceFace].push_back( triangle.m_reversed );
	}
	return overrides;
}

void TriSoup::tessellatePreservingWinding( const TriSoupWindingOverrides& oldReversedByFace,
                                           const std::map<TriSoupId, bool>& newFaceReversed ){
	tessellate();

	for ( const TriSoupFace& face : m_faces )
	{
		const auto trianglesFound = m_faceTriangles.find( face.m_id );
		if ( trianglesFound == m_faceTriangles.end() ) {
			continue;
		}

		const auto newFound = newFaceReversed.find( face.m_id );
		if ( newFound != newFaceReversed.end() ) {
			for ( const std::size_t triangle : trianglesFound->second )
			{
				m_triangles[triangle].m_reversed = newFound->second;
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
	m_verticesTransformed = m_vertices;
	m_trianglesTransformed = m_triangles;
	m_indicesTransformed = m_indices;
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

	const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();

	std::vector<TriSoupFace> faces;
	faces.reserve( m_faces.size() );
	for ( auto& face : m_faces )
	{
		if ( faceIds.find( face.m_id ) == faceIds.end() ) {
			faces.push_back( std::move( face ) );
		}
	}
	m_faces = std::move( faces );

	tessellatePreservingWinding( oldReversedByFace, std::map<TriSoupId, bool>() );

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

	const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();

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

	std::map<TriSoupId, bool> childReversed;
	for ( const Plan& plan : plans )
	{
		for ( const TriSoupId child : plan.m_children )
		{
			childReversed.emplace( child, plan.m_reversed );
		}
	}

	tessellatePreservingWinding( oldReversedByFace, childReversed );

	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();

	for ( const Plan& plan : plans )
	{
		createdFaces.emplace( plan.m_id, std::vector<TriSoupId>( plan.m_children.begin(), plan.m_children.end() ) );
	}

	return plans.size();
}

std::size_t TriSoup::extrudeBoundaryEdges( const std::set<std::uint64_t>& edgeKeys, TriSoupCreatedEdges& createdEdges, float offset ){
	createdEdges.clear();
	if ( edgeKeys.empty() ) {
		return 0;
	}

	struct Plan
	{
		TriSoupId m_first;
		TriSoupId m_second;
		bool m_reversed;
		Vector3 m_outward;
	};

	const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();

	auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
		return m_vertices[m_vertexIndices.at( id )].m_position;
	};

	std::vector<Plan> plans;
	plans.reserve( edgeKeys.size() );
	for ( const std::uint64_t key : edgeKeys )
	{
		const auto adjacencyFound = m_edgeAdjacency.find( key );
		if ( adjacencyFound == m_edgeAdjacency.end() || adjacencyFound->second.size() != 1 ) {
			continue;
		}

		const TriSoupFaceCorner& corner = adjacencyFound->second.front();
		const auto faceFound = m_faceIndices.find( corner.m_face );
		if ( faceFound == m_faceIndices.end() ) {
			continue;
		}

		const auto& loop = m_faces[faceFound->second].m_vertices;
		if ( loop.size() < 3 || corner.m_corner >= loop.size() ) {
			continue;
		}

		const TriSoupId first = loop[corner.m_corner];
		const TriSoupId second = loop[( corner.m_corner + 1 ) % loop.size()];
		if ( first == second
		  || TriSoup_edgeKey( first, second ) != key
		  || m_vertexIndices.find( first ) == m_vertexIndices.end()
		  || m_vertexIndices.find( second ) == m_vertexIndices.end() ) {
			continue;
		}

		bool reversed = false;
		const auto trianglesFound = m_faceTriangles.find( corner.m_face );
		if ( trianglesFound != m_faceTriangles.end() ) {
			for ( const std::size_t triangle : trianglesFound->second )
			{
				const auto& vertices = m_triangles[triangle].m_vertices;
				if ( std::find( vertices.begin(), vertices.end(), first ) == vertices.end()
				  || std::find( vertices.begin(), vertices.end(), second ) == vertices.end() ) {
					continue;
				}
				reversed = m_triangles[triangle].m_reversed;
				break;
			}
		}

		// Newell normal of the source loop, then an in-plane direction that
		// points away from the face centroid. This keeps the initial offset
		// valid even if the user never drags the new edge.
		Vector3 normal( 0, 0, 0 );
		Vector3 centroid( 0, 0, 0 );
		for ( std::size_t i = 0; i != loop.size(); ++i )
		{
			const Vector3& point = vertexPosition( loop[i] );
			const Vector3& next = vertexPosition( loop[( i + 1 ) % loop.size()] );
			normal.x() += ( point.y() - next.y() ) * ( point.z() + next.z() );
			normal.y() += ( point.z() - next.z() ) * ( point.x() + next.x() );
			normal.z() += ( point.x() - next.x() ) * ( point.y() + next.y() );
			vector3_add( centroid, point );
		}
		centroid = vector3_scaled( centroid, 1.0 / loop.size() );

		const Vector3 edgeDirection = vector3_subtracted( vertexPosition( second ), vertexPosition( first ) );
		const Vector3 edgeMidpoint = vector3_mid( vertexPosition( first ), vertexPosition( second ) );
		const Vector3 toEdge = vector3_subtracted( edgeMidpoint, centroid );

		Vector3 outward = vector3_cross( edgeDirection, normal );
		if ( vector3_length_squared( outward ) < 1e-12 ) {
			outward = vector3_scaled( toEdge, -1.0 );
		}
		else if ( vector3_dot( outward, toEdge ) < 0 ) {
			outward = vector3_scaled( outward, -1.0 );
		}
		if ( vector3_length_squared( outward ) < 1e-12 ) {
			outward = Vector3( 1, 0, 0 );
		}
		vector3_normalise( outward );

		plans.push_back( Plan{ first, second, reversed, outward } );
	}

	if ( plans.empty() ) {
		return 0;
	}

	struct Occurrence
	{
		std::size_t m_plan;
		bool m_incoming;
	};
	std::map<TriSoupId, std::vector<Occurrence>> occurrences;
	for ( std::size_t plan = 0; plan != plans.size(); ++plan )
	{
		occurrences[plans[plan].m_first].push_back( Occurrence{ plan, false } );
		occurrences[plans[plan].m_second].push_back( Occurrence{ plan, true } );
	}

	const float distance = std::max( offset, 0.0f );
	auto allocateDuplicate = [this, distance]( TriSoupId source, const Vector3& direction ){
		const TriSoupId duplicate = m_nextId++;
		Vector3 position = m_vertices[m_vertexIndices.at( source )].m_position;
		vector3_add( position, vector3_scaled( direction, distance ) );
		m_vertices.emplace_back( duplicate, position );
		return duplicate;
	};

	// A duplicate may only be shared by one incoming and one outgoing selected
	// edge. Any other combination would create a twisted or non-manifold
	// connector, so those occurrences keep separate duplicates.
	std::map<TriSoupId, TriSoupId> sharedDuplicates;
	std::map<std::pair<std::size_t, TriSoupId>, TriSoupId> occurrenceDuplicates;
	for ( const auto& entry : occurrences )
	{
		const TriSoupId vertex = entry.first;
		const std::vector<Occurrence>& list = entry.second;
		if ( list.size() == 2 && list[0].m_incoming != list[1].m_incoming ) {
			Vector3 direction = vector3_added( plans[list[0].m_plan].m_outward, plans[list[1].m_plan].m_outward );
			if ( vector3_length_squared( direction ) < 1e-12 ) {
				direction = plans[list[0].m_plan].m_outward;
			}
			vector3_normalise( direction );
			sharedDuplicates.emplace( vertex, allocateDuplicate( vertex, direction ) );
			continue;
		}

		for ( const Occurrence& occurrence : list )
		{
			occurrenceDuplicates.emplace( std::make_pair( occurrence.m_plan, vertex ),
			                              allocateDuplicate( vertex, plans[occurrence.m_plan].m_outward ) );
		}
	}

	auto duplicateFor = [&]( std::size_t plan, TriSoupId vertex ){
		const auto shared = sharedDuplicates.find( vertex );
		if ( shared != sharedDuplicates.end() ) {
			return shared->second;
		}
		return occurrenceDuplicates.at( std::make_pair( plan, vertex ) );
	};

	std::map<TriSoupId, bool> newFaceReversed;
	for ( std::size_t planIndex = 0; planIndex != plans.size(); ++planIndex )
	{
		const Plan& plan = plans[planIndex];
		const TriSoupId firstDuplicate = duplicateFor( planIndex, plan.m_first );
		const TriSoupId secondDuplicate = duplicateFor( planIndex, plan.m_second );
		const TriSoupId face = m_nextId++;
		// b, a, a', b' traverses the shared edge opposite to the source face.
		m_faces.emplace_back( face, std::vector<TriSoupId>{ plan.m_second, plan.m_first, firstDuplicate, secondDuplicate } );
		newFaceReversed.emplace( face, plan.m_reversed );
		createdEdges.insert( TriSoup_edgeKey( firstDuplicate, secondDuplicate ) );
	}

	rebuildVertexLookup();
	tessellatePreservingWinding( oldReversedByFace, newFaceReversed );

	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();

	return plans.size();
}

std::size_t TriSoup::extrudeFaces( const std::set<TriSoupId>& faceIds, float offset ){
	if ( faceIds.empty() ) {
		return 0;
	}

	struct SelectedFace
	{
		TriSoupId m_id;
		std::vector<TriSoupId> m_loop;
		std::size_t m_component;
		Vector3 m_renderedNormal;
		Vector3 m_loopNormal;
	};

	struct EdgeRecord
	{
		TriSoupId m_first;
		TriSoupId m_second;
		bool m_reversed;
	};

	const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();

	auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
		return m_vertices[m_vertexIndices.at( id )].m_position;
	};

	// Phase 1: validate the selected faces without modifying anything.
	std::vector<SelectedFace> selectedFaces;
	selectedFaces.reserve( faceIds.size() );
	for ( const TriSoupId faceId : faceIds )
	{
		const auto faceFound = m_faceIndices.find( faceId );
		if ( faceFound == m_faceIndices.end() ) {
			return 0;
		}

		const TriSoupFace& face = m_faces[faceFound->second];
		if ( face.m_vertices.size() < 3 ) {
			return 0;
		}

		const std::set<TriSoupId> uniqueVertices( face.m_vertices.begin(), face.m_vertices.end() );
		if ( uniqueVertices.size() != face.m_vertices.size() ) {
			return 0;
		}

		for ( const TriSoupId id : face.m_vertices )
		{
			if ( m_vertexIndices.find( id ) == m_vertexIndices.end() ) {
				return 0;
			}
		}

		SelectedFace selected;
		selected.m_id = faceId;
		selected.m_loop = face.m_vertices;
		selected.m_component = 0;
		selected.m_renderedNormal = Vector3( 0, 0, 0 );
		selected.m_loopNormal = Vector3( 0, 0, 0 );

		// Area-weighted Newell normal of the raw loop.
		for ( std::size_t i = 0; i != selected.m_loop.size(); ++i )
		{
			const Vector3& point = vertexPosition( selected.m_loop[i] );
			const Vector3& next = vertexPosition( selected.m_loop[( i + 1 ) % selected.m_loop.size()] );
			selected.m_loopNormal.x() += ( point.y() - next.y() ) * ( point.z() + next.z() );
			selected.m_loopNormal.y() += ( point.z() - next.z() ) * ( point.x() + next.x() );
			selected.m_loopNormal.z() += ( point.x() - next.x() ) * ( point.y() + next.y() );
		}

		// Rendered normal: sum the source triangles with their per-triangle
		// reversal flags, so the extrusion follows the visible side.
		const auto trianglesFound = m_faceTriangles.find( faceId );
		if ( trianglesFound != m_faceTriangles.end() ) {
			for ( const std::size_t triangle : trianglesFound->second )
			{
				const TriSoupTriangle& source = m_triangles[triangle];
				const Vector3& p0 = vertexPosition( source.m_vertices[0] );
				const Vector3& p1 = vertexPosition( source.m_vertices[1] );
				const Vector3& p2 = vertexPosition( source.m_vertices[2] );
				Vector3 normal = vector3_cross( vector3_subtracted( p1, p0 ), vector3_subtracted( p2, p0 ) );
				if ( source.m_reversed ) {
					normal = vector3_scaled( normal, -1.0 );
				}
				vector3_add( selected.m_renderedNormal, normal );
			}
		}

		selectedFaces.push_back( std::move( selected ) );
	}

	// Count how many selected faces use each undirected loop edge.
	std::map<std::uint64_t, std::vector<EdgeRecord>> edgeRecords;
	for ( const SelectedFace& selected : selectedFaces )
	{
		const std::size_t count = selected.m_loop.size();
		for ( std::size_t corner = 0; corner != count; ++corner )
		{
			const TriSoupId first = selected.m_loop[corner];
			const TriSoupId second = selected.m_loop[( corner + 1 ) % count];

			bool reversed = false;
			const auto trianglesFound = m_faceTriangles.find( selected.m_id );
			if ( trianglesFound != m_faceTriangles.end() ) {
				for ( const std::size_t triangle : trianglesFound->second )
				{
					const auto& vertices = m_triangles[triangle].m_vertices;
					if ( std::find( vertices.begin(), vertices.end(), first ) == vertices.end()
					  || std::find( vertices.begin(), vertices.end(), second ) == vertices.end() ) {
						continue;
					}
					reversed = m_triangles[triangle].m_reversed;
					break;
				}
			}

			edgeRecords[TriSoup_edgeKey( first, second )].push_back( EdgeRecord{ first, second, reversed } );
		}
	}

	// Group selected faces into components connected across interior edges.
	std::map<TriSoupId, std::vector<TriSoupId>> faceAdjacency;
	{
		std::map<std::uint64_t, std::vector<TriSoupId>> edgeFaces;
		for ( const SelectedFace& selected : selectedFaces )
		{
			const std::size_t count = selected.m_loop.size();
			for ( std::size_t corner = 0; corner != count; ++corner )
			{
				const TriSoupId first = selected.m_loop[corner];
				const TriSoupId second = selected.m_loop[( corner + 1 ) % count];
				edgeFaces[TriSoup_edgeKey( first, second )].push_back( selected.m_id );
			}
		}

		for ( const auto& entry : edgeFaces )
		{
			if ( entry.second.size() > 2 ) {
				return 0;
			}
			if ( entry.second.size() == 2 ) {
				faceAdjacency[entry.second[0]].push_back( entry.second[1] );
				faceAdjacency[entry.second[1]].push_back( entry.second[0] );
			}
		}
	}

	std::map<TriSoupId, std::size_t> componentOf;
	std::size_t componentCount = 0;
	for ( const SelectedFace& selected : selectedFaces )
	{
		if ( componentOf.find( selected.m_id ) != componentOf.end() ) {
			continue;
		}

		std::vector<TriSoupId> stack{ selected.m_id };
		componentOf[selected.m_id] = componentCount;
		while ( !stack.empty() )
		{
			const TriSoupId face = stack.back();
			stack.pop_back();
			for ( const TriSoupId neighbour : faceAdjacency[face] )
			{
				if ( componentOf.find( neighbour ) == componentOf.end() ) {
					componentOf[neighbour] = componentCount;
					stack.push_back( neighbour );
				}
			}
		}
		++componentCount;
	}

	std::vector<Vector3> componentRendered( componentCount, Vector3( 0, 0, 0 ) );
	std::vector<Vector3> componentLoop( componentCount, Vector3( 0, 0, 0 ) );
	for ( SelectedFace& selected : selectedFaces )
	{
		const std::size_t component = componentOf[selected.m_id];
		selected.m_component = component;
		vector3_add( componentRendered[component], selected.m_renderedNormal );
		vector3_add( componentLoop[component], selected.m_loopNormal );
	}

	std::vector<Vector3> componentDirection( componentCount, Vector3( 0, 0, 0 ) );
	for ( std::size_t component = 0; component != componentCount; ++component )
	{
		// Trisoup loops wind so the rendered normal points into the solid, so
		// outward is the opposite of the summed rendered normal.
		Vector3 direction = vector3_scaled( componentRendered[component], -1.0 );
		if ( vector3_length_squared( direction ) < 1e-12 ) {
			direction = vector3_scaled( componentLoop[component], -1.0 );
		}
		if ( vector3_length_squared( direction ) < 1e-12 ) {
			direction = Vector3( 0, 0, 1 );
		}
		vector3_normalise( direction );
		componentDirection[component] = direction;
	}

	// Boundary edges are used by exactly one selected face.
	std::map<TriSoupId, std::size_t> boundaryDegree;
	std::set<TriSoupId> boundaryVertices;
	for ( const auto& entry : edgeRecords )
	{
		if ( entry.second.size() != 1 ) {
			continue;
		}
		const EdgeRecord& record = entry.second.front();
		++boundaryDegree[record.m_first];
		++boundaryDegree[record.m_second];
		boundaryVertices.insert( record.m_first );
		boundaryVertices.insert( record.m_second );
	}

	if ( boundaryVertices.empty() ) {
		return 0;
	}

	// Only simple boundary loops are supported: one duplicate per boundary
	// vertex is unambiguous only when every boundary vertex has degree two.
	for ( const auto& entry : boundaryDegree )
	{
		if ( entry.second != 2 ) {
			return 0;
		}
	}

	std::map<TriSoupId, std::size_t> vertexComponent;
	std::set<TriSoupId> interiorVertices;
	for ( const SelectedFace& selected : selectedFaces )
	{
		for ( const TriSoupId id : selected.m_loop )
		{
			vertexComponent[id] = selected.m_component;
			if ( boundaryVertices.find( id ) == boundaryVertices.end() ) {
				interiorVertices.insert( id );
			}
		}
	}

	// Interior vertices may only be moved in place when no unselected face uses
	// them, otherwise unselected geometry would be dragged along.
	for ( const auto& face : m_faces )
	{
		if ( faceIds.find( face.m_id ) != faceIds.end() ) {
			continue;
		}
		for ( const TriSoupId id : face.m_vertices )
		{
			if ( interiorVertices.find( id ) != interiorVertices.end() ) {
				return 0;
			}
		}
	}

	const float distance = std::max( offset, 0.0f );

	// Phase 2: move interior vertices, then allocate one duplicate per boundary
	// vertex. Source vertices on the boundary stay in place for the walls and
	// for the unselected neighbours.
	for ( const TriSoupId id : interiorVertices )
	{
		const auto found = m_vertexIndices.find( id );
		if ( found != m_vertexIndices.end() ) {
			const std::size_t component = vertexComponent.at( id );
			vector3_add( m_vertices[found->second].m_position,
			             vector3_scaled( componentDirection[component], distance ) );
		}
	}

	std::map<TriSoupId, TriSoupId> duplicates;
	for ( const TriSoupId id : boundaryVertices )
	{
		const Vector3 position = vertexPosition( id );
		const std::size_t component = vertexComponent.at( id );
		const TriSoupId duplicate = m_nextId++;
		Vector3 offsetPosition = vector3_added( position, vector3_scaled( componentDirection[component], distance ) );
		m_vertices.emplace_back( duplicate, offsetPosition );
		duplicates.emplace( id, duplicate );
	}

	// Re-point the selected cap faces to the offset loop, keeping IDs and
	// diagonals.
	for ( const SelectedFace& selected : selectedFaces )
	{
		auto& face = m_faces[m_faceIndices.at( selected.m_id )];
		for ( TriSoupId& id : face.m_vertices )
		{
			const auto found = duplicates.find( id );
			if ( found != duplicates.end() ) {
				id = found->second;
			}
		}
	}

	// Add a wall along every boundary edge. The cap moved, so the wall runs the
	// opposite way from the edge-extrusion case: { a, b, b', a' }.
	std::map<TriSoupId, bool> newFaceReversed;
	for ( const auto& entry : edgeRecords )
	{
		if ( entry.second.size() != 1 ) {
			continue;
		}

		const EdgeRecord& record = entry.second.front();
		const TriSoupId firstDuplicate = duplicates.at( record.m_first );
		const TriSoupId secondDuplicate = duplicates.at( record.m_second );
		const TriSoupId wall = m_nextId++;
		m_faces.emplace_back( wall, std::vector<TriSoupId>{ record.m_first, record.m_second, secondDuplicate, firstDuplicate } );
		newFaceReversed.emplace( wall, record.m_reversed );
	}

	rebuildVertexLookup();
	tessellatePreservingWinding( oldReversedByFace, newFaceReversed );

	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();

	return selectedFaces.size();
}

std::size_t TriSoup::fillEdges( const std::set<std::uint64_t>& edgeKeys ){
	if ( edgeKeys.size() < 2 || edgeKeys.size() > 4 ) {
		return 0;
	}

	struct EdgeUse
	{
		TriSoupId m_first; // directed as the source face traverses it
		TriSoupId m_second;
		bool m_reversed;
	};

	auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
		return m_vertices[m_vertexIndices.at( id )].m_position;
	};

	// Only true boundary edges may be filled: exactly one incident polygon face.
	// Interior edges would overlap existing geometry, and tessellation diagonals
	// are absent from the polygon adjacency altogether.
	std::vector<EdgeUse> uses;
	uses.reserve( edgeKeys.size() );
	for ( const std::uint64_t key : edgeKeys )
	{
		const auto* adjacency = edgeAdjacency( key );
		if ( adjacency == nullptr || adjacency->size() != 1 ) {
			return 0;
		}

		const TriSoupFaceCorner corner = adjacency->front();
		const std::vector<TriSoupId>& loop = polygonLoop( corner.m_face );
		if ( loop.size() < 3 || corner.m_corner >= loop.size() ) {
			return 0;
		}

		EdgeUse use;
		use.m_first = loop[corner.m_corner];
		use.m_second = loop[( corner.m_corner + 1 ) % loop.size()];
		if ( TriSoup_edgeKey( use.m_first, use.m_second ) != key ) {
			return 0;
		}

		use.m_reversed = false;
		const auto trianglesFound = m_faceTriangles.find( corner.m_face );
		if ( trianglesFound != m_faceTriangles.end() ) {
			for ( const std::size_t triangle : trianglesFound->second )
			{
				const auto& vertices = m_triangles[triangle].m_vertices;
				if ( std::find( vertices.begin(), vertices.end(), use.m_first ) == vertices.end()
				  || std::find( vertices.begin(), vertices.end(), use.m_second ) == vertices.end() ) {
					continue;
				}
				use.m_reversed = m_triangles[triangle].m_reversed;
				break;
			}
		}
		uses.push_back( use );
	}

	// The selection must be one simple path or one simple cycle.
	std::map<TriSoupId, std::vector<std::size_t>> vertexUses;
	for ( std::size_t i = 0; i != uses.size(); ++i )
	{
		vertexUses[uses[i].m_first].push_back( i );
		vertexUses[uses[i].m_second].push_back( i );
	}

	std::vector<TriSoupId> endpoints;
	for ( const auto& entry : vertexUses )
	{
		if ( entry.second.size() > 2 ) {
			return 0; // branch
		}
		if ( entry.second.size() == 1 ) {
			endpoints.push_back( entry.first );
		}
	}
	const bool closed = endpoints.empty();
	if ( !closed && endpoints.size() != 2 ) {
		return 0;
	}

	// Walk the chain into an ordered vertex path plus the ordered edge uses.
	const std::size_t noUse = uses.size();
	std::vector<TriSoupId> path;
	std::vector<std::size_t> pathUses;
	path.reserve( uses.size() + 1 );
	pathUses.reserve( uses.size() );

	TriSoupId current = closed ? uses.front().m_first : endpoints.front();
	path.push_back( current );
	std::size_t previousUse = noUse;
	for ( std::size_t step = 0; step != uses.size(); ++step )
	{
		std::size_t nextUse = noUse;
		for ( const std::size_t index : vertexUses[current] )
		{
			if ( index != previousUse && std::find( pathUses.begin(), pathUses.end(), index ) == pathUses.end() ) {
				nextUse = index;
				break;
			}
		}
		if ( nextUse == noUse ) {
			return 0; // disconnected selection
		}

		const EdgeUse& use = uses[nextUse];
		pathUses.push_back( nextUse );
		current = use.m_first == current ? use.m_second : use.m_first;
		path.push_back( current );
		previousUse = nextUse;
	}

	if ( closed ) {
		if ( path.back() != path.front() ) {
			return 0;
		}
		path.pop_back();
	}

	const std::set<TriSoupId> uniqueVertices( path.begin(), path.end() );
	if ( uniqueVertices.size() != path.size() ) {
		return 0; // self-touching chain, not a simple loop
	}

	// Every source face must agree on the traversal direction and on the
	// per-triangle reversal flag, otherwise the cap cannot match all neighbours.
	bool forward = false;
	bool reversed = false;
	for ( std::size_t i = 0; i != pathUses.size(); ++i )
	{
		const EdgeUse& use = uses[pathUses[i]];
		const TriSoupId first = path[i];
		const TriSoupId second = path[( i + 1 ) % path.size()];
		const bool aligned = use.m_first == first && use.m_second == second;
		if ( !aligned && !( use.m_first == second && use.m_second == first ) ) {
			return 0;
		}
		if ( i == 0 ) {
			forward = aligned;
			reversed = use.m_reversed;
		}
		else if ( aligned != forward || use.m_reversed != reversed ) {
			return 0;
		}
	}

	if ( !closed ) {
		// The single closing edge must not become non-manifold. An existing
		// boundary edge is simply reused and becomes interior.
		const auto* closingAdjacency = edgeAdjacency( TriSoup_edgeKey( path.front(), path.back() ) );
		if ( closingAdjacency != nullptr && closingAdjacency->size() > 1 ) {
			return 0;
		}
	}

	// The cap traverses every shared edge opposite to its source face.
	std::vector<TriSoupId> loop = path;
	if ( forward ) {
		std::reverse( loop.begin(), loop.end() );
	}

	// Only triangles and quads are authored. A four-edge open chain would need a
	// pentagon and is rejected by design.
	if ( loop.size() < 3 || loop.size() > 4 ) {
		return 0;
	}

	Vector3 normal( 0, 0, 0 );
	for ( std::size_t i = 0; i != loop.size(); ++i )
	{
		const Vector3& point = vertexPosition( loop[i] );
		const Vector3& next = vertexPosition( loop[( i + 1 ) % loop.size()] );
		normal.x() += ( point.y() - next.y() ) * ( point.z() + next.z() );
		normal.y() += ( point.z() - next.z() ) * ( point.x() + next.x() );
		normal.z() += ( point.x() - next.x() ) * ( point.y() + next.y() );
	}
	if ( vector3_length_squared( normal ) < 1e-12 ) {
		return 0; // degenerate, zero-area fill
	}
	vector3_normalise( normal );

	// Convex, non-self-intersecting loops only: the fan tessellator cannot
	// represent concave or twisted faces.
	int sign = 0;
	for ( std::size_t i = 0; i != loop.size(); ++i )
	{
		const Vector3& p0 = vertexPosition( loop[i] );
		const Vector3& p1 = vertexPosition( loop[( i + 1 ) % loop.size()] );
		const Vector3& p2 = vertexPosition( loop[( i + 2 ) % loop.size()] );
		const Vector3 cross = vector3_cross( vector3_subtracted( p1, p0 ), vector3_subtracted( p2, p1 ) );
		const double dot = vector3_dot( cross, normal );
		if ( dot > 1e-9 ) {
			if ( sign < 0 ) {
				return 0;
			}
			sign = 1;
		}
		else if ( dot < -1e-9 )
		{
			if ( sign > 0 ) {
				return 0;
			}
			sign = -1;
		}
	}

	const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();

	const TriSoupId face = m_nextId++;
	m_faces.emplace_back( face, loop );

	std::map<TriSoupId, bool> newFaceReversed;
	newFaceReversed.emplace( face, reversed );

	tessellatePreservingWinding( oldReversedByFace, newFaceReversed );
	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();

	return 1;
}

std::size_t TriSoup::mergeVertices( const std::set<TriSoupId>& vertexIds ){
	if ( vertexIds.size() < 2 ) {
		return 0;
	}
	for ( const TriSoupId id : vertexIds )
	{
		if ( m_vertexIndices.find( id ) == m_vertexIndices.end() ) {
			return 0;
		}
	}

	// The lowest selected ID survives deterministically. No IDs are allocated or
	// reused, and undo restores the complete original vertex set.
	const TriSoupId survivor = *vertexIds.begin();
	std::map<TriSoupId, TriSoupId> replacements;
	for ( const TriSoupId id : vertexIds )
	{
		if ( id != survivor ) {
			replacements.emplace( id, survivor );
		}
	}

	auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
		return m_vertices[m_vertexIndices.at( id )].m_position;
	};

	DoubleVector3 sum( 0, 0, 0 );
	for ( const TriSoupId id : vertexIds )
	{
		const Vector3& position = vertexPosition( id );
		sum.x() += position.x();
		sum.y() += position.y();
		sum.z() += position.z();
	}
	const double averageScale = 1.0 / static_cast<double>( vertexIds.size() );
	const Vector3 mergedPosition( sum.x() * averageScale, sum.y() * averageScale, sum.z() * averageScale );

	auto plannedPosition = [&]( TriSoupId id ) -> const Vector3& {
		return id == survivor ? mergedPosition : vertexPosition( id );
	};

	struct PlannedFace
	{
		TriSoupId m_id;
		std::vector<TriSoupId> m_loop;
		std::uint8_t m_diagonal;
		bool m_affected;
		bool m_sizeChanged;
		bool m_reversed;
	};

	const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();
	std::vector<PlannedFace> planned;
	planned.reserve( m_faces.size() );
	std::map<TriSoupId, bool> changedFaceReversed;

	for ( const TriSoupFace& face : m_faces )
	{
		bool affected = false;
		for ( const TriSoupId id : face.m_vertices )
		{
			if ( vertexIds.find( id ) != vertexIds.end() ) {
				affected = true;
				break;
			}
		}

		if ( !affected ) {
			planned.push_back( PlannedFace{ face.m_id, face.m_vertices, face.m_diagonal, false, false, false } );
			continue;
		}

		// Re-point merged IDs, then collapse consecutive duplicates including the
		// wraparound pair. Non-consecutive duplicates would make a bow-tie or a
		// self-touching loop and are rejected below.
		std::vector<TriSoupId> loop;
		loop.reserve( face.m_vertices.size() );
		for ( const TriSoupId id : face.m_vertices )
		{
			const auto replacement = replacements.find( id );
			const TriSoupId mapped = replacement != replacements.end() ? replacement->second : id;
			if ( loop.empty() || loop.back() != mapped ) {
				loop.push_back( mapped );
			}
		}
		if ( loop.size() > 1 && loop.front() == loop.back() ) {
			loop.pop_back();
		}

		if ( loop.size() >= 3 ) {
			const std::set<TriSoupId> uniqueVertices( loop.begin(), loop.end() );
			if ( uniqueVertices.size() != loop.size() ) {
				return 0;
			}
		}

		Vector3 normal( 0, 0, 0 );
		for ( std::size_t i = 0; i != loop.size(); ++i )
		{
			const Vector3& point = plannedPosition( loop[i] );
			const Vector3& next = plannedPosition( loop[( i + 1 ) % loop.size()] );
			normal.x() += ( point.y() - next.y() ) * ( point.z() + next.z() );
			normal.y() += ( point.z() - next.z() ) * ( point.x() + next.x() );
			normal.z() += ( point.x() - next.x() ) * ( point.y() + next.y() );
		}

		// Expected collapses are removed: fewer than three corners or a zero-area
		// loop cannot remain as a face.
		if ( loop.size() < 3 || vector3_length_squared( normal ) < 1e-12 ) {
			continue;
		}

		const bool sizeChanged = loop.size() != face.m_vertices.size();
		bool reversed = false;
		if ( sizeChanged ) {
			// Local triangle indices no longer identify the source winding when a
			// quad becomes a triangle. Preserve the visible side by comparing the
			// old rendered normal with the new raw loop normal.
			Vector3 oldRendered( 0, 0, 0 );
			const auto trianglesFound = m_faceTriangles.find( face.m_id );
			if ( trianglesFound != m_faceTriangles.end() ) {
				for ( const std::size_t triangle : trianglesFound->second )
				{
					const TriSoupTriangle& source = m_triangles[triangle];
					const Vector3& p0 = vertexPosition( source.m_vertices[0] );
					const Vector3& p1 = vertexPosition( source.m_vertices[1] );
					const Vector3& p2 = vertexPosition( source.m_vertices[2] );
					Vector3 sourceNormal = vector3_cross( vector3_subtracted( p1, p0 ), vector3_subtracted( p2, p0 ) );
					if ( source.m_reversed ) {
						sourceNormal = vector3_scaled( sourceNormal, -1.0 );
					}
					vector3_add( oldRendered, sourceNormal );
				}
			}

			if ( vector3_length_squared( oldRendered ) > 1e-12 ) {
				reversed = vector3_dot( normal, oldRendered ) < 0;
			}
			else if ( trianglesFound != m_faceTriangles.end() && !trianglesFound->second.empty() )
			{
				reversed = m_triangles[trianglesFound->second.front()].m_reversed;
			}
			changedFaceReversed.emplace( face.m_id, reversed );
		}

		planned.push_back( PlannedFace{ face.m_id, std::move( loop ), face.m_diagonal, true, sizeChanged, reversed } );
	}

	// Reject coincident result faces instead of silently deleting one of them.
	auto canonicalLoop = []( const std::vector<TriSoupId>& loop ){
		std::vector<TriSoupId> best;
		auto consider = [&best]( const std::vector<TriSoupId>& candidate ){
			const std::size_t count = candidate.size();
			for ( std::size_t offset = 0; offset != count; ++offset )
			{
				std::vector<TriSoupId> rotated;
				rotated.reserve( count );
				for ( std::size_t i = 0; i != count; ++i )
				{
					rotated.push_back( candidate[( offset + i ) % count] );
				}
				if ( best.empty() || rotated < best ) {
					best = std::move( rotated );
				}
			}
		};
		consider( loop );
		consider( std::vector<TriSoupId>( loop.rbegin(), loop.rend() ) );
		return best;
	};

	std::map<std::vector<TriSoupId>, bool> faceKeys;
	for ( const PlannedFace& face : planned )
	{
		const auto key = canonicalLoop( face.m_loop );
		const auto inserted = faceKeys.emplace( key, face.m_affected );
		if ( !inserted.second && ( face.m_affected || inserted.first->second ) ) {
			return 0;
		}
	}

	// Re-pointing may stitch existing edges together, but it must not increase an
	// edge beyond two incident faces.
	std::map<std::uint64_t, std::size_t> oldEdgeCounts;
	std::map<std::uint64_t, std::size_t> newEdgeCounts;
	for ( const TriSoupFace& face : m_faces )
	{
		for ( std::size_t corner = 0; corner != face.m_vertices.size(); ++corner )
		{
			++oldEdgeCounts[TriSoup_edgeKey( face.m_vertices[corner], face.m_vertices[( corner + 1 ) % face.m_vertices.size()] )];
		}
	}
	for ( const PlannedFace& face : planned )
	{
		for ( std::size_t corner = 0; corner != face.m_loop.size(); ++corner )
		{
			++newEdgeCounts[TriSoup_edgeKey( face.m_loop[corner], face.m_loop[( corner + 1 ) % face.m_loop.size()] )];
		}
	}
	for ( const auto& entry : newEdgeCounts )
	{
		if ( entry.second > 2 ) {
			const auto old = oldEdgeCounts.find( entry.first );
			if ( old == oldEdgeCounts.end() || entry.second > old->second ) {
				return 0;
			}
		}
	}

	std::vector<TriSoupVertex> vertices;
	vertices.reserve( m_vertices.size() - ( vertexIds.size() - 1 ) );
	for ( auto& vertex : m_vertices )
	{
		if ( vertex.m_id == survivor ) {
			vertex.m_position = mergedPosition;
			vertices.push_back( std::move( vertex ) );
		}
		else if ( vertexIds.find( vertex.m_id ) == vertexIds.end() )
		{
			vertices.push_back( std::move( vertex ) );
		}
	}
	m_vertices = std::move( vertices );

	std::vector<TriSoupFace> faces;
	faces.reserve( planned.size() );
	for ( auto& face : planned )
	{
		faces.emplace_back( face.m_id, std::move( face.m_loop ), face.m_diagonal );
	}
	m_faces = std::move( faces );

	rebuildVertexLookup();
	tessellatePreservingWinding( oldReversedByFace, changedFaceReversed );
	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();

	return vertexIds.size() - 1;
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
