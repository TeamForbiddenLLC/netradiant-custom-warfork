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

//
// Surface Dialog
//
// Leonardo Zide (leo@lokigames.com)
//

#include "surfacedialog.h"

#include "debugging/debugging.h"

#include "iscenegraph.h"
#include "itexdef.h"
#include "iundo.h"
#include "iselection.h"

#include <QGridLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QButtonGroup>
#include <QToolButton>
#include <QGroupBox>
#include <QCheckBox>
#include <QComboBox>
#include <QApplication>
#include <QClipboard>
#include <QOpenGLWidget>
#include <QScrollArea>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <memory>
#include <vector>

#include "igl.h"
#include "signal/isignal.h"
#include "math/vector.h"
#include "math/matrix.h"
#include "math/pi.h"
#include "texturelib.h"
#include "shaderlib.h"
#include "stringio.h"
#include "os/path.h"

#include "gtkutil/glwidget.h"
#include "gtkutil/idledraw.h"
#include "gtkutil/dialog.h"
#include "gtkutil/entry.h"
#include "gtkutil/nonmodal.h"
#include "gtkutil/guisettings.h"
#include "gtkutil/spinbox.h"
#include "map.h"
#include "select.h"
#include "patchmanip.h"
#include "brushmanip.h"
#include "patchdialog.h"
#include "preferences.h"
#include "brush_primit.h"
#include "xywindow.h"
#include "mainframe.h"
#include "groupdialog.h"
#include "brush.h"
#include "patch.h"
#include "trisoup.h"
#include "trisoupmanip.h"
#include "selection_.h"
#include "commands.h"
#include "stream/stringstream.h"
#include "grid.h"
#include "textureentry.h"


class Increment
{
	float& m_f;
public:
	QDoubleSpinBox* m_spin;
	QLineEdit* m_entry;
	Increment( float& f ) : m_f( f ), m_spin( 0 ), m_entry( 0 ){
	}
	void cancel(){
		entry_set_float( m_entry, m_f );
	}
	typedef MemberCaller<Increment, void(), &Increment::cancel> CancelCaller;
	void apply(){
		m_f = entry_get_float( m_entry );
		m_spin->setSingleStep( m_f );
	}
	typedef MemberCaller<Increment, void(), &Increment::apply> ApplyCaller;
};

void SurfaceInspector_GridChange();

struct OverlayBounds
{
	float minU = 0.0f, minV = 0.0f, maxU = 0.0f, maxV = 0.0f;
	float MidU() const { return ( minU + maxU ) * 0.5f; }
	float MidV() const { return ( minV + maxV ) * 0.5f; }
};

// read-only UV overlay of a selected patch, taken from its actual per-control-point
// texture coordinates: the tessellated surface grid gives the rendered UV figure and
// the control lattice shows where the editable control-point UVs currently sit
struct PatchUVOverlay
{
	const Patch* patch = nullptr;
	std::size_t width = 0;
	std::size_t height = 0;
	std::vector<Vector2> controlPoints; // row-major width * height
	std::size_t gridWidth = 0;
	std::size_t gridHeight = 0;
	std::vector<Vector2> gridPoints; // row-major gridWidth * gridHeight
};

class SurfaceTextureView final : public QOpenGLWidget
{
	// Faces can span dozens of tiles (large brushes at fine texel density);
	// fitting those needs a zoom far below 1/8, so allow going much lower.
	static constexpr float kMinZoom = 0.001f;
	static constexpr float kMaxZoom = 32.0f;

	enum class UVHandle { None, ScaleLeft, ScaleRight, ScaleTop, ScaleBottom, Rotate };
	enum class UVDrag { None, Translate, ScaleU, ScaleV, Rotate, PatchPoint, TriSoupPoint };
	// what a control-point press selects/drags (in-panel manipulator mode buttons)
	enum class UVEditMode { Figure, Points, Rows, Columns };

	CopiedString m_shaderName;
	Vector2 m_center{ 0.5f, 0.5f };
	Vector2 m_origin{ 0.0f, 0.0f }; // UV transformation origin, tile space
	Vector2 m_originGrab{ 0.0f, 0.0f };
	const void* m_originAnchor = nullptr; // selected face/patch the auto-placed origin follows
	float m_zoom = 1.0f;
	bool m_glInitialized = false;
	bool m_panning = false;
	bool m_draggingOrigin = false;
	QPointF m_lastMouse;
	qreal m_scale = 1.0;
	int m_width = 0;
	int m_height = 0;
	float m_scaleX = 0.0f;
	float m_scaleY = 0.0f;
	float m_textureWidth = 0.0f;
	float m_textureHeight = 0.0f;

	// UV figure drag gesture (texture grid stays fixed; the shape is transformed)
	UVDrag m_uvDrag = UVDrag::None;
	Vector2 m_dragOrigin{ 0.0f, 0.0f }; // transformation origin at drag start (pivot)
	Vector2 m_dragStartTile{ 0.0f, 0.0f };
	Vector2 m_dragGrab{ 0.0f, 0.0f };
	OverlayBounds m_dragStartBounds;
	float m_dragEdge = 0.0f; // bbox edge coordinate being scaled
	float m_rotateLastAngle = 0.0f;
	float m_rotateAccum = 0.0f;
	bool m_uvDragIdentity = true;
	std::unique_ptr<UndoableCommand> m_uvUndo;
	// per-control-point UV drag (4c): which patch/control point of the drag-start
	// selection is being moved, and where it started
	int m_dragPointPatch = -1;
	int m_dragPointIndex = -1;
	Vector2 m_dragPointStartUV{ 0.0f, 0.0f };
	Vector2 m_dragPointGrab{ 0.0f, 0.0f };
	UVEditMode m_editMode = UVEditMode::Points;
	// panel-local patch control-point selection (patch -> control-point indices), with
	// the patch dimensions recorded when the selection was made (stale entries pruned)
	std::map<Patch*, std::set<int>> m_selectedPoints;
	std::map<Patch*, std::pair<std::size_t, std::size_t>> m_selectedPointDims;
	// control points moved by the active drag, resolved against the drag-start patches:
	// (index into m_dragStartPatches, control-point index)
	std::vector<std::pair<int, int>> m_dragMovingPoints;
	// per-corner trisoup UV point identity (surface, polygon index, loop corner)
	struct TriSoupPointKey
	{
		TriSoup* triSoup = nullptr;
		std::size_t face = 0;
		std::size_t corner = 0;
		bool operator<( const TriSoupPointKey& other ) const {
			if ( triSoup != other.triSoup ) {
				return triSoup < other.triSoup;
			}
			if ( face != other.face ) {
				return face < other.face;
			}
			return corner < other.corner;
		}
		bool operator==( const TriSoupPointKey& other ) const {
			return triSoup == other.triSoup && face == other.face && corner == other.corner;
		}
	};
	struct TriSoupUVPoint
	{
		TriSoupPointKey key;
		Vector2 uv;
	};
	// panel-local trisoup corner-point selection (per-vertex UV editing)
	std::set<TriSoupPointKey> m_selectedTriSoupPoints;
	TriSoupPointKey m_dragTriSoupPoint;
	std::vector<TriSoupPointKey> m_dragMovingTriSoupPoints;
	Vector2 m_dragTriSoupPointStartUV{ 0.0f, 0.0f };
	bool m_dragTriSoupSelectionOnly = false;
	std::vector<QToolButton*> m_modeButtons;

	// Stored texdef shift wraps modulo one tile, but the overlay should keep showing the
	// figure where the user put it. While a gesture is active the display uses the
	// drag-start polygons transformed continuously in unwrapped tile space; after the
	// drag an integer tile offset per face is kept so the wrapped winding still maps to
	// the unwrapped position. The offset is valid only while the face's actual first UV
	// matches the anchor recorded when the offset was stored.
	struct FaceDisplayState
	{
		Vector2 offset{ 0.0f, 0.0f };
		Vector2 anchor{ 0.0f, 0.0f };
	};
	std::map<const Face*, FaceDisplayState> m_faceDisplayStates;
	std::vector<const Face*> m_dragStartFaces;
	std::vector<std::vector<Vector2>> m_dragStartPolygons;
	std::vector<std::vector<Vector2>> m_dragDisplayPolygons;
	std::map<const Face*, Vector2> m_dragFaceOffsets;
	// selected patches transformed by the current gesture (whole-patch UV transforms):
	// drag-start control-point texcoords, and the continuously transformed display copy
	std::vector<Patch*> m_dragStartPatches;
	std::vector<std::vector<Vector2>> m_dragStartPatchUVs;
	std::vector<std::vector<Vector2>> m_dragDisplayPatchUVs;
	// selected trisoups transformed by the current gesture (per-surface UV translate/
	// scale/rotate): drag-start per-face corner UV arrays and the display copy
	std::vector<TriSoup*> m_dragStartTriSoups;
	std::vector<std::vector<std::vector<Vector2>>> m_dragStartTriSoupUVs;
	std::vector<std::vector<std::vector<Vector2>>> m_dragDisplayTriSoupUVs;

	bool GetFaceDisplayOffset( const Face& face, Vector2& offset ) const {
		const auto it = m_faceDisplayStates.find( &face );
		if ( it == m_faceDisplayStates.end() ) {
			return false;
		}
		const Winding& winding = face.getWinding();
		if ( winding.numpoints < 1
		     || std::fabs( winding[0].texcoord.x() - it->second.anchor.x() ) > 1e-3f
		     || std::fabs( winding[0].texcoord.y() - it->second.anchor.y() ) > 1e-3f ) {
			return false;
		}
		offset = it->second.offset;
		return true;
	}
	void CaptureDragStart(){
		m_dragStartPolygons.clear();
		m_dragStartFaces.clear();
		m_dragFaceOffsets.clear();
		GetSelectedFacePolygons( m_dragStartPolygons, &m_dragStartFaces );
		for ( const Face* face : m_dragStartFaces ) {
			Vector2 offset;
			if ( GetFaceDisplayOffset( *face, offset ) ) {
				m_dragFaceOffsets[face] = offset;
			}
		}
		m_dragDisplayPolygons = m_dragStartPolygons;
		m_dragStartPatches.clear();
		m_dragStartPatchUVs.clear();
		std::vector<PatchUVOverlay> patches;
		if ( GetSelectedPatchUVs( patches ) ) {
			for ( const PatchUVOverlay& overlay : patches ) {
				m_dragStartPatches.push_back( const_cast<Patch*>( overlay.patch ) );
				m_dragStartPatchUVs.push_back( overlay.controlPoints );
			}
		}
		m_dragDisplayPatchUVs = m_dragStartPatchUVs;
		m_dragStartTriSoups.clear();
		m_dragStartTriSoupUVs.clear();
		m_dragDisplayTriSoupUVs.clear();
		if ( !m_shaderName.empty() ) {
			Scene_forEachSelectedTriSoupInstance( [&]( TriSoupInstance& instance ){
				if ( !instance.path().top().get().visible() ) {
					return;
				}
				TriSoup* triSoup = Node_getTriSoup( instance.path().top().get() );
				if ( triSoup == nullptr || !shader_equal( triSoup->GetShader(), m_shaderName.c_str() ) ) {
					return;
				}
				if ( std::find( m_dragStartTriSoups.begin(), m_dragStartTriSoups.end(), triSoup ) != m_dragStartTriSoups.end() ) {
					return;
				}
				m_dragStartTriSoups.push_back( triSoup );
				std::vector<std::vector<Vector2>> faceUVs;
				faceUVs.reserve( triSoup->polygonCount() );
				for ( std::size_t i = 0; i != triSoup->polygonCount(); ++i )
				{
					const TriSoupFace& face = triSoup->polygon( i );
					faceUVs.push_back( face.hasUVs() ? face.m_uvs : std::vector<Vector2>() );
				}
				m_dragStartTriSoupUVs.push_back( std::move( faceUVs ) );
			} );
			m_dragDisplayTriSoupUVs = m_dragStartTriSoupUVs;
		}
	}

