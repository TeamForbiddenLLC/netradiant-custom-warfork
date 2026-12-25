/*
   BobToolz plugin for GtkRadiant
   Copyright (C) 2001 Gordon Biggans

   This library is free software; you can redistribute it and/or
   modify it under the terms of the GNU Lesser General Public
   License as published by the Free Software Foundation; either
   version 2.1 of the License, or (at your option) any later version.

   This library is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
   Lesser General Public License for more details.

   You should have received a copy of the GNU Lesser General Public
   License along with this library; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

// BobView.cpp: implementation of the DVisDrawer class.
//
//////////////////////////////////////////////////////////////////////

#include "DVisDrawer.h"

#include "iglrender.h"
#include "math/matrix.h"

#include "DPoint.h"

#include "misc.h"
#include "funchandlers.h"
#include "bsploader.h"

#include "ipluginui.h"
#include <algorithm>
#include <string>
#include "visfind.h"


namespace
{
class VisWindow : public PluginWindow
{
	IToolWindow* m_window{};
	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		if ( g_VisView ) {
			g_VisView->ui_build( ui, rect );
		}
	}
	void close( IToolWindow& window ) override {
		g_VisView.reset();
		SceneChangeNotify(); // not in the destructor, which also runs after the views were destroyed
	}
public:
	void show(){
		if ( m_window == nullptr ) {
			m_window = &GlobalPluginUi().createWindow( *this, "!bspLeafs", "BSP leafs", { 300, 80, 450, 420 } );
		}
		m_window->show();
	}
	void hide(){
		if ( m_window != nullptr ) {
			m_window->hide();
		}
	}
	bool active() const {
		return m_window->active();
	}
} g_visWindow;
}

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

DVisDrawer::DVisDrawer(){
	m_list = nullptr;
	m_colorPerSurf = false;
	m_current = -1;
	m_scrollToCurrent = false;
	m_sortColumn = 2; // sort by nsurfs
	m_sortDescending = true;

	constructShaders();
	GlobalShaderCache().attachRenderable( *this );
}

DVisDrawer::~DVisDrawer(){
	GlobalShaderCache().detachRenderable( *this );
	destroyShaders();

	delete m_list;
	g_visWindow.hide();
	FreeBSPData();
}

//////////////////////////////////////////////////////////////////////
// Implementation
//////////////////////////////////////////////////////////////////////
const char* g_state_solid = "$bobtoolz/visdrawer/solid";
const char* g_state_wireframe = "$bobtoolz/visdrawer/wireframe";

void DVisDrawer::constructShaders(){
	OpenGLState state;
	GlobalOpenGLStateLibrary().getDefaultState( state );
	state.m_sort = OpenGLState::eSortOverlayFirst;
	state.m_state = RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_COLOURCHANGE;
	state.m_linewidth = 1;

	GlobalOpenGLStateLibrary().insert( g_state_wireframe, state );

	GlobalOpenGLStateLibrary().getDefaultState( state );
	state.m_depthfunc = gfx::Compare::LessEqual;
	state.m_state = RENDER_FILL | RENDER_BLEND | RENDER_COLOURWRITE | RENDER_COLOURCHANGE | RENDER_DEPTHTEST;

	GlobalOpenGLStateLibrary().insert( g_state_solid, state );

	m_shader_solid = GlobalShaderCache().capture( g_state_solid );
	m_shader_wireframe = GlobalShaderCache().capture( g_state_wireframe );
}

void DVisDrawer::destroyShaders(){
	GlobalShaderCache().release( g_state_solid );
	GlobalShaderCache().release( g_state_wireframe );
	GlobalOpenGLStateLibrary().erase( g_state_solid );
	GlobalOpenGLStateLibrary().erase( g_state_wireframe );
}

void DVisDrawer::render( gfx::DrawContext& context, RenderStateFlags state ) const {
	context.state.offsetFill = true;
	gfx::Arrays arrays;
	for( const DMetaSurf& surf : *m_list ){
		context.colour = gfx::Colour( surf.colour[0], surf.colour[1], surf.colour[2], 0.5f );
		arrays.position = { surf.verts, sizeof( vec3_t ), gfx::Attribute::Float3 };
		context.drawIndexed( gfx::Primitive::Triangles, arrays, surf.indices, surf.indicesN );
	}
	for( const DWinding& w : m_windings ){
		context.colour = gfx::Colour( 1, 1, 1, 0.5f );
		arrays.position = { w.p, sizeof( *w.p ), gfx::Attribute::Float3 };
		context.draw( gfx::Primitive::Polygon, arrays, 0, w.numpoints );
	}
	context.state.offsetFill = false;
	context.colour = gfx::Colour( 1, 1, 1, 1 );
}

void DVisDrawer::renderWireframe( Renderer& renderer, const VolumeTest& volume ) const {
	if ( !m_list ) {
		return;
	}

	renderer.SetState( m_shader_wireframe, Renderer::eWireframeOnly );

	renderer.addRenderable( *this, g_matrix4_identity );
}

void DVisDrawer::renderSolid( Renderer& renderer, const VolumeTest& volume ) const {
	if ( !m_list ) {
		return;
	}

	renderer.SetState( m_shader_solid, Renderer::eWireframeOnly );
	renderer.SetState( m_shader_solid, Renderer::eFullMaterials );

	renderer.addRenderable( *this, g_matrix4_identity );
}

void DVisDrawer::SetList( DMetaSurfaces* pointList ){
	delete std::exchange( m_list, pointList );
	SceneChangeNotify();
}

void DVisDrawer::ClearPoints(){
	SetList( nullptr );
	m_windings.clear();
	m_current = -1; // so that ui_setCurrent() has an effect for the same row later
}


void DVisDrawer::ui_setCurrent( int row ){
	if( row != m_current ){
		m_current = row;
		const int leafnum = m_leafs[row].columns[0];
		SetList( BuildTrace( leafnum, m_colorPerSurf ) );
		m_windings = BuildLeafWindings( leafnum );
	}
}

void DVisDrawer::ui_sort(){
	const int leafnum = m_current >= 0 ? m_leafs[m_current].columns[0] : -1;
	std::ranges::stable_sort( m_leafs, [this]( const Leaf& one, const Leaf& other ){
		const int a = one.columns[m_sortColumn], b = other.columns[m_sortColumn];
		return m_sortDescending ? a > b : a < b;
	} );
	if( leafnum >= 0 ){
		m_current = std::ranges::find( m_leafs, leafnum, []( const Leaf& leaf ){ return leaf.columns[0]; } ) - m_leafs.begin();
	}
}

void DVisDrawer::ui_build( ui::Ui& ui, const ui::Rect& rect ){
	mu_Context& mu = ui.mu();
	ui::Rect area = ui::inset( rect, ui.px( 4 ) );
	ui::Rect bottom = ui::cutBottom( area, 2 * ( ui.rowHeight() + ui.px( 4 ) ) );

	static ui::Column columns[]{ { "", 40 }, { "leaf #", 80 }, { "leafs visible", 95 }, { "surfs visible", 95 }, { "shaders visible", 110 } }; // the first one has numbers of rows
	constexpr const char* table = "!leafs";
	mu_push_id( &mu, table, int( strlen( table ) ) );
	if( std::exchange( m_scrollToCurrent, false ) && m_current >= 0 ){
		ui::listScrollTo( ui, "!list", m_current );
	}
	// arrows work in the table without a click into it
	if( g_visWindow.active() ){
		if( mu.focus == 0 && !ui.modal() && !ui.popupOpen() ){
			mu_push_id( &mu, "!list", 5 );
			mu_set_focus( &mu, ui.id( "!rows" ) );
			mu_pop_id( &mu );
		}
		ui.claimKeyboard(); // no shortcuts
	}
	mu_pop_id( &mu );

	int current = m_current, title = -1;
	const ui::ListEvent event = ui::table( ui, table, area, columns, int( m_leafs.size() ), current, [this]( int row, int column ){
		return std::to_string( column == 0 ? row + 1 : m_leafs[row].columns[column - 1] );
	}, &title );
	if( event.changed ){
		ui.post( [leafnum = m_leafs[current].columns[0]]{
			if( g_VisView ){
				g_VisView->ui_leaf_show( leafnum );
			}
		} );
	}
	if( title > 0 ){
		m_sortDescending = title - 1 == m_sortColumn && !m_sortDescending;
		m_sortColumn = title - 1;
		ui_sort();
		ui.requestRedraw();
	}
	{
		mu_push_id( &mu, table, int( strlen( table ) ) );
		int x = area.x - mu_get_container( &mu, "!list" )->scroll.x;
		mu_pop_id( &mu );
		for( int i = 0; i <= m_sortColumn + 1; ++i )
			x += ui.px( columns[i].width );
		const ui::Rect header{ area.x, area.y, area.w, ui.rowHeight() };
		mu_push_clip_rect( &mu, header );
		ui.drawIcon( { x - ui.px( 18 ), header.y, ui.px( 14 ), header.h }, m_sortDescending ? ":down" : ":up", ui.px( 12 ), ui.theme().accent );
		mu_pop_clip_rect( &mu );
	}

	ui::cutTop( bottom, ui.px( 4 ) );
	mu_layout_set_next( &mu, ui::cutTop( bottom, ui.rowHeight() ), 0 );
	bool colorPerSurf = m_colorPerSurf;
	if( ui::checkbox( ui, colorPerSurf ? "Color per surface" : "Color per leaf", colorPerSurf ) ){
		m_colorPerSurf = colorPerSurf;
		ui.post( []{
			if( g_VisView ){
				g_VisView->ui_colorChanged();
			}
		} );
	}
	ui::cutTop( bottom, ui.px( 4 ) );
	mu_layout_set_next( &mu, bottom, 0 );
	if( ui::button( ui, "From Cam or Selection" ) ){
		ui.post( DoVisAnalyse );
	}
}

void DVisDrawer::ui_colorChanged(){
	const int row = m_current;
	ClearPoints();
	if( row >= 0 ){
		ui_setCurrent( row );
	}
}

void DVisDrawer::ui_leaf_add( int leafnum, int nleafs, int nsurfs, int nshaders ){
	m_leafs.push_back( { { leafnum, nleafs, nsurfs, nshaders } } );
}

void DVisDrawer::ui_show(){
	ui_sort(); // once after construction for performance
	g_visWindow.show();
}

void DVisDrawer::ui_leaf_show( int leafnum ){
	for( int i = 0; i < int( m_leafs.size() ); ++i )
		if( m_leafs[i].columns[0] == leafnum ){
			m_scrollToCurrent = true;
			return ui_setCurrent( i );
		}
}
