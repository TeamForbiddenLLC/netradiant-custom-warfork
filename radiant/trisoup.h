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
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <vector>

#include "container/container.h"
#include "debugging/debugging.h"
#include "instancelib.h"
#include "math/aabb.h"
#include "math/frustum.h"
#include "math/plane.h"
#include "render.h"
#include "scenelib.h"
#include "selectionlib.h"
#include "shaderlib.h"
#include "signal/signalfwd.h"
#include "string/string.h"
#include "transformlib.h"

class TriSoupInstance;

// Collision type of a trisoup primitive, mirrored from makebsp's
// modelCategory_t (qbsp.h). The numeric values are persisted in trisoupDef's
// third flag int (the brushDef/patchDef "value" slot), so the ordering must
// stay append-only in both codebases. New trisoups default to Extrude; 0
// (MC_NONE) also covers unset/legacy values.
enum class TriSoupCollisionType : int
{
	None = 0,         // MC_NONE: render-only, no collision
	Object = 1,       // MC_OBJECT
	Wrap = 2,         // MC_WRAP
	Terrain = 3,      // MC_TERRAIN
	Extrude = 4,      // MC_EXTRUDE
	ObjectDetail = 5, // MC_OBJECTDETAIL
	WrapDetail = 6,   // MC_WRAPDETAIL
};

inline const char* TriSoup_CollisionTypeName( int collisionType ){
	switch ( static_cast<TriSoupCollisionType>( collisionType ) )
	{
	case TriSoupCollisionType::None: return "None";
	case TriSoupCollisionType::Object: return "Object";
	case TriSoupCollisionType::Wrap: return "Wrap";
	case TriSoupCollisionType::Terrain: return "Terrain";
	case TriSoupCollisionType::Extrude: return "Extrude";
	case TriSoupCollisionType::ObjectDetail: return "Object Detail";
	case TriSoupCollisionType::WrapDetail: return "Wrap Detail";
	}
	return "Unknown";
}

void TriSoup_addTextureChangedCallback( const SignalHandler& handler );
void TriSoup_textureChanged();

enum class ETriSoupPrefab
{
	Plane,
	Box,
};

// How a face's UVs were produced. The baked per-corner UVs are canonical;
// this metadata records how to regenerate new faces and which faces are stale.
enum class TriSoupUVMode : std::uint8_t
{
	Unset,
	PlanarFace,
	PlanarAxis,
	Atlas,
	Custom, // manually edited UVs: kept as-is by auto-UV regeneration/texture changes
};

struct TriSoupRenderVertex
{
	Vector3 m_position;
	Vector3 m_normal;
	TexCoord2f m_texcoord = TexCoord2f( 0, 0 );

	TriSoupRenderVertex(){
	}
	TriSoupRenderVertex( const Vector3& position, const Vector3& normal, const Vector2& texcoord = Vector2( 0, 0 ) ) :
		m_position( position ), m_normal( normal ), m_texcoord( texcoord.x(), texcoord.y() ){
	}
};

typedef std::vector<TriSoupRenderVertex> TriSoupRenderVertices;

using TriSoupId = std::uint32_t;

using TriSoupCreatedFaces = std::map<TriSoupId, std::vector<TriSoupId>>;
using TriSoupCreatedEdges = std::set<std::uint64_t>;

constexpr std::uint32_t c_trisoupPolygonFace = 0xffffffffu;
extern bool g_trisoupPolygonFaceMode;

struct TriSoupFace
{
	TriSoupId m_id;
	std::vector<TriSoupId> m_vertices;
	std::uint8_t m_diagonal;
	// One UV per loop corner (texture-repeat units). Empty means no UVs and
	// renders with the flat fallback colour. Invariant: either empty or
	// m_uvs.size() == m_vertices.size().
	std::vector<Vector2> m_uvs;
	TriSoupUVMode m_uvMode = TriSoupUVMode::Unset;
	std::uint8_t m_uvAxis = 0; // PlanarAxis: 0 = X, 1 = Y, 2 = Z
	float m_uvScaleU = 1.0f;
	float m_uvScaleV = 1.0f;
	// Explicit per-corner normals (unit length, parallel to m_vertices). Empty
	// means flat/auto: the renderer derives face normals from the geometry.
	// Invariant: either empty or m_normals.size() == m_vertices.size().
	std::vector<Vector3> m_normals;

	TriSoupFace( TriSoupId id, const std::vector<TriSoupId>& vertices, std::uint8_t diagonal = 0 ) :
		m_id( id ), m_vertices( vertices ), m_diagonal( diagonal ){
	}
	bool hasUVs() const {
		return !m_uvs.empty() && m_uvs.size() == m_vertices.size();
	}
	bool uvValid() const {
		return m_uvs.empty() || m_uvs.size() == m_vertices.size();
	}
	bool hasNormals() const {
		return !m_normals.empty() && m_normals.size() == m_vertices.size();
	}
	bool normalsValid() const {
		return m_normals.empty() || m_normals.size() == m_vertices.size();
	}
	void clearNormals(){
		m_normals.clear();
	}
	void clearUVs(){
		m_uvs.clear();
		m_uvMode = TriSoupUVMode::Unset;
		m_uvAxis = 0;
		m_uvScaleU = 1.0f;
		m_uvScaleV = 1.0f;
	}
};

// Plain mesh input for TriSoup::setMesh (editor-side model baking): a face is
// a loop of indices into the position array plus optional per-corner UVs and
// normals (empty arrays or arrays matching the loop size).
struct TriSoupMeshFaceInput
{
	std::vector<TriSoupId> m_vertices;
	std::vector<Vector2> m_uvs;
	std::vector<Vector3> m_normals;
};

struct TriSoupTriangle
{
	TriSoupId m_sourceFace;
	std::array<TriSoupId, 3> m_vertices;
	bool m_reversed;

	TriSoupTriangle( TriSoupId sourceFace, const std::array<TriSoupId, 3>& vertices, bool reversed = false ) :
		m_sourceFace( sourceFace ), m_vertices( vertices ), m_reversed( reversed ){
	}
};

struct TriSoupVertex
{
	TriSoupId m_id;
	Vector3 m_position;

	TriSoupVertex( TriSoupId id, const Vector3& position ) : m_id( id ), m_position( position ){
	}
};

struct TriSoupEdge
{
	TriSoupId m_first;
	TriSoupId m_second;
	bool m_tessellationOnly;

	TriSoupEdge( TriSoupId first, TriSoupId second, bool tessellationOnly = false ) :
		m_first( first ), m_second( second ), m_tessellationOnly( tessellationOnly ){
	}
};

struct TriSoupFaceCorner
{
	TriSoupId m_face;
	std::size_t m_corner;

	TriSoupFaceCorner( TriSoupId face, std::size_t corner ) : m_face( face ), m_corner( corner ){
	}
};

using TriSoupEdgeAdjacency = std::map<std::uint64_t, std::vector<TriSoupFaceCorner>>;

constexpr TriSoupId c_trisoupNewCutPoint = 0xffffffffu;

struct TriSoupCutEndpoint
{
	std::uint64_t m_edge;
	// Edge points measure t from the canonical edge direction: the endpoint
	// with the lower vertex ID is 0 and the higher one is 1. This keeps one
	// shared point on a shared edge consistent across incident faces.
	double m_t;
	TriSoupId m_existingVertex;

	TriSoupCutEndpoint() : m_edge( 0 ), m_t( 0 ), m_existingVertex( c_trisoupNewCutPoint ){
	}
	TriSoupCutEndpoint( std::uint64_t edge, double t ) : m_edge( edge ), m_t( t ), m_existingVertex( c_trisoupNewCutPoint ){
	}
	explicit TriSoupCutEndpoint( TriSoupId existingVertex ) : m_edge( 0 ), m_t( 0 ), m_existingVertex( existingVertex ){
	}
	bool isExistingVertex() const {
		return m_existingVertex != c_trisoupNewCutPoint;
	}
};

struct TriSoupCutSegment
{
	TriSoupId m_face;
	TriSoupCutEndpoint m_first;
	TriSoupCutEndpoint m_second;

	TriSoupCutSegment( TriSoupId face, const TriSoupCutEndpoint& first, const TriSoupCutEndpoint& second ) :
		m_face( face ), m_first( first ), m_second( second ){
	}
	TriSoupCutSegment( TriSoupId face, std::uint64_t firstEdge, double firstT, std::uint64_t secondEdge, double secondT ) :
		m_face( face ), m_first( firstEdge, firstT ), m_second( secondEdge, secondT ){
	}
};

