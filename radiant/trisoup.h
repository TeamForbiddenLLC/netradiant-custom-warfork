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

/// \file
/// \brief Temporary indexed triangle-soup primitive.

#include "cullable.h"
#include "editable.h"
#include "imap.h"
#include "irender.h"
#include "iundo.h"
#include "mapfile.h"
#include "nameable.h"
#include "renderable.h"
#include "selectable.h"
#include "xml/ixml.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

#include "container/container.h"
#include "debugging/debugging.h"
#include "instancelib.h"
#include "math/aabb.h"
#include "math/frustum.h"
#include "render.h"
#include "scenelib.h"
#include "selectionlib.h"
#include "transformlib.h"

class TriSoupInstance;

enum class ETriSoupPrefab
{
	Plane,
	Box,
};

struct TriSoupRenderVertex
{
	Vector3 m_position;
	Vector3 m_normal;

	TriSoupRenderVertex(){
	}
	TriSoupRenderVertex( const Vector3& position, const Vector3& normal ) :
		m_position( position ), m_normal( normal ){
	}
};

typedef std::vector<TriSoupRenderVertex> TriSoupRenderVertices;

struct TriSoupEdge
{
	RenderIndex m_first;
	RenderIndex m_second;

	TriSoupEdge( RenderIndex first, RenderIndex second ) : m_first( first ), m_second( second ){
	}
};

class RenderableTriSoup : public OpenGLRenderable
{
	const TriSoupRenderVertices& m_vertices;
public:
	RenderableTriSoup( const TriSoupRenderVertices& vertices ) : m_vertices( vertices ){
	}

	void render( RenderStateFlags state ) const override {
		if ( m_vertices.empty() ) {
			return;
		}

		gl().glVertexPointer( 3, GL_FLOAT, sizeof( TriSoupRenderVertex ), &m_vertices.front().m_position );
		gl().glNormalPointer( GL_FLOAT, sizeof( TriSoupRenderVertex ), &m_vertices.front().m_normal );
		gl().glDrawArrays( GL_TRIANGLES, 0, GLsizei( m_vertices.size() ) );
	}
};

