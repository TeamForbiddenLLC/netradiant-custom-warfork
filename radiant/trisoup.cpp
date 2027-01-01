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

#include "brush_primit.h"
#include "ifilesystem.h"
#include "iscriplib.h"
#include "signal/signal.h"
#include "stringio.h"
#include "texturelib.h"
#include "itrisoup.h"

#include "modulesystem/moduleregistry.h"
#include "modulesystem/singletonmodule.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace
{
constexpr const char* g_triSoupColour = "(0.5 0.5 0.5)";
}

Signal0 g_triSoupTextureChangedCallbacks;

void TriSoup_addTextureChangedCallback( const SignalHandler& handler ){
	g_triSoupTextureChangedCallbacks.connectLast( handler );
}

void TriSoup_textureChanged(){
	g_triSoupTextureChangedCallbacks();
}

namespace
{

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

Vector3 TriSoup_edgePointPosition( const Vector3& first, const Vector3& second, double t ){
	// Preserve subdivision's exact midpoint calculation while supporting arbitrary
	// cut positions along the same canonical edge direction.
	return t == 0.5
	       ? vector3_mid( first, second )
	       : vector3_added( first, vector3_scaled( vector3_subtracted( second, first ), t ) );
}

template<typename PositionLookup>
Vector3 TriSoup_loopNormal( const std::vector<TriSoupId>& loop, PositionLookup&& position ){
	Vector3 normal( 0, 0, 0 );
	for ( std::size_t i = 0; i != loop.size(); ++i )
	{
		const Vector3& point = position( loop[i] );
		const Vector3& next = position( loop[( i + 1 ) % loop.size()] );
		normal.x() += ( point.y() - next.y() ) * ( point.z() + next.z() );
		normal.y() += ( point.z() - next.z() ) * ( point.x() + next.x() );
		normal.z() += ( point.x() - next.x() ) * ( point.y() + next.y() );
	}
	return normal;
}

bool TriSoup_hasRepeatedVertices( const std::vector<TriSoupId>& loop ){
	const std::set<TriSoupId> uniqueVertices( loop.begin(), loop.end() );
	return uniqueVertices.size() != loop.size();
}

bool TriSoup_reversedForRenderedNormal( const Vector3& rawNormal, const Vector3& referenceNormal, bool fallback ){
	if ( vector3_length_squared( referenceNormal ) > 1e-12 ) {
		return vector3_dot( rawNormal, referenceNormal ) < 0;
	}
	return fallback;
}

template<typename PositionLookup>
bool TriSoup_hasConsistentTurning( const std::vector<TriSoupId>& loop, PositionLookup&& position, const Vector3& normal ){
	int sign = 0;
	for ( std::size_t i = 0; i != loop.size(); ++i )
	{
		const Vector3& p0 = position( loop[i] );
		const Vector3& p1 = position( loop[( i + 1 ) % loop.size()] );
		const Vector3& p2 = position( loop[( i + 2 ) % loop.size()] );
		const Vector3 cross = vector3_cross( vector3_subtracted( p1, p0 ), vector3_subtracted( p2, p1 ) );
		const double dot = vector3_dot( cross, normal );
		if ( dot > 1e-9 ) {
			if ( sign < 0 ) {
				return false;
			}
			sign = 1;
		}
		else if ( dot < -1e-9 )
		{
			if ( sign > 0 ) {
				return false;
			}
			sign = -1;
		}
	}
	return true;
}

Vector2 TriSoup_lerpUV( const Vector2& first, const Vector2& second, double t ){
	return Vector2(
		static_cast<float>( first.x() + ( second.x() - first.x() ) * t ),
		static_cast<float>( first.y() + ( second.y() - first.y() ) * t )
	);
}

Vector2 TriSoup_midUV( const Vector2& first, const Vector2& second ){
	return Vector2( ( first.x() + second.x() ) * 0.5f, ( first.y() + second.y() ) * 0.5f );
}

bool TriSoup_uvNear( const Vector2& first, const Vector2& second ){
	return std::fabs( first.x() - second.x() ) <= 1e-6f && std::fabs( first.y() - second.y() ) <= 1e-6f;
}

Vector3 TriSoup_lerpNormal( const Vector3& first, const Vector3& second, double t ){
	Vector3 blended = vector3_added( vector3_scaled( first, 1.0 - t ), vector3_scaled( second, t ) );
	if ( vector3_length_squared( blended ) <= 1e-18 ) {
		blended = vector3_length_squared( first ) > 1e-18 ? first : second;
	}
	if ( vector3_length_squared( blended ) > 1e-18 ) {
		vector3_normalise( blended );
	}
	return blended;
}

Vector3 TriSoup_midNormal( const Vector3& first, const Vector3& second ){
	return TriSoup_lerpNormal( first, second, 0.5 );
}

bool TriSoup_normalNear( const Vector3& first, const Vector3& second ){
	return std::fabs( first.x() - second.x() ) <= 1e-6f
	    && std::fabs( first.y() - second.y() ) <= 1e-6f
	    && std::fabs( first.z() - second.z() ) <= 1e-6f;
}

void TriSoup_copyUVGenerator( TriSoupFace& destination, const TriSoupFace& source ){
	destination.m_uvMode = source.m_uvMode;
	destination.m_uvAxis = source.m_uvAxis;
	destination.m_uvScaleU = source.m_uvScaleU;
	destination.m_uvScaleV = source.m_uvScaleV;
}

std::uint8_t TriSoup_faceDominantAxis( const TriSoupFace& face, const std::vector<TriSoupVertex>& vertices,
                                       const std::map<TriSoupId, std::size_t>& lookup ){
	const std::size_t count = face.m_vertices.size();
	if ( count < 3 ) {
		return 2;
	}
	std::vector<Vector3> points;
	points.reserve( count );
	for ( const TriSoupId id : face.m_vertices )
	{
		const auto found = lookup.find( id );
		if ( found == lookup.end() ) {
			return 2;
		}
		points.push_back( vertices[found->second].m_position );
	}
	Vector3 normal( 0, 0, 0 );
	for ( std::size_t i = 0; i != count; ++i )
	{
		const Vector3& point = points[i];
		const Vector3& next = points[( i + 1 ) % count];
		normal.x() += ( point.y() - next.y() ) * ( point.z() + next.z() );
		normal.y() += ( point.z() - next.z() ) * ( point.x() + next.x() );
		normal.z() += ( point.x() - next.x() ) * ( point.y() + next.y() );
	}
	if ( vector3_length_squared( normal ) < 1e-12 ) {
		return 2;
	}
	const float ax = std::fabs( normal.x() );
	const float ay = std::fabs( normal.y() );
	const float az = std::fabs( normal.z() );
	if ( ax >= ay && ax >= az ) {
		return 0;
	}
	if ( ay >= ax && ay >= az ) {
		return 1;
	}
	return 2;
}

// Returns the offset of the first loop corner whose fan has no degenerate
// triangle, or loop.size() when none qualifies.
template<typename PositionLookup>
std::size_t TriSoup_fanApexOffset( const std::vector<TriSoupId>& loop, PositionLookup&& position ){
	const std::size_t count = loop.size();
	if ( count < 3 ) {
		return count;
	}
	for ( std::size_t offset = 0; offset != count; ++offset )
	{
		const Vector3& apex = position( loop[offset] );
		bool valid = true;
		for ( std::size_t i = 1; i + 1 < count; ++i )
		{
			const Vector3& first = position( loop[( offset + i ) % count] );
			const Vector3& second = position( loop[( offset + i + 1 ) % count] );
			const Vector3 incoming = vector3_subtracted( first, apex );
			const Vector3 outgoing = vector3_subtracted( second, apex );
			const Vector3 cross = vector3_cross( incoming, outgoing );
			if ( vector3_length_squared( cross ) <= 1e-12 * vector3_length_squared( incoming ) * vector3_length_squared( outgoing ) + 1e-18 ) {
				valid = false;
				break;
			}
		}
		if ( valid ) {
			return offset;
		}
	}
	return count;
}

// Rotates a convex loop so the fan tessellator's fixed apex (loop[0]) emits no
// degenerate (zero-area) triangle next to a collinear T-junction vertex. Tests
// the actual fan triangles: a real corner touching a subdivided edge is a bad
// apex, while a single T-junction vertex between two corners is a good one.
// Returns false when no corner gives a valid fan.
template<typename PositionLookup>
bool TriSoup_rotateToFanApex( std::vector<TriSoupId>& loop, PositionLookup&& position ){
	const std::size_t offset = TriSoup_fanApexOffset( loop, position );
	if ( offset == loop.size() ) {
		return false;
	}
	if ( offset != 0 ) {
		std::rotate( loop.begin(), loop.begin() + offset, loop.end() );
	}
	return true;
}

// Paired rotation: rotates the corner UV array by the same offset so loop
// corners and their UVs never drift apart. UVs are optional (empty = no UVs).
template<typename PositionLookup>
bool TriSoup_rotateToFanApex( std::vector<TriSoupId>& loop, std::vector<Vector2>& uvs, PositionLookup&& position ){
	const bool hadUVs = uvs.size() == loop.size();
	const std::size_t offset = TriSoup_fanApexOffset( loop, position );
	if ( offset == loop.size() ) {
		return false;
	}
	if ( offset != 0 ) {
		std::rotate( loop.begin(), loop.begin() + offset, loop.end() );
		if ( hadUVs ) {
			std::rotate( uvs.begin(), uvs.begin() + offset, uvs.end() );
		}
	}
	return true;
}

// Paired loop + UV + explicit-normal rotation so corner attributes never drift
// apart. Both attribute arrays are optional (empty or mismatched = absent).
template<typename PositionLookup>
bool TriSoup_rotateToFanApex( std::vector<TriSoupId>& loop, std::vector<Vector2>& uvs, std::vector<Vector3>& normals, PositionLookup&& position ){
	const bool hadUVs = uvs.size() == loop.size();
	const bool hadNormals = normals.size() == loop.size();
	const std::size_t offset = TriSoup_fanApexOffset( loop, position );
	if ( offset == loop.size() ) {
		return false;
	}
	if ( offset != 0 ) {
		std::rotate( loop.begin(), loop.begin() + offset, loop.end() );
		if ( hadUVs ) {
			std::rotate( uvs.begin(), uvs.begin() + offset, uvs.end() );
		}
		if ( hadNormals ) {
			std::rotate( normals.begin(), normals.begin() + offset, normals.end() );
		}
	}
	return true;
}

std::vector<TriSoupId> TriSoup_canonicalLoop( const std::vector<TriSoupId>& loop ){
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
}

template<typename FaceRange, typename LoopAccessor>
std::map<std::uint64_t, std::size_t> TriSoup_polygonEdgeCounts( const FaceRange& faces, LoopAccessor&& loopOf ){
	std::map<std::uint64_t, std::size_t> counts;
	for ( const auto& face : faces )
	{
		const auto& loop = loopOf( face );
		for ( std::size_t corner = 0; corner != loop.size(); ++corner )
		{
			++counts[TriSoup_edgeKey( loop[corner], loop[( corner + 1 ) % loop.size()] )];
		}
	}
	return counts;
}

// Same on-plane tolerance as the brush clipper (Winding_ClassifyPlane).
constexpr double TriSoup_planeEpsilon = 1.0 / 256.0;
// Interior edge points closer than this to a vertex are snapped to that
// vertex so splitFaces never receives a degenerate near-endpoint parameter.
constexpr double TriSoup_planeEndSnap = 1e-6;

struct TriSoupPlaneCrossing
{
	TriSoupCutEndpoint m_endpoint;
	Vector3 m_position;
};

// Classifies one convex face against a plane. `hasFront`/`hasBack` report
// vertices strictly on either side; vertices within the epsilon count as
// on-plane. A face with vertices strictly on both sides must meet the plane in
// exactly two clean boundary crossings; they are returned as cut endpoints
// (existing vertex for on-plane vertices, edge point otherwise) plus their
// positions. Returns false when a straddling face does not produce exactly
// two crossings; non-straddling faces always succeed.
template<typename PositionLookup>
bool TriSoup_planeFaceCrossings( const std::vector<TriSoupId>& loop, PositionLookup&& position,
                                 const Plane3& plane, std::array<TriSoupCutEndpoint, 2>& endpoints,
                                 std::array<Vector3, 2>& points, bool& hasFront, bool& hasBack ){
	hasFront = false;
	hasBack = false;
	const std::size_t count = loop.size();
	if ( count < 3 ) {
		return false;
	}

	std::vector<double> distance( count );
	std::vector<int> sign( count );
	for ( std::size_t i = 0; i != count; ++i )
	{
		distance[i] = plane3_distance_to_point( plane, position( loop[i] ) );
		sign[i] = distance[i] > TriSoup_planeEpsilon ? 1 : ( distance[i] < -TriSoup_planeEpsilon ? -1 : 0 );
		hasFront = hasFront || sign[i] > 0;
		hasBack = hasBack || sign[i] < 0;
	}
	if ( !( hasFront && hasBack ) ) {
		return true;
	}

	std::vector<TriSoupPlaneCrossing> crossings;
	// An on-plane vertex is a crossing when its nearest strict neighbours lie
	// on opposite sides. Two opposite on-plane corners of a quad are therefore
	// cut corner to corner; a vertex the plane only touches is not a crossing.
	for ( std::size_t i = 0; i != count; ++i )
	{
		if ( sign[i] != 0 ) {
			continue;
		}
		std::size_t previous = ( i + count - 1 ) % count;
		while ( previous != i && sign[previous] == 0 ) {
			previous = ( previous + count - 1 ) % count;
		}
		std::size_t next = ( i + 1 ) % count;
		while ( next != i && sign[next] == 0 ) {
			next = ( next + 1 ) % count;
		}
		if ( previous != i && next != i && sign[previous] != sign[next] ) {
			crossings.push_back( TriSoupPlaneCrossing{ TriSoupCutEndpoint( loop[i] ), position( loop[i] ) } );
		}
	}

	// A strict sign change across an edge puts a new point on that edge.
	for ( std::size_t i = 0; i != count; ++i )
	{
		const std::size_t j = ( i + 1 ) % count;
		if ( sign[i] * sign[j] >= 0 ) {
			continue;
		}
		const TriSoupId first = loop[i];
		const TriSoupId second = loop[j];
		const double u = distance[i] / ( distance[i] - distance[j] );
		if ( u <= TriSoup_planeEndSnap || u >= 1.0 - TriSoup_planeEndSnap )
		{
			const TriSoupId vertex = u <= TriSoup_planeEndSnap ? first : second;
			crossings.push_back( TriSoupPlaneCrossing{ TriSoupCutEndpoint( vertex ), position( vertex ) } );
			continue;
		}
		TriSoupId low = first;
		TriSoupId high = second;
		double t = u;
		if ( second < first ) {
			std::swap( low, high );
			t = 1.0 - u;
		}
		crossings.push_back( TriSoupPlaneCrossing{
			TriSoupCutEndpoint( TriSoup_edgeKey( low, high ), t ),
			TriSoup_edgePointPosition( position( first ), position( second ), u )
		} );
	}

	if ( crossings.size() != 2 ) {
		return false;
	}
	endpoints = { crossings[0].m_endpoint, crossings[1].m_endpoint };
	points = { crossings[0].m_position, crossings[1].m_position };
	return true;
}
}

bool TriSoup_worldPlaneToLocal( const Plane3& worldPlane, const Matrix4& localToWorld, Plane3& localPlane ){
	if ( !plane3_valid( worldPlane ) ) {
		return false;
	}
	const Matrix4 inverse = matrix4_full_inverse( localToWorld );
	const Vector3 normal = worldPlane.normal();
	// Anchor point on the world plane plus two in-plane directions chosen so
	// that plane3_for_points( origin, origin + tangent, origin + bitangent )
	// has the same normal as worldPlane.
	const Vector3 origin = vector3_scaled( normal, worldPlane.dist() );
	const Vector3 helper = std::fabs( normal.x() ) < 0.9 ? Vector3( 1, 0, 0 ) : Vector3( 0, 1, 0 );
	const Vector3 tangent = vector3_normalised( vector3_cross( normal, helper ) );
	const Vector3 bitangent = vector3_cross( tangent, normal );
	const Vector3 localOrigin = matrix4_transformed_point( inverse, origin );
	Vector3 localTangent = matrix4_transformed_point( inverse, vector3_added( origin, tangent ) );
	Vector3 localBitangent = matrix4_transformed_point( inverse, vector3_added( origin, bitangent ) );
	// A mirroring instance flips the cross product; swap the two in-plane
	// points so front/back stays consistent with world space.
	if ( matrix4_handedness( localToWorld ) == MATRIX4_LEFTHANDED ) {
		std::swap( localTangent, localBitangent );
	}
	localPlane = plane3_for_points( localOrigin, localTangent, localBitangent );
	return plane3_valid( localPlane );
}

Shader* TriSoup::m_state_fill = 0;
Shader* TriSoup::m_state_wire = 0;
Shader* TriSoup::m_state_point = 0;
Shader* TriSoup::m_state_bigpoint = 0;
Shader* TriSoup::m_state_facewire = 0;
Shader* TriSoup::m_state_cutline = 0;
Shader* TriSoup::m_state_clip_discard = 0;
Shader* TriSoup::m_state_highlight = 0;

void TriSoup_Construct(){
	TriSoup::m_state_fill = GlobalShaderCache().capture( g_triSoupColour );
	TriSoup::m_state_wire = GlobalShaderCache().capture( "<1 1 1>" );
	TriSoup::m_state_point = GlobalShaderCache().capture( "$POINT" );
	TriSoup::m_state_bigpoint = GlobalShaderCache().capture( "$BIGPOINT" );
	TriSoup::m_state_facewire = GlobalShaderCache().capture( "$LATTICE" );
	TriSoup::m_state_cutline = GlobalShaderCache().capture( "$CUTLINE" );
	TriSoup::m_state_clip_discard = GlobalShaderCache().capture( "$CLIP_DISCARD" );
	TriSoup::m_state_highlight = GlobalShaderCache().capture( "$CAM_HIGHLIGHT" );
}

