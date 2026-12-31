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

#include "trisoupcut.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include <QKeyEvent>

#include "mainframe.h"
#include "iundo.h"
#include "selection_render.h"
#include "selection_volume.h"
#include "tools.h"
#include "trisoupmanip.h"

namespace
{
SelectionSystem::EManipulatorMode TriSoupCut_restoreMode( SelectionSystem::EManipulatorMode mode ){
	switch ( mode )
	{
	case SelectionSystem::eTranslate:
	case SelectionSystem::eRotate:
	case SelectionSystem::eScale:
	case SelectionSystem::eSkew:
	case SelectionSystem::eDrag:
		return mode;
	default:
		// Clipper, build, UV and the cut mode itself do not operate on the
		// component selection produced by a cut. Clipper integration is
		// deferred until Cut Faces can also be driven from the clipper.
		return SelectionSystem::eDrag;
	}
}

class TriSoupCutManipulatorImpl final : public TriSoupCutManipulator
{
	class NoopManipulatable final : public Manipulatable
	{
	public:
		void Construct( const Matrix4& device2manip, const DeviceVector device_point, const AABB& bounds, const Vector3& transform_origin ) override {
		}
		void Transform( const Matrix4& manip2object, const Matrix4& device2manip, const DeviceVector device_point ) override {
		}
	};

	struct CutPoint
	{
		TriSoupCutEndpoint m_endpoint;
		Vector3 m_position = Vector3( 0, 0, 0 );
		bool m_valid = false;
	};

	TriSoupInstance* m_instance = 0;
	bool m_pathMode = false;
	std::set<TriSoupId> m_faces;
	std::map<TriSoupId, std::vector<TriSoupId>> m_faceLoops;
	std::vector<CutPoint> m_points;
	std::vector<TriSoupId> m_segmentFaces;
	std::set<TriSoupId> m_cutFaces;
	ComponentSelectionState m_initialSelection;
	SelectionSystem::EManipulatorMode m_previousMode = SelectionSystem::eDrag;
	NoopManipulatable m_noop;
	CutPoint m_first;
	CutPoint m_hover;
	bool m_hoverAllowed = false;
	bool m_selected = true;
	mutable RenderablePointVector m_render_points{ GL_POINTS };
	mutable RenderablePointVector m_render_line{ GL_LINES };
	mutable RenderablePointVector m_render_segments{ GL_LINES };
	mutable RenderablePointVector m_render_vertex_hints{ GL_POINTS };

	TriSoup* m_triSoup() const {
		return m_instance != 0 ? Node_getTriSoup( m_instance->path().top().get() ) : 0;
	}

	bool findEdgeCorner( const std::vector<TriSoupId>& loop, std::uint64_t key, std::size_t& corner ) const {
		for ( std::size_t i = 0; i != loop.size(); ++i )
		{
			if ( TriSoup_edgeKey( loop[i], loop[( i + 1 ) % loop.size()] ) == key ) {
				corner = i;
				return true;
			}
		}
		return false;
	}

	bool findVertexCorner( const std::vector<TriSoupId>& loop, TriSoupId vertex, std::size_t& corner ) const {
		for ( std::size_t i = 0; i != loop.size(); ++i )
		{
			if ( loop[i] == vertex ) {
				corner = i;
				return true;
			}
		}
		return false;
	}

	static bool samePoint( const CutPoint& first, const CutPoint& second ) {
		if ( first.m_endpoint.isExistingVertex() != second.m_endpoint.isExistingVertex() ) {
			return false;
		}
		if ( first.m_endpoint.isExistingVertex() ) {
			return first.m_endpoint.m_existingVertex == second.m_endpoint.m_existingVertex;
		}
		return first.m_endpoint.m_edge == second.m_endpoint.m_edge
		    && std::fabs( first.m_endpoint.m_t - second.m_endpoint.m_t ) <= 1e-6;
	}

	enum class SegmentReject
	{
		None,
		SamePoint,
		EndpointsOnDifferentFaces,
		SegmentOnSharedEdge,
		Geometry,
		FaceAlreadyCut,
	};

