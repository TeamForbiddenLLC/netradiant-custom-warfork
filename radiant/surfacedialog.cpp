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

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <vector>

#include "signal/isignal.h"
#include "math/vector.h"
#include "math/matrix.h"
#include "math/pi.h"
#include "texturelib.h"
#include "shaderlib.h"
#include "stringio.h"
#include "os/path.h"

#include "gtkutil/idledraw.h"
#include "nonmodal.h"
#include "panel.h"
#include "viewwidget.h"
#include "map.h"
#include "select.h"
#include "patchmanip.h"
#include "brushmanip.h"
#include "patchdialog.h"
#include "preferences.h"
#include "brush_primit.h"
#include "xywindow.h"
#include "mainframe.h"
#include "dialog.h"
#include "brush.h"
#include "patch.h"
#include "commands.h"
#include "stream/stringstream.h"
#include "grid.h"
#include "textureentry.h"


void SurfaceInspector_GridChange();

struct OverlayBounds
{
	float minU = 0.0f, minV = 0.0f, maxU = 0.0f, maxV = 0.0f;
	float MidU() const { return ( minU + maxU ) * 0.5f; }
	float MidV() const { return ( minV + maxV ) * 0.5f; }
};

class SurfaceTextureView final : public ViewWidget
{
	using Cursor = shell::Shell::Cursor;
	// position in pixels
	struct Point
	{
		double m_x, m_y;
		Point( double x = 0, double y = 0 ) : m_x( x ), m_y( y ){
		}
		double x() const {
			return m_x;
		}
		double y() const {
			return m_y;
		}
	};
	static constexpr float kMinZoom = 0.125f;
	static constexpr float kMaxZoom = 32.0f;

	enum class UVHandle { None, ScaleLeft, ScaleRight, ScaleTop, ScaleBottom, Rotate };
	enum class UVDrag { None, Translate, ScaleU, ScaleV, Rotate };

	CopiedString m_shaderName;
	Vector2 m_center{ 0.5f, 0.5f };
	Vector2 m_origin{ 0.0f, 0.0f }; // UV transformation origin, tile space
	Vector2 m_originGrab{ 0.0f, 0.0f };
	const Face* m_originFace = nullptr; // face whose UVs the auto-placed origin follows
	float m_zoom = 1.0f;
	bool m_panning = false;
	bool m_draggingOrigin = false;
	Point m_lastMouse;
	double m_scale = 1.0;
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
	}

	Point TileToScreen( const Vector2& p ) const {
		return Point( m_width * 0.5 + ( p.x() - m_center.x() ) * m_scaleX,
		                m_height * 0.5 + ( p.y() - m_center.y() ) * m_scaleY );
	}
	Point OriginScreenPos() const {
		return TileToScreen( m_origin );
	}
	Vector2 TileAt( const Point& devicePos ) const {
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
	static bool ComputeBounds( const std::vector<std::vector<Vector2>>& polygons, OverlayBounds& bounds ){
		if ( polygons.empty() ) {
			return false;
		}
		OverlayBounds b;
		b.minU = b.minV = 1e30f;
		b.maxU = b.maxV = -1e30f;
		for ( const auto& polygon : polygons ) {
			for ( const Vector2& p : polygon ) {
				b.minU = std::min( b.minU, p.x() );
				b.maxU = std::max( b.maxU, p.x() );
				b.minV = std::min( b.minV, p.y() );
				b.maxV = std::max( b.maxV, p.y() );
			}
		}
		bounds = b;
		return true;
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
	bool GetOverlayBounds( OverlayBounds& bounds ) const {
		std::vector<std::vector<Vector2>> polygons;
		if ( !GetSelectedFacePolygons( polygons ) ) {
			return false;
		}
		return ComputeBounds( polygons, bounds );
	}
	// rotation knob next to the transformation origin (the pivot); kept close to the
	// origin so it cannot be clipped by the view edge after the auto-fit framing
	Point RotateHandlePos() const {
		const Point origin = OriginScreenPos();
		return Point( origin.x() + 22.0 * m_scale, origin.y() + 22.0 * m_scale );
	}
	UVHandle HandleAt( const Point& devicePos, const OverlayBounds& b ) const {
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			return UVHandle::None;
		}
		const double rotateRadius = 9.0 * m_scale;
		const Point rotatePos = RotateHandlePos();
		const double rdx = devicePos.x() - rotatePos.x();
		const double rdy = devicePos.y() - rotatePos.y();
		if ( rdx * rdx + rdy * rdy <= rotateRadius * rotateRadius ) {
			return UVHandle::Rotate;
		}
		const double half = 8.0 * m_scale;
		const auto nearPos = [&]( const Vector2& tile ){
			const Point screen = TileToScreen( tile );
			return std::fabs( devicePos.x() - screen.x() ) <= half
			       && std::fabs( devicePos.y() - screen.y() ) <= half;
		};
		if ( nearPos( Vector2( b.minU, b.MidV() ) ) ) {
			return UVHandle::ScaleLeft;
		}
		if ( nearPos( Vector2( b.maxU, b.MidV() ) ) ) {
			return UVHandle::ScaleRight;
		}
		if ( nearPos( Vector2( b.MidU(), b.minV ) ) ) {
			return UVHandle::ScaleTop;
		}
		if ( nearPos( Vector2( b.MidU(), b.maxV ) ) ) {
			return UVHandle::ScaleBottom;
		}
		return UVHandle::None;
	}
	bool OverlayHit( const Point& devicePos ) const {
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			return false;
		}
		std::vector<std::vector<Vector2>> polygons;
		if ( !GetSelectedFacePolygons( polygons ) ) {
			return false;
		}
		const Vector2 tile = TileAt( devicePos );
		const double edgeRadius = 6.0 * m_scale;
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
				const Point sa = TileToScreen( a );
				const Point sb = TileToScreen( b );
				const double vx = sb.x() - sa.x();
				const double vy = sb.y() - sa.y();
				const double wx = devicePos.x() - sa.x();
				const double wy = devicePos.y() - sa.y();
				const double len2 = vx * vx + vy * vy;
				double t = len2 > 0.0 ? ( wx * vx + wy * vy ) / len2 : 0.0;
				t = std::clamp( t, 0.0, 1.0 );
				const double dx = wx - t * vx;
				const double dy = wy - t * vy;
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
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f || g_SelectedFaceInstances.empty() ) {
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
		SceneChangeNotify();
		queueDraw();
	}
	void FinishUVDrag(){
		if ( m_uvDrag == UVDrag::None ) {
			return;
		}
		m_uvDrag = UVDrag::None;
		setCursor( Cursor::Arrow );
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
			SceneChangeNotify();
			m_uvUndo.reset();
			queueDraw();
		}
		m_dragStartFaces.clear();
		m_dragStartPolygons.clear();
		m_dragDisplayPolygons.clear();
		m_dragFaceOffsets.clear();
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
	bool OriginHit( const Point& devicePos ) const {
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			return false;
		}
		const Point o = OriginScreenPos();
		const double dx = devicePos.x() - o.x();
		const double dy = devicePos.y() - o.y();
		const double radius = 10.0 * m_scale;
		return dx * dx + dy * dy <= radius * radius;
	}
