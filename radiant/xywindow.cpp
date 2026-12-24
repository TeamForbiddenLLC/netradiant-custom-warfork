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
// XY Window
//
// Leonardo Zide (leo@lokigames.com)
//

#include "xywindow.h"

#include "debugging/debugging.h"

#include "ientity.h"
#include "idraw.h"
#include "iundo.h"
#include "iimage.h"
#include "ifilesystem.h"
#include "os/path.h"
#include "image.h"
#include "gtkutil/messagebox.h"

#include "generic/callback.h"
#include "string/string.h"
#include "stream/stringstream.h"

#include "eclasslib.h"
#include "renderer.h"
#include "moduleobserver.h"

#include "gtkutil/widget.h"
#include "gtkutil/filechooser.h"
#include "gtkutil/cursor.h"
#include "gtkmisc.h"
#include "select.h"
#include "brush.h"
#include "patch.h"
#include "surfacedialog.h"
#include "texwindow.h"
#include "gtkdlgs.h"
#include "ishaders.h"
#include "brushmanip.h"
#include "selection.h"
#include "entity.h"
#include "camwindow.h"
#include "filterbar.h"
#include "layerswindow.h"
#include "mainframe.h"
#include "map.h"
#include "preferences.h"
#include "commands.h"
#include "feedback.h"
#include "grid.h"
#include "windowobservers.h"

#include "render.h"

bool g_bCamEntityMenu = false;



struct xywindow_globals_private_t
{
	bool d_showgrid = true;

	// these are in the View > Show menu with Show coordinates
	bool show_names = false;
	bool show_coordinates = true;
	bool show_angles = true;
	bool show_outline = true;
	bool show_axis = true;

	bool show_workzone = false;

	bool show_blocks = false;

	bool m_bChaseMouse = true;
	bool m_bShowSize = true;

	int m_MSAA = 8;

	bool m_bZoomToPointer = true;
};

xywindow_globals_t g_xywindow_globals;
xywindow_globals_private_t g_xywindow_globals_private;

const unsigned int RAD_NONE =    0x00;
const unsigned int RAD_SHIFT =   0x01;
const unsigned int RAD_ALT =     0x02;
const unsigned int RAD_CONTROL = 0x04;
const unsigned int RAD_PRESS   = 0x08;
const unsigned int RAD_LBUTTON = 0x10;
const unsigned int RAD_MBUTTON = 0x20;
const unsigned int RAD_RBUTTON = 0x40;

inline ButtonIdentifier button_for_flags( unsigned int flags ){
	if ( flags & RAD_LBUTTON ) {
		return c_buttonLeft;
	}
	if ( flags & RAD_RBUTTON ) {
		return c_buttonRight;
	}
	if ( flags & RAD_MBUTTON ) {
		return c_buttonMiddle;
	}
	return c_buttonInvalid;
}

inline ModifierFlags modifiers_for_flags( unsigned int flags ){
	ModifierFlags modifiers = c_modifierNone;
	if ( flags & RAD_SHIFT ) {
		modifiers |= c_modifierShift;
	}
	if ( flags & RAD_CONTROL ) {
		modifiers |= c_modifierControl;
	}
	if ( flags & RAD_ALT ) {
		modifiers |= c_modifierAlt;
	}
	return modifiers;
}

inline unsigned int buttons_for_button_and_modifiers( ButtonIdentifier button, ModifierFlags flags ){
	unsigned int buttons = 0;

	switch ( button.get() )
	{
	case ButtonEnumeration::LEFT: buttons |= RAD_LBUTTON; break;
	case ButtonEnumeration::MIDDLE: buttons |= RAD_MBUTTON; break;
	case ButtonEnumeration::RIGHT: buttons |= RAD_RBUTTON; break;
	default: break;
	}

	if ( bitfield_enabled( flags, c_modifierControl ) ) {
		buttons |= RAD_CONTROL;
	}

	if ( bitfield_enabled( flags, c_modifierShift ) ) {
		buttons |= RAD_SHIFT;
	}

	if ( bitfield_enabled( flags, c_modifierAlt ) ) {
		buttons |= RAD_ALT;
	}

	return buttons;
}

inline unsigned int buttons_for_event_button( const MouseEvent& event ){
	unsigned int flags = 0;

	switch ( event.button() )
	{
	case MouseButton::Left: flags |= RAD_LBUTTON; break;
	case MouseButton::Middle: flags |= RAD_MBUTTON; break;
	case MouseButton::Right: flags |= RAD_RBUTTON; break;
	default : break;
	}

	if ( event.modifiers().testFlag( Modifiers::Control ) ) {
		flags |= RAD_CONTROL;
	}

	if ( event.modifiers().testFlag( Modifiers::Shift ) ) {
		flags |= RAD_SHIFT;
	}

	if ( event.modifiers().testFlag( Modifiers::Alt ) ) {
		flags |= RAD_ALT;
	}

	return flags;
}

inline unsigned int buttons_for_state( const MouseEvent& event ){
	unsigned int flags = 0;

	if ( event.pressed( MouseButton::Left ) ) {
		flags |= RAD_LBUTTON;
	}

	if ( event.pressed( MouseButton::Middle ) ) {
		flags |= RAD_MBUTTON;
	}

	if ( event.pressed( MouseButton::Right ) ) {
		flags |= RAD_RBUTTON;
	}

	if ( event.modifiers().testFlag( Modifiers::Control ) ) {
		flags |= RAD_CONTROL;
	}

	if ( event.modifiers().testFlag( Modifiers::Shift ) ) {
		flags |= RAD_SHIFT;
	}

	if ( event.modifiers().testFlag( Modifiers::Alt ) ) {
		flags |= RAD_ALT;
	}

	return flags;
}


void XYWnd::SetScale( float f ){
	const float max_scale = 64.f;
	const float min_scale = std::min( Width(), Height() )
	                        / ( ( 1.1f + ( 1.f - GetMaxGridCoord() / g_MaxWorldCoord ) ) // adaptive min scale factor: from 2.0375 with 4096 grid to 1.1 with 64*1024
	                        * 2.f * GetMaxGridCoord() );
	f = std::min( max_scale, std::max( min_scale, f ) );
	if( !float_equal_epsilon( m_fScale, f, float_mid( m_fScale, f ) * 1e-5f ) ){
		m_fScale = f;
		updateProjection();
		updateModelview();
		XYWnd_Update( *this );
	}
}

void XYWnd::ZoomIn(){
	SetScale( Scale() * 5.0f / 4.0f );
}

// NOTE: the zoom out factor is 4/5, we could think about customizing it
//  we don't go below a zoom factor corresponding to 10% of the max world size
//  (this has to be computed against the window size)
void XYWnd::ZoomOut(){
	SetScale( Scale() * 4.0f / 5.0f );
}

void XYWnd::ZoomInWithMouse( int x, int y ){
	const float old_scale = Scale();
	ZoomIn();
	ZoomCompensateOrigin( x, y, old_scale );
}
void XYWnd::ZoomOutWithMouse( int x, int y ){
	const float old_scale = Scale();
	ZoomOut();
	ZoomCompensateOrigin( x, y, old_scale );
}
void XYWnd::ZoomCompensateOrigin( int x, int y, float old_scale ){
	if ( g_xywindow_globals_private.m_bZoomToPointer && old_scale != Scale() ) {
		const float scale_diff = 1.0 / old_scale - 1.0 / Scale();
		NDIM1NDIM2( m_viewType )
		Vector3 origin = GetOrigin();
		origin[nDim1] += scale_diff * ( x - 0.5 * Width() );
		origin[nDim2] -= scale_diff * ( y - 0.5 * Height() );
		SetOrigin( origin );
	}
}

void XYWnd::FocusOnBounds( const AABB& bounds ){
	SetOrigin( bounds.origin );
	NDIM1NDIM2( m_viewType )
	SetScale( std::min( Width() / ( 3.f * std::max( 128.f, bounds.extents[ nDim1 ] ) ),
	                    Height() / ( 3.f * std::max( 128.f, bounds.extents[ nDim2 ] ) ) ) );
}

VIEWTYPE GlobalXYWnd_getCurrentViewType(){
	ASSERT_NOTNULL( g_pParentWnd );
	ASSERT_NOTNULL( g_pParentWnd->ActiveXY() );
	return g_pParentWnd->ActiveXY()->GetViewType();
}

// =============================================================================
// variables

bool g_bCrossHairs = false;

Menu* XYWnd::m_mnuDrop = 0;


#include "timer.h"
static Timer g_chasemouse_timer;
static XYWnd* g_chasemouse_view;
static shell::CallbackTimer g_chasemouse_caller( []{ g_chasemouse_view->ChaseMouse(); }, 4, true ); // with 0 consumes entire thread by spamming calls

void XYWnd::ChaseMouse(){
	const float multiplier = g_chasemouse_timer.elapsed_msec() / 10.0f;
	g_chasemouse_timer.start();
	Scroll( float_to_integer( multiplier * m_chasemouse_delta_x ), float_to_integer( multiplier * -m_chasemouse_delta_y ) );
	//globalOutputStream() << "chasemouse: multiplier=" << multiplier << " x=" << m_chasemouse_delta_x << " y=" << m_chasemouse_delta_y << '\n';

	XY_MouseMoved( m_chasemouse_current_x, m_chasemouse_current_y, getButtonState() );
}

bool XYWnd::chaseMouseMotion( const int x, const int y ){
	m_chasemouse_delta_x = 0;
	m_chasemouse_delta_y = 0;

	if ( g_xywindow_globals_private.m_bChaseMouse && getButtonState() == RAD_LBUTTON ) {
		const int epsilon = 16;

		if ( x < epsilon ) {
			m_chasemouse_delta_x = std::max( x, 0 ) - epsilon;
		}
		else if ( ( x - m_nWidth ) > -epsilon ) {
			m_chasemouse_delta_x = std::min( ( x - m_nWidth ), 0 ) + epsilon;
		}

		if ( y < epsilon ) {
			m_chasemouse_delta_y = std::max( y, 0 ) - epsilon;
		}
		else if ( ( y - m_nHeight ) > -epsilon ) {
			m_chasemouse_delta_y = std::min( ( y - m_nHeight ), 0 ) + epsilon;
		}

		if ( m_chasemouse_delta_y != 0 || m_chasemouse_delta_x != 0 ) {
			//globalOutputStream() << "chasemouse motion: x=" << x << " y=" << y << "... ";
			m_chasemouse_current_x = x;
			m_chasemouse_current_y = y;
			if ( !g_chasemouse_caller.active() ) {
				//globalOutputStream() << "chasemouse timer start... ";
				g_chasemouse_timer.start();
				g_chasemouse_view = this;
				g_chasemouse_caller.start();
			}
			return true;
		}
		else
		{
			// if( g_chasemouse_caller.active() ) globalOutputStream() << "chasemouse cancel\n";
			g_chasemouse_caller.stop();
		}
	}
	else
	{
		// if( g_chasemouse_caller.active() ) globalOutputStream() << "chasemouse cancel\n";
		g_chasemouse_caller.stop();
	}
	return false;
}

// =============================================================================
// XYWnd class
Shader* XYWnd::m_state_selected = 0;