	static const char* describeReject( SegmentReject reason ){
		switch ( reason )
		{
		case SegmentReject::SamePoint:
			return "Cut Faces: points must be distinct; each edge can only supply one cut point per path";
		case SegmentReject::EndpointsOnDifferentFaces:
			return "Cut Faces: the segment spans more than one face; add a point on the shared edge";
		case SegmentReject::SegmentOnSharedEdge:
			return "Cut Faces: that segment lies on an existing edge; cut across the face instead";
		case SegmentReject::Geometry:
			return "Cut Faces: that cut would leave a degenerate face; choose another edge or vertex";
		case SegmentReject::FaceAlreadyCut:
			return "Cut Faces: a face can only be cut once per path; press Enter to apply";
		default:
			return "Cut Faces: invalid segment; choose another edge or vertex";
		}
	}

	static std::size_t effectiveCornerCount( const std::vector<Vector3>& loop ){
		const std::size_t count = loop.size();
		if ( count < 3 ) {
			return count;
		}
		std::size_t corners = 0;
		for ( std::size_t i = 0; i != count; ++i )
		{
			const Vector3& p0 = loop[( i + count - 1 ) % count];
			const Vector3& p1 = loop[i];
			const Vector3& p2 = loop[( i + 1 ) % count];
			const Vector3 incoming = vector3_subtracted( p1, p0 );
			const Vector3 outgoing = vector3_subtracted( p2, p1 );
			const Vector3 cross = vector3_cross( incoming, outgoing );
			// Collinear T-junction vertices are not real corners; they exist
			// only to stay watertight with a neighbouring face that was cut
			// earlier and must not make a three-corner child look degenerate.
			if ( vector3_length_squared( cross ) > 1e-12 * vector3_length_squared( incoming ) * vector3_length_squared( outgoing ) + 1e-18 ) {
				++corners;
			}
		}
		return corners;
	}

	bool pointOnLoop( const std::vector<TriSoupId>& loop, const CutPoint& point, std::size_t& corner ) const {
		if ( point.m_endpoint.isExistingVertex() ) {
			return findVertexCorner( loop, point.m_endpoint.m_existingVertex, corner );
		}
		return findEdgeCorner( loop, point.m_endpoint.m_edge, corner );
	}

	bool faceGeometryAllowed( const std::vector<TriSoupId>& loop, const CutPoint& first, std::size_t firstCorner, const CutPoint& second, std::size_t secondCorner ) const {
		const std::size_t count = loop.size();
		if ( count < 3 ) {
			return false;
		}
		if ( first.m_endpoint.isExistingVertex() && second.m_endpoint.isExistingVertex()
		  && first.m_endpoint.m_existingVertex == second.m_endpoint.m_existingVertex ) {
			return false;
		}
		if ( !first.m_endpoint.isExistingVertex() && !second.m_endpoint.isExistingVertex()
		  && first.m_endpoint.m_edge == second.m_endpoint.m_edge ) {
			return false;
		}

		TriSoup* triSoup = m_triSoup();
		if ( triSoup == 0 ) {
			return false;
		}

		// Rebuild the cut as actual child loops and measure their real corner
		// count. Vertex count alone would refuse valid cuts on faces that only
		// look like quads because an adjacent face's cut left a collinear
		// T-junction vertex on one of their edges.
		std::vector<Vector3> augmented;
		augmented.reserve( count + 2 );
		constexpr std::size_t c_unset = static_cast<std::size_t>( -1 );
		std::size_t firstSlot = c_unset;
		std::size_t secondSlot = c_unset;
		for ( std::size_t i = 0; i != count; ++i )
		{
			augmented.push_back( triSoup->vertexTransformed( loop[i] ) );
			const std::size_t vertexSlot = augmented.size() - 1;
			if ( first.m_endpoint.isExistingVertex() && loop[i] == first.m_endpoint.m_existingVertex && firstSlot == c_unset ) {
				firstSlot = vertexSlot;
			}
			if ( second.m_endpoint.isExistingVertex() && loop[i] == second.m_endpoint.m_existingVertex && secondSlot == c_unset ) {
				secondSlot = vertexSlot;
			}
			if ( !first.m_endpoint.isExistingVertex() && i == firstCorner && firstSlot == c_unset ) {
				augmented.push_back( first.m_position );
				firstSlot = augmented.size() - 1;
			}
			if ( !second.m_endpoint.isExistingVertex() && i == secondCorner && secondSlot == c_unset ) {
				augmented.push_back( second.m_position );
				secondSlot = augmented.size() - 1;
			}
		}
		if ( firstSlot == c_unset || secondSlot == c_unset || firstSlot == secondSlot ) {
			return false;
		}

		const bool children[2] = { true, false };
		for ( const bool firstChild : children )
		{
			const std::size_t begin = firstChild ? firstSlot : secondSlot;
			const std::size_t end = firstChild ? secondSlot : firstSlot;
			std::vector<Vector3> child;
			std::size_t index = begin;
			while ( true )
			{
				child.push_back( augmented[index] );
				if ( index == end ) {
					break;
				}
				index = ( index + 1 ) % augmented.size();
			}
			if ( child.size() < 3 ) {
				return false;
			}
			const std::size_t corners = effectiveCornerCount( child );
			if ( corners < 3 ) {
				return false;
			}
		}
		return true;
	}

