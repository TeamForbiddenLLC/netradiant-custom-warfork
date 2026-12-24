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

#include "rect_t.h"
#include "gfx/draw.h"

class XORRectangle {
	void draw( gfx::DrawContext& context, const rect_t& rect, gfx::Primitive mode ) const {
		context.begin( mode );
		context.vertex( rect.min[0], rect.max[1] );
		context.vertex( rect.max[0], rect.max[1] );
		context.vertex( rect.max[0], rect.min[1] );
		context.vertex( rect.min[0], rect.min[1] );
		context.end();
	}
public:
	void render( gfx::DrawContext& context, rect_t rect ) {
		if( rect.max[0] != rect.min[0] && rect.max[1] != rect.min[1] ) {
			// set up viewpoint
			context.ortho( -1, 1, -1, 1, -100, 100 );
			context.modelview = g_matrix4_identity;

			context.state = gfx::State();
			context.state.blend = true;
			/* additive to handle dark background */
			context.state.blendSrc = gfx::Blend::One;
			context.state.blendDst = gfx::Blend::One;
			const float r = 10.f;
			switch ( rect.modifier )
			{
			case rect_t::eSelect:   context.colour = gfx::Colour( 1.f / r, .5f / r, 0.f     ); break;
			case rect_t::eDeselect: context.colour = gfx::Colour( 0.f    , 0.f    , 1.f / r ); break;
			case rect_t::eToggle:   context.colour = gfx::Colour( 1.f / r, 1.f / r, 1.f / r ); break;
			}
			draw( context, rect, gfx::Primitive::Quads );
			/* filter to handle bright background */
			context.state.blendSrc = gfx::Blend::Zero;
			context.state.blendDst = gfx::Blend::SrcColour;
			switch ( rect.modifier )
			{
			case rect_t::eSelect:   context.colour = gfx::Colour( 1.f, .9f, .7f ); break;
			case rect_t::eDeselect: context.colour = gfx::Colour( .8f, .8f, 1.f ); break;
			case rect_t::eToggle:   context.colour = gfx::Colour( .8f, .8f, .8f ); break;
			}
			draw( context, rect, gfx::Primitive::Quads );
			/* alpha blend on top */
			context.state.blendSrc = gfx::Blend::SrcAlpha;
			context.state.blendDst = gfx::Blend::OneMinusSrcAlpha;
			const float a = .3f;
			switch ( rect.modifier )
			{
			case rect_t::eSelect:   context.colour = gfx::Colour( 1.f, .5f, 0.f, a ); break;
			case rect_t::eDeselect: context.colour = gfx::Colour( 0.f, 0.f, 1.f, a ); break;
			case rect_t::eToggle:   context.colour = gfx::Colour( 1.f, 1.f, 1.f, a ); break;
			}
			draw( context, rect, gfx::Primitive::Quads );

			context.state.blend = false;
			context.colour = gfx::Colour( 1.f, .5f, 0.f );
			draw( context, rect, gfx::Primitive::LineLoop );
		}
	}
};