class TriSoup final :
	public MapExporter,
	public XMLExporter,
	public TransformNode,
	public Bounded,
	public Cullable,
	public Snappable,
	public Undoable,
	public Nameable
{
public:
	class Observer
	{
	public:
		virtual void topologyChanged() = 0;
		virtual void geometryChanged() = 0;
	};

private:
	typedef UniqueSet<Observer*> Observers;
	Observers m_observers;

	class SavedState final : public UndoMemento
	{
	public:
		SavedState( const std::vector<Vector3>& vertices, const std::vector<RenderIndex>& indices ) :
			m_vertices( vertices ), m_indices( indices ){
		}

		void release() override {
			delete this;
		}

		std::vector<Vector3> m_vertices;
		std::vector<RenderIndex> m_indices;
	};

	scene::Node* m_node;
	Callback<void()> m_evaluateTransform;
	Callback<void()> m_boundsChanged;

	InstanceCounter m_instanceCounter;
	UndoObserver* m_undoable_observer;
	MapFile* m_map;

	bool m_transformChanged;

	std::vector<Vector3> m_vertices;
	std::vector<Vector3> m_verticesTransformed;
	std::vector<RenderIndex> m_indices;
	std::vector<RenderIndex> m_indicesTransformed;
	std::vector<TriSoupEdge> m_edges;
	TriSoupRenderVertices m_renderVertices;
	AABB m_aabb_local;
	RenderableTriSoup m_renderable;

public:
	STRING_CONSTANT( Name, "TriSoup" );

	static Shader* m_state_fill;
	static Shader* m_state_wire;
	static Shader* m_state_point;
	static Shader* m_state_bigpoint;
	static Shader* m_state_facewire;
	static Shader* m_state_highlight;

	TriSoup( scene::Node& node, const Callback<void()>& evaluateTransform, const Callback<void()>& boundsChanged ) :
		m_node( &node ),
		m_evaluateTransform( evaluateTransform ),
		m_boundsChanged( boundsChanged ),
		m_undoable_observer( 0 ),
		m_map( 0 ),
		m_transformChanged( false ),
		m_renderable( m_renderVertices ){
	}
	TriSoup( const TriSoup& other, scene::Node& node, const Callback<void()>& evaluateTransform, const Callback<void()>& boundsChanged ) :
		m_node( &node ),
		m_evaluateTransform( evaluateTransform ),
		m_boundsChanged( boundsChanged ),
		m_undoable_observer( 0 ),
		m_map( 0 ),
		m_transformChanged( false ),
		m_vertices( other.m_vertices ),
		m_indices( other.m_indices ),
		m_renderable( m_renderVertices ){
		rebuildEdges();
		revertTransform();
		UpdateCachedData();
	}
	~TriSoup(){
		ASSERT_MESSAGE( m_instanceCounter.m_count == 0, "TriSoup::~TriSoup: instances still attached" );
		ASSERT_MESSAGE( m_observers.empty(), "TriSoup::~TriSoup: observers still attached" );
	}

	void attach( Observer* observer ){
		observer->topologyChanged();
		m_observers.insert( observer );
	}
	void detach( Observer* observer ){
		m_observers.erase( observer );
	}
	void rebuildEdges();
	void topologyChanged(){
		rebuildEdges();
		for ( auto *observer : m_observers )
		{
			observer->topologyChanged();
		}
	}

	std::size_t vertexCount() const {
		return m_vertices.size();
	}
	Vector3& vertexTransformed( std::size_t index ){
		return m_verticesTransformed[index];
	}
	const Vector3& vertexTransformed( std::size_t index ) const {
		return m_verticesTransformed[index];
	}
	std::size_t edgeCount() const {
		return m_edges.size();
	}
	const TriSoupEdge& edge( std::size_t index ) const {
		return m_edges[index];
	}
	std::size_t faceCount() const {
		return m_indices.size() / 3;
	}
	RenderIndex faceIndex( std::size_t face, std::size_t corner ) const {
		return m_indicesTransformed[face * 3 + corner];
	}
	RenderIndex& faceIndexReference( std::size_t face, std::size_t corner ){
		return m_indicesTransformed[face * 3 + corner];
	}

	void instanceAttach( const scene::Path& path ){
		if ( ++m_instanceCounter.m_count == 1 ) {
			m_map = path_find_mapfile( path.begin(), path.end() );
			m_undoable_observer = GlobalUndoSystem().observer( this );
		}
		else
		{
			ASSERT_MESSAGE( path_find_mapfile( path.begin(), path.end() ) == m_map, "node is instanced across more than one file" );
		}
	}
	void instanceDetach( const scene::Path& path ){
		if ( --m_instanceCounter.m_count == 0 ) {
			m_map = 0;
			m_undoable_observer = 0;
			GlobalUndoSystem().release( this );
		}
	}

	const Matrix4& localToParent() const override {
		return g_matrix4_identity;
	}
	const AABB& localAABB() const override {
		const_cast<TriSoup*>( this )->evaluateTransform();
		return m_aabb_local;
	}
	VolumeIntersectionValue intersectVolume( const VolumeTest& test, const Matrix4& localToWorld ) const override {
		return test.TestAABB( m_aabb_local, localToWorld );
	}

	const char* name() const override {
		return "trisoup";
	}
	void attach( const NameCallback& callback ) override {
	}
	void detach( const NameCallback& callback ) override {
	}

	// Stage A deliberately has no serialization. The map writers also skip this
	// node explicitly so these placeholders cannot leave empty map constructs.
	void exportTokens( TokenWriter& writer ) const override {
	}
	void exportXML( XMLImporter& importer ) override {
	}

	void render_solid( Renderer& renderer, const VolumeTest& volume, const Matrix4& localToWorld ) const {
		renderer.SetState( m_state_fill, Renderer::eFullMaterials );
		renderer.addRenderable( m_renderable, localToWorld );
	}
	void render_wireframe( Renderer& renderer, const VolumeTest& volume, const Matrix4& localToWorld ) const {
		renderer.SetState( m_state_wire, Renderer::eWireframeOnly );
		renderer.SetState( m_state_wire, Renderer::eFullMaterials );
		renderer.addRenderable( m_renderable, localToWorld );
	}

	void testSelect( Selector& selector, SelectionTest& test ){
		if ( m_verticesTransformed.empty() || m_indicesTransformed.empty() ) {
			return;
		}

		SelectionIntersection best;
		test.TestTriangles(
			VertexPointer( reinterpret_cast<VertexPointer::pointer>( m_verticesTransformed.data() ), sizeof( Vector3 ) ),
			IndexPointer( m_indicesTransformed.data(), m_indicesTransformed.size() ),
			best );
		if ( best.valid() ) {
			selector.addIntersection( best );
		}
	}

	void transform( const Matrix4& matrix ){
		for ( auto& vertex : m_verticesTransformed )
		{
			matrix4_transform_point( matrix, vertex );
		}

		if ( matrix4_handedness( matrix ) == MATRIX4_LEFTHANDED ) {
			for ( std::size_t i = 0; i + 2 < m_indicesTransformed.size(); i += 3 )
			{
				std::swap( m_indicesTransformed[i + 1], m_indicesTransformed[i + 2] );
			}
		}

		UpdateCachedData();
	}
	void transformChanged(){
		m_transformChanged = true;
		m_boundsChanged();
		SceneChangeNotify();
	}
	typedef MemberCaller<TriSoup, void(), &TriSoup::transformChanged> TransformChangedCaller;

	void evaluateTransform(){
		if ( m_transformChanged ) {
			revertTransform();
			m_evaluateTransform();
			UpdateCachedData(); // also covers having no primitive-transform instance
			m_transformChanged = false;
		}
	}
	void revertTransform(){
		m_verticesTransformed = m_vertices;
		m_indicesTransformed = m_indices;
	}
	void freezeTransform(){
		undoSave();
		evaluateTransform();
		m_vertices = m_verticesTransformed;
		m_indices = m_indicesTransformed;
	}
	void geometryChanged(){
		transformChanged();
		evaluateTransform();
		UpdateCachedData();
	}

	void snapto( float snap ) override {
		undoSave();
		for ( auto& vertex : m_vertices )
		{
			vector3_snap( vertex, snap );
		}
		geometryChanged();
	}

	void undoSave(){
		if ( m_map != 0 ) {
			m_map->changed();
		}
		if ( m_undoable_observer != 0 ) {
			m_undoable_observer->save( this );
		}
	}
	UndoMemento* exportState() const override {
		return new SavedState( m_vertices, m_indices );
	}
	void importState( const UndoMemento* state ) override {
		undoSave();

		const SavedState& other = *static_cast<const SavedState*>( state );
		m_vertices = other.m_vertices;
		m_indices = other.m_indices;
		geometryChanged();
	}

	void constructPrefab( const AABB& aabb, ETriSoupPrefab prefab, int axis );
	void UpdateCachedData();
};