	bool findSegmentFace( const CutPoint& first, const CutPoint& second, TriSoupId& faceOut, SegmentReject* reason = 0 ) const {
		if ( !first.m_valid || !second.m_valid || samePoint( first, second ) ) {
			if ( reason != 0 ) {
				*reason = SegmentReject::SamePoint;
			}
			return false;
		}

		std::size_t matches = 0;
		TriSoupId foundFace = 0;
		std::size_t foundFirstCorner = 0;
		std::size_t foundSecondCorner = 0;
		for ( const auto& entry : m_faceLoops )
		{
			const std::vector<TriSoupId>& loop = entry.second;
			std::size_t firstCorner = 0;
			std::size_t secondCorner = 0;
			if ( !pointOnLoop( loop, first, firstCorner )
			  || !pointOnLoop( loop, second, secondCorner )
			  || firstCorner == secondCorner ) {
				continue;
			}
			++matches;
			if ( matches == 1 ) {
				foundFace = entry.first;
				foundFirstCorner = firstCorner;
				foundSecondCorner = secondCorner;
			}
		}
		if ( matches != 1 ) {
			// Zero: the endpoints are not both on one captured face (the
			// segment crosses a face boundary). More than one: the segment is
			// ambiguous (for example along a shared edge), so it is not a face
			// cut.
			if ( reason != 0 ) {
				*reason = matches == 0 ? SegmentReject::EndpointsOnDifferentFaces : SegmentReject::SegmentOnSharedEdge;
			}
			return false;
		}
		if ( !faceGeometryAllowed( m_faceLoops.at( foundFace ), first, foundFirstCorner, second, foundSecondCorner ) ) {
			if ( reason != 0 ) {
				*reason = SegmentReject::Geometry;
			}
			return false;
		}
		faceOut = foundFace;
		return true;
	}

	bool pointUnused( const CutPoint& point ) const {
		for ( const CutPoint& existing : m_points )
		{
			if ( samePoint( existing, point ) ) {
				return false;
			}
			// An original edge may carry at most one cut point in a path. A
			// point shared by two consecutive segments is a single list entry,
			// so a second point on the same edge is always a revisit.
			if ( !point.m_endpoint.isExistingVertex()
			  && !existing.m_endpoint.isExistingVertex()
			  && existing.m_endpoint.m_edge == point.m_endpoint.m_edge ) {
				return false;
			}
		}
		return true;
	}

	bool canAppend( const CutPoint& point, TriSoupId& faceOut, SegmentReject* reason = 0 ) const {
		if ( !point.m_valid || !pointUnused( point ) ) {
			if ( reason != 0 ) {
				*reason = SegmentReject::SamePoint;
			}
			return false;
		}
		if ( m_points.empty() ) {
			faceOut = 0;
			return true;
		}

		TriSoupId face = 0;
		if ( !findSegmentFace( m_points.back(), point, face, reason ) ) {
			return false;
		}
		if ( m_cutFaces.find( face ) != m_cutFaces.end() ) {
			// One cut per source face; apply and cut the result again instead.
			if ( reason != 0 ) {
				*reason = SegmentReject::FaceAlreadyCut;
			}
			return false;
		}
		faceOut = face;
		return true;
	}