	QPointF TileToScreen( const Vector2& p ) const {
		return QPointF( m_width * 0.5 + ( p.x() - m_center.x() ) * m_scaleX,
		                m_height * 0.5 + ( p.y() - m_center.y() ) * m_scaleY );
	}
	QPointF OriginScreenPos() const {
		return TileToScreen( m_origin );
	}
	Vector2 TileAt( const QPointF& devicePos ) const {
		return Vector2( m_center.x() + ( devicePos.x() - m_width * 0.5 ) / m_scaleX,
		                m_center.y() + ( devicePos.y() - m_height * 0.5 ) / m_scaleY );
	}
	// snap each axis independently to the nearest tile grid line when within a few
	// screen pixels, so the origin lands on lines and on their crossings
	Vector2 SnapToGrid( const Vector2& position ) const {
		constexpr float kSnapPixels = 6.0f;
		const float snapX = kSnapPixels / m_scaleX;
		const float snapY = kSnapPixels / m_scaleY;
		Vector2 result = position;
		const float nearestX = std::round( position.x() );
		if ( std::fabs( position.x() - nearestX ) <= snapX ) {
			result.x() = nearestX;
		}
		const float nearestY = std::round( position.y() );
		if ( std::fabs( position.y() - nearestY ) <= snapY ) {
			result.y() = nearestY;
		}
		return result;
	}
	// read-only UV overlay: the selected brush faces' planar projection in tile space.
	// Empty when there are no selected face instances, the selection includes a patch,
	// or the selected faces do not all share the previewed texture.
	bool GetSelectedFacePolygons( std::vector<std::vector<Vector2>>& polygons, std::vector<const Face*>* faces = nullptr ) const {
		polygons.clear();
		if ( faces != nullptr ) {
			faces->clear();
		}
		if ( m_uvDrag != UVDrag::None ) {
			polygons = m_dragDisplayPolygons;
			if ( faces != nullptr ) {
				*faces = m_dragStartFaces;
			}
			return !polygons.empty();
		}
		if ( g_SelectedFaceInstances.empty() || m_shaderName.empty() ) {
			return false;
		}
		bool sameShader = true;
		g_SelectedFaceInstances.foreach( [&]( FaceInstance& faceInstance ){
			const Face& face = faceInstance.getFace();
			if ( !shader_equal( face.GetShader(), m_shaderName.c_str() ) ) {
				sameShader = false;
				return;
			}
			const Winding& winding = face.getWinding();
			if ( winding.numpoints < 3 ) {
				return;
			}
			Vector2 offset( 0.0f, 0.0f );
			GetFaceDisplayOffset( face, offset );
			std::vector<Vector2> polygon;
			polygon.reserve( winding.numpoints );
			for ( const WindingVertex& vertex : winding ) {
				polygon.push_back( vertex.texcoord + offset );
			}
			polygons.push_back( std::move( polygon ) );
			if ( faces != nullptr ) {
				faces->push_back( &face );
			}
		} );
		if ( !sameShader ) {
			polygons.clear();
			if ( faces != nullptr ) {
				faces->clear();
			}
			return false;
		}
		return !polygons.empty();
	}
	// UV overlay of selected patches whose shader matches the preview.
	// Positions are their actual stored m_texcoord values (no invented layout), so
	// overlapping vertices in planar bevel/cap patches show exactly as they map.
	bool GetSelectedPatchUVs( std::vector<PatchUVOverlay>& patches ) const {
		patches.clear();
		if ( m_shaderName.empty() ) {
			return false;
		}
		bool sameShader = true;
		Scene_forEachSelectedPatch( [&]( PatchInstance& patchInstance ){
			Patch& patch = patchInstance.getPatch();
			if ( !shader_equal( patch.GetShader(), m_shaderName.c_str() ) ) {
				sameShader = false;
				return;
			}
			PatchUVOverlay overlay;
			overlay.patch = &patch;
			overlay.width = patch.getWidth();
			overlay.height = patch.getHeight();
			overlay.controlPoints.reserve( overlay.width * overlay.height );
			for ( std::size_t r = 0; r < overlay.height; ++r ) {
				for ( std::size_t c = 0; c < overlay.width; ++c ) {
					overlay.controlPoints.push_back( patch.ctrlAt( r, c ).m_texcoord );
				}
			}
			// during a gesture the transformed texcoords live in the transformed control
			// points (and the tessellation), so show the display copy instead of the
			// committed drag-start values
			if ( m_uvDrag != UVDrag::None ) {
				for ( std::size_t i = 0; i < m_dragStartPatches.size(); ++i ) {
					if ( m_dragStartPatches[i] == &patch
					     && i < m_dragDisplayPatchUVs.size()
					     && m_dragDisplayPatchUVs[i].size() == overlay.controlPoints.size() ) {
						overlay.controlPoints = m_dragDisplayPatchUVs[i];
						break;
					}
				}
			}
			const PatchTesselation& tess = patch.getTessellation();
			if ( tess.m_nArrayWidth >= 2 && tess.m_nArrayHeight >= 2
			     && tess.m_vertices.size() >= tess.m_nArrayWidth * tess.m_nArrayHeight ) {
				overlay.gridWidth = tess.m_nArrayWidth;
				overlay.gridHeight = tess.m_nArrayHeight;
				overlay.gridPoints.reserve( overlay.gridWidth * overlay.gridHeight );
				for ( std::size_t i = 0; i < overlay.gridWidth * overlay.gridHeight; ++i ) {
					const TexCoord2f& uv = tess.m_vertices[i].texcoord;
					overlay.gridPoints.push_back( Vector2( uv.x(), uv.y() ) );
				}
			}
			patches.push_back( std::move( overlay ) );
		} );
		if ( !sameShader ) {
			patches.clear();
			return false;
		}
		return !patches.empty();
	}
	// Read-only UV overlay of the selected trisoup faces: their stored per-corner
	// UVs. Every face of each selected trisoup whose shader matches the preview
	// is shown, or only the selected face components when a trisoup face
	// selection exists. No editing handles are offered for trisoups in this phase.
	bool GetSelectedTriSoupPolygons( std::vector<std::vector<Vector2>>& polygons, const void** anchor = nullptr ) const {
		polygons.clear();
		if ( anchor != nullptr ) {
			*anchor = nullptr;
		}
		if ( m_shaderName.empty() ) {
			return false;
		}
		if ( m_uvDrag != UVDrag::None && !m_dragStartTriSoups.empty() ) {
			for ( std::size_t ti = 0; ti != m_dragStartTriSoups.size(); ++ti )
			{
				if ( ti >= m_dragDisplayTriSoupUVs.size() ) {
					continue;
				}
				for ( const std::vector<Vector2>& faceUVs : m_dragDisplayTriSoupUVs[ti] )
				{
					if ( faceUVs.size() >= 3 ) {
						polygons.push_back( faceUVs );
					}
				}
			}
			if ( anchor != nullptr ) {
				*anchor = m_dragStartTriSoups.front();
			}
			return !polygons.empty();
		}
		bool shaderConflict = false;
		Scene_forEachSelectedTriSoupInstance( [&]( TriSoupInstance& instance ){
			TriSoup* triSoup = Node_getTriSoup( instance.path().top().get() );
			if ( triSoup == nullptr ) {
				return;
			}
			if ( !shader_equal( triSoup->GetShader(), m_shaderName.c_str() ) ) {
				shaderConflict = true;
				return;
			}
			if ( anchor != nullptr && *anchor == nullptr ) {
				*anchor = triSoup;
			}
			const std::set<TriSoupId> selectedFaces = instance.selectedFaceIds();
			const bool faceFilter = !selectedFaces.empty();
			for ( std::size_t i = 0; i != triSoup->polygonCount(); ++i )
			{
				const TriSoupFace& face = triSoup->polygon( i );
				if ( faceFilter && selectedFaces.find( face.m_id ) == selectedFaces.end() ) {
					continue;
				}
				if ( !face.hasUVs() || face.m_uvs.size() < 3 ) {
					continue;
				}
				polygons.push_back( face.m_uvs );
			}
		} );
		if ( shaderConflict ) {
			polygons.clear();
			if ( anchor != nullptr ) {
				*anchor = nullptr;
			}
			return false;
		}
		return !polygons.empty();
	}
	// Per-corner UV points of the selected trisoup faces (same selection/shader
	// filter as GetSelectedTriSoupPolygons). During a drag the display copy is used
	// so markers follow the live gesture; committed values are untouched until
	// release.
	bool GetSelectedTriSoupPoints( std::vector<TriSoupUVPoint>& points ) const {
		points.clear();
		if ( m_shaderName.empty() ) {
			return false;
		}
		if ( m_uvDrag != UVDrag::None && !m_dragStartTriSoups.empty() ) {
			for ( std::size_t ti = 0; ti != m_dragStartTriSoups.size(); ++ti )
			{
				if ( ti >= m_dragDisplayTriSoupUVs.size() ) {
					continue;
				}
				for ( std::size_t fi = 0; fi != m_dragDisplayTriSoupUVs[ti].size(); ++fi )
				{
					const std::vector<Vector2>& uvs = m_dragDisplayTriSoupUVs[ti][fi];
					for ( std::size_t ci = 0; ci != uvs.size(); ++ci )
					{
						points.push_back( TriSoupUVPoint{ TriSoupPointKey{ m_dragStartTriSoups[ti], fi, ci }, uvs[ci] } );
					}
				}
			}
			return !points.empty();
		}
		bool shaderConflict = false;
		Scene_forEachSelectedTriSoupInstance( [&]( TriSoupInstance& instance ){
			if ( !instance.path().top().get().visible() ) {
				return;
			}
			TriSoup* triSoup = Node_getTriSoup( instance.path().top().get() );
			if ( triSoup == nullptr || !shader_equal( triSoup->GetShader(), m_shaderName.c_str() ) ) {
				shaderConflict = true;
				return;
			}
			const std::set<TriSoupId> selectedFaces = instance.selectedFaceIds();
			const bool faceFilter = !selectedFaces.empty();
			for ( std::size_t fi = 0; fi != triSoup->polygonCount(); ++fi )
			{
				const TriSoupFace& face = triSoup->polygon( fi );
				if ( faceFilter && selectedFaces.find( face.m_id ) == selectedFaces.end() ) {
					continue;
				}
				if ( !face.hasUVs() ) {
					continue;
				}
				for ( std::size_t ci = 0; ci != face.m_uvs.size(); ++ci )
				{
					points.push_back( TriSoupUVPoint{ TriSoupPointKey{ triSoup, fi, ci }, face.m_uvs[ci] } );
				}
			}
		} );
		if ( shaderConflict ) {
			points.clear();
			return false;
		}
		return !points.empty();
	}
	// Drop trisoup corner selections that no longer exist or are no longer shown.
	void PruneTriSoupPointSelection( const std::vector<TriSoupUVPoint>& points ){
		if ( m_selectedTriSoupPoints.empty() ) {
			return;
		}
		std::set<TriSoupPointKey> existing;
		for ( const TriSoupUVPoint& point : points ) {
			existing.insert( point.key );
		}
		for ( auto it = m_selectedTriSoupPoints.begin(); it != m_selectedTriSoupPoints.end(); )
		{
			it = existing.find( *it ) == existing.end() ? m_selectedTriSoupPoints.erase( it ) : std::next( it );
		}
	}
	bool TriSoupCornerAt( const std::vector<TriSoupUVPoint>& points, const QPointF& devicePos, TriSoupPointKey& outKey ) const {
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			return false;
		}
		const qreal radius = 7.0 * m_scale;
		qreal best = radius * radius;
		bool found = false;
		for ( const TriSoupUVPoint& point : points )
		{
			const QPointF screen = TileToScreen( point.uv );
			const qreal dx = devicePos.x() - screen.x();
			const qreal dy = devicePos.y() - screen.y();
			const qreal d2 = dx * dx + dy * dy;
			if ( d2 < best ) {
				best = d2;
				outKey = point.key;
				found = true;
			}
		}
		return found;
	}
	// Point-edit unit for a pressed trisoup corner: Points = just this corner,
	// Rows = all corners of the same polygon face, Columns = all displayed corners
	// sharing the same mesh vertex ID (across faces/seams).
	std::vector<TriSoupPointKey> TriSoupPointUnit( const TriSoupPointKey& pressed, const std::vector<TriSoupUVPoint>& points ) const {
		std::vector<TriSoupPointKey> unit;
		TriSoup* triSoup = pressed.triSoup;
		if ( triSoup == nullptr || pressed.face >= triSoup->polygonCount()
		     || pressed.corner >= triSoup->polygon( pressed.face ).m_vertices.size() ) {
			unit.push_back( pressed );
			return unit;
		}
		if ( m_editMode == UVEditMode::Rows ) {
			for ( const TriSoupUVPoint& point : points ) {
				if ( point.key.triSoup == triSoup && point.key.face == pressed.face ) {
					unit.push_back( point.key );
				}
			}
		}
		else if ( m_editMode == UVEditMode::Columns ) {
			const TriSoupId vertexId = triSoup->polygon( pressed.face ).m_vertices[pressed.corner];
			for ( const TriSoupUVPoint& point : points ) {
				if ( point.key.triSoup != triSoup || point.key.face >= triSoup->polygonCount() ) {
					continue;
				}
				const std::vector<TriSoupId>& loop = triSoup->polygon( point.key.face ).m_vertices;
				if ( point.key.corner < loop.size() && loop[point.key.corner] == vertexId ) {
					unit.push_back( point.key );
				}
			}
		}
		if ( unit.empty() ) {
			unit.push_back( pressed );
		}
		return unit;
	}
	// True when the yellow scale/rotate handles should transform the selected
	// trisoup corner group instead of the whole shell: point edit mode with a
	// non-empty corner selection and no brush/patch selection.
	bool HasTriSoupSelectionTransformTarget() const {
		if ( m_editMode == UVEditMode::Figure || m_selectedTriSoupPoints.empty() ) {
			return false;
		}
		if ( !g_SelectedFaceInstances.empty() ) {
			return false;
		}
		std::vector<PatchUVOverlay> patches;
		if ( GetSelectedPatchUVs( patches ) ) {
			return false;
		}
		return true;
	}
	bool GetSelectedTriSoupBounds( OverlayBounds& bounds ) const {
		std::vector<TriSoupUVPoint> points;
		if ( !GetSelectedTriSoupPoints( points ) ) {
			return false;
		}
		OverlayBounds b;
		b.minU = b.minV = 1e30f;
		b.maxU = b.maxV = -1e30f;
		bool any = false;
		for ( const TriSoupUVPoint& point : points )
		{
			if ( m_selectedTriSoupPoints.find( point.key ) == m_selectedTriSoupPoints.end() ) {
				continue;
			}
			any = true;
			b.minU = std::min( b.minU, point.uv.x() );
			b.maxU = std::max( b.maxU, point.uv.x() );
			b.minV = std::min( b.minV, point.uv.y() );
			b.maxV = std::max( b.maxV, point.uv.y() );
		}
		if ( any ) {
			bounds = b;
		}
		return any;
	}
	// Bounds used to position and hit-test the yellow scale/rotate handles:
	// the selected trisoup corner group when one is being edited, otherwise
	// the whole editable/displayed figure.
	bool GetHandleBounds( OverlayBounds& bounds ) const {
		if ( HasTriSoupSelectionTransformTarget() && GetSelectedTriSoupBounds( bounds ) ) {
			return true;
		}
		return GetOverlayBounds( bounds );
	}
	// Snap the dragged trisoup corner target: magnetically to another displayed
	// UV corner within a few screen pixels (seam welding), otherwise to the tile grid.
	Vector2 SnapTriSoupPointTarget( const Vector2& target, const TriSoupPointKey& pressedKey ) const {
		std::vector<TriSoupUVPoint> points;
		if ( GetSelectedTriSoupPoints( points ) ) {
			const qreal radius = 7.0 * m_scale;
			qreal best = radius * radius;
			bool found = false;
			Vector2 snapped = target;
			const QPointF targetScreen = TileToScreen( target );
			for ( const TriSoupUVPoint& point : points )
			{
				if ( point.key == pressedKey ) {
					continue;
				}
				if ( std::find( m_dragMovingTriSoupPoints.begin(), m_dragMovingTriSoupPoints.end(), point.key ) != m_dragMovingTriSoupPoints.end() ) {
					continue;
				}
				const QPointF screen = TileToScreen( point.uv );
				const qreal dx = screen.x() - targetScreen.x();
				const qreal dy = screen.y() - targetScreen.y();
				const qreal d2 = dx * dx + dy * dy;
				if ( d2 < best ) {
					best = d2;
					snapped = point.uv;
					found = true;
				}
			}
			if ( found ) {
				return snapped;
			}
		}
		return SnapToGrid( target );
	}
	// per-corner trisoup UV drag: move the selected corner points by delta from their
	// drag-start UVs, previewed in the display copy (commit in FinishUVDrag)
	void ApplyTriSoupPointDrag( const Vector2& delta ){
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f || m_dragMovingTriSoupPoints.empty() ) {
			return;
		}
		m_uvDragIdentity = std::fabs( delta.x() ) < 1e-6f && std::fabs( delta.y() ) < 1e-6f;
		if ( !m_uvUndo ) {
			m_uvUndo = std::make_unique<UndoableCommand>( "textureProjectionSetSelected" );
		}
		m_dragDisplayTriSoupUVs = m_dragStartTriSoupUVs;
		for ( const TriSoupPointKey& key : m_dragMovingTriSoupPoints )
		{
			const auto found = std::find( m_dragStartTriSoups.begin(), m_dragStartTriSoups.end(), key.triSoup );
			if ( found == m_dragStartTriSoups.end() ) {
				continue;
			}
			const std::size_t ti = static_cast<std::size_t>( found - m_dragStartTriSoups.begin() );
			if ( ti >= m_dragStartTriSoupUVs.size() || ti >= m_dragDisplayTriSoupUVs.size() ) {
				continue;
			}
			const auto& start = m_dragStartTriSoupUVs[ti];
			auto& display = m_dragDisplayTriSoupUVs[ti];
			if ( key.face >= start.size() || key.face >= display.size() || start[key.face].empty()
			     || key.corner >= start[key.face].size() || key.corner >= display[key.face].size() ) {
				continue;
			}
			display[key.face][key.corner] = start[key.face][key.corner] + delta;
		}
		SceneChangeNotify();
		update();
	}
	static bool ComputeOverlayBounds( const std::vector<std::vector<Vector2>>& polygons,
	                                  const std::vector<PatchUVOverlay>& patches, OverlayBounds& bounds,
	                                  const std::vector<std::vector<Vector2>>* extraPolygons = nullptr ){
		OverlayBounds b;
		b.minU = b.minV = 1e30f;
		b.maxU = b.maxV = -1e30f;
		bool any = false;
		const auto add = [&]( const Vector2& p ){
			any = true;
			b.minU = std::min( b.minU, p.x() );
			b.maxU = std::max( b.maxU, p.x() );
			b.minV = std::min( b.minV, p.y() );
			b.maxV = std::max( b.maxV, p.y() );
		};
		for ( const auto& polygon : polygons ) {
			for ( const Vector2& p : polygon ) {
				add( p );
			}
		}
		if ( extraPolygons != nullptr ) {
			for ( const auto& polygon : *extraPolygons ) {
				for ( const Vector2& p : polygon ) {
					add( p );
				}
			}
		}
		for ( const auto& patch : patches ) {
			for ( const Vector2& p : patch.gridPoints ) {
				add( p );
			}
			for ( const Vector2& p : patch.controlPoints ) {
				add( p );
			}
		}
		if ( any ) {
			bounds = b;
		}
		return any;
	}
	// adjustment that moves a coordinate onto the nearest tile grid line when it is
	// within the same small magnetic range as the transformation origin snap
	float SnapEdgeDelta( float edge, float scale ) const {
		if ( scale <= 0.0f ) {
			return 0.0f;
		}
		const float nearest = std::round( edge );
		const float delta = nearest - edge;
		return std::fabs( delta ) * scale <= 6.0f ? delta : 0.0f;
	}
	// Shift while translating: lock the drag to the U (horizontal) or V (vertical) axis
	// when its screen-space direction lies within a 15 degree cone around that axis; a
	// direction outside both cones stays free so diagonal drags still work with Shift held.
	// lockedAxis: 1 = horizontal/U only, 2 = vertical/V only, 0 = free.
	Vector2 ConstrainTranslateDelta( const Vector2& rawDelta, int& lockedAxis ) const {
		lockedAxis = 0;
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			return rawDelta;
		}
		const float kAxisSnapAngle = static_cast<float>( c_pi / 12.0 ); // 15 degrees
		const float screenDx = std::fabs( rawDelta.x() * m_scaleX );
		const float screenDy = std::fabs( rawDelta.y() * m_scaleY );
		const float tanLimit = std::tan( kAxisSnapAngle );
		if ( screenDy <= screenDx * tanLimit ) {
			lockedAxis = 1;
			return Vector2( rawDelta.x(), 0.0f );
		}
		if ( screenDx <= screenDy * tanLimit ) {
			lockedAxis = 2;
			return Vector2( 0.0f, rawDelta.y() );
		}
		return rawDelta;
	}
	// translate delta snapped so that either side of the UV figure's bounds lands on a
	// tile grid line (per axis independently)
	Vector2 SnapTranslateDelta( const Vector2& rawDelta, const OverlayBounds& startBounds ) const {
		const auto snapAxis = [&]( float edgeMin, float edgeMax, float delta, float scale ){
			const float adjustMin = SnapEdgeDelta( edgeMin + delta, scale );
			const float adjustMax = SnapEdgeDelta( edgeMax + delta, scale );
			if ( adjustMin != 0.0f && ( adjustMax == 0.0f || std::fabs( adjustMin ) <= std::fabs( adjustMax ) ) ) {
				return delta + adjustMin;
			}
			if ( adjustMax != 0.0f ) {
				return delta + adjustMax;
			}
			return delta;
		};
		Vector2 result = rawDelta;
		result.x() = snapAxis( startBounds.minU, startBounds.maxU, rawDelta.x(), m_scaleX );
		result.y() = snapAxis( startBounds.minV, startBounds.maxV, rawDelta.y(), m_scaleY );
		return result;
	}
	bool GetOverlayBounds( OverlayBounds& bounds, bool includeTriSoup = true ) const {
		std::vector<std::vector<Vector2>> polygons;
		std::vector<PatchUVOverlay> patches;
		std::vector<std::vector<Vector2>> trisoupPolygons;
		const bool hasFaces = GetSelectedFacePolygons( polygons );
		const bool hasPatches = GetSelectedPatchUVs( patches );
		const bool hasTriSoup = includeTriSoup && GetSelectedTriSoupPolygons( trisoupPolygons );
		if ( !hasFaces && !hasPatches && !hasTriSoup ) {
			return false;
		}
		return ComputeOverlayBounds( polygons, patches, bounds, hasTriSoup ? &trisoupPolygons : nullptr );
	}
	// rotation is performed in texel (screen) space, not in normalized UV space: the panel
	// maps one UV unit in U to textureWidth px and one in V to textureHeight px, so for
	// non-square textures a rigid rotation in normalized UV space would appear sheared.
	// This angle is the cursor direction around the origin in texel/screen space.
	float RotationAngleAt( const Vector2& tile ) const {
		return std::atan2( ( tile.y() - m_dragOrigin.y() ) * m_scaleY,
		                   ( tile.x() - m_dragOrigin.x() ) * m_scaleX );
	}
	// affine in normalized UV that is a rigid rotation by angle in texel/screen space:
	// S^-1 * R * S with S = diag( scaleX, scaleY ), pivoting at m_dragOrigin
	Matrix4 BuildRotationTransform( float angle ) const {
		const float c = std::cos( angle );
		const float s = std::sin( angle );
		const float aspectY = m_scaleY / m_scaleX;
		const float aspectX = m_scaleX / m_scaleY;
		Matrix4 rotation = g_matrix4_identity;
		rotation[0] = c;
		rotation[1] = s * aspectX;
		rotation[4] = -s * aspectY;
		rotation[5] = c;
		Matrix4 transform = matrix4_translation_for_vec3( Vector3( m_dragOrigin.x(), m_dragOrigin.y(), 0.0f ) );
		matrix4_multiply_by_matrix4( transform, rotation );
		matrix4_translate_by_vec3( transform, Vector3( -m_dragOrigin.x(), -m_dragOrigin.y(), 0.0f ) );
		return transform;
	}
	// rotation knob next to the transformation origin (the pivot); kept close to the
	// origin so it cannot be clipped by the view edge after the auto-fit framing
	QPointF RotateHandlePos() const {
		const QPointF origin = OriginScreenPos();
		return QPointF( origin.x() + 22.0 * m_scale, origin.y() + 22.0 * m_scale );
	}
	// scale handle positions; when patches are selected the handles sit a little outside
	// the UV bounds so they do not overlap boundary control points (3x3 patches put
	// control points exactly on the AABB edge midpoints)
	QPointF ScaleHandleScreenPos( const OverlayBounds& b, UVHandle handle, bool offsetOutward ) const {
		Vector2 tile;
		switch ( handle )
		{
		case UVHandle::ScaleLeft: tile = Vector2( b.minU, b.MidV() ); break;
		case UVHandle::ScaleRight: tile = Vector2( b.maxU, b.MidV() ); break;
		case UVHandle::ScaleTop: tile = Vector2( b.MidU(), b.minV ); break;
		default: tile = Vector2( b.MidU(), b.maxV ); break;
		}
		if ( offsetOutward ) {
			const float gap = 16.0f * static_cast<float>( m_scale );
			if ( handle == UVHandle::ScaleLeft ) {
				tile.x() -= gap / m_scaleX;
			}
			else if ( handle == UVHandle::ScaleRight ) {
				tile.x() += gap / m_scaleX;
			}
			else if ( handle == UVHandle::ScaleTop ) {
				tile.y() -= gap / m_scaleY;
			}
			else {
				tile.y() += gap / m_scaleY;
			}
		}
		return TileToScreen( tile );
	}
	UVHandle HandleAt( const QPointF& devicePos, const OverlayBounds& b, bool offsetPatches ) const {
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			return UVHandle::None;
		}
		const qreal rotateRadius = 9.0 * m_scale;
		const QPointF rotatePos = RotateHandlePos();
		const qreal rdx = devicePos.x() - rotatePos.x();
		const qreal rdy = devicePos.y() - rotatePos.y();
		if ( rdx * rdx + rdy * rdy <= rotateRadius * rotateRadius ) {
			return UVHandle::Rotate;
		}
		const qreal half = 8.0 * m_scale;
		const auto nearPos = [&]( const QPointF& screen ){
			return std::fabs( devicePos.x() - screen.x() ) <= half
			       && std::fabs( devicePos.y() - screen.y() ) <= half;
		};
		if ( nearPos( ScaleHandleScreenPos( b, UVHandle::ScaleLeft, offsetPatches ) ) ) {
			return UVHandle::ScaleLeft;
		}
		if ( nearPos( ScaleHandleScreenPos( b, UVHandle::ScaleRight, offsetPatches ) ) ) {
			return UVHandle::ScaleRight;
		}
		if ( nearPos( ScaleHandleScreenPos( b, UVHandle::ScaleTop, offsetPatches ) ) ) {
			return UVHandle::ScaleTop;
		}
		if ( nearPos( ScaleHandleScreenPos( b, UVHandle::ScaleBottom, offsetPatches ) ) ) {
			return UVHandle::ScaleBottom;
		}
		return UVHandle::None;
	}
	// find the selected patch control point nearest to the cursor (within a few screen
	// pixels); points can overlap (bevel/cap patches), the nearest/first one wins
	bool PatchControlPointAt( const std::vector<PatchUVOverlay>& patches, const QPointF& devicePos,
	                          int& outPatch, int& outPoint ) const {
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			return false;
		}
		const qreal radius = 7.0 * m_scale;
		qreal best = radius * radius;
		bool found = false;
		for ( std::size_t pi = 0; pi < patches.size(); ++pi ) {
			const std::vector<Vector2>& points = patches[pi].controlPoints;
			for ( std::size_t k = 0; k < points.size(); ++k ) {
				const QPointF screen = TileToScreen( points[k] );
				const qreal dx = devicePos.x() - screen.x();
				const qreal dy = devicePos.y() - screen.y();
				const qreal d2 = dx * dx + dy * dy;
				if ( d2 <= best ) {
					best = d2;
					outPatch = static_cast<int>( pi );
					outPoint = static_cast<int>( k );
					found = true;
				}
			}
		}
		return found;
	}
	bool IsPointSelected( const Patch* patch, int index ) const {
		const auto it = m_selectedPoints.find( const_cast<Patch*>( patch ) );
		return it != m_selectedPoints.end() && index >= 0 && it->second.count( index ) != 0;
	}
	// drop selections for patches that are no longer shown, whose dimensions changed
	// (insert/delete rows/columns), or whose indices fell out of range
	void PrunePointSelection( const std::vector<PatchUVOverlay>& patches ){
		for ( auto it = m_selectedPoints.begin(); it != m_selectedPoints.end(); ) {
			const PatchUVOverlay* overlay = nullptr;
			for ( const PatchUVOverlay& o : patches ) {
				if ( o.patch == it->first ) {
					overlay = &o;
					break;
				}
			}
			const auto dimsIt = m_selectedPointDims.find( it->first );
			const bool dimsMismatch = overlay == nullptr || dimsIt == m_selectedPointDims.end()
			                          || dimsIt->second != std::pair<std::size_t, std::size_t>( overlay->width, overlay->height );
			if ( dimsMismatch ) {
				m_selectedPointDims.erase( it->first );
				it = m_selectedPoints.erase( it );
				continue;
			}
			const std::size_t count = overlay->width * overlay->height;
			for ( auto sit = it->second.begin(); sit != it->second.end(); ) {
				sit = ( *sit < 0 || static_cast<std::size_t>( *sit ) >= count ) ? it->second.erase( sit ) : std::next( sit );
			}
			if ( it->second.empty() ) {
				m_selectedPointDims.erase( it->first );
				it = m_selectedPoints.erase( it );
			}
			else {
				++it;
			}
		}
	}
	// boundary loop of a patch UV figure, from its tessellated grid when available,
	// otherwise from the control-point lattice
	static std::vector<Vector2> PatchBoundaryPoints( const PatchUVOverlay& patch ){
		std::vector<Vector2> loop;
		const std::size_t gw = patch.gridWidth >= 2 ? patch.gridWidth : patch.width;
		const std::size_t gh = patch.gridHeight >= 2 ? patch.gridHeight : patch.height;
		const std::vector<Vector2>& points = patch.gridWidth >= 2 ? patch.gridPoints : patch.controlPoints;
		if ( gw < 2 || gh < 2 || points.size() < gw * gh ) {
			return loop;
		}
		const auto at = [&]( std::size_t r, std::size_t c ) -> const Vector2& {
			return points[r * gw + c];
		};
		for ( std::size_t c = 0; c < gw; ++c ) {
			loop.push_back( at( 0, c ) );
		}
		for ( std::size_t r = 1; r < gh; ++r ) {
			loop.push_back( at( r, gw - 1 ) );
		}
		for ( std::size_t c = gw - 1; c-- > 0; ) {
			loop.push_back( at( gh - 1, c ) );
		}
		for ( std::size_t r = gh - 1; r-- > 0; ) {
			loop.push_back( at( r, 0 ) );
		}
		return loop;
	}
	bool OverlayHit( const QPointF& devicePos ) const {
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			return false;
		}
		std::vector<std::vector<Vector2>> polygons;
		GetSelectedFacePolygons( polygons );
		std::vector<std::vector<Vector2>> trisoupPolygons;
		if ( GetSelectedTriSoupPolygons( trisoupPolygons ) ) {
			for ( auto& polygon : trisoupPolygons ) {
				if ( polygon.size() >= 3 ) {
					polygons.push_back( std::move( polygon ) );
				}
			}
		}
		std::vector<PatchUVOverlay> patches;
		if ( GetSelectedPatchUVs( patches ) ) {
			for ( const PatchUVOverlay& patch : patches ) {
				std::vector<Vector2> loop = PatchBoundaryPoints( patch );
				if ( loop.size() >= 3 ) {
					polygons.push_back( std::move( loop ) );
				}
			}
		}
		if ( polygons.empty() ) {
			return false;
		}
		const Vector2 tile = TileAt( devicePos );
		const qreal edgeRadius = 6.0 * m_scale;
		for ( const auto& polygon : polygons ) {
			const std::size_t n = polygon.size();
			bool inside = false;
			for ( std::size_t i = 0, j = n - 1; i < n; j = i++ ) {
				const Vector2& a = polygon[i];
				const Vector2& b = polygon[j];
				if ( ( ( a.y() > tile.y() ) != ( b.y() > tile.y() ) )
				     && ( tile.x() < ( b.x() - a.x() ) * ( tile.y() - a.y() ) / ( b.y() - a.y() ) + a.x() ) ) {
					inside = !inside;
				}
				// screen-space distance to the edge, so thin polygons are still easy to grab
				const QPointF sa = TileToScreen( a );
				const QPointF sb = TileToScreen( b );
				const qreal vx = sb.x() - sa.x();
				const qreal vy = sb.y() - sa.y();
				const qreal wx = devicePos.x() - sa.x();
				const qreal wy = devicePos.y() - sa.y();
				const qreal len2 = vx * vx + vy * vy;
				qreal t = len2 > 0.0 ? ( wx * vx + wy * vy ) / len2 : 0.0;
				t = std::clamp( t, 0.0, 1.0 );
				const qreal dx = wx - t * vx;
				const qreal dy = wy - t * vy;
				if ( dx * dx + dy * dy <= edgeRadius * edgeRadius ) {
					return true;
				}
			}
			if ( inside ) {
				return true;
			}
		}
		return false;
	}
	// apply a desired affine transform in tile (UV) space to every selected face's
	// projection, pivoting at the transformation origin; the texture grid does not move.
	// Face::transform_texdef moves the winding UVs by the inverse of the matrix it is
	// given, so pass P^-1 * T^-1 * P for each face (P maps world space to tile space).
	void ApplyUVTransform( const Matrix4& tileTransform ){
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f
		     || ( g_SelectedFaceInstances.empty() && m_dragStartPatches.empty() && m_dragStartTriSoups.empty() ) ) {
			return;
		}
		m_uvDragIdentity = matrix4_equal_epsilon( tileTransform, g_matrix4_identity, 1e-5f );
		if ( !m_uvUndo ) {
			m_uvUndo = std::make_unique<UndoableCommand>( "textureProjectionSetSelected" );
		}
		// displayed figure = drag-start figure transformed continuously in unwrapped tile
		// space, so it never jumps back a tile when the stored shift wraps
		if ( m_uvDrag != UVDrag::None ) {
			m_dragDisplayPolygons = m_dragStartPolygons;
			for ( auto& polygon : m_dragDisplayPolygons ) {
				for ( Vector2& p : polygon ) {
					const Vector3 transformed = matrix4_transformed_point( tileTransform, Vector3( p.x(), p.y(), 0.0f ) );
					p = Vector2( transformed.x(), transformed.y() );
				}
			}
			m_dragDisplayPatchUVs = m_dragStartPatchUVs;
			for ( auto& uvs : m_dragDisplayPatchUVs ) {
				for ( Vector2& p : uvs ) {
					const Vector3 transformed = matrix4_transformed_point( tileTransform, Vector3( p.x(), p.y(), 0.0f ) );
					p = Vector2( transformed.x(), transformed.y() );
				}
			}
			// trisoup UV transform: whole surface normally, or only the selected
			// corner group when the handles target a corner selection
			m_dragDisplayTriSoupUVs = m_dragStartTriSoupUVs;
			if ( m_dragTriSoupSelectionOnly && !m_selectedTriSoupPoints.empty() ) {
				for ( const TriSoupPointKey& key : m_selectedTriSoupPoints )
				{
					const auto found = std::find( m_dragStartTriSoups.begin(), m_dragStartTriSoups.end(), key.triSoup );
					if ( found == m_dragStartTriSoups.end() ) {
						continue;
					}
					const std::size_t ti = static_cast<std::size_t>( found - m_dragStartTriSoups.begin() );
					if ( ti >= m_dragStartTriSoupUVs.size() || ti >= m_dragDisplayTriSoupUVs.size() ) {
						continue;
					}
					const auto& start = m_dragStartTriSoupUVs[ti];
					auto& display = m_dragDisplayTriSoupUVs[ti];
					if ( key.face >= start.size() || key.face >= display.size() || start[key.face].empty()
					     || key.corner >= start[key.face].size() || key.corner >= display[key.face].size() ) {
						continue;
					}
					const Vector3 transformed = matrix4_transformed_point( tileTransform, Vector3( start[key.face][key.corner].x(), start[key.face][key.corner].y(), 0.0f ) );
					display[key.face][key.corner] = Vector2( transformed.x(), transformed.y() );
				}
			}
			else
			{
				for ( auto& faceUVs : m_dragDisplayTriSoupUVs ) {
					for ( auto& uvs : faceUVs ) {
						for ( Vector2& p : uvs ) {
							const Vector3 transformed = matrix4_transformed_point( tileTransform, Vector3( p.x(), p.y(), 0.0f ) );
							p = Vector2( transformed.x(), transformed.y() );
						}
					}
				}
			}
		}
		g_SelectedFaceInstances.foreach( [&]( FaceInstance& faceInstance ){
			Face& face = faceInstance.getFace();
			const std::size_t width = face.getShader().width();
			const std::size_t height = face.getShader().height();
			if ( width == 0 || height == 0 ) {
				return;
			}
			// display coordinates of this face are actual tile coordinates plus its
			// persistent integer tile offset; transform about the same display pivot
			Vector2 offset( 0.0f, 0.0f );
			const auto offsetIt = m_dragFaceOffsets.find( &face );
			if ( offsetIt != m_dragFaceOffsets.end() ) {
				offset = offsetIt->second;
			}
			Matrix4 shiftedTransform = matrix4_translation_for_vec3( Vector3( -offset.x(), -offset.y(), 0.0f ) );
			matrix4_multiply_by_matrix4( shiftedTransform, tileTransform );
			matrix4_multiply_by_matrix4( shiftedTransform, matrix4_translation_for_vec3( Vector3( offset.x(), offset.y(), 0.0f ) ) );
			const Matrix4 inverseTransform = matrix4_affine_inverse( shiftedTransform );
			const Vector3 pivot( m_dragOrigin.x() - offset.x(), m_dragOrigin.y() - offset.y(), 0.0f );
			const Plane3& plane = face.plane3();
			Matrix4 local2tex;
			Texdef_Construct_local2tex( face.getTexdef().m_projection, width, height, plane.normal(), local2tex );
			const Matrix4 tex2local = matrix4_affine_inverse( local2tex );
			const Matrix4 matrix = matrix4_multiplied_by_matrix4(
			                           matrix4_multiplied_by_matrix4( tex2local, inverseTransform ),
			                           local2tex );
			// fixed point of the transform that lies on the face plane (for the pivot)
			const Vector3 a = matrix4_transformed_point( tex2local, pivot );
			const Vector3 dir = matrix4_transformed_direction( tex2local, Vector3( 0.0f, 0.0f, 1.0f ) );
			const float denom = vector3_dot( plane.normal(), dir );
			const Vector3 invariant = std::fabs( denom ) > 1e-6f
			                          ? a + dir * ( ( plane.dist() - vector3_dot( plane.normal(), a ) ) / denom )
			                          : a;
			face.transform_texdef( matrix, invariant );
		} );
		// whole-patch transforms, same pattern as the UV manipulator: write the
		// transformed texcoords from the drag-start values into the transformed control
		// points and rebuild the tessellation; commit happens in FinishUVDrag
		for ( std::size_t i = 0; i < m_dragStartPatches.size(); ++i ) {
			Patch& patch = *m_dragStartPatches[i];
			patch.revertTransform();
			auto& transformed = patch.getControlPointsTransformed();
			const std::vector<Vector2>& start = m_dragStartPatchUVs[i];
			if ( transformed.size() != start.size() ) {
				continue;
			}
			for ( std::size_t j = 0; j < start.size(); ++j ) {
				const Vector3 uv = matrix4_transformed_point( tileTransform, Vector3( start[j], 0.0f ) );
				transformed[j].m_texcoord = uv.vec2();
			}
			patch.UpdateCachedData();
		}
		SceneChangeNotify();
		update();
	}
	// per-control-point UV drag: move the selected control points (m_dragMovingPoints)
	// by delta from their drag-start texcoords; the rest of each patch is unchanged
	// (same live/commit pattern as whole-patch transforms)
	void ApplyPatchGroupDrag( const Vector2& delta ){
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f || m_dragMovingPoints.empty() ) {
			return;
		}
		m_uvDragIdentity = std::fabs( delta.x() ) < 1e-6f && std::fabs( delta.y() ) < 1e-6f;
		if ( !m_uvUndo ) {
			m_uvUndo = std::make_unique<UndoableCommand>( "textureProjectionSetSelected" );
		}
		m_dragDisplayPatchUVs = m_dragStartPatchUVs;
		for ( const auto& moving : m_dragMovingPoints ) {
			const int pi = moving.first;
			const int idx = moving.second;
			if ( pi >= 0 && static_cast<std::size_t>( pi ) < m_dragDisplayPatchUVs.size()
			     && idx >= 0 && static_cast<std::size_t>( idx ) < m_dragDisplayPatchUVs[pi].size()
			     && static_cast<std::size_t>( pi ) < m_dragStartPatchUVs.size()
			     && static_cast<std::size_t>( idx ) < m_dragStartPatchUVs[pi].size() ) {
				m_dragDisplayPatchUVs[pi][idx] = m_dragStartPatchUVs[pi][idx] + delta;
			}
		}
		for ( std::size_t pi = 0; pi < m_dragStartPatches.size(); ++pi ) {
			bool any = false;
			for ( const auto& moving : m_dragMovingPoints ) {
				if ( moving.first == static_cast<int>( pi ) ) {
					any = true;
					break;
				}
			}
			if ( !any || pi >= m_dragStartPatchUVs.size() ) {
				continue;
			}
			Patch& patch = *m_dragStartPatches[pi];
			patch.revertTransform();
			auto& transformed = patch.getControlPointsTransformed();
			const std::vector<Vector2>& start = m_dragStartPatchUVs[pi];
			if ( transformed.size() != start.size() ) {
				continue;
			}
			for ( const auto& moving : m_dragMovingPoints ) {
				if ( moving.first == static_cast<int>( pi ) && moving.second >= 0
				     && static_cast<std::size_t>( moving.second ) < start.size() ) {
					transformed[moving.second].m_texcoord = start[moving.second] + delta;
				}
			}
			patch.UpdateCachedData();
		}
		SceneChangeNotify();
		update();
	}
	void FinishUVDrag(){
		if ( m_uvDrag == UVDrag::None ) {
			return;
		}
		m_uvDrag = UVDrag::None;
		unsetCursor();
		if ( m_uvUndo ) {
			const bool identity = m_uvDragIdentity;
			g_SelectedFaceInstances.foreach( [&]( FaceInstance& faceInstance ){
				if ( identity ) {
					faceInstance.getFace().texdefChanged();
				}
				else {
					faceInstance.getFace().freezeTransform();
				}
			} );
			for ( Patch* patch : m_dragStartPatches ) {
				if ( identity ) {
					patch->revertTransform();
					patch->UpdateCachedData();
				}
				else {
					patch->freezeTransform();
				}
			}
			// trisoup UV edits (per-surface transforms and per-corner point drags):
			// commit the display copy into the face corner UVs, only for faces whose
			// corners actually changed (marked Custom), one undo snapshot per touched
			// trisoup
			bool triSoupChanged = false;
			for ( std::size_t ti = 0; ti != m_dragStartTriSoups.size(); ++ti )
			{
				TriSoup* triSoup = m_dragStartTriSoups[ti];
				if ( triSoup == nullptr || identity ) {
					continue;
				}
				if ( ti >= m_dragStartTriSoupUVs.size() || ti >= m_dragDisplayTriSoupUVs.size() ) {
					continue;
				}
				const auto& start = m_dragStartTriSoupUVs[ti];
				const auto& display = m_dragDisplayTriSoupUVs[ti];
				if ( display.size() != start.size() || display.size() != triSoup->polygonCount() ) {
					continue;
				}
				std::vector<std::size_t> changedFaces;
				for ( std::size_t fi = 0; fi != display.size(); ++fi )
				{
					if ( start[fi].empty() || display[fi].size() != start[fi].size() ) {
						continue;
					}
					bool differs = false;
					for ( std::size_t ci = 0; ci != start[fi].size(); ++ci )
					{
						if ( std::fabs( display[fi][ci].x() - start[fi][ci].x() ) > 1e-6f
						     || std::fabs( display[fi][ci].y() - start[fi][ci].y() ) > 1e-6f ) {
							differs = true;
							break;
						}
					}
					if ( differs ) {
						changedFaces.push_back( fi );
					}
				}
				if ( changedFaces.empty() ) {
					continue;
				}
				triSoup->undoSave();
				bool changed = false;
				for ( const std::size_t fi : changedFaces )
				{
					if ( triSoup->setPolygonUVs( fi, display[fi] ) ) {
						changed = true;
					}
				}
				if ( changed ) {
					triSoup->refreshUVData();
					triSoupChanged = true;
				}
			}
			if ( !identity && m_dragDisplayPolygons.size() == m_dragStartFaces.size() ) {
				// remember how many whole tiles the stored (wrapped) UVs differ from the
				// figure the user sees, so it stays where it was dragged/scaled/rotated
				for ( std::size_t i = 0; i < m_dragStartFaces.size(); ++i ) {
					const Face* face = m_dragStartFaces[i];
					const Winding& winding = face->getWinding();
					if ( winding.numpoints < 1 || m_dragDisplayPolygons[i].empty() ) {
						continue;
					}
					const Vector2 actual = winding[0].texcoord;
					const Vector2 intended = m_dragDisplayPolygons[i][0];
					FaceDisplayState state;
					state.offset = Vector2( std::round( intended.x() - actual.x() ),
					                        std::round( intended.y() - actual.y() ) );
					state.anchor = actual;
					m_faceDisplayStates[face] = state;
				}
			}
			Brush_textureChanged();
			if ( !m_dragStartPatches.empty() ) {
				Patch_textureChanged();
			}
			if ( triSoupChanged ) {
				TriSoup_textureChanged();
			}
			SceneChangeNotify();
			m_uvUndo.reset();
			update();
		}
		m_dragStartFaces.clear();
		m_dragStartPolygons.clear();
		m_dragDisplayPolygons.clear();
		m_dragFaceOffsets.clear();
		m_dragStartPatches.clear();
		m_dragStartPatchUVs.clear();
		m_dragDisplayPatchUVs.clear();
		m_dragStartTriSoups.clear();
		m_dragStartTriSoupUVs.clear();
		m_dragDisplayTriSoupUVs.clear();
		m_dragTriSoupPoint = TriSoupPointKey();
		m_dragMovingTriSoupPoints.clear();
		m_dragTriSoupSelectionOnly = false;
		m_dragPointPatch = -1;
		m_dragPointIndex = -1;
		m_dragMovingPoints.clear();
	}
	// center and zoom the view so the given tile-space rectangle fits with a 10% margin
	void FitViewToBounds( float minU, float minV, float maxU, float maxV, float textureWidth, float textureHeight ){
		if ( m_width <= 0 || m_height <= 0 || textureWidth <= 0.0f || textureHeight <= 0.0f ) {
			return;
		}
		const float basePxPerTexel = std::min(
			static_cast<float>( m_width ) / textureWidth,
			static_cast<float>( m_height ) / textureHeight ) * 0.9f;
		const float baseScaleX = textureWidth * basePxPerTexel;
		const float baseScaleY = textureHeight * basePxPerTexel;
		const float spanU = maxU - minU;
		const float spanV = maxV - minV;
		float fitZoom = 1e30f;
		if ( spanU > 1e-6f ) {
			fitZoom = std::min( fitZoom, 0.9f * static_cast<float>( m_width ) / ( spanU * baseScaleX ) );
		}
		if ( spanV > 1e-6f ) {
			fitZoom = std::min( fitZoom, 0.9f * static_cast<float>( m_height ) / ( spanV * baseScaleY ) );
		}
		if ( fitZoom < 1e29f ) {
			m_center = Vector2( ( minU + maxU ) * 0.5f, ( minV + maxV ) * 0.5f );
			m_zoom = std::clamp( fitZoom, kMinZoom, kMaxZoom );
		}
	}
	bool OriginHit( const QPointF& devicePos ) const {
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			return false;
		}
		const QPointF o = OriginScreenPos();
		const qreal dx = devicePos.x() - o.x();
		const qreal dy = devicePos.y() - o.y();
		const qreal radius = 10.0 * m_scale;
		return dx * dx + dy * dy <= radius * radius;
	}