class TriSoupVertexInstance
{
	TriSoup& m_triSoup;
	std::size_t m_index;
public:
	ObservedSelectable m_selectable;

	TriSoupVertexInstance( TriSoup& triSoup, std::size_t index, const SelectionChangeCallback& observer ) :
		m_triSoup( triSoup ), m_index( index ), m_selectable( observer ){
	}

	Vector3 getVertex() const {
		return m_triSoup.vertexTransformed( m_index );
	}
	void testSelect( Selector& selector, SelectionTest& test ){
		SelectionIntersection best;
		test.TestPoint( getVertex(), best );
		if ( best.valid() ) {
			Selector_add( selector, m_selectable, best );
		}
	}
	void gatherComponentsHighlight( std::vector<std::vector<Vector3>>& polygons, SelectionIntersection& intersection, SelectionTest& test ) const {
		SelectionIntersection best;
		test.TestPoint( getVertex(), best );
		if ( SelectionIntersection_closer( best, intersection ) ) {
			intersection = best;
			polygons.clear();
			polygons.emplace_back( std::initializer_list<Vector3>( { getVertex() } ) );
		}
	}
};

class TriSoupEdgeInstance
{
	TriSoup& m_triSoup;
	std::size_t m_index;
public:
	ObservedSelectable m_selectable;

	TriSoupEdgeInstance( TriSoup& triSoup, std::size_t index, const SelectionChangeCallback& observer ) :
		m_triSoup( triSoup ), m_index( index ), m_selectable( observer ){
	}

	void getEndpoints( Vector3& first, Vector3& second ) const {
		const TriSoupEdge& edge = m_triSoup.edge( m_index );
		first = m_triSoup.vertexTransformed( edge.m_first );
		second = m_triSoup.vertexTransformed( edge.m_second );
	}
	void testSelect( Selector& selector, SelectionTest& test ){
		Vector3 points[2];
		getEndpoints( points[0], points[1] );
		SelectionIntersection best;
		test.TestLineStrip( VertexPointer( reinterpret_cast<VertexPointer::pointer>( points ), sizeof( Vector3 ) ), 2, best );
		if ( best.valid() ) {
			Selector_add( selector, m_selectable, best );
		}
	}
	void gatherComponentsHighlight( std::vector<std::vector<Vector3>>& polygons, SelectionIntersection& intersection, SelectionTest& test ) const {
		Vector3 points[2];
		getEndpoints( points[0], points[1] );
		SelectionIntersection best;
		test.TestLineStrip( VertexPointer( reinterpret_cast<VertexPointer::pointer>( points ), sizeof( Vector3 ) ), 2, best );
		if ( SelectionIntersection_closer( best, intersection ) ) {
			intersection = best;
			polygons.clear();
			polygons.emplace_back( std::initializer_list<Vector3>( { points[0], points[1] } ) );
		}
	}
};

class TriSoupFaceInstance
{
	TriSoup& m_triSoup;
	std::size_t m_index;
public:
	ObservedSelectable m_selectable;

	TriSoupFaceInstance( TriSoup& triSoup, std::size_t index, const SelectionChangeCallback& observer ) :
		m_triSoup( triSoup ), m_index( index ), m_selectable( observer ){
	}

	void getPoints( Vector3 points[3] ) const {
		for ( std::size_t corner = 0; corner != 3; ++corner )
		{
			points[corner] = m_triSoup.vertexTransformed( m_triSoup.faceIndex( m_index, corner ) );
		}
	}
	Vector3 getCentroid() const {
		Vector3 points[3];
		getPoints( points );
		return vector3_scaled( vector3_added( vector3_added( points[0], points[1] ), points[2] ), 1.0 / 3.0 );
	}
	void testSelect( Selector& selector, SelectionTest& test ){
		Vector3 points[3];
		getPoints( points );
		const IndexPointer::index_type indices[3] = { 0, 1, 2 };
		SelectionIntersection best;
		test.TestTriangles(
			VertexPointer( reinterpret_cast<VertexPointer::pointer>( points ), sizeof( Vector3 ) ),
			IndexPointer( indices, 3 ), best );
		if ( best.valid() ) {
			Selector_add( selector, m_selectable, best );
		}
	}
	void gatherComponentsHighlight( std::vector<std::vector<Vector3>>& polygons, SelectionIntersection& intersection, SelectionTest& test ) const {
		Vector3 points[3];
		getPoints( points );
		const IndexPointer::index_type indices[3] = { 0, 1, 2 };
		SelectionIntersection best;
		test.TestTriangles(
			VertexPointer( reinterpret_cast<VertexPointer::pointer>( points ), sizeof( Vector3 ) ),
			IndexPointer( indices, 3 ), best );
		if ( SelectionIntersection_closer( best, intersection ) ) {
			intersection = best;
			polygons.clear();
			polygons.emplace_back( std::initializer_list<Vector3>( { points[0], points[1], points[2] } ) );
		}
	}
};