	void appendPoint( const CutPoint& point, TriSoupId face ){
		if ( !m_points.empty() ) {
			m_segmentFaces.push_back( face );
			m_cutFaces.insert( face );
		}
		m_points.push_back( point );
	}

	void removeLastPoint(){
		if ( m_points.empty() ) {
			return;
		}
		if ( m_points.size() >= 2 ) {
			m_cutFaces.erase( m_segmentFaces.back() );
			m_segmentFaces.pop_back();
		}
		m_points.pop_back();
		Sys_Status( m_points.empty()
		    ? "Cut Faces: path cleared"
		    : "Cut Faces: removed last point" );
	}

	bool stillValid() const {
		TriSoup* triSoup = m_triSoup();
		if ( triSoup == 0 ) {
			return false;
		}
		if ( !m_instance->path().top().get().visible() ) {
			return false;
		}
		for ( const auto& entry : m_faceLoops )
		{
			bool found = false;
			for ( std::size_t i = 0; i != triSoup->polygonCount(); ++i )
			{
				const TriSoupFace& face = triSoup->polygon( i );
				if ( face.m_id == entry.first ) {
					if ( face.m_vertices != entry.second ) {
						return false;
					}
					found = true;
					break;
				}
			}
			if ( !found ) {
				return false;
			}
		}
		return true;
	}

	bool pick( const View& view, CutPoint& result ){
		result.m_valid = false;
		TriSoup* triSoup = m_triSoup();
		if ( triSoup == 0 ) {
			return false;
		}
		triSoup->evaluateTransform();

		SelectionVolume test( view );
		test.BeginMesh( m_instance->localToWorld(), true );
		SelectionIntersection bestVertex;
		SelectionIntersection bestEdge;
		TriSoupId vertexId = 0;
		std::uint64_t edgeKey = 0;
		TriSoupId edgeFirst = 0;
		TriSoupId edgeSecond = 0;
		Vector3 edgeStart( 0, 0, 0 );
		Vector3 edgeEnd( 0, 0, 0 );

		for ( const auto& entry : m_faceLoops )
		{
			const std::vector<TriSoupId>& loop = entry.second;
			for ( std::size_t i = 0; i != loop.size(); ++i )
			{
				SelectionIntersection candidate;
				test.TestPoint( triSoup->vertexTransformed( loop[i] ), candidate );
				if ( SelectionIntersection_closer( candidate, bestVertex ) ) {
					bestVertex = candidate;
					vertexId = loop[i];
				}

				Vector3 points[2] = {
					triSoup->vertexTransformed( loop[i] ),
					triSoup->vertexTransformed( loop[( i + 1 ) % loop.size()] ),
				};
				candidate = SelectionIntersection();
				test.TestLineStrip( VertexPointer( reinterpret_cast<VertexPointer::pointer>( points ), sizeof( Vector3 ) ), 2, candidate );
				if ( SelectionIntersection_closer( candidate, bestEdge ) ) {
					bestEdge = candidate;
					edgeFirst = loop[i];
					edgeSecond = loop[( i + 1 ) % loop.size()];
					edgeKey = TriSoup_edgeKey( edgeFirst, edgeSecond );
					edgeStart = points[0];
					edgeEnd = points[1];
				}
			}
		}

		// Existing vertices get a larger magnetic radius than the normal
		// selection epsilon so near-corner clicks snap to the vertex instead
		// of creating a new point on the edge. Distance is squared and
		// normalised by the selection box: 1.0 is one epsilon (12 px).
		constexpr float c_vertexSnapDistanceSquared = 2.25f;
		bool useVertex = bestVertex.valid()
		    && ( bestVertex.distance() <= c_vertexSnapDistanceSquared
		         || !bestEdge.valid()
		         || bestVertex.distance() <= bestEdge.distance() + 1e-3f );
		if ( useVertex ) {
			result.m_endpoint = TriSoupCutEndpoint( vertexId );
			result.m_position = triSoup->vertexTransformed( vertexId );
			result.m_valid = true;
			return true;
		}
		if ( !bestEdge.valid() ) {
			return false;
		}

		const Matrix4 screen2world( matrix4_full_inverse( view.GetViewMatrix() ) );
		const Vector3 rayOrigin = vector4_projected( matrix4_transformed_vector4( screen2world, Vector4( Manipulatable::m_device_point[0], Manipulatable::m_device_point[1], -1, 1 ) ) );
		const Vector3 rayEnd = vector4_projected( matrix4_transformed_vector4( screen2world, Vector4( Manipulatable::m_device_point[0], Manipulatable::m_device_point[1], 1, 1 ) ) );
		const Vector3 rayDirection = vector3_normalised( vector3_subtracted( rayEnd, rayOrigin ) );

		const Vector3 worldA = matrix4_transformed_point( m_instance->localToWorld(), edgeStart );
		const Vector3 worldB = matrix4_transformed_point( m_instance->localToWorld(), edgeEnd );
		const Vector3 edge = vector3_subtracted( worldB, worldA );
		const Vector3 fromRay = vector3_subtracted( worldA, rayOrigin );
		const double a = vector3_dot( edge, edge );
		const double b = vector3_dot( edge, rayDirection );
		const double c = vector3_dot( rayDirection, rayDirection );
		const double d = vector3_dot( edge, fromRay );
		const double e = vector3_dot( rayDirection, fromRay );
		const double denominator = a * c - b * b;
		double t = 0.5;
		if ( std::fabs( denominator ) > 1e-12 ) {
			t = ( b * e - c * d ) / denominator;
		}
		t = std::clamp( t, 0.0, 1.0 );

		if ( t <= 1e-4 ) {
			result.m_endpoint = TriSoupCutEndpoint( edgeFirst );
			result.m_position = edgeStart;
		}
		else if ( t >= 1.0 - 1e-4 )
		{
			result.m_endpoint = TriSoupCutEndpoint( edgeSecond );
			result.m_position = edgeEnd;
		}
		else
		{
			// Store the parameter in canonical edge order (lowest vertex ID
			// first) so the same shared point means the same position from
			// either incident face.
			const double loopT = t;
			const double canonicalT = edgeFirst > edgeSecond ? 1.0 - loopT : loopT;
			result.m_endpoint = TriSoupCutEndpoint( edgeKey, canonicalT );
			result.m_position = vector3_added( edgeStart, vector3_scaled( vector3_subtracted( edgeEnd, edgeStart ), loopT ) );
		}
		result.m_valid = true;
		return true;
	}

