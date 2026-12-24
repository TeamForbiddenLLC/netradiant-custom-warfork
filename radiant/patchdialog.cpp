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
// Leonardo Zide (leo@lokigames.com)
//

#include "patchdialog.h"

#include "itexdef.h"

#include "debugging/debugging.h"

#include "nonmodal.h"
#include "shell/shell.h"
#include "mainframe.h"
#include "patchmanip.h"
#include "patch.h"


class PatchFixedSubdivisions
{
public:
	PatchFixedSubdivisions() : m_enabled( false ), m_x( 0 ), m_y( 0 ){
	}
	PatchFixedSubdivisions( bool enabled, std::size_t x, std::size_t y ) : m_enabled( enabled ), m_x( x ), m_y( y ){
	}
	bool m_enabled;
	std::size_t m_x;
	std::size_t m_y;
};

void Patch_getFixedSubdivisions( const Patch& patch, PatchFixedSubdivisions& subdivisions ){
	subdivisions.m_enabled = patch.m_patchDef3;
	subdivisions.m_x = patch.m_subdivisions_x;
	subdivisions.m_y = patch.m_subdivisions_y;
}

const std::size_t MAX_PATCH_SUBDIVISIONS = 32;

void Patch_setFixedSubdivisions( Patch& patch, const PatchFixedSubdivisions& subdivisions ){
	patch.undoSave();

	patch.m_patchDef3 = subdivisions.m_enabled;
	patch.m_subdivisions_x = subdivisions.m_x;
	patch.m_subdivisions_y = subdivisions.m_y;

	if ( patch.m_subdivisions_x == 0 ) {
		patch.m_subdivisions_x = 4;
	}
	else if ( patch.m_subdivisions_x > MAX_PATCH_SUBDIVISIONS ) {
		patch.m_subdivisions_x = MAX_PATCH_SUBDIVISIONS;
	}
	if ( patch.m_subdivisions_y == 0 ) {
		patch.m_subdivisions_y = 4;
	}
	else if ( patch.m_subdivisions_y > MAX_PATCH_SUBDIVISIONS ) {
		patch.m_subdivisions_y = MAX_PATCH_SUBDIVISIONS;
	}

	SceneChangeNotify();
	Patch_textureChanged();
	patch.controlPointsChanged();
}

class PatchGetFixedSubdivisions
{
	PatchFixedSubdivisions& m_subdivisions;
public:
	PatchGetFixedSubdivisions( PatchFixedSubdivisions& subdivisions ) : m_subdivisions( subdivisions ){
	}
	void operator()( Patch& patch ){
		Patch_getFixedSubdivisions( patch, m_subdivisions );
		SceneChangeNotify();
	}
};

void Scene_PatchGetFixedSubdivisions( PatchFixedSubdivisions& subdivisions ){
#if 1
	if ( GlobalSelectionSystem().countSelected() != 0 ) {
		Patch* patch = Node_getPatch( GlobalSelectionSystem().ultimateSelected().path().top() );
		if ( patch != 0 ) {
			Patch_getFixedSubdivisions( *patch, subdivisions );
		}
	}
#else
	Scene_forEachVisibleSelectedPatch( PatchGetFixedSubdivisions( subdivisions ) );
#endif
}

void Scene_PatchSetFixedSubdivisions( const PatchFixedSubdivisions& subdivisions ){
	UndoableCommand command( "patchSetFixedSubdivisions" );
	Scene_forEachVisibleSelectedPatch( [subdivisions]( Patch& patch ){ Patch_setFixedSubdivisions( patch, subdivisions ); } );
}

class Subdivisions
{
public:
	bool m_enabled{};
	NonModalSpinner m_horizontal{ 1, double( MAX_PATCH_SUBDIVISIONS ), 4, 0, 1, false, [this]{ apply(); }, [this]{ cancel(); } };
	NonModalSpinner m_vertical{ 1, double( MAX_PATCH_SUBDIVISIONS ), 4, 0, 1, false, [this]{ apply(); }, [this]{ cancel(); } };

	void update(){
		PatchFixedSubdivisions subdivisions;
		Scene_PatchGetFixedSubdivisions( subdivisions );

		m_enabled = subdivisions.m_enabled;

		m_horizontal.setValue( subdivisions.m_x );
		m_vertical.setValue( subdivisions.m_y );
	}
	void cancel(){
		update();
	}
	void apply(){
		Scene_PatchSetFixedSubdivisions(
		    PatchFixedSubdivisions(
		        m_enabled,
		        static_cast<std::size_t>( m_horizontal.value() ),
		        static_cast<std::size_t>( m_vertical.value() )
		    )
		);
	}
};

static Subdivisions g_subdivisions;

bool patch_tesselation_enabled(){
	return g_subdivisions.m_enabled;
}

void patch_tesselation_build( ui::Ui& ui, const ui::Rect& title, ui::Rect rect ){
	mu_layout_set_next( &ui.mu(), title, 0 );
	if ( ui::checkbox( ui, "Fixed Tesselation", g_subdivisions.m_enabled ) ) {
		ui.post( []{ g_subdivisions.apply(); } );
	}
	if ( !g_subdivisions.m_enabled || rect.w <= 0 ) {
		return;
	}
	const int space = ui.px( 5 );
	const int half = ( rect.w - space ) / 2;
	struct { const char *name, *id; NonModalSpinner& spin; } fields[] = { { "H", "!subdivisionsH", g_subdivisions.m_horizontal }, { "V", "!subdivisionsV", g_subdivisions.m_vertical } };
	for ( auto& field : fields )
	{
		ui::Rect part = ui::cutLeft( rect, half );
		ui::cutLeft( rect, space );
		const ui::Rect name = ui::cutLeft( part, ui.font().width( field.name ) + space );
		ui.drawText( name, field.name, ui.theme().text );
		field.spin.build( ui, field.id, part, &name );
	}
}

void patch_tesselation_update(){
	g_subdivisions.update();
}
