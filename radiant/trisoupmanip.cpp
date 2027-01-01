/*
   Copyright (C) 1999-2006 Id Software, Inc. and contributors.
   For a list of contributors, see the accompanying CONTRIBUTORS file.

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

#include "trisoupmanip.h"

bool g_trisoupPolygonFaceMode = true;
bool g_trisoupShowTrianglesOverlay = false;

#include "commands.h"
#include "dialog.h"
#include "generic/callback.h"
#include "grid.h"
#include "gtkmisc.h"
#include "gtkutil/widget.h"
#include "iselection.h"
#include "iundo.h"
#include "mainframe.h"
#include "map.h"
#include "select.h"
#include "tools.h"
#include "trisoup.h"
#include "trisoupcut.h"
#include "texwindow.h"
#include "xywindow.h"

namespace
{
AABB TriSoupCreator_getBounds(){
	AABB aabb( aabb_for_minmax( Select_getWorkZone().d_work_min, Select_getWorkZone().d_work_max ) );

	const float gridSize = GetGridSize();
	if ( aabb.extents[0] == 0 ) {
		aabb.extents[0] = gridSize;
	}
	if ( aabb.extents[1] == 0 ) {
		aabb.extents[1] = gridSize;
	}
	if ( aabb.extents[2] == 0 ) {
		aabb.extents[2] = gridSize;
	}

	if ( aabb_valid( aabb ) ) {
		return aabb;
	}
	return AABB( Vector3( 0, 0, 0 ), Vector3( 64, 64, 64 ) );
}

void Scene_TriSoupConstructPrefab( scene::Graph& graph, const AABB& aabb, ETriSoupPrefab prefab, int axis ){
	scene::Path path;
	if ( GlobalSelectionSystem().countSelected() != 0 ) {
		scene::Instance& instance = GlobalSelectionSystem().ultimateSelected();
		scene::Node& selectedNode = instance.path().top().get();
		if ( Node_isPrimitive( selectedNode ) || Node_isTriSoup( selectedNode ) ) {
			path = instance.parent()->path();
		}
	}
	if ( path.empty() ) {
		path.push( makeReference( GlobalSceneGraph().root() ) );
		path.push( makeReference( Map_FindOrInsertWorldspawn( g_map ) ) );
	}

	// No selected ancestor of the insertion path may be deleted below, since
	// that would also delete the newly inserted node and invalidate the path.
	if ( scene::Instance* container = graph.find( path ) ) {
		for ( scene::Instance* ancestor = container; ancestor != 0; ancestor = ancestor->parent() )
		{
			if ( Selectable* selectable = Instance_getSelectable( *ancestor ) ) {
				selectable->setSelected( false );
			}
		}
	}

	NodeSmartReference node( ( new TriSoupNode )->node() );
	Node_getTraversable( path.top() )->insert( node );

	TriSoup* triSoup = Node_getTriSoup( node );
	triSoup->initShader( TextureBrowser_GetSelectedShader() );
	triSoup->constructPrefab( aabb, prefab, axis );
	triSoup->geometryChanged();

	path.push( makeReference( node.get() ) );
	// Delete last to avoid empty container deletion.
	Select_Delete();
	GlobalSelectionSystem().setSelectedAll( false );
	Instance_getSelectable( *graph.find( path ) )->setSelected( true );
}

void TriSoup_Plane(){
	UndoableCommand undo( "trisoupCreatePlane" );
	Scene_TriSoupConstructPrefab( GlobalSceneGraph(), TriSoupCreator_getBounds(), ETriSoupPrefab::Plane, GlobalXYWnd_getCurrentViewType() );
}

void TriSoup_Box(){
	UndoableCommand undo( "trisoupCreateBox" );
	Scene_TriSoupConstructPrefab( GlobalSceneGraph(), TriSoupCreator_getBounds(), ETriSoupPrefab::Box, GlobalXYWnd_getCurrentViewType() );
}

class TriSoupFlipDiagonalWalker final : public scene::Graph::Walker
{
public:
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		const std::set<TriSoupId> faces = triSoupInstance->selectedFaceIds();
		if ( faces.empty() ) {
			return true;
		}

		ComponentSelectionState selection = triSoupInstance->exportComponentSelection();
		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		triSoup->undoSave();
		bool changed = false;
		for ( const TriSoupId face : faces )
		{
			if ( triSoup->flipFaceDiagonal( face ) ) {
				changed = true;
			}
		}
		if ( !changed ) {
			return true;
		}

		triSoup->topologyChanged();
		triSoupInstance->importComponentSelection( selection );
		return true;
	}
};

void TriSoup_FlipDiagonal(){
	UndoableCommand undo( "trisoupFlipDiagonal" );
	GlobalSceneGraph().traverse( TriSoupFlipDiagonalWalker() );
}

class TriSoupDeleteFacesWalker final : public scene::Graph::Walker
{
	bool& m_deleted;
	mutable bool m_removePrimitive;
public:
	TriSoupDeleteFacesWalker( bool& deleted ) : m_deleted( deleted ), m_removePrimitive( false ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		m_removePrimitive = false;
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		const std::set<TriSoupId> faces = triSoupInstance->selectedFaceIds();
		if ( faces.empty() ) {
			return true;
		}

		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		triSoup->undoSave();
		if ( triSoup->deleteFaces( faces ) == 0 ) {
			return true;
		}
		m_deleted = true;

		if ( triSoup->polygonCount() == 0
		  && path.size() > 1
		  && !path.top().get().isRoot() ) {
			m_removePrimitive = true;
			return true;
		}

		ComponentSelectionState selection = triSoupInstance->exportComponentSelection();
		triSoup->topologyChanged();
		triSoupInstance->importComponentSelection( selection );
		return true;
	}
	void post( const scene::Path& path, scene::Instance& instance ) const override {
		if ( m_removePrimitive ) {
			m_removePrimitive = false;
			m_deleted = true;
			Path_deleteTop( path );
		}
	}
};

void TriSoup_DeleteFaces(){
	UndoableCommand undo( "trisoupDeleteFaces" );
	TriSoup_DeleteSelectedFaces();
}

ComponentSelectionState TriSoup_remapFaceChildrenSelectionImpl( TriSoup& triSoup, const ComponentSelectionState& selection, const TriSoupCreatedFaces& createdFaces ){
	ComponentSelectionState remapped;
	remapped.m_vertices = selection.m_vertices;
	remapped.m_edges = selection.m_edges;

	for ( const std::uint64_t key : selection.m_faces )
	{
		const TriSoupId sourceFace = TriSoup_keyHigh( key );
		const std::uint32_t local = TriSoup_keyLow( key );
		const auto found = createdFaces.find( sourceFace );
		if ( found == createdFaces.end() ) {
			remapped.m_faces.push_back( key );
			continue;
		}

		if ( local == c_trisoupPolygonFace ) {
			for ( const TriSoupId child : found->second )
			{
				remapped.m_faces.push_back( TriSoup_faceKey( child, c_trisoupPolygonFace ) );
			}
		}
		else
		{
			for ( const TriSoupId child : found->second )
			{
				const std::size_t triangleCount = triSoup.triangleCount( child );
				for ( std::size_t triangle = 0; triangle != triangleCount; ++triangle )
				{
					remapped.m_faces.push_back( TriSoup_faceKey( child, static_cast<std::uint32_t>( triangle ) ) );
				}
			}
		}
	}

	return remapped;
}

class TriSoupSubdivideWalker final : public scene::Graph::Walker
{
public:
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		const std::set<TriSoupId> faces = triSoupInstance->selectedFaceIds();
		if ( faces.empty() ) {
			return true;
		}

		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		const ComponentSelectionState selection = triSoupInstance->exportComponentSelection();
		triSoup->undoSave();

		TriSoupCreatedFaces createdFaces;
		if ( triSoup->subdivideFaces( faces, createdFaces ) == 0 ) {
			return true;
		}

		triSoup->topologyChanged();
		triSoupInstance->importComponentSelection( TriSoup_remapFaceChildrenSelectionImpl( *triSoup, selection, createdFaces ) );
		return true;
	}
};

void TriSoup_Subdivide(){
	UndoableCommand undo( "trisoupSubdivide" );
	GlobalSceneGraph().traverse( TriSoupSubdivideWalker() );
}

class TriSoupExtrudeEdgesWalker final : public scene::Graph::Walker
{
	bool& m_created;
public:
	TriSoupExtrudeEdgesWalker( bool& created ) : m_created( created ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !path.top().get().visible() ) {
			return true;
		}

		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		const std::set<std::uint64_t> edges = triSoupInstance->selectedEdgeKeys();
		if ( edges.empty() ) {
			return true;
		}

		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		triSoup->undoSave();
		TriSoupCreatedEdges createdEdges;
		float offset = GetGridSize();
		if ( !( offset > 0.0f ) ) {
			offset = 1.0f;
		}
		if ( triSoup->extrudeBoundaryEdges( edges, createdEdges, offset ) == 0 ) {
			return true;
		}

		triSoup->topologyChanged();
		ComponentSelectionState selection;
		selection.m_edges.assign( createdEdges.begin(), createdEdges.end() );
		triSoupInstance->importComponentSelection( selection );
		m_created = true;
		return true;
	}
};

void TriSoup_ExtrudeEdges(){
	UndoableCommand undo( "trisoupExtrudeEdges" );
	bool created = false;
	GlobalSceneGraph().traverse( TriSoupExtrudeEdgesWalker( created ) );
	if ( created && GlobalSelectionSystem().ManipulatorMode() != SelectionSystem::eTranslate ) {
		TranslateMode();
	}
}

ComponentSelectionState TriSoup_remapFaceExtrudeSelection( TriSoup& triSoup, const ComponentSelectionState& selection, const std::set<TriSoupId>& extrudedFaces ){
	ComponentSelectionState remapped;
	remapped.m_vertices = selection.m_vertices;
	remapped.m_edges = selection.m_edges;

	// Face IDs are preserved by extrusion. In triangle mode the cap may have
	// been selected through only some of its triangles, so select every
	// triangle of an extruded face to keep the cap rigid under translation.
	std::set<std::uint64_t> faces;
	for ( const std::uint64_t key : selection.m_faces )
	{
		const TriSoupId sourceFace = TriSoup_keyHigh( key );
		if ( extrudedFaces.find( sourceFace ) == extrudedFaces.end()
		  || TriSoup_keyLow( key ) == c_trisoupPolygonFace ) {
			faces.insert( key );
			continue;
		}

		const std::size_t triangleCount = triSoup.triangleCount( sourceFace );
		for ( std::size_t triangle = 0; triangle != triangleCount; ++triangle )
		{
			faces.insert( TriSoup_faceKey( sourceFace, static_cast<std::uint32_t>( triangle ) ) );
		}
	}

	remapped.m_faces.assign( faces.begin(), faces.end() );
	return remapped;
}

class TriSoupExtrudeFacesWalker final : public scene::Graph::Walker
{
	bool& m_created;
public:
	TriSoupExtrudeFacesWalker( bool& created ) : m_created( created ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !path.top().get().visible() ) {
			return true;
		}

		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		const std::set<TriSoupId> faces = triSoupInstance->selectedFaceIds();
		if ( faces.empty() ) {
			return true;
		}

		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		const ComponentSelectionState selection = triSoupInstance->exportComponentSelection();
		triSoup->undoSave();

		float offset = GetGridSize();
		if ( !( offset > 0.0f ) ) {
			offset = 1.0f;
		}
		if ( triSoup->extrudeFaces( faces, offset ) == 0 ) {
			return true;
		}

		triSoup->topologyChanged();
		triSoupInstance->importComponentSelection( TriSoup_remapFaceExtrudeSelection( *triSoup, selection, faces ) );
		m_created = true;
		return true;
	}
};

void TriSoup_ExtrudeFaces(){
	UndoableCommand undo( "trisoupExtrudeFaces" );
	bool created = false;
	GlobalSceneGraph().traverse( TriSoupExtrudeFacesWalker( created ) );
	if ( created && GlobalSelectionSystem().ManipulatorMode() != SelectionSystem::eTranslate ) {
		TranslateMode();
	}
}

class TriSoupFillWalker final : public scene::Graph::Walker
{
public:
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !path.top().get().visible() ) {
			return true;
		}

		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		const std::set<std::uint64_t> edges = triSoupInstance->selectedEdgeKeys();
		if ( edges.empty() ) {
			return true;
		}

		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		const ComponentSelectionState selection = triSoupInstance->exportComponentSelection();
		triSoup->undoSave();
		if ( triSoup->fillEdges( edges ) == 0 ) {
			return true;
		}

		triSoup->topologyChanged();
		// The selected boundary edges still exist (they are interior now), so the
		// selection and the active tool can be left exactly as they were.
		triSoupInstance->importComponentSelection( selection );
		return true;
	}
};

void TriSoup_Fill(){
	UndoableCommand undo( "trisoupFill" );
	GlobalSceneGraph().traverse( TriSoupFillWalker() );
}

class TriSoupMergeVerticesWalker final : public scene::Graph::Walker
{
	mutable bool m_removePrimitive;
public:
	TriSoupMergeVerticesWalker() : m_removePrimitive( false ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		m_removePrimitive = false;
		if ( !path.top().get().visible() ) {
			return true;
		}

		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		const std::set<TriSoupId> vertices = triSoupInstance->selectedVertexIds();
		if ( vertices.size() < 2 ) {
			return true;
		}

		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		const ComponentSelectionState selection = triSoupInstance->exportComponentSelection();
		triSoup->undoSave();
		if ( triSoup->mergeVertices( vertices ) == 0 ) {
			return true;
		}

		if ( triSoup->polygonCount() == 0
		  && path.size() > 1
		  && !path.top().get().isRoot() ) {
			m_removePrimitive = true;
			return true;
		}

		const TriSoupId survivor = *vertices.begin();
		ComponentSelectionState remapped;
		for ( const std::uint64_t key : selection.m_vertices )
		{
			if ( key == survivor ) {
				remapped.m_vertices.push_back( key );
			}
		}

		triSoup->topologyChanged();
		triSoupInstance->importComponentSelection( remapped );
		return true;
	}
	void post( const scene::Path& path, scene::Instance& instance ) const override {
		if ( m_removePrimitive ) {
			m_removePrimitive = false;
			Path_deleteTop( path );
		}
	}
};

void TriSoup_MergeVertices(){
	UndoableCommand undo( "trisoupMergeVertices" );
	GlobalSceneGraph().traverse( TriSoupMergeVerticesWalker() );
}

class TriSoupWeldVerticesWalker final : public scene::Graph::Walker
{
	mutable bool m_removePrimitive;
public:
	TriSoupWeldVerticesWalker() : m_removePrimitive( false ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		m_removePrimitive = false;
		if ( !path.top().get().visible() ) {
			return true;
		}

		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		if ( !triSoup->hasCoincidentVertices( 0.01f ) ) {
			return true;
		}

		const ComponentSelectionState selection = triSoupInstance->exportComponentSelection();
		std::map<TriSoupId, TriSoupId> mergedInto;
		triSoup->undoSave();
		if ( triSoup->weldVertices( 0.01f, mergedInto ) == 0 ) {
			return true;
		}

		if ( triSoup->polygonCount() == 0
		  && path.size() > 1
		  && !path.top().get().isRoot() ) {
			m_removePrimitive = true;
			return true;
		}

		// Selected vertices that were welded away stay selected through their
		// survivor; other component keys are left for import to filter.
		ComponentSelectionState remapped = selection;
		remapped.m_vertices.clear();
		for ( const std::uint64_t key : selection.m_vertices )
		{
			const auto found = mergedInto.find( static_cast<TriSoupId>( key ) );
			const std::uint64_t mapped = found != mergedInto.end() ? static_cast<std::uint64_t>( found->second ) : key;
			if ( std::find( remapped.m_vertices.begin(), remapped.m_vertices.end(), mapped ) == remapped.m_vertices.end() ) {
				remapped.m_vertices.push_back( mapped );
			}
		}

		triSoup->topologyChanged();
		triSoupInstance->importComponentSelection( remapped );
		return true;
	}
	void post( const scene::Path& path, scene::Instance& instance ) const override {
		if ( m_removePrimitive ) {
			m_removePrimitive = false;
			Path_deleteTop( path );
		}
	}
};

void TriSoup_WeldVertices(){
	UndoableCommand undo( "trisoupWeldVertices" );
	GlobalSceneGraph().traverse( TriSoupWeldVerticesWalker() );
}

class TriSoupDeleteUnusedVerticesWalker final : public scene::Graph::Walker
{
	mutable bool m_removePrimitive;
public:
	TriSoupDeleteUnusedVerticesWalker() : m_removePrimitive( false ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		m_removePrimitive = false;
		if ( !path.top().get().visible() ) {
			return true;
		}

		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		if ( !triSoup->hasUnusedVertices() ) {
			return true;
		}

		const ComponentSelectionState selection = triSoupInstance->exportComponentSelection();
		triSoup->undoSave();
		if ( triSoup->deleteUnusedVertices() == 0 ) {
			return true;
		}

		if ( triSoup->polygonCount() == 0
		  && path.size() > 1
		  && !path.top().get().isRoot() ) {
			m_removePrimitive = true;
			return true;
		}

		triSoup->topologyChanged();
		// Removed vertex keys are simply dropped by import.
		triSoupInstance->importComponentSelection( selection );
		return true;
	}
	void post( const scene::Path& path, scene::Instance& instance ) const override {
		if ( m_removePrimitive ) {
			m_removePrimitive = false;
			Path_deleteTop( path );
		}
	}
};

void TriSoup_DeleteUnusedVertices(){
	UndoableCommand undo( "trisoupDeleteUnusedVertices" );
	GlobalSceneGraph().traverse( TriSoupDeleteUnusedVerticesWalker() );
}

class TriSoupAutoUVWalker final : public scene::Graph::Walker
{
	const bool m_axisMode;
	const int m_axis;
	const float m_scaleU;
	const float m_scaleV;
public:
	TriSoupAutoUVWalker( bool axisMode, int axis, float scaleU, float scaleV ) :
		m_axisMode( axisMode ), m_axis( axis ), m_scaleU( scaleU ), m_scaleV( scaleV ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !path.top().get().visible() ) {
			return true;
		}

		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		const std::size_t dryCount = m_axisMode
		    ? triSoup->generatePlanarAxisUVs( true, m_axis, m_scaleU, m_scaleV )
		    : triSoup->generatePlanarFaceUVs( true, m_scaleU, m_scaleV );
		if ( dryCount == 0 ) {
			return true;
		}
		triSoup->undoSave();
		if ( m_axisMode ) {
			triSoup->generatePlanarAxisUVs( false, m_axis, m_scaleU, m_scaleV );
		}
		else {
			triSoup->generatePlanarFaceUVs( false, m_scaleU, m_scaleV );
		}
		return true;
	}
};

void TriSoup_AutoUVSelected_Internal( bool axisMode, int axis, float scaleU, float scaleV ){
	UndoableCommand undo( axisMode ? "trisoupAutoUVPlanarAxis" : "trisoupAutoUVPlanarFace" );
	GlobalSceneGraph().traverse( TriSoupAutoUVWalker( axisMode, axis, scaleU, scaleV ) );
}

void TriSoup_AutoUVPlanarFace(){
	TriSoup_AutoUVSelected_Internal( false, -1, 1.0f, 1.0f );
}

void TriSoup_AutoUVPlanarAxis(){
	TriSoup_AutoUVSelected_Internal( true, -1, 1.0f, 1.0f );
}

class TriSoupSetNormalsToFaceWalker final : public scene::Graph::Walker
{
public:
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !path.top().get().visible() ) {
			return true;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}
		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}
		const std::set<TriSoupId> faceIds = triSoupInstance->selectedFaceIds();
		if ( triSoup->setNormalsToFace( faceIds, true ) == 0 ) {
			return true;
		}
		triSoup->undoSave();
		triSoup->setNormalsToFace( faceIds, false );
		return true;
	}
};

void TriSoup_SetNormalsToFace(){
	UndoableCommand undo( "trisoupSetNormalsToFace" );
	GlobalSceneGraph().traverse( TriSoupSetNormalsToFaceWalker() );
}

class TriSoupAverageNormalsWalker final : public scene::Graph::Walker
{
public:
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !path.top().get().visible() ) {
			return true;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}
		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}
		const std::set<TriSoupId> faceIds = triSoupInstance->selectedFaceIds();
		if ( triSoup->averageNormals( faceIds, true ) == 0 ) {
			return true;
		}
		triSoup->undoSave();
		triSoup->averageNormals( faceIds, false );
		return true;
	}
};

void TriSoup_AverageNormals(){
	UndoableCommand undo( "trisoupAverageNormals" );
	GlobalSceneGraph().traverse( TriSoupAverageNormalsWalker() );
}

class TriSoupSetCollisionTypeWalker final : public scene::Graph::Walker
{
	const int m_collisionType;
public:
	explicit TriSoupSetCollisionTypeWalker( int collisionType ) :
		m_collisionType( collisionType ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !path.top().get().visible() ) {
			return true;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}
		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 || triSoup->CollisionType() == m_collisionType ) {
			return true;
		}
		triSoup->SetFlags( triSoup->ContentFlags(), triSoup->SurfaceFlags(), m_collisionType );
		return true;
	}
};

void TriSoup_SetCollisionTypeSelected_Internal( int collisionType ){
	UndoableCommand undo( "trisoupSetCollisionType" );
	GlobalSceneGraph().traverse( TriSoupSetCollisionTypeWalker( collisionType ) );
}

void TriSoup_CollisionNone(){ TriSoup_SetCollisionTypeSelected_Internal( static_cast<int>( TriSoupCollisionType::None ) ); }
void TriSoup_CollisionObject(){ TriSoup_SetCollisionTypeSelected_Internal( static_cast<int>( TriSoupCollisionType::Object ) ); }
void TriSoup_CollisionWrap(){ TriSoup_SetCollisionTypeSelected_Internal( static_cast<int>( TriSoupCollisionType::Wrap ) ); }
void TriSoup_CollisionTerrain(){ TriSoup_SetCollisionTypeSelected_Internal( static_cast<int>( TriSoupCollisionType::Terrain ) ); }
void TriSoup_CollisionExtrude(){ TriSoup_SetCollisionTypeSelected_Internal( static_cast<int>( TriSoupCollisionType::Extrude ) ); }
void TriSoup_CollisionObjectDetail(){ TriSoup_SetCollisionTypeSelected_Internal( static_cast<int>( TriSoupCollisionType::ObjectDetail ) ); }
void TriSoup_CollisionWrapDetail(){ TriSoup_SetCollisionTypeSelected_Internal( static_cast<int>( TriSoupCollisionType::WrapDetail ) ); }

class TriSoupSetShaderWalker final : public scene::Graph::Walker
{
	const char* m_shader;
public:
	explicit TriSoupSetShaderWalker( const char* shader ) : m_shader( shader ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !path.top().get().visible() ) {
			return true;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}
		if ( TriSoup* triSoup = Node_getTriSoup( path.top().get() ) ) {
			triSoup->SetShader( m_shader );
		}
		return true;
	}
};

void TriSoup_SetShaderSelected_Internal( scene::Graph& graph, const char* name ){
	if ( name == nullptr || string_empty( name ) ) {
		return;
	}
	graph.traverse( TriSoupSetShaderWalker( name ) );
}

class TriSoupGetShaderWalker final : public scene::Graph::Walker
{
	CopiedString& m_name;
public:
	explicit TriSoupGetShaderWalker( CopiedString& name ) : m_name( name ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !m_name.empty() || !path.top().get().visible() ) {
			return !m_name.empty();
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}
		if ( TriSoup* triSoup = Node_getTriSoup( path.top().get() ) ) {
			m_name = triSoup->GetShader();
			return false;
		}
		return true;
	}
};

bool TriSoup_GetShaderSelected_Internal( scene::Graph& graph, CopiedString& name ){
	name = "";
	graph.traverse( TriSoupGetShaderWalker( name ) );
	return !name.empty();
}

class TriSoupSliceByPlaneWalker final : public scene::Graph::Walker
{
	const Plane3& m_plane;
	bool m_split;
	bool& m_changed;
	mutable bool m_removePrimitive;
public:
	TriSoupSliceByPlaneWalker( const Plane3& plane, bool split, bool& changed ) :
		m_plane( plane ), m_split( split ), m_changed( changed ), m_removePrimitive( false ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		m_removePrimitive = false;
		if ( !path.top().get().visible() ) {
			return true;
		}

		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		// Geometry is stored untransformed; the clipper plane is world-space.
		Plane3 localPlane;
		if ( !TriSoup_worldPlaneToLocal( m_plane, instance.localToWorld(), localPlane ) ) {
			return true;
		}

		const ComponentSelectionState selection = triSoupInstance->exportComponentSelection();
		TriSoupPlaneSliceResult result;
		if ( !triSoup->sliceByPlane( localPlane, m_split, result ) || !result.changed() ) {
			return true;
		}
		m_changed = true;

		if ( triSoup->polygonCount() == 0
		  && path.size() > 1
		  && !path.top().get().isRoot() ) {
			m_removePrimitive = true;
			return true;
		}

		// Cut faces map to their surviving children; in clip mode wholly
		// removed faces map to no children so their selection is dropped.
		TriSoupCreatedFaces faceRemap;
		for ( const auto& entry : result.m_createdFaces )
		{
			std::vector<TriSoupId> kept;
			for ( const TriSoupId child : entry.second )
			{
				if ( result.m_removedFaces.find( child ) == result.m_removedFaces.end() ) {
					kept.push_back( child );
				}
			}
			faceRemap.emplace( entry.first, std::move( kept ) );
		}
		for ( const TriSoupId removed : result.m_removedFaces )
		{
			if ( result.m_createdFaces.find( removed ) == result.m_createdFaces.end() ) {
				faceRemap.emplace( removed, std::vector<TriSoupId>() );
			}
		}

		triSoup->topologyChanged();
		triSoupInstance->importComponentSelection( TriSoup_remapFaceChildrenSelectionImpl( *triSoup, selection, faceRemap ) );
		return true;
	}
	void post( const scene::Path& path, scene::Instance& instance ) const override {
		if ( m_removePrimitive ) {
			m_removePrimitive = false;
			Path_deleteTop( path );
		}
	}
};

class TriSoupSetClipPlaneWalker final : public scene::Graph::Walker
{
	const Plane3& m_plane;
public:
	explicit TriSoupSetClipPlaneWalker( const Plane3& plane ) : m_plane( plane ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance != 0 && path.top().get().visible() && triSoupInstance->isSelected() ) {
			triSoupInstance->setClipPlane( m_plane );
		}
		return true;
	}
};

class TriSoupCutFaceWalker final : public scene::Graph::Walker
{
public:
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !path.top().get().visible() ) {
			return true;
		}

		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}

		const std::set<std::uint64_t> edges = triSoupInstance->selectedEdgeKeys();
		if ( edges.empty() ) {
			const std::set<TriSoupId> faces = triSoupInstance->selectedFaceIds();
			if ( faces.size() == 1 && TriSoupCut_Begin( *triSoupInstance, *faces.begin() ) ) {
				GlobalSelectionSystem().SetManipulatorMode( SelectionSystem::eTriSoupCut );
			}
			return true;
		}
		if ( edges.size() != 2 ) {
			return true;
		}

		TriSoup* triSoup = Node_getTriSoup( path.top().get() );
		if ( triSoup == 0 ) {
			return true;
		}

		const std::uint64_t firstEdge = *edges.begin();
		const std::uint64_t secondEdge = *edges.rbegin();
		const auto* firstAdjacency = triSoup->edgeAdjacency( firstEdge );
		const auto* secondAdjacency = triSoup->edgeAdjacency( secondEdge );
		if ( firstAdjacency == nullptr || secondAdjacency == nullptr ) {
			return true;
		}

		TriSoupId commonFace = 0;
		bool found = false;
		for ( const TriSoupFaceCorner& first : *firstAdjacency )
		{
			for ( const TriSoupFaceCorner& second : *secondAdjacency )
			{
				if ( first.m_face == second.m_face ) {
					if ( found ) {
						return true; // ambiguous common face
					}
					found = true;
					commonFace = first.m_face;
				}
			}
		}
		if ( !found ) {
			return true;
		}

		triSoup->undoSave();
		TriSoupCreatedFaces createdFaces;
		TriSoupCreatedEdges createdEdges;
		if ( triSoup->splitFaces( { TriSoupCutSegment( commonFace, firstEdge, 0.5, secondEdge, 0.5 ) }, createdFaces, createdEdges ) == 0 ) {
			return true;
		}

		triSoup->topologyChanged();
		ComponentSelectionState selection;
		selection.m_edges.assign( createdEdges.begin(), createdEdges.end() );
		triSoupInstance->importComponentSelection( selection );
		return true;
	}
};

void TriSoup_CutFace(){
	UndoableCommand undo( "trisoupCutFace" );
	GlobalSceneGraph().traverse( TriSoupCutFaceWalker() );
}

struct TriSoupCutFacesToolState
{
	TriSoupInstance* m_instance = 0;
	std::set<TriSoupId> m_faces;
	ComponentSelectionState m_selection;
	bool m_multiple = false;
};

class TriSoupCutFacesToolWalker final : public scene::Graph::Walker
{
	TriSoupCutFacesToolState& m_state;
public:
	explicit TriSoupCutFacesToolWalker( TriSoupCutFacesToolState& state ) : m_state( state ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !path.top().get().visible() ) {
			return true;
		}
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance == 0 || !Instance_isSelected( instance ) ) {
			return true;
		}
		const std::set<TriSoupId> faces = triSoupInstance->selectedFaceIds();
		if ( faces.empty() ) {
			return true;
		}
		if ( m_state.m_instance != 0 ) {
			m_state.m_multiple = true;
			return true;
		}
		m_state.m_instance = triSoupInstance;
		m_state.m_faces = faces;
		m_state.m_selection = triSoupInstance->exportComponentSelection();
		return true;
	}
};

void TriSoup_CutFacesTool(){
	if ( GlobalSelectionSystem().Mode() != SelectionSystem::eComponent
	  || GlobalSelectionSystem().ComponentMode() != SelectionSystem::eFace ) {
		Sys_Status( "Cut Faces: select polygon faces in face component mode first" );
		return;
	}

	TriSoupCutFacesToolState state;
	GlobalSceneGraph().traverse( TriSoupCutFacesToolWalker( state ) );
	if ( state.m_multiple ) {
		Sys_Status( "Cut Faces: selected faces must belong to one trisoup" );
		return;
	}
	if ( state.m_instance == 0 ) {
		Sys_Status( "Cut Faces: select at least one polygon face first" );
		return;
	}
	if ( TriSoupCut_BeginPath( *state.m_instance, state.m_faces, state.m_selection ) ) {
		GlobalSelectionSystem().SetManipulatorMode( SelectionSystem::eTriSoupCut );
	}
}

ToggleItem g_trisoupShowTrianglesOverlay_item{ BoolExportCaller( g_trisoupShowTrianglesOverlay ) };

void TriSoup_ToggleShowTrianglesOverlay(){
	g_trisoupShowTrianglesOverlay = !g_trisoupShowTrianglesOverlay;
	g_trisoupPolygonFaceMode = !g_trisoupShowTrianglesOverlay;
	GlobalSelectionSystem().setSelectedAllComponents( false );
	g_trisoupShowTrianglesOverlay_item.update();
	SceneChangeNotify();
}
}

ComponentSelectionState TriSoup_remapFaceChildrenSelection( TriSoup& triSoup, const ComponentSelectionState& selection, const TriSoupCreatedFaces& createdFaces ){
	return TriSoup_remapFaceChildrenSelectionImpl( triSoup, selection, createdFaces );
}

void TriSoup_AutoUVSelected( bool axisMode, int axis, float scaleU, float scaleV ){
	TriSoup_AutoUVSelected_Internal( axisMode, axis, scaleU, scaleV );
}

void Scene_TriSoupSetShader_Selected( scene::Graph& graph, const char* name ){
	TriSoup_SetShaderSelected_Internal( graph, name );
}

bool Scene_TriSoupGetShader_Selected( scene::Graph& graph, CopiedString& name ){
	return TriSoup_GetShaderSelected_Internal( graph, name );
}

bool TriSoup_DeleteSelectedFaces(){
	bool deleted = false;
	GlobalSceneGraph().traverse( TriSoupDeleteFacesWalker( deleted ) );
	return deleted;
}

void TriSoup_SliceSelectedByPlane( scene::Graph& graph, const Plane3& plane, bool split ){
	if ( !plane3_valid( plane ) ) {
		return;
	}
	bool changed = false;
	graph.traverse( TriSoupSliceByPlaneWalker( plane, split, changed ) );
}

void TriSoup_SetClipPlane( scene::Graph& graph, const Plane3& plane ){
	graph.traverse( TriSoupSetClipPlaneWalker( plane ) );
}

class TriSoupComponentModeChangedWalker final : public scene::Graph::Walker
{
public:
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		// Clear hidden instances too: a stale hidden selection must not survive
		// until the node is made visible again.
		TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance );
		if ( triSoupInstance != 0 ) {
			triSoupInstance->componentModeChanged();
		}
		return true;
	}
};

void TriSoup_ComponentModeChanged(){
	GlobalSceneGraph().traverse( TriSoupComponentModeChangedWalker() );
}

void TriSoup_registerCommands(){
	GlobalCommands_insert( "TriSoupPlane", makeCallbackF( TriSoup_Plane ) );
	GlobalCommands_insert( "TriSoupBox", makeCallbackF( TriSoup_Box ) );
	GlobalCommands_insert( "TriSoupFlipDiagonal", makeCallbackF( TriSoup_FlipDiagonal ) );
	GlobalCommands_insert( "TriSoupSubdivide", makeCallbackF( TriSoup_Subdivide ) );
	GlobalCommands_insert( "TriSoupExtrudeEdges", makeCallbackF( TriSoup_ExtrudeEdges ) );
	GlobalCommands_insert( "TriSoupExtrudeFaces", makeCallbackF( TriSoup_ExtrudeFaces ) );
	GlobalCommands_insert( "TriSoupFill", makeCallbackF( TriSoup_Fill ) );
	GlobalCommands_insert( "TriSoupMergeVertices", makeCallbackF( TriSoup_MergeVertices ) );
	GlobalCommands_insert( "TriSoupWeldVertices", makeCallbackF( TriSoup_WeldVertices ) );
	GlobalCommands_insert( "TriSoupCutFace", makeCallbackF( TriSoup_CutFace ) );
	GlobalCommands_insert( "TriSoupCutFacesTool", makeCallbackF( TriSoup_CutFacesTool ) );
	GlobalCommands_insert( "TriSoupDeleteFaces", makeCallbackF( TriSoup_DeleteFaces ) );
	GlobalCommands_insert( "TriSoupDeleteUnusedVertices", makeCallbackF( TriSoup_DeleteUnusedVertices ) );
	GlobalCommands_insert( "TriSoupAutoUVPlanarFace", makeCallbackF( TriSoup_AutoUVPlanarFace ) );
	GlobalCommands_insert( "TriSoupAutoUVPlanarAxis", makeCallbackF( TriSoup_AutoUVPlanarAxis ) );
	GlobalCommands_insert( "TriSoupSetNormalsToFace", makeCallbackF( TriSoup_SetNormalsToFace ) );
	GlobalCommands_insert( "TriSoupAverageNormals", makeCallbackF( TriSoup_AverageNormals ) );
	GlobalCommands_insert( "TriSoupCollisionNone", makeCallbackF( TriSoup_CollisionNone ) );
	GlobalCommands_insert( "TriSoupCollisionObject", makeCallbackF( TriSoup_CollisionObject ) );
	GlobalCommands_insert( "TriSoupCollisionWrap", makeCallbackF( TriSoup_CollisionWrap ) );
	GlobalCommands_insert( "TriSoupCollisionTerrain", makeCallbackF( TriSoup_CollisionTerrain ) );
	GlobalCommands_insert( "TriSoupCollisionExtrude", makeCallbackF( TriSoup_CollisionExtrude ) );
	GlobalCommands_insert( "TriSoupCollisionObjectDetail", makeCallbackF( TriSoup_CollisionObjectDetail ) );
	GlobalCommands_insert( "TriSoupCollisionWrapDetail", makeCallbackF( TriSoup_CollisionWrapDetail ) );
	GlobalToggles_insert( "TrisoupShowTrianglesOverlay", makeCallbackF( TriSoup_ToggleShowTrianglesOverlay ), ToggleItem::AddCallbackCaller( g_trisoupShowTrianglesOverlay_item ) );
}

void TriSoup_constructMenu( QMenu* menu ){
	create_menu_item_with_mnemonic( menu, "Plane", "TriSoupPlane" );
	create_menu_item_with_mnemonic( menu, "Box", "TriSoupBox" );
	create_menu_item_with_mnemonic( menu, "Flip Diagonal", "TriSoupFlipDiagonal" );
	create_menu_item_with_mnemonic( menu, "Subdivide", "TriSoupSubdivide" );
	create_menu_item_with_mnemonic( menu, "Extrude Edges", "TriSoupExtrudeEdges" );
	create_menu_item_with_mnemonic( menu, "Extrude Faces", "TriSoupExtrudeFaces" );
	create_menu_item_with_mnemonic( menu, "Fill", "TriSoupFill" );
	create_menu_item_with_mnemonic( menu, "Merge Vertices", "TriSoupMergeVertices" );
	create_menu_item_with_mnemonic( menu, "Weld Vertices", "TriSoupWeldVertices" );
	create_menu_item_with_mnemonic( menu, "Cut Face", "TriSoupCutFace" );
	create_menu_item_with_mnemonic( menu, "Cut Faces Tool", "TriSoupCutFacesTool" );
	create_menu_item_with_mnemonic( menu, "Delete Faces", "TriSoupDeleteFaces" );
	create_menu_item_with_mnemonic( menu, "Delete Unused Vertices", "TriSoupDeleteUnusedVertices" );
	{
		QMenu* uvMenu = menu->addMenu( "Auto UV" );
		create_menu_item_with_mnemonic( uvMenu, "Planar (Face)", "TriSoupAutoUVPlanarFace" );
		create_menu_item_with_mnemonic( uvMenu, "Planar (World Axis)", "TriSoupAutoUVPlanarAxis" );
	}
	{
		QMenu* normalsMenu = menu->addMenu( "Normals" );
		create_menu_item_with_mnemonic( normalsMenu, "Set Normals to Face", "TriSoupSetNormalsToFace" );
		create_menu_item_with_mnemonic( normalsMenu, "Average Normals", "TriSoupAverageNormals" );
	}
	{
		QMenu* collisionMenu = menu->addMenu( "Collision Type" );
		struct CollisionMenuEntry {
			int m_type;
			const char* m_command;
		};
		const CollisionMenuEntry entries[] = {
			{ static_cast<int>( TriSoupCollisionType::None ), "TriSoupCollisionNone" },
			{ static_cast<int>( TriSoupCollisionType::Object ), "TriSoupCollisionObject" },
			{ static_cast<int>( TriSoupCollisionType::Wrap ), "TriSoupCollisionWrap" },
			{ static_cast<int>( TriSoupCollisionType::Terrain ), "TriSoupCollisionTerrain" },
			{ static_cast<int>( TriSoupCollisionType::Extrude ), "TriSoupCollisionExtrude" },
			{ static_cast<int>( TriSoupCollisionType::ObjectDetail ), "TriSoupCollisionObjectDetail" },
			{ static_cast<int>( TriSoupCollisionType::WrapDetail ), "TriSoupCollisionWrapDetail" },
		};
		std::vector<QAction*> actions;
		for ( const CollisionMenuEntry& entry : entries )
		{
			auto* action = collisionMenu->addAction( TriSoup_CollisionTypeName( entry.m_type ) );
			action->setCheckable( true );
			const char* commandName = entry.m_command;
			QObject::connect( action, &QAction::triggered, [commandName](){
				GlobalCommands_find( commandName ).m_callback();
			} );
			actions.push_back( action );
		}
		QObject::connect( collisionMenu, &QMenu::aboutToShow, [collisionMenu, actions, entries](){
			int current = -1;
			bool mixed = false;
			Scene_forEachSelectedTriSoupInstance( [&]( TriSoupInstance& instance ){
				if ( !instance.path().top().get().visible() ) {
					return;
				}
				TriSoup* triSoup = Node_getTriSoup( instance.path().top().get() );
				if ( triSoup == nullptr ) {
					return;
				}
				const int type = triSoup->CollisionType();
				if ( current < 0 ) {
					current = type;
				}
				else if ( type != current ) {
					mixed = true;
				}
			} );
			for ( std::size_t i = 0; i != actions.size(); ++i )
			{
				actions[i]->setChecked( !mixed && current >= 0 && entries[i].m_type == current );
			}
			collisionMenu->setTitle( ( current < 0 || mixed )
				? QStringLiteral( "Collision Type" )
				: QStringLiteral( "Collision Type (%1)" ).arg( TriSoup_CollisionTypeName( current ) ) );
		} );
	}
	menu->addSeparator();
	create_check_menu_item_with_mnemonic( menu, "Show triangles overlay", "TrisoupShowTrianglesOverlay" );
}