public:
	SurfaceTextureView() : ViewWidget( "!surfaceTexture", false ){
	}
	/// \brief Ends what is being dragged.
	void stop(){
		FinishUVDrag();
		m_draggingOrigin = m_panning = false;
		setCursor( Cursor::Arrow );
	}
	void SetShader( const char* name ){
		name = name != nullptr ? name : "";
		if ( !string_equal( m_shaderName.c_str(), name ) ) {
			m_shaderName = name;
			m_center = Vector2( 0.5f, 0.5f );
			m_origin = Vector2( 0.0f, 0.0f );
			m_originFace = nullptr;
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
			setCursor( Cursor::Arrow );
		}
		queueDraw();
	}
protected:
	void paint( gfx::DrawContext& context ) override {
		m_scale = scale();
		m_width = width();
		m_height = height();

		context.ortho( 0, m_width, m_height, 0, -1, 1 );
		context.modelview = g_matrix4_identity;

		const gfx::Colour background( 0.18f, 0.18f, 0.18f );
		context.clear( &background, false );

		m_scaleX = 0.0f;
		m_scaleY = 0.0f;

		gfx::TextureId textureNumber = 0;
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
		const bool hasOverlay = textureNumber != 0 && GetSelectedFacePolygons( overlayPolygons );
		if ( hasOverlay && m_width > 0 && m_height > 0 ) {
			// on a new surface, place the transformation origin at the true center of the
			// UV figure's bounds (it magnet-snaps to the tile grid when dragged) and fit
			// the view to the UV projection (same framing as double-click)
			const Face* face = &g_SelectedFaceInstances.last().getFace();
			if ( face != m_originFace ) {
				m_originFace = face;
				OverlayBounds bounds;
				if ( ComputeBounds( overlayPolygons, bounds ) ) {
					m_origin = Vector2( bounds.MidU(), bounds.MidV() );
					FitViewToBounds( bounds.minU, bounds.minV, bounds.maxU, bounds.maxV, textureWidth, textureHeight );
				}
			}
		}
		else {
			m_originFace = nullptr;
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

			context.state.blend = true;
			context.state.texture = textureNumber;
			// darken the texture via vertex colour modulation so the
			// tile grid and transformation origin stay readable on bright textures
			context.colour = gfx::Colour( 0.75f, 0.75f, 0.75f, 1.0f );
			context.begin( gfx::Primitive::Quads );
			context.setTexcoord( uMin, vMin );
			context.vertex( 0.0f, 0.0f );
			context.setTexcoord( uMax, vMin );
			context.vertex( static_cast<float>( m_width ), 0.0f );
			context.setTexcoord( uMax, vMax );
			context.vertex( static_cast<float>( m_width ), static_cast<float>( m_height ) );
			context.setTexcoord( uMin, vMax );
			context.vertex( 0.0f, static_cast<float>( m_height ) );
			context.end();
			context.state.texture = 0;

			// tile grid: one light grey line per texture repeat
			context.colour = gfx::Colour( 0.85f, 0.85f, 0.85f, 0.9f );
			context.state.lineWidth = 1.0f;
			context.begin( gfx::Primitive::Lines );
			for ( int i = float_to_integer( std::ceil( uMin ) ); i <= float_to_integer( std::floor( uMax ) ); ++i ) {
				const float x = halfWidth + ( static_cast<float>( i ) - m_center.x() ) * m_scaleX;
				context.vertex( x, 0.0f );
				context.vertex( x, static_cast<float>( m_height ) );
			}
			for ( int i = float_to_integer( std::ceil( vMin ) ); i <= float_to_integer( std::floor( vMax ) ); ++i ) {
				const float y = halfHeight + ( static_cast<float>( i ) - m_center.y() ) * m_scaleY;
				context.vertex( 0.0f, y );
				context.vertex( static_cast<float>( m_width ), y );
			}
			context.end();
			context.colour = gfx::Colour( 1.0f, 1.0f, 1.0f, 1.0f );
			context.state.lineWidth = 1.0f;
			context.state.blend = false;

			// read-only UV overlay of the selected brush faces (tile space = winding UV)
			if ( hasOverlay ) {
				context.state.blend = true;
				const auto toScreenX = [&]( float u ){ return halfWidth + ( u - m_center.x() ) * m_scaleX; };
				const auto toScreenY = [&]( float v ){ return halfHeight + ( v - m_center.y() ) * m_scaleY; };
				context.colour = gfx::Colour( 1.0f, 0.85f, 0.2f, 0.16f );
				for ( const auto& polygon : overlayPolygons ) {
					context.begin( gfx::Primitive::TriangleFan );
					for ( const Vector2& p : polygon ) {
						context.vertex( toScreenX( p.x() ), toScreenY( p.y() ) );
					}
					context.end();
				}
				context.colour = gfx::Colour( 1.0f, 0.9f, 0.25f, 0.95f );
				context.state.lineWidth = 1.0f;
				for ( const auto& polygon : overlayPolygons ) {
					context.begin( gfx::Primitive::LineLoop );
					for ( const Vector2& p : polygon ) {
						context.vertex( toScreenX( p.x() ), toScreenY( p.y() ) );
					}
					context.end();
				}

				// UV shape handles (screen-space sized): four edge squares for scaling
				// in U or V about the origin, and a rotation knob above the top edge
				OverlayBounds bounds;
				if ( ComputeBounds( overlayPolygons, bounds ) ) {
					const float s = static_cast<float>( m_scale );
					const auto drawQuad = [&]( const Point& center, float half ){
						const float x = static_cast<float>( center.x() );
						const float y = static_cast<float>( center.y() );
						context.begin( gfx::Primitive::Quads );
						context.vertex( x - half, y - half );
						context.vertex( x + half, y - half );
						context.vertex( x + half, y + half );
						context.vertex( x - half, y + half );
						context.end();
					};
					const auto drawDisk = [&]( const Point& center, float radius ){
						context.begin( gfx::Primitive::TriangleFan );
						context.vertex( static_cast<float>( center.x() ), static_cast<float>( center.y() ) );
						for ( int i = 0; i <= 20; ++i ) {
							const float a = static_cast<float>( i ) * static_cast<float>( c_2pi / 20.0 );
							context.vertex( static_cast<float>( center.x() ) + std::cos( a ) * radius,
							                 static_cast<float>( center.y() ) + std::sin( a ) * radius );
						}
						context.end();
					};
					const Point left = TileToScreen( Vector2( bounds.minU, bounds.MidV() ) );
					const Point right = TileToScreen( Vector2( bounds.maxU, bounds.MidV() ) );
					const Point top = TileToScreen( Vector2( bounds.MidU(), bounds.minV ) );
					const Point bottom = TileToScreen( Vector2( bounds.MidU(), bounds.maxV ) );
					const Point origin = OriginScreenPos();
					const Point knob = RotateHandlePos();
					// rotation stem: dark underlay then yellow line from the pivot to the knob
					context.colour = gfx::Colour( 0.0f, 0.0f, 0.0f, 0.9f );
					context.state.lineWidth = 3.0f * s;
					context.begin( gfx::Primitive::Lines );
					context.vertex( static_cast<float>( origin.x() ), static_cast<float>( origin.y() ) );
					context.vertex( static_cast<float>( knob.x() ), static_cast<float>( knob.y() ) );
					context.end();
					context.colour = gfx::Colour( 1.0f, 0.9f, 0.25f, 1.0f );
					context.state.lineWidth = 1.0f;
					context.begin( gfx::Primitive::Lines );
					context.vertex( static_cast<float>( origin.x() ), static_cast<float>( origin.y() ) );
					context.vertex( static_cast<float>( knob.x() ), static_cast<float>( knob.y() ) );
					context.end();
					// handles: dark outline then yellow fill
					context.colour = gfx::Colour( 0.0f, 0.0f, 0.0f, 0.9f );
					for ( const Point& p : { left, right, top, bottom } ) {
						drawQuad( p, 6.0f * s );
					}
					drawDisk( knob, 6.0f * s );
					context.colour = gfx::Colour( 1.0f, 0.9f, 0.25f, 1.0f );
					for ( const Point& p : { left, right, top, bottom } ) {
						drawQuad( p, 4.0f * s );
					}
					drawDisk( knob, 4.0f * s );
				}
				context.colour = gfx::Colour( 1.0f, 1.0f, 1.0f, 1.0f );
				context.state.lineWidth = 1.0f;
				context.state.blend = false;
			}

			// transformation origin: two short axis arms (red = U, green = V) like the UV
			// Tool's pivot, independent of the tile grid (which only moves with the
			// texture itself: pan/zoom/drag/scale)
			const float originX = halfWidth + ( m_origin.x() - m_center.x() ) * m_scaleX;
			const float originY = halfHeight + ( m_origin.y() - m_center.y() ) * m_scaleY;
			context.state.blend = true;
			const float arm = 24.0f * static_cast<float>( m_scale );
			const float thickness = ( m_draggingOrigin ? 4.0f : 2.0f ) * static_cast<float>( m_scale );
			const float pad = 1.5f * static_cast<float>( m_scale );
			// draw the arms as quads rather than wide GL lines: wide line rasterization
			// varies between drivers (and has been seen to distort the arm length);
			// the dark pass is an outline that keeps the arms readable over any texture
			const auto drawCross = [&]( float halfLength, float halfThickness, float red, float green, float blue, float alpha ){
				context.colour = gfx::Colour( red, green, blue, alpha );
				context.begin( gfx::Primitive::Quads );
				// horizontal arm (U)
				context.vertex( originX - halfLength, originY - halfThickness );
				context.vertex( originX + halfLength, originY - halfThickness );
				context.vertex( originX + halfLength, originY + halfThickness );
				context.vertex( originX - halfLength, originY + halfThickness );
				// vertical arm (V)
				context.vertex( originX - halfThickness, originY - halfLength );
				context.vertex( originX + halfThickness, originY - halfLength );
				context.vertex( originX + halfThickness, originY + halfLength );
				context.vertex( originX - halfThickness, originY + halfLength );
				context.end();
			};
			drawCross( arm + pad, thickness * 0.5f + pad, 0.0f, 0.0f, 0.0f, 0.9f );
			drawCross( arm, thickness * 0.5f, 1.0f, 0.15f, 0.15f, 1.0f );
			{
				// vertical arm in green on top
				context.colour = gfx::Colour( 0.15f, 0.95f, 0.15f, 1.0f );
				context.begin( gfx::Primitive::Quads );
				context.vertex( originX - thickness * 0.5f, originY - arm );
				context.vertex( originX + thickness * 0.5f, originY - arm );
				context.vertex( originX + thickness * 0.5f, originY + arm );
				context.vertex( originX - thickness * 0.5f, originY + arm );
				context.end();
			}
			context.colour = gfx::Colour( 1.0f, 1.0f, 1.0f, 1.0f );
			context.state.lineWidth = 1.0f;
			context.state.blend = false;
		}

	}
	void mousePress( const MouseEvent& event ) override {
		if ( event.button() == MouseButton::Left && shell::globalShell().ui().clicks() == 2 ) {
			return mouseDoubleClick();
		}
		if ( event.button() == MouseButton::Right ) {
			m_panning = true;
			m_lastMouse = Point( event.x(), event.y() );
			setCursor( Cursor::Move );
			return;
		}
		if ( event.button() == MouseButton::Left && !m_panning ) {
			const Point position( event.x(), event.y() );
			if ( OriginHit( position ) ) {
				m_draggingOrigin = true;
				m_originGrab = m_origin - TileAt( position );
				setCursor( Cursor::Move );
				return;
			}
			OverlayBounds bounds;
			if ( m_scaleX > 0.0f && m_scaleY > 0.0f && GetOverlayBounds( bounds ) ) {
				const UVHandle handle = HandleAt( position, bounds );
				const Vector2 tile = TileAt( position );
				if ( handle == UVHandle::Rotate ) {
					CaptureDragStart();
					m_uvDrag = UVDrag::Rotate;
					m_dragOrigin = m_origin;
					m_rotateLastAngle = std::atan2( tile.y() - m_dragOrigin.y(), tile.x() - m_dragOrigin.x() );
					m_rotateAccum = 0.0f;
					m_uvDragIdentity = true;
					setCursor( Cursor::Move );
					return;
				}
				if ( handle == UVHandle::ScaleLeft || handle == UVHandle::ScaleRight ) {
					CaptureDragStart();
					m_uvDrag = UVDrag::ScaleU;
					m_dragOrigin = m_origin;
					m_dragStartBounds = bounds;
					m_dragEdge = handle == UVHandle::ScaleLeft ? bounds.minU : bounds.maxU;
					m_dragGrab = Vector2( m_dragEdge - tile.x(), 0.0f );
					m_uvDragIdentity = true;
					setCursor( Cursor::SizeH );
					return;
				}
				if ( handle == UVHandle::ScaleTop || handle == UVHandle::ScaleBottom ) {
					CaptureDragStart();
					m_uvDrag = UVDrag::ScaleV;
					m_dragOrigin = m_origin;
					m_dragStartBounds = bounds;
					m_dragEdge = handle == UVHandle::ScaleTop ? bounds.minV : bounds.maxV;
					m_dragGrab = Vector2( 0.0f, m_dragEdge - tile.y() );
					m_uvDragIdentity = true;
					setCursor( Cursor::SizeV );
					return;
				}
				if ( OverlayHit( position ) ) {
					CaptureDragStart();
					m_uvDrag = UVDrag::Translate;
					m_dragOrigin = m_origin;
					m_dragStartTile = tile;
					m_dragStartBounds = bounds;
					m_uvDragIdentity = true;
					setCursor( Cursor::Move );
					return;
				}
			}
		}
	}
	void mouseMove( const MouseEvent& event ) override {
		const Point position( event.x(), event.y() );
		if ( m_draggingOrigin ) {
			if ( m_scaleX > 0.0f && m_scaleY > 0.0f ) {
				const Vector2 target = SnapToGrid( TileAt( position ) + m_originGrab );
				if ( !( target == m_origin ) ) {
					m_origin = target;
					queueDraw();
				}
			}
			return;
		}
		if ( m_uvDrag != UVDrag::None ) {
			const Vector2 tile = TileAt( position );
			if ( m_uvDrag == UVDrag::Translate ) {
				Vector2 rawDelta = tile - m_dragStartTile;
				int lockedAxis = 0;
				if ( event.modifiers().testFlag( Modifiers::Shift ) ) {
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
				const bool proportional = event.modifiers().testFlag( Modifiers::Shift );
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
				const bool proportional = event.modifiers().testFlag( Modifiers::Shift );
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
				const float angle = std::atan2( tile.y() - m_dragOrigin.y(), tile.x() - m_dragOrigin.x() );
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
				if ( event.modifiers().testFlag( Modifiers::Shift ) ) {
					const float step = static_cast<float>( c_pi / 12.0 ); // 15 degrees
					applied = std::round( applied / step ) * step;
				}
				Matrix4 transform = matrix4_translation_for_vec3( Vector3( m_dragOrigin.x(), m_dragOrigin.y(), 0.0f ) );
				matrix4_multiply_by_matrix4( transform, matrix4_rotation_for_z( applied ) );
				matrix4_translate_by_vec3( transform, Vector3( -m_dragOrigin.x(), -m_dragOrigin.y(), 0.0f ) );
				ApplyUVTransform( transform );
			}
			return;
		}
		if ( m_panning ) {
			const Point delta( position.x() - m_lastMouse.x(), position.y() - m_lastMouse.y() );
			m_lastMouse = position;
			if ( m_scaleX > 0.0f && m_scaleY > 0.0f ) {
				m_center.x() -= static_cast<float>( delta.x() ) / m_scaleX;
				m_center.y() -= static_cast<float>( delta.y() ) / m_scaleY;
				queueDraw();
			}
			return;
		}
		if ( m_scaleX > 0.0f ) {
			if ( OriginHit( position ) ) {
				setCursor( Cursor::Pointing );
			}
			else {
				OverlayBounds bounds;
				bool handled = false;
				if ( m_scaleY > 0.0f && GetOverlayBounds( bounds ) ) {
					const UVHandle handle = HandleAt( position, bounds );
					if ( handle == UVHandle::ScaleLeft || handle == UVHandle::ScaleRight ) {
						setCursor( Cursor::SizeH );
						handled = true;
					}
					else if ( handle == UVHandle::ScaleTop || handle == UVHandle::ScaleBottom ) {
						setCursor( Cursor::SizeV );
						handled = true;
					}
					else if ( handle == UVHandle::Rotate ) {
						setCursor( Cursor::Crosshair );
						handled = true;
					}
					else if ( OverlayHit( position ) ) {
						setCursor( Cursor::Move );
						handled = true;
					}
				}
				if ( !handled ) {
					setCursor( Cursor::Arrow );
				}
			}
		}
	}
	void mouseRelease( const MouseEvent& event ) override {
		if ( event.button() == MouseButton::Left && m_draggingOrigin ) {
			m_draggingOrigin = false;
			setCursor( Cursor::Arrow );
			queueDraw(); // the arms are thin again
			return;
		}
		if ( event.button() == MouseButton::Left && m_uvDrag != UVDrag::None ) {
			FinishUVDrag();
			return;
		}
		if ( event.button() == MouseButton::Right && m_panning ) {
			m_panning = false;
			setCursor( Cursor::Arrow );
			return;
		}
	}
	void mouseDoubleClick(){
		if ( m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			return;
		}
		// fit the view to the selected surface's UV projection; with no overlay,
		// reset to one centered texture tile
		const float oldZoom = m_zoom;
		std::vector<std::vector<Vector2>> polygons;
		if ( GetSelectedFacePolygons( polygons ) ) {
			float minU = 1e30f, minV = 1e30f, maxU = -1e30f, maxV = -1e30f;
			for ( const auto& polygon : polygons ) {
				for ( const Vector2& p : polygon ) {
					minU = std::min( minU, p.x() );
					maxU = std::max( maxU, p.x() );
					minV = std::min( minV, p.y() );
					maxV = std::max( maxV, p.y() );
				}
			}
			FitViewToBounds( minU, minV, maxU, maxV, m_textureWidth, m_textureHeight );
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
		queueDraw();
	}
	void wheel( const WheelEvent& event ) override {
		const float steps = event.delta(); // notches
		if ( steps == 0 || m_scaleX <= 0.0f || m_scaleY <= 0.0f ) {
			return;
		}
		const float oldZoom = m_zoom;
		const float newZoom = std::clamp( oldZoom * std::pow( 1.25f, steps ), kMinZoom, kMaxZoom );
		if ( newZoom == oldZoom ) {
			return;
		}
		// zoom around the cursor: keep the tile coordinate under the pointer fixed
		const Point position( event.x(), event.y() );
		const Vector2 cursorTile = TileAt( position );
		const float ratio = newZoom / oldZoom;
		m_zoom = newZoom;
		m_scaleX *= ratio;
		m_scaleY *= ratio;
		m_center = Vector2( cursorTile.x() - ( static_cast<float>( position.x() ) - m_width * 0.5f ) / m_scaleX,
		                    cursorTile.y() - ( static_cast<float>( position.y() ) - m_height * 0.5f ) / m_scaleY );
		queueDraw();
	}
};

/// \brief Property of a texture projection with its step.
struct TexdefSpinner
{
	NonModalSpinner spin;
	NonModalEntry stepEntry;
	float& m_step;

	/// \param step saved setting
	TexdefSpinner( double min, double max, double value, int decimals, bool wrap, float& step, std::function<void()> apply, std::function<void()> cancel ) :
		spin( min, max, value, decimals, step, wrap, std::move( apply ), std::move( cancel ) ),
		stepEntry( [this]{ applyStep(); }, [this]{ cancelStep(); } ),
		m_step( step ){
	}
	TexdefSpinner( const TexdefSpinner& ) = delete;
	TexdefSpinner& operator=( const TexdefSpinner& ) = delete;

	void update( float value ){
		spin.setValue( value );
		spin.setSingleStep( m_step );
		cancelStep();
	}
private:
	void cancelStep(){
		char text[32];
		snprintf( text, sizeof( text ), "%g", m_step );
		stepEntry.setText( text );
	}
	void applyStep(){
		m_step = atof( stepEntry.text().c_str() );
		spin.setSingleStep( m_step );
	}
};

class SurfaceInspector final : public ToolWindow
{
	std::unique_ptr<SurfaceTextureView> m_textureView;
	std::unique_ptr<IdleDraw> m_idleDraw;
	NonModalEntry m_textureEntry;

	bool m_surfaceFlags[32]{};
	bool m_contentFlags[32]{};
	bool m_surfaceFlagsShown{}, m_contentFlagsShown{};
	NonModalEntry m_valueEntry;

	bool m_escape{};
	std::vector<std::function<void()>> m_clicked; // of the current build pass

	bool button( ui::Ui& ui, const char* text, const ui::Rect& rect, const char* tooltip = nullptr );
	bool flags( ui::Ui& ui, const char* title, bool& shown, bool ( &values )[32], const char* ( *name )( std::size_t bit ), int detail, ui::Rect& area );
	void build( ui::Ui& ui, const ui::Rect& rect ) override;
	void buildContent( ui::Ui& ui, ui::Rect area );
	int contentHeight( ui::Ui& ui, int width ) const;
	bool usesReturn() const override { // it does nothing, not even as a shortcut
		return true;
	}
	void close() override;
	void shownChanged() override;
public:

// Dialog Data
	NonModalSpinner m_fitHorizontal;
	NonModalSpinner m_fitVertical;

	TexdefSpinner m_hshift;
	TexdefSpinner m_vshift;
	TexdefSpinner m_hscale;
	TexdefSpinner m_vscale;
	TexdefSpinner m_rotate;

	SurfaceInspector() :
		ToolWindow( "!surfaceInspector", "Surface Inspector", { 20, 50, 321, 694 } ),
		m_textureEntry( [this]{ ApplyShader(); }, [this]{ Update(); } ),
		m_valueEntry( [this]{ ApplyFlags(); }, [this]{ Update(); } ),
		m_fitHorizontal( 0, 1 << 9, 1, 3, 1 ),
		m_fitVertical( 0, 1 << 9, 1, 3, 1 ),
		m_hshift( -8192, 8192, 0, 2, false, g_si_globals.shift[0], [this]{ ApplyTexdef_HShift(); }, [this]{ Update(); } ),
		m_vshift( -8192, 8192, 0, 2, false, g_si_globals.shift[1], [this]{ ApplyTexdef_VShift(); }, [this]{ Update(); } ),
		m_hscale( -8192, 8192, .5, 5, false, g_si_globals.scale[0], [this]{ ApplyTexdef_HScale(); }, [this]{ Update(); } ),
		m_vscale( -8192, 8192, .5, 5, false, g_si_globals.scale[1], [this]{ ApplyTexdef_VScale(); }, [this]{ Update(); } ),
		m_rotate( -360, 360, 0, 2, true, g_si_globals.rotate, [this]{ ApplyTexdef_Rotation(); }, [this]{ Update(); } ){
	}

	void construct(){
		m_textureView = std::make_unique<SurfaceTextureView>();
		m_idleDraw = std::make_unique<IdleDraw>( UpdateCaller( *this ) );
	}
	void destroy(){
		m_idleDraw.reset();
		m_textureView.reset();
	}
	void queueDraw(){
		if ( shown() && m_idleDraw ) {
			m_idleDraw->queueDraw();
		}
	}
	void exportData(){
		g_fitHorizontal = m_fitHorizontal.value();
		g_fitVertical = m_fitVertical.value();
	}
	void importData(){
		m_fitHorizontal.setValue( g_fitHorizontal );
		m_fitVertical.setValue( g_fitVertical );
	}

	void Update();
	typedef MemberCaller<SurfaceInspector, void(), &SurfaceInspector::Update> UpdateCaller;
	void ApplyShader();
	void ApplyTexdef_HShift();
	void ApplyTexdef_VShift();
	void ApplyTexdef_HScale();
	void ApplyTexdef_VScale();
	void ApplyTexdef_Rotation();
	void ApplyFlags();
};

si_globals_t g_si_globals;

namespace
{
SurfaceInspector g_SurfaceInspector; // after its settings

inline SurfaceInspector& getSurfaceInspector(){
	return g_SurfaceInspector;
}
}

void SurfaceInspector_queueDraw(){
	getSurfaceInspector().queueDraw();
}

void SurfaceInspector_exportData(){
	getSurfaceInspector().exportData();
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
			if( !Scene_BrushGetShaderTexdef_Selected( GlobalSceneGraph(), name, projection ) )
				if( Scene_PatchGetShaderTexdef_Selected( GlobalSceneGraph(), name, projection ) )
					s_patch_mode = true;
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
	const float hscale = getSurfaceInspector().m_hscale.spin.value();
	const float vscale = getSurfaceInspector().m_vscale.spin.value();

	if ( hscale == 0 || vscale == 0 ) {
		globalErrorStream() << "ERROR: unexpected scale == 0.0f\n";
		return;
	}

	DoSnapTToGrid( hscale, vscale );
}

// DoSurface will always try to show the surface inspector
// or update it because something new has been selected
// Shamus: It does get called when the SI is hidden, but not when you select something new. ;-)
void DoSurface(){
	getSurfaceInspector().Update();
	getSurfaceInspector().importData();
	getSurfaceInspector().show();
}

void SurfaceInspector_toggleShown(){
	if ( getSurfaceInspector().shown() ) {
		getSurfaceInspector().exportData();
		getSurfaceInspector().hide();
	}
	else
	{
		DoSurface();
	}
}

#include "camwindow.h"

/// \brief Projects with the shown shift, scale and rotation.
static void SurfaceInspector_ProjectTextureShown( EProjectTexture type ){
	getSurfaceInspector().exportData();
	texdef_t texdef;
	texdef.shift[0] = getSurfaceInspector().m_hshift.spin.value();
	texdef.shift[1] = getSurfaceInspector().m_vshift.spin.value();
	texdef.scale[0] = getSurfaceInspector().m_hscale.spin.value();
	texdef.scale[1] = getSurfaceInspector().m_vscale.spin.value();
	texdef.rotate = getSurfaceInspector().m_rotate.spin.value();
	SurfaceInspector_ProjectTexture( type, texdef );
}

void SurfaceInspector_InvertTextureHorizontally(){
	UndoableCommand undo( "textureInvertHorizontally" );
	const float shift = -getSurfaceInspector().m_hshift.spin.value();
	const float scale = -getSurfaceInspector().m_hscale.spin.value();
	Select_SetTexdef( &shift, 0, &scale, 0, 0 );
	Scene_PatchFlipTexture_Selected( GlobalSceneGraph(), 0 );
}
void SurfaceInspector_InvertTextureVertically(){
	UndoableCommand undo( "textureInvertVertically" );
	const float shift = -getSurfaceInspector().m_vshift.spin.value();
	const float scale = -getSurfaceInspector().m_vscale.spin.value();
	Select_SetTexdef( 0, &shift, 0, &scale, 0 );
	Scene_PatchFlipTexture_Selected( GlobalSceneGraph(), 1 );
}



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

static int line_height( ui::Ui& ui ){
	return ui.rowHeight() + ui.px( 5 );
}
static ui::Rect cut_line( ui::Ui& ui, ui::Rect& area ){
	ui::Rect line = ui::cutTop( area, line_height( ui ) );
	line.h = ui.rowHeight();
	return line;
}
/// \brief Column \p i of \p count with the same width.
static ui::Rect cell( ui::Ui& ui, const ui::Rect& line, int i, int count ){
	const int space = ui.px( 5 );
	const int x0 = ( line.w + space ) * i / count, x1 = ( line.w + space ) * ( i + 1 ) / count;
	return { line.x + x0, line.y, x1 - x0 - space, line.h };
}

bool SurfaceInspector::button( ui::Ui& ui, const char* text, const ui::Rect& rect, const char* tooltip /*= nullptr*/ ){
	mu_layout_set_next( &ui.mu(), rect, 0 );
	const bool clicked = ui::button( ui, text );
	if ( tooltip != nullptr && mu_mouse_over( &ui.mu(), rect ) ) {
		ui.tooltip( tooltip );
	}
	return clicked;
}

/// \brief Group of check boxes, which can be opened.
/// \param detail bit that can't be changed, or -1
/// \return true if a flag was changed
bool SurfaceInspector::flags( ui::Ui& ui, const char* title, bool& shown, bool ( &values )[32], const char* ( *name )( std::size_t bit ), int detail, ui::Rect& area ){
	mu_layout_set_next( &ui.mu(), cut_line( ui, area ), 0 );
	if ( ui::checkbox( ui, title, shown ) ) {
		ui.requestRedraw();
	}
	if ( !shown ) {
		return false;
	}
	bool changed = false;
	mu_push_id( &ui.mu(), title, int( strlen( title ) ) );
	for ( int row = 0; row != 8; ++row )
	{
		const ui::Rect line = cut_line( ui, area );
		for ( int column = 0; column != 4; ++column )
		{
			const int bit = column * 8 + row;
			const ui::Rect rect = cell( ui, line, column, 4 );
			mu_push_id( &ui.mu(), &bit, sizeof( bit ) ); // games may use a name repeatedly
			mu_layout_set_next( &ui.mu(), rect, 0 );
			bool value = values[bit];
			if ( ui::checkbox( ui, name( bit ), value ) && bit != detail ) {
				values[bit] = value;
				changed = true;
			}
			mu_pop_id( &ui.mu() );
			if ( bit == detail ) {
				ui::Color colour = ui.theme().panel;
				colour.a = 150;
				ui.drawRect( rect, colour ); // looks disabled
			}
		}
	}
	mu_pop_id( &ui.mu() );
	return changed;
}

static bool game_has_tesselation(){
	return g_pGameDescription->mGameType == "doom3";
}
static bool game_has_flags(){
	return !string_empty( g_pGameDescription->getKeyValue( "si_flags" ) );
}

int SurfaceInspector::contentHeight( ui::Ui& ui, int width ) const {
	int lines = 1 + 5 + 1 + 5;
	if ( game_has_tesselation() && patch_tesselation_enabled() ) {
		lines += 1;
	}
	if ( game_has_flags() ) {
		lines += 4 + ( m_surfaceFlagsShown ? 8 : 0 ) + ( m_contentFlagsShown ? 8 : 0 );
	}
	return width + ui.px( 5 ) + lines * line_height( ui );
}

void SurfaceInspector::build( ui::Ui& ui, const ui::Rect& rect ){
	for ( const ui::Event& event : ui.events() )
		m_escape |= event.type == ui::Event::KeyDown && event.key.code == ui::KeyEscape;
	ui.post( [this]{ m_escape = false; } ); // after close()

	ui::beginRegion( ui, "!content", rect );
	const int width = rect.w - ui.style().padding * 2; // of the page without scroll bar
	ui::row( ui, { -1 }, contentHeight( ui, width ) );
	ui::Rect area = ui::next( ui );
	const ui::Rect preview = ui::cutTop( area, width ); // square
	ui::cutTop( area, ui.px( 5 ) );
	buildContent( ui, area );
	// after the fields, so that what was typed is applied before anything else happens
	for ( auto& action : m_clicked )
		ui.post( std::move( action ) );
	m_clicked.clear();
	m_textureView->build( ui, preview );
	ui::endRegion( ui );

	if ( active() && !ui.popupOpen() ) { // keys that are no shortcuts while the inspector is used, unless they have modifiers
		for ( ui::Event& event : ui.events() )
			if ( event.type == ui::Event::KeyDown && ( event.key.mods & ~ui::ModKeypad ) == 0 ) {
				const uint16_t code = event.key.code;
				event.consumed |= code == ui::KeyTab || code == ui::KeyUp || code == ui::KeyDown || code == ui::KeyPageUp || code == ui::KeyPageDown;
			}
	}
}

void SurfaceInspector::buildContent( ui::Ui& ui, ui::Rect area ){
	const auto clicked = [this]( auto action ){
		m_clicked.push_back( action );
	};
	const auto label = [&ui]( const ui::Rect& rect, const char* text ){
		ui.drawText( rect, text, ui.theme().text );
	};
	const int space = ui.px( 5 );
	{
		ui::Rect line = cut_line( ui, area );
		label( ui::cutLeft( line, ui.font().width( "Texture" ) + space * 2 ), "Texture" );
		m_textureEntry.build( ui, "!texture", line, { .suggestions = GlobalTextureEntryCompletion::instance().suggestions() } );
	}
	{
		struct { const char *name, *id, *step; TexdefSpinner& value; void ( *invert )(); } rows[] = {
			{ "Horizontal shift", "!hshift", "!hshiftStep", m_hshift, nullptr },
			{ "Vertical shift", "!vshift", "!vshiftStep", m_vshift, nullptr },
			{ "Horizontal stretch", "!hscale", "!hscaleStep", m_hscale, SurfaceInspector_InvertTextureHorizontally },
			{ "Vertical stretch", "!vscale", "!vscaleStep", m_vscale, SurfaceInspector_InvertTextureVertically },
			{ "Rotate", "!rotate", "!rotateStep", m_rotate, nullptr },
		};
		int labelWidth = 0;
		for ( const auto& row : rows )
			labelWidth = std::max( labelWidth, ui.font().width( row.name ) + space );
		const int stepWidth = ui.font().width( "Step" ) + space;
		ui::Rect steps[std::size( rows )];
		for ( auto& row : rows )
		{
			ui::Rect line = cut_line( ui, area );
			const ui::Rect name = ui::cutLeft( line, labelWidth );
			label( name, row.name );
			const ui::Rect invert = ui::inset( ui::cutLeft( line, ui.rowHeight() ), ui.px( 3 ) );
			ui::cutLeft( line, space );
			steps[&row - rows] = ui::cutRight( line, stepWidth + ui.px( 34 ) );
			ui::cutRight( line, space );
			row.value.spin.build( ui, row.id, line, &name );
			if ( row.invert != nullptr ) {
				mu_push_id( &ui.mu(), row.id, int( strlen( row.id ) ) );
				if ( button( ui, "-", invert ) ) {
					clicked( row.invert );
				}
				mu_pop_id( &ui.mu() );
			}
		}
		// the Tab key goes through the steps after the values
		for ( auto& row : rows )
		{
			ui::Rect line = steps[&row - rows];
			label( ui::cutLeft( line, stepWidth ), "Step" );
			row.value.stepEntry.build( ui, row.step, line );
		}
	}
	{
		ui::Rect line = cut_line( ui, area );
		if ( button( ui, "Match Grid", ui::cutRight( line, ui.font().width( "Match Grid" ) + ui.px( 20 ) ) ) ) {
			clicked( OnBtnMatchGrid );
		}
	}
	const auto heading = [&]( const char* text ){
		ui::Rect line = cut_line( ui, area );
		ui.drawText( line, text, ui.theme().accent );
		ui::cutLeft( line, ui.font().width( text ) + ui.px( 8 ) );
		ui.drawRect( { line.x, line.y + line.h / 2, line.w, 1 }, ui.theme().border );
	};
	{
		heading( "Texturing" );
		{
			const ui::Rect line = cut_line( ui, area );
			if ( button( ui, "Width", cell( ui, line, 2, 4 ), "Fit texture width, scale height\nRightClick: fit width, keep height" ) ) {
				clicked( SurfaceInspector_FaceFitWidth );
			}
			else if ( ui.pressed( ui.id( "Width" ), ui::MouseRight ) ) {
				clicked( SurfaceInspector_FaceFitWidthOnly );
			}
			if ( button( ui, "Height", cell( ui, line, 3, 4 ), "Fit texture height, scale width\nRightClick: fit height, keep width" ) ) {
				clicked( SurfaceInspector_FaceFitHeight );
			}
			else if ( ui.pressed( ui.id( "Height" ), ui::MouseRight ) ) {
				clicked( SurfaceInspector_FaceFitHeightOnly );
			}
		}
		{
			const ui::Rect line = cut_line( ui, area );
			if ( button( ui, "Reset", cell( ui, line, 0, 4 ) ) ) {
				clicked( SurfaceInspector_ResetTexture );
			}
			if ( button( ui, "Fit", cell( ui, line, 1, 4 ) ) ) {
				clicked( SurfaceInspector_FitTexture );
			}
			m_fitHorizontal.build( ui, "!fitHorizontal", cell( ui, line, 2, 4 ) );
			m_fitVertical.build( ui, "!fitVertical", cell( ui, line, 3, 4 ) );
		}
		{
			const ui::Rect line = cut_line( ui, area );
			label( cell( ui, line, 0, 4 ), "Project:" );
			if ( button( ui, "Axial", cell( ui, line, 1, 4 ), "Axial projection (along nearest axis)" ) ) {
				clicked( []{ SurfaceInspector_ProjectTextureShown( eProjectAxial ); } );
			}
			if ( button( ui, "Ortho", cell( ui, line, 2, 4 ), "Project along active ortho view" ) ) {
				clicked( []{ SurfaceInspector_ProjectTextureShown( eProjectOrtho ); } );
			}
			if ( button( ui, "Cam", cell( ui, line, 3, 4 ), "Project along camera view direction" ) ) {
				clicked( []{ SurfaceInspector_ProjectTextureShown( eProjectCam ); } );
			}
		}
		{
			const ui::Rect line = cut_line( ui, area );
			label( cell( ui, line, 0, 4 ), "Patch:" );
			if ( button( ui, "Natural", cell( ui, line, 1, 4 ) ) ) {
				clicked( Patch_NaturalTexture );
			}
			if ( game_has_tesselation() ) {
				const bool enabled = patch_tesselation_enabled(); // may change while it is built
				patch_tesselation_build( ui, cell( ui, line, 1, 2 ), enabled ? cell( ui, cut_line( ui, area ), 1, 2 ) : ui::Rect{} );
			}
		}
	}
	if ( game_has_flags() ) {
		bool changed = flags( ui, "Surface Flags", m_surfaceFlagsShown, m_surfaceFlags, getSurfaceFlagName, -1, area );
		// not allowed to modify detail flag using Surface Inspector
		changed |= flags( ui, "Content Flags", m_contentFlagsShown, m_contentFlags, getContentFlagName, BRUSH_DETAIL_FLAG, area );
		if ( changed ) {
			clicked( [this]{ ApplyFlags(); } );
		}
		heading( "Value" );
		const ui::Rect line = cut_line( ui, area );
		m_valueEntry.build( ui, "!value", cell( ui, line, 0, 2 ) );
		if ( button( ui, "Unset", cell( ui, line, 1, 2 ), "Unset flags" ) ) {
			clicked( OnBtnUnsetFlags );
		}
	}
}

void SurfaceInspector::close(){
	if ( !std::exchange( m_escape, false ) ) { // Escape is only for the fields
		hide();
	}
}

void SurfaceInspector::shownChanged(){
	if ( !shown() ) {
		m_textureView->stop();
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
		m_textureEntry.setText( shader_get_textureName( name ) );
	}
	else
	{
		m_textureEntry.setText( "" );
	}

	if ( m_textureView ) {
		// preview only when an actual surface component is selected (brush face or
		// patch); a whole-brush selection only reports an arbitrary first face, which
		// is usually caulk
		const bool surfaceSelected = !g_SelectedFaceInstances.empty() || s_patch_mode;
		m_textureView->SetShader( ( surfaceSelected && !string_empty( name ) && shader_is_texture( name ) ) ? name : "" );
	}

	texdef_t shiftScaleRotate;
	if( s_patch_mode )
		ShiftScaleRotate_fromPatch( shiftScaleRotate, SurfaceInspector_GetSelectedTexdef() );
	else
		ShiftScaleRotate_fromFace( shiftScaleRotate, SurfaceInspector_GetSelectedTexdef() );

	m_hshift.update( shiftScaleRotate.shift[0] );
	m_vshift.update( shiftScaleRotate.shift[1] );
	m_hscale.update( shiftScaleRotate.scale[0] );
	m_vscale.update( shiftScaleRotate.scale[1] );
	m_rotate.update( shiftScaleRotate.rotate );

	patch_tesselation_update();

	if ( !string_empty( g_pGameDescription->getKeyValue( "si_flags" ) ) ) {
		ContentsFlagsValue flags( SurfaceInspector_GetSelectedFlags() );

		m_valueEntry.setText( std::to_string( flags.m_value ) );

		for ( int i = 0; i != 32; ++i )
		{
			m_surfaceFlags[i] = flags.m_surfaceFlags & ( 1u << i );
			m_contentFlags[i] = flags.m_contentFlags & ( 1u << i );
		}
	}
	shell::globalShell().ui().requestRedraw();
}

/*
   ==============
   Apply

   Reads the fields to get the current texdef (i.e. widgets -> MAP)
   in brush primitive mode, grab the fake shift scale rot and compute a new texture matrix
   ===============
 */
void SurfaceInspector::ApplyShader(){
	const auto name = StringStream<64>( GlobalTexturePrefix_get(), PathCleaned( m_textureEntry.text().c_str() ) );

	// TTimo: detect and refuse invalid texture names (at least the ones with spaces)
	if ( !texdef_name_valid( name ) ) {
		globalErrorStream() << "invalid texture name " << SingleQuoted( name ) << '\n';
		SurfaceInspector_queueDraw();
		return;
	}

	UndoableCommand undo( "textureNameSetSelected" );
	Select_SetShader( name );
}

void SurfaceInspector::ApplyTexdef_HShift(){
	const float value = m_hshift.spin.value();
	const auto command = StringStream<64>( "textureProjectionSetSelected -hShift ", value );
	UndoableCommand undo( command );
	Select_SetTexdef( &value, 0, 0, 0, 0 );
	Patch_SetTexdef( &value, 0, 0, 0, 0 );
}

void SurfaceInspector::ApplyTexdef_VShift(){
	const float value = m_vshift.spin.value();
	const auto command = StringStream<64>( "textureProjectionSetSelected -vShift ", value );
	UndoableCommand undo( command );
	Select_SetTexdef( 0, &value, 0, 0, 0 );
	Patch_SetTexdef( 0, &value, 0, 0, 0 );
}

void SurfaceInspector::ApplyTexdef_HScale(){
	const float value = m_hscale.spin.value();
	const auto command = StringStream<64>( "textureProjectionSetSelected -hScale ", value );
	UndoableCommand undo( command );
	Select_SetTexdef( 0, 0, &value, 0, 0 );
	Patch_SetTexdef( 0, 0, &value, 0, 0 );
}

void SurfaceInspector::ApplyTexdef_VScale(){
	const float value = m_vscale.spin.value();
	const auto command = StringStream<64>( "textureProjectionSetSelected -vScale ", value );
	UndoableCommand undo( command );
	Select_SetTexdef( 0, 0, 0, &value, 0 );
	Patch_SetTexdef( 0, 0, 0, &value, 0 );
}

void SurfaceInspector::ApplyTexdef_Rotation(){
	const float value = m_rotate.spin.value();
	const auto command = StringStream<64>( "textureProjectionSetSelected -rotation ", float_to_integer( value * 100.f ) / 100.f );
	UndoableCommand undo( command );
	Select_SetTexdef( 0, 0, 0, 0, &value );
	Patch_SetTexdef( 0, 0, 0, 0, &value );
}

void SurfaceInspector::ApplyFlags(){
	unsigned int surfaceflags = 0;
	unsigned int contentflags = 0;
	for ( int i = 0; i != 32; ++i )
	{
		surfaceflags |= unsigned( m_surfaceFlags[i] ) << i;
		contentflags |= unsigned( m_contentFlags[i] ) << i;
	}

	int value = atoi( m_valueEntry.text().c_str() );

	UndoableCommand undo( "flagsSetSelected" );
	Select_SetFlags( ContentsFlagsValue( surfaceflags, contentflags, value, true ) );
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
	GlobalCommands_insert( "SurfaceInspector", makeCallbackF( SurfaceInspector_toggleShown ), Accelerator( "S" ) );

//	GlobalCommands_insert( "FaceCopyTexture", makeCallbackF( SelectedFaces_copyTexture ) );
//	GlobalCommands_insert( "FacePasteTexture", makeCallbackF( SelectedFaces_pasteTexture ) );
}


#include "preferencesystem.h"


void SurfaceInspector_Construct(){
	getSurfaceInspector().construct();

	SurfaceInspector_registerCommands();
	TextureTools_registerCommands();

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

	SurfaceInspector_registerPreferencesPage();

	AddGridChangeCallback( FreeCaller<void(), SurfaceInspector_GridChange>() );
}
void SurfaceInspector_Destroy(){
	getSurfaceInspector().destroy();
}