//outline camera crosshair rectangle
void XYWnd::overlayDraw( gfx::DrawContext& context ){
	if ( g_xywindow_globals_private.show_outline && Active() ) {
		context.ortho( 0, m_nWidth, 0, m_nHeight, 0, 1 );
		context.modelview = g_matrix4_identity;

		// four view mode doesn't colorize
		context.colour = ( g_pParentWnd->CurrentStyle() == MainFrame::eSplit )
			? gfx::Colour( g_xywindow_globals.color_viewname )
			: gfx::Colour::bytes( m_viewType == YZ? &g_colour_x.r
			                    : m_viewType == XZ? &g_colour_y.r
			                    :                   &g_colour_z.r );
		context.begin( gfx::Primitive::LineLoop );
		context.vertex( 0.5, 0.5 );
		context.vertex( m_nWidth - 0.5, 0.5 );
		context.vertex( m_nWidth - 0.5, m_nHeight - 0.5 );
		context.vertex( 0.5, m_nHeight - 0.5 );
		context.end();
	}

	{
		context.projection = m_projection;
		context.modelview = modelview2D();
		DrawCameraIcon( context, Camera_getOrigin( *g_pParentWnd->GetCamWnd() ), Camera_getAngles( *g_pParentWnd->GetCamWnd() ) );
	}

	if ( g_bCrossHairs ) {
		context.projection = m_projection;
		context.modelview = m_modelview;

		NDIM1NDIM2( m_viewType )
		Vector3 v( g_vector3_identity );
		context.colour = gfx::Colour( 0.2f, 0.9f, 0.2f, 0.8f );
		context.begin( gfx::Primitive::Lines );
		for( int i = 0, dim1 = nDim1, dim2 = nDim2; i < 2; ++i, std::swap( dim1, dim2 ) ){
			v[dim1] = m_mousePosition[dim1];
			v[dim2] = 2.0f * -GetMaxGridCoord();
			context.vertex( v );
			v[dim2] = 2.0f * GetMaxGridCoord();
			context.vertex( v );
		}
		context.end();
	}

	m_XORRectangle.render( context, m_XORRect );
}

void xy_update_xor_rectangle( XYWnd& self, rect_t area ){
	self.m_XORRect = area;
	self.queueDraw();
}


class XYViewWidget final : public ViewWidget
{
	XYWnd& m_xywnd;
	DeferredMotion m_deferred_motion;
	static inline int s_count; // several views may be in the same window: each one needs its own name to get only its own input
public:
	XYViewWidget( XYWnd& xywnd ) : ViewWidget( StringStream<16>( "!xy", s_count++ ), false ), m_xywnd( xywnd ),
		m_deferred_motion( [this]( const MouseEvent& event ){
				if ( m_xywnd.chaseMouseMotion( event.x(), event.y() ) ) {
					return;
				}
				m_xywnd.XY_MouseMoved( event.x(), event.y(), buttons_for_state( event ) );
			} )
	{
	}

protected:
	int samples() const override {
		return std::max( 1, g_xywindow_globals_private.m_MSAA );
	}
	void resized( int width, int height ) override {
		m_xywnd.m_nWidth = width;
		m_xywnd.m_nHeight = height;
		m_xywnd.updateProjection();
		m_xywnd.m_window_observer->onSizeChanged( m_xywnd.Width(), m_xywnd.Height() );
	}
	void paint( gfx::DrawContext& context ) override {
		if ( Map_Valid( g_map ) ) {
			m_xywnd.XY_Draw( context );
		}
	}
	bool hasOverlay() const override {
		return Map_Valid( g_map );
	}
	void paintOverlay( gfx::DrawContext& context ) override {
		m_xywnd.overlayDraw( context );
	}

	void mousePress( const MouseEvent& event ) override {
		m_deferred_motion.flush();
		if( !m_xywnd.Active() ){
			g_pParentWnd->SetActiveXY( &m_xywnd );
		}

		m_xywnd.ButtonState_onMouseDown( buttons_for_event_button( event ) );

		m_xywnd.onMouseDown( WindowVector( event.x(), event.y() ), button_for_button( event.button() ), modifiers_for_state( event.modifiers() ) );
	}
	void mouseMove( const MouseEvent& event ) override {
		m_deferred_motion.motion( event );
	}
	void mouseRelease( const MouseEvent& event ) override {
		m_deferred_motion.flush();
		m_xywnd.XY_MouseUp( event.x(), event.y(), buttons_for_event_button( event ) );

		m_xywnd.ButtonState_onMouseUp( buttons_for_event_button( event ) );

		m_xywnd.chaseMouseMotion( event.x(), event.y() ); /* stop chaseMouseMotion this way */
	}
	void wheel( const WheelEvent& event ) override {
		if( !m_xywnd.Active() ){
			g_pParentWnd->SetActiveXY( &m_xywnd );
		}
		if ( event.delta() > 0 ) {
			m_xywnd.ZoomInWithMouse( event.x(), event.y() );
		}
		else if ( event.delta() < 0 ) {
			m_xywnd.ZoomOutWithMouse( event.x(), event.y() );
		}
	}

	void focusIn() override {
		if( !m_xywnd.Active() ){
			g_pParentWnd->SetActiveXY( &m_xywnd );
		}
	}
};

XYWnd::XYWnd() :
	m_widget( std::make_unique<XYViewWidget>( *this ) ),
	m_window_observer( NewWindowObserver() )
{
	m_bActive = false;
	m_buttonstate = 0;

	m_bNewBrushDrag = false;
	m_move_started = false;
	m_zoom_started = false;

	m_nWidth = 0;
	m_nHeight = 0;

	m_vOrigin[0] = 0;
	m_vOrigin[1] = 20;
	m_vOrigin[2] = 46;
	m_fScale = 1;
	m_viewType = XY;

	m_entityCreate = false;

	GlobalWindowObservers_add( m_window_observer );

	m_window_observer->setRectangleDrawCallback( ReferenceCaller<XYWnd, void(rect_t), xy_update_xor_rectangle>( *this ) );
	m_window_observer->setView( m_view );

	Map_addValidCallback( g_map, ReferenceCaller<XYWnd, void(), &XYWnd_Update>( *this ) );

	updateProjection();
	updateModelview();

	AddSceneChangeCallback( ReferenceCaller<XYWnd, void(), &XYWnd_Update>( *this ) );
	AddCameraMovedCallback( MemberCaller<XYWnd, void(), &XYWnd::queueDraw>( *this ) );

	onMouseDown.connectLast( makeSignalHandler3( MouseDownCaller(), *this ) );
}

XYWnd::~XYWnd(){
	if ( g_chasemouse_view == this ) {
		g_chasemouse_caller.stop();
	}
	onDestroyed();

	m_window_observer->release();
}

void XYWnd::captureStates(){
	m_state_selected = GlobalShaderCache().capture( "$XY_OVERLAY" );
}

void XYWnd::releaseStates(){
	GlobalShaderCache().release( "$XY_OVERLAY" );
}

const Vector3& XYWnd::GetOrigin() const {
	return m_vOrigin;
}

void XYWnd::SetOrigin( const Vector3& origin ){
	for( std::size_t i = 0; i < 3; ++i )
		m_vOrigin[i] = std::min( GetMaxGridCoord(), std::max( -GetMaxGridCoord(), origin[i] ) );
	updateModelview();
	XYWnd_Update( *this );
}

void XYWnd::Scroll( int x, int y ){
	NDIM1NDIM2( m_viewType )

	m_vOrigin[nDim1] += x / m_fScale;
	m_vOrigin[nDim2] += y / m_fScale;

	SetOrigin( m_vOrigin );
}

void XYWnd::SetCustomPivotOrigin( int x, int y ) const {
	bool set[3] = { true, true, true };
	set[GetViewType()] = false;
	GlobalSelectionSystem().setCustomTransformOrigin( XY_ToPoint( x, y ), set );
	SceneChangeNotify();
}

unsigned int MoveCamera_buttons(){
	return RAD_CONTROL | RAD_MBUTTON;
}

void XYWnd_PositionCamera( XYWnd* xywnd, int x, int y, CamWnd& camwnd ){
	Vector3 origin = xywnd->XY_ToPoint( x, y, true );
	origin[xywnd->GetViewType()] = Camera_getOrigin( camwnd )[xywnd->GetViewType()];
	Camera_setOrigin( camwnd, origin );
}

unsigned int OrientCamera_buttons(){
	return RAD_MBUTTON;
}

void XYWnd_OrientCamera( XYWnd* xywnd, int x, int y, CamWnd& camwnd ){
	//globalOutputStream() << Camera_getAngles( camwnd ) << "  b4\n";
	const Vector3 point = xywnd->XY_ToPoint( x, y ) - Camera_getOrigin( camwnd );
	const VIEWTYPE viewtype = xywnd->GetViewType();
	NDIM1NDIM2( viewtype )
	const int nAngle = ( viewtype == XY ) ? CAMERA_YAW : CAMERA_PITCH;
	if ( point[nDim2] || point[nDim1] ) {
		Vector3 angles( Camera_getAngles( camwnd ) );
		angles[nAngle] = radians_to_degrees( atan2( point[nDim2], point[nDim1] ) );
		float &p = angles[CAMERA_PITCH], &y = angles[CAMERA_YAW];
		if( y < 0 ) // normalize yaw to 0..360
			y += 360;
		if ( nAngle == CAMERA_PITCH ){
			const bool flipPitch = std::fabs( p ) > 90;
			if( flipPitch )
				p = -p + std::copysign( 180, p );

			if( viewtype == YZ ){
				if( ( y < 180 ) == flipPitch ) // mirror yaw along X
					y = 360 - y;
			}
			else if( ( y < 90 || y > 270 ) == flipPitch ){  // mirror yaw along Y
				y = 180 - y;
			}
		}
		Camera_setAngles( camwnd, angles );
	}
	//globalOutputStream() << Camera_getAngles( camwnd ) << '\n';
}

unsigned int SetCustomPivotOrigin_buttons(){
	return RAD_MBUTTON | RAD_SHIFT;
}

/*
   ==============
   NewBrushDrag
   ==============
 */
unsigned int NewBrushDrag_buttons(){
	return RAD_LBUTTON;
}

void XYWnd::NewBrushDrag_Begin( int x, int y ){
	m_NewBrushDrag = 0;
	m_nNewBrushPress = XY_ToPoint( x, y, true );

	m_bNewBrushDrag = true;
}

void XYWnd::NewBrushDrag_End( int x, int y ){
	if ( m_NewBrushDrag != 0 ) {
		GlobalUndoSystem().finish( "brushDragNew" );
	}
}

void XYWnd::NewBrushDrag( int x, int y, bool square, bool cube ){
	Vector3 mins = m_nNewBrushPress;
	Vector3 maxs = XY_ToPoint( x, y, true );
	const Vector3 maxs_real = XY_ToPoint( x, y );

	const int nDim = GetViewType();
	NDIM1NDIM2( nDim );

	// avoid snapping to zero bounds
	// if brush is already inserted or move is decent nuff
	if( m_NewBrushDrag != nullptr || vector3_length( maxs_real - mins ) > GetSnapGridSize() / sqrt( 2.0 ) )
		for( auto i : { nDim1, nDim2 } )
			if( maxs[i] == mins[i] )
				maxs[i] = mins[i] + std::copysign( GetSnapGridSize(), maxs_real[i] - mins[i] );

	mins[nDim] = float_snapped( Select_getWorkZone().d_work_min[nDim], GetSnapGridSize() );
	maxs[nDim] = float_snapped( Select_getWorkZone().d_work_max[nDim], GetSnapGridSize() );

	if ( maxs[nDim] <= mins[nDim] ) {
		maxs[nDim] = mins[nDim] + GetGridSize();
	}

	if( square || cube ){
		const float squaresize = std::max( std::fabs( maxs[nDim1] - mins[nDim1] ), std::fabs( maxs[nDim2] - mins[nDim2] ) );
		for( auto i : { nDim1, nDim2 } )
			maxs[i] = mins[i] + std::copysign( squaresize, maxs[i] - mins[i] );
		if( cube ){
			maxs[nDim] = mins[nDim] + squaresize;
		}
	}

	for ( int i = 0; i < 3; ++i )
	{
		if ( mins[i] == maxs[i] )
			return; // don't create a degenerate brush
		if ( mins[i] > maxs[i] )
			std::swap( mins[i], maxs[i] );
	}

	if ( m_NewBrushDrag == 0 )
		GlobalUndoSystem().start();

	Scene_BrushResize_Cuboid( m_NewBrushDrag, aabb_for_minmax( mins, maxs ) );
}