public:
	SurfaceTextureView(){
		setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Fixed );
		setFixedHeight( 160 );
		// repaint on scene changes, like the 3D views (CamWnd/XYWnd): patch operations
		// that only call controlPointsChanged() (Insert/Delete rows/columns, Invert,
		// Transpose, ...) fire SceneChangeNotify() without a texture-changed signal,
		// so without this the panel kept showing the pre-edit patch until moved
		AddSceneChangeCallback( RefreshCaller( *this ) );
		// in-panel edit-mode buttons (whole figure / patch points / rows / columns),
		// laid out at the top-left of the view in resizeEvent
		auto* group = new QButtonGroup( this );
		group->setExclusive( true );
		const auto addModeButton = [&]( UVEditMode mode, const char* text, const char* tip ) -> QToolButton* {
			auto* button = new QToolButton( this );
			button->setText( text );
			button->setToolTip( tip );
			button->setCheckable( true );
			button->setStyleSheet( "QToolButton{background:rgba(30,30,30,180);color:#dddddd;border:1px solid #666666;border-radius:3px;padding:2px 6px;}"
			                       "QToolButton:checked{background:rgba(140,105,0,210);color:white;}"
			                       "QToolButton:hover{background:rgba(70,70,70,200);}" );
			button->adjustSize();
			button->show();
			group->addButton( button, static_cast<int>( mode ) );
			connect( button, &QToolButton::toggled, this, [this, mode]( bool on ){
				if ( on ) {
					m_editMode = mode;
				}
			} );
			m_modeButtons.push_back( button );
			return button;
		};
		addModeButton( UVEditMode::Figure, "Fig", "Whole figure: drag / scale / rotate the whole UV figure" );
		QToolButton* pointsButton = addModeButton( UVEditMode::Points, "Pt", "Patch points: click selects, Shift-click toggles, drag selected points together" );
		addModeButton( UVEditMode::Rows, "Row", "Patch rows: click selects the whole row, drag moves it" );
		addModeButton( UVEditMode::Columns, "Col", "Patch columns: click selects the whole column, drag moves it" );
		pointsButton->setChecked( true );
		LayoutModeButtons();
	}
	void LayoutModeButtons(){
		int x = 6;
		for ( QToolButton* button : m_modeButtons ) {
			if ( button == nullptr ) {
				continue;
			}
			button->adjustSize();
			button->move( x, 6 );
			x += button->width() + 4;
		}
	}
	void refresh(){
		update();
	}
	typedef MemberCaller<SurfaceTextureView, void(), &SurfaceTextureView::refresh> RefreshCaller;
	~SurfaceTextureView() override {
		if ( m_glInitialized ) {
			glwidget_context_destroyed();
		}
	}
	void SetShader( const char* name ){
		name = name != nullptr ? name : "";
		if ( !string_equal( m_shaderName.c_str(), name ) ) {
			m_shaderName = name;
			m_center = Vector2( 0.5f, 0.5f );
			m_origin = Vector2( 0.0f, 0.0f );
			m_originAnchor = nullptr;
			m_zoom = 1.0f;
			m_panning = false;
			m_draggingOrigin = false;
			m_uvDrag = UVDrag::None;
			m_uvUndo.reset();
			m_faceDisplayStates.clear();
			m_dragStartFaces.clear();
			m_dragStartPolygons.clear();
			m_dragDisplayPolygons.clear();
			m_dragFaceOffsets.clear();
			m_dragStartPatches.clear();
			m_dragStartPatchUVs.clear();
			m_dragDisplayPatchUVs.clear();
			m_dragStartTriSoups.clear();
			m_dragStartTriSoupUVs.clear();
			m_dragDisplayTriSoupUVs.clear();
			m_dragTriSoupPoint = TriSoupPointKey();
			m_dragMovingTriSoupPoints.clear();
			m_dragTriSoupSelectionOnly = false;
			m_selectedTriSoupPoints.clear();
			m_dragPointPatch = -1;
			m_dragPointIndex = -1;
			m_dragMovingPoints.clear();
			m_selectedPoints.clear();
			m_selectedPointDims.clear();
			unsetCursor();
		}
		update();
	}
