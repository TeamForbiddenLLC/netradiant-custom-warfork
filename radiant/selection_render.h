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

#include "render.h"
#include "renderable.h"

const Colour4b g_colour_sphere( 0, 0, 0, 255 );
const Colour4b g_colour_screen( 0, 255, 255, 255 );
const Colour4b g_colour_selected( 255, 255, 0, 255 );

inline const Colour4b& colourSelected( const Colour4b& colour, bool selected ){
	return ( selected ) ? g_colour_selected : colour;
}


struct RenderablePoint : public OpenGLRenderable
{
	PointVertex m_point;
	RenderablePoint():
		m_point( vertex3f_identity ) {
	}
	void render( gfx::DrawContext& context, RenderStateFlags state ) const override {
		context.draw( gfx::Primitive::Points, pointvertex_arrays( &m_point ), 0, 1 );
	}
	void setColour( const Colour4b & colour ) {
		m_point.colour = colour;
	}
};

struct RenderableLine : public OpenGLRenderable
{
	PointVertex m_line[2];

	RenderableLine() {
	}
	void render( gfx::DrawContext& context, RenderStateFlags state ) const override {
		context.draw( gfx::Primitive::Lines, pointvertex_arrays( m_line ), 0, 2 );
	}
	void setColour( const Colour4b& colour ) {
		m_line[0].colour = colour;
		m_line[1].colour = colour;
	}
};

struct RenderableQuad : public OpenGLRenderable
{
	PointVertex m_quad[4];
	void render( gfx::DrawContext& context, RenderStateFlags state ) const override {
		context.draw( gfx::Primitive::LineLoop, pointvertex_arrays( m_quad ), 0, 4 );
	}
	void setColour( const Colour4b& colour ){
		m_quad[0].colour = colour;
		m_quad[1].colour = colour;
		m_quad[2].colour = colour;
		m_quad[3].colour = colour;
	}
};

template<gfx::Primitive MODE>
struct RenderableCircle___ : public OpenGLRenderable
{
	Array<PointVertex> m_vertices;

	RenderableCircle___( std::size_t size ) : m_vertices( size ){
	}
	void render( gfx::DrawContext& context, RenderStateFlags state ) const override {
		context.draw( MODE, pointvertex_arrays( m_vertices.data() ), 0, m_vertices.size() );
	}
	void setColour( const Colour4b& colour ){
		for ( auto& v : m_vertices )
			v.colour = colour;
	}
};
using RenderableCircle = RenderableCircle___<gfx::Primitive::LineLoop>;
using RenderableSemiCircle = RenderableCircle___<gfx::Primitive::LineStrip>;


struct FlatShadedVertex
{
	Vertex3f vertex;
	Colour4b colour;
	Normal3f normal;
};

struct RenderableArrowHead : public OpenGLRenderable
{
	Array<FlatShadedVertex> m_vertices;

	RenderableArrowHead( std::size_t size )
		: m_vertices( size ) {
	}
	void render( gfx::DrawContext& context, RenderStateFlags state ) const override {
		gfx::Arrays arrays;
		arrays.position = { &m_vertices.data()->vertex, sizeof( FlatShadedVertex ), gfx::Attribute::Float3 };
		arrays.colour = { &m_vertices.data()->colour, sizeof( FlatShadedVertex ), gfx::Attribute::UByte4 };
		arrays.normal = { &m_vertices.data()->normal, sizeof( FlatShadedVertex ), gfx::Attribute::Float3 };
		context.draw( gfx::Primitive::Triangles, arrays, 0, m_vertices.size() );
	}
	void setColour( const Colour4b& colour ) {
		for ( auto& v : m_vertices )
		{
			v.colour = colour;
		}
	}
};

const float arrowhead_length = 16;
const float arrowhead_radius = 4;
const float arrowcube_half_size = arrowhead_radius;
const std::size_t arrowcube_vertex_count = 3 * 2 * 6;

inline void draw_arrowline( const float length, PointVertex* line, const std::size_t axis, const float headLength = arrowhead_length ){
	( *line++ ).vertex = vertex3f_identity;
	( *line ).vertex = vertex3f_identity;
	vertex3f_to_array( ( *line ).vertex )[axis] = length - headLength;
}