static int g_entityCreationOffset = 0;

static void entitycreate_activated( const char* name ){
	if( g_bCamEntityMenu ){
		const Vector3 viewvector = -Camera_getViewVector( *g_pParentWnd->GetCamWnd() );
		const float offset_for_multiple = std::max( GetSnapGridSize(), 8.f ) * g_entityCreationOffset;
		Vector3 point = viewvector * ( 64.f + offset_for_multiple ) + Camera_getOrigin( *g_pParentWnd->GetCamWnd() );
		vector3_snap( point, GetSnapGridSize() );
		Entity_createFromSelection( name, point );
	}
	else{
		g_pParentWnd->ActiveXY()->OnEntityCreate( name );
	}
	++g_entityCreationOffset;
}

static void entityMenu_addItem( Menu* menu, const char* name ){
	Action* action = menu->addAction( "", [name = std::string( name )]{ entitycreate_activated( name.c_str() ); } );
	action->text = name; // not a mnemonic
	/* create entities, don't close menu */
	action->keepOpen = []( uint8_t modifiers ){ return modifiers == ui::ModCtrl; };
	/* convert entities */
	action->triggeredRight = [name = std::string( name )]{ Scene_EntitySetClassname_Selected( name.c_str() ); };
}

class EntityClassMenuInserter : public EntityClassVisitor
{
	typedef std::pair<Menu*, CopiedString> MenuPair;
	typedef std::vector<MenuPair> MenuStack;
	MenuStack m_stack;
	CopiedString m_previous;
public:
	EntityClassMenuInserter( Menu* menu ){
		m_stack.reserve( 2 );
		m_stack.push_back( MenuPair( menu, "" ) );
	}
	~EntityClassMenuInserter(){
		if ( !m_previous.empty() ) {
			addItem( m_previous.c_str(), "" );
		}
	}
	void visit( EntityClass* e ) override {
		ASSERT_MESSAGE( !string_empty( e->name() ), "entity-class has no name" );
		if ( !m_previous.empty() ) {
			addItem( m_previous.c_str(), e->name() );
		}
		m_previous = e->name();
	}
	void pushMenu( const CopiedString& name ){
		Menu *submenu = m_stack.back().first->addMenu( name.c_str() );
		m_stack.push_back( MenuPair( submenu, name ) );
	}
	void popMenu(){
		m_stack.pop_back();
	}
	void addItem( const char* name, const char* next ){
		const char* underscore = strchr( name, '_' );

		if ( underscore != 0 && underscore != name ) {
			bool nextEqual = string_equal_n( name, next, ( underscore + 1 ) - name );
			const char* parent = m_stack.back().second.c_str();

			if ( !string_empty( parent )
			     && string_length( parent ) == std::size_t( underscore - name )
			     && string_equal_n( name, parent, underscore - name ) ) { // this is a child
			}
			else if ( nextEqual ) {
				if ( m_stack.size() == 2 ) {
					popMenu();
				}
				pushMenu( CopiedString( StringRange( name, underscore ) ) );
			}
			else if ( m_stack.size() == 2 ) {
				popMenu();
			}
		}
		else if ( m_stack.size() == 2 ) {
			popMenu();
		}

		entityMenu_addItem( m_stack.back().first, name );
	}
};

static bool contextMenu_hasSelectedBrush(){
	bool found = false;
	Scene_forEachSelectedBrush( [&found]( BrushInstance& ){
		found = true;
	} );
	return found;
}

static bool contextMenu_hasShaderTarget(){
	return Scene_countSelectedBrushes( GlobalSceneGraph() ) != 0 || !g_SelectedFaceInstances.empty();
}

static bool contextMenu_hasSelectedPrefab(){
	bool found = false;
	class Visitor : public SelectionSystem::Visitor
	{
		bool& m_found;
	public:
		explicit Visitor( bool& found ) : m_found( found ){
		}
		void visit( scene::Instance& instance ) const override {
			Entity* entity = Node_getEntity( instance.path().top().get() );
			if ( entity != 0 && string_equal( entity->getClassName(), "misc_prefab" ) ) {
				m_found = true;
			}
		}
	};
	GlobalSelectionSystem().foreachSelected( Visitor( found ) );
	return found;
}

static bool contextMenu_hasSingleSelectedPrefab(){
	int count = 0;
	class Visitor : public SelectionSystem::Visitor
	{
		int& m_count;
	public:
		explicit Visitor( int& count ) : m_count( count ){
		}
		void visit( scene::Instance& instance ) const override {
			Entity* entity = Node_getEntity( instance.path().top().get() );
			if ( entity != 0 && string_equal( entity->getClassName(), "misc_prefab" ) ) {
				++m_count;
			}
		}
	};
	GlobalSelectionSystem().foreachSelected( Visitor( count ) );
	return count == 1;
}

static bool contextMenu_hasSelectedPatchVertex(){
	bool found = false;
	Scene_forEachSelectedPatch( [&]( PatchInstance& patch ){
		if ( patch.selectedVertices() ) {
			found = true;
		}
	} );
	return found;
}

static bool contextMenu_hasSingleSelectedShader(){
	CopiedString found;
	bool has = false;
	bool multiple = false;
	if( !g_SelectedFaceInstances.empty() ){
		g_SelectedFaceInstances.foreach( [&]( FaceInstance& fi ){
			if( multiple )
				return;
			const char* shader = fi.getFace().getShader().getShader();
			if( !has ){
				found = shader;
				has = true;
			}
			else if( !string_equal( found.c_str(), shader ) ){
				multiple = true;
			}
		} );
	}
	Scene_forEachSelectedPatch( [&]( PatchInstance& patch ){
		if( multiple )
			return;
		const char* shader = patch.getPatch().GetShader();
		if( !has ){
			found = shader;
			has = true;
		}
		else if( !string_equal( found.c_str(), shader ) ){
			multiple = true;
		}
	} );
	return has && !multiple;
}

template<typename Functor>
static Action* contextMenu_addAction( Menu* menu, const char* label, const Functor& functor ){
	return menu->addAction( label, functor );
}

static Action* contextMenu_addCommand( Menu* menu, const char* label, const char* commandName ){
	return contextMenu_addAction( menu, label, [commandName](){
		GlobalCommands_find( commandName ).m_callback();
	} );
}

void XYWnd::constructContextMenu(){
	m_mnuDrop = new Menu;

	Action* makeDetail = contextMenu_addCommand( m_mnuDrop, "Make detail", "MakeDetail" );
	Action* makeStructural = contextMenu_addCommand( m_mnuDrop, "Make structural", "MakeStructural" );
	Action* caulkSelection = contextMenu_addAction( m_mnuDrop, "Caulk selection", [](){
		Select_SetShader_Undo( GetCaulkShader() );
	} );
	Action* copyTexture = contextMenu_addAction( m_mnuDrop, "Copy texture", [](){
		SelectedFaces_copyTexture();
	} );
	Action* pasteTexture = contextMenu_addAction( m_mnuDrop, "Paste texture", [](){
		Select_SetShader_Undo( TextureBrowser_GetSelectedShader() );
	} );
	Action* openShader = contextMenu_addAction( m_mnuDrop, "Open shader", [](){
		const char* shader = nullptr;
		if( !g_SelectedFaceInstances.empty() ){
			shader = g_SelectedFaceInstances.last().getFace().getShader().getShader();
		}
		else{
			Patch* patch = nullptr;
			Scene_forEachSelectedPatch( [&patch]( PatchInstance& p ){ if( !patch ) patch = &p.getPatch(); } );
			if( patch )
				shader = patch->GetShader();
		}
		if( shader && *shader ){
			IShader* ishader = QERApp_Shader_ForName( shader );
			if( !ishader->IsDefault() )
				DoShaderView( ishader->getShaderFileName(), ishader->getName(), false );
			ishader->DecRef();
		}
	} );

	Action* patchVertexCommandsSeparator = m_mnuDrop->addSeparator();
	Action* selectPatchRow = contextMenu_addAction( m_mnuDrop, "Select vertex row", [](){
		Scene_forEachSelectedPatch( []( PatchInstance& patch ){
			patch.selectVertexRows();
		} );
	} );
	Action* selectPatchColumn = contextMenu_addAction( m_mnuDrop, "Select vertex column", [](){
		Scene_forEachSelectedPatch( []( PatchInstance& patch ){
			patch.selectVertexColumns();
		} );
	} );

	Action* convertPrefab = contextMenu_addCommand( m_mnuDrop, "Convert Prefab to Primitives", "ConvertPrefabToPrimitives" );
	Action* openPrefabMap = contextMenu_addCommand( m_mnuDrop, "Open Prefab Map", "OpenPrefabMap" );
	Action* brushCommandsSeparator = m_mnuDrop->addSeparator();
	LayersBrowser_createMoveSelectionMenu( m_mnuDrop );
	Action* moveToLayerMenu = m_mnuDrop->actions.back().get();
	m_mnuDrop->aboutToShow = [makeDetail, makeStructural, caulkSelection, copyTexture, pasteTexture, openShader, patchVertexCommandsSeparator, selectPatchRow, selectPatchColumn, convertPrefab, openPrefabMap, brushCommandsSeparator, moveToLayerMenu](){
		const bool hasBrush = contextMenu_hasSelectedBrush();
		const bool hasShaderTarget = contextMenu_hasShaderTarget();
		const bool hasSingleShader = contextMenu_hasSingleSelectedShader();
		const bool hasPatchVertex = contextMenu_hasSelectedPatchVertex();
		const bool hasPrefab = contextMenu_hasSelectedPrefab();
		const bool hasSinglePrefab = contextMenu_hasSingleSelectedPrefab();
		makeDetail->visible = hasBrush;
		makeStructural->visible = hasBrush;
		caulkSelection->visible = hasShaderTarget;
		copyTexture->visible = hasShaderTarget;
		pasteTexture->visible = hasShaderTarget;
		openShader->visible = hasSingleShader;
		patchVertexCommandsSeparator->visible = hasPatchVertex;
		selectPatchRow->visible = hasPatchVertex;
		selectPatchColumn->visible = hasPatchVertex;
		convertPrefab->visible = hasPrefab;
		openPrefabMap->visible = hasSinglePrefab;
		brushCommandsSeparator->visible = hasBrush || hasShaderTarget || hasPatchVertex || hasPrefab;
		moveToLayerMenu->visible = GlobalSelectionSystem().countSelected() != 0;
	};


	Menu* displayMenu = m_mnuDrop->addMenu( "Display" );
	create_check_menu_item_with_mnemonic( displayMenu, "Colorize selection", "ColorizeSelection" );
	create_check_menu_item_with_mnemonic( displayMenu, "Show wireframe", "ShowWireframe" );
	create_check_menu_item_with_mnemonic( displayMenu, "Show light radii", "ShowLightRadiuses" );
	create_check_menu_item_with_mnemonic( displayMenu, "display vertex colors", "DisplayVertexColors" );

	Menu* newEntityMenu = m_mnuDrop->addMenu( "New Entity" );

	EntityClassMenuInserter inserter( newEntityMenu );
	GlobalEntityClassManager().forEach( inserter );
}

void XYWnd::OnContextMenu(){
	if ( m_mnuDrop == 0 ) { // first time, load it up
		constructContextMenu();
	}

	g_entityCreationOffset = 0;
	g_bCamEntityMenu = false;
	Menu_popup( *m_mnuDrop );
}

static FreezePointer g_xywnd_freezePointer;
static int g_dragMove[2]; // pixels that are not scrolled yet

unsigned int Move_buttons(){
	return RAD_RBUTTON;
}