	void finishAndRestore(){
		const SelectionSystem::EManipulatorMode previous = m_previousMode;
		const SelectionSystem::EManipulatorMode restore = TriSoupCut_restoreMode( previous );
		cancel();
		GlobalSelectionSystem().SetManipulatorMode( restore );
		if ( restore != previous ) {
			ToolChanged();
		}
	}

	void applyPath(){
		if ( !m_pathMode || m_points.size() < 2 ) {
			Sys_Status( "Cut Faces: place at least two points before applying" );
			return;
		}
		if ( !stillValid() ) {
			Sys_Status( "Cut Faces: selection or topology changed; path cancelled" );
			finishAndRestore();
			return;
		}

		std::vector<TriSoupCutSegment> segments;
		segments.reserve( m_points.size() - 1 );
		std::set<TriSoupId> cutFaces;
		for ( std::size_t i = 1; i < m_points.size(); ++i )
		{
			TriSoupId face = 0;
			SegmentReject reason = SegmentReject::None;
			if ( !findSegmentFace( m_points[i - 1], m_points[i], face, &reason ) || !cutFaces.insert( face ).second ) {
				Sys_Status( describeReject( reason == SegmentReject::None ? SegmentReject::FaceAlreadyCut : reason ) );
				return;
			}
			segments.emplace_back( face, m_points[i - 1].m_endpoint, m_points[i].m_endpoint );
		}

		TriSoup* triSoup = m_triSoup();
		TriSoupInstance* instance = m_instance;
		TriSoupCreatedFaces createdFaces;
		TriSoupCreatedEdges createdEdges;
		UndoableCommand undo( "trisoupCutFace" );
		triSoup->undoSave();
		if ( triSoup->splitFaces( segments, createdFaces, createdEdges ) != segments.size() ) {
			Sys_Status( "Cut Faces: the path could not be applied" );
			return;
		}

		triSoup->topologyChanged();
		instance->importComponentSelection( TriSoup_remapFaceChildrenSelection( *triSoup, m_initialSelection, createdFaces ) );
		finishAndRestore();
		Sys_Status( "Cut Faces: path applied" );
	}

