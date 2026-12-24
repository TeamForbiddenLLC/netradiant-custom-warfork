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

/// \file
/// \brief Editing of textures on faces and patches: copying, painting, fitting and projecting. Doesn't need the surface inspector.

#include "surfacedialog.h"
#include "patchdialog.h"

#include "debugging/debugging.h"

#include "iscenegraph.h"
#include "itexdef.h"
#include "iundo.h"
#include "iselection.h"

#include <algorithm>
#include <vector>

#include "math/vector.h"
#include "math/matrix.h"
#include "texturelib.h"
#include "stringio.h"
#include "stream/stringstream.h"
#include "shell/shell.h"
#include "map.h"
#include "select.h"
#include "patchmanip.h"
#include "brushmanip.h"
#include "brush_primit.h"
#include "xywindow.h"
#include "camwindow.h"
#include "mainframe.h"
#include "brush.h"
#include "patch.h"
#include "texwindow.h"
#include "commands.h"

/// how often the texture is repeated by the fit commands
float g_fitHorizontal = 1;
float g_fitVertical = 1;

void SurfaceInspector_ProjectTexture( EProjectTexture type, const texdef_t& texdef ){
	if ( g_bp_globals.m_texdefTypeId == TEXDEFTYPEID_QUAKE )
		globalWarningStream() << "function doesn't work for *brushes*, having Axial Projection type\n"; //works for patches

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

static void SurfaceInspector_ProjectTexture( EProjectTexture type ){
	texdef_t texdef;
	texdef.scale[0] = texdef.scale[1] = Texdef_getDefaultTextureScale();
	SurfaceInspector_ProjectTexture( type, texdef );
}

void SurfaceInspector_ProjectTexture_eProjectAxial(){
	SurfaceInspector_ProjectTexture( eProjectAxial );
}
void SurfaceInspector_ProjectTexture_eProjectOrtho(){
	SurfaceInspector_ProjectTexture( eProjectOrtho );
}
void SurfaceInspector_ProjectTexture_eProjectCam(){
	SurfaceInspector_ProjectTexture( eProjectCam );
}

void SurfaceInspector_ResetTexture(){
	UndoableCommand undo( "textureReset/Cap" );
	TextureProjection projection;
	TexDef_Construct_Default( projection );

	Select_SetTexdef( projection, false, true );
	Scene_PatchCapTexture_Selected( GlobalSceneGraph() );
}

void SurfaceInspector_FitTexture(){
	UndoableCommand undo( "textureAutoFit" );
	SurfaceInspector_exportData();
	Select_FitTexture( g_fitHorizontal, g_fitVertical );
}

void SurfaceInspector_FaceFitWidth(){
	UndoableCommand undo( "textureAutoFitWidth" );
	SurfaceInspector_exportData();
	Select_FitTexture( g_fitHorizontal, 0 );
}

void SurfaceInspector_FaceFitHeight(){
	UndoableCommand undo( "textureAutoFitHeight" );
	SurfaceInspector_exportData();
	Select_FitTexture( 0, g_fitVertical );
}

void SurfaceInspector_FaceFitWidthOnly(){
	UndoableCommand undo( "textureAutoFitWidthOnly" );
	SurfaceInspector_exportData();
	Select_FitTexture( g_fitHorizontal, 0, true );
}

void SurfaceInspector_FaceFitHeightOnly(){
	UndoableCommand undo( "textureAutoFitHeightOnly" );
	SurfaceInspector_exportData();
	Select_FitTexture( 0, g_fitVertical, true );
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
		ePatch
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
		shell::globalShell().ui().clipboard.set( shader );
	}
	else{
		Patch* patch = nullptr;
		Scene_forEachSelectedPatch( [&patch]( PatchInstance& p ){ if( !patch ) patch = &p.getPatch(); } );
		if( patch ){
			CopiedString shader;
			Patch_getTexture( *patch, shader, g_faceTextureClipboard );
			TextureBrowser_SetSelectedShader( shader.c_str() );
			shell::globalShell().ui().clipboard.set( shader.c_str() );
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



void TextureTools_registerCommands(){
	GlobalCommands_insert( "TextureReset/Cap", makeCallbackF( SurfaceInspector_ResetTexture ), Accelerator( "Shift+N" ) );
	GlobalCommands_insert( "FitTexture", makeCallbackF( SurfaceInspector_FitTexture ), Accelerator( "Ctrl+F" ) );
	GlobalCommands_insert( "FitTextureWidth", makeCallbackF( SurfaceInspector_FaceFitWidth ) );
	GlobalCommands_insert( "FitTextureHeight", makeCallbackF( SurfaceInspector_FaceFitHeight ) );
	GlobalCommands_insert( "FitTextureWidthOnly", makeCallbackF( SurfaceInspector_FaceFitWidthOnly ) );
	GlobalCommands_insert( "FitTextureHeightOnly", makeCallbackF( SurfaceInspector_FaceFitHeightOnly ) );
	GlobalCommands_insert( "TextureProjectAxial", makeCallbackF( SurfaceInspector_ProjectTexture_eProjectAxial ) );
	GlobalCommands_insert( "TextureProjectOrtho", makeCallbackF( SurfaceInspector_ProjectTexture_eProjectOrtho ) );
	GlobalCommands_insert( "TextureProjectCam", makeCallbackF( SurfaceInspector_ProjectTexture_eProjectCam ) );
}


void Scene_PatchRotateTexture_Selected( scene::Graph& graph, float angle ){
	Scene_forEachVisibleSelectedPatch( [angle]( Patch& patch ){ patch.RotateTexture( angle ); } );
}

inline float Patch_convertScale( float scale ){
	if ( scale > 0 ) {
		return scale;
	}
	if ( scale < 0 ) {
		return -1 / scale;
	}
	return 1;
}

void Scene_PatchScaleTexture_Selected( scene::Graph& graph, float s, float t ){
	Scene_forEachVisibleSelectedPatch( [s = Patch_convertScale( s ), t = Patch_convertScale( t )]( Patch& patch ){ patch.ScaleTexture( s, t ); } );
}

void Scene_PatchTranslateTexture_Selected( scene::Graph& graph, float s, float t ){
	Scene_forEachVisibleSelectedPatch( [s, t]( Patch& patch ){ patch.TranslateTexture( s, t ); } );
}