void XYWnd::Move_Begin(){
	if ( m_move_started ) {
		Move_End();
	}
	m_move_started = true;
	g_dragMove[0] = g_dragMove[1] = 0;
	g_xywnd_freezePointer.freeze_pointer( m_widget.get(),
		[this]( int x, int y, const MouseEvent& event ){
			if ( x == 0 && y == 0 ) {
				return;
			}
			EntityCreate_MouseMove( x, y );
			// motion counts in units of the interface, not in pixels
			const float scale = m_widget->scale();
			int units[2];
			for ( int i = 0; i < 2; ++i ) {
				g_dragMove[i] += i == 0 ? x : y;
				units[i] = int( g_dragMove[i] / scale );
				g_dragMove[i] -= float_to_integer( units[i] * scale );
			}
			Scroll( -units[0], units[1] );
		},
		[this](){
			Move_End();
		} );
}

void XYWnd::Move_End(){
	m_move_started = false;
	g_xywnd_freezePointer.unfreeze_pointer( false );
}

unsigned int Zoom_buttons(){
	return RAD_RBUTTON | RAD_ALT;
}

static int g_dragZoom = 0;
static int g_zoom2x = 0;
static int g_zoom2y = 0;

void XYWnd::Zoom_Begin( int x, int y ){
	if ( m_zoom_started ) {
		Zoom_End();
	}
	m_zoom_started = true;
	g_dragZoom = 0;
	g_zoom2x = x;
	g_zoom2y = y;
	g_xywnd_freezePointer.freeze_pointer( m_widget.get(),
		[this]( int x, int y, const MouseEvent& event ){
			if ( y != 0 ) {
				g_dragZoom += y;
				const int threshold = float_to_integer( 16 * m_widget->scale() ); // motion counts in units of the interface
				while ( abs( g_dragZoom ) > threshold )
				{
					if ( g_dragZoom > 0 ) {
						ZoomOutWithMouse( g_zoom2x, g_zoom2y );
						g_dragZoom -= threshold;
					}
					else
					{
						ZoomInWithMouse( g_zoom2x, g_zoom2y );
						g_dragZoom += threshold;
					}
				}
			}
		},
		[this](){
			Zoom_End();
		} );
}

void XYWnd::Zoom_End(){
	m_zoom_started = false;
	g_xywnd_freezePointer.unfreeze_pointer( false );
}

void XYWnd::SetViewType( VIEWTYPE viewType ){
	m_viewType = viewType;
	updateModelview();

}


bool isClipperMode(){
	return GlobalSelectionSystem().ManipulatorMode() == SelectionSystem::eClip;
}

void XYWnd::mouseDown( const WindowVector& position, ButtonIdentifier button, ModifierFlags modifiers ){
	XY_MouseDown( static_cast<int>( position.x() ), static_cast<int>( position.y() ), buttons_for_button_and_modifiers( button, modifiers ) );
}
void XYWnd::XY_MouseDown( int x, int y, unsigned int buttons ){
	if ( buttons == Move_buttons() ) {
		Move_Begin();
		EntityCreate_MouseDown( x, y );
	}
	else if ( buttons == Zoom_buttons() ) {
		Zoom_Begin( x, y );
	}
	else if ( buttons == NewBrushDrag_buttons() && GlobalSelectionSystem().countSelected() == 0 && !isClipperMode() ) {
		NewBrushDrag_Begin( x, y );
	}
	// control mbutton = move camera
	else if ( buttons == MoveCamera_buttons() ) {
		XYWnd_PositionCamera( this, x, y, *g_pParentWnd->GetCamWnd() );
	}
	// mbutton = angle camera
	else if ( buttons == OrientCamera_buttons() ) {
		XYWnd_OrientCamera( this, x, y, *g_pParentWnd->GetCamWnd() );
	}
	else if ( buttons == SetCustomPivotOrigin_buttons() ) {
		SetCustomPivotOrigin( x, y );
	}
	else
	{
		m_window_observer->onMouseDown( WindowVector( x, y ), button_for_flags( buttons ), modifiers_for_flags( buttons ) );
	}
}

void XYWnd::XY_MouseUp( int x, int y, unsigned int buttons ){
	if ( m_move_started ) {
		Move_End();
		EntityCreate_MouseUp( x, y );
	}
	else if ( m_zoom_started ) {
		Zoom_End();
	}
	else if ( m_bNewBrushDrag ) {
		m_bNewBrushDrag = false;
		NewBrushDrag_End( x, y );
		if ( m_NewBrushDrag == 0 ) {
			//L button w/o created brush = tunnel selection
			m_window_observer->onMouseUp( WindowVector( x, y ), button_for_flags( buttons ), modifiers_for_flags( buttons ) );
		}
	}
	else
	{
		m_window_observer->onMouseUp( WindowVector( x, y ), button_for_flags( buttons ), modifiers_for_flags( buttons ) );
	}
}

void XYWnd::XY_MouseMoved( int x, int y, unsigned int buttons ){
	m_mousePosition = XY_ToPoint( x, y, true );

	// rbutton = drag xy origin
	if ( m_move_started ) {
	}
	// zoom in/out
	else if ( m_zoom_started ) {
	}

	// lbutton without selection = drag new brush
	else if ( m_bNewBrushDrag ) {
		NewBrushDrag( x, y, buttons & RAD_SHIFT, buttons & RAD_CONTROL );
	}

	// control mbutton = move camera
	else if ( buttons == MoveCamera_buttons() ) {
		XYWnd_PositionCamera( this, x, y, *g_pParentWnd->GetCamWnd() );
	}

	// mbutton = angle camera
	else if ( buttons == OrientCamera_buttons() ) {
		XYWnd_OrientCamera( this, x, y, *g_pParentWnd->GetCamWnd() );
	}

	else if ( buttons == SetCustomPivotOrigin_buttons() ) {
		SetCustomPivotOrigin( x, y );
	}

	else
	{
		m_window_observer->onMouseMotion( WindowVector( x, y ), modifiers_for_flags( buttons ) );

		{
			const auto status = StringStream<64>( "x: ", FloatFormat( m_mousePosition[0], 6, 1 ),
			                                    "  y: ", FloatFormat( m_mousePosition[1], 6, 1 ),
			                                    "  z: ", FloatFormat( m_mousePosition[2], 6, 1 ) );
			g_pParentWnd->SetStatusText( c_status_position, status );
		}

		if ( g_bCrossHairs && button_for_flags( buttons ) == c_buttonInvalid ) { // don't update with a button pressed, observer calls update itself
			queueDraw();
		}
	}
}

void XYWnd::EntityCreate_MouseDown( int x, int y ){
	m_entityCreate = true;
	m_entityCreate_x = x;
	m_entityCreate_y = y;
}

void XYWnd::EntityCreate_MouseMove( int x, int y ){
	if ( m_entityCreate && ( m_entityCreate_x != x || m_entityCreate_y != y ) ) {
		m_entityCreate = false;
	}
}

void XYWnd::EntityCreate_MouseUp( int x, int y ){
	if ( m_entityCreate ) {
		m_entityCreate = false;
		OnContextMenu();
	}
}

inline float screen_normalised( int pos, unsigned int size ){
	return ( ( 2.0f * pos ) / size ) - 1.0f;
}

inline float normalised_to_world( float normalised, float world_origin, float normalised2world_scale ){
	return world_origin + normalised * normalised2world_scale;
}


Vector3 XYWnd::XY_ToPoint( int x, int y, bool snap /* = false */ ) const {
	Vector3 point( g_vector3_identity );
	const float normalised2world_scale_x = m_nWidth / 2 / m_fScale;
	const float normalised2world_scale_y = m_nHeight / 2 / m_fScale;
	NDIM1NDIM2( m_viewType )
	point[nDim1] = normalised_to_world( screen_normalised( x, m_nWidth ), m_vOrigin[nDim1], normalised2world_scale_x );
	point[nDim2] = normalised_to_world( -screen_normalised( y, m_nHeight ), m_vOrigin[nDim2], normalised2world_scale_y );
	return snap? vector3_snapped( point, GetSnapGridSize() ) : point;
}


void BackgroundImage::render( gfx::DrawContext& context, const VIEWTYPE viewtype ){
	if( viewtype == _viewtype && _tex > 0 ){
		const gfx::State saved = context.state;
		context.state.blend = true;
		context.state.texture = _tex;

		context.begin( gfx::Primitive::Quads );

		context.setColour( gfx::Colour( 1, 1, 1, _alpha ) );
		context.setTexcoord( 0, 1 );
		context.vertex( _xmin, _ymin );

		context.setTexcoord( 1, 1 );
		context.vertex( _xmax, _ymin );

		context.setTexcoord( 1, 0 );
		context.vertex( _xmax, _ymax );

		context.setTexcoord( 0, 0 );
		context.vertex( _xmin, _ymax );

		context.end();
		context.state = saved;
	}
}

#include "qe3.h"
#include "os/file.h"
const char* BackgroundImage::background_image_dialog(){
	auto buffer = StringStream( g_qeglobals.m_userGamePath, "textures/" );

	if ( !file_readable( buffer ) ) {
		// just go to fsmain
		buffer( g_qeglobals.m_userGamePath );
	}

	const char *filename = file_dialog( true, "Background Image", buffer );
	if ( filename != 0 ) {
		// use VFS to get the correct relative path
		const char* relative = path_make_relative( filename, GlobalFileSystem().findRoot( filename ) );
		if ( relative == filename ) {
			globalWarningStream() << "WARNING: could not extract the relative path, using full path instead\n";
		}
		return relative;
	}
	return 0;
}

void BackgroundImage::free_tex(){
	if( _tex > 0 ){
		GlobalDraw().destroyTexture( _tex );
		_tex = 0;
	}
}

#include "texturelib.h"
void LoadTextureRGBA( qtexture_t* q, unsigned char* pPixels, int nWidth, int nHeight, bool clamp );

void BackgroundImage::set( const VIEWTYPE viewtype ){
	const AABB bounds = GlobalSelectionSystem().getBoundsSelected();
	NDIM1NDIM2( viewtype )
	if( !( bounds.extents[nDim1] > 0 && bounds.extents[nDim2] > 0 ) ){
		message_box( "Select some objects to get the bounding box for image.\n",
		                "No selection", EMessageBoxType::Error );
	}
	else{
		free_tex();
		const char *filename = background_image_dialog();
		if( filename ){
			const auto filename_noext = StringStream( PathExtensionless( filename ) );
			Image *image = QERApp_LoadImage( 0, filename_noext );
			if ( !image ) {
				globalErrorStream() << "Could not load texture " << filename_noext << '\n';
			}
			else{
				qtexture_t* qtex = (qtexture_t*)malloc( sizeof( qtexture_t ) ); /* srs hack :E */
				LoadTextureRGBA( qtex, image->getRGBAPixels(), image->getWidth(), image->getHeight(), true );
				if( qtex->texture_number > 0 ){
					globalOutputStream() << "Loaded background texture " << filename << '\n';
					_tex = qtex->texture_number;
					_viewtype = viewtype;

					_xmin = bounds.origin[nDim1] - bounds.extents[nDim1];
					_ymin = bounds.origin[nDim2] - bounds.extents[nDim2];
					_xmax = bounds.origin[nDim1] + bounds.extents[nDim1];
					_ymax = bounds.origin[nDim2] + bounds.extents[nDim2];
				}
				image->release();
				free( qtex );
			}
		}
	}
}

void WXY_SetBackgroundImage(){
	g_pParentWnd->ActiveXY()->setBackgroundImage();
}

/*
   ============================================================================

   DRAWING

   ============================================================================
 */

/*
   ==============
   XY_DrawGrid
   ==============
 */