	void apply( const CutPoint& second ){
		TriSoup* triSoup = m_triSoup();
		if ( triSoup == 0 ) {
			return;
		}

		TriSoupCreatedFaces createdFaces;
		TriSoupCreatedEdges createdEdges;
		UndoableCommand undo( "trisoupCutFace" );
		triSoup->undoSave();
		if ( triSoup->splitFaces( { TriSoupCutSegment( *m_faces.begin(), m_first.m_endpoint, second.m_endpoint ) }, createdFaces, createdEdges ) == 0 ) {
			Sys_Status( "Cut Face: invalid cut; choose another endpoint or an existing vertex" );
			return;
		}

		TriSoupInstance* instance = m_instance;
		triSoup->topologyChanged();
		GlobalSelectionSystem().SetComponentMode( SelectionSystem::eEdge );
		ComponentModeChanged();
		ComponentSelectionState selection;
		selection.m_edges.assign( createdEdges.begin(), createdEdges.end() );
		instance->importComponentSelection( selection );

		finishAndRestore();
		Sys_Status( "Cut Face: cut complete; new edge selected" );
	}

	bool beginCommon( TriSoupInstance& instance, const std::set<TriSoupId>& faces, const ComponentSelectionState& selection, bool pathMode ){
		if ( faces.empty() ) {
			return false;
		}
		TriSoup* triSoup = Node_getTriSoup( instance.path().top().get() );
		if ( triSoup == 0 ) {
			return false;
		}

		std::map<TriSoupId, std::vector<TriSoupId>> loops;
		for ( const TriSoupId face : faces )
		{
			bool found = false;
			for ( std::size_t i = 0; i != triSoup->polygonCount(); ++i )
			{
				if ( triSoup->polygon( i ).m_id == face ) {
					loops.emplace( face, triSoup->polygon( i ).m_vertices );
					found = true;
					break;
				}
			}
			if ( !found ) {
				return false;
			}
		}

		if ( !active() ) {
			m_previousMode = GlobalSelectionSystem().ManipulatorMode();
		}
		m_instance = &instance;
		m_pathMode = pathMode;
		m_faces = faces;
		m_faceLoops = std::move( loops );
		m_points.clear();
		m_segmentFaces.clear();
		m_cutFaces.clear();
		m_initialSelection = selection;
		m_first = CutPoint();
		m_hover = CutPoint();
		m_hoverAllowed = false;
		m_selected = true;
		return true;
	}

public:
	void begin( TriSoupInstance& instance, TriSoupId face ){
		ComponentSelectionState selection;
		if ( !beginCommon( instance, { face }, selection, false ) ) {
			return;
		}
		Sys_Status( "Cut Face: click an edge or an existing vertex; Escape cancels" );
	}

	void beginPath( TriSoupInstance& instance, const std::set<TriSoupId>& faces, const ComponentSelectionState& selection ){
		if ( !beginCommon( instance, faces, selection, true ) ) {
			return;
		}
		Sys_Status( "Cut Faces: click points; Enter applies, Backspace removes, Escape cancels" );
	}

	void cancel() override {
		m_instance = 0;
		m_pathMode = false;
		m_faces.clear();
		m_faceLoops.clear();
		m_points.clear();
		m_segmentFaces.clear();
		m_cutFaces.clear();
		m_initialSelection = ComponentSelectionState();
		m_first = CutPoint();
		m_hover = CutPoint();
		m_hoverAllowed = false;
		m_selected = true;
	}