void TriSoup_Destroy(){
	GlobalShaderCache().release( "$CAM_HIGHLIGHT" );
	GlobalShaderCache().release( "$CLIP_DISCARD" );
	GlobalShaderCache().release( "$CUTLINE" );
	GlobalShaderCache().release( "$LATTICE" );
	GlobalShaderCache().release( "$BIGPOINT" );
	GlobalShaderCache().release( "$POINT" );
	GlobalShaderCache().release( "<1 1 1>" );
	GlobalShaderCache().release( g_triSoupColour );
	TriSoup::m_state_highlight = 0;
	TriSoup::m_state_clip_discard = 0;
	TriSoup::m_state_cutline = 0;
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

TriSoupId TriSoup::createEdgePoint( TriSoupId first, TriSoupId second, double t, std::map<std::uint64_t, TriSoupId>& pointIds ){
	if ( second < first ) {
		std::swap( first, second );
		t = 1.0 - t;
	}

	const std::uint64_t key = TriSoup_edgeKey( first, second );
	const auto found = pointIds.find( key );
	if ( found != pointIds.end() ) {
		return found->second;
	}

	const Vector3& firstPosition = m_vertices[m_vertexIndices.at( first )].m_position;
	const Vector3& secondPosition = m_vertices[m_vertexIndices.at( second )].m_position;
	const Vector3 position = TriSoup_edgePointPosition( firstPosition, secondPosition, t );
	const TriSoupId id = m_nextId++;
	m_vertices.emplace_back( id, position );
	pointIds.emplace( key, id );
	return id;
}

Vector3 TriSoup::renderedFaceNormal( TriSoupId faceId ) const {
	Vector3 normal( 0, 0, 0 );
	const auto trianglesFound = m_faceTriangles.find( faceId );
	if ( trianglesFound != m_faceTriangles.end() ) {
		for ( const std::size_t triangle : trianglesFound->second )
		{
			const TriSoupTriangle& source = m_triangles[triangle];
			const Vector3& p0 = m_vertices[m_vertexIndices.at( source.m_vertices[0] )].m_position;
			const Vector3& p1 = m_vertices[m_vertexIndices.at( source.m_vertices[1] )].m_position;
			const Vector3& p2 = m_vertices[m_vertexIndices.at( source.m_vertices[2] )].m_position;
			Vector3 sourceNormal = vector3_cross( vector3_subtracted( p1, p0 ), vector3_subtracted( p2, p0 ) );
			if ( source.m_reversed ) {
				sourceNormal = vector3_scaled( sourceNormal, -1.0 );
			}
			vector3_add( normal, sourceNormal );
		}
	}
	return normal;
}

bool TriSoup::computeFaceNormal( TriSoupId faceId, Vector3& normal ) const {
	const auto faceFound = m_faceIndices.find( faceId );
	if ( faceFound == m_faceIndices.end() ) {
		return false;
	}
	const TriSoupFace& face = m_faces[faceFound->second];
	// renderedFaceNormal sums the loop-oriented triangle normals; the shading
	// normal (clockwise-front OpenGL render cross) is their negative.
	Vector3 n = vector3_scaled( renderedFaceNormal( faceId ), -1.0 );
	if ( vector3_length_squared( n ) <= 1e-18 ) {
		auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
			return m_vertices[m_vertexIndices.at( id )].m_position;
		};
		n = vector3_scaled( TriSoup_loopNormal( face.m_vertices, vertexPosition ), -1.0 );
	}
	if ( vector3_length_squared( n ) <= 1e-18 ) {
		return false;
	}
	vector3_normalise( n );
	normal = n;
	return true;
}

std::size_t TriSoup::setNormalsToFace( const std::set<TriSoupId>& faceIds, bool dryRun ){
	std::vector<std::pair<std::size_t, std::vector<Vector3>>> planned;
	for ( std::size_t i = 0; i != m_faces.size(); ++i )
	{
		const TriSoupFace& face = m_faces[i];
		if ( !faceIds.empty() && faceIds.find( face.m_id ) == faceIds.end() ) {
			continue;
		}
		Vector3 normal;
		if ( !computeFaceNormal( face.m_id, normal ) ) {
			continue;
		}
		std::vector<Vector3> target( face.m_vertices.size(), normal );
		bool differs = !face.hasNormals();
		if ( !differs ) {
			for ( std::size_t corner = 0; corner != target.size(); ++corner )
			{
				if ( !TriSoup_normalNear( face.m_normals[corner], target[corner] ) ) {
					differs = true;
					break;
				}
			}
		}
		if ( differs ) {
			planned.emplace_back( i, std::move( target ) );
		}
	}
	if ( dryRun || planned.empty() ) {
		return planned.size();
	}
	for ( auto& entry : planned )
	{
		m_faces[entry.first].m_normals = std::move( entry.second );
	}
	refreshUVData();
	return planned.size();
}