void XYWnd::XY_DrawAxis( gfx::DrawContext& context ){
	const char g_AxisName[3] = { 'X', 'Y', 'Z' };
	NDIM1NDIM2( m_viewType )
	const float w = ( m_nWidth / 2 / m_fScale );
	const float h = ( m_nHeight / 2 / m_fScale );

	const Colour4b colourX = ( m_viewType == YZ ) ? g_colour_y : g_colour_x;
	const Colour4b colourY = ( m_viewType == XY ) ? g_colour_y : g_colour_z;
#if 0 //gray for nonActive
	if( !Active() ){
		float grayX = vector3_dot( colourX, Vector3( 0.2989, 0.5870, 0.1140 ) );
		float grayY = vector3_dot( colourY, Vector3( 0.2989, 0.5870, 0.1140 ) );
		colourX[0] = colourX[1] = colourX[2] = grayX;
		colourY[0] = colourY[1] = colourY[2] = grayY;
	}
#endif
	// draw two lines with corresponding axis colors to highlight current view
	// horizontal line: nDim1 color
	context.state.lineWidth = 2;
	context.begin( gfx::Primitive::Lines );
	context.setColour( gfx::Colour::bytes( &colourX.r ) );
	context.vertex( m_vOrigin[nDim1] - w + 40 / m_fScale, m_vOrigin[nDim2] + h - 45 / m_fScale );
	context.vertex( m_vOrigin[nDim1] - w + 65 / m_fScale, m_vOrigin[nDim2] + h - 45 / m_fScale );
	context.vertex( 0, 0 );
	context.vertex( 32 / m_fScale, 0 );
	context.setColour( gfx::Colour::bytes( &colourY.r ) );
	context.vertex( m_vOrigin[nDim1] - w + 40 / m_fScale, m_vOrigin[nDim2] + h - 45 / m_fScale );
	context.vertex( m_vOrigin[nDim1] - w + 40 / m_fScale, m_vOrigin[nDim2] + h - 20 / m_fScale );
	context.vertex( 0, 0 );
	context.vertex( 0, 32 / m_fScale );
	context.end();
	context.state.lineWidth = 1;
	// now print axis symbols
	const int fontHeight = GlobalDraw().fontHeight();
	const float fontWidth = fontHeight * .55f;
	const char name1[] = { g_AxisName[nDim1], '\0' };
	const char name2[] = { g_AxisName[nDim2], '\0' };
	context.colour = gfx::Colour::bytes( &colourX.r );
	context.drawText( Vector3( m_vOrigin[nDim1] - w + ( 65 - 3 - fontWidth ) / m_fScale, m_vOrigin[nDim2] + h - ( 45 + 3 + fontHeight ) / m_fScale, 0 ), name1 );
	context.drawText( Vector3( ( 32 - fontWidth / 2 ) / m_fScale, -( 0 + 3 + fontHeight ) / m_fScale, 0 ), name1 );
	context.colour = gfx::Colour::bytes( &colourY.r );
	context.drawText( Vector3( m_vOrigin[nDim1] - w + ( 40 - 4 - fontWidth ) / m_fScale, m_vOrigin[nDim2] + h - ( 20 + 3 + fontHeight ) / m_fScale, 0 ), name2 );
	context.drawText( Vector3( ( 0 - 3 - fontWidth ) / m_fScale, ( 32 - fontHeight / 2 ) / m_fScale, 0 ), name2 );
}

void XYWnd::XY_DrawGrid( gfx::DrawContext& context ) {
	float x, y;
	char text[32];
	float step, minor_step, stepx, stepy;
	step = minor_step = stepx = stepy = GetGridSize();

	int minor_power = Grid_getPower();
	while ( ( minor_step * m_fScale ) <= 4.0f ) { // make sure minor grid spacing is at least 4 pixels on the screen
		++minor_power;
		minor_step *= 2;
	}

	int power = minor_power;
	while ( ( power % 3 ) != 0 || ( step * m_fScale ) <= 32.0f ) { // make sure major grid spacing is at least 32 pixels on the screen
		++power;
		step = pow( 2.0f, power );
	}

	const int mask = ( 1 << ( power - minor_power ) ) - 1;

	const float textStep = 32 * m_widget->scale();
	while ( ( stepx * m_fScale ) <= textStep ) // the numbers must not touch
		stepx *= 2;
	while ( ( stepy * m_fScale ) <= textStep )
		stepy *= 2;

	const float a = ( ( GetSnapGridSize() > 0 ) ? 1.0f : 0.3f );

	const float w = ( m_nWidth / 2 / m_fScale );
	const float h = ( m_nHeight / 2 / m_fScale );

	NDIM1NDIM2( m_viewType )

	const float xb = step * floor( std::max( m_vOrigin[nDim1] - w, g_region_mins[nDim1] ) / step );
	const float xe = step * ceil( std::min( m_vOrigin[nDim1] + w, g_region_maxs[nDim1] ) / step );
	const float yb = step * floor( std::max( m_vOrigin[nDim2] - h, g_region_mins[nDim2] ) / step );
	const float ye = step * ceil( std::min( m_vOrigin[nDim2] + h, g_region_maxs[nDim2] ) / step );

	// djbob
	// draw minor blocks
	if ( g_xywindow_globals_private.d_showgrid /*|| a < 1.0f*/ ) {
		if ( a < 1.0f ) {
			context.state.blend = true;
		}

		if ( g_xywindow_globals.color_gridminor != g_xywindow_globals.color_gridback ) {
			context.colour = gfx::Colour( Vector4( g_xywindow_globals.color_gridminor, a ) );

			context.begin( gfx::Primitive::Lines );
			int i = 0;
			for ( x = xb; x < xe; x += minor_step, ++i ) {
				if ( ( i & mask ) != 0 ) {
					context.vertex( x, yb );
					context.vertex( x, ye );
				}
			}
			i = 0;
			for ( y = yb; y < ye; y += minor_step, ++i ) {
				if ( ( i & mask ) != 0 ) {
					context.vertex( xb, y );
					context.vertex( xe, y );
				}
			}
			context.end();
		}

		// draw major blocks
		if ( g_xywindow_globals.color_gridmajor != g_xywindow_globals.color_gridminor ) {
			context.colour = gfx::Colour( Vector4( g_xywindow_globals.color_gridmajor, a ) );

			context.begin( gfx::Primitive::Lines );
			for ( x = xb; x <= xe; x += step ) {
				context.vertex( x, yb );
				context.vertex( x, ye );
			}
			for ( y = yb; y <= ye; y += step ) {
				context.vertex( xb, y );
				context.vertex( xe, y );
			}
			context.end();
		}

		if ( a < 1.0f ) {
			context.state.blend = false;
		}

		if( g_region_active ){
			const float xb_ = step * floor( std::max( m_vOrigin[nDim1] - w, -GetMaxGridCoord() ) / step );
			const float xe_ = step * ceil( std::min( m_vOrigin[nDim1] + w, GetMaxGridCoord() ) / step );
			const float yb_ = step * floor( std::max( m_vOrigin[nDim2] - h, -GetMaxGridCoord() ) / step );
			const float ye_ = step * ceil( std::min( m_vOrigin[nDim2] + h, GetMaxGridCoord() ) / step );

			context.state.blend = true;
			// draw minor blocks
			if ( g_xywindow_globals.color_gridminor != g_xywindow_globals.color_gridback ) {
				context.colour = gfx::Colour( Vector4( g_xywindow_globals.color_gridminor, .5f ) );

				context.begin( gfx::Primitive::Lines );
				int i = 0;
				for ( x = xb_; x < xe_; x += minor_step, ++i ) {
					if ( ( i & mask ) != 0 ) {
						context.vertex( x, yb_ );
						context.vertex( x, ye_ );
					}
				}
				i = 0;
				for ( y = yb_; y < ye_; y += minor_step, ++i ) {
					if ( ( i & mask ) != 0 ) {
						context.vertex( xb_, y );
						context.vertex( xe_, y );
					}
				}
				context.end();
			}

			// draw major blocks
			if ( g_xywindow_globals.color_gridmajor != g_xywindow_globals.color_gridminor ) {
				context.colour = gfx::Colour( Vector4( g_xywindow_globals.color_gridmajor, .5f ) );

				context.begin( gfx::Primitive::Lines );
				for ( x = xb_; x <= xe_; x += step ) {
					context.vertex( x, yb_ );
					context.vertex( x, ye_ );
				}
				for ( y = yb_; y <= ye_; y += step ) {
					context.vertex( xb_, y );
					context.vertex( xe_, y );
				}
				context.end();
			}
			context.state.blend = false;
		}
	}

	// draw coordinate text if needed
	if ( g_xywindow_globals_private.show_coordinates ) {
		context.colour = gfx::Colour( Vector4( g_xywindow_globals.color_gridtext, 1 ) );
		const float offx = m_vOrigin[nDim2] + h - ( 1 + GlobalDraw().fontHeight() ) / m_fScale;
		const float offy = m_vOrigin[nDim1] - w +  4                                            / m_fScale;
		const float fontDescent = ( GlobalDraw().fontDescent() - 1 ) / m_fScale;
		for ( x = xb - fmod( xb, stepx ); x <= xe; x += stepx ) {
			sprintf( text, "%g", x );
			context.drawText( Vector3( x, offx, 0 ), text );
		}
		for ( y = yb - fmod( yb, stepy ); y <= ye; y += stepy ) {
			const float top = ( m_vOrigin[nDim2] + h - y ) * m_fScale;
			if ( g_xywindow_globals_private.show_axis && m_widget->scale() > 1 && top > 20 && top < 48 + 2 * GlobalDraw().fontHeight() ) {
				continue; // large text would overlap the names of XY_DrawAxis()
			}
			sprintf( text, "%g", y );
			context.drawText( Vector3( offy, y - fontDescent, 0 ), text );
		}
	}

	if ( g_xywindow_globals_private.show_axis ){
		XY_DrawAxis( context );
	}
	else{
		context.colour = gfx::Colour( Active()? g_xywindow_globals.color_viewname : g_xywindow_globals.color_gridtext );
		context.drawText( Vector3( m_vOrigin[nDim1] - w + 35 / m_fScale, m_vOrigin[nDim2] + h - ( GlobalDraw().fontHeight() * 2 ) / m_fScale, 0 ), ViewType_getTitle( m_viewType ) );
	}

	// show current work zone?
	// the work zone is used to place dropped points and brushes
	if ( g_xywindow_globals_private.show_workzone ) {
		context.colour = gfx::Colour( 1, 0, 0, 1 );
		context.begin( gfx::Primitive::Lines );
		context.vertex( xb, Select_getWorkZone().d_work_min[nDim2] );
		context.vertex( xe, Select_getWorkZone().d_work_min[nDim2] );
		context.vertex( xb, Select_getWorkZone().d_work_max[nDim2] );
		context.vertex( xe, Select_getWorkZone().d_work_max[nDim2] );
		context.vertex( Select_getWorkZone().d_work_min[nDim1], yb );
		context.vertex( Select_getWorkZone().d_work_min[nDim1], ye );
		context.vertex( Select_getWorkZone().d_work_max[nDim1], yb );
		context.vertex( Select_getWorkZone().d_work_max[nDim1], ye );
		context.end();
	}
}

/*
   ==============
   XY_DrawBlockGrid
   ==============
 */