template<typename VertexRemap, typename NormalRemap>
void draw_arrowhead( const std::size_t segments, const float length, FlatShadedVertex* vertices, VertexRemap, NormalRemap ){
	std::size_t head_tris = ( segments << 3 );
	const double head_segment = c_2pi / head_tris;
	for ( std::size_t i = 0; i < head_tris; ++i )
	{
		{
			FlatShadedVertex& point = vertices[i * 6 + 0];
			VertexRemap::x( point.vertex ) = length - arrowhead_length;
			VertexRemap::y( point.vertex ) = arrowhead_radius * cos( i * head_segment );
			VertexRemap::z( point.vertex ) = arrowhead_radius * sin( i * head_segment );
			NormalRemap::x( point.normal ) = arrowhead_radius / arrowhead_length;
			NormalRemap::y( point.normal ) = cos( i * head_segment );
			NormalRemap::z( point.normal ) = sin( i * head_segment );
		}
		{
			FlatShadedVertex& point = vertices[i * 6 + 1];
			VertexRemap::x( point.vertex ) = length;
			VertexRemap::y( point.vertex ) = 0;
			VertexRemap::z( point.vertex ) = 0;
			NormalRemap::x( point.normal ) = arrowhead_radius / arrowhead_length;
			NormalRemap::y( point.normal ) = cos( ( i + 0.5 ) * head_segment );
			NormalRemap::z( point.normal ) = sin( ( i + 0.5 ) * head_segment );
		}
		{
			FlatShadedVertex& point = vertices[i * 6 + 2];
			VertexRemap::x( point.vertex ) = length - arrowhead_length;
			VertexRemap::y( point.vertex ) = arrowhead_radius * cos( ( i + 1 ) * head_segment );
			VertexRemap::z( point.vertex ) = arrowhead_radius * sin( ( i + 1 ) * head_segment );
			NormalRemap::x( point.normal ) = arrowhead_radius / arrowhead_length;
			NormalRemap::y( point.normal ) = cos( ( i + 1 ) * head_segment );
			NormalRemap::z( point.normal ) = sin( ( i + 1 ) * head_segment );
		}

		{
			FlatShadedVertex& point = vertices[i * 6 + 3];
			VertexRemap::x( point.vertex ) = length - arrowhead_length;
			VertexRemap::y( point.vertex ) = 0;
			VertexRemap::z( point.vertex ) = 0;
			NormalRemap::x( point.normal ) = -1;
			NormalRemap::y( point.normal ) = 0;
			NormalRemap::z( point.normal ) = 0;
		}
		{
			FlatShadedVertex& point = vertices[i * 6 + 4];
			VertexRemap::x( point.vertex ) = length - arrowhead_length;
			VertexRemap::y( point.vertex ) = arrowhead_radius * cos( i * head_segment );
			VertexRemap::z( point.vertex ) = arrowhead_radius * sin( i * head_segment );
			NormalRemap::x( point.normal ) = -1;
			NormalRemap::y( point.normal ) = 0;
			NormalRemap::z( point.normal ) = 0;
		}
		{
			FlatShadedVertex& point = vertices[i * 6 + 5];
			VertexRemap::x( point.vertex ) = length - arrowhead_length;
			VertexRemap::y( point.vertex ) = arrowhead_radius * cos( ( i + 1 ) * head_segment );
			VertexRemap::z( point.vertex ) = arrowhead_radius * sin( ( i + 1 ) * head_segment );
			NormalRemap::x( point.normal ) = -1;
			NormalRemap::y( point.normal ) = 0;
			NormalRemap::z( point.normal ) = 0;
		}
	}
}

template<typename VertexRemap, typename NormalRemap>
void draw_arrowcube( const float length, FlatShadedVertex* vertices, VertexRemap, NormalRemap ){
	std::size_t index = 0;
	const float x0 = length - arrowcube_half_size * 2;
	const float x1 = length;
	const float h = arrowcube_half_size;

	auto point = [&]( float x, float y, float z, float nx, float ny, float nz ){
		FlatShadedVertex& vertex = vertices[index++];
		VertexRemap::x( vertex.vertex ) = x;
		VertexRemap::y( vertex.vertex ) = y;
		VertexRemap::z( vertex.vertex ) = z;
		NormalRemap::x( vertex.normal ) = nx;
		NormalRemap::y( vertex.normal ) = ny;
		NormalRemap::z( vertex.normal ) = nz;
	};

	auto quad = [&](
	    float ax, float ay, float az,
	    float bx, float by, float bz,
	    float cx, float cy, float cz,
	    float dx, float dy, float dz,
	    float nx, float ny, float nz
	){
		point( ax, ay, az, nx, ny, nz );
		point( bx, by, bz, nx, ny, nz );
		point( cx, cy, cz, nx, ny, nz );
		point( ax, ay, az, nx, ny, nz );
		point( cx, cy, cz, nx, ny, nz );
		point( dx, dy, dz, nx, ny, nz );
	};

	quad( x1, h, -h, x1, -h, -h, x1, -h, h, x1, h, h, 1, 0, 0 );
	quad( x0, -h, -h, x0, h, -h, x0, h, h, x0, -h, h, -1, 0, 0 );
	quad( x0, h, -h, x1, h, -h, x1, h, h, x0, h, h, 0, 1, 0 );
	quad( x0, -h, h, x1, -h, h, x1, -h, -h, x0, -h, -h, 0, -1, 0 );
	quad( x0, h, h, x1, h, h, x1, -h, h, x0, -h, h, 0, 0, 1 );
	quad( x0, -h, -h, x1, -h, -h, x1, h, -h, x0, h, -h, 0, 0, -1 );
}

template<typename Triple>
class TripleRemapXYZ
{
public:
	static float& x( Triple& triple ){
		return triple.x();
	}
	static float& y( Triple& triple ){
		return triple.y();
	}
	static float& z( Triple& triple ){
		return triple.z();
	}
};

template<typename Triple>
class TripleRemapYZX
{
public:
	static float& x( Triple& triple ){
		return triple.y();
	}
	static float& y( Triple& triple ){
		return triple.z();
	}
	static float& z( Triple& triple ){
		return triple.x();
	}
};

template<typename Triple>
class TripleRemapZXY
{
public:
	static float& x( Triple& triple ){
		return triple.z();
	}
	static float& y( Triple& triple ){
		return triple.x();
	}
	static float& z( Triple& triple ){
		return triple.y();
	}
};