protected:
	void resizeEvent( QResizeEvent* event ) override {
		// keep the preview square: as tall as the dialog is wide; do this before the
		// base handler so the framebuffer is recreated at the corrected size
		const int side = width();
		if ( height() != side ) {
			setFixedHeight( side );
		}
		QOpenGLWidget::resizeEvent( event );
		LayoutModeButtons();
		// Render immediately for the new geometry. Otherwise Qt can composite the
		// previous, differently shaped framebuffer into the new widget rectangle
		// before the queued paint runs, which stretches the whole image.
		repaint();
	}
	void initializeGL() override {
		if ( !m_glInitialized ) {
			glwidget_context_created( *this );
			m_glInitialized = true;
		}
	}
	void paintGL() override {
		GlobalOpenGL_debugAssertNoErrors();

		// resizeGL is not guaranteed to have run for the current size yet (the height
		// follows the width from resizeEvent), so always derive the framebuffer size here
		m_scale = devicePixelRatioF();
		m_width = float_to_integer( static_cast<float>( width() ) * static_cast<float>( m_scale ) );
		m_height = float_to_integer( static_cast<float>( height() ) * static_cast<float>( m_scale ) );

		gl().glViewport( 0, 0, m_width, m_height );
		gl().glMatrixMode( GL_PROJECTION );
		gl().glLoadIdentity();
		gl().glOrtho( 0, m_width, m_height, 0, -1, 1 );
		gl().glMatrixMode( GL_MODELVIEW );
		gl().glLoadIdentity();

		gl().glDisable( GL_DEPTH_TEST );
		gl().glDisable( GL_CULL_FACE );
		gl().glDisable( GL_LIGHTING );
		gl().glDisable( GL_COLOR_MATERIAL );
		gl().glDisable( GL_LINE_STIPPLE );

		gl().glClearColor( 0.18f, 0.18f, 0.18f, 1.0f );
		gl().glClear( GL_COLOR_BUFFER_BIT );

		m_scaleX = 0.0f;
		m_scaleY = 0.0f;

		GLuint textureNumber = 0;
		float textureWidth = 0.0f;
		float textureHeight = 0.0f;
		if ( !m_shaderName.empty() ) {
			IShader* shader = QERApp_Shader_ForName( m_shaderName.c_str() );
			if ( shader != nullptr ) {
				if ( qtexture_t* texture = shader->getTexture() ) {
					if ( texture->width > 0 && texture->height > 0 ) {
						textureNumber = texture->texture_number;
						textureWidth = static_cast<float>( texture->width );
						textureHeight = static_cast<float>( texture->height );
					}
				}
				shader->DecRef();
			}
		}

		m_textureWidth = textureWidth;
		m_textureHeight = textureHeight;

		std::vector<std::vector<Vector2>> overlayPolygons;
		std::vector<PatchUVOverlay> overlayPatches;
		std::vector<std::vector<Vector2>> overlayTriSoup;
		const void* triSoupAnchor = nullptr;
		const bool hasFaceOverlay = textureNumber != 0 && GetSelectedFacePolygons( overlayPolygons );
		const bool hasPatchOverlay = textureNumber != 0 && GetSelectedPatchUVs( overlayPatches );
		const bool hasTriSoupOverlay = textureNumber != 0 && GetSelectedTriSoupPolygons( overlayTriSoup, &triSoupAnchor );
		std::vector<TriSoupUVPoint> overlayTriSoupPoints;
		if ( hasTriSoupOverlay ) {
			GetSelectedTriSoupPoints( overlayTriSoupPoints );
			PruneTriSoupPointSelection( overlayTriSoupPoints );
		}
		const bool hasOverlay = hasFaceOverlay || hasPatchOverlay || hasTriSoupOverlay;
		PrunePointSelection( overlayPatches );
		if ( hasOverlay && m_width > 0 && m_height > 0 ) {
			// on a new surface, place the transformation origin at the true center of the
			// UV figure's bounds (it magnet-snaps to the tile grid when dragged) and fit
			// the view to the UV projection (same framing as double-click)
			const void* anchor = nullptr;
			if ( hasFaceOverlay && !g_SelectedFaceInstances.empty() ) {
				anchor = &g_SelectedFaceInstances.last().getFace();
			}
			else if ( hasPatchOverlay ) {
				anchor = overlayPatches.back().patch;
			}
			else if ( hasTriSoupOverlay ) {
				anchor = triSoupAnchor;
			}
			if ( anchor != nullptr && anchor != m_originAnchor ) {
				m_originAnchor = anchor;
				OverlayBounds bounds;
				if ( ComputeOverlayBounds( overlayPolygons, overlayPatches, bounds, hasTriSoupOverlay ? &overlayTriSoup : nullptr ) ) {
					m_origin = Vector2( bounds.MidU(), bounds.MidV() );
					FitViewToBounds( bounds.minU, bounds.minV, bounds.maxU, bounds.maxV, textureWidth, textureHeight );
				}
			}
		}
		else {
			m_originAnchor = nullptr;
		}

		if ( textureNumber != 0 && m_width > 0 && m_height > 0 ) {
			const float pxPerTexel = std::min(
				static_cast<float>( m_width ) / textureWidth,
				static_cast<float>( m_height ) / textureHeight ) * 0.9f * m_zoom;
			m_scaleX = textureWidth * pxPerTexel;
			m_scaleY = textureHeight * pxPerTexel;

			const float halfWidth = static_cast<float>( m_width ) * 0.5f;
			const float halfHeight = static_cast<float>( m_height ) * 0.5f;
			const float uMin = m_center.x() - halfWidth / m_scaleX;
			const float uMax = m_center.x() + halfWidth / m_scaleX;
			const float vMin = m_center.y() - halfHeight / m_scaleY;
			const float vMax = m_center.y() + halfHeight / m_scaleY;

			gl().glEnable( GL_TEXTURE_2D );
			gl().glEnable( GL_BLEND );
			gl().glBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
			gl().glTexEnvi( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );
			gl().glActiveTexture( GL_TEXTURE0 );
			gl().glClientActiveTexture( GL_TEXTURE0 );
			gl().glBindTexture( GL_TEXTURE_2D, textureNumber );
			gl().glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
			gl().glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
			// darken the texture via vertex colour modulation (GL_MODULATE) so the
			// tile grid and transformation origin stay readable on bright textures
			gl().glColor4f( 0.75f, 0.75f, 0.75f, 1.0f );
			gl().glBegin( GL_QUADS );
			gl().glTexCoord2f( uMin, vMin );
			gl().glVertex2f( 0.0f, 0.0f );
			gl().glTexCoord2f( uMax, vMin );
			gl().glVertex2f( static_cast<float>( m_width ), 0.0f );
			gl().glTexCoord2f( uMax, vMax );
			gl().glVertex2f( static_cast<float>( m_width ), static_cast<float>( m_height ) );
			gl().glTexCoord2f( uMin, vMax );
			gl().glVertex2f( 0.0f, static_cast<float>( m_height ) );
			gl().glEnd();
			gl().glBindTexture( GL_TEXTURE_2D, 0 );
			gl().glDisable( GL_TEXTURE_2D );

			// tile grid: one light grey line per texture repeat
			gl().glColor4f( 0.85f, 0.85f, 0.85f, 0.9f );
			gl().glLineWidth( 1.0f );
			gl().glBegin( GL_LINES );
			for ( int i = float_to_integer( std::ceil( uMin ) ); i <= float_to_integer( std::floor( uMax ) ); ++i ) {
				const float x = halfWidth + ( static_cast<float>( i ) - m_center.x() ) * m_scaleX;
				gl().glVertex2f( x, 0.0f );
				gl().glVertex2f( x, static_cast<float>( m_height ) );
			}
			for ( int i = float_to_integer( std::ceil( vMin ) ); i <= float_to_integer( std::floor( vMax ) ); ++i ) {
				const float y = halfHeight + ( static_cast<float>( i ) - m_center.y() ) * m_scaleY;
				gl().glVertex2f( 0.0f, y );
				gl().glVertex2f( static_cast<float>( m_width ), y );
			}
			gl().glEnd();
			gl().glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
			gl().glLineWidth( 1.0f );
			gl().glDisable( GL_BLEND );

			// read-only UV overlay of the selected brush faces (tile space = winding UV)
			if ( hasOverlay ) {
				gl().glEnable( GL_BLEND );
				gl().glBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
				const auto toScreenX = [&]( float u ){ return halfWidth + ( u - m_center.x() ) * m_scaleX; };
				const auto toScreenY = [&]( float v ){ return halfHeight + ( v - m_center.y() ) * m_scaleY; };
				gl().glColor4f( 1.0f, 0.85f, 0.2f, 0.16f );
				for ( const auto& polygon : overlayPolygons ) {
					gl().glBegin( GL_TRIANGLE_FAN );
					for ( const Vector2& p : polygon ) {
						gl().glVertex2f( toScreenX( p.x() ), toScreenY( p.y() ) );
					}
					gl().glEnd();
				}
				gl().glColor4f( 1.0f, 0.9f, 0.25f, 0.95f );
				gl().glLineWidth( 1.0f );
				for ( const auto& polygon : overlayPolygons ) {
					gl().glBegin( GL_LINE_LOOP );
					for ( const Vector2& p : polygon ) {
						gl().glVertex2f( toScreenX( p.x() ), toScreenY( p.y() ) );
					}
					gl().glEnd();
				}

				// UV overlay of selected patches, in their actual stored
				// texture coordinates: filled tessellated surface, outline, control lattice
				// and control-point markers (overlapping bevel/cap vertices overlap here too)
				for ( const PatchUVOverlay& patch : overlayPatches ) {
					const std::size_t gw = patch.gridWidth;
					const std::size_t gh = patch.gridHeight;
					if ( gw >= 2 && gh >= 2 && patch.gridPoints.size() >= gw * gh ) {
						const auto gridAt = [&]( std::size_t r, std::size_t c ) -> const Vector2& {
							return patch.gridPoints[r * gw + c];
						};
						gl().glColor4f( 1.0f, 0.85f, 0.2f, 0.16f );
						gl().glBegin( GL_QUADS );
						for ( std::size_t r = 0; r + 1 < gh; ++r ) {
							for ( std::size_t c = 0; c + 1 < gw; ++c ) {
								const Vector2& p00 = gridAt( r, c );
								const Vector2& p10 = gridAt( r, c + 1 );
								const Vector2& p11 = gridAt( r + 1, c + 1 );
								const Vector2& p01 = gridAt( r + 1, c );
								gl().glVertex2f( toScreenX( p00.x() ), toScreenY( p00.y() ) );
								gl().glVertex2f( toScreenX( p10.x() ), toScreenY( p10.y() ) );
								gl().glVertex2f( toScreenX( p11.x() ), toScreenY( p11.y() ) );
								gl().glVertex2f( toScreenX( p01.x() ), toScreenY( p01.y() ) );
							}
						}
						gl().glEnd();
						gl().glColor4f( 1.0f, 0.9f, 0.25f, 0.95f );
						gl().glBegin( GL_LINE_LOOP );
						for ( std::size_t c = 0; c < gw; ++c ) {
							const Vector2& p = gridAt( 0, c );
							gl().glVertex2f( toScreenX( p.x() ), toScreenY( p.y() ) );
						}
						for ( std::size_t r = 1; r < gh; ++r ) {
							const Vector2& p = gridAt( r, gw - 1 );
							gl().glVertex2f( toScreenX( p.x() ), toScreenY( p.y() ) );
						}
						for ( std::size_t c = gw - 1; c-- > 0; ) {
							const Vector2& p = gridAt( gh - 1, c );
							gl().glVertex2f( toScreenX( p.x() ), toScreenY( p.y() ) );
						}
						for ( std::size_t r = gh - 1; r-- > 0; ) {
							const Vector2& p = gridAt( r, 0 );
							gl().glVertex2f( toScreenX( p.x() ), toScreenY( p.y() ) );
						}
						gl().glEnd();
					}
					if ( patch.width >= 2 && patch.height >= 2
					     && patch.controlPoints.size() >= patch.width * patch.height ) {
						const auto ctrlAt = [&]( std::size_t r, std::size_t c ) -> const Vector2& {
							return patch.controlPoints[r * patch.width + c];
						};
						gl().glColor4f( 1.0f, 0.6f, 0.2f, 0.85f );
						gl().glBegin( GL_LINES );
						for ( std::size_t r = 0; r < patch.height; ++r ) {
							for ( std::size_t c = 0; c + 1 < patch.width; ++c ) {
								const Vector2& a = ctrlAt( r, c );
								const Vector2& b = ctrlAt( r, c + 1 );
								gl().glVertex2f( toScreenX( a.x() ), toScreenY( a.y() ) );
								gl().glVertex2f( toScreenX( b.x() ), toScreenY( b.y() ) );
							}
						}
						for ( std::size_t c = 0; c < patch.width; ++c ) {
							for ( std::size_t r = 0; r + 1 < patch.height; ++r ) {
								const Vector2& a = ctrlAt( r, c );
								const Vector2& b = ctrlAt( r + 1, c );
								gl().glVertex2f( toScreenX( a.x() ), toScreenY( a.y() ) );
								gl().glVertex2f( toScreenX( b.x() ), toScreenY( b.y() ) );
							}
						}
						gl().glEnd();
						const float s = static_cast<float>( m_scale );
						const float vscale = static_cast<float>( g_vertexPointSize ) / 6.0f;
						const bool activePointPatch = m_uvDrag == UVDrag::PatchPoint
						                              && m_dragPointPatch >= 0
						                              && static_cast<std::size_t>( m_dragPointPatch ) < m_dragStartPatches.size()
						                              && m_dragStartPatches[m_dragPointPatch] == patch.patch;
						const auto pointState = [&]( std::size_t i, bool& active, bool& selected ){
							active = activePointPatch && static_cast<int>( i ) == m_dragPointIndex;
							selected = IsPointSelected( patch.patch, static_cast<int>( i ) );
						};
						// dark outline pass (selected/active points slightly larger)
						gl().glColor4f( 0.0f, 0.0f, 0.0f, 0.85f );
						gl().glBegin( GL_QUADS );
						for ( std::size_t i = 0; i < patch.controlPoints.size(); ++i ) {
							bool active = false;
							bool selected = false;
							pointState( i, active, selected );
							const Vector2& p = patch.controlPoints[i];
							const float x = toScreenX( p.x() );
							const float y = toScreenY( p.y() );
							const float half = ( active ? 4.5f : selected ? 3.6f : 3.0f ) * s * vscale;
							gl().glVertex2f( x - half, y - half );
							gl().glVertex2f( x + half, y - half );
							gl().glVertex2f( x + half, y + half );
							gl().glVertex2f( x - half, y + half );
						}
						gl().glEnd();
						// fill pass: vertex preference colors (unselected/selected;
						// active is the selected color lightened toward white)
						for ( std::size_t i = 0; i < patch.controlPoints.size(); ++i ) {
							bool active = false;
							bool selected = false;
							pointState( i, active, selected );
							if ( active ) {
								const auto mix = []( unsigned char c ){
									return static_cast<float>( c ) / 255.0f * 0.5f + 0.5f;
								};
								gl().glColor4f( mix( colour_selected.r ), mix( colour_selected.g ), mix( colour_selected.b ), 1.0f );
							}
							else if ( selected ) {
								gl().glColor4f( colour_selected.r / 255.0f, colour_selected.g / 255.0f, colour_selected.b / 255.0f, 1.0f );
							}
							else {
								gl().glColor4f( colour_vertex.r / 255.0f, colour_vertex.g / 255.0f, colour_vertex.b / 255.0f, 1.0f );
							}
							const Vector2& p = patch.controlPoints[i];
							const float x = toScreenX( p.x() );
							const float y = toScreenY( p.y() );
							const float half = ( active ? 3.2f : selected ? 2.6f : 2.0f ) * s * vscale;
							gl().glBegin( GL_QUADS );
							gl().glVertex2f( x - half, y - half );
							gl().glVertex2f( x + half, y - half );
							gl().glVertex2f( x + half, y + half );
							gl().glVertex2f( x - half, y + half );
							gl().glEnd();
						}
					}
				}

				// Per-surface trisoup UV figure: stored per-corner UVs of the selected
				// trisoup faces (all faces, or selected face components). Drawn in a
				// cool colour to distinguish it from the brush-face figure; the yellow
				// handles below transform the whole surface (UV shell) as one.
				if ( !overlayTriSoup.empty() ) {
					gl().glColor4f( 0.3f, 0.8f, 1.0f, 0.14f );
					for ( const auto& polygon : overlayTriSoup ) {
						gl().glBegin( GL_TRIANGLE_FAN );
						for ( const Vector2& p : polygon ) {
							gl().glVertex2f( toScreenX( p.x() ), toScreenY( p.y() ) );
						}
						gl().glEnd();
					}
					gl().glColor4f( 0.35f, 0.85f, 1.0f, 0.95f );
					gl().glLineWidth( 1.0f );
					for ( const auto& polygon : overlayTriSoup ) {
						gl().glBegin( GL_LINE_LOOP );
						for ( const Vector2& p : polygon ) {
							gl().glVertex2f( toScreenX( p.x() ), toScreenY( p.y() ) );
						}
						gl().glEnd();
					}
					// Per-corner UV points (per-vertex UV editing): drawn like patch
					// control points with vertex preference colours; selected corners
					// use the selected colour, the actively dragged one is lightened.
					if ( !overlayTriSoupPoints.empty() ) {
						const float ps = static_cast<float>( m_scale );
						const float vscale = static_cast<float>( g_vertexPointSize ) / 6.0f;
						const bool activeDrag = m_uvDrag == UVDrag::TriSoupPoint;
						const auto pointState = [&]( const TriSoupPointKey& key, bool& active, bool& selected ){
							active = activeDrag && key == m_dragTriSoupPoint;
							selected = activeDrag ? ( std::find( m_dragMovingTriSoupPoints.begin(), m_dragMovingTriSoupPoints.end(), key ) != m_dragMovingTriSoupPoints.end() )
							                      : ( m_selectedTriSoupPoints.find( key ) != m_selectedTriSoupPoints.end() );
						};
						gl().glColor4f( 0.0f, 0.0f, 0.0f, 0.85f );
						gl().glBegin( GL_QUADS );
						for ( const TriSoupUVPoint& point : overlayTriSoupPoints )
						{
							bool active = false;
							bool selected = false;
							pointState( point.key, active, selected );
							const float x = toScreenX( point.uv.x() );
							const float y = toScreenY( point.uv.y() );
							const float half = ( active ? 4.5f : selected ? 3.6f : 3.0f ) * ps * vscale;
							gl().glVertex2f( x - half, y - half );
							gl().glVertex2f( x + half, y - half );
							gl().glVertex2f( x + half, y + half );
							gl().glVertex2f( x - half, y + half );
						}
						gl().glEnd();
						for ( const TriSoupUVPoint& point : overlayTriSoupPoints )
						{
							bool active = false;
							bool selected = false;
							pointState( point.key, active, selected );
							if ( active ) {
								const auto mix = []( unsigned char c ){
									return static_cast<float>( c ) / 255.0f * 0.5f + 0.5f;
								};
								gl().glColor4f( mix( colour_selected.r ), mix( colour_selected.g ), mix( colour_selected.b ), 1.0f );
							}
							else if ( selected ) {
								gl().glColor4f( colour_selected.r / 255.0f, colour_selected.g / 255.0f, colour_selected.b / 255.0f, 1.0f );
							}
							else {
								gl().glColor4f( colour_vertex.r / 255.0f, colour_vertex.g / 255.0f, colour_vertex.b / 255.0f, 1.0f );
							}
							const float x = toScreenX( point.uv.x() );
							const float y = toScreenY( point.uv.y() );
							const float half = ( active ? 3.2f : selected ? 2.6f : 2.0f ) * ps * vscale;
							gl().glBegin( GL_QUADS );
							gl().glVertex2f( x - half, y - half );
							gl().glVertex2f( x + half, y - half );
							gl().glVertex2f( x + half, y + half );
							gl().glVertex2f( x - half, y + half );
							gl().glEnd();
						}
					}
				}

				// UV shape handles (screen-space sized): four edge squares for scaling
				// in U or V about the origin, and a rotation knob above the top edge.
				// Handles transform the whole selected figure: brush faces, whole
				// patches and whole trisoup surfaces alike.
				OverlayBounds bounds;
				if ( hasOverlay && GetHandleBounds( bounds ) ) {
					const float s = static_cast<float>( m_scale );
					const auto drawQuad = [&]( const QPointF& center, float half ){
						const float x = static_cast<float>( center.x() );
						const float y = static_cast<float>( center.y() );
						gl().glBegin( GL_QUADS );
						gl().glVertex2f( x - half, y - half );
						gl().glVertex2f( x + half, y - half );
						gl().glVertex2f( x + half, y + half );
						gl().glVertex2f( x - half, y + half );
						gl().glEnd();
					};
					const auto drawDisk = [&]( const QPointF& center, float radius ){
						gl().glBegin( GL_TRIANGLE_FAN );
						gl().glVertex2f( static_cast<float>( center.x() ), static_cast<float>( center.y() ) );
						for ( int i = 0; i <= 20; ++i ) {
							const float a = static_cast<float>( i ) * static_cast<float>( c_2pi / 20.0 );
							gl().glVertex2f( static_cast<float>( center.x() ) + std::cos( a ) * radius,
							                 static_cast<float>( center.y() ) + std::sin( a ) * radius );
						}
						gl().glEnd();
					};
					const QPointF left = ScaleHandleScreenPos( bounds, UVHandle::ScaleLeft, hasPatchOverlay );
					const QPointF right = ScaleHandleScreenPos( bounds, UVHandle::ScaleRight, hasPatchOverlay );
					const QPointF top = ScaleHandleScreenPos( bounds, UVHandle::ScaleTop, hasPatchOverlay );
					const QPointF bottom = ScaleHandleScreenPos( bounds, UVHandle::ScaleBottom, hasPatchOverlay );
					const QPointF origin = OriginScreenPos();
					const QPointF knob = RotateHandlePos();
					// rotation stem: dark underlay then yellow line from the pivot to the knob
					gl().glColor4f( 0.0f, 0.0f, 0.0f, 0.9f );
					gl().glLineWidth( 3.0f * s );
					gl().glBegin( GL_LINES );
					gl().glVertex2f( static_cast<float>( origin.x() ), static_cast<float>( origin.y() ) );
					gl().glVertex2f( static_cast<float>( knob.x() ), static_cast<float>( knob.y() ) );
					gl().glEnd();
					gl().glColor4f( 1.0f, 0.9f, 0.25f, 1.0f );
					gl().glLineWidth( 1.0f );
					gl().glBegin( GL_LINES );
					gl().glVertex2f( static_cast<float>( origin.x() ), static_cast<float>( origin.y() ) );
					gl().glVertex2f( static_cast<float>( knob.x() ), static_cast<float>( knob.y() ) );
					gl().glEnd();
					// handles: dark outline then yellow fill
					gl().glColor4f( 0.0f, 0.0f, 0.0f, 0.9f );
					for ( const QPointF& p : { left, right, top, bottom } ) {
						drawQuad( p, 6.0f * s );
					}
					drawDisk( knob, 6.0f * s );
					gl().glColor4f( 1.0f, 0.9f, 0.25f, 1.0f );
					for ( const QPointF& p : { left, right, top, bottom } ) {
						drawQuad( p, 4.0f * s );
					}
					drawDisk( knob, 4.0f * s );
				}
				gl().glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
				gl().glLineWidth( 1.0f );
				gl().glDisable( GL_BLEND );
			}

			// transformation origin: two short axis arms (red = U, green = V) like the UV
			// Tool's pivot, independent of the tile grid (which only moves with the
			// texture itself: pan/zoom/drag/scale)
			const float originX = halfWidth + ( m_origin.x() - m_center.x() ) * m_scaleX;
			const float originY = halfHeight + ( m_origin.y() - m_center.y() ) * m_scaleY;
			gl().glEnable( GL_BLEND );
			gl().glBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
			const float arm = 24.0f * static_cast<float>( m_scale );
			const float thickness = ( m_draggingOrigin ? 4.0f : 2.0f ) * static_cast<float>( m_scale );
			const float pad = 1.5f * static_cast<float>( m_scale );
			// draw the arms as quads rather than wide GL lines: wide line rasterization
			// varies between drivers (and has been seen to distort the arm length);
			// the dark pass is an outline that keeps the arms readable over any texture
			const auto drawCross = [&]( float halfLength, float halfThickness, float red, float green, float blue, float alpha ){
				gl().glColor4f( red, green, blue, alpha );
				gl().glBegin( GL_QUADS );
				// horizontal arm (U)
				gl().glVertex2f( originX - halfLength, originY - halfThickness );
				gl().glVertex2f( originX + halfLength, originY - halfThickness );
				gl().glVertex2f( originX + halfLength, originY + halfThickness );
				gl().glVertex2f( originX - halfLength, originY + halfThickness );
				// vertical arm (V)
				gl().glVertex2f( originX - halfThickness, originY - halfLength );
				gl().glVertex2f( originX + halfThickness, originY - halfLength );
				gl().glVertex2f( originX + halfThickness, originY + halfLength );
				gl().glVertex2f( originX - halfThickness, originY + halfLength );
				gl().glEnd();
			};
			drawCross( arm + pad, thickness * 0.5f + pad, 0.0f, 0.0f, 0.0f, 0.9f );
			drawCross( arm, thickness * 0.5f, 1.0f, 0.15f, 0.15f, 1.0f );
			{
				// vertical arm in green on top
				gl().glColor4f( 0.15f, 0.95f, 0.15f, 1.0f );
				gl().glBegin( GL_QUADS );
				gl().glVertex2f( originX - thickness * 0.5f, originY - arm );
				gl().glVertex2f( originX + thickness * 0.5f, originY - arm );
				gl().glVertex2f( originX + thickness * 0.5f, originY + arm );
				gl().glVertex2f( originX - thickness * 0.5f, originY + arm );
				gl().glEnd();
			}
			gl().glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
			gl().glLineWidth( 1.0f );
			gl().glDisable( GL_BLEND );
		}

		GlobalOpenGL_debugAssertNoErrors();
	}
	void mousePressEvent( QMouseEvent *event ) override {
		if ( event->button() == Qt::RightButton ) {
			m_panning = true;
			m_lastMouse = QPointF( event->pos() ) * m_scale;
			setCursor( Qt::ClosedHandCursor );
			event->accept();
			return;
		}
		if ( event->button() == Qt::LeftButton && !m_panning ) {
			const QPointF position = QPointF( event->pos() ) * m_scale;
			if ( OriginHit( position ) ) {
				m_draggingOrigin = true;
				m_originGrab = m_origin - TileAt( position );
				setCursor( Qt::ClosedHandCursor );
				event->accept();
				return;
			}
			OverlayBounds bounds;
			std::vector<PatchUVOverlay> pointPatches;
			const bool hasPatches = GetSelectedPatchUVs( pointPatches );
			if ( m_scaleX > 0.0f && m_scaleY > 0.0f && GetHandleBounds( bounds ) ) {
				const UVHandle handle = HandleAt( position, bounds, hasPatches );
				const Vector2 tile = TileAt( position );
				if ( handle == UVHandle::Rotate ) {
					CaptureDragStart();
					m_dragTriSoupSelectionOnly = HasTriSoupSelectionTransformTarget();
					m_uvDrag = UVDrag::Rotate;
					m_dragOrigin = m_origin;
					m_rotateLastAngle = RotationAngleAt( tile );
					m_rotateAccum = 0.0f;
					m_uvDragIdentity = true;
					setCursor( Qt::ClosedHandCursor );
					event->accept();
					return;
				}
				// Scaling pivots on the opposite edge center (that side stays
				// locked); the transformation origin is only for rotating.
				// The side handles always manipulate the whole surface, in
				// every edit mode (also for patches), so this applies always.
				if ( handle == UVHandle::ScaleLeft || handle == UVHandle::ScaleRight ) {
					CaptureDragStart();
					m_dragTriSoupSelectionOnly = HasTriSoupSelectionTransformTarget();
					m_uvDrag = UVDrag::ScaleU;
					m_dragOrigin = Vector2( handle == UVHandle::ScaleLeft ? bounds.maxU : bounds.minU, bounds.MidV() );
					m_dragStartBounds = bounds;
					m_dragEdge = handle == UVHandle::ScaleLeft ? bounds.minU : bounds.maxU;
					m_dragGrab = Vector2( m_dragEdge - tile.x(), 0.0f );
					m_uvDragIdentity = true;
					setCursor( Qt::SizeHorCursor );
					event->accept();
					return;
				}
				if ( handle == UVHandle::ScaleTop || handle == UVHandle::ScaleBottom ) {
					CaptureDragStart();
					m_dragTriSoupSelectionOnly = HasTriSoupSelectionTransformTarget();
					m_uvDrag = UVDrag::ScaleV;
					m_dragOrigin = Vector2( bounds.MidU(), handle == UVHandle::ScaleTop ? bounds.maxV : bounds.minV );
					m_dragStartBounds = bounds;
					m_dragEdge = handle == UVHandle::ScaleTop ? bounds.minV : bounds.maxV;
					m_dragGrab = Vector2( 0.0f, m_dragEdge - tile.y() );
					m_uvDragIdentity = true;
					setCursor( Qt::SizeVerCursor );
					event->accept();
					return;
				}
				int pointPatch = -1;
				int pointIndex = -1;
				if ( m_editMode != UVEditMode::Figure && hasPatches
				     && PatchControlPointAt( pointPatches, position, pointPatch, pointIndex )
				     && pointPatch >= 0 && pointIndex >= 0
				     && static_cast<std::size_t>( pointPatch ) < pointPatches.size()
				     && pointPatches[pointPatch].width > 0 && pointPatches[pointPatch].height > 0 ) {
					CaptureDragStart();
					Patch* pressedPatch = const_cast<Patch*>( pointPatches[pointPatch].patch );
					const std::size_t patchWidth = pointPatches[pointPatch].width;
					const std::size_t patchHeight = pointPatches[pointPatch].height;
					const int row = static_cast<int>( pointIndex / static_cast<int>( patchWidth ) );
					const int col = static_cast<int>( pointIndex % static_cast<int>( patchWidth ) );
					std::vector<int> unit;
					if ( m_editMode == UVEditMode::Rows ) {
						for ( std::size_t cc = 0; cc < patchWidth; ++cc ) {
							unit.push_back( static_cast<int>( row * static_cast<int>( patchWidth ) + static_cast<int>( cc ) ) );
						}
					}
					else if ( m_editMode == UVEditMode::Columns ) {
						for ( std::size_t rr = 0; rr < patchHeight; ++rr ) {
							unit.push_back( static_cast<int>( rr * static_cast<int>( patchWidth ) + col ) );
						}
					}
					else {
						unit.push_back( pointIndex );
					}
					auto& selection = m_selectedPoints[pressedPatch];
					m_selectedPointDims[pressedPatch] = { patchWidth, patchHeight };
					bool deselectedOnly = false;
					if ( event->modifiers() & Qt::ShiftModifier ) {
						bool allSelected = true;
						for ( int idx : unit ) {
							if ( selection.count( idx ) == 0 ) {
								allSelected = false;
								break;
							}
						}
						if ( allSelected ) {
							for ( int idx : unit ) {
								selection.erase( idx );
							}
							deselectedOnly = true;
						}
						else {
							for ( int idx : unit ) {
								selection.insert( idx );
							}
						}
					}
					else {
						bool subset = true;
						for ( int idx : unit ) {
							if ( selection.count( idx ) == 0 ) {
								subset = false;
								break;
							}
						}
						if ( !subset ) {
							selection.clear();
							for ( int idx : unit ) {
								selection.insert( idx );
							}
						}
					}
					if ( selection.empty() ) {
						m_selectedPoints.erase( pressedPatch );
						m_selectedPointDims.erase( pressedPatch );
					}
					if ( deselectedOnly ) {
						m_dragMovingPoints.clear();
						update();
						event->accept();
						return;
					}
					// resolve the selection against the drag-start patches
					m_dragMovingPoints.clear();
					for ( const auto& entry : m_selectedPoints ) {
						for ( std::size_t pi = 0; pi < m_dragStartPatches.size(); ++pi ) {
							if ( m_dragStartPatches[pi] != entry.first ) {
								continue;
							}
							for ( int idx : entry.second ) {
								if ( pi < m_dragStartPatchUVs.size()
								     && idx >= 0 && static_cast<std::size_t>( idx ) < m_dragStartPatchUVs[pi].size() ) {
									m_dragMovingPoints.emplace_back( static_cast<int>( pi ), idx );
								}
							}
						}
					}
					int pressedDragPatch = -1;
					for ( std::size_t pi = 0; pi < m_dragStartPatches.size(); ++pi ) {
						if ( m_dragStartPatches[pi] == pressedPatch ) {
							pressedDragPatch = static_cast<int>( pi );
							break;
						}
					}
					if ( m_dragMovingPoints.empty() && pressedDragPatch >= 0 ) {
						m_dragMovingPoints.emplace_back( pressedDragPatch, pointIndex );
					}
					if ( pressedDragPatch < 0 ) {
						m_dragMovingPoints.clear();
						update();
						event->accept();
						return;
					}
					m_uvDrag = UVDrag::PatchPoint;
					m_dragPointPatch = pressedDragPatch;
					m_dragPointIndex = pointIndex;
					if ( static_cast<std::size_t>( pressedDragPatch ) < m_dragStartPatchUVs.size()
					     && static_cast<std::size_t>( pointIndex ) < m_dragStartPatchUVs[pressedDragPatch].size() ) {
						m_dragPointStartUV = m_dragStartPatchUVs[pressedDragPatch][pointIndex];
					}
					m_dragPointGrab = m_dragPointStartUV - tile;
					m_uvDragIdentity = true;
					setCursor( Qt::ClosedHandCursor );
					event->accept();
					return;
				}
				std::vector<TriSoupUVPoint> trisoupPoints;
				TriSoupPointKey trisoupPoint;
				if ( m_editMode != UVEditMode::Figure
				     && GetSelectedTriSoupPoints( trisoupPoints )
				     && TriSoupCornerAt( trisoupPoints, position, trisoupPoint ) ) {
					CaptureDragStart();
					const std::vector<TriSoupPointKey> unit = TriSoupPointUnit( trisoupPoint, trisoupPoints );
					bool allSelected = !unit.empty();
					for ( const TriSoupPointKey& key : unit ) {
						if ( m_selectedTriSoupPoints.find( key ) == m_selectedTriSoupPoints.end() ) {
							allSelected = false;
							break;
						}
					}
					bool deselectedOnly = false;
					if ( event->modifiers() & Qt::ShiftModifier ) {
						if ( allSelected ) {
							for ( const TriSoupPointKey& key : unit ) {
								m_selectedTriSoupPoints.erase( key );
							}
							deselectedOnly = true;
						}
						else {
							for ( const TriSoupPointKey& key : unit ) {
								m_selectedTriSoupPoints.insert( key );
							}
						}
					}
					else {
						if ( !allSelected ) {
							m_selectedTriSoupPoints.clear();
							for ( const TriSoupPointKey& key : unit ) {
								m_selectedTriSoupPoints.insert( key );
							}
						}
					}
					if ( deselectedOnly ) {
						m_dragMovingTriSoupPoints.clear();
						update();
						event->accept();
						return;
					}
					m_dragMovingTriSoupPoints.clear();
					for ( const TriSoupPointKey& key : m_selectedTriSoupPoints ) {
						if ( std::find( m_dragStartTriSoups.begin(), m_dragStartTriSoups.end(), key.triSoup ) != m_dragStartTriSoups.end() ) {
							m_dragMovingTriSoupPoints.push_back( key );
						}
					}
					if ( m_dragMovingTriSoupPoints.empty() ) {
						m_dragMovingTriSoupPoints.push_back( trisoupPoint );
					}
					// dragged corner's drag-start UV (for snapping the pressed corner)
					bool haveStart = false;
					for ( std::size_t ti = 0; ti != m_dragStartTriSoups.size() && !haveStart; ++ti )
					{
						if ( m_dragStartTriSoups[ti] != trisoupPoint.triSoup || ti >= m_dragStartTriSoupUVs.size() ) {
							continue;
						}
						const auto& start = m_dragStartTriSoupUVs[ti];
						if ( trisoupPoint.face < start.size() && !start[trisoupPoint.face].empty()
						     && trisoupPoint.corner < start[trisoupPoint.face].size() ) {
							m_dragTriSoupPointStartUV = start[trisoupPoint.face][trisoupPoint.corner];
							haveStart = true;
						}
					}
					if ( !haveStart ) {
						m_dragMovingTriSoupPoints.clear();
						update();
						event->accept();
						return;
					}
					m_dragTriSoupPoint = trisoupPoint;
					m_dragStartTile = tile;
					m_uvDrag = UVDrag::TriSoupPoint;
					m_uvDragIdentity = true;
					setCursor( Qt::ClosedHandCursor );
					event->accept();
					return;
				}
				if ( OverlayHit( position ) ) {
					CaptureDragStart();
					m_dragTriSoupSelectionOnly = false;
					m_uvDrag = UVDrag::Translate;
					m_dragOrigin = m_origin;
					m_dragStartTile = tile;
					m_dragStartBounds = bounds;
					m_uvDragIdentity = true;
					setCursor( Qt::ClosedHandCursor );
					event->accept();
					return;
				}
			}
			// clicking empty space in a point edit mode clears the trisoup corner selection
			if ( m_editMode != UVEditMode::Figure && !m_selectedTriSoupPoints.empty() ) {
				m_selectedTriSoupPoints.clear();
				update();
			}
		}
		QOpenGLWidget::mousePressEvent( event );
	}
	void mouseMoveEvent( QMouseEvent *event ) override {
		const QPointF position = QPointF( event->pos() ) * m_scale;
		if ( m_draggingOrigin ) {
			if ( m_scaleX > 0.0f && m_scaleY > 0.0f ) {
				const Vector2 target = SnapToGrid( TileAt( position ) + m_originGrab );
				if ( !( target == m_origin ) ) {
					m_origin = target;
					update();
				}
			}
			event->accept();
			return;
		}
		if ( m_uvDrag != UVDrag::None ) {
			const Vector2 tile = TileAt( position );
			if ( m_uvDrag == UVDrag::Translate ) {
				Vector2 rawDelta = tile - m_dragStartTile;
				int lockedAxis = 0;
				if ( event->modifiers() & Qt::ShiftModifier ) {
					rawDelta = ConstrainTranslateDelta( rawDelta, lockedAxis );
				}
				Vector2 delta = SnapTranslateDelta( rawDelta, m_dragStartBounds );
				if ( lockedAxis == 1 ) {
					delta.y() = 0.0f;
				}
				else if ( lockedAxis == 2 ) {
					delta.x() = 0.0f;
				}
				ApplyUVTransform( matrix4_translation_for_vec3( Vector3( delta.x(), delta.y(), 0.0f ) ) );
			}
			else if ( m_uvDrag == UVDrag::ScaleU ) {
				const bool proportional = ( event->modifiers() & Qt::ShiftModifier ) != 0;
				float target = tile.x() + m_dragGrab.x();
				target += SnapEdgeDelta( target, m_scaleX );
				const float denom = m_dragEdge - m_dragOrigin.x();
				if ( std::fabs( denom ) > 1e-5f ) {
					float factor = ( target - m_dragOrigin.x() ) / denom;
					if ( std::fabs( factor ) < 0.01f ) {
						factor = factor < 0.0f ? -0.01f : 0.01f;
					}
					// Shift scales U and V by the same factor, keeping the UV proportions
					const float factorX = factor;
					const float factorY = proportional ? factor : 1.0f;
					Matrix4 transform = g_matrix4_identity;
					matrix4_pivoted_scale_by_vec3( transform, Vector3( factorX, factorY, 1.0f ),
					                               Vector3( m_dragOrigin.x(), m_dragOrigin.y(), 0.0f ) );
					ApplyUVTransform( transform );
				}
			}
			else if ( m_uvDrag == UVDrag::ScaleV ) {
				const bool proportional = ( event->modifiers() & Qt::ShiftModifier ) != 0;
				float target = tile.y() + m_dragGrab.y();
				target += SnapEdgeDelta( target, m_scaleY );
				const float denom = m_dragEdge - m_dragOrigin.y();
				if ( std::fabs( denom ) > 1e-5f ) {
					float factor = ( target - m_dragOrigin.y() ) / denom;
					if ( std::fabs( factor ) < 0.01f ) {
						factor = factor < 0.0f ? -0.01f : 0.01f;
					}
					// Shift scales U and V by the same factor, keeping the UV proportions
					const float factorX = proportional ? factor : 1.0f;
					const float factorY = factor;
					Matrix4 transform = g_matrix4_identity;
					matrix4_pivoted_scale_by_vec3( transform, Vector3( factorX, factorY, 1.0f ),
					                               Vector3( m_dragOrigin.x(), m_dragOrigin.y(), 0.0f ) );
					ApplyUVTransform( transform );
				}
			}
			else if ( m_uvDrag == UVDrag::Rotate ) {
				const float angle = RotationAngleAt( tile );
				float delta = angle - m_rotateLastAngle;
				while ( delta > static_cast<float>( c_pi ) ) {
					delta -= static_cast<float>( c_2pi );
				}
				while ( delta < -static_cast<float>( c_pi ) ) {
					delta += static_cast<float>( c_2pi );
				}
				m_rotateLastAngle = angle;
				m_rotateAccum += delta;
				float applied = m_rotateAccum;
				if ( event->modifiers() & Qt::ShiftModifier ) {
					const float step = static_cast<float>( c_pi / 12.0 ); // 15 degrees
					applied = std::round( applied / step ) * step;
				}
				ApplyUVTransform( BuildRotationTransform( applied ) );
			}
			else if ( m_uvDrag == UVDrag::PatchPoint ) {
				Vector2 delta = ( tile + m_dragPointGrab ) - m_dragPointStartUV;
				int lockedAxis = 0;
				if ( event->modifiers() & Qt::ShiftModifier ) {
					delta = ConstrainTranslateDelta( delta, lockedAxis );
				}
				Vector2 target = m_dragPointStartUV + delta;
				target = SnapToGrid( target );
				if ( lockedAxis == 1 ) {
					target.y() = m_dragPointStartUV.y();
				}
				else if ( lockedAxis == 2 ) {
					target.x() = m_dragPointStartUV.x();
				}
				ApplyPatchGroupDrag( target - m_dragPointStartUV );
			}
			else if ( m_uvDrag == UVDrag::TriSoupPoint ) {
				Vector2 delta = tile - m_dragStartTile;
				int lockedAxis = 0;
				if ( event->modifiers() & Qt::ShiftModifier ) {
					delta = ConstrainTranslateDelta( delta, lockedAxis );
				}
				Vector2 target = m_dragTriSoupPointStartUV + delta;
				target = SnapTriSoupPointTarget( target, m_dragTriSoupPoint );
				if ( lockedAxis == 1 ) {
					target.y() = m_dragTriSoupPointStartUV.y();
				}
				else if ( lockedAxis == 2 ) {
					target.x() = m_dragTriSoupPointStartUV.x();
				}
				ApplyTriSoupPointDrag( target - m_dragTriSoupPointStartUV );
			}
			event->accept();
			return;
		}
		if ( m_panning ) {
			const QPointF delta = position - m_lastMouse;
			m_lastMouse = position;
			if ( m_scaleX > 0.0f && m_scaleY > 0.0f ) {
				m_center.x() -= static_cast<float>( delta.x() ) / m_scaleX;
				m_center.y() -= static_cast<float>( delta.y() ) / m_scaleY;
				update();
			}
			event->accept();
			return;
		}
		if ( m_scaleX > 0.0f ) {
			if ( OriginHit( position ) ) {
				setCursor( Qt::OpenHandCursor );
			}
			else {
				OverlayBounds bounds;
				std::vector<PatchUVOverlay> pointPatches;
				const bool hasPatches = GetSelectedPatchUVs( pointPatches );
				bool handled = false;
				if ( m_scaleY > 0.0f && GetHandleBounds( bounds ) ) {
					const UVHandle handle = HandleAt( position, bounds, hasPatches );
					if ( handle == UVHandle::ScaleLeft || handle == UVHandle::ScaleRight ) {
						setCursor( Qt::SizeHorCursor );
						handled = true;
					}
					else if ( handle == UVHandle::ScaleTop || handle == UVHandle::ScaleBottom ) {
						setCursor( Qt::SizeVerCursor );
						handled = true;
					}
					else if ( handle == UVHandle::Rotate ) {
						setCursor( Qt::CrossCursor );
						handled = true;
					}
					else {
						int pointPatch = -1;
						int pointIndex = -1;
						if ( m_editMode != UVEditMode::Figure && hasPatches
						     && PatchControlPointAt( pointPatches, position, pointPatch, pointIndex ) ) {
							setCursor( Qt::PointingHandCursor );
							handled = true;
						}
						else if ( m_editMode != UVEditMode::Figure
						          && ( [&](){
							          std::vector<TriSoupUVPoint> trisoupPoints;
							          TriSoupPointKey key;
							          return GetSelectedTriSoupPoints( trisoupPoints ) && TriSoupCornerAt( trisoupPoints, position, key );
						          } )() ) {
							setCursor( Qt::PointingHandCursor );
							handled = true;
						}
						else if ( OverlayHit( position ) ) {
							setCursor( Qt::SizeAllCursor );
							handled = true;
						}
					}
				}
				if ( !handled ) {
					unsetCursor();
				}
			}
		}
		QOpenGLWidget::mouseMoveEvent( event );
	}
	void mouseReleaseEvent( QMouseEvent *event ) override {
		if ( event->button() == Qt::LeftButton && m_draggingOrigin ) {
			m_draggingOrigin = false;
			unsetCursor();
			event->accept();
			return;
		}
		if ( event->button() == Qt::LeftButton && m_uvDrag != UVDrag::None ) {
			FinishUVDrag();
			event->accept();
			return;
		}
		if ( event->button() == Qt::RightButton && m_panning ) {
			m_panning = false;
			unsetCursor();
			event->accept();
			return;
		}
		QOpenGLWidget::mouseReleaseEvent( event );
	}
	void mouseDoubleClickEvent( QMouseEvent *event ) override {
		if ( event->button() != Qt::LeftButton || m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			QOpenGLWidget::mouseDoubleClickEvent( event );
			return;
		}
		// fit the view to the selected surface's UV projection; with no overlay,
		// reset to one centered texture tile
		const float oldZoom = m_zoom;
		OverlayBounds bounds;
		std::vector<std::vector<Vector2>> facePolygons;
		std::vector<PatchUVOverlay> patches;
		std::vector<std::vector<Vector2>> trisoupPolygons;
		const bool hasFaces = GetSelectedFacePolygons( facePolygons );
		const bool hasPatches = GetSelectedPatchUVs( patches );
		const bool hasTriSoup = GetSelectedTriSoupPolygons( trisoupPolygons );
		if ( ( hasFaces || hasPatches || hasTriSoup )
		     && ComputeOverlayBounds( facePolygons, patches, bounds, hasTriSoup ? &trisoupPolygons : nullptr ) ) {
			FitViewToBounds( bounds.minU, bounds.minV, bounds.maxU, bounds.maxV, m_textureWidth, m_textureHeight );
		}
		else {
			m_center = Vector2( 0.5f, 0.5f );
			m_zoom = 1.0f;
		}
		if ( oldZoom > 0.0f ) {
			const float ratio = m_zoom / oldZoom;
			m_scaleX *= ratio;
			m_scaleY *= ratio;
		}
		update();
		event->accept();
	}
	void wheelEvent( QWheelEvent *event ) override {
		const int delta = event->angleDelta().y();
		if ( delta == 0 || m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			event->ignore();
			return;
		}
		const float oldZoom = m_zoom;
		const float steps = static_cast<float>( delta ) / 120.0f;
		const float newZoom = std::clamp( oldZoom * std::pow( 1.25f, steps ), kMinZoom, kMaxZoom );
		if ( newZoom == oldZoom ) {
			event->accept();
			return;
		}
		// zoom around the cursor: keep the tile coordinate under the pointer fixed
		const QPointF position = event->position() * m_scale;
		const Vector2 cursorTile = TileAt( position );
		const float ratio = newZoom / oldZoom;
		m_zoom = newZoom;
		m_scaleX *= ratio;
		m_scaleY *= ratio;
		m_center = Vector2( cursorTile.x() - ( static_cast<float>( position.x() ) - m_width * 0.5f ) / m_scaleX,
		                    cursorTile.y() - ( static_cast<float>( position.y() ) - m_height * 0.5f ) / m_scaleY );
		update();
		event->accept();
	}
};