void XYWnd::XY_DrawBlockGrid( gfx::DrawContext& context ){
	int bs[3] = { 1024, 1024, 1024 }; // compiler's default

	if ( Map_FindWorldspawn( g_map ) == 0 ) {
		return;
	}
	const char *value = Node_getEntity( *Map_GetWorldspawn( g_map ) )->getKeyValue( "_blocksize" );
	if ( !string_empty( value ) ) {
		const int scanned = sscanf( value, "%i %i %i", bs, bs + 1, bs + 2 );
		if( scanned == 1 || scanned == 2 ) /* handle legacy case */
			bs[1] = bs[2] = bs[0];
	}

	NDIM1NDIM2( m_viewType )

	int bs1 = bs[nDim1];
	int bs2 = bs[nDim2];

	if( bs1 <= 0 && bs2 <= 0 ) // zero disables
		return;

	const float w = ( m_nWidth / 2 / m_fScale );
	const float h = ( m_nHeight / 2 / m_fScale );

	float xb = std::max( m_vOrigin[nDim1] - w, g_region_mins[nDim1] );
	float xe = std::min( m_vOrigin[nDim1] + w, g_region_maxs[nDim1] );
	float yb = std::max( m_vOrigin[nDim2] - h, g_region_mins[nDim2] );
	float ye = std::min( m_vOrigin[nDim2] + h, g_region_maxs[nDim2] );

	if( bs1 > 0 ){
		bs1 = std::clamp( bs1, 256, 65536 );
		xb = bs1 * floor( xb / bs1 );
		xe = bs1 * ceil( xe / bs1 );
	}
	if( bs2 > 0 ){
		bs2 = std::clamp( bs2, 256, 65536 );
		yb = bs2 * floor( yb / bs2 );
		ye = bs2 * ceil( ye / bs2 );
	}

	// draw major blocks

	context.colour = gfx::Colour( g_xywindow_globals.color_gridblock );
	context.state.lineWidth = 2;

	context.begin( gfx::Primitive::Lines );

	if( bs1 > 0 ) {
		for ( float x = xb; x <= xe; x += bs1 )
		{
			context.vertex( x, yb );
			context.vertex( x, ye );
		}
	}

	if ( bs2 > 0 ) {
		for ( float y = yb; y <= ye; y += bs2 )
		{
			context.vertex( xb, y );
			context.vertex( xe, y );
		}
	}

	context.end();
	context.state.lineWidth = 1;

#if 0
	// draw coordinate text if needed
	char text[32];
	if ( m_viewType == XY && m_fScale > .1 ) {
		for ( float x = xb; x < xe; x += bs1 )
			for ( float y = yb; y < ye; y += bs2 )
			{
				sprintf( text, "%i,%i", (int)floor( x / bs1 ), (int)floor( y / bs2 ) );
				context.drawText( Vector3( x + ( bs1 / 2 ), y + ( bs2 / 2 ), 0 ), text );
			}
	}
#endif
	context.colour = gfx::Colour( 0, 0, 0, 0 );
}

void XYWnd::DrawCameraIcon( gfx::DrawContext& context, const Vector3& origin, const Vector3& angles ){
//	globalOutputStream() << "pitch " << angles[CAMERA_PITCH] << "   yaw " << angles[CAMERA_YAW] << '\n';
	const float fov = 48 / m_fScale;
	const float box = 16 / m_fScale;

	NDIM1NDIM2( m_viewType )
	const float x = origin[nDim1];
	const float y = origin[nDim2];
	const double a = ( m_viewType == XY )?
	                 degrees_to_radians( angles[CAMERA_YAW] )
	                 : ( m_viewType == YZ )?
	                 degrees_to_radians( ( angles[CAMERA_YAW] > 180 ) ? ( 180.0f - angles[CAMERA_PITCH] ) : angles[CAMERA_PITCH] )
	                 : degrees_to_radians( ( angles[CAMERA_YAW] < 270 && angles[CAMERA_YAW] > 90 ) ? ( 180.0f - angles[CAMERA_PITCH] ) : angles[CAMERA_PITCH] );

	context.colour = gfx::Colour( g_xywindow_globals.color_camera );
	context.begin( gfx::Primitive::LineStrip );
	context.vertex( x - box, y              , 0 );
	context.vertex( x      , y + ( box / 2 ), 0 );
	context.vertex( x + box, y              , 0 );
	context.vertex( x      , y - ( box / 2 ), 0 );
	context.vertex( x - box, y              , 0 );
	context.vertex( x + box, y              , 0 );
	context.end();

	context.begin( gfx::Primitive::LineStrip );
	context.vertex( x + fov * cos( a + c_pi / 4 ), y + fov * sin( a + c_pi / 4 ), 0 );
	context.vertex( x, y, 0 );
	context.vertex( x + fov * cos( a - c_pi / 4 ), y + fov * sin( a - c_pi / 4 ), 0 );
	context.end();
}


void XYWnd::PaintSizeInfo( gfx::DrawContext& context, const int nDim1, const int nDim2 ){
	const AABB bounds = GlobalSelectionSystem().getBoundsSelected();
	if ( bounds.extents == g_vector3_identity ) {
		return;
	}

	const Vector3 min = bounds.origin - bounds.extents;
	const Vector3 max = bounds.origin + bounds.extents;
	const Vector3 mid = bounds.origin;
	const Vector3 size = bounds.extents * 2;

	const char* dimStrings[] = {"x:", "y:", "z:"};

	context.colour = gfx::Colour( g_xywindow_globals.color_selbrushes * .65f );

	StringOutputStream dimensions( 16 );

	Vector3 v( g_vector3_identity );

	context.begin( gfx::Primitive::LineStrip );
	v[nDim1] = min[nDim1];
	v[nDim2] = min[nDim2] - 6.f / m_fScale;
	context.vertex( v );
	v[nDim2] = min[nDim2] - 10.f / m_fScale;
	context.vertex( v );
	v[nDim1] = max[nDim1];
	context.vertex( v );
	v[nDim2] = min[nDim2] - 6.f / m_fScale;
	context.vertex( v );
	context.end();

	context.begin( gfx::Primitive::LineStrip );
	v[nDim2] = max[nDim2];
	v[nDim1] = max[nDim1] + 6.f / m_fScale;
	context.vertex( v );
	v[nDim1] = max[nDim1] + 10.f / m_fScale;
	context.vertex( v );
	v[nDim2] = min[nDim2];
	context.vertex( v );
	v[nDim1] = max[nDim1] + 6.f / m_fScale;
	context.vertex( v );
	context.end();

	const int fontHeight = GlobalDraw().fontHeight();

	v[nDim1] = mid[nDim1];
	v[nDim2] = min[nDim2] - ( 10 + 2 + fontHeight ) / m_fScale;
	context.drawText( v, dimensions( dimStrings[nDim1], size[nDim1] ) );

	v[nDim1] = max[nDim1] + 16.f / m_fScale;
	v[nDim2] = mid[nDim2] - fontHeight / m_fScale / 2;
	context.drawText( v, dimensions( dimStrings[nDim2], size[nDim2] ) );

	v[nDim1] = min[nDim1] + 4.f / m_fScale;
	v[nDim2] = max[nDim2] + 5.f / m_fScale;
	context.drawText( v, dimensions( '(', dimStrings[nDim1], min[nDim1], "  ", dimStrings[nDim2], max[nDim2], ')' ) );
}

class XYRenderer : public Renderer
{
	struct state_type
	{
		state_type() :
			m_highlight( 0 ),
			m_state( 0 ){
		}
		unsigned int m_highlight;
		Shader* m_state;
	};
public:
	XYRenderer( RenderStateFlags globalstate, Shader* selected ) :
		m_globalstate( globalstate ),
		m_state_selected( selected ){
		ASSERT_NOTNULL( selected );
		m_state_stack.push_back( state_type() );
	}

	void SetState( Shader* state, EStyle style ) override {
		ASSERT_NOTNULL( state );
		if ( style == eWireframeOnly ) {
			m_state_stack.back().m_state = state;
		}
	}
	EStyle getStyle() const override {
		return eWireframeOnly;
	}
	void PushState() override {
		m_state_stack.push_back( m_state_stack.back() );
	}
	void PopState() override {
		ASSERT_MESSAGE( !m_state_stack.empty(), "popping empty stack" );
		m_state_stack.pop_back();
	}
	void Highlight( EHighlightMode mode, bool bEnable = true ) override {
		( bEnable )
		? m_state_stack.back().m_highlight |= mode
		: m_state_stack.back().m_highlight &= ~mode;
	}
	void addRenderable( const OpenGLRenderable& renderable, const Matrix4& localToWorld ) override {
		if ( m_state_stack.back().m_highlight & ePrimitive ) {
			m_state_selected->addRenderable( renderable, localToWorld );
		}
		else
		{
			m_state_stack.back().m_state->addRenderable( renderable, localToWorld );
		}
	}

	void render( gfx::DrawContext& context, const Matrix4& modelview, const Matrix4& projection ){
		GlobalShaderCache().render( context, m_globalstate, modelview, projection );
	}
private:
	std::vector<state_type> m_state_stack;
	RenderStateFlags m_globalstate;
	Shader* m_state_selected;
};

/// \return the transformation of world coordinates of the plane of the view
Matrix4 XYWnd::modelview2D() const {
	NDIM1NDIM2( m_viewType )
	Matrix4 modelview( g_matrix4_identity );
	modelview[0] = modelview[5] = m_fScale;
	modelview[12] = -m_vOrigin[nDim1] * m_fScale;
	modelview[13] = -m_vOrigin[nDim2] * m_fScale;
	return modelview;
}

void XYWnd::updateProjection(){
	m_projection[0] = 1.0f / ( m_nWidth / 2 );
	m_projection[5] = 1.0f / ( m_nHeight / 2 );
	m_projection[10] = 1.0f / ( g_MaxWorldCoord * m_fScale );

	m_projection[12] = 0;
	m_projection[13] = 0;
	m_projection[14] = -1;

	m_projection[1] = m_projection[2] = m_projection[3] =
	m_projection[4] = m_projection[6] = m_projection[7] =
	m_projection[8] = m_projection[9] = m_projection[11] = 0;

	m_projection[15] = 1;

	m_view.Construct( m_projection, m_modelview, m_nWidth, m_nHeight );
}

// note: modelview matrix must have a uniform scale, otherwise strange things happen when rendering the rotation manipulator.
void XYWnd::updateModelview(){
	NDIM1NDIM2( m_viewType )

	// translation
	m_modelview[12] = -m_vOrigin[nDim1] * m_fScale;
	m_modelview[13] = -m_vOrigin[nDim2] * m_fScale;
	m_modelview[14] = g_MaxWorldCoord * m_fScale;

	// axis base
	switch ( m_viewType )
	{
	case XY:
		m_modelview[0]  =  m_fScale;
		m_modelview[1]  =  0;
		m_modelview[2]  =  0;

		m_modelview[4]  =  0;
		m_modelview[5]  =  m_fScale;
		m_modelview[6]  =  0;

		m_modelview[8]  =  0;
		m_modelview[9]  =  0;
		m_modelview[10] = -m_fScale;
		break;
	case XZ:
		m_modelview[0]  =  m_fScale;
		m_modelview[1]  =  0;
		m_modelview[2]  =  0;

		m_modelview[4]  =  0;
		m_modelview[5]  =  0;
		m_modelview[6]  =  m_fScale;

		m_modelview[8]  =  0;
		m_modelview[9]  =  m_fScale;
		m_modelview[10] =  0;
		break;
	case YZ:
		m_modelview[0]  =  0;
		m_modelview[1]  =  0;
		m_modelview[2]  = -m_fScale;

		m_modelview[4]  =  m_fScale;
		m_modelview[5]  =  0;
		m_modelview[6]  =  0;

		m_modelview[8]  =  0;
		m_modelview[9]  =  m_fScale;
		m_modelview[10] =  0;
		break;
	}

	m_modelview[3] = m_modelview[7] = m_modelview[11] = 0;
	m_modelview[15] = 1;

	m_view.Construct( m_projection, m_modelview, m_nWidth, m_nHeight );
}

/*
   ==============
   XY_Draw
   ==============
 */

//#define DBG_SCENEDUMP

