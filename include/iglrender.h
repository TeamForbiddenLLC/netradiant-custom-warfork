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

#include "gfx/draw.h"
#include "generic/vector.h"

//! A collection of render state information.
class OpenGLState
{
public:
	enum ESort
	{
		eSortFirst = 0,
		eSortOpaque = 1,
		eSortMultiFirst = 2,
		eSortMultiLast = 1023,
		eSortOverbrighten = 1024,
		eSortFullbright = 1025,
		eSortTranslucent = 1026,
		eSortHighlight = 1027,
		eSortOverlayFirst = 1028,
		eSortOverlayLast = 2047,
		eSortText = 2048,
		eSortControlFirst = 2050,
		eSortControlLast = 3071,
		eSortGUI0 = 3072,
		eSortGUI1 = 3073,
		eSortLast = 4096,
	};

	unsigned int m_state;
	std::size_t m_sort;
	gfx::TextureId m_texture;
	gfx::TextureId m_texture1;
	gfx::TextureId m_texture2;
	gfx::TextureId m_texture3;
	gfx::TextureId m_texture4;
	gfx::TextureId m_texture5;
	gfx::TextureId m_texture6;
	gfx::TextureId m_texture7;
	gfx::TextureId m_textureSkyBox;
	Vector4 m_colour;
	gfx::Blend m_blend_src, m_blend_dst;
	gfx::Compare m_depthfunc;
	gfx::Compare m_alphafunc;
	float m_alpharef;
	float m_linewidth;
	float m_pointsize;
	int m_linestipple_factor;
	unsigned short m_linestipple_pattern;
	gfx::Fog m_fog;
	gfx::Program m_program = gfx::Program::Fixed;
};

class OpenGLStateLibrary
{
public:
	INTEGER_CONSTANT( Version, 1 );
	STRING_CONSTANT( Name, "openglshaderlibrary" );

	virtual void getDefaultState( OpenGLState& state ) const = 0;

	virtual void insert( const char* name, const OpenGLState& state ) = 0;
	virtual void erase( const char* name ) = 0;
};

#include "modulesystem.h"

template<typename Type>
class GlobalModule;
typedef GlobalModule<OpenGLStateLibrary> GlobalOpenGLStateLibraryModule;

template<typename Type>
class GlobalModuleRef;
typedef GlobalModuleRef<OpenGLStateLibrary> GlobalOpenGLStateLibraryModuleRef;

inline OpenGLStateLibrary& GlobalOpenGLStateLibrary(){
	return GlobalOpenGLStateLibraryModule::getTable();
}