class TriSoupInstance final :
	public TriSoup::Observer,
	public scene::Instance,
	public Selectable,
	public Renderable,
	public SelectionTestable,
	public ComponentSelectionTestable,
	public ComponentSelectionRestorable,
	public ComponentEditable,
	public ComponentPivotable
{
	class TypeCasts
	{
		InstanceTypeCastTable m_casts;
	public:
		TypeCasts(){
			InstanceStaticCast<TriSoupInstance, Selectable>::install( m_casts );
			InstanceContainedCast<TriSoupInstance, Bounded>::install( m_casts );
			InstanceContainedCast<TriSoupInstance, Cullable>::install( m_casts );
			InstanceStaticCast<TriSoupInstance, Renderable>::install( m_casts );
			InstanceStaticCast<TriSoupInstance, SelectionTestable>::install( m_casts );
			InstanceStaticCast<TriSoupInstance, ComponentSelectionTestable>::install( m_casts );
			InstanceStaticCast<TriSoupInstance, ComponentSelectionRestorable>::install( m_casts );
			InstanceStaticCast<TriSoupInstance, ComponentEditable>::install( m_casts );
			InstanceStaticCast<TriSoupInstance, ComponentPivotable>::install( m_casts );
			InstanceIdentityCast<TriSoupInstance>::install( m_casts );
			InstanceContainedCast<TriSoupInstance, Transformable>::install( m_casts );
		}
		InstanceTypeCastTable& get(){
			return m_casts;
		}
	};

	TriSoup& m_triSoup;
	typedef std::vector<TriSoupVertexInstance> VertexInstances;
	VertexInstances m_vertexInstances;
	typedef std::vector<TriSoupEdgeInstance> EdgeInstances;
	EdgeInstances m_edgeInstances;
	typedef std::vector<TriSoupFaceInstance> FaceInstances;
	FaceInstances m_faceInstances;
	ObservedSelectable m_selectable;
	mutable RenderablePointVector m_render_vertices;
	mutable RenderablePointVector m_render_edges;
	mutable RenderablePointVector m_render_faces;
	mutable RenderablePointVector m_render_selected;
	mutable RenderablePointVector m_render_selected_edges;
	mutable RenderablePointVector m_render_selected_faces;
	mutable RenderablePointVector m_render_selected_face_lines;
	mutable bool m_componentGeometryDirty;
	mutable bool m_componentSelectionDirty;
	mutable AABB m_aabb_component;
	TransformModifier m_transform;

public:
	typedef LazyStatic<TypeCasts> StaticTypeCasts;

	STRING_CONSTANT( Name, "TriSoupInstance" );

	TriSoupInstance( const scene::Path& path, scene::Instance* parent, TriSoup& triSoup ) :
		Instance( path, parent, this, StaticTypeCasts::instance().get() ),
		m_triSoup( triSoup ),
		m_selectable( SelectedChangedCaller( *this ) ),
		m_render_vertices( GL_POINTS ),
		m_render_edges( GL_LINES ),
		m_render_faces( GL_POINTS ),
		m_render_selected( GL_POINTS ),
		m_render_selected_edges( GL_LINES ),
		m_render_selected_faces( GL_TRIANGLES ),
		m_render_selected_face_lines( GL_LINES ),
		m_componentGeometryDirty( true ),
		m_componentSelectionDirty( true ),
		m_transform( TriSoup::TransformChangedCaller( m_triSoup ), ApplyTransformCaller( *this ) ){
		m_triSoup.instanceAttach( Instance::path() );
		m_triSoup.attach( this );
	}
	~TriSoupInstance(){
		m_triSoup.detach( this );
		m_triSoup.instanceDetach( Instance::path() );
	}

	void topologyChanged() override {
		m_vertexInstances.clear();
		m_vertexInstances.reserve( m_triSoup.vertexCount() );
		for ( std::size_t i = 0; i != m_triSoup.vertexCount(); ++i )
		{
			m_vertexInstances.emplace_back( m_triSoup, i, SelectedChangedComponentCaller( *this ) );
		}
		m_edgeInstances.clear();
		m_edgeInstances.reserve( m_triSoup.edgeCount() );
		for ( std::size_t i = 0; i != m_triSoup.edgeCount(); ++i )
		{
			m_edgeInstances.emplace_back( m_triSoup, i, SelectedChangedComponentCaller( *this ) );
		}
		m_faceInstances.clear();
		m_faceInstances.reserve( m_triSoup.faceCount() );
		for ( std::size_t i = 0; i != m_triSoup.faceCount(); ++i )
		{
			m_faceInstances.emplace_back( m_triSoup, i, SelectedChangedComponentCaller( *this ) );
		}
		m_componentGeometryDirty = true;
		m_componentSelectionDirty = true;
	}
	void geometryChanged() override {
		m_componentGeometryDirty = true;
		m_componentSelectionDirty = true; // selected overlays also contain positions
	}

	void selectedChangedComponent( const Selectable& selectable ){
		m_componentSelectionDirty = true;
		GlobalSelectionSystem().getObserver( SelectionSystem::eComponent )( selectable );
		GlobalSelectionSystem().onComponentSelection( *this, selectable );
	}
	typedef MemberCaller<TriSoupInstance, void(const Selectable&), &TriSoupInstance::selectedChangedComponent> SelectedChangedComponentCaller;

	void updateComponentRenderables() const {
		if ( m_componentGeometryDirty || m_componentSelectionDirty ) {
			m_render_edges.clear();
			m_render_edges.reserve( m_edgeInstances.size() * 2 );
			for ( const auto& instance : m_edgeInstances )
			{
				if ( !instance.m_selectable.isSelected() ) {
					Vector3 points[2];
					instance.getEndpoints( points[0], points[1] );
					m_render_edges.push_back( PointVertex( vertex3f_for_vector3( points[0] ) ) );
					m_render_edges.push_back( PointVertex( vertex3f_for_vector3( points[1] ) ) );
				}
			}
		}
		if ( m_componentGeometryDirty ) {
			m_render_vertices.clear();
			m_render_vertices.reserve( m_vertexInstances.size() );
			for ( const auto& instance : m_vertexInstances )
			{
				m_render_vertices.push_back( PointVertex( vertex3f_for_vector3( instance.getVertex() ), Colour4b( 255, 128, 0, 255 ) ) );
			}
			m_render_faces.clear();
			m_render_faces.reserve( m_faceInstances.size() );
			for ( const auto& instance : m_faceInstances )
			{
				m_render_faces.push_back( PointVertex( vertex3f_for_vector3( instance.getCentroid() ), Colour4b( 255, 128, 0, 255 ) ) );
			}
			m_componentGeometryDirty = false;
		}
		if ( m_componentSelectionDirty ) {
			m_render_selected.clear();
			for ( const auto& instance : m_vertexInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					m_render_selected.push_back( PointVertex( vertex3f_for_vector3( instance.getVertex() ), Colour4b( 0, 0, 255, 255 ) ) );
				}
			}
			m_render_selected_edges.clear();
			for ( const auto& instance : m_edgeInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					Vector3 points[2];
					instance.getEndpoints( points[0], points[1] );
					m_render_selected_edges.push_back( PointVertex( vertex3f_for_vector3( points[0] ) ) );
					m_render_selected_edges.push_back( PointVertex( vertex3f_for_vector3( points[1] ) ) );
				}
			}
			m_render_selected_faces.clear();
			m_render_selected_face_lines.clear();
			for ( const auto& instance : m_faceInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					Vector3 points[3];
					instance.getPoints( points );
					for ( const auto& point : points )
					{
						m_render_selected_faces.push_back( PointVertex( vertex3f_for_vector3( point ) ) );
					}
					for ( std::size_t corner = 0; corner != 3; ++corner )
					{
						m_render_selected_face_lines.push_back( PointVertex( vertex3f_for_vector3( points[corner] ) ) );
						m_render_selected_face_lines.push_back( PointVertex( vertex3f_for_vector3( points[( corner + 1 ) % 3] ) ) );
					}
				}
			}
			m_componentSelectionDirty = false;
		}
	}

	void selectedChanged( const Selectable& selectable ){
		GlobalSelectionSystem().getObserver( SelectionSystem::ePrimitive )( selectable );
		GlobalSelectionSystem().onSelectedChanged( *this, selectable );

		Instance::selectedChanged();
	}
	typedef MemberCaller<TriSoupInstance, void(const Selectable&), &TriSoupInstance::selectedChanged> SelectedChangedCaller;

	Bounded& get( NullType<Bounded> ){
		return m_triSoup;
	}
	Cullable& get( NullType<Cullable> ){
		return m_triSoup;
	}
	Transformable& get( NullType<Transformable> ){
		return m_transform;
	}

	void setSelected( bool select ) override {
		m_selectable.setSelected( select );
		if ( !select && parent() ) {
			Selectable* selectable = Instance_getSelectable( *parent() );
			if ( selectable != 0 && selectable->isSelected() ) {
				selectable->setSelected( false );
			}
		}
	}
	bool isSelected() const override {
		return m_selectable.isSelected();
	}

	void renderComponentsSelected( Renderer& renderer, const VolumeTest& volume ) const {
		renderer.Highlight( Renderer::ePrimitive, false );
		renderer.Highlight( Renderer::eFace, false );
		updateComponentRenderables();
		if ( !m_render_selected.empty() ) {
			renderer.Highlight( Renderer::ePrimitive, false );
			renderer.SetState( TriSoup::m_state_bigpoint, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_bigpoint, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_selected, localToWorld() );
		}
		if ( !m_render_selected_edges.empty() ) {
			renderer.Highlight( Renderer::ePrimitive, false );
			renderer.SetState( TriSoup::m_state_facewire, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_facewire, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_selected_edges, localToWorld() );
		}
		if ( volume.fill() && !m_render_selected_faces.empty() ) {
			renderer.Highlight( Renderer::ePrimitive, false );
			renderer.SetState( TriSoup::m_state_highlight, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_highlight, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_selected_faces, localToWorld() );
		}
		if ( !m_render_selected_face_lines.empty() ) {
			renderer.Highlight( Renderer::ePrimitive, false );
			renderer.SetState( TriSoup::m_state_facewire, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_facewire, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_selected_face_lines, localToWorld() );
		}
	}
	void renderSolid( Renderer& renderer, const VolumeTest& volume ) const override {
		m_triSoup.evaluateTransform();
		m_triSoup.render_solid( renderer, volume, localToWorld() );
		if ( isSelected() ) {
			renderComponentsSelected( renderer, volume );
		}
	}
	void renderWireframe( Renderer& renderer, const VolumeTest& volume ) const override {
		m_triSoup.evaluateTransform();
		if ( isSelected() ) {
			renderer.Highlight( Renderer::ePrimitive, false );
			renderer.Highlight( Renderer::eFace, false );
			if ( GlobalSelectionSystem().Mode() != SelectionSystem::eComponent
			  || GlobalSelectionSystem().ComponentMode() != SelectionSystem::eEdge ) {
				m_triSoup.render_wireframe( renderer, volume, localToWorld() );
			}
			renderComponentsSelected( renderer, volume );
		}
	}
	void renderComponents( Renderer& renderer, const VolumeTest& volume ) const override {
		m_triSoup.evaluateTransform();
		renderer.Highlight( Renderer::ePrimitive, false );
		renderer.Highlight( Renderer::eFace, false );
		updateComponentRenderables();
		if ( GlobalSelectionSystem().ComponentMode() == SelectionSystem::eVertex && !m_render_vertices.empty() ) {
			renderer.SetState( TriSoup::m_state_point, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_point, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_vertices, localToWorld() );
		}
		else if ( GlobalSelectionSystem().ComponentMode() == SelectionSystem::eEdge && !m_render_edges.empty() ) {
			renderer.SetState( TriSoup::m_state_wire, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_wire, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_edges, localToWorld() );
		}
		else if ( GlobalSelectionSystem().ComponentMode() == SelectionSystem::eFace && !m_render_faces.empty() ) {
			renderer.SetState( TriSoup::m_state_point, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_point, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_faces, localToWorld() );
		}
	}
	void testSelect( Selector& selector, SelectionTest& test ) override {
		test.BeginMesh( localToWorld(), true );
		m_triSoup.testSelect( selector, test );
	}

	bool isSelectedComponents() const override {
		return std::ranges::any_of( m_vertexInstances, []( const TriSoupVertexInstance& instance ){ return instance.m_selectable.isSelected(); } )
		    || std::ranges::any_of( m_edgeInstances, []( const TriSoupEdgeInstance& instance ){ return instance.m_selectable.isSelected(); } )
		    || std::ranges::any_of( m_faceInstances, []( const TriSoupFaceInstance& instance ){ return instance.m_selectable.isSelected(); } );
	}
	void setSelectedComponents( bool select, SelectionSystem::EComponentMode mode ) override {
		if ( mode == SelectionSystem::eVertex ) {
			for ( auto& instance : m_vertexInstances )
			{
				instance.m_selectable.setSelected( select );
			}
		}
		else if ( mode == SelectionSystem::eEdge ) {
			for ( auto& instance : m_edgeInstances )
			{
				instance.m_selectable.setSelected( select );
			}
		}
		else if ( mode == SelectionSystem::eFace ) {
			for ( auto& instance : m_faceInstances )
			{
				instance.m_selectable.setSelected( select );
			}
		}
	}
	void testSelectComponents( Selector& selector, SelectionTest& test, SelectionSystem::EComponentMode mode ) override {
		m_triSoup.evaluateTransform();
		test.BeginMesh( localToWorld(), true );
		if ( mode == SelectionSystem::eVertex ) {
			for ( auto& instance : m_vertexInstances )
			{
				instance.testSelect( selector, test );
			}
		}
		else if ( mode == SelectionSystem::eEdge ) {
			for ( auto& instance : m_edgeInstances )
			{
				instance.testSelect( selector, test );
			}
		}
		else if ( mode == SelectionSystem::eFace ) {
			for ( auto& instance : m_faceInstances )
			{
				instance.testSelect( selector, test );
			}
		}
	}
	void gatherComponentsHighlight( std::vector<std::vector<Vector3>>& polygons, SelectionIntersection& intersection, SelectionTest& test, SelectionSystem::EComponentMode mode ) const override {
		const_cast<TriSoup&>( m_triSoup ).evaluateTransform();
		test.BeginMesh( localToWorld(), true );
		if ( mode == SelectionSystem::eVertex ) {
			for ( const auto& instance : m_vertexInstances )
			{
				instance.gatherComponentsHighlight( polygons, intersection, test );
			}
		}
		else if ( mode == SelectionSystem::eEdge ) {
			for ( const auto& instance : m_edgeInstances )
			{
				instance.gatherComponentsHighlight( polygons, intersection, test );
			}
		}
		else if ( mode == SelectionSystem::eFace ) {
			for ( const auto& instance : m_faceInstances )
			{
				instance.gatherComponentsHighlight( polygons, intersection, test );
			}
		}
	}
	void invertComponentSelection( SelectionSystem::EComponentMode mode ) override {
		if ( mode == SelectionSystem::eVertex ) {
			for ( auto& instance : m_vertexInstances )
			{
				instance.m_selectable.setSelected( !instance.m_selectable.isSelected() );
			}
		}
		else if ( mode == SelectionSystem::eEdge ) {
			for ( auto& instance : m_edgeInstances )
			{
				instance.m_selectable.setSelected( !instance.m_selectable.isSelected() );
			}
		}
		else if ( mode == SelectionSystem::eFace ) {
			for ( auto& instance : m_faceInstances )
			{
				instance.m_selectable.setSelected( !instance.m_selectable.isSelected() );
			}
		}
	}

	ComponentSelectionState exportComponentSelection() const override {
		ComponentSelectionState state;
		for ( const auto& instance : m_vertexInstances )
		{
			if ( instance.m_selectable.isSelected() ) {
				state.m_vertices.push_back( &instance - m_vertexInstances.data() );
			}
		}
		for ( const auto& instance : m_edgeInstances )
		{
			if ( instance.m_selectable.isSelected() ) {
				state.m_edges.push_back( &instance - m_edgeInstances.data() );
			}
		}
		for ( const auto& instance : m_faceInstances )
		{
			if ( instance.m_selectable.isSelected() ) {
				state.m_faces.push_back( &instance - m_faceInstances.data() );
			}
		}
		return state;
	}
	void importComponentSelection( const ComponentSelectionState& state ) override {
		setSelectedComponents( false, SelectionSystem::eVertex );
		setSelectedComponents( false, SelectionSystem::eEdge );
		setSelectedComponents( false, SelectionSystem::eFace );

		for ( const std::size_t index : state.m_vertices )
		{
			if ( index < m_vertexInstances.size() ) {
				m_vertexInstances[index].m_selectable.setSelected( true );
			}
		}
		for ( const std::size_t index : state.m_edges )
		{
			if ( index < m_edgeInstances.size() ) {
				m_edgeInstances[index].m_selectable.setSelected( true );
			}
		}
		for ( const std::size_t index : state.m_faces )
		{
			if ( index < m_faceInstances.size() ) {
				m_faceInstances[index].m_selectable.setSelected( true );
			}
		}
	}

	Vector3 getSelectedComponentsPivot() const override {
		Vector3 pivot( 0, 0, 0 );
		std::size_t count = 0;

		for ( const auto& instance : m_vertexInstances )
		{
			if ( instance.m_selectable.isSelected() ) {
				vector3_add( pivot, instance.getVertex() );
				++count;
			}
		}
		for ( const auto& instance : m_edgeInstances )
		{
			if ( instance.m_selectable.isSelected() ) {
				Vector3 points[2];
				instance.getEndpoints( points[0], points[1] );
				vector3_add( pivot, vector3_mid( points[0], points[1] ) );
				++count;
			}
		}
		for ( const auto& instance : m_faceInstances )
		{
			if ( instance.m_selectable.isSelected() ) {
				vector3_add( pivot, instance.getCentroid() );
				++count;
			}
		}

		if ( count != 0 ) {
			return vector3_scaled( pivot, 1.0 / count );
		}
		return getSelectedComponentsBounds().origin;
	}
	const AABB& getSelectedComponentsBounds() const override {
		m_aabb_component = AABB();
		gatherSelectedComponents( makeCallback( [this]( const DoubleVector3& value ){
			aabb_extend_by_point_safe( m_aabb_component, Vector3( value.x(), value.y(), value.z() ) );
		} ) );
		return m_aabb_component;
	}
	typedef std::set<RenderIndex> SelectedVertexIndices;
	SelectedVertexIndices gatherSelectedVertexIndices() const {
		SelectedVertexIndices selectedVertices;
		for ( const auto& instance : m_vertexInstances )
		{
			if ( instance.m_selectable.isSelected() ) {
				selectedVertices.insert( RenderIndex( &instance - m_vertexInstances.data() ) );
			}
		}
		for ( const auto& instance : m_edgeInstances )
		{
			if ( instance.m_selectable.isSelected() ) {
				const TriSoupEdge& edge = m_triSoup.edge( &instance - m_edgeInstances.data() );
				selectedVertices.insert( edge.m_first );
				selectedVertices.insert( edge.m_second );
			}
		}
		for ( const auto& instance : m_faceInstances )
		{
			if ( instance.m_selectable.isSelected() ) {
				const std::size_t face = &instance - m_faceInstances.data();
				for ( std::size_t corner = 0; corner != 3; ++corner )
				{
					selectedVertices.insert( m_triSoup.faceIndex( face, corner ) );
				}
			}
		}
		return selectedVertices;
	}
	void gatherSelectedComponents( const Vector3Callback& callback ) const override {
		const_cast<TriSoup&>( m_triSoup ).evaluateTransform();

		for ( const RenderIndex index : gatherSelectedVertexIndices() )
		{
			const Vector3& vertex = m_triSoup.vertexTransformed( index );
			callback( DoubleVector3( vertex.x(), vertex.y(), vertex.z() ) );
		}
	}
	Vector3 faceNormal( std::size_t face ) const {
		const Vector3& p0 = m_triSoup.vertexTransformed( m_triSoup.faceIndex( face, 0 ) );
		const Vector3& p1 = m_triSoup.vertexTransformed( m_triSoup.faceIndex( face, 1 ) );
		const Vector3& p2 = m_triSoup.vertexTransformed( m_triSoup.faceIndex( face, 2 ) );
		return vector3_cross( vector3_subtracted( p2, p0 ), vector3_subtracted( p1, p0 ) );
	}
	void transformComponents( const Matrix4& matrix ){
		const SelectedVertexIndices selectedVertices = gatherSelectedVertexIndices();
		const bool rotationOrScale = m_transform.getRotation() != c_rotation_identity
		                          || m_transform.getScale() != c_scale_identity;
		if ( rotationOrScale && selectedVertices.size() < 2 ) {
			m_triSoup.UpdateCachedData();
			return;
		}

		struct WindingCheck
		{
			std::size_t m_face;
			Vector3 m_referenceNormal;
		};
		std::vector<WindingCheck> windingChecks;

		const double determinant = matrix4_determinant( matrix );
		if ( determinant < 0 && std::fabs( determinant ) > 1e-12 ) {
			const Matrix4 normalTransform = matrix4_for_normal_transform( matrix );
			for ( std::size_t face = 0; face != m_triSoup.faceCount(); ++face )
			{
				bool affected = false;
				for ( std::size_t corner = 0; corner != 3; ++corner )
				{
					if ( selectedVertices.find( m_triSoup.faceIndex( face, corner ) ) != selectedVertices.end() ) {
						affected = true;
						break;
					}
				}
				if ( !affected ) {
					continue;
				}

				const Vector3 before = faceNormal( face );
				if ( vector3_length_squared( before ) > 1e-12 ) {
					const Vector3 reference = matrix4_transformed_direction( normalTransform, before );
					if ( vector3_length_squared( reference ) > 1e-12 ) {
						windingChecks.push_back( { face, reference } );
					}
				}
			}
		}

		for ( const RenderIndex index : selectedVertices )
		{
			matrix4_transform_point( matrix, m_triSoup.vertexTransformed( index ) );
		}

		for ( const auto& check : windingChecks )
		{
			const Vector3 after = faceNormal( check.m_face );
			if ( vector3_length_squared( after ) > 1e-12
			  && vector3_dot( check.m_referenceNormal, after ) < 0 ) {
				std::swap( m_triSoup.faceIndexReference( check.m_face, 1 ), m_triSoup.faceIndexReference( check.m_face, 2 ) );
			}
		}

		m_triSoup.UpdateCachedData();
	}

	void evaluateTransform(){
		if ( m_transform.getType() == TRANSFORM_PRIMITIVE ) {
			m_triSoup.transform( m_transform.calculateTransform() );
		}
		else
		{
			transformComponents( m_transform.calculateTransform() );
		}
	}
	void applyTransform(){
		m_triSoup.revertTransform();
		evaluateTransform();
		m_triSoup.freezeTransform();
	}
	typedef MemberCaller<TriSoupInstance, void(), &TriSoupInstance::applyTransform> ApplyTransformCaller;
};