	bool active() const {
		return m_instance != 0;
	}
	SelectionSystem::EManipulatorMode previousMode() const {
		return m_previousMode;
	}
	Manipulatable* GetManipulatable() override {
		return &m_noop;
	}
	void testSelect( const View& view, const Matrix4& pivot2world ) override {
		if ( !active() ) {
			m_selected = false;
			return;
		}
		m_selected = true;
		if ( !stillValid() ) {
			Sys_Status( "Cut Faces: selection or topology changed; path cancelled" );
			TriSoupCut_Cancel();
			return;
		}

		CutPoint point;
		if ( !pick( view, point ) ) {
			return;
		}

		if ( m_pathMode ) {
			TriSoupId face = 0;
			SegmentReject reason = SegmentReject::None;
			if ( !canAppend( point, face, &reason ) ) {
				Sys_Status( describeReject( reason ) );
				return;
			}
			appendPoint( point, face );
			Sys_Status( m_points.size() < 2
			    ? "Cut Faces: choose the next point"
			    : "Cut Faces: choose another point, or press Enter to apply" );
			return;
		}

		if ( !m_first.m_valid ) {
			m_first = point;
			Sys_Status( "Cut Face: choose the second endpoint on another edge or vertex" );
			return;
		}
		TriSoupId face = 0;
		SegmentReject reason = SegmentReject::None;
		if ( m_first.m_valid && findSegmentFace( m_first, point, face, &reason ) ) {
			apply( point );
		}
		else
		{
			Sys_Status( describeReject( reason ) );
		}
	}
	void highlight( const View& view, const Matrix4& pivot2world ) override {
		if ( !active() ) {
			return;
		}
		if ( !stillValid() ) {
			Sys_Status( "Cut Faces: selection or topology changed; path cancelled" );
			TriSoupCut_Cancel();
			return;
		}
		m_hover = CutPoint();
		m_hoverAllowed = false;
		if ( pick( view, m_hover ) ) {
			if ( m_pathMode ) {
				if ( m_points.empty() ) {
					m_hoverAllowed = true;
				}
				else
				{
					TriSoupId face = 0;
					m_hoverAllowed = canAppend( m_hover, face );
				}
			}
			else
			{
				m_hoverAllowed = !m_first.m_valid || ( [&](){
					TriSoupId face = 0;
					return findSegmentFace( m_first, m_hover, face );
				} )();
			}
		}
		SceneChangeNotify();
	}
	void render( Renderer& renderer, const VolumeTest& volume, const Matrix4& pivot2world ) override {
		if ( !active() ) {
			return;
		}

		m_render_points.clear();
		m_render_vertex_hints.clear();
		TriSoup* triSoup = m_triSoup();
		if ( triSoup != 0 ) {
			triSoup->evaluateTransform();
			for ( const auto& entry : m_faceLoops )
			{
				for ( const TriSoupId id : entry.second )
				{
					m_render_vertex_hints.push_back( PointVertex(
						vertex3f_for_vector3( triSoup->vertexTransformed( id ) ),
						Colour4b( 0, 160, 160, 255 ) ) );
				}
			}
		}

		for ( const CutPoint& point : m_points )
		{
			// On an existing vertex: unselected vertex color; new point: selected color
			const Colour4b colour = point.m_endpoint.isExistingVertex()
			    ? colour_vertex
			    : colour_selected;
			m_render_points.push_back( PointVertex( vertex3f_for_vector3( point.m_position ), colour ) );
		}
		if ( !m_pathMode && m_first.m_valid ) {
			const Colour4b colour = m_first.m_endpoint.isExistingVertex()
			    ? colour_vertex
			    : colour_selected;
			m_render_points.push_back( PointVertex( vertex3f_for_vector3( m_first.m_position ), colour ) );
		}
		if ( m_hover.m_valid ) {
			const Colour4b colour = !m_hoverAllowed
			    ? Colour4b( 255, 0, 0, 255 )
			    : m_hover.m_endpoint.isExistingVertex()
			        ? colour_vertex
			        : colour_selected;
			m_render_points.push_back( PointVertex( vertex3f_for_vector3( m_hover.m_position ), colour ) );
		}

		if ( !m_render_vertex_hints.empty() ) {
			renderer.SetState( TriSoup::m_state_point, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_point, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_vertex_hints, m_instance->localToWorld() );
		}
		if ( !m_render_points.empty() ) {
			renderer.SetState( TriSoup::m_state_bigpoint, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_bigpoint, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_points, m_instance->localToWorld() );
		}

		m_render_segments.clear();
		// Note: '<' not '!='. An empty path (size 0) must not enter the loop
		// with i == 1, which would read past the end of the vector.
		for ( std::size_t i = 1; i < m_points.size(); ++i )
		{
			m_render_segments.push_back( PointVertex( vertex3f_for_vector3( m_points[i - 1].m_position ), Colour4b( 255, 255, 255, 255 ) ) );
			m_render_segments.push_back( PointVertex( vertex3f_for_vector3( m_points[i].m_position ), Colour4b( 255, 255, 255, 255 ) ) );
		}
		if ( !m_render_segments.empty() ) {
			renderer.SetState( TriSoup::m_state_cutline, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_cutline, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_segments, m_instance->localToWorld() );
		}

		m_render_line.clear();
		const CutPoint* last = 0;
		if ( m_pathMode ) {
			if ( !m_points.empty() ) {
				last = &m_points.back();
			}
		}
		else if ( m_first.m_valid ) {
			last = &m_first;
		}
		if ( last != 0 && m_hover.m_valid ) {
			const Colour4b colour = m_hoverAllowed ? Colour4b( 255, 255, 255, 255 ) : Colour4b( 255, 0, 0, 255 );
			m_render_line.push_back( PointVertex( vertex3f_for_vector3( last->m_position ), colour ) );
			m_render_line.push_back( PointVertex( vertex3f_for_vector3( m_hover.m_position ), colour ) );
			renderer.SetState( TriSoup::m_state_cutline, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_cutline, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_line, m_instance->localToWorld() );
		}
	}
	void setSelected( bool select ) override {
		m_selected = select;
	}
	bool isSelected() const override {
		return active() && m_selected;
	}
	bool handleDeleteKey(){
		if ( !active() ) {
			return false;
		}
		if ( m_pathMode ) {
			removeLastPoint();
		}
		return true;
	}
	bool handleKey( int key ){
		if ( !active() || !m_pathMode ) {
			return false;
		}
		switch ( key )
		{
		case Qt::Key_Return:
		case Qt::Key_Enter:
			applyPath();
			return true;
		case Qt::Key_Backspace:
		case Qt::Key_Delete:
			removeLastPoint();
			return true;
		default:
			return false;
		}
	}
};

TriSoupCutManipulatorImpl* g_trisoupCutManipulator = 0;
}

