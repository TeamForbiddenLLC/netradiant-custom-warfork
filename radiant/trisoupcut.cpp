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

#include <cmath>

#include "mainframe.h"
#include "iundo.h"
#include "selection_render.h"
#include "selection_volume.h"
#include "tools.h"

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
	TriSoupId m_face = 0;
	SelectionSystem::EManipulatorMode m_previousMode = SelectionSystem::eDrag;
	NoopManipulatable m_noop;
	CutPoint m_first;
	CutPoint m_hover;
	bool m_hoverAllowed = false;
	bool m_selected = true;
	mutable RenderablePointVector m_render_points{ GL_POINTS };
	mutable RenderablePointVector m_render_line{ GL_LINES };
	mutable RenderablePointVector m_render_vertex_hints{ GL_POINTS };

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

	bool childSizesFit( std::size_t firstSize, std::size_t secondSize ) const {
		return firstSize >= 3 && firstSize <= 4
		    && secondSize >= 3 && secondSize <= 4;
	}

	bool segmentAllowed( const CutPoint& first, const CutPoint& second ) const {
		if ( !first.m_valid || !second.m_valid ) {
			return false;
		}

		const auto& loop = m_triSoup()->polygonLoop( m_face );
		const std::size_t count = loop.size();
		const bool firstExisting = first.m_endpoint.isExistingVertex();
		const bool secondExisting = second.m_endpoint.isExistingVertex();
		if ( firstExisting && secondExisting ) {
			if ( first.m_endpoint.m_existingVertex == second.m_endpoint.m_existingVertex ) {
				return false;
			}
			std::size_t firstCorner = 0;
			std::size_t secondCorner = 0;
			if ( !findVertexCorner( loop, first.m_endpoint.m_existingVertex, firstCorner )
			  || !findVertexCorner( loop, second.m_endpoint.m_existingVertex, secondCorner ) ) {
				return false;
			}
			const std::size_t distance = ( secondCorner + count - firstCorner ) % count;
			return childSizesFit( distance + 1, count - distance + 1 );
		}

		if ( !firstExisting && !secondExisting ) {
			if ( first.m_endpoint.m_edge == second.m_endpoint.m_edge ) {
				return false;
			}
			std::size_t firstCorner = 0;
			std::size_t secondCorner = 0;
			if ( !findEdgeCorner( loop, first.m_endpoint.m_edge, firstCorner )
			  || !findEdgeCorner( loop, second.m_endpoint.m_edge, secondCorner ) ) {
				return false;
			}
			// Two adjacent edge-interior cuts on a quad or larger face leave an
			// n-gon; use an existing vertex for that case instead.
			const std::size_t distance = ( secondCorner + count - firstCorner ) % count;
			return childSizesFit( distance + 2, count - distance + 2 );
		}

		const CutPoint& edgePoint = firstExisting ? second : first;
		const CutPoint& existing = firstExisting ? first : second;
		std::size_t edgeCorner = 0;
		if ( !findEdgeCorner( loop, edgePoint.m_endpoint.m_edge, edgeCorner ) ) {
			return false;
		}
		const TriSoupId existingVertex = existing.m_endpoint.m_existingVertex;
		if ( loop[edgeCorner] == existingVertex || loop[( edgeCorner + 1 ) % count] == existingVertex ) {
			return false;
		}
		std::size_t existingCorner = 0;
		if ( !findVertexCorner( loop, existingVertex, existingCorner ) ) {
			return false;
		}
		const std::size_t distance = ( edgeCorner + count - existingCorner ) % count;
		return childSizesFit( distance + 2, count - distance + 1 );
	}

	TriSoup* m_triSoup() const {
		return Node_getTriSoup( m_instance->path().top().get() );
	}

	bool pick( const View& view, CutPoint& result ){
		result.m_valid = false;
		TriSoup* triSoup = m_triSoup();
		if ( triSoup == 0 ) {
			return false;
		}
		triSoup->evaluateTransform();
		const auto& loop = triSoup->polygonLoop( m_face );

		SelectionVolume test( view );
		test.BeginMesh( m_instance->localToWorld(), true );
		SelectionIntersection bestVertex;
		SelectionIntersection bestEdge;
		std::size_t vertexIndex = 0;
		std::size_t edgeIndex = 0;
		for ( std::size_t i = 0; i != loop.size(); ++i )
		{
			SelectionIntersection candidate;
			test.TestPoint( triSoup->vertexTransformed( loop[i] ), candidate );
			if ( SelectionIntersection_closer( candidate, bestVertex ) ) {
				bestVertex = candidate;
				vertexIndex = i;
			}

			Vector3 points[2] = {
				triSoup->vertexTransformed( loop[i] ),
				triSoup->vertexTransformed( loop[( i + 1 ) % loop.size()] ),
			};
			candidate = SelectionIntersection();
			test.TestLineStrip( VertexPointer( reinterpret_cast<VertexPointer::pointer>( points ), sizeof( Vector3 ) ), 2, candidate );
			if ( SelectionIntersection_closer( candidate, bestEdge ) ) {
				bestEdge = candidate;
				edgeIndex = i;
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
			result.m_endpoint = TriSoupCutEndpoint( loop[vertexIndex] );
			result.m_position = triSoup->vertexTransformed( loop[vertexIndex] );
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

		const Vector3& localA = triSoup->vertexTransformed( loop[edgeIndex] );
		const Vector3& localB = triSoup->vertexTransformed( loop[( edgeIndex + 1 ) % loop.size()] );
		const Vector3 worldA = matrix4_transformed_point( m_instance->localToWorld(), localA );
		const Vector3 worldB = matrix4_transformed_point( m_instance->localToWorld(), localB );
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
			result.m_endpoint = TriSoupCutEndpoint( loop[edgeIndex] );
			result.m_position = localA;
		}
		else if ( t >= 1.0 - 1e-4 )
		{
			result.m_endpoint = TriSoupCutEndpoint( loop[( edgeIndex + 1 ) % loop.size()] );
			result.m_position = localB;
		}
		else
		{
			result.m_endpoint = TriSoupCutEndpoint( TriSoup_edgeKey( loop[edgeIndex], loop[( edgeIndex + 1 ) % loop.size()] ), t );
			result.m_position = vector3_added( localA, vector3_scaled( vector3_subtracted( localB, localA ), t ) );
		}
		result.m_valid = true;
		return true;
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
		if ( triSoup->splitFaces( { TriSoupCutSegment( m_face, m_first.m_endpoint, second.m_endpoint ) }, createdFaces, createdEdges ) == 0 ) {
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

		const SelectionSystem::EManipulatorMode previous = m_previousMode;
		const SelectionSystem::EManipulatorMode restore = TriSoupCut_restoreMode( previous );
		cancel();
		GlobalSelectionSystem().SetManipulatorMode( restore );
		if ( restore != previous ) {
			ToolChanged();
		}
		Sys_Status( "Cut Face: cut complete; new edge selected" );
	}

public:
	void begin( TriSoupInstance& instance, TriSoupId face ){
		TriSoup* triSoup = Node_getTriSoup( instance.path().top().get() );
		if ( triSoup == 0 ) {
			return;
		}
		bool found = false;
		for ( std::size_t i = 0; i != triSoup->polygonCount(); ++i )
		{
			found |= triSoup->polygon( i ).m_id == face;
		}
		if ( !found ) {
			return;
		}

		if ( !active() ) {
			m_previousMode = GlobalSelectionSystem().ManipulatorMode();
		}
		m_instance = &instance;
		m_face = face;
		m_first = CutPoint();
		m_hover = CutPoint();
		m_hoverAllowed = false;
		m_selected = true;
		Sys_Status( "Cut Face: click an edge or an existing vertex; Escape cancels" );
	}
	void cancel() override {
		m_instance = 0;
		m_face = 0;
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
		CutPoint point;
		if ( !pick( view, point ) ) {
			return;
		}
		if ( !m_first.m_valid ) {
			m_first = point;
			Sys_Status( "Cut Face: choose the second endpoint; adjacent quad edge-to-edge cuts are not allowed" );
			return;
		}
		if ( segmentAllowed( m_first, point ) ) {
			apply( point );
		}
		else
		{
			Sys_Status( "Cut Face: invalid endpoints; adjacent quad cuts require an existing vertex" );
		}
	}
	void highlight( const View& view, const Matrix4& pivot2world ) override {
		if ( !active() ) {
			return;
		}
		m_hover = CutPoint();
		m_hoverAllowed = false;
		if ( pick( view, m_hover ) ) {
			m_hoverAllowed = !m_first.m_valid || segmentAllowed( m_first, m_hover );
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
			for ( const TriSoupId id : triSoup->polygonLoop( m_face ) )
			{
				m_render_vertex_hints.push_back( PointVertex(
					vertex3f_for_vector3( triSoup->vertexTransformed( id ) ),
					Colour4b( 0, 160, 160, 255 ) ) );
			}
		}
		if ( m_first.m_valid ) {
			const Colour4b colour = m_first.m_endpoint.isExistingVertex()
			    ? Colour4b( 255, 255, 0, 255 )
			    : Colour4b( 0, 255, 0, 255 );
			m_render_points.push_back( PointVertex( vertex3f_for_vector3( m_first.m_position ), colour ) );
		}
		if ( m_hover.m_valid ) {
			const Colour4b colour = !m_hoverAllowed
			    ? Colour4b( 255, 0, 0, 255 )
			    : m_hover.m_endpoint.isExistingVertex()
			        ? Colour4b( 0, 255, 255, 255 )
			        : Colour4b( 255, 128, 0, 255 );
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

		m_render_line.clear();
		if ( m_first.m_valid && m_hover.m_valid ) {
			const Colour4b colour = m_hoverAllowed ? Colour4b( 255, 255, 255, 255 ) : Colour4b( 255, 0, 0, 255 );
			m_render_line.push_back( PointVertex( vertex3f_for_vector3( m_first.m_position ), colour ) );
			m_render_line.push_back( PointVertex( vertex3f_for_vector3( m_hover.m_position ), colour ) );
			renderer.SetState( TriSoup::m_state_facewire, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_facewire, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_line, m_instance->localToWorld() );
		}
	}
	void setSelected( bool select ) override {
		m_selected = select;
	}
	bool isSelected() const override {
		return active() && m_selected;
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