// Event filter on the page content widget: pages receive Show each time their tab
// becomes current (and when the window is shown with this tab current), which is
// when the fields and the preview need to catch up with the current selection.
class SurfacePageEvents : public QObject
{
	Callback<void()> m_onShow;
public:
	explicit SurfacePageEvents( const Callback<void()>& onShow ) : m_onShow( onShow ){
	}
protected:
	bool eventFilter( QObject *obj, QEvent *event ) override {
		if ( event->type() == QEvent::Show ) {
			m_onShow();
			// clear focus widget while showing to keep global shortcuts working
			QTimer::singleShot( 0, [obj](){
				auto *widget = static_cast<QWidget*>( obj );
				if ( widget->focusWidget() != nullptr )
					widget->focusWidget()->clearFocus();
			} );
		}
		return QObject::eventFilter( obj, event );
	}
};

class SurfaceInspector
{
	void BuildPage( QWidget* content );

	SurfaceTextureView* m_textureView = nullptr;
	QWidget* m_page = nullptr;     // scroll area tab page in GroupDlg
	NonModalEntry *m_textureEntry = nullptr;

	// Brush/patch-only controls (numeric texdef block, Texturing buttons,
	// flags) are hidden while a trisoup is selected, and trisoup-only Auto UV
	// controls are hidden otherwise; only the texture preview + entry are shared.
	std::vector<QWidget*> m_nonTriSoupControls;
	std::vector<QWidget*> m_triSoupOnlyControls;
	QComboBox* m_triSoupAxis = nullptr;
	DoubleSpinBox* m_triSoupScaleU = nullptr;
	DoubleSpinBox* m_triSoupScaleV = nullptr;

	IdleDraw m_idleDraw;

	QCheckBox* m_surfaceFlags[32];
	QCheckBox* m_contentFlags[32];

	NonModalEntry *m_valueEntry = nullptr;
public:

	float m_fitHorizontal;
	float m_fitVertical;

	Increment m_hshiftIncrement;
	Increment m_vshiftIncrement;
	Increment m_hscaleIncrement;
	Increment m_vscaleIncrement;
	Increment m_rotateIncrement;

	SurfaceInspector() :
		m_idleDraw( UpdateCaller( *this ) ),
		m_hshiftIncrement( g_si_globals.shift[0] ),
		m_vshiftIncrement( g_si_globals.shift[1] ),
		m_hscaleIncrement( g_si_globals.scale[0] ),
		m_vscaleIncrement( g_si_globals.scale[1] ),
		m_rotateIncrement( g_si_globals.rotate ){
		m_fitVertical = 1;
		m_fitHorizontal = 1;
	}
	~SurfaceInspector(){
		destroyWindow();
	}

	QWidget* constructWindow( QWidget* main_window ){
		auto *scroll = new QScrollArea( main_window );
		scroll->setFrameShape( QFrame::NoFrame );
		scroll->setWidgetResizable( true );
		// vertical scrolling only: the panel width is the window width (minus the
		// scrollbar) and that width decides whether scrolling is needed
		scroll->setHorizontalScrollBarPolicy( Qt::ScrollBarPolicy::ScrollBarAlwaysOff );
		// always reserve the vertical scrollbar (Qt shows it disabled when content fits)
		// so the content width never jumps when scrolling toggles on/off
		scroll->setVerticalScrollBarPolicy( Qt::ScrollBarPolicy::ScrollBarAlwaysOn );
		m_page = scroll;

		auto *content = new QWidget;
		auto *events = new SurfacePageEvents( UpdateCaller( *this ) );
		events->setParent( content );
		content->installEventFilter( events );
		BuildPage( content ); // widget's layout must be set before setWidget
		scroll->setWidget( content );

		QObject::connect( scroll, &QObject::destroyed, [this](){
			m_page = nullptr;
			m_textureView = nullptr;
		} );
		AddGridChangeCallback( FreeCaller<void(), SurfaceInspector_GridChange>() );
		return scroll;
	}
	void destroyWindow(){
		if ( m_page != nullptr ) {
			m_idleDraw.flush(); // stop a pending refresh that reads the page widgets
			QWidget* page = m_page;
			m_page = nullptr;
			m_textureView = nullptr;
			m_nonTriSoupControls.clear();
			m_triSoupOnlyControls.clear();
			m_triSoupAxis = nullptr;
			m_triSoupScaleU = nullptr;
			m_triSoupScaleV = nullptr;
			delete page;
		}
	}
	QWidget* page() const {
		return m_page;
	}
	bool visible() const {
		return m_page != nullptr && m_page->isVisible();
	}
	void queueDraw(){
		if ( visible() ) {
			m_idleDraw.queueDraw();
		}
	}

	void Update();
	typedef MemberCaller<SurfaceInspector, void(), &SurfaceInspector::Update> UpdateCaller;
	void ApplyShader();
	typedef MemberCaller<SurfaceInspector, void(), &SurfaceInspector::ApplyShader> ApplyShaderCaller;

//void ApplyTexdef();
//typedef MemberCaller<SurfaceInspector, void(), &SurfaceInspector::ApplyTexdef> ApplyTexdefCaller;
	void ApplyTexdef_HShift();
	typedef MemberCaller<SurfaceInspector, void(), &SurfaceInspector::ApplyTexdef_HShift> ApplyTexdef_HShiftCaller;
	void ApplyTexdef_VShift();
	typedef MemberCaller<SurfaceInspector, void(), &SurfaceInspector::ApplyTexdef_VShift> ApplyTexdef_VShiftCaller;
	void ApplyTexdef_HScale();
	typedef MemberCaller<SurfaceInspector, void(), &SurfaceInspector::ApplyTexdef_HScale> ApplyTexdef_HScaleCaller;
	void ApplyTexdef_VScale();
	typedef MemberCaller<SurfaceInspector, void(), &SurfaceInspector::ApplyTexdef_VScale> ApplyTexdef_VScaleCaller;
	void ApplyTexdef_Rotation();
	typedef MemberCaller<SurfaceInspector, void(), &SurfaceInspector::ApplyTexdef_Rotation> ApplyTexdef_RotationCaller;
	void ApplyTriSoupAutoUV( bool axisMode );

	void ApplyFlags();
	typedef MemberCaller<SurfaceInspector, void(), &SurfaceInspector::ApplyFlags> ApplyFlagsCaller;
};

namespace
{
SurfaceInspector* g_SurfaceInspector;

inline SurfaceInspector& getSurfaceInspector(){
	ASSERT_NOTNULL( g_SurfaceInspector );
	return *g_SurfaceInspector;
}
}