// Maps a world-space plane into the local space of a trisoup instance,
// preserving which side is front. Vertices and topology are stored untransformed
// while the clipper plane is picked in world space.
bool TriSoup_worldPlaneToLocal( const Plane3& worldPlane, const Matrix4& localToWorld, Plane3& localPlane );

struct TriSoupPlaneSliceResult
{
	// For every cut face: the two children (which of them survives a clip is
	// reflected by m_removedFaces).
	TriSoupCreatedFaces m_createdFaces;
	// Clip only: faces removed from the trisoup. Contains both wholly-front
	// faces and the discarded front children of cut faces.
	std::set<TriSoupId> m_removedFaces;
	std::size_t m_cutFaces = 0;
	std::size_t m_removedFaceCount = 0;
	std::size_t m_removedVertexCount = 0;

	bool changed() const {
		return m_cutFaces != 0 || m_removedFaceCount != 0;
	}
};

inline std::uint64_t TriSoup_vertexKey( TriSoupId id ){
	return id;
}
inline std::uint64_t TriSoup_edgeKey( TriSoupId first, TriSoupId second ){
	if ( second < first ) {
		std::swap( first, second );
	}
	return ( std::uint64_t( first ) << 32 ) | second;
}
inline std::uint64_t TriSoup_faceKey( TriSoupId sourceFace, std::uint32_t triangle ){
	return ( std::uint64_t( sourceFace ) << 32 ) | triangle;
}
inline std::uint32_t TriSoup_keyHigh( std::uint64_t key ){
	return std::uint32_t( key >> 32 );
}
inline std::uint32_t TriSoup_keyLow( std::uint64_t key ){
	return std::uint32_t( key );
}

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
		gl().glTexCoordPointer( 2, GL_FLOAT, sizeof( TriSoupRenderVertex ), &m_vertices.front().m_texcoord );
		gl().glDrawArrays( GL_TRIANGLES, 0, GLsizei( m_vertices.size() ) );
	}
};

class TriSoup final :
	public MapImporter,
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
		SavedState( const std::vector<TriSoupVertex>& vertices,
			const std::vector<TriSoupFace>& faces,
			const std::vector<TriSoupTriangle>& triangles,
			TriSoupId nextId,
			const std::vector<RenderIndex>& indices,
			const CopiedString& shader,
			int contentFlags,
			int surfaceFlags,
			int collisionType ) :
			m_vertices( vertices ), m_faces( faces ), m_triangles( triangles ), m_nextId( nextId ), m_indices( indices ),
			m_shader( shader ), m_contentFlags( contentFlags ), m_surfaceFlags( surfaceFlags ), m_collisionType( collisionType ){
		}

		void release() override {
			delete this;
		}

		std::vector<TriSoupVertex> m_vertices;
		std::vector<TriSoupFace> m_faces;
		std::vector<TriSoupTriangle> m_triangles;
		TriSoupId m_nextId;
		std::vector<RenderIndex> m_indices;
		CopiedString m_shader;
		int m_contentFlags;
		int m_surfaceFlags;
		int m_collisionType;
	};

	scene::Node* m_node;
	Callback<void()> m_evaluateTransform;
	Callback<void()> m_boundsChanged;

	InstanceCounter m_instanceCounter;
	UndoObserver* m_undoable_observer;
	MapFile* m_map;

	bool m_transformChanged;

	std::vector<TriSoupVertex> m_vertices;
	std::vector<TriSoupVertex> m_verticesTransformed;
	std::map<TriSoupId, std::size_t> m_vertexIndices;
	std::vector<TriSoupFace> m_faces;
	std::map<TriSoupId, std::size_t> m_faceIndices;
	std::vector<TriSoupTriangle> m_triangles;
	std::vector<TriSoupTriangle> m_trianglesTransformed;
	std::map<TriSoupId, std::vector<std::size_t>> m_faceTriangles;
	TriSoupId m_nextId = 0;
	std::vector<RenderIndex> m_indices;
	std::vector<RenderIndex> m_indicesTransformed;
	std::vector<TriSoupEdge> m_edges;
	TriSoupEdgeAdjacency m_edgeAdjacency;
	TriSoupRenderVertices m_renderVertices;
	TriSoupRenderVertices m_renderTexturedVertices;
	TriSoupRenderVertices m_renderFlatVertices;
	std::vector<RenderIndex> m_selectionIndices;
	RenderablePointVector m_render_polygonWireframe;
	AABB m_aabb_local;
	RenderableTriSoup m_renderable;
	RenderableTriSoup m_renderableTextured;
	CopiedString m_shader;
	Shader* m_state;
	// Same three integers as brushDef face flags (contents, surface, value).
	// trisoupDef will persist all three; the third slot holds the collision
	// type (TriSoupCollisionType) instead of a shader value. New primitives
	// default to Extrude.
	int m_contentFlags = 0;
	int m_surfaceFlags = 0;
	int m_collisionType = static_cast<int>( TriSoupCollisionType::Extrude );

	void captureShader(){
		m_state = GlobalShaderCache().capture( m_shader.c_str() );
	}
	void releaseShader(){
		GlobalShaderCache().release( m_shader.c_str() );
	}
	// Changes the shader without touching the undo system (ctor, undo restore).
	void assignShader( const char* name ){
		ASSERT_NOTNULL( name );
		if ( shader_equal( m_shader.c_str(), name ) ) {
			return;
		}
		const bool attached = m_instanceCounter.m_count != 0;
		if ( attached && m_state != 0 ) {
			m_state->decrementUsed();
		}
		releaseShader();
		m_shader = name;
		captureShader();
		if ( attached && m_state != 0 ) {
			m_state->incrementUsed();
		}
	}
	// Texture dimensions of the primitive's shader; fallback 64x64.
	void planarTextureSize( double& width, double& height ) const;