TriSoupCutManipulator* New_TriSoupCutManipulator(){
	g_trisoupCutManipulator = new TriSoupCutManipulatorImpl;
	return g_trisoupCutManipulator;
}

bool TriSoupCut_Begin( TriSoupInstance& instance, TriSoupId face ){
	if ( g_trisoupCutManipulator == 0 ) {
		return false;
	}
	g_trisoupCutManipulator->begin( instance, face );
	return g_trisoupCutManipulator->active();
}

bool TriSoupCut_BeginPath( TriSoupInstance& instance, const std::set<TriSoupId>& faces, const ComponentSelectionState& selection ){
	if ( g_trisoupCutManipulator == 0 ) {
		return false;
	}
	g_trisoupCutManipulator->beginPath( instance, faces, selection );
	return g_trisoupCutManipulator->active();
}

void TriSoupCut_Cancel(){
	if ( g_trisoupCutManipulator != 0 && g_trisoupCutManipulator->active() ) {
		const SelectionSystem::EManipulatorMode previous = g_trisoupCutManipulator->previousMode();
		const SelectionSystem::EManipulatorMode restore = TriSoupCut_restoreMode( previous );
		g_trisoupCutManipulator->cancel();
		GlobalSelectionSystem().SetManipulatorMode( restore );
		if ( restore != previous ) {
			ToolChanged();
		}
	}
}

bool TriSoupCut_IsActive(){
	return g_trisoupCutManipulator != 0 && g_trisoupCutManipulator->active();
}

bool TriSoupCut_HandleKey( int key ){
	return g_trisoupCutManipulator != 0 && g_trisoupCutManipulator->handleKey( key );
}

bool TriSoupCut_HandleDeleteKey(){
	return g_trisoupCutManipulator != 0 && g_trisoupCutManipulator->handleDeleteKey();
}