QWidget* SurfaceInspector_constructWindow( QWidget* main_window ){
	return getSurfaceInspector().constructWindow( main_window );
}
void SurfaceInspector_destroyWindow(){
	getSurfaceInspector().destroyWindow();
}

void SurfaceInspector_queueDraw(){
	getSurfaceInspector().queueDraw();
}

namespace
{
CopiedString g_selectedShader;
TextureProjection g_selectedTexdef;
ContentsFlagsValue g_selectedFlags;
}

void SurfaceInspector_SetSelectedShader( const char* shader ){
	g_selectedShader = shader;
	SurfaceInspector_queueDraw();
}

void SurfaceInspector_SetSelectedTexdef( const TextureProjection& projection ){
	g_selectedTexdef = projection;
	SurfaceInspector_queueDraw();
}

void SurfaceInspector_SetSelectedFlags( const ContentsFlagsValue& flags ){
	g_selectedFlags = flags;
	SurfaceInspector_queueDraw();
}

static bool s_texture_selection_dirty = false;
static bool s_patch_mode = false;
static bool s_trisoup_mode = false;

void SurfaceInspector_updateSelection(){
	s_texture_selection_dirty = true;
	SurfaceInspector_queueDraw();
}

void SurfaceInspector_SelectionChanged( const Selectable& selectable ){
	SurfaceInspector_updateSelection();
}

void SurfaceInspector_SetCurrent_FromSelected(){
	if ( s_texture_selection_dirty == true ) {
		s_texture_selection_dirty = false;
		if ( !g_SelectedFaceInstances.empty() ) {
			s_patch_mode = false;
			s_trisoup_mode = false;
			TextureProjection projection;
//This *may* be the point before it fucks up... Let's see!
//Yep, there was a call to removeScale in there...
			Scene_BrushGetTexdef_Component_Selected( GlobalSceneGraph(), projection );

			SurfaceInspector_SetSelectedTexdef( projection );

			CopiedString name;
			Scene_BrushGetShader_Component_Selected( GlobalSceneGraph(), name );
			if ( !name.empty() ) {
				SurfaceInspector_SetSelectedShader( name.c_str() );
			}

			ContentsFlagsValue flags;
			Scene_BrushGetFlags_Component_Selected( GlobalSceneGraph(), flags );
			SurfaceInspector_SetSelectedFlags( flags );
		}
		else
		{
			TextureProjection projection;
			CopiedString name;
			s_patch_mode = false;
			s_trisoup_mode = false;
			bool found = Scene_BrushGetShaderTexdef_Selected( GlobalSceneGraph(), name, projection );
			if ( !found ) {
				found = Scene_PatchGetShaderTexdef_Selected( GlobalSceneGraph(), name, projection );
				if ( found ) {
					s_patch_mode = true;
				}
			}
			if ( !found ) {
				// One shader per trisoup surface: the Surface Inspector previews
				// that shader and its per-corner UV layout read-only.
				found = Scene_TriSoupGetShader_Selected( GlobalSceneGraph(), name );
				if ( found ) {
					s_trisoup_mode = true;
					projection = TextureProjection();
				}
			}
			SurfaceInspector_SetSelectedTexdef( projection );
			if ( !name.empty() ) {
				SurfaceInspector_SetSelectedShader( name.c_str() );
			}

			ContentsFlagsValue flags( 0, 0, 0, false );
			Scene_BrushGetFlags_Selected( GlobalSceneGraph(), flags );
			SurfaceInspector_SetSelectedFlags( flags );
		}
	}
}

const char* SurfaceInspector_GetSelectedShader(){
	SurfaceInspector_SetCurrent_FromSelected();
	return g_selectedShader.c_str();
}

const TextureProjection& SurfaceInspector_GetSelectedTexdef(){
	SurfaceInspector_SetCurrent_FromSelected();
	return g_selectedTexdef;
}

const ContentsFlagsValue& SurfaceInspector_GetSelectedFlags(){
	SurfaceInspector_SetCurrent_FromSelected();
	return g_selectedFlags;
}



/*
   ===================================================

   SURFACE INSPECTOR

   ===================================================
 */

si_globals_t g_si_globals;


// make the shift increments match the grid settings
// the objective being that the shift+arrows shortcuts move the texture by the corresponding grid size
// this depends on a scale value if you have selected a particular texture on which you want it to work:
// we move the textures in pixels, not world units. (i.e. increment values are in pixel)
// depending on the texture scale it doesn't take the same amount of pixels to move of GetGridSize()
// increment * scale = gridsize
// hscale and vscale are optional parameters, if they are zero they will be set to the default scale
// NOTE: the default scale depends if you are using BP mode or regular.
// For regular it's 0.5f (128 pixels cover 64 world units), for BP it's simply 1.0f
// see fenris #2810
void DoSnapTToGrid( float hscale, float vscale ){
	g_si_globals.shift[0] = float_to_integer( GetGridSize() / hscale );
	g_si_globals.shift[1] = float_to_integer( GetGridSize() / vscale );
	getSurfaceInspector().queueDraw();
}

void SurfaceInspector_GridChange(){
	if ( g_si_globals.m_bSnapTToGrid ) {
		DoSnapTToGrid( Texdef_getDefaultTextureScale(), Texdef_getDefaultTextureScale() );
	}
}

// make the shift increments match the grid settings
// the objective being that the shift+arrows shortcuts move the texture by the corresponding grid size
// this depends on the current texture scale used?
// we move the textures in pixels, not world units. (i.e. increment values are in pixel)
// depending on the texture scale it doesn't take the same amount of pixels to move of GetGridSize()
// increment * scale = gridsize
static void OnBtnMatchGrid(){
	const float hscale = getSurfaceInspector().m_hscaleIncrement.m_spin->value();
	const float vscale = getSurfaceInspector().m_vscaleIncrement.m_spin->value();

	if ( hscale == 0 || vscale == 0 ) {
		globalErrorStream() << "ERROR: unexpected scale == 0.0f\n";
		return;
	}

	DoSnapTToGrid( hscale, vscale );
}

// Surface Inspector lives in a GroupDlg tab: refresh fields and preview, then bring
// up its page (same toggle semantics as the other GroupDlg pages)
void SurfaceInspector_toggleShown(){
	getSurfaceInspector().Update();
	if ( QWidget* page = getSurfaceInspector().page() ) {
		GroupDialog_showPage( page );
	}
}

#include "camwindow.h"

enum EProjectTexture
{
	eProjectAxial = 0,
	eProjectOrtho = 1,
	eProjectCam = 2,
};

void SurfaceInspector_ProjectTexture( EProjectTexture type, bool isGuiClick ){
	if ( g_bp_globals.m_texdefTypeId == TEXDEFTYPEID_QUAKE )
		globalWarningStream() << "function doesn't work for *brushes*, having Axial Projection type\n"; //works for patches

	texdef_t texdef;
	if( isGuiClick ){ //gui buttons
		texdef.shift[0] = getSurfaceInspector().m_hshiftIncrement.m_spin->value();
		texdef.shift[1] = getSurfaceInspector().m_vshiftIncrement.m_spin->value();
		texdef.scale[0] = getSurfaceInspector().m_hscaleIncrement.m_spin->value();
		texdef.scale[1] = getSurfaceInspector().m_vscaleIncrement.m_spin->value();
		texdef.rotate = getSurfaceInspector().m_rotateIncrement.m_spin->value();
	}
	else{ //bind
		texdef.scale[0] = texdef.scale[1] = Texdef_getDefaultTextureScale();
	}

	const auto str = StringStream<32>( "textureProject", ( type == eProjectAxial? "Axial" : type == eProjectOrtho? "Ortho" : "Cam" ) );
	UndoableCommand undo( str );

	Vector3 direction;

	switch ( type )
	{
	case eProjectAxial:
		return Select_ProjectTexture( texdef, 0 );
	case eProjectOrtho:
		direction = g_vector3_axes[GlobalXYWnd_getCurrentViewType()];
		break;
	case eProjectCam:
		//direction = -g_pParentWnd->GetCamWnd()->getCamera().vpn;
		direction = -Camera_getViewVector( *g_pParentWnd->GetCamWnd() );
		break;
	}

	Select_ProjectTexture( texdef, &direction );
}

void SurfaceInspector_ProjectTexture_eProjectAxial(){
	SurfaceInspector_ProjectTexture( eProjectAxial, false );
}
void SurfaceInspector_ProjectTexture_eProjectOrtho(){
	SurfaceInspector_ProjectTexture( eProjectOrtho, false );
}
void SurfaceInspector_ProjectTexture_eProjectCam(){
	SurfaceInspector_ProjectTexture( eProjectCam, false );
}

void SurfaceInspector_ResetTexture(){
	UndoableCommand undo( "textureReset/Cap" );
	TextureProjection projection;
	TexDef_Construct_Default( projection );

	Select_SetTexdef( projection, false, true );
	Scene_PatchCapTexture_Selected( GlobalSceneGraph() );
}

void SurfaceInspector_InvertTextureHorizontally(){
	UndoableCommand undo( "textureInvertHorizontally" );
	const float shift = -getSurfaceInspector().m_hshiftIncrement.m_spin->value();
	const float scale = -getSurfaceInspector().m_hscaleIncrement.m_spin->value();
	Select_SetTexdef( &shift, 0, &scale, 0, 0 );
	Scene_PatchFlipTexture_Selected( GlobalSceneGraph(), 0 );
}
void SurfaceInspector_InvertTextureVertically(){
	UndoableCommand undo( "textureInvertVertically" );
	const float shift = -getSurfaceInspector().m_vshiftIncrement.m_spin->value();
	const float scale = -getSurfaceInspector().m_vscaleIncrement.m_spin->value();
	Select_SetTexdef( 0, &shift, 0, &scale, 0 );
	Scene_PatchFlipTexture_Selected( GlobalSceneGraph(), 1 );
}


void SurfaceInspector_FitTexture(){
	UndoableCommand undo( "textureAutoFit" );
	Select_FitTexture( getSurfaceInspector().m_fitHorizontal, getSurfaceInspector().m_fitVertical );
}

void SurfaceInspector_FaceFitWidth(){
	UndoableCommand undo( "textureAutoFitWidth" );
	Select_FitTexture( getSurfaceInspector().m_fitHorizontal, 0 );
}

void SurfaceInspector_FaceFitHeight(){
	UndoableCommand undo( "textureAutoFitHeight" );
	Select_FitTexture( 0, getSurfaceInspector().m_fitVertical );
}

void SurfaceInspector_FaceFitWidthOnly(){
	UndoableCommand undo( "textureAutoFitWidthOnly" );
	Select_FitTexture( getSurfaceInspector().m_fitHorizontal, 0, true );
}

void SurfaceInspector_FaceFitHeightOnly(){
	UndoableCommand undo( "textureAutoFitHeightOnly" );
	Select_FitTexture( 0, getSurfaceInspector().m_fitVertical, true );
}

class : public QObject
{
protected:
	bool eventFilter( QObject *obj, QEvent *event ) override {
		if( event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick ){
			auto *mouseEvent = static_cast<QMouseEvent *>( event );
			if( mouseEvent->button() == Qt::MouseButton::RightButton ){
				SurfaceInspector_FaceFitWidthOnly();
				return true;
			}
		}
		return QObject::eventFilter( obj, event ); // standard event processing
	}
}
OnBtnFaceFitWidthOnly;

class : public QObject
{
protected:
	bool eventFilter( QObject *obj, QEvent *event ) override {
		if( event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick ){
			auto *mouseEvent = static_cast<QMouseEvent *>( event );
			if( mouseEvent->button() == Qt::MouseButton::RightButton ){
				SurfaceInspector_FaceFitHeightOnly();
				return true;
			}
		}
		return QObject::eventFilter( obj, event ); // standard event processing
	}
}
OnBtnFaceFitHeightOnly;

static void OnBtnUnsetFlags(){
	UndoableCommand undo( "flagsUnSetSelected" );
	Select_SetFlags( ContentsFlagsValue( 0, 0, 0, false ) );
}


typedef const char* FlagName;

const FlagName surfaceflagNamesDefault[32] = {
	"surf1",
	"surf2",
	"surf3",
	"surf4",
	"surf5",
	"surf6",
	"surf7",
	"surf8",
	"surf9",
	"surf10",
	"surf11",
	"surf12",
	"surf13",
	"surf14",
	"surf15",
	"surf16",
	"surf17",
	"surf18",
	"surf19",
	"surf20",
	"surf21",
	"surf22",
	"surf23",
	"surf24",
	"surf25",
	"surf26",
	"surf27",
	"surf28",
	"surf29",
	"surf30",
	"surf31",
	"surf32"
};

const FlagName contentflagNamesDefault[32] = {
	"cont1",
	"cont2",
	"cont3",
	"cont4",
	"cont5",
	"cont6",
	"cont7",
	"cont8",
	"cont9",
	"cont10",
	"cont11",
	"cont12",
	"cont13",
	"cont14",
	"cont15",
	"cont16",
	"cont17",
	"cont18",
	"cont19",
	"cont20",
	"cont21",
	"cont22",
	"cont23",
	"cont24",
	"cont25",
	"cont26",
	"cont27",
	"cont28",
	"cont29",
	"cont30",
	"cont31",
	"cont32"
};

const char* getSurfaceFlagName( std::size_t bit ){
	const char* value = g_pGameDescription->getKeyValue( surfaceflagNamesDefault[bit] );
	if ( string_empty( value ) ) {
		return surfaceflagNamesDefault[bit];
	}
	return value;
}

const char* getContentFlagName( std::size_t bit ){
	const char* value = g_pGameDescription->getKeyValue( contentflagNamesDefault[bit] );
	if ( string_empty( value ) ) {
		return contentflagNamesDefault[bit];
	}
	return value;
}

// =============================================================================
// SurfaceInspector class

void SurfaceInspector::BuildPage( QWidget* content ){
	// margins are 0 here so the preview spans the full content width edge to edge;
	// the controls below get the usual dialog margins in their own layout
	auto *pageBox = new QVBoxLayout( content );
	pageBox->setContentsMargins( 0, 0, 0, 0 );
	{
		m_textureView = new SurfaceTextureView;
		pageBox->addWidget( m_textureView );
	}
	auto *controls = new QWidget;
	pageBox->addWidget( controls );
	{
		auto *vbox = new QVBoxLayout( controls );
		vbox->setContentsMargins( 6, 6, 6, 6 );
		{
			auto *form = new QFormLayout;
			vbox->addLayout( form );
			{
				m_textureEntry = new NonModalEntry( ApplyShaderCaller( *this ), UpdateCaller( *this ) );
				GlobalTextureEntryCompletion::instance().connect( m_textureEntry );
				form->addRow( "Texture", m_textureEntry );
			}
		}
		{
			auto *grid = new QGridLayout; // 5 x 5
			vbox->addLayout( grid );

			struct GridRowAdder
			{
				QGridLayout * const m_grid;
				const int m_colLabel;
				const int m_colField;
				int m_row = 0;
				QWidget* addRow( QWidget *label, QWidget *field ){
					m_grid->addWidget( label, m_row, m_colLabel );
					m_grid->addWidget( field, m_row, m_colField );
					++m_row;
					return label;
				}
				QWidget* addRow( const char *label, QWidget *field ){
					return addRow( new QLabel( label ), field );
				}
			};

			{
				GridRowAdder adder{ grid, 0, 2 };
				adder.m_grid->setColumnStretch( adder.m_colField, 1 );
				{
					auto *spin = new NonModalSpinner( -8192, 8192, 0, 2, 2 );
					spin->setCallbacks( ApplyTexdef_HShiftCaller( *this ), UpdateCaller( *this ) );
					m_hshiftIncrement.m_spin = spin;
					m_nonTriSoupControls.push_back( spin );
					m_nonTriSoupControls.push_back( adder.addRow( new SpinBoxLabel( "Horizontal shift", spin ), spin ) );
				}
				{
					auto *spin = new NonModalSpinner( -8192, 8192, 0, 2, 2 );
					spin->setCallbacks( ApplyTexdef_VShiftCaller( *this ), UpdateCaller( *this ) );
					m_vshiftIncrement.m_spin = spin;
					m_nonTriSoupControls.push_back( spin );
					m_nonTriSoupControls.push_back( adder.addRow( new SpinBoxLabel( "Vertical shift", spin ), spin ) );
				}
				{
					auto *spin = new NonModalSpinner( -8192, 8192, .5, 5, .5 );
					spin->setCallbacks( ApplyTexdef_HScaleCaller( *this ), UpdateCaller( *this ) );
					m_hscaleIncrement.m_spin = spin;
					m_nonTriSoupControls.push_back( spin );
					m_nonTriSoupControls.push_back( adder.addRow( new SpinBoxLabel( "Horizontal stretch", spin ), spin ) );

					auto *b = new QToolButton;
					adder.m_grid->addWidget( b, adder.m_row - 1, adder.m_colLabel + 1 );
					b->setText( "-" );
					m_nonTriSoupControls.push_back( b );
					QObject::connect( b, &QAbstractButton::clicked, SurfaceInspector_InvertTextureHorizontally );
				}
				{
					auto *spin = new NonModalSpinner( -8192, 8192, .5, 5, .5 );
					spin->setCallbacks( ApplyTexdef_VScaleCaller( *this ), UpdateCaller( *this ) );
					m_vscaleIncrement.m_spin = spin;
					m_nonTriSoupControls.push_back( spin );
					m_nonTriSoupControls.push_back( adder.addRow( new SpinBoxLabel( "Vertical stretch", spin ), spin ) );

					auto *b = new QToolButton;
					adder.m_grid->addWidget( b, adder.m_row - 1, adder.m_colLabel + 1 );
					b->setText( "-" );
					m_nonTriSoupControls.push_back( b );
					QObject::connect( b, &QAbstractButton::clicked, SurfaceInspector_InvertTextureVertically );
				}
				{
					auto *spin = new NonModalSpinner( -360, 360, 0, 2, 45, true );
					spin->setCallbacks( ApplyTexdef_RotationCaller( *this ), UpdateCaller( *this ) );
					m_rotateIncrement.m_spin = spin;
					m_nonTriSoupControls.push_back( spin );
					m_nonTriSoupControls.push_back( adder.addRow( new SpinBoxLabel( "Rotate", spin ), spin ) );
				}
			}
			{
				GridRowAdder adder{ grid, 3, 4 };
				{
					auto *entry = new NonModalEntry( Increment::ApplyCaller( m_hshiftIncrement ), Increment::CancelCaller( m_hshiftIncrement ) );
					m_hshiftIncrement.m_entry = entry;
					m_nonTriSoupControls.push_back( entry );
					m_nonTriSoupControls.push_back( adder.addRow( "Step", entry ) );
				}
				{
					auto *entry = new NonModalEntry( Increment::ApplyCaller( m_vshiftIncrement ), Increment::CancelCaller( m_vshiftIncrement ) );
					m_vshiftIncrement.m_entry = entry;
					m_nonTriSoupControls.push_back( entry );
					m_nonTriSoupControls.push_back( adder.addRow( "Step", entry ) );
				}
				{
					auto *entry = new NonModalEntry( Increment::ApplyCaller( m_hscaleIncrement ), Increment::CancelCaller( m_hscaleIncrement ) );
					m_hscaleIncrement.m_entry = entry;
					m_nonTriSoupControls.push_back( entry );
					m_nonTriSoupControls.push_back( adder.addRow( "Step", entry ) );
				}
				{
					auto *entry = new NonModalEntry( Increment::ApplyCaller( m_vscaleIncrement ), Increment::CancelCaller( m_vscaleIncrement ) );
					m_vscaleIncrement.m_entry = entry;
					m_nonTriSoupControls.push_back( entry );
					m_nonTriSoupControls.push_back( adder.addRow( "Step", entry ) );
				}
				{
					auto *entry = new NonModalEntry( Increment::ApplyCaller( m_rotateIncrement ), Increment::CancelCaller( m_rotateIncrement ) );
					m_rotateIncrement.m_entry = entry;
					m_nonTriSoupControls.push_back( entry );
					m_nonTriSoupControls.push_back( adder.addRow( "Step", entry ) );
				}
			}
		}
		{
			// match grid button
			auto *b = new QPushButton( "Match Grid" );
			b->setMinimumWidth( 10 );
			m_nonTriSoupControls.push_back( b );
			vbox->addWidget( b, 0, Qt::AlignmentFlag::AlignRight );
			QObject::connect( b, &QAbstractButton::clicked, OnBtnMatchGrid );
		}

		{
			auto *frame = new QGroupBox( "Texturing" );
			vbox->addWidget( frame );
			auto *grid = new QGridLayout( frame ); // 4 x 4
			{
				auto *b = new QPushButton( "Width" );
				b->setMinimumWidth( 10 );
				b->setToolTip( "Fit texture width, scale height\nRightClick: fit width, keep height" );
				grid->addWidget( b, 0, 2 );
				m_nonTriSoupControls.push_back( b );
				QObject::connect( b, &QAbstractButton::clicked, SurfaceInspector_FaceFitWidth );
				b->installEventFilter( &OnBtnFaceFitWidthOnly );
			}
			{
				auto *b = new QPushButton( "Height" );
				b->setMinimumWidth( 10 );
				b->setToolTip( "Fit texture height, scale width\nRightClick: fit height, keep width" );
				grid->addWidget( b, 0, 3 );
				m_nonTriSoupControls.push_back( b );
				QObject::connect( b, &QAbstractButton::clicked, SurfaceInspector_FaceFitHeight );
				b->installEventFilter( &OnBtnFaceFitHeightOnly );
			}
			{
				auto *b = new QPushButton( "Reset" );
				b->setMinimumWidth( 10 );
				grid->addWidget( b, 1, 0 );
				m_nonTriSoupControls.push_back( b );
				QObject::connect( b, &QAbstractButton::clicked, SurfaceInspector_ResetTexture );
			}
			{
				auto *b = new QPushButton( "Fit" );
				b->setMinimumWidth( 10 );
				grid->addWidget( b, 1, 1 );
				m_nonTriSoupControls.push_back( b );
				QObject::connect( b, &QAbstractButton::clicked, SurfaceInspector_FitTexture );
			}
			{
				auto *spin = new DoubleSpinBox( 0, 1 << 9, 1, 3, 1 );
				grid->addWidget( spin, 1, 2 );
				m_nonTriSoupControls.push_back( spin );
				spin->setValue( m_fitHorizontal );
				QObject::connect( spin, static_cast<void (QDoubleSpinBox::*)( double )>( &QDoubleSpinBox::valueChanged ),
				                  [this]( double value ){ m_fitHorizontal = static_cast<float>( value ); } );
			}
			{
				auto *spin = new DoubleSpinBox( 0, 1 << 9, 1, 3, 1 );
				grid->addWidget( spin, 1, 3 );
				m_nonTriSoupControls.push_back( spin );
				spin->setValue( m_fitVertical );
				QObject::connect( spin, static_cast<void (QDoubleSpinBox::*)( double )>( &QDoubleSpinBox::valueChanged ),
				                  [this]( double value ){ m_fitVertical = static_cast<float>( value ); } );
			}
			{
				auto *projectLabel = new QLabel( "Project:" );
				grid->addWidget( projectLabel, 2, 0 );
				m_nonTriSoupControls.push_back( projectLabel );
			}
			{
				auto *b = new QPushButton( "Axial" );
				b->setMinimumWidth( 10 );
				b->setToolTip( "Axial projection (along nearest axis)" );
				grid->addWidget( b, 2, 1 );
				m_nonTriSoupControls.push_back( b );
				QObject::connect( b, &QAbstractButton::clicked, [](){ SurfaceInspector_ProjectTexture( eProjectAxial, true ); } );
			}
			{
				auto *b = new QPushButton( "Ortho" );
				b->setMinimumWidth( 10 );
				b->setToolTip( "Project along active ortho view" );
				grid->addWidget( b, 2, 2 );
				m_nonTriSoupControls.push_back( b );
				QObject::connect( b, &QAbstractButton::clicked, [](){ SurfaceInspector_ProjectTexture( eProjectOrtho, true ); } );
			}
			{
				auto *b = new QPushButton( "Cam" );
				b->setMinimumWidth( 10 );
				b->setToolTip( "Project along camera view direction" );
				grid->addWidget( b, 2, 3 );
				m_nonTriSoupControls.push_back( b );
				QObject::connect( b, &QAbstractButton::clicked, [](){ SurfaceInspector_ProjectTexture( eProjectCam, true ); } );
			}
			{
				auto *patchLabel = new QLabel( "Patch:" );
				grid->addWidget( patchLabel, 3, 0 );
				m_nonTriSoupControls.push_back( patchLabel );
			}
			{
				auto *b = new QPushButton( "Natural" );
				b->setMinimumWidth( 10 );
				grid->addWidget( b, 3, 1 );
				m_nonTriSoupControls.push_back( b );
				QObject::connect( b, &QAbstractButton::clicked, Patch_NaturalTexture );
			}
			if ( g_pGameDescription->mGameType == "doom3" ){
				auto *tesselation = patch_tesselation_create();
				grid->addWidget( tesselation, 3, 2, 1, 2 );
				m_nonTriSoupControls.push_back( tesselation );
			}
			// Trisoup Auto UV controls: same compact button row as the patch
			// Natural button, with axis and scale options for planars.
			{
				auto *trisoupLabel = new QLabel( "Trisoup:" );
				grid->addWidget( trisoupLabel, 4, 0 );
				m_triSoupOnlyControls.push_back( trisoupLabel );
			}
			{
				auto *b = new QPushButton( "Planar" );
				b->setMinimumWidth( 10 );
				b->setToolTip( "Face-aligned planar Auto UV for selected trisoups, using the UV scale below" );
				grid->addWidget( b, 4, 1 );
				m_triSoupOnlyControls.push_back( b );
				QObject::connect( b, &QAbstractButton::clicked, [this](){ ApplyTriSoupAutoUV( false ); } );
			}
			{
				auto *b = new QPushButton( "World Axis" );
				b->setMinimumWidth( 10 );
				b->setToolTip( "World-axis planar Auto UV for selected trisoups, using the axis and UV scale below" );
				grid->addWidget( b, 4, 2 );
				m_triSoupOnlyControls.push_back( b );
				QObject::connect( b, &QAbstractButton::clicked, [this](){ ApplyTriSoupAutoUV( true ); } );
			}
			{
				auto *combo = new QComboBox;
				combo->addItem( "Auto axis" );
				combo->addItem( "X axis" );
				combo->addItem( "Y axis" );
				combo->addItem( "Z axis" );
				combo->setToolTip( "World-axis projection: Auto uses each face's dominant axis" );
				grid->addWidget( combo, 4, 3 );
				m_triSoupAxis = combo;
				m_triSoupOnlyControls.push_back( combo );
			}
			{
				auto *uvScaleLabel = new QLabel( "UV scale:" );
				grid->addWidget( uvScaleLabel, 5, 0 );
				m_triSoupOnlyControls.push_back( uvScaleLabel );
			}
			{
				auto *spin = new DoubleSpinBox( 0.01, 1000, 1.0, 3, 0.25 );
				spin->setPrefix( "U " );
				spin->setToolTip( "U scale multiplier over the default texture scale (1 = default)" );
				grid->addWidget( spin, 5, 1 );
				m_triSoupScaleU = spin;
				m_triSoupOnlyControls.push_back( spin );
			}
			{
				auto *spin = new DoubleSpinBox( 0.01, 1000, 1.0, 3, 0.25 );
				spin->setPrefix( "V " );
				spin->setToolTip( "V scale multiplier over the default texture scale (1 = default)" );
				grid->addWidget( spin, 5, 2 );
				m_triSoupScaleV = spin;
				m_triSoupOnlyControls.push_back( spin );
			}
		}
		if ( !string_empty( g_pGameDescription->getKeyValue( "si_flags" ) ) )
		{
			{
				auto *frame = new QGroupBox( "Surface Flags" );
				frame->setCheckable( true );
				frame->setChecked( false );
				m_nonTriSoupControls.push_back( frame );
				vbox->addWidget( frame );

				auto *box = new QVBoxLayout( frame );
				box->setContentsMargins( 0, 0, 0, 0 );
				auto *container = new QWidget;
				box->addWidget( container );
				auto *grid = new QGridLayout( container );

				// QObject::connect( frame, &QGroupBox::clicked, container, &QWidget::setVisible );
				QObject::connect( frame, &QGroupBox::clicked, container, &QWidget::setVisible );
				container->setVisible( false );
				{
					QCheckBox** p = m_surfaceFlags;

					for ( int c = 0; c != 4; ++c )
					{
						for ( int r = 0; r != 8; ++r )
						{
							auto *check = new QCheckBox( getSurfaceFlagName( c * 8 + r ) );
							grid->addWidget( check, r, c );
							*p++ = check;
							QObject::connect( check, &QAbstractButton::clicked, ApplyFlagsCaller( *this ) );
						}
					}
				}
			}
			{
				auto *frame = new QGroupBox( "Content Flags" );
				frame->setCheckable( true );
				frame->setChecked( false );
				m_nonTriSoupControls.push_back( frame );
				vbox->addWidget( frame );

				auto *box = new QVBoxLayout( frame );
				box->setContentsMargins( 0, 0, 0, 0 );
				auto *container = new QWidget;
				box->addWidget( container );
				auto *grid = new QGridLayout( container );

				QObject::connect( frame, &QGroupBox::clicked, container, &QWidget::setVisible );
				container->setVisible( false );
				{
					QCheckBox** p = m_contentFlags;

					for ( int c = 0; c != 4; ++c )
					{
						for ( int r = 0; r != 8; ++r )
						{
							auto *check = new QCheckBox( getContentFlagName( c * 8 + r ) );
							grid->addWidget( check, r, c );
							*p++ = check;
							QObject::connect( check, &QAbstractButton::clicked, ApplyFlagsCaller( *this ) );
						}
					}
					// not allowed to modify detail flag using Surface Inspector
					m_contentFlags[BRUSH_DETAIL_FLAG]->setEnabled( false );
				}
			}
			{
				auto *frame = new QGroupBox( "Value" );
				m_nonTriSoupControls.push_back( frame );
				vbox->addWidget( frame );
				{
					{
						m_valueEntry = new NonModalEntry( ApplyFlagsCaller( *this ), UpdateCaller( *this ) );
					}
					{
						auto *b = new QPushButton( "Unset" );
						b->setToolTip( "Unset flags" );
						QObject::connect( b, &QAbstractButton::clicked, OnBtnUnsetFlags );

						auto *form = new QFormLayout( frame );
						form->addRow( m_valueEntry, b );
					}
				}
			}
		}
		vbox->addStretch( 1 );
	}
}