class TriSoupNode final :
	public scene::Node::Symbiot,
	public scene::Instantiable,
	public scene::Cloneable
{
	class TypeCasts
	{
		NodeTypeCastTable m_casts;
	public:
		TypeCasts(){
			NodeStaticCast<TriSoupNode, scene::Instantiable>::install( m_casts );
			NodeStaticCast<TriSoupNode, scene::Cloneable>::install( m_casts );
			NodeContainedCast<TriSoupNode, Snappable>::install( m_casts );
			NodeContainedCast<TriSoupNode, TransformNode>::install( m_casts );
			NodeContainedCast<TriSoupNode, TriSoup>::install( m_casts );
			NodeContainedCast<TriSoupNode, XMLExporter>::install( m_casts );
			NodeContainedCast<TriSoupNode, MapExporter>::install( m_casts );
			NodeContainedCast<TriSoupNode, Nameable>::install( m_casts );
		}
		NodeTypeCastTable& get(){
			return m_casts;
		}
	};

	scene::Node m_node;
	InstanceSet m_instances;
	TriSoup m_triSoup;

public:
	typedef LazyStatic<TypeCasts> StaticTypeCasts;

	Snappable& get( NullType<Snappable> ){
		return m_triSoup;
	}
	TransformNode& get( NullType<TransformNode> ){
		return m_triSoup;
	}
	TriSoup& get( NullType<TriSoup> ){
		return m_triSoup;
	}
	XMLExporter& get( NullType<XMLExporter> ){
		return m_triSoup;
	}
	MapExporter& get( NullType<MapExporter> ){
		return m_triSoup;
	}
	Nameable& get( NullType<Nameable> ){
		return m_triSoup;
	}

	TriSoupNode() :
		m_node( this, this, StaticTypeCasts::instance().get(), GlobalSceneGraph().currentLayer() ),
		m_triSoup( m_node, InstanceSetEvaluateTransform<TriSoupInstance>::Caller( m_instances ), InstanceSet::BoundsChangedCaller( m_instances ) ){
	}
	TriSoupNode( const TriSoupNode& other ) :
		scene::Node::Symbiot( other ),
		scene::Instantiable( other ),
		scene::Cloneable( other ),
		m_node( this, this, StaticTypeCasts::instance().get(), other.m_node.m_layer ),
		m_triSoup( other.m_triSoup, m_node, InstanceSetEvaluateTransform<TriSoupInstance>::Caller( m_instances ), InstanceSet::BoundsChangedCaller( m_instances ) ){
	}
	void release() override {
		delete this;
	}
	scene::Node& node(){
		return m_node;
	}
	TriSoup& get(){
		return m_triSoup;
	}

	scene::Node& clone() const override {
		return ( new TriSoupNode( *this ) )->node();
	}
	scene::Instance* create( const scene::Path& path, scene::Instance* parent ) override {
		return new TriSoupInstance( path, parent, m_triSoup );
	}
	void forEachInstance( const scene::Instantiable::Visitor& visitor ) override {
		m_instances.forEachInstance( visitor );
	}
	void insert( scene::Instantiable::Observer* observer, const scene::Path& path, scene::Instance* instance ) override {
		m_instances.insert( observer, path, instance );
	}
	scene::Instance* erase( scene::Instantiable::Observer* observer, const scene::Path& path ) override {
		return m_instances.erase( observer, path );
	}
};

inline TriSoup* Node_getTriSoup( scene::Node& node ){
	return NodeTypeCast<TriSoup>::cast( node );
}

void TriSoup_Construct();
void TriSoup_Destroy();