public:
	STRING_CONSTANT( Name, "TriSoup" );

	static Shader* m_state_fill;
	static Shader* m_state_wire;
	static Shader* m_state_point;
	static Shader* m_state_bigpoint;
	static Shader* m_state_facewire;
	static Shader* m_state_cutline;
	static Shader* m_state_clip_discard;
	static Shader* m_state_highlight;

	TriSoup( scene::Node& node, const Callback<void()>& evaluateTransform, const Callback<void()>& boundsChanged ) :
		m_node( &node ),
		m_evaluateTransform( evaluateTransform ),
		m_boundsChanged( boundsChanged ),
		m_undoable_observer( 0 ),
		m_map( 0 ),
		m_transformChanged( false ),
		m_render_polygonWireframe( GL_LINES ),
		m_renderable( m_renderFlatVertices ),
		m_renderableTextured( m_renderTexturedVertices ),
		m_shader( texdef_name_default() ),
		m_state( 0 ){
		captureShader();
	}
	TriSoup( const TriSoup& other, scene::Node& node, const Callback<void()>& evaluateTransform, const Callback<void()>& boundsChanged ) :
		m_node( &node ),
		m_evaluateTransform( evaluateTransform ),
		m_boundsChanged( boundsChanged ),
		m_undoable_observer( 0 ),
		m_map( 0 ),
		m_transformChanged( false ),
		m_vertices( other.m_vertices ),
		m_vertexIndices( other.m_vertexIndices ),
		m_faces( other.m_faces ),
		m_faceIndices( other.m_faceIndices ),
		m_triangles( other.m_triangles ),
		m_faceTriangles( other.m_faceTriangles ),
		m_nextId( other.m_nextId ),
		m_indices( other.m_indices ),
		m_render_polygonWireframe( GL_LINES ),
		m_renderable( m_renderFlatVertices ),
		m_renderableTextured( m_renderTexturedVertices ),
		m_shader( other.m_shader ),
		m_state( 0 ),
		m_contentFlags( other.m_contentFlags ),
		m_surfaceFlags( other.m_surfaceFlags ),
		m_collisionType( other.m_collisionType ){
		captureShader();
		rebuildEdges();
		revertTransform();
		UpdateCachedData();
	}
	~TriSoup(){
		releaseShader();
		m_state = 0;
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
	void rebuildVertexLookup(){
		m_vertexIndices.clear();
		for ( std::size_t i = 0; i != m_vertices.size(); ++i )
		{
			m_vertexIndices.emplace( m_vertices[i].m_id, i );
		}
	}
	void rebuildTriangleLookup();
	void rebuildEdges();
	void topologyChanged(){
		rebuildVertexLookup();
		rebuildEdges();
		for ( auto *observer : m_observers )
		{
			observer->topologyChanged();
		}
	}

	std::size_t vertexCount() const {
		return m_vertices.size();
	}
	TriSoupId vertexId( std::size_t index ) const {
		return m_vertices[index].m_id;
	}
	Vector3& vertexTransformed( TriSoupId id ){
		return m_verticesTransformed[m_vertexIndices.at( id )].m_position;
	}
	const Vector3& vertexTransformed( TriSoupId id ) const {
		return m_verticesTransformed[m_vertexIndices.at( id )].m_position;
	}
	std::size_t edgeCount() const {
		return m_edges.size();
	}
	const TriSoupEdge& edge( std::size_t index ) const {
		return m_edges[index];
	}
	const std::vector<TriSoupFaceCorner>* edgeAdjacency( std::uint64_t key ) const {
		const auto found = m_edgeAdjacency.find( key );
		return found != m_edgeAdjacency.end() ? &found->second : nullptr;
	}
	bool edgeIsTessellationOnly( std::uint64_t key ) const {
		for ( const auto& edge : m_edges )
		{
			if ( TriSoup_edgeKey( edge.m_first, edge.m_second ) == key ) {
				return edge.m_tessellationOnly;
			}
		}
		return false;
	}
	std::size_t polygonCount() const {
		return m_faces.size();
	}
	const TriSoupFace& polygon( std::size_t index ) const {
		return m_faces[index];
	}
	const TriSoupFace& polygon( TriSoupId id ) const {
		return m_faces[m_faceIndices.at( id )];
	}
	// Manual per-surface UV edit: replaces one polygon's corner UVs and marks the
	// face as manually edited (Custom) so auto-UV regeneration/texture changes
	// leave it alone. Caller refreshes with refreshUVData()/undoSave().
	bool setPolygonUVs( std::size_t index, const std::vector<Vector2>& uvs ){
		if ( index >= m_faces.size() ) {
			return false;
		}
		TriSoupFace& face = m_faces[index];
		if ( uvs.size() != face.m_vertices.size() ) {
			return false;
		}
		face.m_uvs = uvs;
		face.m_uvMode = TriSoupUVMode::Custom;
		face.m_uvAxis = 0;
		face.m_uvScaleU = 1.0f;
		face.m_uvScaleV = 1.0f;
		return true;
	}
	// Replaces one polygon's explicit per-corner normals (normalized). An empty
	// array clears explicit normals (flat/face-normal fallback). Caller
	// refreshes with refreshUVData()/undoSave().
	bool setPolygonNormals( std::size_t index, const std::vector<Vector3>& normals ){
		if ( index >= m_faces.size() ) {
			return false;
		}
		TriSoupFace& face = m_faces[index];
		if ( normals.empty() ) {
			face.m_normals.clear();
			return true;
		}
		if ( normals.size() != face.m_vertices.size() ) {
			return false;
		}
		std::vector<Vector3> normalized;
		normalized.reserve( normals.size() );
		for ( const Vector3& normal : normals )
		{
			if ( vector3_length_squared( normal ) <= 1e-18 ) {
				return false;
			}
			Vector3 unit = normal;
			vector3_normalise( unit );
			normalized.push_back( unit );
		}
		face.m_normals = std::move( normalized );
		return true;
	}
	// Normal of a face's rendered winding (unit length). Uses the derived
	// render normals (reversed triangle cross products), matching what flat
	// shading displays. Returns false for missing/degenerate faces.
	bool computeFaceNormal( TriSoupId faceId, Vector3& normal ) const;
	// Sets every corner of the selected faces to the face normal. Empty
	// faceIds selects all faces. Returns the number of faces whose normals
	// changed (dryRun only counts).
	std::size_t setNormalsToFace( const std::set<TriSoupId>& faceIds, bool dryRun = false );
	// Averages geometric face normals among the selected faces that share each
	// mesh vertex (Maya-style Average Normals): unweighted normalized sum of
	// the selected faces' normals at each vertex; faces outside the selection
	// are untouched. Empty faceIds selects all faces. Returns the number of
	// faces whose normals changed (dryRun only counts).
	std::size_t averageNormals( const std::set<TriSoupId>& faceIds, bool dryRun = false );
	const std::vector<TriSoupId>& polygonLoop( TriSoupId id ) const {
		return polygon( id ).m_vertices;
	}
	std::size_t triangleCount( TriSoupId sourceFace ) const {
		const auto found = m_faceTriangles.find( sourceFace );
		return found != m_faceTriangles.end() ? found->second.size() : 0;
	}
	std::size_t triangleIndex( TriSoupId sourceFace, std::size_t localTriangle ) const {
		return m_faceTriangles.at( sourceFace )[localTriangle];
	}
	std::size_t faceCount() const {
		return m_indices.size() / 3;
	}
	const TriSoupTriangle& triangle( std::size_t index ) const {
		return m_triangles[index];
	}
	bool flipFaceDiagonal( TriSoupId faceId );
	std::size_t deleteFaces( const std::set<TriSoupId>& faceIds );
	std::size_t subdivideFaces( const std::set<TriSoupId>& faceIds, TriSoupCreatedFaces& createdFaces );
	std::size_t extrudeBoundaryEdges( const std::set<std::uint64_t>& edgeKeys, TriSoupCreatedEdges& createdEdges, float offset );
	std::size_t extrudeFaces( const std::set<TriSoupId>& faceIds, float offset );
	std::size_t fillEdges( const std::set<std::uint64_t>& edgeKeys );
	std::size_t mergeVertices( const std::set<TriSoupId>& vertexIds );
	// Weld every cluster of vertices closer than `tolerance` into its lowest-ID
	// member, placed at the cluster's averaged position. Reuses the Merge
	// Vertices loop re-pointing and cleanup. `mergedInto` receives removed ID
	// -> survivor for selection remapping. Returns the number of removed
	// vertices, or 0 without changing anything when the merge would be invalid.
	std::size_t weldVertices( float tolerance, std::map<TriSoupId, TriSoupId>& mergedInto );
	// Remove vertices that no polygon face references.
	std::size_t deleteUnusedVertices();
	bool hasCoincidentVertices( float tolerance ) const;
	bool hasUnusedVertices() const;
	// Shared planning/apply core for mergeVertices and weldVertices.
	std::size_t applyVertexMerge( const std::map<TriSoupId, TriSoupId>& replacements,
	                              const std::map<TriSoupId, Vector3>& survivorPositions,
	                              const std::set<TriSoupId>& removedVertices );
	std::size_t splitFaces( const std::vector<TriSoupCutSegment>& segments, TriSoupCreatedFaces& createdFaces, TriSoupCreatedEdges& createdEdges, bool dryRun = false );
	// Clipper plane slicing, in the trisoup's local space (see
	// TriSoup_worldPlaneToLocal). `split` keeps both sides; clip (!split) keeps
	// the back/on plane side and removes the front side, matching brush
	// clipping. Saves one undo state only when geometry changes. Returns false
	// when the plane is invalid or a cut would leave an unsupported result; no
	// geometry or undo state is changed in that case.
	bool sliceByPlane( const Plane3& plane, bool split, TriSoupPlaneSliceResult& result );
	// Read-only plane/surface intersection segments for the clipper preview.
	void planeIntersectionSegments( const Plane3& plane, std::vector<std::pair<Vector3, Vector3>>& segments ) const;
	// Read-only preview of the geometry the clipper's trim (clip) would discard:
	// triangles covering the front side of every cut or wholly-front face, plus
	// the clipped polygons' boundary loops (red outline in 2D and camera views).
	void planeTrimPreview( const Plane3& plane, std::vector<Vector3>& discardTriangles, std::vector<std::pair<Vector3, Vector3>>& discardOutline ) const;
	RenderIndex faceIndex( std::size_t face, std::size_t corner ) const {
		return m_indicesTransformed[face * 3 + corner];
	}
	void updateTriangleIndices( std::size_t triangle ){
		const TriSoupTriangle& source = m_trianglesTransformed[triangle];
		m_indicesTransformed[triangle * 3] = source.m_vertices[0];
		m_indicesTransformed[triangle * 3 + 1] = source.m_vertices[source.m_reversed ? 2 : 1];
		m_indicesTransformed[triangle * 3 + 2] = source.m_vertices[source.m_reversed ? 1 : 2];
	}
	void toggleTriangleReversed( std::size_t triangle ){
		m_trianglesTransformed[triangle].m_reversed = !m_trianglesTransformed[triangle].m_reversed;
		updateTriangleIndices( triangle );
	}

	void instanceAttach( const scene::Path& path ){
		if ( ++m_instanceCounter.m_count == 1 ) {
			if ( m_state != 0 ) {
				m_state->incrementUsed();
			}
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
			if ( m_state != 0 ) {
				m_state->decrementUsed();
			}
		}
	}

	// Sets the initial material on a freshly created node without an undo snapshot.
	void initShader( const char* name ){
		if ( name != nullptr && !string_empty( name ) ) {
			assignShader( name );
		}
	}
	const char* GetShader() const {
		return m_shader.c_str();
	}
	int ContentFlags() const {
		return m_contentFlags;
	}
	int SurfaceFlags() const {
		return m_surfaceFlags;
	}
	int CollisionType() const {
		return m_collisionType;
	}
	bool IsNonsolid() const {
		return m_collisionType == static_cast<int>( TriSoupCollisionType::None );
	}
	// Sets the primitive's map flags (content, surface, collision type). No-op
	// when unchanged so callers do not create empty undo entries; undoable and
	// in-memory only until trisoupDef serialization exists.
	void SetFlags( int contentFlags, int surfaceFlags, int collisionType ){
		if ( m_contentFlags == contentFlags && m_surfaceFlags == surfaceFlags && m_collisionType == collisionType ) {
			return;
		}
		undoSave();
		m_contentFlags = contentFlags;
		m_surfaceFlags = surfaceFlags;
		m_collisionType = collisionType;
		TriSoup_textureChanged();
		SceneChangeNotify();
	}
	void SetShader( const char* name ){
		ASSERT_NOTNULL( name );
		if ( shader_equal( m_shader.c_str(), name ) ) {
			return;
		}
		undoSave();
		assignShader( name );
		refreshPlanarUVsForTextureChange();
		TriSoup_textureChanged();
		SceneChangeNotify();
	}
	Shader* getShaderState() const {
		return m_state;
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

	// trisoupDef map serialization (see docs/extended-map-specs/trisoupDef.md).
	bool importTokens( Tokeniser& tokeniser ) override;
	void exportTokens( TokenWriter& writer ) const override;
	void exportXML( XMLImporter& importer ) override {
	}

	void render_solid( Renderer& renderer, const VolumeTest& volume, const Matrix4& localToWorld, bool selected ) const {
		const bool polygonMode = g_trisoupPolygonFaceMode;
		if ( polygonMode ) {
			// The generic selected-primitive overlay would draw the derived-triangle
			// diagonals; polygon mode explicitly shows face boundaries instead.
			renderer.Highlight( Renderer::ePrimitive, false );
			renderer.Highlight( Renderer::eFace, false );
		}
		if ( m_state != 0 && !m_renderTexturedVertices.empty() ) {
			renderer.SetState( m_state, Renderer::eFullMaterials );
			renderer.addRenderable( m_renderableTextured, localToWorld );
		}
		if ( !m_renderFlatVertices.empty() ) {
			renderer.SetState( m_state_fill, Renderer::eFullMaterials );
			renderer.addRenderable( m_renderable, localToWorld );
		}
		if ( polygonMode && selected ) {
			renderer.SetState( m_state_wire, Renderer::eWireframeOnly );
			renderer.SetState( m_state_wire, Renderer::eFullMaterials );
			if ( !m_render_polygonWireframe.empty() ) {
				renderer.Highlight( Renderer::ePrimitiveWire );
				renderer.addRenderable( m_render_polygonWireframe, localToWorld );
				renderer.Highlight( Renderer::ePrimitiveWire, false );
			}
		}
	}
	void render_wireframe( Renderer& renderer, const VolumeTest& volume, const Matrix4& localToWorld ) const {
		renderer.SetState( m_state_wire, Renderer::eWireframeOnly );
		renderer.SetState( m_state_wire, Renderer::eFullMaterials );
		if ( g_trisoupPolygonFaceMode ) {
			if ( !m_render_polygonWireframe.empty() ) {
				renderer.addRenderable( m_render_polygonWireframe, localToWorld );
			}
		}
		else
		{
			if ( !m_renderTexturedVertices.empty() ) {
				renderer.addRenderable( m_renderableTextured, localToWorld );
			}
			if ( !m_renderFlatVertices.empty() ) {
				renderer.addRenderable( m_renderable, localToWorld );
			}
		}
	}

	void testSelect( Selector& selector, SelectionTest& test ){
		if ( m_renderVertices.empty() ) {
			return;
		}

		SelectionIntersection best;
		test.TestTriangles(
			VertexPointer( reinterpret_cast<VertexPointer::pointer>( &m_renderVertices.front().m_position ), sizeof( TriSoupRenderVertex ) ),
			IndexPointer( m_selectionIndices.data(), m_selectionIndices.size() ),
			best );
		if ( best.valid() ) {
			selector.addIntersection( best );
		}
	}

	void transform( const Matrix4& matrix ){
		for ( auto& vertex : m_verticesTransformed )
		{
			matrix4_transform_point( matrix, vertex.m_position );
		}

		if ( matrix4_handedness( matrix ) == MATRIX4_LEFTHANDED ) {
			for ( std::size_t i = 0; i != m_trianglesTransformed.size(); ++i )
			{
				toggleTriangleReversed( i );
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
		m_trianglesTransformed = m_triangles;
		m_indicesTransformed = m_indices;
	}
	void freezeTransform(){
		undoSave();
		evaluateTransform();
		m_vertices = m_verticesTransformed;
		m_triangles = m_trianglesTransformed;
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
			vector3_snap( vertex.m_position, snap );
		}
		geometryChanged();
	}
	void snapVertices( const std::set<TriSoupId>& vertexIds, float snap ){
		if ( vertexIds.empty() ) {
			return;
		}

		undoSave();
		bool changed = false;
		for ( const TriSoupId id : vertexIds )
		{
			const auto found = m_vertexIndices.find( id );
			if ( found != m_vertexIndices.end() ) {
				vector3_snap( m_vertices[found->second].m_position, snap );
				changed = true;
			}
		}
		if ( changed ) {
			geometryChanged();
		}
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
		return new SavedState( m_vertices, m_faces, m_triangles, m_nextId, m_indices, m_shader,
			m_contentFlags, m_surfaceFlags, m_collisionType );
	}
	void importState( const UndoMemento* state ) override {
		undoSave();

		const SavedState& other = *static_cast<const SavedState*>( state );
		const bool shaderChanged = !shader_equal( m_shader.c_str(), other.m_shader.c_str() );
		assignShader( other.m_shader.c_str() );
		m_vertices = other.m_vertices;
		m_faces = other.m_faces;
		m_triangles = other.m_triangles;
		m_nextId = other.m_nextId;
		m_indices = other.m_indices;
		m_contentFlags = other.m_contentFlags;
		m_surfaceFlags = other.m_surfaceFlags;
		m_collisionType = other.m_collisionType;
		rebuildVertexLookup();
		rebuildTriangleLookup();
		rebuildEdges();
		topologyChanged();
		geometryChanged();
		(void)shaderChanged;
		// Undo/redo can restore UVs as well as the shader; refresh the Surface Inspector.
		TriSoup_textureChanged();
	}

	void constructPrefab( const AABB& aabb, ETriSoupPrefab prefab, int axis );
	// Replaces the whole mesh from plain arrays (used by editor-side model
	// baking). Positions are stored in the trisoup's local space; faces
	// reference indices into them. IDs are assigned sequentially (vertices
	// 0..V-1, faces V..V+F-1). Faces with UVs are marked Custom; without UVs
	// Unset. Explicit corner normals are stored when provided (normalized).
	// Caller owns undo/selection and room placement.
	void setMesh( const std::vector<Vector3>& positions,
	              const std::vector<TriSoupMeshFaceInput>& faces,
	              const char* shaderName,
	              int contentFlags, int surfaceFlags, int collisionType );
	void tessellate();
	TriSoupId createEdgePoint( TriSoupId first, TriSoupId second, double t, std::map<std::uint64_t, TriSoupId>& pointIds );
	Vector3 renderedFaceNormal( TriSoupId faceId ) const;
	typedef std::map<TriSoupId, std::vector<bool>> TriSoupWindingOverrides;
	TriSoupWindingOverrides captureWindingOverrides() const;
	void tessellatePreservingWinding( const TriSoupWindingOverrides& oldReversedByFace,
	                                 const std::map<TriSoupId, bool>& newFaceReversed );
	void UpdateCachedData();

	// --- Planar UV generation -------------------------------------------------
	struct UVGeneratorSettings
	{
		TriSoupUVMode mode = TriSoupUVMode::Unset;
		std::uint8_t axis = 0; // PlanarAxis: 0=X, 1=Y, 2=Z, 0xFF=dominant normal axis per face
		float scaleU = 1.0f;
		float scaleV = 1.0f;
	};
	// Computes planar UVs for `face` from its current loop, generator metadata
	// (PlanarFace basis or PlanarAxis projection) and the primitive's texture
	// size/default scale. Returns false for degenerate zero-area faces or
	// missing vertices.
	bool computePlanarFaceUVs( const TriSoupFace& face, std::vector<Vector2>& uvs ) const;
	// Computes and stores face-aligned planar UVs for `face`. Returns false
	// (and clears UVs + metadata) for degenerate faces or missing vertices.
	bool applyPlanarFaceUVToFace( TriSoupFace& face );
	// Regenerates PlanarFace UVs for every face (scale multipliers over the
	// default texture scale). With dryRun only counts faces whose UVs/metadata
	// would change. Apply refreshes cached render data.
	std::size_t generatePlanarFaceUVs( bool dryRun = false, float scaleU = 1.0f, float scaleV = 1.0f );
	// Regenerates world-axis planar UVs. `axis`: -1 = dominant normal axis per
	// face, 0/1/2 = explicit X/Y/Z projection axis.
	std::size_t generatePlanarAxisUVs( bool dryRun, int axis, float scaleU = 1.0f, float scaleV = 1.0f );
	// Generator settings for faces newly created by topology operations:
	// inherits the primitive's planar mode (PlanarFace or PlanarAxis with
	// dominant axis selection) unless every existing face is Atlas-mapped
	// (then new geometry is stale/unset).
	UVGeneratorSettings defaultNewFaceUVSettings() const;
	// Assigns planar UVs (or clears UVs for Unset/Atlas) on a newly created face.
	void applyUVSettingsToFace( TriSoupFace& face, const UVGeneratorSettings& settings ) const;
	// Rebuild cached render data after UV-only changes.
	void refreshUVData();
	// Face-aligned/world-axis planar UVs depend on the texture's pixel size;
	// regenerate them for planar-mapped faces when the shader changes.
	void refreshPlanarUVsForTextureChange();
};

class TriSoupVertexInstance
{
	TriSoup& m_triSoup;
	TriSoupId m_id;
public:
	ObservedSelectable m_selectable;

	TriSoupVertexInstance( TriSoup& triSoup, TriSoupId id, const SelectionChangeCallback& observer ) :
		m_triSoup( triSoup ), m_id( id ), m_selectable( observer ){
	}

	TriSoupId id() const {
		return m_id;
	}
	Vector3 getVertex() const {
		return m_triSoup.vertexTransformed( m_id );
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
	TriSoupId m_first;
	TriSoupId m_second;
public:
	ObservedSelectable m_selectable;

	TriSoupEdgeInstance( TriSoup& triSoup, TriSoupId first, TriSoupId second, const SelectionChangeCallback& observer ) :
		m_triSoup( triSoup ), m_first( first ), m_second( second ), m_selectable( observer ){
	}

	std::uint64_t key() const {
		return TriSoup_edgeKey( m_first, m_second );
	}
	TriSoupId first() const {
		return m_first;
	}
	TriSoupId second() const {
		return m_second;
	}
	void getEndpoints( Vector3& first, Vector3& second ) const {
		first = m_triSoup.vertexTransformed( m_first );
		second = m_triSoup.vertexTransformed( m_second );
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
	TriSoupId m_sourceFace;
	std::uint32_t m_triangle;
public:
	ObservedSelectable m_selectable;

	TriSoupFaceInstance( TriSoup& triSoup, TriSoupId sourceFace, std::uint32_t triangle, const SelectionChangeCallback& observer ) :
		m_triSoup( triSoup ), m_sourceFace( sourceFace ), m_triangle( triangle ), m_selectable( observer ){
	}

	TriSoupId sourceFace() const {
		return m_sourceFace;
	}
	std::uint32_t triangle() const {
		return m_triangle;
	}
	std::uint64_t key() const {
		return TriSoup_faceKey( m_sourceFace, m_triangle );
	}
	void getPoints( Vector3 points[3] ) const {
		const std::size_t triangle = m_triSoup.triangleIndex( m_sourceFace, m_triangle );
		for ( std::size_t corner = 0; corner != 3; ++corner )
		{
			points[corner] = m_triSoup.vertexTransformed( m_triSoup.faceIndex( triangle, corner ) );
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

class TriSoupPolygonFaceInstance
{
	TriSoup& m_triSoup;
	TriSoupId m_face;
public:
	ObservedSelectable m_selectable;

	TriSoupPolygonFaceInstance( TriSoup& triSoup, TriSoupId face, const SelectionChangeCallback& observer ) :
		m_triSoup( triSoup ), m_face( face ), m_selectable( observer ){
	}

	TriSoupId face() const {
		return m_face;
	}
	std::uint64_t key() const {
		return TriSoup_faceKey( m_face, c_trisoupPolygonFace );
	}
	std::vector<Vector3> getLoopPoints() const {
		std::vector<Vector3> points;
		const auto& loop = m_triSoup.polygonLoop( m_face );
		points.reserve( loop.size() );
		for ( const TriSoupId id : loop )
		{
			points.push_back( m_triSoup.vertexTransformed( id ) );
		}
		return points;
	}
	Vector3 getCentroid() const {
		const auto points = getLoopPoints();
		Vector3 centroid( 0, 0, 0 );
		for ( const auto& point : points )
		{
			vector3_add( centroid, point );
		}
		return points.empty() ? centroid : vector3_scaled( centroid, 1.0 / points.size() );
	}
	void testSelect( Selector& selector, SelectionTest& test ){
		SelectionIntersection best;
		for ( std::size_t triangle = 0; triangle != m_triSoup.triangleCount( m_face ); ++triangle )
		{
			const std::size_t index = m_triSoup.triangleIndex( m_face, triangle );
			Vector3 points[3];
			for ( std::size_t corner = 0; corner != 3; ++corner )
			{
				points[corner] = m_triSoup.vertexTransformed( m_triSoup.faceIndex( index, corner ) );
			}
			const IndexPointer::index_type indices[3] = { 0, 1, 2 };
			test.TestTriangles(
				VertexPointer( reinterpret_cast<VertexPointer::pointer>( points ), sizeof( Vector3 ) ),
				IndexPointer( indices, 3 ), best );
		}
		if ( best.valid() ) {
			Selector_add( selector, m_selectable, best );
		}
	}
	void gatherComponentsHighlight( std::vector<std::vector<Vector3>>& polygons, SelectionIntersection& intersection, SelectionTest& test ) const {
		for ( std::size_t triangle = 0; triangle != m_triSoup.triangleCount( m_face ); ++triangle )
		{
			const std::size_t index = m_triSoup.triangleIndex( m_face, triangle );
			Vector3 points[3];
			for ( std::size_t corner = 0; corner != 3; ++corner )
			{
				points[corner] = m_triSoup.vertexTransformed( m_triSoup.faceIndex( index, corner ) );
			}
			const IndexPointer::index_type indices[3] = { 0, 1, 2 };
			SelectionIntersection best;
			test.TestTriangles(
				VertexPointer( reinterpret_cast<VertexPointer::pointer>( points ), sizeof( Vector3 ) ),
				IndexPointer( indices, 3 ), best );
			if ( SelectionIntersection_closer( best, intersection ) ) {
				intersection = best;
				polygons.clear();
				polygons.push_back( getLoopPoints() );
			}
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
	public ComponentPivotable,
	public ComponentSnappable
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
			InstanceStaticCast<TriSoupInstance, ComponentSnappable>::install( m_casts );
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
	typedef std::vector<TriSoupPolygonFaceInstance> PolygonFaceInstances;
	PolygonFaceInstances m_polygonFaceInstances;
	std::map<std::uint64_t, std::size_t> m_vertexInstanceIndices;
	std::map<std::uint64_t, std::size_t> m_edgeInstanceIndices;
	std::map<std::uint64_t, std::size_t> m_faceInstanceIndices;
	std::map<std::uint64_t, std::size_t> m_polygonFaceInstanceIndices;
	ObservedSelectable m_selectable;
	mutable RenderablePointVector m_render_vertices;
	mutable RenderablePointVector m_render_edges;
	mutable RenderablePointVector m_render_faces;
	mutable RenderablePointVector m_render_polygon_faces;
	mutable RenderablePointVector m_render_selected;
	mutable RenderablePointVector m_render_selected_edges;
	mutable RenderablePointVector m_render_selected_faces;
	mutable RenderablePointVector m_render_selected_face_lines;
	mutable RenderablePointVector m_render_selected_polygon_faces;
	mutable RenderablePointVector m_render_selected_polygon_face_lines;
	mutable RenderablePointVector m_render_clip_plane;
	mutable RenderablePointVector m_render_clip_discard;
	mutable RenderablePointVector m_render_clip_discard_lines;
	Plane3 m_clip_plane;
	bool m_has_clip_plane;
	mutable bool m_clip_plane_dirty;
	mutable bool m_componentGeometryDirty;
	mutable bool m_componentSelectionDirty;
	mutable bool m_lastPolygonFaceMode = true;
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
		m_render_polygon_faces( GL_POINTS ),
		m_render_selected( GL_POINTS ),
		m_render_selected_edges( GL_LINES ),
		m_render_selected_faces( GL_TRIANGLES ),
		m_render_selected_face_lines( GL_LINES ),
		m_render_selected_polygon_faces( GL_TRIANGLES ),
		m_render_selected_polygon_face_lines( GL_LINES ),
		m_render_clip_plane( GL_LINES ),
		m_render_clip_discard( GL_TRIANGLES ),
		m_render_clip_discard_lines( GL_LINES ),
		m_clip_plane( 0, 0, 0, 0 ),
		m_has_clip_plane( false ),
		m_clip_plane_dirty( true ),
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
		m_vertexInstanceIndices.clear();
		m_vertexInstances.clear();
		m_vertexInstances.reserve( m_triSoup.vertexCount() );
		for ( std::size_t i = 0; i != m_triSoup.vertexCount(); ++i )
		{
			m_vertexInstances.emplace_back( m_triSoup, m_triSoup.vertexId( i ), SelectedChangedComponentCaller( *this ) );
			m_vertexInstanceIndices.emplace( m_vertexInstances.back().id(), i );
		}
		m_edgeInstanceIndices.clear();
		m_edgeInstances.clear();
		m_edgeInstances.reserve( m_triSoup.edgeCount() );
		for ( std::size_t i = 0; i != m_triSoup.edgeCount(); ++i )
		{
			const TriSoupEdge& edge = m_triSoup.edge( i );
			m_edgeInstances.emplace_back( m_triSoup, edge.m_first, edge.m_second, SelectedChangedComponentCaller( *this ) );
			m_edgeInstanceIndices.emplace( m_edgeInstances.back().key(), i );
		}
		m_faceInstanceIndices.clear();
		m_faceInstances.clear();
		m_faceInstances.reserve( m_triSoup.faceCount() );
		for ( std::size_t face = 0; face != m_triSoup.polygonCount(); ++face )
		{
			const TriSoupId sourceFace = m_triSoup.polygon( face ).m_id;
			for ( std::uint32_t triangle = 0; triangle != m_triSoup.triangleCount( sourceFace ); ++triangle )
			{
				m_faceInstances.emplace_back( m_triSoup, sourceFace, triangle, SelectedChangedComponentCaller( *this ) );
				m_faceInstanceIndices.emplace( m_faceInstances.back().key(), m_faceInstances.size() - 1 );
			}
		}
		m_polygonFaceInstanceIndices.clear();
		m_polygonFaceInstances.clear();
		m_polygonFaceInstances.reserve( m_triSoup.polygonCount() );
		for ( std::size_t face = 0; face != m_triSoup.polygonCount(); ++face )
		{
			const TriSoupId sourceFace = m_triSoup.polygon( face ).m_id;
			m_polygonFaceInstances.emplace_back( m_triSoup, sourceFace, SelectedChangedComponentCaller( *this ) );
			m_polygonFaceInstanceIndices.emplace( m_polygonFaceInstances.back().key(), face );
		}
		m_componentGeometryDirty = true;
		m_componentSelectionDirty = true;
		m_clip_plane_dirty = true;
	}
	void geometryChanged() override {
		m_componentGeometryDirty = true;
		m_componentSelectionDirty = true; // selected overlays also contain positions
		m_clip_plane_dirty = true;
	}

	void setClipPlane( const Plane3& plane ){
		m_clip_plane = plane;
		m_has_clip_plane = plane3_valid( plane );
		m_clip_plane_dirty = true;
	}

	void updateClipPlaneRenderable() const {
		if ( !m_clip_plane_dirty ) {
			return;
		}
		m_clip_plane_dirty = false;
		m_render_clip_plane.clear();
		m_render_clip_discard.clear();
		m_render_clip_discard_lines.clear();
		if ( !m_has_clip_plane ) {
			return;
		}
		Plane3 localPlane;
		if ( !TriSoup_worldPlaneToLocal( m_clip_plane, localToWorld(), localPlane ) ) {
			return;
		}
		std::vector<std::pair<Vector3, Vector3>> segments;
		m_triSoup.planeIntersectionSegments( localPlane, segments );
		m_render_clip_plane.reserve( segments.size() * 2 );
		for ( const auto& segment : segments )
		{
			m_render_clip_plane.push_back( PointVertex( vertex3f_for_vector3( segment.first ) ) );
			m_render_clip_plane.push_back( PointVertex( vertex3f_for_vector3( segment.second ) ) );
		}
		const Colour4b discardFill( 255, 64, 48, 96 );
		const Colour4b discardLine( 255, 86, 64, 255 );
		std::vector<Vector3> discardTriangles;
		std::vector<std::pair<Vector3, Vector3>> discardOutline;
		m_triSoup.planeTrimPreview( localPlane, discardTriangles, discardOutline );
		m_render_clip_discard.reserve( discardTriangles.size() );
		for ( const Vector3& point : discardTriangles )
		{
			m_render_clip_discard.push_back( PointVertex( vertex3f_for_vector3( point ), discardFill ) );
		}
		m_render_clip_discard_lines.reserve( discardOutline.size() * 2 );
		for ( const auto& edge : discardOutline )
		{
			m_render_clip_discard_lines.push_back( PointVertex( vertex3f_for_vector3( edge.first ), discardLine ) );
			m_render_clip_discard_lines.push_back( PointVertex( vertex3f_for_vector3( edge.second ), discardLine ) );
		}
	}

	void renderClipPlane( Renderer& renderer, const VolumeTest& volume ) const {
		if ( GlobalSelectionSystem().ManipulatorMode() != SelectionSystem::eClip || !isSelected() ) {
			return;
		}
		updateClipPlaneRenderable();
		if ( m_render_clip_plane.empty() && m_render_clip_discard.empty() && m_render_clip_discard_lines.empty() ) {
			return;
		}
		renderer.Highlight( Renderer::ePrimitive, false );
		renderer.Highlight( Renderer::eFace, false );
		// Camera view: translucent red cover over the surface the clip will
		// remove. 2D views are unfilled, so they only get the red outline.
		if ( volume.fill() && !m_render_clip_discard.empty() ) {
			renderer.SetState( TriSoup::m_state_clip_discard, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_clip_discard, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_clip_discard, localToWorld() );
		}
		renderer.SetState( TriSoup::m_state_cutline, Renderer::eWireframeOnly );
		renderer.SetState( TriSoup::m_state_cutline, Renderer::eFullMaterials );
		if ( !m_render_clip_discard_lines.empty() ) {
			renderer.addRenderable( m_render_clip_discard_lines, localToWorld() );
		}
		if ( !m_render_clip_plane.empty() ) {
			renderer.addRenderable( m_render_clip_plane, localToWorld() );
		}
	}

	void selectedChangedComponent( const Selectable& selectable ){
		m_componentSelectionDirty = true;
		GlobalSelectionSystem().getObserver( SelectionSystem::eComponent )( selectable );
		GlobalSelectionSystem().onComponentSelection( *this, selectable );
	}
	typedef MemberCaller<TriSoupInstance, void(const Selectable&), &TriSoupInstance::selectedChangedComponent> SelectedChangedComponentCaller;

	void updateComponentRenderables() const {
		if ( m_lastPolygonFaceMode != g_trisoupPolygonFaceMode ) {
			m_lastPolygonFaceMode = g_trisoupPolygonFaceMode;
			m_componentGeometryDirty = true;
			m_componentSelectionDirty = true;
		}
		if ( m_componentGeometryDirty || m_componentSelectionDirty ) {
			m_render_edges.clear();
			m_render_edges.reserve( m_edgeInstances.size() * 2 );
			for ( const auto& instance : m_edgeInstances )
			{
				if ( !instance.m_selectable.isSelected()
				  && ( !g_trisoupPolygonFaceMode || !m_triSoup.edgeIsTessellationOnly( instance.key() ) ) ) {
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
				m_render_vertices.push_back( PointVertex( vertex3f_for_vector3( instance.getVertex() ), colour_vertex ) );
			}
			m_render_faces.clear();
			m_render_faces.reserve( m_faceInstances.size() );
			for ( const auto& instance : m_faceInstances )
			{
				m_render_faces.push_back( PointVertex( vertex3f_for_vector3( instance.getCentroid() ), colour_vertex ) );
			}
			m_render_polygon_faces.clear();
			m_render_polygon_faces.reserve( m_polygonFaceInstances.size() );
			for ( const auto& instance : m_polygonFaceInstances )
			{
				m_render_polygon_faces.push_back( PointVertex( vertex3f_for_vector3( instance.getCentroid() ), colour_vertex ) );
			}
			m_componentGeometryDirty = false;
		}
		if ( m_componentSelectionDirty ) {
			m_render_selected.clear();
			for ( const auto& instance : m_vertexInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					m_render_selected.push_back( PointVertex( vertex3f_for_vector3( instance.getVertex() ), colour_selected ) );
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
			m_render_selected_polygon_faces.clear();
			m_render_selected_polygon_face_lines.clear();
			for ( const auto& instance : m_polygonFaceInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					for ( std::size_t triangle = 0; triangle != m_triSoup.triangleCount( instance.face() ); ++triangle )
					{
						const std::size_t index = m_triSoup.triangleIndex( instance.face(), triangle );
						for ( std::size_t corner = 0; corner != 3; ++corner )
						{
							m_render_selected_polygon_faces.push_back( PointVertex( vertex3f_for_vector3( m_triSoup.vertexTransformed( m_triSoup.faceIndex( index, corner ) ) ) ) );
						}
					}
					const auto loop = instance.getLoopPoints();
					for ( std::size_t corner = 0; corner != loop.size(); ++corner )
					{
						m_render_selected_polygon_face_lines.push_back( PointVertex( vertex3f_for_vector3( loop[corner] ) ) );
						m_render_selected_polygon_face_lines.push_back( PointVertex( vertex3f_for_vector3( loop[( corner + 1 ) % loop.size()] ) ) );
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
		if ( volume.fill() && !m_render_selected_polygon_faces.empty() ) {
			renderer.Highlight( Renderer::ePrimitive, false );
			renderer.SetState( TriSoup::m_state_highlight, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_highlight, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_selected_polygon_faces, localToWorld() );
		}
		if ( !m_render_selected_polygon_face_lines.empty() ) {
			renderer.Highlight( Renderer::ePrimitive, false );
			renderer.SetState( TriSoup::m_state_facewire, Renderer::eWireframeOnly );
			renderer.SetState( TriSoup::m_state_facewire, Renderer::eFullMaterials );
			renderer.addRenderable( m_render_selected_polygon_face_lines, localToWorld() );
		}
	}
	void renderSolid( Renderer& renderer, const VolumeTest& volume ) const override {
		m_triSoup.evaluateTransform();
		renderClipPlane( renderer, volume );
		m_triSoup.render_solid( renderer, volume, localToWorld(), isSelected() );
		if ( isSelected() ) {
			renderComponentsSelected( renderer, volume );
		}
	}
	void renderWireframe( Renderer& renderer, const VolumeTest& volume ) const override {
		m_triSoup.evaluateTransform();
		renderClipPlane( renderer, volume );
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
		else if ( GlobalSelectionSystem().ComponentMode() == SelectionSystem::eFace ) {
			const auto& faces = g_trisoupPolygonFaceMode ? m_render_polygon_faces : m_render_faces;
			if ( !faces.empty() ) {
				renderer.SetState( TriSoup::m_state_point, Renderer::eWireframeOnly );
				renderer.SetState( TriSoup::m_state_point, Renderer::eFullMaterials );
				renderer.addRenderable( faces, localToWorld() );
			}
		}
	}
	void testSelect( Selector& selector, SelectionTest& test ) override {
		test.BeginMesh( localToWorld(), true );
		m_triSoup.testSelect( selector, test );
	}

	bool isSelectedComponents() const override {
		const SelectionSystem::EComponentMode mode = GlobalSelectionSystem().ComponentMode();
		if ( GlobalSelectionSystem().Mode() == SelectionSystem::eComponent ) {
			// Only the active component mode may report a component selection.
			// Component modes keep separate sets, so the others must not leak
			// into transforms, pivots or selection counts.
			switch ( mode )
			{
			case SelectionSystem::eVertex:
				return std::ranges::any_of( m_vertexInstances, []( const TriSoupVertexInstance& instance ){ return instance.m_selectable.isSelected(); } );
			case SelectionSystem::eEdge:
				return std::ranges::any_of( m_edgeInstances, []( const TriSoupEdgeInstance& instance ){ return instance.m_selectable.isSelected(); } );
			case SelectionSystem::eFace:
				if ( g_trisoupPolygonFaceMode ) {
					return std::ranges::any_of( m_polygonFaceInstances, []( const TriSoupPolygonFaceInstance& instance ){ return instance.m_selectable.isSelected(); } );
				}
				return std::ranges::any_of( m_faceInstances, []( const TriSoupFaceInstance& instance ){ return instance.m_selectable.isSelected(); } );
			default:
				return false;
			}
		}

		return std::ranges::any_of( m_vertexInstances, []( const TriSoupVertexInstance& instance ){ return instance.m_selectable.isSelected(); } )
		    || std::ranges::any_of( m_edgeInstances, []( const TriSoupEdgeInstance& instance ){ return instance.m_selectable.isSelected(); } )
		    || std::ranges::any_of( m_faceInstances, []( const TriSoupFaceInstance& instance ){ return instance.m_selectable.isSelected(); } )
		    || std::ranges::any_of( m_polygonFaceInstances, []( const TriSoupPolygonFaceInstance& instance ){ return instance.m_selectable.isSelected(); } );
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
			if ( !select || !g_trisoupPolygonFaceMode ) {
				for ( auto& instance : m_faceInstances )
				{
					instance.m_selectable.setSelected( select );
				}
			}
			if ( !select || g_trisoupPolygonFaceMode ) {
				for ( auto& instance : m_polygonFaceInstances )
				{
					instance.m_selectable.setSelected( select );
				}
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
			if ( g_trisoupPolygonFaceMode ) {
				for ( auto& instance : m_polygonFaceInstances )
				{
					instance.testSelect( selector, test );
				}
			}
			else
			{
				for ( auto& instance : m_faceInstances )
				{
					instance.testSelect( selector, test );
				}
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
			if ( g_trisoupPolygonFaceMode ) {
				for ( const auto& instance : m_polygonFaceInstances )
				{
					instance.gatherComponentsHighlight( polygons, intersection, test );
				}
			}
			else
			{
				for ( const auto& instance : m_faceInstances )
				{
					instance.gatherComponentsHighlight( polygons, intersection, test );
				}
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
			if ( g_trisoupPolygonFaceMode ) {
				for ( auto& instance : m_polygonFaceInstances )
				{
					instance.m_selectable.setSelected( !instance.m_selectable.isSelected() );
				}
			}
			else
			{
				for ( auto& instance : m_faceInstances )
				{
					instance.m_selectable.setSelected( !instance.m_selectable.isSelected() );
				}
			}
		}
	}

	std::set<TriSoupId> selectedFaceIds() const {
		std::set<TriSoupId> faces;
		if ( g_trisoupPolygonFaceMode ) {
			for ( const auto& instance : m_polygonFaceInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					faces.insert( instance.face() );
				}
			}
		}
		else
		{
			for ( const auto& instance : m_faceInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					faces.insert( instance.sourceFace() );
				}
			}
		}
		return faces;
	}
	std::set<TriSoupId> selectedVertexIds() const {
		std::set<TriSoupId> vertices;
		for ( const auto& instance : m_vertexInstances )
		{
			if ( instance.m_selectable.isSelected() ) {
				vertices.insert( instance.id() );
			}
		}
		return vertices;
	}
	std::set<std::uint64_t> selectedEdgeKeys() const {
		std::set<std::uint64_t> edges;
		for ( const auto& instance : m_edgeInstances )
		{
			if ( instance.m_selectable.isSelected() ) {
				edges.insert( instance.key() );
			}
		}
		return edges;
	}

	ComponentSelectionState exportComponentSelection() const override {
		ComponentSelectionState state;
		const SelectionSystem::EComponentMode mode = GlobalSelectionSystem().ComponentMode();
		if ( mode == SelectionSystem::eVertex ) {
			for ( const auto& instance : m_vertexInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					state.m_vertices.push_back( instance.id() );
				}
			}
		}
		else if ( mode == SelectionSystem::eEdge ) {
			for ( const auto& instance : m_edgeInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					state.m_edges.push_back( instance.key() );
				}
			}
		}
		else if ( mode == SelectionSystem::eFace ) {
			if ( g_trisoupPolygonFaceMode ) {
				for ( const auto& instance : m_polygonFaceInstances )
				{
					if ( instance.m_selectable.isSelected() ) {
						state.m_faces.push_back( instance.key() );
					}
				}
			}
			else
			{
				for ( const auto& instance : m_faceInstances )
				{
					if ( instance.m_selectable.isSelected() ) {
						state.m_faces.push_back( instance.key() );
					}
				}
			}
		}
		return state;
	}
	void importComponentSelection( const ComponentSelectionState& state ) override {
		setSelectedComponents( false, SelectionSystem::eVertex );
		setSelectedComponents( false, SelectionSystem::eEdge );
		setSelectedComponents( false, SelectionSystem::eFace );

		const SelectionSystem::EComponentMode mode = GlobalSelectionSystem().ComponentMode();
		if ( mode == SelectionSystem::eVertex ) {
			for ( const std::uint64_t key : state.m_vertices )
			{
				const auto found = m_vertexInstanceIndices.find( key );
				if ( found != m_vertexInstanceIndices.end() ) {
					m_vertexInstances[found->second].m_selectable.setSelected( true );
				}
			}
		}
		else if ( mode == SelectionSystem::eEdge ) {
			for ( const std::uint64_t key : state.m_edges )
			{
				const auto found = m_edgeInstanceIndices.find( key );
				if ( found != m_edgeInstanceIndices.end() ) {
					m_edgeInstances[found->second].m_selectable.setSelected( true );
				}
			}
		}
		else if ( mode == SelectionSystem::eFace ) {
			for ( const std::uint64_t key : state.m_faces )
			{
				const auto found = m_faceInstanceIndices.find( key );
				if ( found != m_faceInstanceIndices.end() && !g_trisoupPolygonFaceMode ) {
					m_faceInstances[found->second].m_selectable.setSelected( true );
				}
				const auto polygon = m_polygonFaceInstanceIndices.find( key );
				if ( polygon != m_polygonFaceInstanceIndices.end() && g_trisoupPolygonFaceMode ) {
					m_polygonFaceInstances[polygon->second].m_selectable.setSelected( true );
				}
			}
		}
	}

	Vector3 getSelectedComponentsPivot() const override {
		Vector3 pivot( 0, 0, 0 );
		std::size_t count = 0;
		const SelectionSystem::EComponentMode mode = GlobalSelectionSystem().ComponentMode();

		if ( mode == SelectionSystem::eVertex ) {
			for ( const auto& instance : m_vertexInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					vector3_add( pivot, instance.getVertex() );
					++count;
				}
			}
		}
		else if ( mode == SelectionSystem::eEdge ) {
			for ( const auto& instance : m_edgeInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					Vector3 points[2];
					instance.getEndpoints( points[0], points[1] );
					vector3_add( pivot, vector3_mid( points[0], points[1] ) );
					++count;
				}
			}
		}
		else if ( mode == SelectionSystem::eFace ) {
			if ( g_trisoupPolygonFaceMode ) {
				for ( const auto& instance : m_polygonFaceInstances )
				{
					if ( instance.m_selectable.isSelected() ) {
						vector3_add( pivot, instance.getCentroid() );
						++count;
					}
				}
			}
			else
			{
				for ( const auto& instance : m_faceInstances )
				{
					if ( instance.m_selectable.isSelected() ) {
						vector3_add( pivot, instance.getCentroid() );
						++count;
					}
				}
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
	typedef std::set<TriSoupId> SelectedVertexIndices;
	SelectedVertexIndices gatherSelectedVertexIndices() const {
		SelectedVertexIndices selectedVertices;
		const SelectionSystem::EComponentMode mode = GlobalSelectionSystem().ComponentMode();
		if ( mode == SelectionSystem::eVertex ) {
			for ( const auto& instance : m_vertexInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					selectedVertices.insert( instance.id() );
				}
			}
		}
		else if ( mode == SelectionSystem::eEdge ) {
			for ( const auto& instance : m_edgeInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					selectedVertices.insert( instance.first() );
					selectedVertices.insert( instance.second() );
				}
			}
		}
		else if ( mode == SelectionSystem::eFace ) {
			if ( g_trisoupPolygonFaceMode ) {
				for ( const auto& instance : m_polygonFaceInstances )
				{
					if ( instance.m_selectable.isSelected() ) {
						for ( const TriSoupId id : m_triSoup.polygonLoop( instance.face() ) )
						{
							selectedVertices.insert( id );
						}
					}
				}
			}
			else
			{
				for ( const auto& instance : m_faceInstances )
				{
					if ( instance.m_selectable.isSelected() ) {
						const std::size_t triangle = m_triSoup.triangleIndex( instance.sourceFace(), instance.triangle() );
						for ( std::size_t corner = 0; corner != 3; ++corner )
						{
							selectedVertices.insert( m_triSoup.faceIndex( triangle, corner ) );
						}
					}
				}
			}
		}
		return selectedVertices;
	}
	void gatherSelectedComponents( const Vector3Callback& callback ) const override {
		const_cast<TriSoup&>( m_triSoup ).evaluateTransform();

		for ( const TriSoupId index : gatherSelectedVertexIndices() )
		{
			const Vector3& vertex = m_triSoup.vertexTransformed( index );
			callback( DoubleVector3( vertex.x(), vertex.y(), vertex.z() ) );
		}
	}

	std::set<TriSoupId> gatherSelectedSnapVertexIds() const {
		std::set<TriSoupId> vertices;
		const SelectionSystem::EComponentMode mode = GlobalSelectionSystem().ComponentMode();
		if ( mode == SelectionSystem::eVertex ) {
			for ( const auto& instance : m_vertexInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					vertices.insert( instance.id() );
				}
			}
		}
		else if ( mode == SelectionSystem::eEdge ) {
			for ( const auto& instance : m_edgeInstances )
			{
				if ( instance.m_selectable.isSelected() ) {
					vertices.insert( instance.first() );
					vertices.insert( instance.second() );
				}
			}
		}
		return vertices;
	}
	void componentModeChanged(){
		// Component modes keep separate selection sets; drop the old mode's
		// selection so hidden components cannot affect pivots or transforms.
		setSelectedComponents( false, SelectionSystem::eVertex );
		setSelectedComponents( false, SelectionSystem::eEdge );
		setSelectedComponents( false, SelectionSystem::eFace );
	}
	void snapComponents( float snap ) override {
		const std::set<TriSoupId> vertices = gatherSelectedSnapVertexIds();
		if ( !vertices.empty() ) {
			m_triSoup.snapVertices( vertices, snap );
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

		for ( const TriSoupId index : selectedVertices )
		{
			matrix4_transform_point( matrix, m_triSoup.vertexTransformed( index ) );
		}

		for ( const auto& check : windingChecks )
		{
			const Vector3 after = faceNormal( check.m_face );
			if ( vector3_length_squared( after ) > 1e-12
			  && vector3_dot( check.m_referenceNormal, after ) < 0 ) {
				m_triSoup.toggleTriangleReversed( check.m_face );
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
			NodeContainedCast<TriSoupNode, MapImporter>::install( m_casts );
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
	MapImporter& get( NullType<MapImporter> ){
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

class TriSoupSelectedVisitor : public SelectionSystem::Visitor
{
	const std::function<void( TriSoupInstance& )>& m_functor;
public:
	explicit TriSoupSelectedVisitor( const std::function<void( TriSoupInstance& )>& functor ) : m_functor( functor ){
	}
	void visit( scene::Instance& instance ) const override {
		if ( TriSoupInstance* triSoupInstance = InstanceTypeCast<TriSoupInstance>::cast( instance ) ) {
			m_functor( *triSoupInstance );
		}
	}
};

template<typename Functor>
inline void Scene_forEachSelectedTriSoupInstance( const Functor& functor ){
	const std::function<void( TriSoupInstance& )> callback( functor );
	GlobalSelectionSystem().foreachSelected( TriSoupSelectedVisitor( callback ) );
}

void TriSoup_addTextureChangedCallback( const SignalHandler& handler );
void TriSoup_textureChanged();
void TriSoup_Construct();
void TriSoup_Destroy();