/*
   ==============
   Update

   Set the fields to the current texdef (i.e. map/texdef -> dialog widgets)
   if faces selected (instead of brushes) -> will read this face texdef, else current texdef
   if only patches selected, will read the patch texdef
   ===============
 */

void SurfaceInspector::Update(){
	const char * name = SurfaceInspector_GetSelectedShader();

	if ( shader_is_texture( name ) ) {
		m_textureEntry->setText( shader_get_textureName( name ) );
	}
	else if ( !string_empty( name ) )
	{
		// Shaders outside textures/ (e.g. model shaders such as
		// models/mapmodels/container-crate/skin) are shown verbatim.
		m_textureEntry->setText( name );
	}
	else
	{
		m_textureEntry->clear();
	}

	if ( m_textureView != nullptr ) {
		// preview only when an actual surface component is selected (brush face,
		// patch or trisoup); a whole-brush selection only reports an arbitrary
		// first face, which is usually caulk
		const bool surfaceSelected = !g_SelectedFaceInstances.empty() || s_patch_mode || s_trisoup_mode;
		m_textureView->SetShader( ( surfaceSelected && !string_empty( name ) ) ? name : "" );
	}

	texdef_t shiftScaleRotate;
	if( s_patch_mode )
		ShiftScaleRotate_fromPatch( shiftScaleRotate, SurfaceInspector_GetSelectedTexdef() );
	else
		ShiftScaleRotate_fromFace( shiftScaleRotate, SurfaceInspector_GetSelectedTexdef() );

	{
		m_hshiftIncrement.m_spin->setValue( shiftScaleRotate.shift[0] );
		m_hshiftIncrement.m_spin->setSingleStep( g_si_globals.shift[0] );
		entry_set_float( m_hshiftIncrement.m_entry, g_si_globals.shift[0] );
	}

	{
		m_vshiftIncrement.m_spin->setValue( shiftScaleRotate.shift[1] );
		m_vshiftIncrement.m_spin->setSingleStep( g_si_globals.shift[1] );
		entry_set_float( m_vshiftIncrement.m_entry, g_si_globals.shift[1] );
	}

	{
		m_hscaleIncrement.m_spin->setValue( shiftScaleRotate.scale[0] );
		m_hscaleIncrement.m_spin->setSingleStep( g_si_globals.scale[0] );
		entry_set_float( m_hscaleIncrement.m_entry, g_si_globals.scale[0] );
	}

	{
		m_vscaleIncrement.m_spin->setValue( shiftScaleRotate.scale[1] );
		m_vscaleIncrement.m_spin->setSingleStep( g_si_globals.scale[1] );
		entry_set_float( m_vscaleIncrement.m_entry, g_si_globals.scale[1] );
	}

	{
		m_rotateIncrement.m_spin->setValue( shiftScaleRotate.rotate );
		m_rotateIncrement.m_spin->setSingleStep( g_si_globals.rotate );
		entry_set_float( m_rotateIncrement.m_entry, g_si_globals.rotate );
	}

	patch_tesselation_update();

	if ( !string_empty( g_pGameDescription->getKeyValue( "si_flags" ) ) ) {
		ContentsFlagsValue flags( SurfaceInspector_GetSelectedFlags() );

		entry_set_int( m_valueEntry, flags.m_value );

		for ( QCheckBox** p = m_surfaceFlags; p != m_surfaceFlags + 32; ++p )
		{
			( *p )->setChecked( flags.m_surfaceFlags & ( 1 << ( p - m_surfaceFlags ) ) );
		}

		for ( QCheckBox** p = m_contentFlags; p != m_contentFlags + 32; ++p )
		{
			( *p )->setChecked( flags.m_contentFlags & ( 1 << ( p - m_contentFlags ) ) );
		}
	}

	// Brush/patch and trisoup surfaces share almost nothing (only the texture
	// preview + entry): hide the brush/patch block while a trisoup is selected
	// and the trisoup block otherwise.
	for ( QWidget* widget : m_nonTriSoupControls )
	{
		if ( widget != nullptr ) {
			widget->setVisible( !s_trisoup_mode );
		}
	}
	for ( QWidget* widget : m_triSoupOnlyControls )
	{
		if ( widget != nullptr ) {
			widget->setVisible( s_trisoup_mode );
		}
	}
}

/*
   ==============
   Apply

   Reads the fields to get the current texdef (i.e. widgets -> MAP)
   in brush primitive mode, grab the fake shift scale rot and compute a new texture matrix
   ===============
 */
void SurfaceInspector::ApplyShader(){
	const auto name = StringStream<64>( GlobalTexturePrefix_get(), PathCleaned( m_textureEntry->text().toLatin1().constData() ) );

	// TTimo: detect and refuse invalid texture names (at least the ones with spaces)
	if ( !texdef_name_valid( name ) ) {
		globalErrorStream() << "invalid texture name " << SingleQuoted( name ) << '\n';
		SurfaceInspector_queueDraw();
		return;
	}

	UndoableCommand undo( "textureNameSetSelected" );
	Select_SetShader( name );
}
#if 0
void SurfaceInspector::ApplyTexdef(){
	texdef_t shiftScaleRotate;

	shiftScaleRotate.shift[0] = m_hshiftIncrement.m_spin->value();
	shiftScaleRotate.shift[1] = m_vshiftIncrement.m_spin->value();
	shiftScaleRotate.scale[0] = m_hscaleIncrement.m_spin->value();
	shiftScaleRotate.scale[1] = m_vscaleIncrement.m_spin->value();
	shiftScaleRotate.rotate = m_rotateIncrement.m_spin->value();

	TextureProjection projection;
	ShiftScaleRotate_toFace( shiftScaleRotate, projection );

	UndoableCommand undo( "textureProjectionSetSelected" );
	Select_SetTexdef( projection );
}
#endif
void SurfaceInspector::ApplyTexdef_HShift(){
	const float value = m_hshiftIncrement.m_spin->value();
	const auto command = StringStream<64>( "textureProjectionSetSelected -hShift ", value );
	UndoableCommand undo( command );
	Select_SetTexdef( &value, 0, 0, 0, 0 );
	Patch_SetTexdef( &value, 0, 0, 0, 0 );
}

void SurfaceInspector::ApplyTexdef_VShift(){
	const float value = m_vshiftIncrement.m_spin->value();
	const auto command = StringStream<64>( "textureProjectionSetSelected -vShift ", value );
	UndoableCommand undo( command );
	Select_SetTexdef( 0, &value, 0, 0, 0 );
	Patch_SetTexdef( 0, &value, 0, 0, 0 );
}

void SurfaceInspector::ApplyTexdef_HScale(){
	const float value = m_hscaleIncrement.m_spin->value();
	const auto command = StringStream<64>( "textureProjectionSetSelected -hScale ", value );
	UndoableCommand undo( command );
	Select_SetTexdef( 0, 0, &value, 0, 0 );
	Patch_SetTexdef( 0, 0, &value, 0, 0 );
}

void SurfaceInspector::ApplyTexdef_VScale(){
	const float value = m_vscaleIncrement.m_spin->value();
	const auto command = StringStream<64>( "textureProjectionSetSelected -vScale ", value );
	UndoableCommand undo( command );
	Select_SetTexdef( 0, 0, 0, &value, 0 );
	Patch_SetTexdef( 0, 0, 0, &value, 0 );
}

void SurfaceInspector::ApplyTexdef_Rotation(){
	const float value = m_rotateIncrement.m_spin->value();
	const auto command = StringStream<64>( "textureProjectionSetSelected -rotation ", float_to_integer( value * 100.f ) / 100.f );
	UndoableCommand undo( command );
	Select_SetTexdef( 0, 0, 0, 0, &value );
	Patch_SetTexdef( 0, 0, 0, 0, &value );
}

void SurfaceInspector::ApplyTriSoupAutoUV( bool axisMode ){
	const int axisIndex = m_triSoupAxis != nullptr ? m_triSoupAxis->currentIndex() : 0;
	const int axis = axisMode ? ( axisIndex <= 0 ? -1 : axisIndex - 1 ) : -1;
	const float scaleU = m_triSoupScaleU != nullptr ? static_cast<float>( m_triSoupScaleU->value() ) : 1.0f;
	const float scaleV = m_triSoupScaleV != nullptr ? static_cast<float>( m_triSoupScaleV->value() ) : 1.0f;
	TriSoup_AutoUVSelected( axisMode, axis, scaleU > 0.0f ? scaleU : 1.0f, scaleV > 0.0f ? scaleV : 1.0f );
}

void SurfaceInspector::ApplyFlags(){
	unsigned int surfaceflags = 0;
	for ( QCheckBox** p = m_surfaceFlags; p != m_surfaceFlags + 32; ++p )
	{
		if ( ( *p )->isChecked() ) {
			surfaceflags |= ( 1 << ( p - m_surfaceFlags ) );
		}
	}

	unsigned int contentflags = 0;
	for ( QCheckBox** p = m_contentFlags; p != m_contentFlags + 32; ++p )
	{
		if ( ( *p )->isChecked() ) {
			contentflags |= ( 1 << ( p - m_contentFlags ) );
		}
	}

	int value = entry_get_int( m_valueEntry );

	UndoableCommand undo( "flagsSetSelected" );
	Select_SetFlags( ContentsFlagsValue( surfaceflags, contentflags, value, true ) );
}



enum EPasteMode{
	ePasteNone,
	ePasteValues,
	ePasteSeamless,
	ePasteProject,
};

EPasteMode pastemode_for_modifiers( bool shift, bool ctrl ){
	if( shift )
		return ctrl? ePasteProject : ePasteValues;
	else if( ctrl )
		return ePasteSeamless;
	return ePasteNone;
}
bool pastemode_if_setShader( EPasteMode mode, bool alt ){
	return ( mode == ePasteNone ) || !alt;
}


class PatchData
{
	size_t m_width = 0;
	size_t m_height = 0;
	typedef Array<PatchControl> PatchControlArray;
	PatchControlArray m_ctrl;
public:
	void copy( const Patch& patch ){
		m_width = patch.getWidth();
		m_height = patch.getHeight();
		m_ctrl = patch.getControlPoints();
	}
	size_t getWidth() const {
		return m_width;
	}
	size_t getHeight() const {
		return m_height;
	}
	const PatchControl& ctrlAt( size_t row, size_t col ) const {
		return m_ctrl[row * m_width + col];
	}
	const PatchControl *data() const {
		return m_ctrl.data();
	}
};

class FaceTexture
{
public:
	TextureProjection m_projection; //BP part is removeScale()'d
	ContentsFlagsValue m_flags;

	Plane3 m_plane;
	Winding m_winding;
	std::size_t m_width;
	std::size_t m_height;

	PatchData m_patch;

	float m_light;
	Vector3 m_colour;

	enum ePasteSource{
		eBrush,
		ePatch,
		eTrisoup
	} m_pasteSource;

	FaceTexture() : m_plane( 0, 0, 1, 0 ), m_width( 64 ), m_height( 64 ), m_light( 300 ), m_colour( 1, 1, 1 ), m_pasteSource( eBrush ) {
		m_projection.m_basis_s = Vector3( 0.7071067811865, 0.7071067811865, 0 );
		m_projection.m_basis_t = Vector3( -0.4082482904639, 0.4082482904639, -0.4082482904639 * 2.0 );
	}
};

FaceTexture g_faceTextureClipboard;

void FaceTextureClipboard_setDefault(){
	g_faceTextureClipboard.m_flags = ContentsFlagsValue( 0, 0, 0, false );
	g_faceTextureClipboard.m_projection.m_texdef = texdef_t();
	g_faceTextureClipboard.m_projection.m_brushprimit_texdef = brushprimit_texdef_t();
	TexDef_Construct_Default( g_faceTextureClipboard.m_projection );
}

void TextureClipboard_textureSelected( const char* shader ){
	FaceTextureClipboard_setDefault();
}


class PatchEdgeIter
{
public:
	enum Type
	{
		eRowForward, // iterate inside a row
		eRowBack,
		eColForward, // iterate inside a column
		eColBack
	};
private:
	const PatchControl* const m_ctrl;
	const int m_width;
	const int m_height;
	const Type m_type;
	int m_row;
	int m_col;
	const PatchControl& ctrlAt( size_t row, size_t col ) const {
		return m_ctrl[row * m_width + col];
	}
public:
	PatchEdgeIter( const PatchData& patch, Type type, int rowOrCol ) :
		m_ctrl( patch.data() ),
		m_width( patch.getWidth() ),
		m_height( patch.getHeight() ),
		m_type( type ),
		m_row( type == eColForward? 0 : type == eColBack? patch.getHeight() - 1 : rowOrCol ),
		m_col( type == eRowForward? 0 : type == eRowBack? patch.getWidth() - 1 : rowOrCol ) {
	}
	PatchEdgeIter( const PatchEdgeIter& other ) = default;
	PatchEdgeIter( const PatchEdgeIter& other, Type type ) :
		m_ctrl( other.m_ctrl ),
		m_width( other.m_width ),
		m_height( other.m_height ),
		m_type( type ),
		m_row( other.m_row ),
		m_col( other.m_col ) {
	}
	const PatchControl& operator*() const {
		return ctrlAt( m_row, m_col );
	}
	operator bool() const {
		return m_row >= 0 && m_row < m_height && m_col >= 0 && m_col < m_width;
	}
	void operator++(){
		operator+=( 1 );
	}
	void operator+=( size_t inc ){
		switch ( m_type )
		{
		case eRowForward:
			m_col += inc;
			break;
		case eRowBack:
			m_col -= inc;
			break;
		case eColForward:
			m_row += inc;
			break;
		case eColBack:
			m_row -= inc;
			break;
		}
	}
	PatchEdgeIter operator+( size_t inc ) const {
		PatchEdgeIter it( *this );
		it += inc;
		return it;
	}
	PatchEdgeIter getCrossIter() const {
		switch ( m_type )
		{
		case eRowForward:
			return PatchEdgeIter( *this, eColBack );
		case eRowBack:
			return PatchEdgeIter( *this, eColForward );
		case eColForward:
			return PatchEdgeIter( *this, eRowForward );
		case eColBack:
			return PatchEdgeIter( *this, eRowBack );
		}
	}
};

// returns 0 or 3 CW points
static std::vector<const PatchControl*> Patch_getClosestTriangle( const PatchData& patch, const Winding& w, const Plane3& plane ){
	/*
	// height = 3
	col  0  1  2  3  4
	    10 11 12 13 14  // row 2
	     5  6  7  8  9  // row 1
	     0  1  2  3  4  // row 0 // width = 5
	*/

	const auto triangle_ok = []( const PatchControl& p0, const PatchControl& p1, const PatchControl& p2 ){
		return vector3_length_squared( vector3_cross( p1.m_vertex - p0.m_vertex, p2.m_vertex - p0.m_vertex ) ) > 1;
	};

	const double eps = .25;

	std::vector<const PatchControl*> ret;

	const auto find_triangle = [&ret, &patch, triangle_ok, eps]( const auto& check_func ){
		for( const auto& iter : {
			PatchEdgeIter( patch, PatchEdgeIter::eRowBack, 0 ),
			PatchEdgeIter( patch, PatchEdgeIter::eRowForward, patch.getHeight() - 1 ),
			PatchEdgeIter( patch, PatchEdgeIter::eColBack, patch.getWidth() - 1 ),
			PatchEdgeIter( patch, PatchEdgeIter::eColForward, 0 ) } )
		{
			for( PatchEdgeIter i0 = iter; i0; i0 += 2 ){
				const PatchControl& p0 = *i0;
				if( check_func( p0 ) ){
					for( PatchEdgeIter i1 = i0 + size_t{ 2 }; i1; i1 += 2 ){
						const PatchControl& p1 = *i1;
						if( check_func( p1 )
						 && vector3_length_squared( p1.m_vertex - p0.m_vertex ) > eps ){
							for( PatchEdgeIter i2 = i0.getCrossIter() + size_t{ 1 }, i22 = i1.getCrossIter() + size_t{ 1 }; i2 && i22; ++i2, ++i22 ){
								for( const PatchControl& p2 : { *i2, *i22 } ){
									if( triangle_ok( p0, p1, p2 ) ){
										ret = { &p0, &p1, &p2 };
										return;
									}
								}
							}
						}
					}
				}
			}
		}
	};

	/* try patchControls-on-edge */
	for ( std::size_t i = w.numpoints - 1, j = 0; j < w.numpoints && ret.empty(); i = j, ++j )
	{
		const auto line_close = [eps, line = Line( w[i].vertex, w[j].vertex )]( const PatchControl& p ){
			return vector3_length_squared( line_closest_point( line, p.m_vertex ) - p.m_vertex ) < eps;
		};
		find_triangle( line_close );
	}

	/* try patchControls-on-edgeLine */
	for ( std::size_t i = w.numpoints - 1, j = 0; j < w.numpoints && ret.empty(); i = j, ++j )
	{
		const auto ray_close = [eps, ray = ray_for_points( w[i].vertex, w[j].vertex )]( const PatchControl& p ){
			return ray_squared_distance_to_point( ray, p.m_vertex ) < eps;
		};
		find_triangle( ray_close );
	}

	/* try patchControls-on-facePlane */
	if( ret.empty() ){
		const auto plane_close = [eps, plane]( const PatchControl& p ){
			return std::pow( plane3_distance_to_point( plane, p.m_vertex ), 2 ) < eps;
		};
		find_triangle( plane_close );
	}

	return ret;
}