std::size_t TriSoup::averageNormals( const std::set<TriSoupId>& faceIds, bool dryRun ){
	struct SelectedFace
	{
		std::size_t m_index;
		TriSoupId m_id;
		Vector3 m_faceNormal;
	};
	std::vector<SelectedFace> selected;
	std::map<TriSoupId, Vector3> vertexNormalSums;
	for ( std::size_t i = 0; i != m_faces.size(); ++i )
	{
		const TriSoupFace& face = m_faces[i];
		if ( !faceIds.empty() && faceIds.find( face.m_id ) == faceIds.end() ) {
			continue;
		}
		Vector3 normal;
		if ( !computeFaceNormal( face.m_id, normal ) ) {
			continue;
		}
		selected.push_back( SelectedFace{ i, face.m_id, normal } );
		for ( const TriSoupId vertex : face.m_vertices )
		{
			auto found = vertexNormalSums.find( vertex );
			if ( found == vertexNormalSums.end() ) {
				found = vertexNormalSums.emplace( vertex, Vector3( 0, 0, 0 ) ).first;
			}
			vector3_add( found->second, normal );
		}
	}
	if ( selected.empty() ) {
		return 0;
	}
	std::vector<std::pair<std::size_t, std::vector<Vector3>>> planned;
	planned.reserve( selected.size() );
	for ( const SelectedFace& entry : selected )
	{
		const TriSoupFace& face = m_faces[entry.m_index];
		std::vector<Vector3> target;
		target.reserve( face.m_vertices.size() );
		for ( const TriSoupId vertex : face.m_vertices )
		{
			Vector3 normal = vertexNormalSums.at( vertex );
			if ( vector3_length_squared( normal ) <= 1e-18 ) {
				normal = entry.m_faceNormal;
			}
			else
			{
				vector3_normalise( normal );
			}
			target.push_back( normal );
		}
		bool differs = !face.hasNormals();
		if ( !differs ) {
			for ( std::size_t corner = 0; corner != target.size(); ++corner )
			{
				if ( !TriSoup_normalNear( face.m_normals[corner], target[corner] ) ) {
					differs = true;
					break;
				}
			}
		}
		if ( differs ) {
			planned.emplace_back( entry.m_index, std::move( target ) );
		}
	}
	if ( dryRun || planned.empty() ) {
		return planned.size();
	}
	for ( auto& entry : planned )
	{
		m_faces[entry.first].m_normals = std::move( entry.second );
	}
	refreshUVData();
	return planned.size();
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

void TriSoup::planarTextureSize( double& width, double& height ) const {
	width = 64.0;
	height = 64.0;
	if ( m_state != 0 ) {
		qtexture_t& texture = m_state->getTexture();
		if ( texture.width > 0 && texture.height > 0 ) {
			width = static_cast<double>( texture.width );
			height = static_cast<double>( texture.height );
		}
	}
}

bool TriSoup::computePlanarFaceUVs( const TriSoupFace& face, std::vector<Vector2>& uvs ) const {
	uvs.clear();
	const std::size_t count = face.m_vertices.size();
	if ( count < 3 ) {
		return false;
	}
	std::vector<Vector3> points;
	points.reserve( count );
	for ( const TriSoupId id : face.m_vertices )
	{
		const auto found = m_vertexIndices.find( id );
		if ( found == m_vertexIndices.end() ) {
			return false;
		}
		points.push_back( m_vertices[found->second].m_position );
	}
	Vector3 normal( 0, 0, 0 );
	for ( std::size_t i = 0; i != count; ++i )
	{
		const Vector3& point = points[i];
		const Vector3& next = points[( i + 1 ) % count];
		normal.x() += ( point.y() - next.y() ) * ( point.z() + next.z() );
		normal.y() += ( point.z() - next.z() ) * ( point.x() + next.x() );
		normal.z() += ( point.x() - next.x() ) * ( point.y() + next.y() );
	}
	if ( vector3_length_squared( normal ) < 1e-12 ) {
		return false;
	}
	Vector3 basisS, basisT;
	if ( face.m_uvMode == TriSoupUVMode::PlanarAxis ) {
		// World-axis projection: fixed world basis for the projection axis; the
		// face's own normal does not steer the basis (oblique faces stretch).
		const std::uint8_t axis = face.m_uvAxis < 3 ? face.m_uvAxis : 2;
		Vector3 referenceNormal( 0, 0, 0 );
		referenceNormal[axis] = 1;
		ComputeAxisBase( referenceNormal, basisS, basisT );
	}
	else
	{
		Vector3 normalised = normal;
		vector3_normalise( normalised );
		ComputeAxisBase( normalised, basisS, basisT );
	}

	double texWidth = 64.0;
	double texHeight = 64.0;
	planarTextureSize( texWidth, texHeight );
	double defaultScale = static_cast<double>( Texdef_getDefaultTextureScale() );
	if ( !( defaultScale > 0.0 ) ) {
		defaultScale = 0.5;
	}
	const double scaleU = face.m_uvScaleU > 0.0f ? static_cast<double>( face.m_uvScaleU ) : 1.0;
	const double scaleV = face.m_uvScaleV > 0.0f ? static_cast<double>( face.m_uvScaleV ) : 1.0;
	const double texSizeU = texWidth * defaultScale * scaleU;
	const double texSizeV = texHeight * defaultScale * scaleV;
	if ( !( texSizeU > 1e-9 ) || !( texSizeV > 1e-9 ) ) {
		return false;
	}

	uvs.reserve( count );
	for ( const Vector3& point : points )
	{
		uvs.emplace_back(
			static_cast<float>( vector3_dot( point, basisS ) / texSizeU ),
			static_cast<float>( -vector3_dot( point, basisT ) / texSizeV )
		);
	}
	return true;
}

bool TriSoup::applyPlanarFaceUVToFace( TriSoupFace& face ){
	std::vector<Vector2> uvs;
	if ( !computePlanarFaceUVs( face, uvs ) ) {
		face.clearUVs();
		return false;
	}
	face.m_uvs = std::move( uvs );
	face.m_uvMode = TriSoupUVMode::PlanarFace;
	face.m_uvAxis = 0;
	if ( !( face.m_uvScaleU > 0.0f ) ) {
		face.m_uvScaleU = 1.0f;
	}
	if ( !( face.m_uvScaleV > 0.0f ) ) {
		face.m_uvScaleV = 1.0f;
	}
	return true;
}

namespace {
bool TriSoup_planarUVsDiffer( const TriSoupFace& face, const std::vector<Vector2>& desired ){
	if ( face.m_uvs.size() != desired.size() ) {
		return true;
	}
	for ( std::size_t i = 0; i != desired.size(); ++i )
	{
		if ( !TriSoup_uvNear( face.m_uvs[i], desired[i] ) ) {
			return true;
		}
	}
	return false;
}
}

std::size_t TriSoup::generatePlanarFaceUVs( bool dryRun, float scaleU, float scaleV ){
	const float useScaleU = scaleU > 0.0f ? scaleU : 1.0f;
	const float useScaleV = scaleV > 0.0f ? scaleV : 1.0f;
	std::size_t changed = 0;
	for ( TriSoupFace& face : m_faces )
	{
		TriSoupFace probe = face;
		probe.m_uvMode = TriSoupUVMode::PlanarFace;
		probe.m_uvAxis = 0;
		probe.m_uvScaleU = useScaleU;
		probe.m_uvScaleV = useScaleV;
		std::vector<Vector2> desired;
		const bool valid = computePlanarFaceUVs( probe, desired );
		bool differs = false;
		if ( !valid ) {
			differs = !face.m_uvs.empty() || face.m_uvMode != TriSoupUVMode::Unset;
		}
		else if ( face.m_uvMode != TriSoupUVMode::PlanarFace || face.m_uvAxis != 0
		       || std::fabs( face.m_uvScaleU - useScaleU ) > 1e-6f
		       || std::fabs( face.m_uvScaleV - useScaleV ) > 1e-6f
		       || TriSoup_planarUVsDiffer( face, desired ) ) {
			differs = true;
		}
		if ( !differs ) {
			continue;
		}
		++changed;
		if ( !dryRun ) {
			if ( valid ) {
				face.m_uvs = std::move( desired );
				face.m_uvMode = TriSoupUVMode::PlanarFace;
				face.m_uvAxis = 0;
				face.m_uvScaleU = useScaleU;
				face.m_uvScaleV = useScaleV;
			}
			else
			{
				face.clearUVs();
			}
		}
	}
	if ( !dryRun && changed != 0 ) {
		refreshUVData();
	}
	return changed;
}

std::size_t TriSoup::generatePlanarAxisUVs( bool dryRun, int axis, float scaleU, float scaleV ){
	const float useScaleU = scaleU > 0.0f ? scaleU : 1.0f;
	const float useScaleV = scaleV > 0.0f ? scaleV : 1.0f;
	const bool explicitAxis = axis >= 0 && axis <= 2;
	std::size_t changed = 0;
	for ( TriSoupFace& face : m_faces )
	{
		const std::uint8_t faceAxis = explicitAxis ? static_cast<std::uint8_t>( axis )
		                                           : TriSoup_faceDominantAxis( face, m_vertices, m_vertexIndices );
		TriSoupFace probe = face;
		probe.m_uvMode = TriSoupUVMode::PlanarAxis;
		probe.m_uvAxis = faceAxis;
		probe.m_uvScaleU = useScaleU;
		probe.m_uvScaleV = useScaleV;
		std::vector<Vector2> desired;
		const bool valid = computePlanarFaceUVs( probe, desired );
		bool differs = false;
		if ( !valid ) {
			differs = !face.m_uvs.empty() || face.m_uvMode != TriSoupUVMode::Unset;
		}
		else if ( face.m_uvMode != TriSoupUVMode::PlanarAxis || face.m_uvAxis != faceAxis
		       || std::fabs( face.m_uvScaleU - useScaleU ) > 1e-6f
		       || std::fabs( face.m_uvScaleV - useScaleV ) > 1e-6f
		       || TriSoup_planarUVsDiffer( face, desired ) ) {
			differs = true;
		}
		if ( !differs ) {
			continue;
		}
		++changed;
		if ( !dryRun ) {
			if ( valid ) {
				face.m_uvs = std::move( desired );
				face.m_uvMode = TriSoupUVMode::PlanarAxis;
				face.m_uvAxis = faceAxis;
				face.m_uvScaleU = useScaleU;
				face.m_uvScaleV = useScaleV;
			}
			else
			{
				face.clearUVs();
			}
		}
	}
	if ( !dryRun && changed != 0 ) {
		refreshUVData();
	}
	return changed;
}

TriSoup::UVGeneratorSettings TriSoup::defaultNewFaceUVSettings() const {
	UVGeneratorSettings settings;
	bool any = false;
	std::size_t atlasCount = 0;
	std::size_t axisCount = 0;
	std::size_t planarFaceCount = 0;
	for ( const TriSoupFace& face : m_faces )
	{
		any = true;
		switch ( face.m_uvMode )
		{
		case TriSoupUVMode::Atlas:
			++atlasCount;
			break;
		case TriSoupUVMode::PlanarAxis:
			++axisCount;
			break;
		case TriSoupUVMode::PlanarFace:
			++planarFaceCount;
			break;
		default:
			break;
		}
	}
	if ( !any || atlasCount == m_faces.size() ) {
		settings.mode = TriSoupUVMode::Unset;
		return settings;
	}
	if ( axisCount > 0 && planarFaceCount == 0 ) {
		settings.mode = TriSoupUVMode::PlanarAxis;
		settings.axis = 0xFF; // dominant normal axis per new face
		for ( const TriSoupFace& face : m_faces )
		{
			if ( face.m_uvMode == TriSoupUVMode::PlanarAxis ) {
				settings.scaleU = face.m_uvScaleU > 0.0f ? face.m_uvScaleU : 1.0f;
				settings.scaleV = face.m_uvScaleV > 0.0f ? face.m_uvScaleV : 1.0f;
				break;
			}
		}
		return settings;
	}
	settings.mode = TriSoupUVMode::PlanarFace;
	for ( const TriSoupFace& face : m_faces )
	{
		if ( face.m_uvMode == TriSoupUVMode::PlanarFace ) {
			settings.scaleU = face.m_uvScaleU > 0.0f ? face.m_uvScaleU : 1.0f;
			settings.scaleV = face.m_uvScaleV > 0.0f ? face.m_uvScaleV : 1.0f;
			break;
		}
	}
	return settings;
}

void TriSoup::applyUVSettingsToFace( TriSoupFace& face, const UVGeneratorSettings& settings ) const {
	if ( settings.mode == TriSoupUVMode::Unset || settings.mode == TriSoupUVMode::Atlas ) {
		face.clearUVs();
		return;
	}
	face.m_uvMode = settings.mode;
	face.m_uvAxis = settings.axis;
	if ( settings.mode == TriSoupUVMode::PlanarAxis && face.m_uvAxis >= 3 ) {
		face.m_uvAxis = TriSoup_faceDominantAxis( face, m_vertices, m_vertexIndices );
	}
	face.m_uvScaleU = settings.scaleU > 0.0f ? settings.scaleU : 1.0f;
	face.m_uvScaleV = settings.scaleV > 0.0f ? settings.scaleV : 1.0f;
	std::vector<Vector2> uvs;
	if ( computePlanarFaceUVs( face, uvs ) ) {
		face.m_uvs = std::move( uvs );
	}
	else
	{
		face.clearUVs();
	}
}

void TriSoup::refreshUVData(){
	UpdateCachedData();
	SceneChangeNotify();
}

void TriSoup::refreshPlanarUVsForTextureChange(){
	std::size_t changed = 0;
	for ( TriSoupFace& face : m_faces )
	{
		if ( face.m_uvMode != TriSoupUVMode::PlanarFace && face.m_uvMode != TriSoupUVMode::PlanarAxis ) {
			continue;
		}
		std::vector<Vector2> desired;
		if ( !computePlanarFaceUVs( face, desired ) ) {
			if ( !face.m_uvs.empty() ) {
				face.clearUVs();
				++changed;
			}
			continue;
		}
		bool differs = face.m_uvs.size() != desired.size();
		if ( !differs ) {
			for ( std::size_t i = 0; i != desired.size(); ++i )
			{
				if ( !TriSoup_uvNear( face.m_uvs[i], desired[i] ) ) {
					differs = true;
					break;
				}
			}
		}
		if ( differs ) {
			face.m_uvs = std::move( desired );
			++changed;
		}
	}
	if ( changed != 0 ) {
		refreshUVData();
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
		rebuildVertexLookup();
		for ( TriSoupFace& face : m_faces )
		{
			applyPlanarFaceUVToFace( face );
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
	rebuildVertexLookup();
	for ( TriSoupFace& face : m_faces )
	{
		applyPlanarFaceUVToFace( face );
	}
	tessellate();
	topologyChanged();
}

void TriSoup::setMesh( const std::vector<Vector3>& positions,
                       const std::vector<TriSoupMeshFaceInput>& faces,
                       const char* shaderName,
                       int contentFlags, int surfaceFlags, int collisionType ){
	if ( shaderName != nullptr && !string_empty( shaderName ) ) {
		initShader( shaderName );
	}
	m_contentFlags = contentFlags;
	m_surfaceFlags = surfaceFlags;
	m_collisionType = collisionType;

	const std::size_t vertexCount = positions.size();
	const std::size_t faceCount = faces.size();
	if ( vertexCount > static_cast<std::size_t>( std::numeric_limits<TriSoupId>::max() )
	  || faceCount > static_cast<std::size_t>( std::numeric_limits<TriSoupId>::max() )
	  || vertexCount + faceCount > static_cast<std::size_t>( std::numeric_limits<TriSoupId>::max() ) ) {
		return;
	}

	m_vertices.clear();
	m_vertices.reserve( vertexCount );
	for ( std::size_t i = 0; i != vertexCount; ++i )
	{
		m_vertices.emplace_back( static_cast<TriSoupId>( i ), positions[i] );
	}
	m_faces.clear();
	m_faces.reserve( faceCount );
	for ( std::size_t i = 0; i != faceCount; ++i )
	{
		const TriSoupMeshFaceInput& input = faces[i];
		if ( input.m_vertices.size() < 3 ) {
			continue;
		}
		bool valid = true;
		for ( const TriSoupId index : input.m_vertices ) {
			if ( index >= vertexCount ) {
				valid = false;
				break;
			}
		}
		if ( !valid ) {
			continue;
		}
		TriSoupFace face( static_cast<TriSoupId>( vertexCount + m_faces.size() ), input.m_vertices, 0 );
		if ( input.m_uvs.size() == input.m_vertices.size() ) {
			face.m_uvs = input.m_uvs;
			face.m_uvMode = TriSoupUVMode::Custom;
		}
		if ( input.m_normals.size() == input.m_vertices.size() ) {
			std::vector<Vector3> normals;
			normals.reserve( input.m_normals.size() );
			for ( const Vector3& normal : input.m_normals )
			{
				Vector3 unit = normal;
				if ( vector3_length_squared( unit ) <= 1e-18 ) {
					normals.clear();
					break;
				}
				vector3_normalise( unit );
				normals.push_back( unit );
			}
			face.m_normals = std::move( normals );
		}
		m_faces.push_back( std::move( face ) );
	}
	m_nextId = static_cast<TriSoupId>( vertexCount + m_faces.size() );
	rebuildVertexLookup();
	tessellate();
	rebuildTriangleLookup();
	topologyChanged();
	geometryChanged();
}

bool TriSoup::flipFaceDiagonal( TriSoupId faceId ){
	const auto faceFound = m_faceIndices.find( faceId );
	if ( faceFound == m_faceIndices.end() ) {
		return false;
	}

	TriSoupFace& face = m_faces[faceFound->second];
	if ( face.m_vertices.size() < 4 ) {
		return false;
	}

	const auto triangleFound = m_faceTriangles.find( faceId );
	if ( triangleFound == m_faceTriangles.end() || triangleFound->second.size() + 2 != face.m_vertices.size() ) {
		return false;
	}

	if ( face.m_vertices.size() > 4 )
	{
		// Convex n-gons store no diagonal: the fan tessellator always uses the
		// first loop corner as apex, so flipping rotates the loop to move the
		// apex (and the fan diagonals) to the next corner. Apex positions whose
		// fan would include a degenerate collinear triangle are skipped; the
		// original order is the last step and is not counted as a change.
		auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
			return m_vertices[m_vertexIndices.at( id )].m_position;
		};
		std::vector<TriSoupId> rotated = face.m_vertices;
		bool found = false;
		std::size_t rotations = 0;
		for ( std::size_t step = 1; step + 1 < rotated.size() && !found; ++step )
		{
			std::rotate( rotated.begin(), rotated.begin() + 1, rotated.end() );
			rotations = step;
			found = true;
			for ( std::size_t i = 1; i + 1 < rotated.size(); ++i )
			{
				const Vector3 incoming = vector3_subtracted( vertexPosition( rotated[i] ), vertexPosition( rotated[0] ) );
				const Vector3 outgoing = vector3_subtracted( vertexPosition( rotated[i + 1] ), vertexPosition( rotated[0] ) );
				const Vector3 normal = vector3_cross( incoming, outgoing );
				if ( vector3_length_squared( normal ) <= 1e-12 * vector3_length_squared( incoming ) * vector3_length_squared( outgoing ) + 1e-18 ) {
					found = false;
					break;
				}
			}
		}
		if ( !found ) {
			return false;
		}
		face.m_vertices = std::move( rotated );
		if ( face.hasUVs() && rotations % face.m_uvs.size() != 0 ) {
			const std::size_t offset = rotations % face.m_uvs.size();
			std::rotate( face.m_uvs.begin(), face.m_uvs.begin() + offset, face.m_uvs.end() );
		}
		if ( face.hasNormals() && rotations % face.m_normals.size() != 0 ) {
			const std::size_t offset = rotations % face.m_normals.size();
			std::rotate( face.m_normals.begin(), face.m_normals.begin() + offset, face.m_normals.end() );
		}
		const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();
		tessellatePreservingWinding( oldReversedByFace, std::map<TriSoupId, bool>() );
		rebuildEdges();
		UpdateCachedData();
		SceneChangeNotify();
		return true;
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

std::size_t TriSoup::subdivideFaces( const std::set<TriSoupId>& faceIds, TriSoupCreatedFaces& createdFaces ){
	createdFaces.clear();
	if ( faceIds.empty() ) {
		return 0;
	}

	struct Plan
	{
		TriSoupId m_id;
		std::vector<TriSoupId> m_loop;
		std::vector<TriSoupId> m_midpoints;
		TriSoupId m_center;
		std::uint8_t m_diagonal;
		bool m_reversed;
		std::vector<TriSoupId> m_children;
		bool m_hasUVs = false;
		std::vector<Vector2> m_uvs;
		std::vector<Vector2> m_midpointUVs;
		Vector2 m_centerUV = Vector2( 0, 0 );
		TriSoupUVMode m_uvMode = TriSoupUVMode::Unset;
		std::uint8_t m_uvAxis = 0;
		float m_uvScaleU = 1.0f;
		float m_uvScaleV = 1.0f;
		bool m_hasNormals = false;
		std::vector<Vector3> m_normals;
		std::vector<Vector3> m_midpointNormals;
		Vector3 m_centerNormal = Vector3( 0, 0, 0 );
	};

	const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();

	std::map<std::uint64_t, TriSoupId> midpointIds;
	std::map<TriSoupId, Vector3> newVertexPositions;
	auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
		return m_vertices[m_vertexIndices.at( id )].m_position;
	};
	auto midpointFor = [this, &midpointIds, &newVertexPositions]( TriSoupId first, TriSoupId second ) -> TriSoupId {
		const TriSoupId id = createEdgePoint( first, second, 0.5, midpointIds );
		if ( newVertexPositions.find( id ) == newVertexPositions.end() ) {
			newVertexPositions.emplace( id, m_vertices.back().m_position );
		}
		return id;
	};
	auto plannedPosition = [&]( TriSoupId id ) -> const Vector3& {
		const auto found = newVertexPositions.find( id );
		return found != newVertexPositions.end() ? found->second : vertexPosition( id );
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
		const std::size_t corners = face.m_vertices.size();
		if ( corners < 3 ) {
			continue;
		}

		if ( TriSoup_hasRepeatedVertices( face.m_vertices ) ) {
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

		// Larger convex faces are supported: each becomes one quad per corner
		// around the centre vertex. Concave n-gons are still refused because the
		// children would not be planar quads.
		if ( corners > 4 )
		{
			const Vector3 normal = TriSoup_loopNormal( face.m_vertices, vertexPosition );
			if ( vector3_length_squared( normal ) < 1e-12 ) {
				continue;
			}
			Vector3 normalised = normal;
			vector3_normalise( normalised );
			if ( !TriSoup_hasConsistentTurning( face.m_vertices, vertexPosition, normalised ) ) {
				continue;
			}
		}

		Plan plan;
		plan.m_id = faceId;
		plan.m_loop = face.m_vertices;
		plan.m_diagonal = face.m_diagonal;
		plan.m_hasUVs = face.hasUVs();
		plan.m_uvMode = face.m_uvMode;
		plan.m_uvAxis = face.m_uvAxis;
		plan.m_uvScaleU = face.m_uvScaleU;
		plan.m_uvScaleV = face.m_uvScaleV;
		if ( plan.m_hasUVs ) {
			plan.m_uvs = face.m_uvs;
			plan.m_midpointUVs.resize( corners );
			for ( std::size_t corner = 0; corner != corners; ++corner )
			{
				plan.m_midpointUVs[corner] = TriSoup_midUV( plan.m_uvs[corner], plan.m_uvs[( corner + 1 ) % corners] );
			}
			double sumU = 0.0;
			double sumV = 0.0;
			for ( const Vector2& uv : plan.m_uvs )
			{
				sumU += uv.x();
				sumV += uv.y();
			}
			plan.m_centerUV = Vector2(
				static_cast<float>( sumU / static_cast<double>( corners ) ),
				static_cast<float>( sumV / static_cast<double>( corners ) )
			);
		}
		plan.m_hasNormals = face.hasNormals();
		if ( plan.m_hasNormals ) {
			plan.m_normals = face.m_normals;
			plan.m_midpointNormals.resize( corners );
			Vector3 sum( 0, 0, 0 );
			for ( std::size_t corner = 0; corner != corners; ++corner )
			{
				plan.m_midpointNormals[corner] = TriSoup_midNormal( plan.m_normals[corner], plan.m_normals[( corner + 1 ) % corners] );
				vector3_add( sum, plan.m_normals[corner] );
			}
			if ( vector3_length_squared( sum ) > 1e-18 ) {
				vector3_normalise( sum );
				plan.m_centerNormal = sum;
			}
			else
			{
				Vector3 faceNormal;
				plan.m_centerNormal = computeFaceNormal( faceId, faceNormal ) ? faceNormal : plan.m_normals[0];
			}
		}

		const auto reversedFound = oldReversedByFace.find( faceId );
		plan.m_reversed = reversedFound != oldReversedByFace.end()
		               && !reversedFound->second.empty()
		               && reversedFound->second.front();

		plan.m_midpoints.resize( corners );
		for ( std::size_t corner = 0; corner != corners; ++corner )
		{
			plan.m_midpoints[corner] = midpointFor( plan.m_loop[corner], plan.m_loop[( corner + 1 ) % corners] );
		}

		Vector3 center( 0, 0, 0 );
		for ( const TriSoupId id : plan.m_loop )
		{
			vector3_add( center, vertexPosition( id ) );
		}
		plan.m_center = m_nextId++;
		const Vector3 centerPosition = vector3_scaled( center, 1.0 / static_cast<double>( corners ) );
		m_vertices.emplace_back( plan.m_center, centerPosition );
		newVertexPositions.emplace( plan.m_center, centerPosition );

		plan.m_children.resize( corners );
		for ( std::size_t child = 0; child != corners; ++child )
		{
			plan.m_children[child] = m_nextId++;
		}

		plans.push_back( std::move( plan ) );
	}

	if ( plans.empty() ) {
		return 0;
	}

	std::map<TriSoupId, const Plan*> plansById;
	for ( const Plan& plan : plans )
	{
		plansById.emplace( plan.m_id, &plan );
	}

	// Insert the new edge midpoints into unselected faces that share a subdivided
	// edge. Without this they would keep the original long edge and leave a
	// T-junction; inserting the collinear vertex keeps the mesh watertight and
	// the neighbour stays a convex polygon.
	std::map<TriSoupId, std::vector<TriSoupId>> neighbourLoops;
	std::map<TriSoupId, std::vector<Vector2>> neighbourUVs;
	std::map<TriSoupId, std::vector<Vector3>> neighbourNormals;
	std::map<TriSoupId, bool> neighbourReversed;
	if ( !midpointIds.empty() )
	{
		for ( const TriSoupFace& face : m_faces )
		{
			if ( plansById.find( face.m_id ) != plansById.end() ) {
				continue;
			}
			const std::size_t count = face.m_vertices.size();
			if ( count < 3 ) {
				continue;
			}
			const bool neighbourHasUVs = face.hasUVs();
			const bool neighbourHasNormals = face.hasNormals();
			std::vector<TriSoupId> augmented;
			std::vector<Vector2> augmentedUVs;
			std::vector<Vector3> augmentedNormals;
			augmented.reserve( count + 1 );
			if ( neighbourHasUVs ) {
				augmentedUVs.reserve( count + 1 );
			}
			if ( neighbourHasNormals ) {
				augmentedNormals.reserve( count + 1 );
			}
			bool changed = false;
			for ( std::size_t corner = 0; corner != count; ++corner )
			{
				const TriSoupId first = face.m_vertices[corner];
				const TriSoupId second = face.m_vertices[( corner + 1 ) % count];
				augmented.push_back( first );
				if ( neighbourHasUVs ) {
					augmentedUVs.push_back( face.m_uvs[corner] );
				}
				if ( neighbourHasNormals ) {
					augmentedNormals.push_back( face.m_normals[corner] );
				}
				const auto found = midpointIds.find( TriSoup_edgeKey( first, second ) );
				if ( found != midpointIds.end() ) {
					augmented.push_back( found->second );
					if ( neighbourHasUVs ) {
						augmentedUVs.push_back( TriSoup_midUV( face.m_uvs[corner], face.m_uvs[( corner + 1 ) % count] ) );
					}
					if ( neighbourHasNormals ) {
						augmentedNormals.push_back( TriSoup_midNormal( face.m_normals[corner], face.m_normals[( corner + 1 ) % count] ) );
					}
					changed = true;
				}
			}
			if ( !changed ) {
				continue;
			}
			if ( augmented.size() < 3 || TriSoup_hasRepeatedVertices( augmented ) ) {
				continue;
			}
			if ( !TriSoup_rotateToFanApex( augmented, augmentedUVs, augmentedNormals, plannedPosition ) ) {
				continue;
			}
			const Vector3 normal = TriSoup_loopNormal( augmented, plannedPosition );
			if ( vector3_length_squared( normal ) < 1e-12 ) {
				continue;
			}
			const Vector3 referenceNormal = renderedFaceNormal( face.m_id );
			const auto trianglesFound = m_faceTriangles.find( face.m_id );
			const bool fallback = trianglesFound != m_faceTriangles.end() && !trianglesFound->second.empty()
			                   && m_triangles[trianglesFound->second.front()].m_reversed;
			neighbourReversed.emplace( face.m_id, TriSoup_reversedForRenderedNormal( normal, referenceNormal, fallback ) );
			neighbourLoops.emplace( face.m_id, std::move( augmented ) );
			if ( neighbourHasUVs ) {
				neighbourUVs.emplace( face.m_id, std::move( augmentedUVs ) );
			}
			if ( neighbourHasNormals ) {
				neighbourNormals.emplace( face.m_id, std::move( augmentedNormals ) );
			}
		}
	}

	std::vector<TriSoupFace> faces;
	faces.reserve( m_faces.size() + plans.size() * 3 );
	for ( auto& face : m_faces )
	{
		const auto planFound = plansById.find( face.m_id );
		if ( planFound == plansById.end() ) {
			const auto rewrites = neighbourLoops.find( face.m_id );
			if ( rewrites != neighbourLoops.end() ) {
				TriSoupFace rewritten( face.m_id, rewrites->second, face.m_diagonal );
				TriSoup_copyUVGenerator( rewritten, face );
				const auto uvRewrites = neighbourUVs.find( face.m_id );
				if ( uvRewrites != neighbourUVs.end() ) {
					rewritten.m_uvs = uvRewrites->second;
				}
				const auto normalRewrites = neighbourNormals.find( face.m_id );
				if ( normalRewrites != neighbourNormals.end() ) {
					rewritten.m_normals = normalRewrites->second;
				}
				faces.push_back( std::move( rewritten ) );
			}
			else
			{
				faces.push_back( std::move( face ) );
			}
			continue;
		}

		const Plan& plan = *planFound->second;
		const std::size_t corners = plan.m_loop.size();
		for ( std::size_t corner = 0; corner != corners; ++corner )
		{
			const std::size_t previous = ( corner + corners - 1 ) % corners;
			const TriSoupId previousMidpoint = plan.m_midpoints[previous];
			TriSoupFace child(
				plan.m_children[corner],
				std::vector<TriSoupId>{ plan.m_loop[corner], plan.m_midpoints[corner], plan.m_center, previousMidpoint },
				plan.m_diagonal
			);
			child.m_uvMode = plan.m_uvMode;
			child.m_uvAxis = plan.m_uvAxis;
			child.m_uvScaleU = plan.m_uvScaleU;
			child.m_uvScaleV = plan.m_uvScaleV;
			if ( plan.m_hasUVs ) {
				child.m_uvs = { plan.m_uvs[corner], plan.m_midpointUVs[corner], plan.m_centerUV, plan.m_midpointUVs[previous] };
			}
			if ( plan.m_hasNormals ) {
				child.m_normals = { plan.m_normals[corner], plan.m_midpointNormals[corner], plan.m_centerNormal, plan.m_midpointNormals[previous] };
			}
			faces.push_back( std::move( child ) );
		}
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
	for ( const auto& entry : neighbourReversed )
	{
		childReversed.emplace( entry.first, entry.second );
	}

	tessellatePreservingWinding( oldReversedByFace, childReversed );

	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();

	for ( const Plan& plan : plans )
	{
		createdFaces.emplace( plan.m_id, plan.m_children );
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
		Vector3 normal = TriSoup_loopNormal( loop, vertexPosition );
		Vector3 centroid( 0, 0, 0 );
		for ( const TriSoupId id : loop )
		{
			vector3_add( centroid, vertexPosition( id ) );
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

	const UVGeneratorSettings newFaceUV = defaultNewFaceUVSettings();
	std::map<TriSoupId, bool> newFaceReversed;
	const std::size_t wallFaceStart = m_faces.size();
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
	for ( std::size_t i = wallFaceStart; i < m_faces.size(); ++i )
	{
		applyUVSettingsToFace( m_faces[i], newFaceUV );
	}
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

		if ( TriSoup_hasRepeatedVertices( face.m_vertices ) ) {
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
		selected.m_loopNormal = TriSoup_loopNormal( selected.m_loop, vertexPosition );

		// Rendered normal: sum the source triangles with their per-triangle
		// reversal flags, so the extrusion follows the visible side.
		selected.m_renderedNormal = renderedFaceNormal( faceId );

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
	const UVGeneratorSettings newFaceUV = defaultNewFaceUVSettings();
	std::map<TriSoupId, bool> newFaceReversed;
	const std::size_t wallFaceStart = m_faces.size();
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
	for ( std::size_t i = wallFaceStart; i < m_faces.size(); ++i )
	{
		applyUVSettingsToFace( m_faces[i], newFaceUV );
	}
	tessellatePreservingWinding( oldReversedByFace, newFaceReversed );

	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();

	return selectedFaces.size();
}

std::size_t TriSoup::fillEdges( const std::set<std::uint64_t>& edgeKeys ){
	if ( edgeKeys.size() < 2 ) {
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

	// Convex polygons of any corner count: the fan tessellator handles them as
	// long as the apex is rotated away from collinear T-junction vertices.
	if ( loop.size() < 3 ) {
		return 0;
	}

	Vector3 normal = TriSoup_loopNormal( loop, vertexPosition );
	if ( vector3_length_squared( normal ) < 1e-12 ) {
		return 0; // degenerate, zero-area fill
	}
	vector3_normalise( normal );

	// Convex, non-self-intersecting loops only: the fan tessellator cannot
	// represent concave or twisted faces.
	if ( !TriSoup_hasConsistentTurning( loop, vertexPosition, normal ) ) {
		return 0;
	}
	if ( !TriSoup_rotateToFanApex( loop, vertexPosition ) ) {
		return 0;
	}

	const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();
	const UVGeneratorSettings newFaceUV = defaultNewFaceUVSettings();

	const TriSoupId face = m_nextId++;
	m_faces.emplace_back( face, loop );
	applyUVSettingsToFace( m_faces.back(), newFaceUV );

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
	std::set<TriSoupId> removed;
	for ( const TriSoupId id : vertexIds )
	{
		if ( id != survivor ) {
			replacements.emplace( id, survivor );
			removed.insert( id );
		}
	}

	DoubleVector3 sum( 0, 0, 0 );
	for ( const TriSoupId id : vertexIds )
	{
		const Vector3& position = m_vertices[m_vertexIndices.at( id )].m_position;
		sum.x() += position.x();
		sum.y() += position.y();
		sum.z() += position.z();
	}
	const double averageScale = 1.0 / static_cast<double>( vertexIds.size() );
	std::map<TriSoupId, Vector3> survivorPositions;
	survivorPositions.emplace( survivor, Vector3( sum.x() * averageScale, sum.y() * averageScale, sum.z() * averageScale ) );

	return applyVertexMerge( replacements, survivorPositions, removed );
}

std::size_t TriSoup::applyVertexMerge( const std::map<TriSoupId, TriSoupId>& replacements,
                                       const std::map<TriSoupId, Vector3>& survivorPositions,
                                       const std::set<TriSoupId>& removedVertices ){
	auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
		return m_vertices[m_vertexIndices.at( id )].m_position;
	};

	auto plannedPosition = [&]( TriSoupId id ) -> const Vector3& {
		const auto found = survivorPositions.find( id );
		return found != survivorPositions.end() ? found->second : vertexPosition( id );
	};

	struct PlannedFace
	{
		TriSoupId m_id;
		std::vector<TriSoupId> m_loop;
		std::vector<Vector2> m_uvs;
		std::uint8_t m_diagonal;
		TriSoupUVMode m_uvMode;
		std::uint8_t m_uvAxis;
		float m_uvScaleU;
		float m_uvScaleV;
		bool m_affected;
		bool m_sizeChanged;
		bool m_reversed;
		std::vector<Vector3> m_normals;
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
			if ( replacements.find( id ) != replacements.end() || survivorPositions.find( id ) != survivorPositions.end() ) {
				affected = true;
				break;
			}
		}

		if ( !affected ) {
			planned.push_back( PlannedFace{ face.m_id, face.m_vertices, face.m_uvs, face.m_diagonal,
			                               face.m_uvMode, face.m_uvAxis, face.m_uvScaleU, face.m_uvScaleV,
			                               false, false, false, face.m_normals } );
			continue;
		}

		// Re-point merged IDs, then collapse consecutive duplicates including the
		// wraparound pair. Non-consecutive duplicates would make a bow-tie or a
		// self-touching loop and are rejected below. The corner UV array collapses
		// in lockstep: when a run contains the survivor's own corner its UV wins,
		// otherwise the first corner's UV is kept.
		const bool hadUVs = face.hasUVs();
		const bool hadNormals = face.hasNormals();
		std::vector<TriSoupId> loop;
		std::vector<Vector2> loopUVs;
		std::vector<Vector3> loopNormals;
		std::vector<bool> loopOwn;
		loop.reserve( face.m_vertices.size() );
		if ( hadUVs ) {
			loopUVs.reserve( face.m_vertices.size() );
		}
		if ( hadNormals ) {
			loopNormals.reserve( face.m_vertices.size() );
		}
		loopOwn.reserve( face.m_vertices.size() );
		for ( std::size_t corner = 0; corner != face.m_vertices.size(); ++corner )
		{
			const TriSoupId id = face.m_vertices[corner];
			const auto replacement = replacements.find( id );
			const TriSoupId mapped = replacement != replacements.end() ? replacement->second : id;
			const Vector2 uv = hadUVs ? face.m_uvs[corner] : Vector2( 0, 0 );
			const Vector3 normal = hadNormals ? face.m_normals[corner] : Vector3( 0, 0, 0 );
			const bool own = id == mapped;
			if ( !loop.empty() && loop.back() == mapped ) {
				if ( own && !loopOwn.back() ) {
					if ( hadUVs ) {
						loopUVs.back() = uv;
					}
					if ( hadNormals ) {
						loopNormals.back() = normal;
					}
					loopOwn.back() = true;
				}
				continue;
			}
			loop.push_back( mapped );
			if ( hadUVs ) {
				loopUVs.push_back( uv );
			}
			if ( hadNormals ) {
				loopNormals.push_back( normal );
			}
			loopOwn.push_back( own );
		}
		if ( loop.size() > 1 && loop.front() == loop.back() ) {
			if ( loopOwn.back() && !loopOwn.front() ) {
				if ( hadUVs ) {
					loopUVs.front() = loopUVs.back();
				}
				if ( hadNormals ) {
					loopNormals.front() = loopNormals.back();
				}
				loopOwn.front() = true;
			}
			loop.pop_back();
			if ( hadUVs ) {
				loopUVs.pop_back();
			}
			if ( hadNormals ) {
				loopNormals.pop_back();
			}
			loopOwn.pop_back();
		}

		if ( loop.size() >= 3 && TriSoup_hasRepeatedVertices( loop ) ) {
			return 0;
		}

		const Vector3 normal = TriSoup_loopNormal( loop, plannedPosition );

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
			const Vector3 oldRendered = renderedFaceNormal( face.m_id );
			const auto trianglesFound = m_faceTriangles.find( face.m_id );
			const bool fallback = trianglesFound != m_faceTriangles.end() && !trianglesFound->second.empty()
			                   && m_triangles[trianglesFound->second.front()].m_reversed;
			reversed = TriSoup_reversedForRenderedNormal( normal, oldRendered, fallback );
			changedFaceReversed.emplace( face.m_id, reversed );
		}

		planned.push_back( PlannedFace{ face.m_id, std::move( loop ), hadUVs ? std::move( loopUVs ) : std::vector<Vector2>(),
		                               face.m_diagonal, face.m_uvMode, face.m_uvAxis, face.m_uvScaleU, face.m_uvScaleV,
		                               true, sizeChanged, reversed,
		                               hadNormals ? std::move( loopNormals ) : std::vector<Vector3>() } );
	}

	// Reject coincident result faces instead of silently deleting one of them.
	std::map<std::vector<TriSoupId>, bool> faceKeys;
	for ( const PlannedFace& face : planned )
	{
		const auto key = TriSoup_canonicalLoop( face.m_loop );
		const auto inserted = faceKeys.emplace( key, face.m_affected );
		if ( !inserted.second && ( face.m_affected || inserted.first->second ) ) {
			return 0;
		}
	}

	// Re-pointing may stitch existing edges together, but it must not increase an
	// edge beyond two incident faces.
	const auto oldEdgeCounts = TriSoup_polygonEdgeCounts( m_faces, []( const TriSoupFace& face ) -> const std::vector<TriSoupId>& {
		return face.m_vertices;
	} );
	const auto newEdgeCounts = TriSoup_polygonEdgeCounts( planned, []( const PlannedFace& face ) -> const std::vector<TriSoupId>& {
		return face.m_loop;
	} );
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
	vertices.reserve( m_vertices.size() - removedVertices.size() );
	for ( auto& vertex : m_vertices )
	{
		const auto position = survivorPositions.find( vertex.m_id );
		if ( position != survivorPositions.end() ) {
			vertex.m_position = position->second;
			vertices.push_back( std::move( vertex ) );
		}
		else if ( removedVertices.find( vertex.m_id ) == removedVertices.end() )
		{
			vertices.push_back( std::move( vertex ) );
		}
	}
	m_vertices = std::move( vertices );

	std::vector<TriSoupFace> faces;
	faces.reserve( planned.size() );
	for ( auto& face : planned )
	{
		TriSoupFace output( face.m_id, std::move( face.m_loop ), face.m_diagonal );
		output.m_uvs = std::move( face.m_uvs );
		output.m_uvMode = face.m_uvMode;
		output.m_uvAxis = face.m_uvAxis;
		output.m_uvScaleU = face.m_uvScaleU;
		output.m_uvScaleV = face.m_uvScaleV;
		output.m_normals = std::move( face.m_normals );
		faces.push_back( std::move( output ) );
	}
	m_faces = std::move( faces );

	rebuildVertexLookup();
	tessellatePreservingWinding( oldReversedByFace, changedFaceReversed );
	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();

	return removedVertices.size();
}

namespace {
std::size_t TriSoup_collectWeldGroups( const std::vector<TriSoupVertex>& vertices, double toleranceValue,
                                       std::map<TriSoupId, TriSoupId>& replacements,
                                       std::map<TriSoupId, Vector3>& survivorPositions,
                                       std::map<TriSoupId, TriSoupId>& remap ){
	const double toleranceSquared = toleranceValue * toleranceValue;

	struct CellKey
	{
		long long m_x, m_y, m_z;
		bool operator<( const CellKey& other ) const {
			if ( m_x != other.m_x ) return m_x < other.m_x;
			if ( m_y != other.m_y ) return m_y < other.m_y;
			return m_z < other.m_z;
		}
	};
	auto cellOf = [toleranceValue]( const Vector3& position ) -> CellKey {
		return CellKey{
			static_cast<long long>( std::floor( position.x() / toleranceValue ) ),
			static_cast<long long>( std::floor( position.y() / toleranceValue ) ),
			static_cast<long long>( std::floor( position.z() / toleranceValue ) )
		};
	};

	const std::size_t count = vertices.size();
	std::vector<std::size_t> parent( count );
	for ( std::size_t i = 0; i != count; ++i )
	{
		parent[i] = i;
	}
	auto findRoot = [&parent]( std::size_t index ){
		while ( parent[index] != index )
		{
			parent[index] = parent[parent[index]];
			index = parent[index];
		}
		return index;
	};

	// Single-linkage clustering in a grid of tolerance-sized cells. Neighbouring
	// cells are checked so pairs straddling a cell boundary still weld.
	std::map<CellKey, std::vector<std::size_t>> cells;
	for ( std::size_t i = 0; i != count; ++i )
	{
		const Vector3& position = vertices[i].m_position;
		const CellKey cell = cellOf( position );
		for ( long long dx = -1; dx <= 1; ++dx )
		{
			for ( long long dy = -1; dy <= 1; ++dy )
			{
				for ( long long dz = -1; dz <= 1; ++dz )
				{
					const auto found = cells.find( CellKey{ cell.m_x + dx, cell.m_y + dy, cell.m_z + dz } );
					if ( found == cells.end() ) {
						continue;
					}
					for ( const std::size_t other : found->second )
					{
						const Vector3 difference = vector3_subtracted( position, vertices[other].m_position );
						if ( vector3_length_squared( difference ) <= toleranceSquared ) {
							const std::size_t rootA = findRoot( i );
							const std::size_t rootB = findRoot( other );
							if ( rootA != rootB ) {
								if ( rootA < rootB ) {
									parent[rootB] = rootA;
								}
								else
								{
									parent[rootA] = rootB;
								}
							}
						}
					}
				}
			}
		}
		cells[cell].push_back( i );
	}

	std::map<std::size_t, std::vector<std::size_t>> clusters;
	for ( std::size_t i = 0; i != count; ++i )
	{
		clusters[findRoot( i )].push_back( i );
	}

	std::size_t removedCount = 0;
	for ( const auto& entry : clusters )
	{
		if ( entry.second.size() < 2 ) {
			continue;
		}
		std::size_t survivorIndex = entry.second.front();
		for ( const std::size_t index : entry.second )
		{
			if ( vertices[index].m_id < vertices[survivorIndex].m_id ) {
				survivorIndex = index;
			}
		}
		const TriSoupId survivor = vertices[survivorIndex].m_id;

		DoubleVector3 sum( 0, 0, 0 );
		for ( const std::size_t index : entry.second )
		{
			const Vector3& position = vertices[index].m_position;
			sum.x() += position.x();
			sum.y() += position.y();
			sum.z() += position.z();
		}
		const double averageScale = 1.0 / static_cast<double>( entry.second.size() );
		survivorPositions.emplace( survivor, Vector3( sum.x() * averageScale, sum.y() * averageScale, sum.z() * averageScale ) );

		for ( const std::size_t index : entry.second )
		{
			const TriSoupId id = vertices[index].m_id;
			if ( id != survivor ) {
				replacements.emplace( id, survivor );
				remap.emplace( id, survivor );
				++removedCount;
			}
		}
	}
	return removedCount;
}
}

std::size_t TriSoup::weldVertices( float tolerance, std::map<TriSoupId, TriSoupId>& mergedInto ){
	mergedInto.clear();
	if ( !( tolerance > 0.0f ) || m_vertices.size() < 2 ) {
		return 0;
	}

	std::map<TriSoupId, TriSoupId> replacements;
	std::map<TriSoupId, Vector3> survivorPositions;
	std::map<TriSoupId, TriSoupId> remap;
	if ( TriSoup_collectWeldGroups( m_vertices, static_cast<double>( tolerance ), replacements, survivorPositions, remap ) == 0 ) {
		return 0;
	}
	std::set<TriSoupId> removed;
	for ( const auto& entry : replacements )
	{
		removed.insert( entry.first );
	}

	const std::size_t merged = applyVertexMerge( replacements, survivorPositions, removed );
	if ( merged == 0 ) {
		return 0;
	}
	mergedInto = std::move( remap );
	return merged;
}

bool TriSoup::hasCoincidentVertices( float tolerance ) const {
	if ( !( tolerance > 0.0f ) || m_vertices.size() < 2 ) {
		return false;
	}
	std::map<TriSoupId, TriSoupId> replacements;
	std::map<TriSoupId, Vector3> survivorPositions;
	std::map<TriSoupId, TriSoupId> remap;
	return TriSoup_collectWeldGroups( m_vertices, static_cast<double>( tolerance ), replacements, survivorPositions, remap ) != 0;
}

bool TriSoup::hasUnusedVertices() const {
	std::set<TriSoupId> referenced;
	for ( const TriSoupFace& face : m_faces )
	{
		referenced.insert( face.m_vertices.begin(), face.m_vertices.end() );
	}
	for ( const TriSoupVertex& vertex : m_vertices )
	{
		if ( referenced.find( vertex.m_id ) == referenced.end() ) {
			return true;
		}
	}
	return false;
}

std::size_t TriSoup::deleteUnusedVertices(){
	std::set<TriSoupId> referenced;
	for ( const TriSoupFace& face : m_faces )
	{
		referenced.insert( face.m_vertices.begin(), face.m_vertices.end() );
	}
	std::size_t referencedCount = 0;
	for ( const TriSoupVertex& vertex : m_vertices )
	{
		if ( referenced.find( vertex.m_id ) != referenced.end() ) {
			++referencedCount;
		}
	}
	if ( referencedCount == m_vertices.size() ) {
		return 0;
	}

	std::vector<TriSoupVertex> vertices;
	vertices.reserve( referencedCount );
	for ( TriSoupVertex& vertex : m_vertices )
	{
		if ( referenced.find( vertex.m_id ) != referenced.end() ) {
			vertices.push_back( std::move( vertex ) );
		}
	}
	const std::size_t removedCount = m_vertices.size() - vertices.size();
	m_vertices = std::move( vertices );

	const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();
	rebuildVertexLookup();
	tessellatePreservingWinding( oldReversedByFace, std::map<TriSoupId, bool>() );
	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();

	return removedCount;
}

std::size_t TriSoup::splitFaces( const std::vector<TriSoupCutSegment>& segments, TriSoupCreatedFaces& createdFaces, TriSoupCreatedEdges& createdEdges, bool dryRun ){
	createdFaces.clear();
	createdEdges.clear();
	if ( segments.empty() ) {
		return 0;
	}

	struct CutPointPlan
	{
		TriSoupId m_first;
		TriSoupId m_second;
		double m_t;
		TriSoupId m_id;
		Vector3 m_position;
		std::size_t m_uses;
	};
	struct SegmentPlan
	{
		TriSoupId m_source;
		std::size_t m_firstPoint;
		std::size_t m_secondPoint;
		std::size_t m_firstCorner;
		std::size_t m_secondCorner;
		TriSoupId m_firstVertex;
		TriSoupId m_secondVertex;
		bool m_firstExisting;
		bool m_secondExisting;
		TriSoupId m_newFace = 0;
		std::uint64_t m_cutEdge = 0;
	};
	struct PlannedFace
	{
		TriSoupFace m_face;
		bool m_affected;
	};

	auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
		return m_vertices[m_vertexIndices.at( id )].m_position;
	};

	const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();
	TriSoupId nextId = m_nextId;
	std::vector<CutPointPlan> points;
	std::map<std::uint64_t, std::size_t> pointIndices;
	std::map<TriSoupId, std::size_t> pointPositionById;

	// Plan cut points against the original topology. A shared edge may join two
	// adjacent segments, but only at the same canonical position.
	auto planPoint = [&]( TriSoupId first, TriSoupId second, double t, std::size_t& index ){
		if ( second < first ) {
			std::swap( first, second );
			t = 1.0 - t;
		}
		if ( !( t > 1e-6 && t < 1.0 - 1e-6 ) ) {
			return false;
		}

		const std::uint64_t key = TriSoup_edgeKey( first, second );
		const auto found = pointIndices.find( key );
		if ( found != pointIndices.end() ) {
			CutPointPlan& point = points[found->second];
			if ( std::fabs( point.m_t - t ) > 1e-9 || ++point.m_uses > 2 ) {
				return false;
			}
			index = found->second;
			return true;
		}

		CutPointPlan point;
		point.m_first = first;
		point.m_second = second;
		point.m_t = t;
		point.m_id = nextId++;
		point.m_position = TriSoup_edgePointPosition( vertexPosition( first ), vertexPosition( second ), t );
		point.m_uses = 1;
		index = points.size();
		pointIndices.emplace( key, index );
		pointPositionById.emplace( point.m_id, index );
		points.push_back( point );
		return true;
	};

	std::vector<SegmentPlan> segmentPlans;
	segmentPlans.reserve( segments.size() );
	std::set<TriSoupId> segmentFaces;
	for ( const TriSoupCutSegment& segment : segments )
	{
		if ( !segment.m_first.isExistingVertex()
		  && !segment.m_second.isExistingVertex()
		  && segment.m_first.m_edge == segment.m_second.m_edge ) {
			return 0;
		}
		if ( !segmentFaces.insert( segment.m_face ).second ) {
			return 0;
		}

		const auto faceFound = m_faceIndices.find( segment.m_face );
		if ( faceFound == m_faceIndices.end() ) {
			return 0;
		}
		const TriSoupFace& face = m_faces[faceFound->second];
		const auto& loop = face.m_vertices;
		// Five-or-more-corner loops are accepted as cut sources because shared-edge
		// T-junction repair and Clipper trimming can leave convex n-gons; cut
		// children are validated as convex polygons below.
		if ( loop.size() < 3 || TriSoup_hasRepeatedVertices( loop ) ) {
			return 0;
		}
		for ( const TriSoupId id : loop )
		{
			if ( m_vertexIndices.find( id ) == m_vertexIndices.end() ) {
				return 0;
			}
		}

		auto findEdgeCorner = [&]( std::uint64_t key, std::size_t& corner ){
			bool found = false;
			for ( std::size_t i = 0; i != loop.size(); ++i )
			{
				if ( TriSoup_edgeKey( loop[i], loop[( i + 1 ) % loop.size()] ) == key ) {
					if ( found ) {
						return false;
					}
					found = true;
					corner = i;
				}
			}
			return found;
		};
		auto findVertexCorner = [&]( TriSoupId vertex, std::size_t& corner ){
			bool found = false;
			for ( std::size_t i = 0; i != loop.size(); ++i )
			{
				if ( loop[i] == vertex ) {
					if ( found ) {
						return false;
					}
					found = true;
					corner = i;
				}
			}
			return found;
		};
		auto planEndpoint = [&]( const TriSoupCutEndpoint& endpoint, std::size_t& corner, std::size_t& pointIndex, TriSoupId& vertex, bool& existing ){
			existing = endpoint.isExistingVertex();
			if ( existing ) {
				vertex = endpoint.m_existingVertex;
				return m_vertexIndices.find( vertex ) != m_vertexIndices.end()
				    && findVertexCorner( vertex, corner );
			}
			if ( !findEdgeCorner( endpoint.m_edge, corner ) ) {
				return false;
			}
			// Endpoint parameters use the canonical edge direction (lowest
			// vertex ID first), while planPoint expects a parameter measured
			// along the face loop. Reverse it when the loop runs backwards.
			double t = endpoint.m_t;
			if ( loop[( corner + 1 ) % loop.size()] < loop[corner] ) {
				t = 1.0 - t;
			}
			if ( !planPoint( loop[corner], loop[( corner + 1 ) % loop.size()], t, pointIndex ) ) {
				return false;
			}
			vertex = points[pointIndex].m_id;
			return true;
		};

		SegmentPlan plan;
		plan.m_source = segment.m_face;
		if ( !planEndpoint( segment.m_first, plan.m_firstCorner, plan.m_firstPoint, plan.m_firstVertex, plan.m_firstExisting )
		  || !planEndpoint( segment.m_second, plan.m_secondCorner, plan.m_secondPoint, plan.m_secondVertex, plan.m_secondExisting )
		  || plan.m_firstCorner == plan.m_secondCorner ) {
			return 0;
		}

		// A new edge point and an existing endpoint on that same edge would make
		// a zero-length segment, not a face cut.
		auto existingOnNewEdge = [&]( bool newEndpointIsExisting, std::size_t newCorner, bool otherExisting, TriSoupId otherVertex ){
			return !newEndpointIsExisting && otherExisting
			    && ( loop[newCorner] == otherVertex || loop[( newCorner + 1 ) % loop.size()] == otherVertex );
		};
		if ( existingOnNewEdge( plan.m_secondExisting, plan.m_secondCorner, plan.m_firstExisting, plan.m_firstVertex )
		  || existingOnNewEdge( plan.m_firstExisting, plan.m_firstCorner, plan.m_secondExisting, plan.m_secondVertex ) ) {
			return 0;
		}
		segmentPlans.push_back( plan );
	}

	// Point IDs are allocated before new face IDs, keeping planning and apply
	// deterministic without touching m_nextId until validation succeeds.
	for ( SegmentPlan& plan : segmentPlans )
	{
		plan.m_newFace = nextId++;
		plan.m_cutEdge = TriSoup_edgeKey( plan.m_firstVertex, plan.m_secondVertex );
	}

	auto plannedPosition = [&]( TriSoupId id ) -> const Vector3& {
		const auto found = pointPositionById.find( id );
		return found != pointPositionById.end() ? points[found->second].m_position : vertexPosition( id );
	};

	std::map<TriSoupId, std::size_t> segmentByFace;
	for ( std::size_t i = 0; i != segmentPlans.size(); ++i )
	{
		segmentByFace.emplace( segmentPlans[i].m_source, i );
	}

	// Index cut points by their source edge so that every face sharing that
	// edge receives the new vertex. Leaving the neighbouring face unsplit would
	// keep the original edge alive as a T-junction and the cut would look as if
	// the shared edge had not been cut.
	std::map<std::uint64_t, std::vector<std::size_t>> cutPointsByEdge;
	for ( std::size_t i = 0; i != points.size(); ++i )
	{
		cutPointsByEdge[TriSoup_edgeKey( points[i].m_first, points[i].m_second )].push_back( i );
	}
	for ( auto& entry : cutPointsByEdge )
	{
		std::sort( entry.second.begin(), entry.second.end(), [&]( std::size_t first, std::size_t second ){
			return points[first].m_t < points[second].m_t;
		} );
	}

	// Builds the augmented loop and, when the face has UVs or explicit normals,
	// parallel arrays: existing corners keep their attributes and inserted edge
	// points interpolate along this face's own directed edge corners.
	auto augmentLoop = [&]( const TriSoupFace& face, std::vector<TriSoupId>& augmented,
	                        std::vector<Vector2>& augmentedUVs, std::vector<Vector3>& augmentedNormals ){
		const std::vector<TriSoupId>& loop = face.m_vertices;
		const bool hadUVs = face.hasUVs();
		const bool hadNormals = face.hasNormals();
		augmented.clear();
		augmentedUVs.clear();
		augmentedNormals.clear();
		augmented.reserve( loop.size() + points.size() );
		if ( hadUVs ) {
			augmentedUVs.reserve( loop.size() + points.size() );
		}
		if ( hadNormals ) {
			augmentedNormals.reserve( loop.size() + points.size() );
		}
		for ( std::size_t corner = 0; corner != loop.size(); ++corner )
		{
			const std::size_t nextCorner = ( corner + 1 ) % loop.size();
			const TriSoupId first = loop[corner];
			const TriSoupId second = loop[nextCorner];
			const Vector2 firstUV = hadUVs ? face.m_uvs[corner] : Vector2( 0, 0 );
			const Vector2 secondUV = hadUVs ? face.m_uvs[nextCorner] : Vector2( 0, 0 );
			const Vector3 firstNormal = hadNormals ? face.m_normals[corner] : Vector3( 0, 0, 0 );
			const Vector3 secondNormal = hadNormals ? face.m_normals[nextCorner] : Vector3( 0, 0, 0 );
			augmented.push_back( first );
			if ( hadUVs ) {
				augmentedUVs.push_back( firstUV );
			}
			if ( hadNormals ) {
				augmentedNormals.push_back( firstNormal );
			}

			const auto found = cutPointsByEdge.find( TriSoup_edgeKey( first, second ) );
			if ( found == cutPointsByEdge.end() ) {
				continue;
			}

			const std::vector<std::size_t>& edgePoints = found->second;
			// Point parameters are measured from the canonical lowest ID.
			if ( points[edgePoints.front()].m_first == first ) {
				for ( const std::size_t index : edgePoints )
				{
					augmented.push_back( points[index].m_id );
					if ( hadUVs ) {
						augmentedUVs.push_back( TriSoup_lerpUV( firstUV, secondUV, points[index].m_t ) );
					}
					if ( hadNormals ) {
						augmentedNormals.push_back( TriSoup_lerpNormal( firstNormal, secondNormal, points[index].m_t ) );
					}
				}
			}
			else
			{
				for ( auto it = edgePoints.rbegin(); it != edgePoints.rend(); ++it )
				{
					augmented.push_back( points[*it].m_id );
					if ( hadUVs ) {
						augmentedUVs.push_back( TriSoup_lerpUV( firstUV, secondUV, 1.0 - points[*it].m_t ) );
					}
					if ( hadNormals ) {
						augmentedNormals.push_back( TriSoup_lerpNormal( firstNormal, secondNormal, 1.0 - points[*it].m_t ) );
					}
				}
			}
		}
	};

	std::vector<PlannedFace> planned;
	planned.reserve( m_faces.size() + segmentPlans.size() );
	std::map<TriSoupId, bool> changedFaceReversed;
	for ( const TriSoupFace& face : m_faces )
	{
		std::vector<TriSoupId> augmented;
		std::vector<Vector2> augmentedUVs;
		std::vector<Vector3> augmentedNormals;
		augmentLoop( face, augmented, augmentedUVs, augmentedNormals );
		const bool hadUVs = face.hasUVs();
		const bool hadNormals = face.hasNormals();

		const auto segmentFound = segmentByFace.find( face.m_id );
		if ( segmentFound == segmentByFace.end() ) {
			if ( augmented.size() == face.m_vertices.size() ) {
				planned.push_back( PlannedFace{ face, false } );
				continue;
			}

			// A neighbour sharing a cut edge gets the new collinear vertex
			// inserted. The face stays convex, so the fan tessellator still
			// covers it, and the shared edge disappears from the edge list.
			if ( augmented.size() < 3 || TriSoup_hasRepeatedVertices( augmented ) ) {
				return 0;
			}

			// Rotate the loop so the fan apex is not part of a collinear run
			// containing an inserted point; a degenerate fan triangle would
			// otherwise re-add the original edge to the derived edge list. The
			// UV array rotates with the loop.
			if ( !TriSoup_rotateToFanApex( augmented, augmentedUVs, augmentedNormals, plannedPosition ) ) {
				return 0;
			}

			// Inserting a collinear point cannot change the face's turning, and a
			// numerical collinearity test here would be scale-sensitive, so only
			// the area and winding are validated.
			const Vector3 normal = TriSoup_loopNormal( augmented, plannedPosition );
			if ( vector3_length_squared( normal ) < 1e-12 ) {
				return 0;
			}

			const Vector3 referenceNormal = renderedFaceNormal( face.m_id );
			const auto trianglesFound = m_faceTriangles.find( face.m_id );
			const bool fallback = trianglesFound != m_faceTriangles.end() && !trianglesFound->second.empty()
			                   && m_triangles[trianglesFound->second.front()].m_reversed;
			changedFaceReversed.emplace( face.m_id, TriSoup_reversedForRenderedNormal( normal, referenceNormal, fallback ) );
			TriSoupFace rewritten( face.m_id, std::move( augmented ), face.m_diagonal );
			TriSoup_copyUVGenerator( rewritten, face );
			if ( hadUVs ) {
				rewritten.m_uvs = std::move( augmentedUVs );
			}
			if ( hadNormals ) {
				rewritten.m_normals = std::move( augmentedNormals );
			}
			planned.push_back( PlannedFace{ std::move( rewritten ), true } );
			continue;
		}

		const SegmentPlan& plan = segmentPlans[segmentFound->second];
		const TriSoupId firstPoint = plan.m_firstVertex;
		const TriSoupId secondPoint = plan.m_secondVertex;

		const std::size_t firstIndex = std::find( augmented.begin(), augmented.end(), firstPoint ) - augmented.begin();
		const std::size_t secondIndex = std::find( augmented.begin(), augmented.end(), secondPoint ) - augmented.begin();
		auto childLoop = [&]( std::size_t begin, std::size_t end, std::vector<Vector2>& childUVs, std::vector<Vector3>& childNormals ){
			std::vector<TriSoupId> child;
			std::size_t index = begin;
			while ( true )
			{
				child.push_back( augmented[index] );
				if ( hadUVs ) {
					childUVs.push_back( augmentedUVs[index] );
				}
				if ( hadNormals ) {
					childNormals.push_back( augmentedNormals[index] );
				}
				if ( index == end ) {
					break;
				}
				index = ( index + 1 ) % augmented.size();
			}
			return child;
		};

		std::vector<Vector2> childUVs[2];
		std::vector<Vector3> childNormals[2];
		std::vector<TriSoupId> children[2] = {
			childLoop( firstIndex, secondIndex, childUVs[0], childNormals[0] ),
			childLoop( secondIndex, firstIndex, childUVs[1], childNormals[1] ),
		};

		const Vector3 referenceNormal = renderedFaceNormal( face.m_id );
		const auto trianglesFound = m_faceTriangles.find( face.m_id );
		const bool fallback = trianglesFound != m_faceTriangles.end() && !trianglesFound->second.empty()
		                   && m_triangles[trianglesFound->second.front()].m_reversed;
		bool reversed[2];
		for ( std::size_t child = 0; child != 2; ++child )
		{
			auto& loop = children[child];
			if ( loop.size() < 3 || TriSoup_hasRepeatedVertices( loop ) ) {
				return 0;
			}
			// Children may be pentagons or larger convex polygons, either
			// genuinely (cutting a quad across adjacent edges) or because a
			// collinear T-junction vertex was inserted into an edge. The fan
			// tessellator handles any convex polygon as long as the apex is not
			// next to a collinear vertex.
			if ( loop.size() < 3 ) {
				return 0;
			}
			if ( !TriSoup_rotateToFanApex( loop, childUVs[child], childNormals[child], plannedPosition ) ) {
				return 0;
			}

			const Vector3 normal = TriSoup_loopNormal( loop, plannedPosition );
			if ( vector3_length_squared( normal ) < 1e-12 ) {
				return 0;
			}
			Vector3 turningNormal = normal;
			vector3_normalise( turningNormal );
			if ( !TriSoup_hasConsistentTurning( loop, plannedPosition, turningNormal ) ) {
				return 0;
			}
			reversed[child] = TriSoup_reversedForRenderedNormal( normal, referenceNormal, fallback );
		}

		changedFaceReversed.emplace( face.m_id, reversed[0] );
		changedFaceReversed.emplace( plan.m_newFace, reversed[1] );
		TriSoupFace firstChild( face.m_id, std::move( children[0] ), 0 );
		TriSoupFace secondChild( plan.m_newFace, std::move( children[1] ), 0 );
		for ( TriSoupFace* childFace : { &firstChild, &secondChild } )
		{
			TriSoup_copyUVGenerator( *childFace, face );
		}
		if ( hadUVs ) {
			firstChild.m_uvs = std::move( childUVs[0] );
			secondChild.m_uvs = std::move( childUVs[1] );
		}
		if ( hadNormals ) {
			firstChild.m_normals = std::move( childNormals[0] );
			secondChild.m_normals = std::move( childNormals[1] );
		}
		planned.push_back( PlannedFace{ std::move( firstChild ), true } );
		planned.push_back( PlannedFace{ std::move( secondChild ), true } );
	}

	// Reject coincident result faces instead of silently choosing one.
	std::map<std::vector<TriSoupId>, bool> faceKeys;
	for ( const PlannedFace& face : planned )
	{
		const auto key = TriSoup_canonicalLoop( face.m_face.m_vertices );
		const auto inserted = faceKeys.emplace( key, face.m_affected );
		if ( !inserted.second && ( face.m_affected || inserted.first->second ) ) {
			return 0;
		}
	}

	const auto oldEdgeCounts = TriSoup_polygonEdgeCounts( m_faces, []( const TriSoupFace& face ) -> const std::vector<TriSoupId>& {
		return face.m_vertices;
	} );
	const auto newEdgeCounts = TriSoup_polygonEdgeCounts( planned, []( const PlannedFace& face ) -> const std::vector<TriSoupId>& {
		return face.m_face.m_vertices;
	} );
	for ( const auto& entry : newEdgeCounts )
	{
		if ( entry.second > 2 ) {
			const auto old = oldEdgeCounts.find( entry.first );
			if ( old == oldEdgeCounts.end() || entry.second > old->second ) {
				return 0;
			}
		}
	}

	// Dry runs stop here: the whole plan is known to be valid, nothing has
	// been modified yet.
	if ( dryRun ) {
		return segmentPlans.size();
	}

	// Apply only after the whole command has validated. createEdgePoint allocates
	// the same IDs in the same order as the plan.
	std::map<std::uint64_t, TriSoupId> allocatedPoints;
	for ( const CutPointPlan& point : points )
	{
		const TriSoupId allocated = createEdgePoint( point.m_first, point.m_second, point.m_t, allocatedPoints );
		ASSERT_MESSAGE( allocated == point.m_id, "TriSoup::splitFaces: cut point allocation diverged from plan" );
	}
	m_nextId = nextId;

	std::vector<TriSoupFace> faces;
	faces.reserve( planned.size() );
	for ( auto& face : planned )
	{
		faces.push_back( std::move( face.m_face ) );
	}
	m_faces = std::move( faces );

	rebuildVertexLookup();
	tessellatePreservingWinding( oldReversedByFace, changedFaceReversed );
	rebuildEdges();
	UpdateCachedData();
	SceneChangeNotify();

	for ( const SegmentPlan& plan : segmentPlans )
	{
		createdFaces.emplace( plan.m_source, std::vector<TriSoupId>{ plan.m_source, plan.m_newFace } );
		createdEdges.insert( plan.m_cutEdge );
	}
	return segmentPlans.size();
}

void TriSoup::planeIntersectionSegments( const Plane3& plane, std::vector<std::pair<Vector3, Vector3>>& segments ) const {
	segments.clear();
	if ( !plane3_valid( plane ) ) {
		return;
	}
	auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
		return m_vertices[m_vertexIndices.at( id )].m_position;
	};
	for ( const TriSoupFace& face : m_faces )
	{
		bool verticesExist = face.m_vertices.size() >= 3;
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
		std::array<TriSoupCutEndpoint, 2> endpoints;
		std::array<Vector3, 2> points;
		bool hasFront = false;
		bool hasBack = false;
		if ( !TriSoup_planeFaceCrossings( face.m_vertices, vertexPosition, plane, endpoints, points, hasFront, hasBack ) ) {
			continue;
		}
		if ( hasFront && hasBack ) {
			segments.emplace_back( points[0], points[1] );
		}
	}
}

void TriSoup::planeTrimPreview( const Plane3& plane, std::vector<Vector3>& discardTriangles, std::vector<std::pair<Vector3, Vector3>>& discardOutline ) const {
	discardTriangles.clear();
	discardOutline.clear();
	if ( !plane3_valid( plane ) ) {
		return;
	}
	auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
		return m_vertices[m_vertexIndices.at( id )].m_position;
	};
	for ( const TriSoupFace& face : m_faces )
	{
		const auto& loop = face.m_vertices;
		if ( loop.size() < 3 ) {
			continue;
		}
		bool verticesExist = true;
		for ( const TriSoupId id : loop )
		{
			if ( m_vertexIndices.find( id ) == m_vertexIndices.end() ) {
				verticesExist = false;
				break;
			}
		}
		if ( !verticesExist ) {
			continue;
		}
		// Clip the face loop to the front half-space (the side the clip
		// discards). On-plane points count as inside so the preview covers the
		// whole removed region up to the cut line.
		std::vector<Vector3> clipped;
		clipped.reserve( loop.size() + 1 );
		for ( std::size_t i = 0; i != loop.size(); ++i )
		{
			const Vector3& current = vertexPosition( loop[i] );
			const Vector3& next = vertexPosition( loop[( i + 1 ) % loop.size()] );
			const double currentDistance = plane3_distance_to_point( plane, current );
			const double nextDistance = plane3_distance_to_point( plane, next );
			const bool currentInside = currentDistance >= 0.0;
			const bool nextInside = nextDistance >= 0.0;
			if ( currentInside ) {
				clipped.push_back( current );
			}
			if ( currentInside != nextInside ) {
				const double t = currentDistance / ( currentDistance - nextDistance );
				if ( t > 0.0 && t < 1.0 ) {
					clipped.push_back( TriSoup_edgePointPosition( current, next, t ) );
				}
			}
		}
		if ( clipped.size() < 3 ) {
			continue;
		}
		for ( std::size_t i = 1; i + 1 < clipped.size(); ++i )
		{
			discardTriangles.push_back( clipped[0] );
			discardTriangles.push_back( clipped[i] );
			discardTriangles.push_back( clipped[i + 1] );
		}
		for ( std::size_t i = 0; i != clipped.size(); ++i )
		{
			discardOutline.emplace_back( clipped[i], clipped[( i + 1 ) % clipped.size()] );
		}
	}
}

bool TriSoup::sliceByPlane( const Plane3& plane, bool split, TriSoupPlaneSliceResult& result ){
	result = TriSoupPlaneSliceResult();
	if ( !plane3_valid( plane ) ) {
		return false;
	}

	auto vertexPosition = [this]( TriSoupId id ) -> const Vector3& {
		return m_vertices[m_vertexIndices.at( id )].m_position;
	};

	// Plan every face against the plane before changing anything. Mixed faces
	// become cut segments for the atomic splitter; in clip mode faces lying
	// wholly on the discarded front side are removed outright. Back/on and
	// coplanar faces stay untouched in both modes.
	std::vector<TriSoupCutSegment> segments;
	std::set<TriSoupId> removedFaces;
	segments.reserve( m_faces.size() );
	for ( const TriSoupFace& face : m_faces )
	{
		bool verticesExist = face.m_vertices.size() >= 3 && !TriSoup_hasRepeatedVertices( face.m_vertices );
		for ( const TriSoupId id : face.m_vertices )
		{
			if ( m_vertexIndices.find( id ) == m_vertexIndices.end() ) {
				verticesExist = false;
				break;
			}
		}
		if ( !verticesExist ) {
			return false;
		}

		std::array<TriSoupCutEndpoint, 2> endpoints;
		std::array<Vector3, 2> points;
		bool hasFront = false;
		bool hasBack = false;
		if ( !TriSoup_planeFaceCrossings( face.m_vertices, vertexPosition, plane, endpoints, points, hasFront, hasBack ) ) {
			return false;
		}
		if ( hasFront && hasBack ) {
			segments.emplace_back( face.m_id, endpoints[0], endpoints[1] );
		}
		else if ( !split && hasFront && !hasBack ) {
			removedFaces.insert( face.m_id );
		}
	}

	if ( segments.empty() && removedFaces.empty() ) {
		return true;
	}

	// Validate the whole split before touching the undo system so a refused
	// slice leaves neither geometry nor an empty undo step behind.
	if ( !segments.empty() )
	{
		TriSoupCreatedFaces dryCreated;
		TriSoupCreatedEdges dryEdges;
		if ( splitFaces( segments, dryCreated, dryEdges, true ) == 0 ) {
			return false;
		}
	}

	undoSave();

	std::set<TriSoupId> removed = removedFaces;
	TriSoupCreatedFaces createdFaces;
	if ( !segments.empty() )
	{
		TriSoupCreatedEdges createdEdges;
		if ( splitFaces( segments, createdFaces, createdEdges ) == 0 ) {
			return false;
		}
		result.m_cutFaces = createdFaces.size();
		result.m_createdFaces = createdFaces;

		if ( !split )
		{
			// A cut face has one child per side. The front child (discarded by
			// clip) is the one holding a vertex strictly in front of the plane;
			// on-plane vertices may sit within the epsilon on either side, so
			// signed distances are not summed.
			auto childIsFront = [&]( TriSoupId child ) -> bool {
				const auto found = m_faceIndices.find( child );
				if ( found == m_faceIndices.end() ) {
					return false;
				}
				for ( const TriSoupId id : m_faces[found->second].m_vertices )
				{
					if ( plane3_distance_to_point( plane, vertexPosition( id ) ) > TriSoup_planeEpsilon ) {
						return true;
					}
				}
				return false;
			};
			for ( const auto& entry : createdFaces )
			{
				for ( const TriSoupId child : entry.second )
				{
					if ( childIsFront( child ) ) {
						removed.insert( child );
					}
				}
			}
		}
	}

	if ( !split && !removed.empty() )
	{
		result.m_removedFaces = removed;
		result.m_removedFaceCount = removed.size();
		deleteFaces( removed );

		// Clip may leave vertices only the discarded front faces referenced.
		// Prune them so they cannot linger as selectable points or inflate the
		// primitive's bounds.
		std::set<TriSoupId> referenced;
		for ( const TriSoupFace& face : m_faces )
		{
			referenced.insert( face.m_vertices.begin(), face.m_vertices.end() );
		}
		if ( referenced.size() < m_vertices.size() )
		{
			const TriSoupWindingOverrides oldReversedByFace = captureWindingOverrides();
			std::vector<TriSoupVertex> vertices;
			vertices.reserve( referenced.size() );
			for ( TriSoupVertex& vertex : m_vertices )
			{
				if ( referenced.find( vertex.m_id ) != referenced.end() ) {
					vertices.push_back( std::move( vertex ) );
				}
			}
			result.m_removedVertexCount = m_vertices.size() - vertices.size();
			m_vertices = std::move( vertices );
			rebuildVertexLookup();
			tessellatePreservingWinding( oldReversedByFace, std::map<TriSoupId, bool>() );
			rebuildEdges();
			UpdateCachedData();
			SceneChangeNotify();
		}
	}

	return true;
}

void TriSoup::UpdateCachedData(){
	for ( auto *observer : m_observers )
	{
		observer->geometryChanged();
	}

	m_renderVertices.clear();
	m_renderTexturedVertices.clear();
	m_renderFlatVertices.clear();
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

	const Vector2 zeroUV( 0, 0 );
	auto appendTriangle = [&]( TriSoupId i0, TriSoupId i1, TriSoupId i2,
	                           const Vector2& uv0, const Vector2& uv1, const Vector2& uv2,
	                           bool textured,
	                           const Vector3* cornerNormal0, const Vector3* cornerNormal1, const Vector3* cornerNormal2 ) -> bool {
		if ( m_vertexIndices.find( i0 ) == m_vertexIndices.end()
		  || m_vertexIndices.find( i1 ) == m_vertexIndices.end()
		  || m_vertexIndices.find( i2 ) == m_vertexIndices.end() ) {
			return false;
		}
		const Vector3& p0 = vertexTransformed( i0 );
		const Vector3& p1 = vertexTransformed( i1 );
		const Vector3& p2 = vertexTransformed( i2 );

		// Radiant uses clockwise OpenGL front faces, hence the reversed cross.
		Vector3 flatNormal = vector3_cross( vector3_subtracted( p2, p0 ), vector3_subtracted( p1, p0 ) );
		if ( vector3_length_squared( flatNormal ) > 1e-12 ) {
			vector3_normalise( flatNormal );
		}
		else
		{
			flatNormal = Vector3( 0, 0, 0 );
		}
		auto resolvedNormal = [&flatNormal]( const Vector3* explicitNormal ) -> Vector3 {
			if ( explicitNormal != nullptr && vector3_length_squared( *explicitNormal ) > 1e-18 ) {
				Vector3 unit = *explicitNormal;
				vector3_normalise( unit );
				return unit;
			}
			return flatNormal;
		};
		const Vector3 n0 = resolvedNormal( cornerNormal0 );
		const Vector3 n1 = resolvedNormal( cornerNormal1 );
		const Vector3 n2 = resolvedNormal( cornerNormal2 );

		TriSoupRenderVertices& target = textured ? m_renderTexturedVertices : m_renderFlatVertices;
		for ( TriSoupRenderVertices* list : { &m_renderVertices, &target } )
		{
			list->emplace_back( p0, n0, uv0 );
			list->emplace_back( p1, n1, uv1 );
			list->emplace_back( p2, n2, uv2 );
		}
		return true;
	};

	m_renderVertices.reserve( m_indicesTransformed.size() );
	m_renderTexturedVertices.reserve( m_indicesTransformed.size() );
	m_renderFlatVertices.reserve( m_indicesTransformed.size() );
	for ( const TriSoupFace& face : m_faces )
	{
		const auto trianglesFound = m_faceTriangles.find( face.m_id );
		if ( trianglesFound == m_faceTriangles.end() ) {
			continue;
		}
		const bool textured = face.hasUVs();
		const bool hasExplicitNormals = face.hasNormals();
		auto cornerUV = [&]( TriSoupId id ) -> Vector2 {
			if ( !textured ) {
				return zeroUV;
			}
			const auto found = std::find( face.m_vertices.begin(), face.m_vertices.end(), id );
			if ( found == face.m_vertices.end() ) {
				return zeroUV;
			}
			return face.m_uvs[static_cast<std::size_t>( found - face.m_vertices.begin() )];
		};
		auto cornerNormal = [&]( TriSoupId id ) -> const Vector3* {
			if ( !hasExplicitNormals ) {
				return nullptr;
			}
			const auto found = std::find( face.m_vertices.begin(), face.m_vertices.end(), id );
			if ( found == face.m_vertices.end() ) {
				return nullptr;
			}
			return &face.m_normals[static_cast<std::size_t>( found - face.m_vertices.begin() )];
		};
		for ( const std::size_t triangleIndex : trianglesFound->second )
		{
			if ( triangleIndex >= m_trianglesTransformed.size() ) {
				m_renderVertices.clear();
				m_renderTexturedVertices.clear();
				m_renderFlatVertices.clear();
				m_selectionIndices.clear();
				m_render_polygonWireframe.clear();
				m_aabb_local = AABB();
				return;
			}
			const TriSoupTriangle& triangle = m_trianglesTransformed[triangleIndex];
			const TriSoupId i0 = triangle.m_vertices[0];
			const TriSoupId i1 = triangle.m_vertices[triangle.m_reversed ? 2 : 1];
			const TriSoupId i2 = triangle.m_vertices[triangle.m_reversed ? 1 : 2];
			if ( !appendTriangle( i0, i1, i2, cornerUV( i0 ), cornerUV( i1 ), cornerUV( i2 ), textured,
			                      cornerNormal( i0 ), cornerNormal( i1 ), cornerNormal( i2 ) ) ) {
				m_renderVertices.clear();
				m_renderTexturedVertices.clear();
				m_renderFlatVertices.clear();
				m_selectionIndices.clear();
				m_render_polygonWireframe.clear();
				m_aabb_local = AABB();
				return;
			}
		}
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

// ---------------------------------------------------------------------------
// trisoupDef map serialization (spec: docs/extended-map-specs/trisoupDef.md)
// ---------------------------------------------------------------------------

namespace
{
// Resolves a trisoupDef header shader token to a full editor shader name.
// Legacy tokens are texture names relative to the textures/ prefix, but
// shaders may also live anywhere in the game directory (e.g. model shaders
// such as models/mapmodels/container-crate/skin, defined by a .shader file
// or a loose texture). The token is used verbatim when it already carries
// the prefix, when a shader definition exists for it, or when a loose
// texture file exists at that game path; otherwise the prefix is prepended.
// Mirrors makebsp's ShaderExists-based resolution in q3map/trisoup.c.
bool TriSoup_shaderDefinitionExists( const std::string& name ){
	struct Visitor
	{
		using func = void(const char*);
		bool m_found = false;
		const std::string& m_name;
		explicit Visitor( const std::string& name ) : m_name( name ){
		}
		void operator()( const char* candidate ) const {
			if ( shader_equal( candidate, m_name.c_str() ) ) {
				const_cast<Visitor*>( this )->m_found = true;
			}
		}
	};
	Visitor visitor( name );
	GlobalShaderSystem().foreachShaderName( makeCallback( visitor ) );
	return visitor.m_found;
}

bool TriSoup_textureFileExists( const std::string& name ){
	static const char* const extensions[] = { ".tga", ".jpg", ".jpeg", ".png", ".pcx", ".bmp", ".dds" };
	for ( const char* extension : extensions )
	{
		if ( !string_empty( GlobalFileSystem().findFile( ( name + extension ).c_str() ) ) ) {
			return true;
		}
	}
	return false;
}

std::string TriSoup_resolveShaderToken( const std::string& token ){
	if ( token == "NULL" ) {
		return texdef_name_default();
	}
	if ( shader_is_texture( token.c_str() ) ) {
		return token;
	}
	if ( TriSoup_shaderDefinitionExists( token ) || TriSoup_textureFileExists( token ) ) {
		return token;
	}
	std::string fullShader = GlobalTexturePrefix_get();
	fullShader += token;
	return fullShader;
}

struct TriSoupImportFace
{
	std::vector<TriSoupId> m_vertices;
	std::vector<Vector2> m_uvs;
	std::vector<Vector3> m_normals;
	std::uint8_t m_diagonal = 0;
	TriSoupUVMode m_uvMode = TriSoupUVMode::Unset;
	std::uint8_t m_uvAxis = 0;
	float m_uvScaleU = 1.0f;
	float m_uvScaleV = 1.0f;
	std::vector<bool> m_reversed;
};

struct TriSoupImportExtensionEntry
{
	std::size_t m_line = 0;
	int m_faceIndex = 0;
	std::vector<std::string> m_tokens;
};

bool TriSoup_importParseSignedInt( const char* token, int& out ){
	if ( token == 0 || *token == '\0' ) {
		return false;
	}
	const char* p = token;
	if ( *p == '+' || *p == '-' ) {
		++p;
	}
	if ( *p == '\0' ) {
		return false;
	}
	for ( ; *p != '\0'; ++p )
	{
		if ( *p < '0' || *p > '9' ) {
			return false;
		}
	}
	errno = 0;
	char* end = 0;
	const long long value = std::strtoll( token, &end, 10 );
	if ( end == token || *end != '\0' || errno == ERANGE || value < INT_MIN || value > INT_MAX ) {
		return false;
	}
	out = static_cast<int>( value );
	return true;
}

bool TriSoup_importParsePositiveIndex( const char* token, std::size_t limit, std::size_t& out ){
	if ( token == 0 || *token == '\0' ) {
		return false;
	}
	unsigned long long value = 0;
	for ( const char* p = token; *p != '\0'; ++p )
	{
		if ( *p < '0' || *p > '9' ) {
			return false;
		}
		const unsigned int digit = static_cast<unsigned int>( *p - '0' );
		if ( value > ( std::numeric_limits<unsigned long long>::max() - digit ) / 10 ) {
			return false;
		}
		value = value * 10 + digit;
	}
	if ( value == 0 || value > limit ) {
		return false;
	}
	out = static_cast<std::size_t>( value - 1 );
	return true;
}

bool TriSoup_importParseFloat( const char* token, float& out ){
	if ( token == 0 || *token == '\0' ) {
		return false;
	}
	for ( const char* p = token; *p != '\0'; ++p )
	{
		const char c = *p;
		const bool allowed = ( c >= '0' && c <= '9' ) || c == '+' || c == '-' || c == '.' || c == 'e' || c == 'E';
		if ( !allowed ) {
			return false;
		}
	}
	errno = 0;
	char* end = 0;
	const double value = std::strtod( token, &end );
	if ( end == token || *end != '\0' || errno == ERANGE || !std::isfinite( value ) ) {
		return false;
	}
	const float result = static_cast<float>( value );
	if ( !std::isfinite( result ) ) {
		return false;
	}
	out = result;
	return true;
}

std::string TriSoup_formatFloatToken( float value ){
	if ( value == 0.0f ) {
		return std::string( "0" );
	}
	char buffer[64];
	std::snprintf( buffer, sizeof( buffer ), "%.9g", static_cast<double>( value ) );
	return std::string( buffer );
}

void TriSoup_exportFloatToken( TokenWriter& writer, float value ){
	writer.writeToken( TriSoup_formatFloatToken( value ).c_str() );
}

const char* TriSoup_uvModeName( TriSoupUVMode mode ){
	switch ( mode )
	{
	case TriSoupUVMode::Unset:
		return "unset";
	case TriSoupUVMode::PlanarFace:
		return "planar_face";
	case TriSoupUVMode::PlanarAxis:
		return "planar_axis";
	case TriSoupUVMode::Atlas:
		return "atlas";
	case TriSoupUVMode::Custom:
		return "custom";
	}
	return "unset";
}

bool TriSoup_importParseUVMode( const char* value, TriSoupUVMode& mode ){
	if ( std::strcmp( value, "unset" ) == 0 ) {
		mode = TriSoupUVMode::Unset;
	}
	else if ( std::strcmp( value, "planar_face" ) == 0 ) {
		mode = TriSoupUVMode::PlanarFace;
	}
	else if ( std::strcmp( value, "planar_axis" ) == 0 ) {
		mode = TriSoupUVMode::PlanarAxis;
	}
	else if ( std::strcmp( value, "atlas" ) == 0 ) {
		mode = TriSoupUVMode::Atlas;
	}
	else if ( std::strcmp( value, "custom" ) == 0 ) {
		mode = TriSoupUVMode::Custom;
	}
	else
	{
		return false;
	}
	return true;
}

std::size_t TriSoup_faceTriangleCountForCorners( std::size_t corners ){
	if ( corners == 3 ) {
		return 1;
	}
	if ( corners == 4 ) {
		return 2;
	}
	if ( corners >= 5 ) {
		return corners - 2;
	}
	return 0;
}

void TriSoup_importWarnLine( std::size_t line, const std::string& message ){
	globalWarningStream() << line << ": trisoupDef: " << message << '\n';
}

void TriSoup_importApplyExtensionEntry( TriSoupImportFace& face, const TriSoupImportExtensionEntry& entry ){
	const std::size_t line = entry.m_line;
	for ( const std::string& token : entry.m_tokens )
	{
		const std::size_t equals = token.find( '=' );
		if ( equals == std::string::npos || equals == 0 ) {
			TriSoup_importWarnLine( line, "ignoring malformed trisoup-face token '" + token + "'" );
			continue;
		}
		const std::string key = token.substr( 0, equals );
		const std::string value = token.substr( equals + 1 );
		if ( key == "diagonal" ) {
			int diagonal = 0;
			if ( !TriSoup_importParseSignedInt( value.c_str(), diagonal ) || ( diagonal != 0 && diagonal != 1 ) ) {
				TriSoup_importWarnLine( line, "ignoring invalid diagonal value '" + value + "'" );
				continue;
			}
			face.m_diagonal = ( face.m_vertices.size() == 4 && diagonal == 1 ) ? 1 : 0;
		}
		else if ( key == "uv_mode" ) {
			TriSoupUVMode mode = TriSoupUVMode::Unset;
			if ( !TriSoup_importParseUVMode( value.c_str(), mode ) ) {
				TriSoup_importWarnLine( line, "unknown uv_mode '" + value + "', using unset" );
				face.m_uvMode = TriSoupUVMode::Unset;
				continue;
			}
			face.m_uvMode = mode;
		}
		else if ( key == "uv_axis" ) {
			int axis = 0;
			if ( !TriSoup_importParseSignedInt( value.c_str(), axis ) || axis < 0 || axis > 2 ) {
				TriSoup_importWarnLine( line, "invalid uv_axis '" + value + "', using 0" );
				face.m_uvAxis = 0;
				continue;
			}
			face.m_uvAxis = static_cast<std::uint8_t>( axis );
		}
		else if ( key == "uv_scale" ) {
			const std::size_t comma = value.find( ',' );
			if ( comma == std::string::npos || value.find( ',', comma + 1 ) != std::string::npos || comma == 0 || comma + 1 >= value.size() ) {
				TriSoup_importWarnLine( line, "ignoring malformed uv_scale '" + value + "'" );
				continue;
			}
			const std::string first = value.substr( 0, comma );
			const std::string second = value.substr( comma + 1 );
			float scaleU = 1.0f;
			float scaleV = 1.0f;
			if ( !TriSoup_importParseFloat( first.c_str(), scaleU ) || !TriSoup_importParseFloat( second.c_str(), scaleV ) ) {
				TriSoup_importWarnLine( line, "ignoring malformed uv_scale '" + value + "'" );
				continue;
			}
			if ( !( scaleU > 0.0f ) || !( scaleV > 0.0f ) ) {
				TriSoup_importWarnLine( line, "non-positive uv_scale '" + value + "', using 1,1" );
				scaleU = 1.0f;
				scaleV = 1.0f;
			}
			face.m_uvScaleU = scaleU;
			face.m_uvScaleV = scaleV;
		}
		else if ( key == "reversed" ) {
			std::vector<bool> bits;
			bool valid = true;
			std::size_t start = 0;
			while ( start <= value.size() )
			{
				const std::size_t comma = value.find( ',', start );
				const std::string part = comma == std::string::npos ? value.substr( start ) : value.substr( start, comma - start );
				if ( part == "0" ) {
					bits.push_back( false );
				}
				else if ( part == "1" ) {
					bits.push_back( true );
				}
				else
				{
					valid = false;
					break;
				}
				if ( comma == std::string::npos ) {
					break;
				}
				start = comma + 1;
				if ( start == value.size() ) {
					valid = false; // trailing comma
					break;
				}
			}
			const std::size_t expected = TriSoup_faceTriangleCountForCorners( face.m_vertices.size() );
			if ( !valid || bits.size() != expected ) {
				TriSoup_importWarnLine( line, "ignoring malformed reversed mask '" + value + "'" );
				continue;
			}
			face.m_reversed = std::move( bits );
		}
		else
		{
			// Unknown keys are ignored for forward compatibility.
		}
	}
	if ( face.m_uvMode != TriSoupUVMode::PlanarAxis ) {
		face.m_uvAxis = 0;
	}
}
}

bool TriSoup::importTokens( Tokeniser& tokeniser ){
	tokeniser.nextLine();
	RETURN_FALSE_IF_FAIL( Tokeniser_parseToken( tokeniser, "{" ) );

	// Header: shader, contents, surfaceFlags, collisionType on one line.
	tokeniser.nextLine();
	const char* shaderTokenRaw = tokeniser.getToken();
	if ( shaderTokenRaw == 0 ) {
		Tokeniser_unexpectedError( tokeniser, shaderTokenRaw, "#trisoup-shader" );
		return false;
	}
	const std::string shaderToken( shaderTokenRaw );
	const std::size_t headerLine = tokeniser.getLine();
	int headerInts[3] = { 0, 0, 4 };
	for ( std::size_t i = 0; i != 3; ++i )
	{
		const char* token = tokeniser.getToken();
		if ( token == 0 || tokeniser.getLine() != headerLine ) {
			Tokeniser_unexpectedError( tokeniser, token, "#trisoup-header-integer" );
			return false;
		}
		if ( !TriSoup_importParseSignedInt( token, headerInts[i] ) ) {
			Tokeniser_unexpectedError( tokeniser, token, "#integer" );
			return false;
		}
	}
	if ( Tokeniser_inlineTokenAvailable( tokeniser ) ) {
		globalErrorStream() << headerLine << ": trisoupDef: extra token on header line\n";
		return false;
	}

	int collisionType = headerInts[2];
	if ( collisionType < 0 || collisionType > 6 ) {
		globalWarningStream() << headerLine << ": trisoupDef: collision type " << collisionType
		                      << " out of range, using Extrude (4)\n";
		collisionType = 4;
	}

	std::vector<Vector3> positions;
	std::vector<Vector2> texcoords;
	std::vector<Vector3> normals;
	std::vector<TriSoupImportFace> faces;
	std::vector<TriSoupImportExtensionEntry> extensions;
	bool sawO = false;
	bool sawVersion = false;
	bool readError = false;

	auto tokenOnLine = [&]( const std::size_t line, const char* expected ) -> const char* {
		if ( !Tokeniser_inlineTokenAvailable( tokeniser ) ) {
			Tokeniser_unexpectedError( tokeniser, 0, expected );
			return 0;
		}
		const char* token = tokeniser.getToken();
		if ( token == 0 ) {
			Tokeniser_unexpectedError( tokeniser, token, expected );
			return 0;
		}
		return token;
	};

	for (;; )
	{
		tokeniser.nextLine();
		const char* statementRaw = tokeniser.getToken();
		if ( statementRaw == 0 ) {
			Tokeniser_unexpectedError( tokeniser, statementRaw, "#trisoupDef-statement" );
			readError = true;
			break;
		}
		const std::size_t line = tokeniser.getLine();
		const std::string statement( statementRaw );

		if ( statement == "}" ) {
			tokeniser.nextLine();
			if ( !Tokeniser_parseToken( tokeniser, "}" ) ) {
				readError = true;
			}
			break;
		}
		if ( statement[0] == '#' ) {
			Tokeniser_skipToNextLine( tokeniser );
			continue;
		}
		if ( statement == "trisoupDef" ) {
			if ( sawVersion ) {
				globalErrorStream() << line << ": trisoupDef: duplicate version line\n";
				readError = true;
				break;
			}
			sawVersion = true;
			const char* versionToken = tokenOnLine( line, "#trisoupDef-version" );
			if ( versionToken == 0 ) {
				readError = true;
				break;
			}
			int version = 0;
			if ( !TriSoup_importParseSignedInt( versionToken, version ) ) {
				Tokeniser_unexpectedError( tokeniser, versionToken, "#integer" );
				readError = true;
				break;
			}
			Tokeniser_skipToNextLine( tokeniser );
			if ( version != 1 ) {
				globalErrorStream() << line << ": trisoupDef: unsupported version " << version << '\n';
				readError = true;
				break;
			}
			continue;
		}
		if ( statement == "o" ) {
			if ( sawO ) {
				globalErrorStream() << line << ": trisoupDef: second mesh object 'o' is not supported in version 1\n";
				readError = true;
				break;
			}
			sawO = true;
			const char* name = tokenOnLine( line, "#object-name" );
			if ( name == 0 ) {
				readError = true;
				break;
			}
			Tokeniser_skipToNextLine( tokeniser );
			continue;
		}
		if ( statement == "usemtl" ) {
			// Informational dead data; the header shader is authoritative.
			Tokeniser_skipToNextLine( tokeniser );
			continue;
		}
		if ( statement == "v" ) {
			float values[3];
			bool ok = true;
			for ( std::size_t i = 0; i != 3; ++i )
			{
				const char* token = tokenOnLine( line, "#vertex-coordinate" );
				if ( token == 0 ) {
					ok = false;
					break;
				}
				if ( !TriSoup_importParseFloat( token, values[i] ) ) {
					Tokeniser_unexpectedError( tokeniser, token, "#number" );
					ok = false;
					break;
				}
			}
			if ( !ok ) {
				readError = true;
				break;
			}
			if ( Tokeniser_inlineTokenAvailable( tokeniser ) ) {
				globalErrorStream() << line << ": trisoupDef: extra token on 'v' line\n";
				readError = true;
				break;
			}
			positions.emplace_back( values[0], values[1], values[2] );
			continue;
		}
		if ( statement == "vt" ) {
			float values[2];
			bool ok = true;
			for ( std::size_t i = 0; i != 2; ++i )
			{
				const char* token = tokenOnLine( line, "#texture-coordinate" );
				if ( token == 0 ) {
					ok = false;
					break;
				}
				if ( !TriSoup_importParseFloat( token, values[i] ) ) {
					Tokeniser_unexpectedError( tokeniser, token, "#number" );
					ok = false;
					break;
				}
			}
			if ( !ok ) {
				readError = true;
				break;
			}
			if ( Tokeniser_inlineTokenAvailable( tokeniser ) ) {
				globalErrorStream() << line << ": trisoupDef: extra token on 'vt' line\n";
				readError = true;
				break;
			}
			texcoords.emplace_back( values[0], values[1] );
			continue;
		}
		if ( statement == "vn" ) {
			float values[3];
			bool ok = true;
			for ( std::size_t i = 0; i != 3; ++i )
			{
				const char* token = tokenOnLine( line, "#normal-coordinate" );
				if ( token == 0 ) {
					ok = false;
					break;
				}
				if ( !TriSoup_importParseFloat( token, values[i] ) ) {
					Tokeniser_unexpectedError( tokeniser, token, "#number" );
					ok = false;
					break;
				}
			}
			if ( !ok ) {
				readError = true;
				break;
			}
			if ( Tokeniser_inlineTokenAvailable( tokeniser ) ) {
				globalErrorStream() << line << ": trisoupDef: extra token on 'vn' line\n";
				readError = true;
				break;
			}
			const double length = std::sqrt( static_cast<double>( values[0] ) * values[0]
			                               + static_cast<double>( values[1] ) * values[1]
			                               + static_cast<double>( values[2] ) * values[2] );
			if ( !( length > 0.0 ) || !std::isfinite( length ) ) {
				globalErrorStream() << line << ": trisoupDef: zero-length normal\n";
				readError = true;
				break;
			}
			const Vector3 normal(
				static_cast<float>( values[0] / length ),
				static_cast<float>( values[1] / length ),
				static_cast<float>( values[2] / length )
			);
			if ( !std::isfinite( normal.x() ) || !std::isfinite( normal.y() ) || !std::isfinite( normal.z() ) ) {
				globalErrorStream() << line << ": trisoupDef: invalid normal\n";
				readError = true;
				break;
			}
			normals.push_back( normal );
			continue;
		}
		if ( statement == "f" ) {
			TriSoupImportFace face;
			std::set<std::size_t> usedPositions;
			bool hasUV = false;
			bool hasNormal = false;
			bool patternSet = false;
			bool ok = true;
			while ( Tokeniser_inlineTokenAvailable( tokeniser ) )
			{
				const char* cornerRaw = tokeniser.getToken();
				if ( cornerRaw == 0 || tokeniser.getLine() != line ) {
					ok = false;
					break;
				}
				const std::string corner( cornerRaw );
				std::vector<std::string> parts;
				std::size_t start = 0;
				for (;; )
				{
					const std::size_t slash = corner.find( '/', start );
					if ( slash == std::string::npos ) {
						parts.push_back( corner.substr( start ) );
						break;
					}
					parts.push_back( corner.substr( start, slash - start ) );
					start = slash + 1;
				}
				if ( parts.empty() || parts.size() > 3 || parts[0].empty() ) {
					Tokeniser_unexpectedError( tokeniser, corner.c_str(), "#face-corner" );
					ok = false;
					break;
				}
				std::size_t positionIndex = 0;
				if ( !TriSoup_importParsePositiveIndex( parts[0].c_str(), positions.size(), positionIndex ) ) {
					Tokeniser_unexpectedError( tokeniser, corner.c_str(), "#face-corner-vertex" );
					ok = false;
					break;
				}
				bool cornerHasUV = false;
				bool cornerHasNormal = false;
				std::size_t uvIndex = 0;
				std::size_t normalIndex = 0;
				if ( parts.size() == 2 ) {
					if ( parts[1].empty() ) {
						Tokeniser_unexpectedError( tokeniser, corner.c_str(), "#face-corner-uv" );
						ok = false;
						break;
					}
					if ( !TriSoup_importParsePositiveIndex( parts[1].c_str(), texcoords.size(), uvIndex ) ) {
						Tokeniser_unexpectedError( tokeniser, corner.c_str(), "#face-corner-uv" );
						ok = false;
						break;
					}
					cornerHasUV = true;
				}
				else if ( parts.size() == 3 ) {
					if ( parts[2].empty() ) {
						Tokeniser_unexpectedError( tokeniser, corner.c_str(), "#face-corner-normal" );
						ok = false;
						break;
					}
					if ( !TriSoup_importParsePositiveIndex( parts[2].c_str(), normals.size(), normalIndex ) ) {
						Tokeniser_unexpectedError( tokeniser, corner.c_str(), "#face-corner-normal" );
						ok = false;
						break;
					}
					cornerHasNormal = true;
					if ( !parts[1].empty() ) {
						if ( !TriSoup_importParsePositiveIndex( parts[1].c_str(), texcoords.size(), uvIndex ) ) {
							Tokeniser_unexpectedError( tokeniser, corner.c_str(), "#face-corner-uv" );
							ok = false;
							break;
						}
						cornerHasUV = true;
					}
				}
				if ( !patternSet ) {
					patternSet = true;
					hasUV = cornerHasUV;
					hasNormal = cornerHasNormal;
				}
				else if ( hasUV != cornerHasUV || hasNormal != cornerHasNormal ) {
					Tokeniser_unexpectedError( tokeniser, corner.c_str(), "#face-corner-pattern" );
					ok = false;
					break;
				}
				if ( !usedPositions.insert( positionIndex ).second ) {
					globalErrorStream() << line << ": trisoupDef: repeated vertex index within one face\n";
					ok = false;
					break;
				}
				face.m_vertices.push_back( static_cast<TriSoupId>( positionIndex ) );
				if ( hasUV ) {
					face.m_uvs.push_back( texcoords[uvIndex] );
				}
				if ( hasNormal ) {
					face.m_normals.push_back( normals[normalIndex] );
				}
			}
			if ( !ok ) {
				readError = true;
				break;
			}
			if ( face.m_vertices.size() < 3 ) {
				globalErrorStream() << line << ": trisoupDef: face has fewer than 3 corners\n";
				readError = true;
				break;
			}
			faces.push_back( std::move( face ) );
			continue;
		}
		if ( statement == "trisoup-face" ) {
			if ( !Tokeniser_inlineTokenAvailable( tokeniser ) ) {
				TriSoup_importWarnLine( line, "ignoring trisoup-face entry without face index" );
				continue;
			}
			const char* indexToken = tokeniser.getToken();
			if ( indexToken == 0 || tokeniser.getLine() != line ) {
				TriSoup_importWarnLine( line, "ignoring trisoup-face entry without face index" );
				continue;
			}
			int faceIndex = 0;
			if ( !TriSoup_importParseSignedInt( indexToken, faceIndex ) || faceIndex < 1 ) {
				TriSoup_importWarnLine( line, "ignoring trisoup-face entry with invalid face index" );
				Tokeniser_skipToNextLine( tokeniser );
				continue;
			}
			TriSoupImportExtensionEntry entry;
			entry.m_line = line;
			entry.m_faceIndex = faceIndex;
			while ( Tokeniser_inlineTokenAvailable( tokeniser ) )
			{
				const char* keyToken = tokeniser.getToken();
				if ( keyToken == 0 || tokeniser.getLine() != line ) {
					break;
				}
				entry.m_tokens.emplace_back( keyToken );
			}
			extensions.push_back( std::move( entry ) );
			continue;
		}

		// Unknown statements (including unknown cheat comments) are skipped
		// line-wise for forward compatibility.
		Tokeniser_skipToNextLine( tokeniser );
	}

	if ( readError ) {
		return false;
	}

	for ( const TriSoupImportExtensionEntry& entry : extensions )
	{
		if ( entry.m_faceIndex < 1 || static_cast<std::size_t>( entry.m_faceIndex ) > faces.size() ) {
			TriSoup_importWarnLine( entry.m_line, "ignoring trisoup-face entry for out-of-range face " + std::to_string( entry.m_faceIndex ) );
			continue;
		}
		TriSoup_importApplyExtensionEntry( faces[static_cast<std::size_t>( entry.m_faceIndex - 1 )], entry );
	}

	const std::size_t vertexCount = positions.size();
	const std::size_t faceCount = faces.size();
	if ( vertexCount > static_cast<std::size_t>( std::numeric_limits<TriSoupId>::max() )
	  || faceCount > static_cast<std::size_t>( std::numeric_limits<TriSoupId>::max() )
	  || vertexCount + faceCount > static_cast<std::size_t>( std::numeric_limits<TriSoupId>::max() ) ) {
		globalErrorStream() << "trisoupDef: mesh has too many elements\n";
		return false;
	}

	initShader( TriSoup_resolveShaderToken( shaderToken ).c_str() );
	m_contentFlags = headerInts[0];
	m_surfaceFlags = headerInts[1];
	m_collisionType = collisionType;

	m_vertices.clear();
	m_vertices.reserve( vertexCount );
	for ( std::size_t i = 0; i != vertexCount; ++i )
	{
		m_vertices.emplace_back( static_cast<TriSoupId>( i ), positions[i] );
	}
	m_faces.clear();
	m_faces.reserve( faceCount );
	for ( std::size_t i = 0; i != faceCount; ++i )
	{
		TriSoupImportFace& imported = faces[i];
		TriSoupFace face( static_cast<TriSoupId>( vertexCount + i ), imported.m_vertices, imported.m_diagonal );
		face.m_uvs = std::move( imported.m_uvs );
		face.m_normals = std::move( imported.m_normals );
		face.m_uvMode = imported.m_uvMode;
		face.m_uvAxis = imported.m_uvAxis;
		face.m_uvScaleU = imported.m_uvScaleU;
		face.m_uvScaleV = imported.m_uvScaleV;
		m_faces.push_back( std::move( face ) );
	}
	m_nextId = static_cast<TriSoupId>( vertexCount + faceCount );
	rebuildVertexLookup();

	tessellate();
	rebuildTriangleLookup();
	for ( std::size_t i = 0; i != faceCount; ++i )
	{
		if ( faces[i].m_reversed.empty() ) {
			continue;
		}
		const TriSoupId faceId = m_faces[i].m_id;
		const auto found = m_faceTriangles.find( faceId );
		if ( found == m_faceTriangles.end() ) {
			continue;
		}
		for ( std::size_t local = 0; local != found->second.size() && local < faces[i].m_reversed.size(); ++local )
		{
			m_triangles[found->second[local]].m_reversed = faces[i].m_reversed[local];
		}
	}
	TriSoup_buildIndices( m_triangles, m_indices );
	rebuildTriangleLookup();
	topologyChanged();
	geometryChanged();
	return true;
}

void TriSoup::exportTokens( TokenWriter& writer ) const {
	writer.writeToken( "{" );
	writer.nextLine();
	writer.writeToken( "trisoupDef" );
	writer.nextLine();
	writer.writeToken( "{" );
	writer.nextLine();

	const char* textureName = shader_is_texture( m_shader.c_str() ) ? shader_get_textureName( m_shader.c_str() ) : m_shader.c_str();
	const char* shaderToken = string_empty( textureName ) ? "NULL" : textureName;

	writer.writeToken( shaderToken );
	writer.writeInteger( m_contentFlags );
	writer.writeInteger( m_surfaceFlags );
	writer.writeInteger( m_collisionType );
	writer.nextLine();

	writer.writeToken( "//@$&" );
	writer.writeToken( "trisoupDef" );
	writer.writeUnsigned( 1 );
	writer.nextLine();

	writer.writeToken( "o" );
	writer.writeToken( "trisoup" );
	writer.nextLine();
	writer.writeToken( "usemtl" );
	writer.writeToken( shaderToken );
	writer.nextLine();

	for ( const TriSoupVertex& vertex : m_vertices )
	{
		writer.writeToken( "v" );
		TriSoup_exportFloatToken( writer, vertex.m_position.x() );
		TriSoup_exportFloatToken( writer, vertex.m_position.y() );
		TriSoup_exportFloatToken( writer, vertex.m_position.z() );
		writer.nextLine();
	}

	typedef std::map<std::pair<float, float>, std::size_t> UVIndexMap;
	typedef std::map<std::array<float, 3>, std::size_t> NormalIndexMap;
	std::vector<Vector2> vtList;
	std::vector<Vector3> vnList;
	UVIndexMap vtLookup;
	NormalIndexMap vnLookup;
	std::vector<std::vector<std::size_t>> faceVTIndices( m_faces.size() );
	std::vector<std::vector<std::size_t>> faceVNIndices( m_faces.size() );

	for ( std::size_t faceIndex = 0; faceIndex != m_faces.size(); ++faceIndex )
	{
		const TriSoupFace& face = m_faces[faceIndex];
		if ( face.hasUVs() ) {
			for ( const Vector2& uv : face.m_uvs )
			{
				const auto key = std::make_pair( uv.x(), uv.y() );
				auto found = vtLookup.find( key );
				if ( found == vtLookup.end() ) {
					const std::size_t index = vtList.size();
					vtList.push_back( uv );
					found = vtLookup.emplace( key, index ).first;
				}
				faceVTIndices[faceIndex].push_back( found->second + 1 );
			}
		}
		if ( face.hasNormals() ) {
			for ( const Vector3& normal : face.m_normals )
			{
				const std::array<float, 3> key = { { normal.x(), normal.y(), normal.z() } };
				auto found = vnLookup.find( key );
				if ( found == vnLookup.end() ) {
					const std::size_t index = vnList.size();
					vnList.push_back( normal );
					found = vnLookup.emplace( key, index ).first;
				}
				faceVNIndices[faceIndex].push_back( found->second + 1 );
			}
		}
	}

	for ( const Vector2& uv : vtList )
	{
		writer.writeToken( "vt" );
		TriSoup_exportFloatToken( writer, uv.x() );
		TriSoup_exportFloatToken( writer, uv.y() );
		writer.nextLine();
	}
	for ( const Vector3& normal : vnList )
	{
		writer.writeToken( "vn" );
		TriSoup_exportFloatToken( writer, normal.x() );
		TriSoup_exportFloatToken( writer, normal.y() );
		TriSoup_exportFloatToken( writer, normal.z() );
		writer.nextLine();
	}

	for ( std::size_t faceIndex = 0; faceIndex != m_faces.size(); ++faceIndex )
	{
		const TriSoupFace& face = m_faces[faceIndex];
		const bool hasUVs = face.hasUVs();
		const bool hasNormals = face.hasNormals();
		writer.writeToken( "f" );
		for ( std::size_t corner = 0; corner != face.m_vertices.size(); ++corner )
		{
			const auto vertexFound = m_vertexIndices.find( face.m_vertices[corner] );
			const std::size_t vertexIndex = vertexFound != m_vertexIndices.end() ? vertexFound->second + 1 : 1;
			std::string token = std::to_string( vertexIndex );
			if ( hasUVs && hasNormals ) {
				token += "/" + std::to_string( faceVTIndices[faceIndex][corner] )
				      + "/" + std::to_string( faceVNIndices[faceIndex][corner] );
			}
			else if ( hasUVs ) {
				token += "/" + std::to_string( faceVTIndices[faceIndex][corner] );
			}
			else if ( hasNormals ) {
				token += "//" + std::to_string( faceVNIndices[faceIndex][corner] );
			}
			writer.writeToken( token.c_str() );
		}
		writer.nextLine();
	}

	const TriSoupWindingOverrides windingOverrides = captureWindingOverrides();
	std::vector<std::vector<std::string>> extensionLines;
	for ( std::size_t faceIndex = 0; faceIndex != m_faces.size(); ++faceIndex )
	{
		const TriSoupFace& face = m_faces[faceIndex];
		const bool diagonal = face.m_vertices.size() == 4 && face.m_diagonal != 0;
		const bool customMode = face.m_uvMode != TriSoupUVMode::Unset;
		const bool customAxis = face.m_uvMode == TriSoupUVMode::PlanarAxis && face.m_uvAxis != 0;
		const bool customScale = face.m_uvScaleU != 1.0f || face.m_uvScaleV != 1.0f;
		std::vector<bool> reversed;
		const auto overrideFound = windingOverrides.find( face.m_id );
		if ( overrideFound != windingOverrides.end() ) {
			reversed = overrideFound->second;
		}
		bool anyReversed = false;
		for ( const bool bit : reversed )
		{
			anyReversed = anyReversed || bit;
		}
		if ( !diagonal && !customMode && !customAxis && !customScale && !anyReversed ) {
			continue;
		}

		std::vector<std::string> tokens;
		tokens.push_back( "//@$&" );
		tokens.push_back( "trisoup-face" );
		tokens.push_back( std::to_string( faceIndex + 1 ) );
		if ( diagonal ) {
			tokens.push_back( "diagonal=1" );
		}
		if ( customMode ) {
			tokens.push_back( std::string( "uv_mode=" ) + TriSoup_uvModeName( face.m_uvMode ) );
		}
		if ( customAxis ) {
			tokens.push_back( "uv_axis=" + std::to_string( static_cast<unsigned int>( face.m_uvAxis ) ) );
		}
		if ( customScale ) {
			tokens.push_back( "uv_scale=" + TriSoup_formatFloatToken( face.m_uvScaleU ) + "," + TriSoup_formatFloatToken( face.m_uvScaleV ) );
		}
		if ( anyReversed ) {
			const std::size_t triangleCount = TriSoup_faceTriangleCountForCorners( face.m_vertices.size() );
			std::string mask = "reversed=";
			for ( std::size_t i = 0; i != triangleCount; ++i )
			{
				if ( i != 0 ) {
					mask += ",";
				}
				const bool bit = i < reversed.size() ? reversed[i] : false;
				mask += bit ? "1" : "0";
			}
			tokens.push_back( mask );
		}
		extensionLines.push_back( std::move( tokens ) );
	}

	if ( !extensionLines.empty() ) {
		writer.writeToken( "//" );
		writer.writeToken( "trisoupDef" );
		writer.writeToken( "expansion" );
		writer.writeToken( "(not" );
		writer.writeToken( "part" );
		writer.writeToken( "of" );
		writer.writeToken( "OBJ:" );
		writer.writeToken( "per-face" );
		writer.writeToken( "diagonal," );
		writer.writeToken( "winding" );
		writer.writeToken( "overrides," );
		writer.writeToken( "UV" );
		writer.writeToken( "metadata)" );
		writer.nextLine();
		for ( const std::vector<std::string>& lineTokens : extensionLines )
		{
			for ( const std::string& token : lineTokens )
			{
				writer.writeToken( token.c_str() );
			}
			writer.nextLine();
		}
	}

	writer.writeToken( "}" );
	writer.nextLine();
	writer.writeToken( "}" );
	writer.nextLine();
}

namespace
{
class TriSoupCreatorImpl final : public TriSoupCreator
{
public:
	scene::Node& createTriSoup() override {
		return ( new TriSoupNode() )->node();
	}
};

TriSoupCreatorImpl g_triSoupCreator;

class TriSoupAPI final : public TypeSystemRef
{
	TriSoupCreator* m_creator;
public:
	typedef TriSoupCreator Type;
	STRING_CONSTANT( Name, "*" );

	TriSoupAPI(){
		m_creator = &g_triSoupCreator;
	}
	~TriSoupAPI(){
	}
	TriSoupCreator* getTable(){
		return m_creator;
	}
};

typedef SingletonModule<TriSoupAPI, NullDependencies> TriSoupModule;
typedef Static<TriSoupModule> StaticTriSoupModule;
StaticRegisterModule staticRegisterTriSoup( StaticTriSoupModule::instance() );
}