void XYWnd::XY_Draw( gfx::DrawContext& context ){
//		globalOutputStream() << "XY_Draw()\n";
	/* workaround poorly visible white lights on bright background */
	GlobalEntityCreator().setLightColorize( vector3_min_component( g_xywindow_globals.color_gridback ) < .9f );
	//
	// clear
	//
	const gfx::Colour clearColour( g_xywindow_globals.color_gridback, 0 );
	context.clear( &clearColour, false );

	extern void Renderer_ResetStats();
	Renderer_ResetStats();

	//
	// set up viewpoint
	//

	context.projection = m_projection;
	context.modelview = modelview2D();
	NDIM1NDIM2( m_viewType )

	m_backgroundImage.render( context, m_viewType );

	XY_DrawGrid( context );

	if ( g_xywindow_globals_private.show_blocks ) {
		XY_DrawBlockGrid( context );
	}

	unsigned int globalstate = RENDER_COLOURARRAY | RENDER_COLOURWRITE;
	if ( !g_xywindow_globals.m_bNoStipple ) {
		globalstate |= RENDER_LINESTIPPLE;
	}

	{
		XYRenderer renderer( globalstate, m_state_selected );

		Scene_Render( renderer, m_view );

		renderer.render( context, m_modelview, m_projection );
	}

	// size info
	if ( g_xywindow_globals_private.m_bShowSize && GlobalSelectionSystem().countSelected() != 0 ) {
		PaintSizeInfo( context, nDim1, nDim2 );
	}


	{
		// reset modelview
		context.modelview = modelview2D();

		Feedback_draw2D( context, m_viewType );
	}

	if( g_camwindow_globals.m_showStats ){
		context.ortho( 0, m_nWidth, 0, m_nHeight, 0, 1 );
		context.modelview = g_matrix4_identity;

		context.colour = gfx::Colour( g_xywindow_globals.color_viewname );

		extern const char* Renderer_GetStats( int frame2frame );
		context.drawText( Vector3( 2, 0, 0 ), Renderer_GetStats( m_render_time.elapsed_msec() ) );
		m_render_time.start();
	}
}

void XYWnd_MouseToPoint( XYWnd* xywnd, int x, int y, Vector3& point ){
	point = xywnd->XY_ToPoint( x, y, true );
	const int nDim = xywnd->GetViewType();
	const float fWorkMid = float_mid( Select_getWorkZone().d_work_min[nDim], Select_getWorkZone().d_work_max[nDim] );
	point[nDim] = float_snapped( fWorkMid, GetGridSize() );
}

void XYWnd::OnEntityCreate( const char* item ){
	Vector3 point;
	XYWnd_MouseToPoint( this, m_entityCreate_x, m_entityCreate_y, point );

	const float offset = std::max( 8.f, GetSnapGridSize() ) * g_entityCreationOffset;
	NDIM1NDIM2( m_viewType )
	point += g_vector3_axes[nDim1] * offset;
	(void)nDim2;

	Entity_createFromSelection( item, point );
}



inline AABB GetCenterBbox(){
	return ( GlobalSelectionSystem().countSelected() != 0 )?
	         GlobalSelectionSystem().getBoundsSelected() :
	         AABB( Camera_getOrigin( *g_pParentWnd->GetCamWnd() ), Vector3( 128.f, 128.f, 128.f ) );
}

void XYWnd_Centralize( XYWnd* xywnd ){
	xywnd->SetOrigin( GetCenterBbox().origin );
}

void XY_Centralize(){
	const Vector3 position( GetCenterBbox().origin );
	g_pParentWnd->forEachXYWnd( [&position]( XYWnd* xywnd ){
		xywnd->SetOrigin( position );
	} );
}

void XY_Focus(){
	const AABB bounds( GetCenterBbox() );
	g_pParentWnd->forEachXYWnd( [&bounds]( XYWnd* xywnd ){
		xywnd->FocusOnBounds( bounds );
	} );
}



void XY_SetViewType( VIEWTYPE viewtype ){
	if ( g_pParentWnd->CurrentStyle() != MainFrame::eSplit ) { // do not want this in a split window
		XYWnd* xywnd = g_pParentWnd->ActiveXY();
		xywnd->SetViewType( viewtype );
		XYWnd_Centralize( xywnd );
	}
	else{
		XY_Centralize(); // do something else that the user may want here
	}
}

void XY_Top(){
	XY_SetViewType( XY );
}

void XY_Front(){
	XY_SetViewType( XZ );
}

void XY_Side(){
	XY_SetViewType( YZ );
}

void XY_NextView(){
	XY_SetViewType( static_cast<VIEWTYPE>( ( g_pParentWnd->ActiveXY()->GetViewType() + 2 ) % 3 ) );
}

void XY_Zoom100(){
	g_pParentWnd->forEachXYWnd( []( XYWnd* xywnd ){
		xywnd->SetScale( 1 );
	} );
}

void XY_ZoomIn(){
	g_pParentWnd->ActiveXY()->ZoomIn();
}

void XY_ZoomOut(){
	g_pParentWnd->ActiveXY()->ZoomOut();
}



ToggleShown g_xy_top_shown( true );

ToggleShown g_yz_side_shown( false );

ToggleShown g_xz_front_shown( false );


class EntityClassMenu : public ModuleObserver
{
	std::size_t m_unrealised;
public:
	EntityClassMenu() : m_unrealised( 1 ){
	}
	void realise() override {
		if ( --m_unrealised == 0 ) {
		}
	}
	void unrealise() override {
		if ( ++m_unrealised == 1 ) {
			delete std::exchange( XYWnd::m_mnuDrop, nullptr );
		}
	}
};

EntityClassMenu g_EntityClassMenu;




void ShowNamesExport( const BoolImportCallback& importer ){
	importer( GlobalEntityCreator().getShowNames() );
}
typedef FreeCaller<void(const BoolImportCallback&), ShowNamesExport> ShowNamesExportCaller;
ShowNamesExportCaller g_show_names_caller;
ToggleItem g_show_names( g_show_names_caller );
void ShowNamesToggle(){
	GlobalEntityCreator().setShowNames( !GlobalEntityCreator().getShowNames() );
	g_show_names.update();
	UpdateAllWindows();
}

void ShowBboxesExport( const BoolImportCallback& importer ){
	importer( GlobalEntityCreator().getShowBboxes() );
}
typedef FreeCaller<void(const BoolImportCallback&), ShowBboxesExport> ShowBboxesExportCaller;
ShowBboxesExportCaller g_show_bboxes_caller;
ToggleItem g_show_bboxes( g_show_bboxes_caller );
void ShowBboxesToggle(){
	GlobalEntityCreator().setShowBboxes( !GlobalEntityCreator().getShowBboxes() );
	g_show_bboxes.update();
	UpdateAllWindows();
}

void ShowConnectionsExport( const BoolImportCallback& importer ){
	importer( GlobalEntityCreator().getShowConnections() );
}
typedef FreeCaller<void(const BoolImportCallback&), ShowConnectionsExport> ShowConnectionsExportCaller;
ShowConnectionsExportCaller g_show_connections_caller;
ToggleItem g_show_connections( g_show_connections_caller );
void ShowConnectionsToggle(){
	GlobalEntityCreator().setShowConnections( !GlobalEntityCreator().getShowConnections() );
	g_show_connections.update();
	UpdateAllWindows();
}

void ShowAnglesExport( const BoolImportCallback& importer ){
	importer( GlobalEntityCreator().getShowAngles() );
}
typedef FreeCaller<void(const BoolImportCallback&), ShowAnglesExport> ShowAnglesExportCaller;
ShowAnglesExportCaller g_show_angles_caller;
ToggleItem g_show_angles( g_show_angles_caller );
void ShowAnglesToggle(){
	GlobalEntityCreator().setShowAngles( !GlobalEntityCreator().getShowAngles() );
	g_show_angles.update();
	UpdateAllWindows();
}

ToggleItem g_show_blocks( BoolExportCaller( g_xywindow_globals_private.show_blocks ) );
void ShowBlocksToggle(){
	g_xywindow_globals_private.show_blocks ^= 1;
	g_show_blocks.update();
	XY_UpdateAllWindows();
}

ToggleItem g_show_coordinates( BoolExportCaller( g_xywindow_globals_private.show_coordinates ) );
void ShowCoordinatesToggle(){
	g_xywindow_globals_private.show_coordinates ^= 1;
	g_show_coordinates.update();
	XY_UpdateAllWindows();
}

ToggleItem g_show_outline( BoolExportCaller( g_xywindow_globals_private.show_outline ) );
void ShowOutlineToggle(){
	g_xywindow_globals_private.show_outline ^= 1;
	g_show_outline.update();
	XY_UpdateAllWindows();
}

ToggleItem g_show_axes( BoolExportCaller( g_xywindow_globals_private.show_axis ) );
void ShowAxesToggle(){
	g_xywindow_globals_private.show_axis ^= 1;
	g_show_axes.update();
	XY_UpdateAllWindows();
}


ToggleItem g_show_workzone( BoolExportCaller( g_xywindow_globals_private.show_workzone ) );
void ShowWorkzoneToggle(){
	g_xywindow_globals_private.show_workzone ^= 1;
	g_show_workzone.update();
	XY_UpdateAllWindows();
}

/*
void ShowAxesToggle(){
	g_xywindow_globals_private.show_axis ^= 1;
	XY_UpdateAllWindows();
}
typedef FreeCaller<void(), ShowAxesToggle> ShowAxesToggleCaller;
void ShowAxesExport( const BoolImportCallback& importer ){
	importer( g_xywindow_globals_private.show_axis );
}
typedef FreeCaller<void(const BoolImportCallback&), ShowAxesExport> ShowAxesExportCaller;

ShowAxesExportCaller g_show_axes_caller;
BoolExportCallback g_show_axes_callback( g_show_axes_caller );
ToggleItem g_show_axes( g_show_axes_callback );
*/

/*
BoolExportCaller g_texdef_movelock_caller( g_brush_texturelock_enabled );
ToggleItem g_texdef_movelock_item( g_texdef_movelock_caller );

void Texdef_ToggleMoveLock(){
	g_brush_texturelock_enabled = !g_brush_texturelock_enabled;
	g_texdef_movelock_item.update();
}
*/

ToggleItem g_show_size_item( BoolExportCaller( g_xywindow_globals_private.m_bShowSize ) );
void ToggleShowSizeInfo(){
	g_xywindow_globals_private.m_bShowSize = !g_xywindow_globals_private.m_bShowSize;
	g_show_size_item.update();
	XY_UpdateAllWindows();
}

ToggleItem g_show_crosshair_item{ BoolExportCaller( g_bCrossHairs ) };
void ToggleShowCrosshair(){
	g_bCrossHairs ^= 1;
	g_show_crosshair_item.update();
	XY_UpdateAllWindows();
}

ToggleItem g_show_grid_item( BoolExportCaller( g_xywindow_globals_private.d_showgrid ) );
void ToggleShowGrid(){
	g_xywindow_globals_private.d_showgrid = !g_xywindow_globals_private.d_showgrid;
	g_show_grid_item.update();
	XY_UpdateAllWindows();
}

void MSAAImport( int value ){
	g_xywindow_globals_private.m_MSAA = value ? 1 << value : value;
}
typedef FreeCaller<void(int), MSAAImport> MSAAImportCaller;

void MSAAExport( const IntImportCallback& importer ){
	if( g_xywindow_globals_private.m_MSAA <= 0 ){
		importer( 0 );
	}
	else{
		int exponent = 1;
		while( !( ( g_xywindow_globals_private.m_MSAA >> exponent ) & 1 ) ){
			++exponent;
		}
		importer( exponent );
	}
}
typedef FreeCaller<void(const IntImportCallback&), MSAAExport> MSAAExportCaller;


inline void Colour4b_importString( Colour4b& self, const char* string ){
	if ( 4 != sscanf( string, "%hhu %hhu %hhu %hhu", &self.r, &self.g, &self.b, &self.a ) ) {
		self = Colour4b( 0, 0, 0, 255 );
	}
}
typedef ReferenceCaller<Colour4b, void(const char*), Colour4b_importString> Colour4bImportStringCaller;
inline void Colour4b_exportString( const Colour4b& self, const StringImportCallback& importer ){
	char buffer[64];
	sprintf( buffer, "%hhu %hhu %hhu %hhu", self.r, self.g, self.b, self.a );
	importer( buffer );
}
typedef ConstReferenceCaller<Colour4b, void(const StringImportCallback&), Colour4b_exportString> Colour4bExportStringCaller;


