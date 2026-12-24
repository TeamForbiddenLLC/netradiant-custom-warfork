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

#include "generic/constant.h"
#include "generic/callback.h"
#include "generic/vector.h"


// Rendering states to sort by.
// Higher bits have the most effect - slowest state changes should be highest.

const unsigned int RENDER_DEFAULT        = 0;
const unsigned int RENDER_LINESTIPPLE    = 1 << 0; // State::lineStipple
const unsigned int RENDER_POLYGONSTIPPLE = 1 << 1; // State::polygonStipple
const unsigned int RENDER_ALPHATEST      = 1 << 2; // State::alphaTest
const unsigned int RENDER_DEPTHTEST      = 1 << 3; // State::depthTest
const unsigned int RENDER_DEPTHWRITE     = 1 << 4; // State::depthWrite
const unsigned int RENDER_COLOURWRITE    = 1 << 5; // State::colourWrite
const unsigned int RENDER_CULLFACE       = 1 << 6; // State::cull
const unsigned int RENDER_SCALED         = 1 << 7; // State::normalize
const unsigned int RENDER_SMOOTH         = 1 << 8; // State::smooth
const unsigned int RENDER_FOG            = 1 << 9; // State::fog
const unsigned int RENDER_LIGHTING       = 1 << 10; // State::lighting
const unsigned int RENDER_BLEND          = 1 << 11; // State::blend
const unsigned int RENDER_OFFSETLINE     = 1 << 12; // State::offsetLine
const unsigned int RENDER_FILL           = 1 << 13; // State::fill
const unsigned int RENDER_COLOURARRAY    = 1 << 14; // State::colourArray
const unsigned int RENDER_COLOURCHANGE   = 1 << 15; // render() is allowed to change the colour
const unsigned int RENDER_TEXTURE        = 1 << 16; // State::texture
const unsigned int RENDER_BUMP           = 1 << 17;
const unsigned int RENDER_PROGRAM        = 1 << 18;
const unsigned int RENDER_SCREEN         = 1 << 19;
const unsigned int RENDER_TEXT           = 1 << 20; // override: globalstate |= RENDER_TEXTURE | RENDER_BLEND | RENDER_FILL
const unsigned int RENDER_OVERRIDE       = 1 << 21; // override: globalstate |= RENDER_FILL
const unsigned int RENDER_OFFSETFILL     = 1 << 22; // State::offsetFill
typedef unsigned int RenderStateFlags;


class AABB;
class Matrix4;

namespace gfx
{
class DrawContext;
}

class Shader;

class RendererLight
{
public:
	virtual Shader* getShader() const = 0;
	virtual const AABB& aabb() const = 0;
	virtual bool testAABB( const AABB& other ) const = 0;
	virtual const Matrix4& rotation() const = 0;
	virtual const Vector3& offset() const = 0;
	virtual const Vector3& colour() const = 0;
	virtual bool isProjected() const = 0;
	virtual const Matrix4& projection() const = 0;
};

class LightCullable
{
public:
	virtual bool testLight( const RendererLight& light ) const = 0;
	virtual void insertLight( const RendererLight& light ){
	}
	virtual void clearLights(){
	}
};

class Renderable;
typedef Callback<void(const Renderable&)> RenderableCallback;

typedef Callback<void(const RendererLight&)> RendererLightCallback;

class LightList
{
public:
	virtual void evaluateLights() const = 0;
	virtual void lightsChanged() const = 0;
	virtual void forEachLight( const RendererLightCallback& callback ) const = 0;
};

class OpenGLRenderable
{
public:
	virtual void render( gfx::DrawContext& context, RenderStateFlags state ) const = 0;
};

class Matrix4;
struct qtexture_t;
class ModuleObserver;

class Shader
{
public:
	virtual void addRenderable( const OpenGLRenderable& renderable, const Matrix4& modelview, const LightList* lights = 0, const Vector3* tint = 0 ) = 0;
	virtual void incrementUsed() = 0;
	virtual void decrementUsed() = 0;
	virtual void attach( ModuleObserver& observer ) = 0;
	virtual void detach( ModuleObserver& observer ) = 0;
	virtual qtexture_t& getTexture() const = 0;
	virtual unsigned int getFlags() const = 0;
};

class ShaderCache
{
public:
	INTEGER_CONSTANT( Version, 1 );
	STRING_CONSTANT( Name, "renderstate" );

	virtual Shader* capture( const char* name ) = 0;
	virtual void release( const char* name ) = 0;
	/*! Render all Shader objects. */
	virtual void render( gfx::DrawContext& context, RenderStateFlags globalstate, const Matrix4& modelview, const Matrix4& projection, const Vector3& viewer = Vector3( 0, 0, 0 ) ) = 0;

	virtual void realise() = 0;
	virtual void unrealise() = 0;

	virtual const LightList& attach( LightCullable& cullable ) = 0;
	virtual void detach( LightCullable& cullable ) = 0;
	virtual void changed( LightCullable& cullable ) = 0;
	virtual void attach( RendererLight& light ) = 0;
	virtual void detach( RendererLight& light ) = 0;
	virtual void changed( RendererLight& light ) = 0;

	virtual void attachRenderable( const Renderable& renderable ) = 0;
	virtual void detachRenderable( const Renderable& renderable ) = 0;
	virtual void forEachRenderable( const RenderableCallback& callback ) const = 0;
};

#include "modulesystem.h"

template<typename Type>
class GlobalModule;
typedef GlobalModule<ShaderCache> GlobalShaderCacheModule;

template<typename Type>
class GlobalModuleRef;
typedef GlobalModuleRef<ShaderCache> GlobalShaderCacheModuleRef;

inline ShaderCache& GlobalShaderCache(){
	return GlobalShaderCacheModule::getTable();
}