void Face_getTexture( Face& face, CopiedString& shader, FaceTexture& clipboard ){
	shader = face.GetShader();

	face.GetTexdef( clipboard.m_projection );
	clipboard.m_flags = face.getShader().m_flags;

	clipboard.m_plane = face.getPlane().plane3();
	clipboard.m_winding = face.getWinding();
	clipboard.m_width = face.getShader().width();
	clipboard.m_height = face.getShader().height();

	clipboard.m_colour = face.getShader().state()->getTexture().color;

	clipboard.m_pasteSource = FaceTexture::eBrush;
}
typedef Function<void(Face&, CopiedString&, FaceTexture&), Face_getTexture> FaceGetTexture;

void Face_setTexture( Face& face, const char* shader, const FaceTexture& clipboard, EPasteMode mode, bool setShader ){
	if( setShader ){
		face.SetShader( shader );
		face.SetFlags( clipboard.m_flags );
	}
	// A trisoup carries only a shader (its UVs are baked), so there is no
	// texdef to project or copy onto brush faces.
	if( clipboard.m_pasteSource == FaceTexture::eTrisoup ){
		return;
	}
	if( mode == ePasteValues ){
		face.SetTexdef( clipboard.m_projection, false );
	}
	else if( mode == ePasteProject ){
		face.ProjectTexture( clipboard.m_projection, clipboard.m_plane.normal() );
	}
	else if( mode == ePasteSeamless ){
		if( clipboard.m_pasteSource == FaceTexture::eBrush ){
			DoubleRay line = plane3_intersect_plane3( clipboard.m_plane, face.getPlane().plane3() );
			if( vector3_length_squared( line.direction ) <= 1e-10 ){
				face.ProjectTexture( clipboard.m_projection, clipboard.m_plane.normal() );
				return;
			}

			const Quaternion rotation = quaternion_for_unit_vectors( clipboard.m_plane.normal(), face.getPlane().plane3().normal() );
//			globalOutputStream() << "rotation: " << rotation.x() << ' ' << rotation.y() << ' ' << rotation.z() << ' ' << rotation.w() << ' ' << '\n';
			Matrix4 transform = g_matrix4_identity;
			matrix4_pivoted_rotate_by_quaternion( transform, rotation, line.origin );

			TextureProjection proj = clipboard.m_projection;
			proj.m_brushprimit_texdef.addScale( clipboard.m_width, clipboard.m_height );
			Texdef_transformLocked( proj, clipboard.m_width, clipboard.m_height, clipboard.m_plane, transform, line.origin );
			proj.m_brushprimit_texdef.removeScale( clipboard.m_width, clipboard.m_height );

			face.SetTexdef( proj );

			CopiedString dummy;
			Face_getTexture( face, dummy, g_faceTextureClipboard );
		}
		else if( clipboard.m_pasteSource == FaceTexture::ePatch ){
			const auto pc = Patch_getClosestTriangle( clipboard.m_patch, face.getWinding(), face.getPlane().plane3() );
			// todo in patch->brush, brush->patch shall we apply texture, if alignment part fails?
			if( pc.empty() )
				return;
			PlanePoints vertices{ pc[0]->m_vertex, pc[1]->m_vertex, pc[2]->m_vertex };
			const DoubleVector3 sts[3]{ DoubleVector3( pc[0]->m_texcoord, 0 ),
		                                DoubleVector3( pc[1]->m_texcoord, 0 ),
		                                DoubleVector3( pc[2]->m_texcoord, 0 ) };
			{ // rotate patch points to face plane
				const Plane3 plane = plane3_for_points( vertices );
				const DoubleRay line = plane3_intersect_plane3( face.getPlane().plane3(), plane );
				if( vector3_length_squared( line.direction ) > 1e-10 ){
					const Quaternion rotation = quaternion_for_unit_vectors( plane.normal(), face.getPlane().plane3().normal() );
					Matrix4 rot( g_matrix4_identity );
					matrix4_pivoted_rotate_by_quaternion( rot, rotation, line.origin );
					for( auto& v : vertices )
						matrix4_transform_point( rot, v );
				}
			}
			TextureProjection proj;
			Texdef_from_ST( proj, vertices, sts, clipboard.m_width, clipboard.m_height );
			proj.m_brushprimit_texdef.removeScale( clipboard.m_width, clipboard.m_height );
			face.SetTexdef( proj );

			CopiedString dummy;
			Face_getTexture( face, dummy, g_faceTextureClipboard );
		}
	}
}
typedef Function<void(Face&, const char*, const FaceTexture&, EPasteMode, bool), Face_setTexture> FaceSetTexture;


void Patch_getTexture( Patch& patch, CopiedString& shader, FaceTexture& clipboard ){
	shader = patch.GetShader();
	FaceTextureClipboard_setDefault();

	clipboard.m_width = patch.getShader()->getTexture().width;
	clipboard.m_height = patch.getShader()->getTexture().height;

	clipboard.m_colour = patch.getShader()->getTexture().color;

	clipboard.m_patch.copy( patch );

	clipboard.m_pasteSource = FaceTexture::ePatch;
}
typedef Function<void(Patch&, CopiedString&, FaceTexture&), Patch_getTexture> PatchGetTexture;

void Patch_setTexture( Patch& patch, const char* shader, const FaceTexture& clipboard, EPasteMode mode, bool setShader ){
	if( setShader )
		patch.SetShader( shader );
	if( clipboard.m_pasteSource == FaceTexture::eTrisoup )
		return;
	if( mode == ePasteProject )
		patch.ProjectTexture( clipboard.m_projection, clipboard.m_plane.normal() );
	else if( mode == ePasteSeamless ){
		PatchData patchData;
		patchData.copy( patch );
		const auto pc = Patch_getClosestTriangle( patchData, clipboard.m_winding, clipboard.m_plane );

		if( pc.empty() )
			return;

		PlanePoints vertices{ pc[0]->m_vertex, pc[1]->m_vertex, pc[2]->m_vertex };
		const DoubleVector3 sts[3]{ DoubleVector3( pc[0]->m_texcoord, 0 ),
		                            DoubleVector3( pc[1]->m_texcoord, 0 ),
		                            DoubleVector3( pc[2]->m_texcoord, 0 ) };
		Matrix4 local2tex0; // face tex projection
		{
			TextureProjection proj0( clipboard.m_projection );
			proj0.m_brushprimit_texdef.addScale( clipboard.m_width, clipboard.m_height );
			Texdef_Construct_local2tex( proj0, clipboard.m_width, clipboard.m_height, clipboard.m_plane.normal(), local2tex0 );
		}

		{ // rotate patch points to face plane
			const Plane3 plane = plane3_for_points( vertices );
			const DoubleRay line = plane3_intersect_plane3( clipboard.m_plane, plane );
			if( vector3_length_squared( line.direction ) > 1e-10 ){
				const Quaternion rotation = quaternion_for_unit_vectors( plane.normal(), clipboard.m_plane.normal() );
				Matrix4 rot( g_matrix4_identity );
				matrix4_pivoted_rotate_by_quaternion( rot, rotation, line.origin );
				for( auto& v : vertices )
					matrix4_transform_point( rot, v );
			}
		}

		Matrix4 local2tex; // patch BP tex projection
		Texdef_Construct_local2tex_from_ST( vertices, sts, local2tex );
		Matrix4 tex2local = matrix4_affine_inverse( local2tex );
		tex2local.t().vec3() += tex2local.z().vec3() * clipboard.m_plane.dist(); // adjust t() so that st->world points get to the plane

		const Matrix4 mat = matrix4_multiplied_by_matrix4( local2tex0, tex2local ); // unproject st->world, project to new st
		patch.undoSave();
		for( auto& p : patch ){
			p.m_texcoord = matrix4_transformed_point( mat, Vector3( p.m_texcoord, 0 ) ).vec2();
		}
		patch.controlPointsChanged();
		Patch_textureChanged();

		// Patch_getTexture
		g_faceTextureClipboard.m_width = patch.getShader()->getTexture().width;
		g_faceTextureClipboard.m_height = patch.getShader()->getTexture().height;
		g_faceTextureClipboard.m_colour = patch.getShader()->getTexture().color;
		g_faceTextureClipboard.m_patch.copy( patch );
		g_faceTextureClipboard.m_pasteSource = FaceTexture::ePatch;
	}
}
typedef Function<void(Patch&, const char*, const FaceTexture&, EPasteMode, bool), Patch_setTexture> PatchSetTexture;

// Trisoup textures are a single shader per primitive with baked per-corner UVs:
// the texture clipboard only carries that shader (no texdef/flags/projection).
void TriSoup_getTexture( TriSoup& triSoup, CopiedString& shader, FaceTexture& clipboard ){
	shader = triSoup.GetShader();
	FaceTextureClipboard_setDefault();
	clipboard.m_pasteSource = FaceTexture::eTrisoup;
}
typedef Function<void(TriSoup&, CopiedString&, FaceTexture&), TriSoup_getTexture> TriSoupGetTexture;

void TriSoup_setTexture( TriSoup& triSoup, const char* shader, const FaceTexture& clipboard, EPasteMode mode, bool setShader ){
	(void)clipboard;
	(void)mode;
	if ( setShader && shader != nullptr && !string_empty( shader ) ) {
		triSoup.SetShader( shader );
	}
}
typedef Function<void(TriSoup&, const char*, const FaceTexture&, EPasteMode, bool), TriSoup_setTexture> TriSoupSetTexture;

#include "ientity.h"
void Light_getTexture( Entity& entity, CopiedString& shader, FaceTexture& clipboard ){
	string_parse_colour( Entity_getColourValue( entity ), clipboard.m_colour );
	if( !string_parse_float( entity.getKeyValue( "_light" ), clipboard.m_light ) )
		string_parse_float( entity.getKeyValue( "light" ), clipboard.m_light );

	shader = TextureBrowser_GetSelectedShader(); // preserve shader
}
typedef Function<void(Entity&, CopiedString&, FaceTexture&), Light_getTexture> LightGetTexture;

void Light_setTexture( Entity& entity, const char* shader, const FaceTexture& clipboard, EPasteMode mode, bool setShader ){
	if( mode == ePasteSeamless || mode == ePasteProject ){
		char value[64];
		sprintf( value, "%g %g %g", clipboard.m_colour[0], clipboard.m_colour[1], clipboard.m_colour[2] );
		entity.setKeyValue( "_color", value );
	}
	if( mode == ePasteValues || mode == ePasteProject ){
		/* copypaste of write_intensity() from entity plugin */
		char value[64];
		sprintf( value, "%g", clipboard.m_light );
		if( entity.hasKeyValue( "_light" ) ) //primaryIntensity //if set
			entity.setKeyValue( "_light", value );
		else //secondaryIntensity
			entity.setKeyValue( "light", value ); //otherwise default to "light", which is understood by both q3 and q1
	}
}
typedef Function<void(Entity&, const char*, const FaceTexture&, EPasteMode, bool), Light_setTexture> LightSetTexture;


typedef Callback<void(CopiedString&, FaceTexture&)> GetTextureCallback;
typedef Callback<void(const char*, const FaceTexture&, EPasteMode, bool)> SetTextureCallback;

struct Texturable
{
	GetTextureCallback getTexture;
	SetTextureCallback setTexture;
};


void Face_getClosest( Face& face, SelectionTest& test, SelectionIntersection& bestIntersection, Texturable& texturable ){
	if ( face.isFiltered() ) {
		return;
	}
	SelectionIntersection intersection;
	face.testSelect( test, intersection );
	if ( intersection.valid()
	  && SelectionIntersection_closer( intersection, bestIntersection ) ) {
		bestIntersection = intersection;
		texturable.setTexture = makeCallback( FaceSetTexture(), face );
		texturable.getTexture = makeCallback( FaceGetTexture(), face );
	}
}


class OccludeSelector : public Selector
{
	SelectionIntersection& m_bestIntersection;
	bool& m_occluded;
public:
	OccludeSelector( SelectionIntersection& bestIntersection, bool& occluded ) : m_bestIntersection( bestIntersection ), m_occluded( occluded ){
		m_occluded = false;
	}
	void pushSelectable( Selectable& selectable ) override {
	}
	void popSelectable() override {
	}
	void addIntersection( const SelectionIntersection& intersection ) override {
		if ( SelectionIntersection_closer( intersection, m_bestIntersection ) ) {
			m_bestIntersection = intersection;
			m_occluded = true;
		}
	}
};

class BrushGetClosestFaceVisibleWalker : public scene::Graph::Walker
{
	SelectionTest& m_test;
	Texturable& m_texturable;
	mutable SelectionIntersection m_bestIntersection;
public:
	BrushGetClosestFaceVisibleWalker( SelectionTest& test, Texturable& texturable ) : m_test( test ), m_texturable( texturable ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		if ( !path.top().get().visible() )
			return false;
		BrushInstance* brush = Instance_getBrush( instance );
		if ( brush != 0 ) {
			m_test.BeginMesh( brush->localToWorld() );

			for ( const auto& face : brush->getBrush() )
			{
				Face_getClosest( *face, m_test, m_bestIntersection, m_texturable );
			}
		}
		else
		{
			SelectionTestable* selectionTestable = Instance_getSelectionTestable( instance );
			if ( selectionTestable ) {
				bool occluded;
				OccludeSelector selector( m_bestIntersection, occluded );
				selectionTestable->testSelect( selector, m_test );
				if ( occluded ) {
					Patch* patch = Node_getPatch( path.top() );
					if ( patch != 0 ) {
						m_texturable.setTexture = makeCallback( PatchSetTexture(), *patch );
						m_texturable.getTexture = makeCallback( PatchGetTexture(), *patch );
						return true;
					}
					TriSoup* triSoup = Node_getTriSoup( path.top().get() );
					if ( triSoup != 0 ) {
						m_texturable.setTexture = makeCallback( TriSoupSetTexture(), *triSoup );
						m_texturable.getTexture = makeCallback( TriSoupGetTexture(), *triSoup );
						return true;
					}
					Entity* entity = Node_getEntity( path.top() );
					if( entity != 0 && string_equal_n( entity->getClassName(), "light", 5 ) ){
						m_texturable.setTexture = makeCallback( LightSetTexture(), *entity );
						m_texturable.getTexture = makeCallback( LightGetTexture(), *entity );
					}
					else{
						m_texturable = Texturable();
					}
				}
			}
		}
		return true;
	}
};

Texturable Scene_getClosestTexturable( scene::Graph& graph, SelectionTest& test ){
	Texturable texturable;
	graph.traverse( BrushGetClosestFaceVisibleWalker( test, texturable ) );
	return texturable;
}

bool Scene_getClosestTexture( scene::Graph& graph, SelectionTest& test, CopiedString& shader, FaceTexture& clipboard ){
	Texturable texturable = Scene_getClosestTexturable( graph, test );
	if ( texturable.getTexture != GetTextureCallback() ) {
		texturable.getTexture( shader, clipboard );
		return true;
	}
	return false;
}

void Scene_setClosestTexture( scene::Graph& graph, SelectionTest& test, const char* shader, const FaceTexture& clipboard, EPasteMode mode, bool setShader ){
	Texturable texturable = Scene_getClosestTexturable( graph, test );
	if ( texturable.setTexture != SetTextureCallback() ) {
		texturable.setTexture( shader, clipboard, mode, setShader );
	}
}

void TextureBrowser_SetSelectedShader( const char* shader );
const char* TextureBrowser_GetSelectedShader();

void Scene_copyClosestTexture( SelectionTest& test ){
	CopiedString shader;
	if ( Scene_getClosestTexture( GlobalSceneGraph(), test, shader, g_faceTextureClipboard ) ) {
		TextureBrowser_SetSelectedShader( shader.c_str() );
	}
}

const char* Scene_applyClosestTexture_getUndoName( bool shift, bool ctrl, bool alt ){
	const EPasteMode mode = pastemode_for_modifiers( shift, ctrl );
	const bool setShader = pastemode_if_setShader( mode, alt );
	switch ( mode )
	{
	default: //case ePasteNone:
		return "paintTexture";
	case ePasteValues:
		return setShader? "paintTexture,Values,LightPower" : "paintTexDefValues";
	case ePasteSeamless:
		return setShader? "paintTextureSeamless,LightColor" : "paintTexDefValuesSeamless";
	case ePasteProject:
		return setShader? "projectTexture,LightColor&Power" : "projectTexDefValues";
	}
}

void Scene_applyClosestTexture( SelectionTest& test, bool shift, bool ctrl, bool alt, bool texturize_selected = false ){
//	UndoableCommand command( "facePaintTexture" );

	const EPasteMode mode = pastemode_for_modifiers( shift, ctrl );
	const bool setShader = pastemode_if_setShader( mode, alt );

	if( texturize_selected ){
		if( setShader && mode != ePasteSeamless )
			Select_SetShader( TextureBrowser_GetSelectedShader() );
		if( mode == ePasteValues )
			Select_SetTexdef( g_faceTextureClipboard.m_projection, false, false );
		else if( mode == ePasteProject )
			Select_ProjectTexture( g_faceTextureClipboard.m_projection, g_faceTextureClipboard.m_plane.normal() );
	}

	Scene_setClosestTexture( GlobalSceneGraph(), test, TextureBrowser_GetSelectedShader(), g_faceTextureClipboard, mode, setShader );

	SceneChangeNotify();
}





void SelectedFaces_copyTexture(){
	if ( !g_SelectedFaceInstances.empty() ) {
		Face& face = g_SelectedFaceInstances.last().getFace();
		face.GetTexdef( g_faceTextureClipboard.m_projection );
		g_faceTextureClipboard.m_flags = face.getShader().m_flags;

		const char* shader = face.getShader().getShader();
		TextureBrowser_SetSelectedShader( shader );
		QApplication::clipboard()->setText( shader );
	}
	else{
		Patch* patch = nullptr;
		Scene_forEachSelectedPatch( [&patch]( PatchInstance& p ){ if( !patch ) patch = &p.getPatch(); } );
		if( patch ){
			CopiedString shader;
			Patch_getTexture( *patch, shader, g_faceTextureClipboard );
			TextureBrowser_SetSelectedShader( shader.c_str() );
			QApplication::clipboard()->setText( shader.c_str() );
		}
		else{
			// Trisoup surface: one shader per primitive, no texdef/UV clipboard.
			TriSoup* triSoup = nullptr;
			Scene_forEachSelectedTriSoupInstance( [&]( TriSoupInstance& instance ){
				if ( triSoup != nullptr || !instance.path().top().get().visible() ) {
					return;
				}
				triSoup = Node_getTriSoup( instance.path().top().get() );
			} );
			if ( triSoup != nullptr ) {
				CopiedString shader;
				TriSoup_getTexture( *triSoup, shader, g_faceTextureClipboard );
				if ( !shader.empty() ) {
					TextureBrowser_SetSelectedShader( shader.c_str() );
					QApplication::clipboard()->setText( shader.c_str() );
				}
			}
		}
	}
}

void FaceInstance_pasteTexture( FaceInstance& faceInstance ){
	faceInstance.getFace().SetTexdef( g_faceTextureClipboard.m_projection );
	faceInstance.getFace().SetShader( TextureBrowser_GetSelectedShader() );
	faceInstance.getFace().SetFlags( g_faceTextureClipboard.m_flags );
	SceneChangeNotify();
}

bool SelectedFaces_empty(){
	return g_SelectedFaceInstances.empty();
}

void SelectedFaces_pasteTexture(){
	UndoableCommand command( "facePasteTexture" );
	g_SelectedFaceInstances.foreach( FaceInstance_pasteTexture );
}



void SurfaceInspector_constructPreferences( PreferencesPage& page ){
	page.appendCheckBox( "", "Surface Inspector Increments Match Grid", g_si_globals.m_bSnapTToGrid );
}
void SurfaceInspector_constructPage( PreferenceGroup& group ){
	PreferencesPage page( group.createPage( "Surface Inspector", "Surface Inspector Preferences" ) );
	SurfaceInspector_constructPreferences( page );
}
void SurfaceInspector_registerPreferencesPage(){
	PreferencesDialog_addSettingsPage( makeCallbackF( SurfaceInspector_constructPage ) );
}

void SurfaceInspector_registerCommands(){
	GlobalCommands_insert( "TextureReset/Cap", makeCallbackF( SurfaceInspector_ResetTexture ), QKeySequence( "Shift+N" ) );
	GlobalCommands_insert( "FitTexture", makeCallbackF( SurfaceInspector_FitTexture ), QKeySequence( "Ctrl+F" ) );
	GlobalCommands_insert( "FitTextureWidth", makeCallbackF( SurfaceInspector_FaceFitWidth ) );
	GlobalCommands_insert( "FitTextureHeight", makeCallbackF( SurfaceInspector_FaceFitHeight ) );
	GlobalCommands_insert( "FitTextureWidthOnly", makeCallbackF( SurfaceInspector_FaceFitWidthOnly ) );
	GlobalCommands_insert( "FitTextureHeightOnly", makeCallbackF( SurfaceInspector_FaceFitHeightOnly ) );
	GlobalCommands_insert( "TextureProjectAxial", makeCallbackF( SurfaceInspector_ProjectTexture_eProjectAxial ) );
	GlobalCommands_insert( "TextureProjectOrtho", makeCallbackF( SurfaceInspector_ProjectTexture_eProjectOrtho ) );
	GlobalCommands_insert( "TextureProjectCam", makeCallbackF( SurfaceInspector_ProjectTexture_eProjectCam ) );
	GlobalCommands_insert( "SurfaceInspector", makeCallbackF( SurfaceInspector_toggleShown ), QKeySequence( "S" ) );

//	GlobalCommands_insert( "FaceCopyTexture", makeCallbackF( SelectedFaces_copyTexture ) );
//	GlobalCommands_insert( "FacePasteTexture", makeCallbackF( SelectedFaces_pasteTexture ) );
}


#include "preferencesystem.h"


void SurfaceInspector_Construct(){
	g_SurfaceInspector = new SurfaceInspector;

	SurfaceInspector_registerCommands();

	FaceTextureClipboard_setDefault();

	GlobalPreferenceSystem().registerPreference( "SI_SurfaceTexdef_Scale1", FloatImportStringCaller( g_si_globals.scale[0] ), FloatExportStringCaller( g_si_globals.scale[0] ) );
	GlobalPreferenceSystem().registerPreference( "SI_SurfaceTexdef_Scale2", FloatImportStringCaller( g_si_globals.scale[1] ), FloatExportStringCaller( g_si_globals.scale[1] ) );
	GlobalPreferenceSystem().registerPreference( "SI_SurfaceTexdef_Shift1", FloatImportStringCaller( g_si_globals.shift[0] ), FloatExportStringCaller( g_si_globals.shift[0] ) );
	GlobalPreferenceSystem().registerPreference( "SI_SurfaceTexdef_Shift2", FloatImportStringCaller( g_si_globals.shift[1] ), FloatExportStringCaller( g_si_globals.shift[1] ) );
	GlobalPreferenceSystem().registerPreference( "SI_SurfaceTexdef_Rotate", FloatImportStringCaller( g_si_globals.rotate ), FloatExportStringCaller( g_si_globals.rotate ) );
	GlobalPreferenceSystem().registerPreference( "SnapTToGrid", BoolImportStringCaller( g_si_globals.m_bSnapTToGrid ), BoolExportStringCaller( g_si_globals.m_bSnapTToGrid ) );

	typedef FreeCaller<void(const Selectable&), SurfaceInspector_SelectionChanged> SurfaceInspectorSelectionChangedCaller;
	GlobalSelectionSystem().addSelectionChangeCallback( SurfaceInspectorSelectionChangedCaller() );
	typedef FreeCaller<void(), SurfaceInspector_updateSelection> SurfaceInspectorUpdateSelectionCaller;
	Brush_addTextureChangedCallback( SurfaceInspectorUpdateSelectionCaller() );
	Patch_addTextureChangedCallback( SurfaceInspectorUpdateSelectionCaller() );
	TriSoup_addTextureChangedCallback( SurfaceInspectorUpdateSelectionCaller() );

	SurfaceInspector_registerPreferencesPage();
}
void SurfaceInspector_Destroy(){
	delete g_SurfaceInspector;
}