void XYShow_registerCommands(){
	GlobalToggles_insert( "ShowSize2d", makeCallbackF( ToggleShowSizeInfo ), ToggleItem::AddCallbackCaller( g_show_size_item ), Accelerator( "J" ) );
	GlobalToggles_insert( "ToggleCrosshairs", makeCallbackF( ToggleShowCrosshair ), ToggleItem::AddCallbackCaller( g_show_crosshair_item ), Accelerator( "Shift+X" ) );
	GlobalToggles_insert( "ToggleGrid", makeCallbackF( ToggleShowGrid ), ToggleItem::AddCallbackCaller( g_show_grid_item ), Accelerator( "0" ) );

	GlobalToggles_insert( "ShowAngles", makeCallbackF( ShowAnglesToggle ), ToggleItem::AddCallbackCaller( g_show_angles ) );
	GlobalToggles_insert( "ShowNames", makeCallbackF( ShowNamesToggle ), ToggleItem::AddCallbackCaller( g_show_names ) );
	GlobalToggles_insert( "ShowBboxes", makeCallbackF( ShowBboxesToggle ), ToggleItem::AddCallbackCaller( g_show_bboxes ) );
	GlobalToggles_insert( "ShowConnections", makeCallbackF( ShowConnectionsToggle ), ToggleItem::AddCallbackCaller( g_show_connections ) );
	GlobalToggles_insert( "ShowBlocks", makeCallbackF( ShowBlocksToggle ), ToggleItem::AddCallbackCaller( g_show_blocks ) );
	GlobalToggles_insert( "ShowCoordinates", makeCallbackF( ShowCoordinatesToggle ), ToggleItem::AddCallbackCaller( g_show_coordinates ) );
	GlobalToggles_insert( "ShowWindowOutline", makeCallbackF( ShowOutlineToggle ), ToggleItem::AddCallbackCaller( g_show_outline ) );
	GlobalToggles_insert( "ShowAxes", makeCallbackF( ShowAxesToggle ), ToggleItem::AddCallbackCaller( g_show_axes ) );
	GlobalToggles_insert( "ShowWorkzone2d", makeCallbackF( ShowWorkzoneToggle ), ToggleItem::AddCallbackCaller( g_show_workzone ) );
}

void XYWnd_registerShortcuts(){
	command_connect_accelerator( "ToggleCrosshairs" );
	command_connect_accelerator( "ShowSize2d" );
}



void Orthographic_constructPreferences( PreferencesPage& page ){
	page.appendCheckBox( "", "Solid selection boxes ( no stipple )", g_xywindow_globals.m_bNoStipple );
	//page.appendCheckBox( "", "Display size info", g_xywindow_globals_private.m_bShowSize );
	page.appendCheckBox( "", "Chase mouse during drags", g_xywindow_globals_private.m_bChaseMouse );
	page.appendCheckBox( "", "Zoom to Mouse pointer", g_xywindow_globals_private.m_bZoomToPointer );

	{
		const char* samples[] = { "0", "2", "4", "8", "16", "32" };

		page.appendCombo(
		    "MSAA",
		    StringArrayRange( samples ),
		    IntImportCallback( MSAAImportCaller() ),
		    IntExportCallback( MSAAExportCaller() )
		);
	}
}
void Orthographic_constructPage( PreferenceGroup& group ){
	PreferencesPage page( group.createPage( "Orthographic", "Orthographic View Preferences" ) );
	Orthographic_constructPreferences( page );
}
void Orthographic_registerPreferencesPage(){
	PreferencesDialog_addSettingsPage( makeCallbackF( Orthographic_constructPage ) );
}


#include "preferencesystem.h"
#include "stringio.h"


void XYWindow_Construct(){
	GlobalToggles_insert( "ToggleView", ToggleShown::ToggleCaller( g_xy_top_shown ), ToggleItem::AddCallbackCaller( g_xy_top_shown.m_item ) );
	GlobalToggles_insert( "ToggleSideView", ToggleShown::ToggleCaller( g_yz_side_shown ), ToggleItem::AddCallbackCaller( g_yz_side_shown.m_item ) );
	GlobalToggles_insert( "ToggleFrontView", ToggleShown::ToggleCaller( g_xz_front_shown ), ToggleItem::AddCallbackCaller( g_xz_front_shown.m_item ) );
	GlobalCommands_insert( "NextView", makeCallbackF( XY_NextView ), Accelerator( "Ctrl+Tab" ) );
	GlobalCommands_insert( "ZoomIn", makeCallbackF( XY_ZoomIn ) );
	GlobalCommands_insert( "ZoomOut", makeCallbackF( XY_ZoomOut ), Accelerator( "Insert" ) );
	GlobalCommands_insert( "ViewTop", makeCallbackF( XY_Top ), Accelerator( "Num+7" ) );
	GlobalCommands_insert( "ViewFront", makeCallbackF( XY_Front ), Accelerator( "Num+1" ) );
	GlobalCommands_insert( "ViewSide", makeCallbackF( XY_Side ), Accelerator( "Num+3" ) );
	GlobalCommands_insert( "Zoom100", makeCallbackF( XY_Zoom100 ) );
	GlobalCommands_insert( "CenterXYView", makeCallbackF( XY_Centralize ), Accelerator( "Ctrl+Shift+Tab" ) );
	GlobalCommands_insert( "XYFocusOnSelected", makeCallbackF( XY_Focus ), Accelerator( "`" ) );

	GlobalPreferenceSystem().registerPreference( "XYMSAA", IntImportStringCaller( g_xywindow_globals_private.m_MSAA ), IntExportStringCaller( g_xywindow_globals_private.m_MSAA ) );
	GlobalPreferenceSystem().registerPreference( "2DZoomInToPointer", BoolImportStringCaller( g_xywindow_globals_private.m_bZoomToPointer ), BoolExportStringCaller( g_xywindow_globals_private.m_bZoomToPointer ) );
	GlobalPreferenceSystem().registerPreference( "ChaseMouse", BoolImportStringCaller( g_xywindow_globals_private.m_bChaseMouse ), BoolExportStringCaller( g_xywindow_globals_private.m_bChaseMouse ) );
	GlobalPreferenceSystem().registerPreference( "ShowSize2d", BoolImportStringCaller( g_xywindow_globals_private.m_bShowSize ), BoolExportStringCaller( g_xywindow_globals_private.m_bShowSize ) );
	GlobalPreferenceSystem().registerPreference( "ShowCrosshair", BoolImportStringCaller( g_bCrossHairs ), BoolExportStringCaller( g_bCrossHairs ) );
	GlobalPreferenceSystem().registerPreference( "NoStipple", BoolImportStringCaller( g_xywindow_globals.m_bNoStipple ), BoolExportStringCaller( g_xywindow_globals.m_bNoStipple ) );
	GlobalPreferenceSystem().registerPreference( "SI_ShowCoords", BoolImportStringCaller( g_xywindow_globals_private.show_coordinates ), BoolExportStringCaller( g_xywindow_globals_private.show_coordinates ) );
	GlobalPreferenceSystem().registerPreference( "SI_ShowOutlines", BoolImportStringCaller( g_xywindow_globals_private.show_outline ), BoolExportStringCaller( g_xywindow_globals_private.show_outline ) );
	GlobalPreferenceSystem().registerPreference( "SI_ShowAxis", BoolImportStringCaller( g_xywindow_globals_private.show_axis ), BoolExportStringCaller( g_xywindow_globals_private.show_axis ) );
	GlobalPreferenceSystem().registerPreference( "ShowWorkzone2d", BoolImportStringCaller( g_xywindow_globals_private.show_workzone ), BoolExportStringCaller( g_xywindow_globals_private.show_workzone ) );

	GlobalPreferenceSystem().registerPreference( "ColorAxisX", Colour4bImportStringCaller( g_colour_x ), Colour4bExportStringCaller( g_colour_x ) );
	GlobalPreferenceSystem().registerPreference( "ColorAxisY", Colour4bImportStringCaller( g_colour_y ), Colour4bExportStringCaller( g_colour_y ) );
	GlobalPreferenceSystem().registerPreference( "ColorAxisZ", Colour4bImportStringCaller( g_colour_z ), Colour4bExportStringCaller( g_colour_z ) );
	GlobalPreferenceSystem().registerPreference( "ColorGridBackground", Vector3ImportStringCaller( g_xywindow_globals.color_gridback ), Vector3ExportStringCaller( g_xywindow_globals.color_gridback ) );
	GlobalPreferenceSystem().registerPreference( "ColorGridMinor", Vector3ImportStringCaller( g_xywindow_globals.color_gridminor ), Vector3ExportStringCaller( g_xywindow_globals.color_gridminor ) );
	GlobalPreferenceSystem().registerPreference( "ColorGridMajor", Vector3ImportStringCaller( g_xywindow_globals.color_gridmajor ), Vector3ExportStringCaller( g_xywindow_globals.color_gridmajor ) );
	GlobalPreferenceSystem().registerPreference( "ColorGridBlocks", Vector3ImportStringCaller( g_xywindow_globals.color_gridblock ), Vector3ExportStringCaller( g_xywindow_globals.color_gridblock ) );
	GlobalPreferenceSystem().registerPreference( "ColorGridText", Vector3ImportStringCaller( g_xywindow_globals.color_gridtext ), Vector3ExportStringCaller( g_xywindow_globals.color_gridtext ) );
	GlobalPreferenceSystem().registerPreference( "ColorGridWorldspawn", Vector3ImportStringCaller( g_xywindow_globals.color_brushes ), Vector3ExportStringCaller( g_xywindow_globals.color_brushes ) );
	GlobalPreferenceSystem().registerPreference( "ColorGridActive", Vector3ImportStringCaller( g_xywindow_globals.color_viewname ), Vector3ExportStringCaller( g_xywindow_globals.color_viewname ) );
	GlobalPreferenceSystem().registerPreference( "ColorClipperSplit", Vector3ImportStringCaller( g_xywindow_globals.color_clipper ), Vector3ExportStringCaller( g_xywindow_globals.color_clipper ) );
	GlobalPreferenceSystem().registerPreference( "ColorGridSelection", Vector3ImportStringCaller( g_xywindow_globals.color_selbrushes ), Vector3ExportStringCaller( g_xywindow_globals.color_selbrushes ) );
	GlobalPreferenceSystem().registerPreference( "ColorCameraIcon", Vector3ImportStringCaller( g_xywindow_globals.color_camera ), Vector3ExportStringCaller( g_xywindow_globals.color_camera ) );


	GlobalPreferenceSystem().registerPreference( "XYVIS", makeBoolStringImportCallback( ToggleShownImportBoolCaller( g_xy_top_shown ) ), makeBoolStringExportCallback( ToggleShownExportBoolCaller( g_xy_top_shown ) ) );
	GlobalPreferenceSystem().registerPreference( "XZVIS", makeBoolStringImportCallback( ToggleShownImportBoolCaller( g_xz_front_shown ) ), makeBoolStringExportCallback( ToggleShownExportBoolCaller( g_xz_front_shown ) ) );
	GlobalPreferenceSystem().registerPreference( "YZVIS", makeBoolStringImportCallback( ToggleShownImportBoolCaller( g_yz_side_shown ) ), makeBoolStringExportCallback( ToggleShownExportBoolCaller( g_yz_side_shown ) ) );

	Orthographic_registerPreferencesPage();

	XYWnd::captureStates();
	GlobalEntityClassManager().attach( g_EntityClassMenu );
}

void XYWindow_Destroy(){
	GlobalEntityClassManager().detach( g_EntityClassMenu );
	XYWnd::releaseStates();
}
