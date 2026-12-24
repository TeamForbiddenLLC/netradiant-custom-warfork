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

#include "renderstate.h"

#include "debugging/debugging.h"

#include "ishaders.h"
#include "irender.h"
#include "itextures.h"
#include "iglrender.h"
#include "renderable.h"
#include "qerplugin.h"

#include <set>
#include <vector>
#include <list>
#include <map>

#include "math/matrix.h"
#include "math/aabb.h"
#include "generic/callback.h"
#include "texturelib.h"
#include "string/string.h"
#include "container/hashfunc.h"
#include "container/cache.h"
#include "generic/reference.h"
#include "moduleobservers.h"
#include "stream/stringstream.h"
#include "preferences.h"

#include "xywindow.h"
#include "camwindow.h"



#include "timer.h"

StringOutputStream g_renderer_stats;
std::size_t g_count_prims;
std::size_t g_count_states;
std::size_t g_count_transforms;
Timer g_timer;

inline void count_prim(){
	++g_count_prims;
}

inline void count_state(){
	++g_count_states;
}

inline void count_transform(){
	++g_count_transforms;
}

void Renderer_ResetStats(){
	g_count_prims = 0;
	g_count_states = 0;
	g_count_transforms = 0;
	g_timer.start();
}

const char* Renderer_GetStats( int frame2frame ){
	return g_renderer_stats(
		"prims: ", g_count_prims,
		" | states: ", g_count_states,
		" | transforms: ", g_count_transforms,
		" | msec: ", g_timer.elapsed_msec(),
		" | f2f: ", frame2frame
	);
}


inline bool OpenGLState_less( const OpenGLState& self, const OpenGLState& other ){
	//! Sort by sort-order override.
	if ( self.m_sort != other.m_sort ) {
		return self.m_sort < other.m_sort;
	}
	//! Sort by texture handle.
	if ( self.m_texture != other.m_texture ) {
		return self.m_texture < other.m_texture;
	}
	if ( self.m_texture1 != other.m_texture1 ) {
		return self.m_texture1 < other.m_texture1;
	}
	if ( self.m_texture2 != other.m_texture2 ) {
		return self.m_texture2 < other.m_texture2;
	}
	if ( self.m_texture3 != other.m_texture3 ) {
		return self.m_texture3 < other.m_texture3;
	}
	if ( self.m_texture4 != other.m_texture4 ) {
		return self.m_texture4 < other.m_texture4;
	}
	if ( self.m_texture5 != other.m_texture5 ) {
		return self.m_texture5 < other.m_texture5;
	}
	if ( self.m_texture6 != other.m_texture6 ) {
		return self.m_texture6 < other.m_texture6;
	}
	if ( self.m_texture7 != other.m_texture7 ) {
		return self.m_texture7 < other.m_texture7;
	}
	if ( self.m_textureSkyBox != other.m_textureSkyBox ) {
		return self.m_textureSkyBox < other.m_textureSkyBox;
	}
	//! Sort by state bit-vector.
	if ( self.m_state != other.m_state ) {
		return self.m_state < other.m_state;
	}
	//! Comparing address makes sure states are never equal.
	return &self < &other;
}

void OpenGLState_constructDefault( OpenGLState& state ){
	state.m_state = RENDER_DEFAULT;

	state.m_texture = 0;
	state.m_texture1 = 0;
	state.m_texture2 = 0;
	state.m_texture3 = 0;
	state.m_texture4 = 0;
	state.m_texture5 = 0;
	state.m_texture6 = 0;
	state.m_texture7 = 0;
	state.m_textureSkyBox = 0;

	state.m_colour[0] = 1;
	state.m_colour[1] = 1;
	state.m_colour[2] = 1;
	state.m_colour[3] = 1;

	state.m_depthfunc = gfx::Compare::Less;

	state.m_blend_src = gfx::Blend::SrcAlpha;
	state.m_blend_dst = gfx::Blend::OneMinusSrcAlpha;

	state.m_alphafunc = gfx::Compare::Always;
	state.m_alpharef = 0;

	state.m_linewidth = 1;
	state.m_pointsize = 1;

	state.m_linestipple_factor = 1;
	state.m_linestipple_pattern = 0xaaaa;

	state.m_fog = gfx::Fog();
}




/// \brief A container of Renderable references.
/// May contain the same Renderable multiple times, with different transforms.
class OpenGLStateBucket
{
public:
	struct RenderTransform
	{
		const Matrix4* m_transform;
		const OpenGLRenderable *m_renderable;
		const RendererLight* m_light;
		bool m_tinted;
		Vector3 m_tint;

		RenderTransform( const OpenGLRenderable& renderable, const Matrix4& transform, const RendererLight* light, const Vector3* tint = 0 )
			: m_transform( &transform ), m_renderable( &renderable ), m_light( light ), m_tinted( tint != 0 ), m_tint( tint != 0 ? *tint : Vector3( 1, 1, 1 ) ){
		}
	};

	typedef std::vector<RenderTransform> Renderables;

private:

	OpenGLState m_state;
	Renderables m_renderables;

public:
	void addRenderable( const OpenGLRenderable& renderable, const Matrix4& modelview, const RendererLight* light = 0, const Vector3* tint = 0 ){
		m_renderables.push_back( RenderTransform( renderable, modelview, light, tint ) );
	}

	OpenGLState& state(){
		return m_state;
	}

	void render( gfx::DrawContext& context, unsigned int globalstate, const Vector3& viewer );
};

#define LIGHT_SHADER_DEBUG 0

#if LIGHT_SHADER_DEBUG
typedef std::vector<Shader*> LightDebugShaders;
LightDebugShaders g_lightDebugShaders;
#endif

class OpenGLStateLess
{
public:
	bool operator()( const OpenGLState& self, const OpenGLState& other ) const {
		return OpenGLState_less( self, other );
	}
};

typedef ConstReference<OpenGLState> OpenGLStateReference;
typedef std::map<OpenGLStateReference, OpenGLStateBucket*, OpenGLStateLess> OpenGLStates;
OpenGLStates g_state_sorted;

class OpenGLStateBucketAdd
{
	OpenGLStateBucket& m_bucket;
	const OpenGLRenderable& m_renderable;
	const Matrix4& m_modelview;
	const Vector3* m_tint;
public:
	using func = void(const RendererLight&);

	OpenGLStateBucketAdd( OpenGLStateBucket& bucket, const OpenGLRenderable& renderable, const Matrix4& modelview, const Vector3* tint ) :
		m_bucket( bucket ), m_renderable( renderable ), m_modelview( modelview ), m_tint( tint ){
	}
	void operator()( const RendererLight& light ){
		m_bucket.addRenderable( m_renderable, m_modelview, &light, m_tint );
	}
};

class CountLights
{
	std::size_t m_count;
public:
	using func = void(RendererLight&);

	CountLights() : m_count( 0 ){
	}
	void operator()( const RendererLight& light ){
		++m_count;
	}
	std::size_t count() const {
		return m_count;
	}
};

class OpenGLShader final : public Shader
{
	typedef std::list<OpenGLStateBucket*> Passes;
	Passes m_passes;
	IShader* m_shader;
	std::size_t m_used;
	ModuleObservers m_observers;
public:
	OpenGLShader() : m_shader( 0 ), m_used( 0 ){
	}
	~OpenGLShader() = default;
	void construct( const char* name );
	void destroy(){
		if ( m_shader ) {
			m_shader->DecRef();
		}
		m_shader = 0;

		for ( auto *bucket : m_passes )
		{
			delete bucket;
		}
		m_passes.clear();
	}
	void addRenderable( const OpenGLRenderable& renderable, const Matrix4& modelview, const LightList* lights, const Vector3* tint ) override {
		for ( auto *bucket : m_passes )
		{
#if LIGHT_SHADER_DEBUG
			if ( ( bucket->state().m_state & RENDER_BUMP ) != 0 ) {
				if ( lights != 0 ) {
					CountLights counter;
					lights->forEachLight( makeCallback( counter ) );
					globalOutputStream() << "count = " << counter.count() << '\n';
					for ( std::size_t i = 0; i < counter.count(); ++i )
					{
						g_lightDebugShaders[counter.count()]->addRenderable( renderable, modelview );
					}
				}
			}
			else
#else
			if ( ( bucket->state().m_state & RENDER_BUMP ) != 0 ) {
				if ( lights != 0 ) {
					OpenGLStateBucketAdd add( *bucket, renderable, modelview, tint );
					lights->forEachLight( makeCallback( add ) );
				}
			}
			else
#endif
			{
				bucket->addRenderable( renderable, modelview, 0, tint );
			}
		}
	}
	void incrementUsed() override {
		if ( ++m_used == 1 && m_shader != 0 ) {
			m_shader->SetInUse( true );
		}
	}
	void decrementUsed() override {
		if ( --m_used == 0 && m_shader != 0 ) {
			m_shader->SetInUse( false );
		}
	}
	bool realised() const {
		return m_shader != 0;
	}
	void attach( ModuleObserver& observer ) override {
		if ( realised() ) {
			observer.realise();
		}
		m_observers.attach( observer );
	}
	void detach( ModuleObserver& observer ) override {
		if ( realised() ) {
			observer.unrealise();
		}
		m_observers.detach( observer );
	}
	void realise( const CopiedString& name ){
		construct( name.c_str() );

		if ( m_used != 0 && m_shader != 0 ) {
			m_shader->SetInUse( true );
		}

		for ( auto *bucket : m_passes )
		{
			g_state_sorted.insert( OpenGLStates::value_type( OpenGLStateReference( bucket->state() ), bucket ) );
		}

		m_observers.realise();
	}
	void unrealise(){
		m_observers.unrealise();

		for ( auto *bucket : m_passes )
		{
			g_state_sorted.erase( OpenGLStateReference( bucket->state() ) );
		}

		destroy();
	}
	qtexture_t& getTexture() const override {
		ASSERT_NOTNULL( m_shader );
		return *m_shader->getTexture();
	}
	unsigned int getFlags() const override {
		ASSERT_NOTNULL( m_shader );
		return m_shader->getFlags();
	}
	IShader& getShader() const {
		ASSERT_NOTNULL( m_shader );
		return *m_shader;
	}
	OpenGLState& appendDefaultPass(){
		m_passes.push_back( new OpenGLStateBucket );
		OpenGLState& state = m_passes.back()->state();
		OpenGLState_constructDefault( state );
		return state;
	}
};


inline bool lightEnabled( const RendererLight& light, const LightCullable& cullable ){
	return cullable.testLight( light );
}

typedef std::set<RendererLight*> RendererLights;

#define DEBUG_LIGHT_SYNC 0

class LinearLightList : public LightList
{
	LightCullable& m_cullable;
	RendererLights& m_allLights;
	Callback<void()> m_evaluateChanged;

	typedef std::list<RendererLight*> Lights;
	mutable Lights m_lights;
	mutable bool m_lightsChanged;
public:
	LinearLightList( LightCullable& cullable, RendererLights& lights, const Callback<void()>& evaluateChanged ) :
		m_cullable( cullable ), m_allLights( lights ), m_evaluateChanged( evaluateChanged ){
		m_lightsChanged = true;
	}
	void evaluateLights() const override {
		m_evaluateChanged();
		if ( m_lightsChanged ) {
			m_lightsChanged = false;

			m_lights.clear();
			m_cullable.clearLights();
			for ( auto *light : m_allLights )
			{
				if ( lightEnabled( *light, m_cullable ) ) {
					m_lights.push_back( light );
					m_cullable.insertLight( *light );
				}
			}
		}
#if ( DEBUG_LIGHT_SYNC )
		else
		{
			Lights lights;
			for ( auto *light : m_allLights )
			{
				if ( lightEnabled( *light, m_cullable ) ) {
					lights.push_back( light );
				}
			}
			ASSERT_MESSAGE(
			    !std::lexicographical_compare( lights.begin(), lights.end(), m_lights.begin(), m_lights.end() )
			    && !std::lexicographical_compare( m_lights.begin(), m_lights.end(), lights.begin(), lights.end() ),
			    "lights out of sync"
			);
		}
#endif
	}
	void forEachLight( const RendererLightCallback& callback ) const override {
		evaluateLights();

		for ( const auto *light : m_lights )
		{
			callback( *light );
		}
	}
	void lightsChanged() const override {
		m_lightsChanged = true;
	}
};

const float c_polygonOffsetDefaultFactor = -1;
const float c_polygonOffsetDefaultUnits = 1;
const float c_polygonOffsetDecalFactor = -1;
const float c_polygonOffsetDecalUnits = -2;

#define DEBUG_SHADERS 0

class OpenGLShaderCache final : public ShaderCache, public TexturesCacheObserver, public ModuleObserver
{
	class CreateOpenGLShader
	{
		OpenGLShaderCache* m_cache;
	public:
		explicit CreateOpenGLShader( OpenGLShaderCache* cache = 0 )
			: m_cache( cache ){
		}
		OpenGLShader* construct( const CopiedString& name ){
			auto *shader = new OpenGLShader;
			if ( m_cache->realised() ) {
				shader->realise( name );
			}
			return shader;
		}
		void destroy( OpenGLShader* shader ){
			if ( m_cache->realised() ) {
				shader->unrealise();
			}
			delete shader;
		}
	};

	typedef HashedCache<CopiedString, OpenGLShader, HashString, std::equal_to<CopiedString>, CreateOpenGLShader> Shaders;
	Shaders m_shaders;
	std::size_t m_unrealised;

	bool m_lightingEnabled;

public:
	OpenGLShaderCache() :
		m_shaders( CreateOpenGLShader( this ) ),
		m_unrealised( 3 ), // wait until shaders, gl-context and textures are realised before creating any render-states
		m_lightingEnabled( true ),
		m_lightsChanged( true ),
		m_traverseRenderablesMutex( false ){
	}
	~OpenGLShaderCache(){
		for ( auto& shader : m_shaders )
		{
			globalOutputStream() << "leaked shader: " << Quoted( shader.key ) << '\n';
		}
	}
	Shader* capture( const char* name ) override {
		ASSERT_MESSAGE( name[0] == '$'
		                || *name == '['
		                || *name == '<'
		                || *name == '('
		                || *name == '{'
		                || strchr( name, '\\' ) == 0, "shader name contains invalid characters: " << Quoted( name ) );
#if DEBUG_SHADERS
		globalOutputStream() << "shaders capture: " << Quoted( name ) << '\n';
#endif
		return m_shaders.capture( name ).get();
	}
	void release( const char *name ) override {
#if DEBUG_SHADERS
		globalOutputStream() << "shaders release: " << Quoted( name ) << '\n';
#endif
		m_shaders.release( name );
	}
	void render( gfx::DrawContext& context, RenderStateFlags globalstate, const Matrix4& modelview, const Matrix4& projection, const Vector3& viewer ) override {
		ASSERT_MESSAGE( realised(), "render states are not realised" );

		context.projection = projection;
		context.modelview = modelview;
		context.state = gfx::State();

		for ( auto& [ state, bucket ] : g_state_sorted )
		{
			bucket->render( context, globalstate, viewer );
		}

		context.state = gfx::State();
		context.colour = gfx::Colour();
	}
	void realise() override {
		if ( --m_unrealised == 0 ) {
			for ( auto& shader : m_shaders )
			{
				if ( !shader.value.empty() ) {
					shader.value->realise( shader.key );
				}
			}
		}
	}
	void unrealise() override {
		if ( ++m_unrealised == 1 ) {
			for ( auto& shader : m_shaders )
			{
				if ( !shader.value.empty() ) {
					shader.value->unrealise();
				}
			}
		}
	}
	bool realised(){
		return m_unrealised == 0;
	}


	bool lightingEnabled() const {
		return m_lightingEnabled;
	}
	void extensionsInitialised(){
		setLightingEnabled( m_lightingEnabled );
	}
	void setLightingEnabled( bool enabled ){
		if ( m_lightingEnabled != enabled ) {
			unrealise();
			GlobalShaderSystem().setLightingEnabled( enabled );

			m_lightingEnabled = enabled;

			realise();
		}
	}

// light culling

	RendererLights m_lights;
	bool m_lightsChanged;
	typedef std::map<LightCullable*, LinearLightList> LightLists;
	LightLists m_lightLists;

	const LightList& attach( LightCullable& cullable ) override {
		return ( *m_lightLists.insert( LightLists::value_type( &cullable, LinearLightList( cullable, m_lights, EvaluateChangedCaller( *this ) ) ) ).first ).second;
	}
	void detach( LightCullable& cullable ) override {
		m_lightLists.erase( &cullable );
	}
	void changed( LightCullable& cullable ) override {
		LightLists::iterator i = m_lightLists.find( &cullable );
		ASSERT_MESSAGE( i != m_lightLists.end(), "cullable not attached" );
		( *i ).second.lightsChanged();
	}
	void attach( RendererLight& light ) override {
		const bool inserted = m_lights.insert( &light ).second;
		ASSERT_MESSAGE( inserted, "light could not be attached" );
		changed( light );
	}
	void detach( RendererLight& light ) override {
		const bool erased = m_lights.erase( &light );
		ASSERT_MESSAGE( erased, "light could not be detached" );
		changed( light );
	}
	void changed( RendererLight& light ) override {
		m_lightsChanged = true;
	}
	void evaluateChanged(){
		if ( m_lightsChanged ) {
			m_lightsChanged = false;
			for ( auto& [ cullable, lightList ] : m_lightLists )
			{
				lightList.lightsChanged();
			}
		}
	}
	typedef MemberCaller<OpenGLShaderCache, void(), &OpenGLShaderCache::evaluateChanged> EvaluateChangedCaller;

	typedef std::set<const Renderable*> Renderables;
	Renderables m_renderables;
	mutable bool m_traverseRenderablesMutex;

// renderables
	void attachRenderable( const Renderable& renderable ) override {
		ASSERT_MESSAGE( !m_traverseRenderablesMutex, "attaching renderable during traversal" );
		const bool inserted = m_renderables.insert( &renderable ).second;
		ASSERT_MESSAGE( inserted, "renderable could not be attached" );
	}
	void detachRenderable( const Renderable& renderable ) override {
		ASSERT_MESSAGE( !m_traverseRenderablesMutex, "detaching renderable during traversal" );
		const bool erased = m_renderables.erase( &renderable );
		ASSERT_MESSAGE( erased, "renderable could not be detached" );
	}
	void forEachRenderable( const RenderableCallback& callback ) const override {
		ASSERT_MESSAGE( !m_traverseRenderablesMutex, "for-each during traversal" );
		m_traverseRenderablesMutex = true;
		for ( const auto *rend : m_renderables )
		{
			callback( *rend );
		}
		m_traverseRenderablesMutex = false;
	}
};

static OpenGLShaderCache* g_ShaderCache;

void ShaderCache_extensionsInitialised(){
	g_ShaderCache->extensionsInitialised();
}

void ShaderCache_setBumpEnabled( bool enabled ){
	g_ShaderCache->setLightingEnabled( enabled );
}


Vector3 g_DebugShaderColours[256];
Shader* g_defaultPointLight = 0;

void ShaderCache_Construct(){
	g_ShaderCache = new OpenGLShaderCache;
	GlobalTexturesCache().attach( *g_ShaderCache );
	GlobalShaderSystem().attach( *g_ShaderCache );

	if ( g_pGameDescription->mGameType == "doom3" ) {
		g_defaultPointLight = g_ShaderCache->capture( "lights/defaultPointLight" );
		//Shader* overbright =
		g_ShaderCache->capture( "$OVERBRIGHT" );

#if LIGHT_SHADER_DEBUG
		for ( std::size_t i = 0; i < 256; ++i )
		{
			g_DebugShaderColours[i] = Vector3( i / 256.0, i / 256.0, i / 256.0 );
		}

		g_DebugShaderColours[0] = Vector3( 1, 0, 0 );
		g_DebugShaderColours[1] = Vector3( 1, 0.5, 0 );
		g_DebugShaderColours[2] = Vector3( 1, 1, 0 );
		g_DebugShaderColours[3] = Vector3( 0.5, 1, 0 );
		g_DebugShaderColours[4] = Vector3( 0, 1, 0 );
		g_DebugShaderColours[5] = Vector3( 0, 1, 0.5 );
		g_DebugShaderColours[6] = Vector3( 0, 1, 1 );
		g_DebugShaderColours[7] = Vector3( 0, 0.5, 1 );
		g_DebugShaderColours[8] = Vector3( 0, 0, 1 );
		g_DebugShaderColours[9] = Vector3( 0.5, 0, 1 );
		g_DebugShaderColours[10] = Vector3( 1, 0, 1 );
		g_DebugShaderColours[11] = Vector3( 1, 0, 0.5 );

		g_lightDebugShaders.reserve( 256 );
		StringOutputStream buffer( 256 );
		for ( std::size_t i = 0; i < 256; ++i )
		{
			g_lightDebugShaders.push_back( g_ShaderCache->capture( buffer( '(', g_DebugShaderColours[i].x(), ' ', g_DebugShaderColours[i].y(), ' ', g_DebugShaderColours[i].z(), ')' ) ) );
		}
#endif
	}
}

void ShaderCache_Destroy(){
	if ( g_pGameDescription->mGameType == "doom3" ) {
		g_ShaderCache->release( "lights/defaultPointLight" );
		g_ShaderCache->release( "$OVERBRIGHT" );
		g_defaultPointLight = 0;

#if LIGHT_SHADER_DEBUG
		g_lightDebugShaders.clear();
		StringOutputStream buffer( 256 );
		for ( std::size_t i = 0; i < 256; ++i )
		{
			g_ShaderCache->release( buffer( '(', g_DebugShaderColours[i].x(), ' ', g_DebugShaderColours[i].y(), ' ', g_DebugShaderColours[i].z(), ')' ) );
		}
#endif
	}

	GlobalShaderSystem().detach( *g_ShaderCache );
	GlobalTexturesCache().detach( *g_ShaderCache );
	delete g_ShaderCache;
}

ShaderCache* GetShaderCache(){
	return g_ShaderCache;
}

/// \brief Sets the state of \p context to \p self, as far as \p globalstate allows.
/// \return the flags of \p self that are in effect.
unsigned int OpenGLState_apply( const OpenGLState& self, gfx::DrawContext& context, unsigned int globalstate ){
	count_state();

	if ( self.m_state & RENDER_OVERRIDE ) {
		globalstate |= RENDER_FILL;
	}
	if ( self.m_state & RENDER_TEXT ) {
		globalstate |= RENDER_TEXTURE | RENDER_BLEND | RENDER_FILL | RENDER_TEXT;
	}

	const unsigned int state = self.m_state & globalstate;
	const auto enabled = [state]( unsigned int flag ){
		return ( state & flag ) != 0;
	};
	gfx::State& s = context.state;

	s.program = enabled( RENDER_PROGRAM ) ? self.m_program : gfx::Program::Fixed;

	s.fill = enabled( RENDER_FILL );

	s.offsetFill = enabled( RENDER_OFFSETFILL );
	s.offsetFactor = s.offsetFill ? c_polygonOffsetDecalFactor : c_polygonOffsetDefaultFactor;
	s.offsetUnits = s.offsetFill ? c_polygonOffsetDecalUnits : c_polygonOffsetDefaultUnits;
	s.offsetLine = enabled( RENDER_OFFSETLINE );

	s.lighting = enabled( RENDER_LIGHTING );
	s.normalize = enabled( RENDER_SCALED );
	s.smooth = enabled( RENDER_SMOOTH );
	s.cull = enabled( RENDER_CULLFACE );
	s.colourArray = enabled( RENDER_COLOURARRAY );
	s.colourWrite = enabled( RENDER_COLOURWRITE );

	s.blend = enabled( RENDER_BLEND );
	s.blendSrc = self.m_blend_src;
	s.blendDst = self.m_blend_dst;

	s.depthTest = enabled( RENDER_DEPTHTEST );
	s.depthWrite = enabled( RENDER_DEPTHWRITE );
	s.depthCompare = self.m_depthfunc;

	s.alphaTest = enabled( RENDER_ALPHATEST );
	s.alphaCompare = self.m_alphafunc;
	s.alphaReference = self.m_alpharef;

	s.lineStipple = enabled( RENDER_LINESTIPPLE ) ? self.m_linestipple_pattern : 0xFFFF;
	s.lineStippleFactor = self.m_linestipple_factor;
	s.polygonStipple = enabled( RENDER_POLYGONSTIPPLE );

	s.fog = enabled( RENDER_FOG );
	s.fogParameters = self.m_fog;

	s.texture = enabled( RENDER_TEXTURE ) ? self.m_texture : 0;
	if ( s.program == gfx::Program::Skybox ) {
		s.textures[0] = self.m_textureSkyBox;
	}
	else{
		s.textures[0] = self.m_texture;
		s.textures[1] = self.m_texture1;
		s.textures[2] = self.m_texture2;
		s.textures[3] = self.m_texture3;
		s.textures[4] = self.m_texture4;
		s.textures[5] = self.m_texture5;
		s.textures[6] = self.m_texture6;
		s.textures[7] = self.m_texture7;
	}

	// filled states keep the sizes of the previous one
	if ( !s.fill ) {
		s.lineWidth = self.m_linewidth;
		s.pointSize = self.m_pointsize;
	}

	context.colour = enabled( RENDER_TEXTURE )
		? gfx::Colour( 1, 1, 1, self.m_colour[3] )
		: gfx::Colour( self.m_colour );

	return state;
}

void Renderables_flush( OpenGLStateBucket::Renderables& renderables, const OpenGLState& self, gfx::DrawContext& context, unsigned int state, unsigned int globalstate, const Vector3& viewer ){
	const Matrix4* transform = 0;
	const bool textured = ( globalstate & state & RENDER_TEXTURE ) != 0;
	Vector3 lastColour( -1, -1, -1 );

	const gfx::MatrixScope matrixScope( context );
	if ( state & RENDER_TEXT ) { // pixels, starting at the center
		context.ortho( 0, context.width(), 0, context.height(), -100, 100 );
		matrix4_translate_by_vec3( context.projection, Vector3( context.width() / 2.f, context.height() / 2.f, 0 ) );
		context.modelview = g_matrix4_identity;
	}
	const Matrix4 modelview = context.modelview;

	if ( context.state.program == gfx::Program::Skybox ) {
		gfx::ProgramParameters parameters;
		parameters.viewer = viewer;
		context.setProgramParameters( parameters );
	}

	for ( const auto& rend : renderables )
	{
		if ( !transform || ( transform != rend.m_transform && !matrix4_affine_equal( *transform, *rend.m_transform ) ) ) {
			count_transform();
			transform = rend.m_transform;
			context.modelview = matrix4_multiplied_by_matrix4( modelview, *transform );
			context.state.frontClockwise = context.state.cull && matrix4_handedness( *transform ) == MATRIX4_RIGHTHANDED;
		}

		count_prim();

		if ( context.state.program != gfx::Program::Fixed && rend.m_light != 0 ) {
			const IShader& lightShader = static_cast<OpenGLShader*>( rend.m_light->getShader() )->getShader();
			if ( lightShader.firstLayer() != 0 ) {
				context.state.textures[3] = lightShader.firstLayer()->texture()->texture_number;
				context.state.textures[4] = lightShader.lightFalloffImage() != 0
				                            ? lightShader.lightFalloffImage()->texture_number
				                            : static_cast<OpenGLShader*>( g_defaultPointLight )->getShader().lightFalloffImage()->texture_number;

				AABB lightBounds( rend.m_light->aabb() );

				Matrix4 world2light( g_matrix4_identity );

				if ( rend.m_light->isProjected() ) {
					world2light = rend.m_light->projection();
					matrix4_multiply_by_matrix4( world2light, matrix4_transposed( rend.m_light->rotation() ) );
					matrix4_translate_by_vec3( world2light, vector3_negated( lightBounds.origin ) ); // world->lightBounds
				}
				if ( !rend.m_light->isProjected() ) {
					matrix4_translate_by_vec3( world2light, Vector3( 0.5f, 0.5f, 0.5f ) );
					matrix4_scale_by_vec3( world2light, Vector3( 0.5f, 0.5f, 0.5f ) );
					matrix4_scale_by_vec3( world2light, Vector3( 1.0f / lightBounds.extents.x(), 1.0f / lightBounds.extents.y(), 1.0f / lightBounds.extents.z() ) );
					matrix4_multiply_by_matrix4( world2light, matrix4_transposed( rend.m_light->rotation() ) );
					matrix4_translate_by_vec3( world2light, vector3_negated( lightBounds.origin ) ); // world->lightBounds
				}

				context.setProgramParameters( { viewer, *rend.m_transform, lightBounds.origin + rend.m_light->offset(), rend.m_light->colour(), world2light } );
			}
		}

		Vector3 colour = textured
			? Vector3( 1, 1, 1 )
			: self.m_colour.vec3();
		if ( rend.m_tinted ) {
			colour[0] *= rend.m_tint[0];
			colour[1] *= rend.m_tint[1];
			colour[2] *= rend.m_tint[2];
		}
		if ( colour != lastColour ) {
			context.colour = gfx::Colour( colour, self.m_colour[3] );
			lastColour = colour;
		}

		rend.m_renderable->render( context, state );
	}
	renderables.clear();
}

void OpenGLStateBucket::render( gfx::DrawContext& context, unsigned int globalstate, const Vector3& viewer ){
	if ( ( globalstate & m_state.m_state & RENDER_SCREEN ) != 0 ) {
		OpenGLState_apply( m_state, context, globalstate );

		const gfx::MatrixScope matrixScope( context );
		context.projection = g_matrix4_identity;
		context.modelview = g_matrix4_identity;

		context.begin( gfx::Primitive::Quads );
		context.vertex( -1, -1 );
		context.vertex( 1, -1 );
		context.vertex( 1, 1 );
		context.vertex( -1, 1 );
		context.end();
	}
	else if ( !m_renderables.empty() ) {
		const unsigned int state = OpenGLState_apply( m_state, context, globalstate );
		Renderables_flush( m_renderables, m_state, context, state, globalstate, viewer );
	}
}


class OpenGLStateMap : public OpenGLStateLibrary
{
	typedef std::map<CopiedString, OpenGLState> States;
	States m_states;
public:
	~OpenGLStateMap(){
		ASSERT_MESSAGE( m_states.empty(), "OpenGLStateMap::~OpenGLStateMap: not empty" );
	}

	typedef States::iterator iterator;
	iterator begin(){
		return m_states.begin();
	}
	iterator end(){
		return m_states.end();
	}

	void getDefaultState( OpenGLState& state ) const override {
		OpenGLState_constructDefault( state );
	}

	void insert( const char* name, const OpenGLState& state ) override {
		bool inserted = m_states.insert( States::value_type( name, state ) ).second;
		ASSERT_MESSAGE( inserted, "OpenGLStateMap::insert: " << name << " already exists" );
	}
	void erase( const char* name ) override {
		std::size_t count = m_states.erase( name );
		ASSERT_MESSAGE( count == 1, "OpenGLStateMap::erase: " << name << " does not exist" );
	}

	iterator find( const char* name ){
		return m_states.find( name );
	}
};

OpenGLStateMap* g_openglStates = 0;

inline gfx::Blend convertBlendFactor( BlendFactor factor ){
	switch ( factor )
	{
	case BLEND_ZERO:
		return gfx::Blend::Zero;
	case BLEND_ONE:
		return gfx::Blend::One;
	case BLEND_SRC_COLOUR:
		return gfx::Blend::SrcColour;
	case BLEND_ONE_MINUS_SRC_COLOUR:
		return gfx::Blend::OneMinusSrcColour;
	case BLEND_SRC_ALPHA:
		return gfx::Blend::SrcAlpha;
	case BLEND_ONE_MINUS_SRC_ALPHA:
		return gfx::Blend::OneMinusSrcAlpha;
	case BLEND_DST_COLOUR:
		return gfx::Blend::DstColour;
	case BLEND_ONE_MINUS_DST_COLOUR:
		return gfx::Blend::OneMinusDstColour;
	case BLEND_DST_ALPHA:
		return gfx::Blend::DstAlpha;
	case BLEND_ONE_MINUS_DST_ALPHA:
		return gfx::Blend::OneMinusDstAlpha;
	case BLEND_SRC_ALPHA_SATURATE:
		return gfx::Blend::SrcAlphaSaturate;
	}
	return gfx::Blend::Zero;
}

/// \todo Define special-case shaders in a data file.
void OpenGLShader::construct( const char* name ){
	OpenGLState& state = appendDefaultPass();
	switch ( name[0] )
	{
	case '{':	//add
		sscanf( name, "{%g %g %g}", &state.m_colour[0], &state.m_colour[1], &state.m_colour[2] );
		state.m_colour[3] = 1;
		state.m_state = RENDER_CULLFACE | RENDER_DEPTHTEST | RENDER_BLEND | RENDER_FILL | RENDER_COLOURWRITE /*| RENDER_DEPTHWRITE */| RENDER_LIGHTING;
		state.m_blend_src = gfx::Blend::One;
		state.m_blend_dst = gfx::Blend::One;
//		state.m_blend_src = gfx::Blend::DstColour;
//		state.m_blend_dst = gfx::Blend::SrcColour;
//		state.m_blend_src = gfx::Blend::DstColour;
//		state.m_blend_dst = gfx::Blend::One;
		state.m_sort = OpenGLState::eSortTranslucent;
		break;

	case '(':	//fill
		sscanf( name, "(%g %g %g)", &state.m_colour[0], &state.m_colour[1], &state.m_colour[2] );
		state.m_colour[3] = 1;
		state.m_state = RENDER_FILL | RENDER_LIGHTING | RENDER_DEPTHTEST | RENDER_CULLFACE | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
		state.m_sort = OpenGLState::eSortFullbright;
		break;

	case '[':	//blend
		sscanf( name, "[%g %g %g]", &state.m_colour[0], &state.m_colour[1], &state.m_colour[2] );
		state.m_colour[3] = 0.5f;
		state.m_state = RENDER_FILL | RENDER_LIGHTING | RENDER_DEPTHTEST | RENDER_CULLFACE | RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_BLEND;
		state.m_sort = OpenGLState::eSortTranslucent;
		break;

	case '<':	//wire
		sscanf( name, "<%g %g %g>", &state.m_colour[0], &state.m_colour[1], &state.m_colour[2] );
		state.m_colour[3] = 1;
		state.m_state = RENDER_DEPTHTEST | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
		state.m_sort = OpenGLState::eSortFullbright;
		state.m_depthfunc = gfx::Compare::Less;
		state.m_linewidth = 1;
		state.m_pointsize = 1;
		break;

	case '$':
		{
			OpenGLStateMap::iterator i = g_openglStates->find( name );
			if ( i != g_openglStates->end() ) {
				state = ( *i ).second;
				break;
			}
		}
		if ( string_equal( name + 1, "TEXT" ) ) {
			state.m_state = RENDER_CULLFACE | RENDER_COLOURWRITE | RENDER_FILL | RENDER_TEXTURE | RENDER_BLEND | RENDER_TEXT;
			state.m_sort = OpenGLState::eSortText;
		}
		else if ( string_equal( name + 1, "POINT" ) ) {
			state.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortControlFirst;
			state.m_pointsize = 6;
		}
		else if ( string_equal( name + 1, "DEEPPOINT" ) ) {
			state.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortControlFirst;
			state.m_pointsize = 6;
		}
		else if ( string_equal( name + 1, "SELPOINT" ) ) {
			state.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortControlFirst + 1;
			state.m_pointsize = 4;
		}
		else if ( string_equal( name + 1, "BIGPOINT" ) ) {
			state.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortGUI1 + 1;
			state.m_pointsize = 6;
		}
		else if ( string_equal( name + 1, "PIVOT" ) ) {
			state.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE | RENDER_DEPTHTEST | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortGUI1;
			state.m_linewidth = 2;
			state.m_depthfunc = gfx::Compare::LessEqual;

			OpenGLState& hiddenLine = appendDefaultPass();
			hiddenLine.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE | RENDER_DEPTHTEST | RENDER_LINESTIPPLE;
			hiddenLine.m_sort = OpenGLState::eSortGUI0;
			hiddenLine.m_linewidth = 2;
			hiddenLine.m_depthfunc = gfx::Compare::Greater;
		}
		else if ( string_equal( name + 1, "BLENDLINE" ) ) {
			state.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE | RENDER_BLEND;
			state.m_sort = OpenGLState::eSortGUI0 - 1;
			state.m_linewidth = 1;
		}
		else if ( string_equal( name + 1, "LATTICE" ) ) {
			state.m_colour = Vector4( 1, 0.5, 0, 1 );
			state.m_state = RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortControlFirst;
		}
		else if ( string_equal( name + 1, "WIREFRAME" ) ) {
			state.m_state = RENDER_DEPTHTEST | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortFullbright;
		}
		else if ( string_equal( name + 1, "TAG_LIGHT" ) ) {
			// Editor-only helper material tagging light origins inside
			// misc_models (see libs/modelshader.h). Drawn as a flat coloured
			// surface, like the point entity visuals.
			state.m_colour = Vector4( 1.0f, 0.8f, 0.2f, 1 );
			state.m_state = RENDER_FILL | RENDER_DEPTHTEST | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortFullbright;
		}
		else if ( string_equal( name + 1, "CAM_HIGHLIGHT" ) ) {
			state.m_colour = Vector4( g_camwindow_globals.color_selbrushes3d, 0.3f );
			state.m_state = RENDER_FILL | RENDER_DEPTHTEST | RENDER_CULLFACE | RENDER_BLEND | RENDER_COLOURWRITE/* | RENDER_DEPTHWRITE*/;
			state.m_sort = OpenGLState::eSortHighlight;
			state.m_depthfunc = gfx::Compare::LessEqual;
		}
		else if ( string_equal( name + 1, "CAM_OVERLAY" ) ) {
#if 0
			state.m_state = RENDER_CULLFACE | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortOverlayFirst;
#else
			state.m_state = RENDER_CULLFACE | RENDER_DEPTHTEST | RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_OFFSETLINE;
			state.m_sort = OpenGLState::eSortOverlayFirst + 1;
			state.m_depthfunc = gfx::Compare::LessEqual;

			OpenGLState& hiddenLine = appendDefaultPass();
			hiddenLine.m_colour = Vector4( 0.75, 0.75, 0.75, 1 );
			hiddenLine.m_state = RENDER_CULLFACE | RENDER_DEPTHTEST | RENDER_COLOURWRITE | RENDER_OFFSETLINE | RENDER_LINESTIPPLE;
			hiddenLine.m_sort = OpenGLState::eSortOverlayFirst;
			hiddenLine.m_depthfunc = gfx::Compare::Greater;
			hiddenLine.m_linestipple_factor = 2;
#endif
		}
		else if ( string_equal( name + 1, "CAM_WIRE" ) ) {
			state.m_state = RENDER_CULLFACE | RENDER_DEPTHTEST | RENDER_COLOURWRITE;// | RENDER_OFFSETLINE;
			state.m_colour = Vector4( 0.75, 0.75, 0.75, 1 );
			state.m_linewidth = 0.5;
			state.m_sort = OpenGLState::eSortOverlayFirst + 1;
			state.m_depthfunc = gfx::Compare::LessEqual;
		}
		else if ( string_equal( name + 1, "CAM_FACEWIRE" ) ) {
			state.m_colour = Vector4( g_camwindow_globals.color_selbrushes3d, 1 );
			state.m_state = RENDER_CULLFACE | RENDER_DEPTHTEST | RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_OFFSETLINE;
			state.m_sort = OpenGLState::eSortOverlayFirst + 2;
			state.m_depthfunc = gfx::Compare::LessEqual;

			OpenGLState& hiddenLine = appendDefaultPass();
			hiddenLine.m_colour = Vector4( g_camwindow_globals.color_selbrushes3d, 1 );
			hiddenLine.m_state = RENDER_CULLFACE | RENDER_DEPTHTEST | RENDER_COLOURWRITE | RENDER_OFFSETLINE | RENDER_LINESTIPPLE;
			hiddenLine.m_sort = OpenGLState::eSortOverlayFirst + 1;
			hiddenLine.m_depthfunc = gfx::Compare::Greater;
			hiddenLine.m_linestipple_factor = 2;
		}
		else if ( string_equal( name + 1, "CAM_WORKZONE" ) ) {
			state.m_state = RENDER_DEPTHTEST | RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_BLEND | RENDER_COLOURARRAY | RENDER_OFFSETLINE | RENDER_SMOOTH;
			state.m_sort = OpenGLState::eSortOverlayFirst + 3;
			state.m_depthfunc = gfx::Compare::LessEqual;
		}
		else if ( string_equal( name + 1, "XY_OVERLAY" ) ) {
			state.m_colour = Vector4( g_xywindow_globals.color_selbrushes, 1 );
			state.m_state = RENDER_COLOURWRITE | RENDER_LINESTIPPLE;
			state.m_sort = OpenGLState::eSortOverlayFirst;
			state.m_linewidth = 2;
			state.m_linestipple_factor = 3;
		}
		else if ( string_equal( name + 1, "DEBUG_CLIPPED" ) ) {
			state.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortLast;
		}
		else if ( string_equal( name + 1, "POINTFILE" ) ) {
			state.m_colour = Vector4( 1, 0, 0, 1 );
			state.m_state = RENDER_DEPTHTEST | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortFullbright;
			state.m_linewidth = 4;
		}
#if 0
		else if ( string_equal( name + 1, "LIGHT_SPHERE" ) ) {
			state.m_colour = Vector4( .15f * .95f, .15f * .95f, .15f * .95f, 1 );
			state.m_state = RENDER_CULLFACE | RENDER_DEPTHTEST | RENDER_BLEND | RENDER_FILL | RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_blend_src = gfx::Blend::One;
			state.m_blend_dst = gfx::Blend::One;
			state.m_sort = OpenGLState::eSortTranslucent;
		}
		else if ( string_equal( name + 1, "Q3MAP2_LIGHT_SPHERE" ) ) {
			state.m_colour = Vector4( .05f, .05f, .05f, 1 );
			state.m_state = RENDER_CULLFACE | RENDER_DEPTHTEST | RENDER_BLEND | RENDER_FILL;
			state.m_blend_src = gfx::Blend::One;
			state.m_blend_dst = gfx::Blend::One;
			state.m_sort = OpenGLState::eSortTranslucent;
		}
#endif // 0
		else if ( string_equal( name + 1, "PLANE_WIRE_OVERLAY" ) ) {
			state.m_colour = Vector4( 1, 1, 0, 1 );
			state.m_state = RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_DEPTHTEST | RENDER_OFFSETLINE;
			state.m_sort = OpenGLState::eSortGUI1;
			state.m_depthfunc = gfx::Compare::LessEqual;
			state.m_linewidth = 2;

			OpenGLState& hiddenLine = appendDefaultPass();
			hiddenLine.m_colour = state.m_colour;
			hiddenLine.m_state = RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_DEPTHTEST | RENDER_LINESTIPPLE;
			hiddenLine.m_sort = OpenGLState::eSortGUI0;
			hiddenLine.m_depthfunc = gfx::Compare::Greater;
			hiddenLine.m_linestipple_factor = 2;
		}
		else if ( string_equal( name + 1, "MANIP_PLANE_WIRE_OPAQUE" ) ) {
			state.m_colour = Vector4( 1, 1, 0, 1 );
			state.m_state = RENDER_COLOURWRITE;
			state.m_sort = OpenGLState::eSortGUI1;
			state.m_linewidth = 2;
		}
		else if ( string_equal( name + 1, "WIRE_OVERLAY" )
		    || string_equal( name + 1, "MANIP_WIRE_OVERLAY" ) ) {
			const bool manipWire = string_equal( name + 1, "MANIP_WIRE_OVERLAY" );
#if 0
			state.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_DEPTHTEST;
			state.m_sort = OpenGLState::eSortOverlayFirst;
#else
			state.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_DEPTHTEST;
			state.m_sort = OpenGLState::eSortGUI1;
			state.m_depthfunc = gfx::Compare::LessEqual;
			if( manipWire )
				state.m_linewidth = 2;

			OpenGLState& hiddenLine = appendDefaultPass();
			hiddenLine.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_DEPTHTEST | RENDER_LINESTIPPLE;
			hiddenLine.m_sort = OpenGLState::eSortGUI0;
			hiddenLine.m_depthfunc = gfx::Compare::Greater;
			if( manipWire )
				hiddenLine.m_linewidth = 2;
#endif
		}
		else if ( string_equal( name + 1, "MANIP_WIRE_OPAQUE" ) ) {
			state.m_state = RENDER_COLOURARRAY | RENDER_COLOURWRITE;
			state.m_sort = OpenGLState::eSortGUI1;
			state.m_linewidth = 2;
		}
		else if ( string_equal( name + 1, "FLATSHADE_OVERLAY" ) ) {
			state.m_state = RENDER_CULLFACE | RENDER_LIGHTING | RENDER_SMOOTH | RENDER_SCALED | RENDER_COLOURARRAY | RENDER_FILL | RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_DEPTHTEST | RENDER_OVERRIDE;
			state.m_sort = OpenGLState::eSortGUI1;
			state.m_depthfunc = gfx::Compare::LessEqual;

			OpenGLState& hiddenLine = appendDefaultPass();
			hiddenLine.m_state = RENDER_CULLFACE | RENDER_LIGHTING | RENDER_SMOOTH | RENDER_SCALED | RENDER_COLOURARRAY | RENDER_FILL | RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_DEPTHTEST | RENDER_OVERRIDE | RENDER_POLYGONSTIPPLE;
			hiddenLine.m_sort = OpenGLState::eSortGUI0;
			hiddenLine.m_depthfunc = gfx::Compare::Greater;
		}
		else if ( string_equal( name + 1, "MANIP_FILL_OPAQUE" ) ) {
			state.m_state = RENDER_CULLFACE | RENDER_LIGHTING | RENDER_SMOOTH | RENDER_SCALED | RENDER_COLOURARRAY | RENDER_FILL | RENDER_COLOURWRITE | RENDER_OVERRIDE;
			state.m_sort = OpenGLState::eSortGUI1;
		}
		else if ( string_equal( name + 1, "CLIPPER_OVERLAY" ) ) {
			state.m_colour = Vector4( g_xywindow_globals.color_clipper, 1 );
			state.m_state = RENDER_CULLFACE | RENDER_COLOURWRITE | RENDER_DEPTHWRITE | RENDER_FILL | RENDER_POLYGONSTIPPLE;
			state.m_sort = OpenGLState::eSortOverlayFirst;
		}
		else if ( string_equal( name + 1, "OVERBRIGHT" ) ) {
			const float lightScale = 2;
			state.m_colour = Vector4( Vector3( lightScale * 0.5f ), 0.5 );
			state.m_state = RENDER_FILL | RENDER_BLEND | RENDER_COLOURWRITE | RENDER_SCREEN;
			state.m_sort = OpenGLState::eSortOverbrighten;
			state.m_blend_src = gfx::Blend::DstColour;
			state.m_blend_dst = gfx::Blend::SrcColour;
		}
		else
		{
			// default to something recognisable.. =)
			ERROR_MESSAGE( "hardcoded renderstate not found" );
			state.m_colour = Vector4( 1, 0, 1, 1 );
			state.m_state = RENDER_COLOURWRITE | RENDER_DEPTHWRITE;
			state.m_sort = OpenGLState::eSortFirst;
		}
		break;
	default:
		// construction from IShader
		m_shader = QERApp_Shader_ForName( name );

		if ( g_ShaderCache->lightingEnabled() && m_shader->getBump() != 0 && m_shader->getBump()->texture_number != 0 ) { // is a bump shader
			state.m_state = RENDER_FILL | RENDER_CULLFACE | RENDER_TEXTURE | RENDER_DEPTHTEST | RENDER_DEPTHWRITE | RENDER_COLOURWRITE | RENDER_PROGRAM;
			state.m_colour = Vector4( 0, 0, 0, 1 );
			state.m_sort = OpenGLState::eSortOpaque;

			state.m_program = gfx::Program::DepthFill;

			OpenGLState& bumpPass = appendDefaultPass();
			bumpPass.m_texture = m_shader->getDiffuse()->texture_number;
			bumpPass.m_texture1 = m_shader->getBump()->texture_number;
			bumpPass.m_texture2 = m_shader->getSpecular()->texture_number;

			bumpPass.m_state = RENDER_BLEND | RENDER_FILL | RENDER_CULLFACE | RENDER_DEPTHTEST | RENDER_COLOURWRITE | RENDER_SMOOTH | RENDER_BUMP | RENDER_PROGRAM | RENDER_LIGHTING;

			bumpPass.m_program = gfx::Program::Bump;

			bumpPass.m_depthfunc = gfx::Compare::LessEqual;
			bumpPass.m_sort = OpenGLState::eSortMultiFirst;
			bumpPass.m_blend_src = gfx::Blend::One;
			bumpPass.m_blend_dst = gfx::Blend::One;
		}
		else if( m_shader->getSkyBox() != nullptr && m_shader->getSkyBox()->texture_number != 0 )
		{
			state.m_texture = m_shader->getTexture()->texture_number;
			state.m_textureSkyBox = m_shader->getSkyBox()->texture_number;

			state.m_state = RENDER_FILL | RENDER_CULLFACE | RENDER_TEXTURE | RENDER_DEPTHTEST | RENDER_DEPTHWRITE | RENDER_COLOURWRITE | RENDER_PROGRAM;
			state.m_colour = Vector4( m_shader->getTexture()->color, 1 );
			state.m_sort = OpenGLState::eSortFullbright;

			state.m_program = gfx::Program::Skybox;
		}
		else
		{
			state.m_texture = m_shader->getTexture()->texture_number;

			state.m_state = RENDER_FILL | RENDER_TEXTURE | RENDER_DEPTHTEST | RENDER_COLOURWRITE | RENDER_LIGHTING | RENDER_SMOOTH;
			if ( ( m_shader->getFlags() & QER_CULL ) != 0 ) {
				if ( m_shader->getCull() == IShader::eCullBack ) {
					state.m_state |= RENDER_CULLFACE;
				}
			}
			else
			{
				state.m_state |= RENDER_CULLFACE;
			}
			if ( ( m_shader->getFlags() & QER_ALPHATEST ) != 0 ) {
				state.m_state |= RENDER_ALPHATEST;
				IShader::EAlphaFunc alphafunc;
				m_shader->getAlphaFunc( &alphafunc, &state.m_alpharef );
				switch ( alphafunc )
				{
				case IShader::eAlways:
					state.m_alphafunc = gfx::Compare::Always;
					break;
				case IShader::eEqual:
					state.m_alphafunc = gfx::Compare::Equal;
					break;
				case IShader::eLess:
					state.m_alphafunc = gfx::Compare::Less;
					break;
				case IShader::eGreater:
					state.m_alphafunc = gfx::Compare::Greater;
					break;
				case IShader::eLEqual:
					state.m_alphafunc = gfx::Compare::LessEqual;
					break;
				case IShader::eGEqual:
					state.m_alphafunc = gfx::Compare::GreaterEqual;
					break;
				}
			}
			state.m_colour = Vector4( m_shader->getTexture()->color, 1 );

			if ( ( m_shader->getFlags() & QER_POLYGONOFFSET ) != 0 ) {
				state.m_state |= RENDER_OFFSETFILL;
			}

			if ( ( m_shader->getFlags() & QER_TRANS ) != 0 ) {
				state.m_state |= RENDER_BLEND;
				state.m_colour[3] = m_shader->getTrans();
				state.m_sort = OpenGLState::eSortTranslucent;
				BlendFunc blendFunc = m_shader->getBlendFunc();
				state.m_blend_src = convertBlendFactor( blendFunc.m_src );
				state.m_blend_dst = convertBlendFactor( blendFunc.m_dst );
				state.m_depthfunc = gfx::Compare::LessEqual;
//				if ( state.m_blend_src == gfx::Blend::SrcAlpha || state.m_blend_dst == gfx::Blend::SrcAlpha ) {
//					state.m_state |= RENDER_DEPTHWRITE;
//				}
			}
			else
			{
				state.m_state |= RENDER_DEPTHWRITE;
				state.m_sort = OpenGLState::eSortFullbright;
			}
		}
	}
}


#include "modulesystem/singletonmodule.h"
#include "modulesystem/moduleregistry.h"

class OpenGLStateLibraryAPI
{
	OpenGLStateMap m_stateMap;
public:
	typedef OpenGLStateLibrary Type;
	STRING_CONSTANT( Name, "*" );

	OpenGLStateLibraryAPI(){
		g_openglStates = &m_stateMap;
	}
	~OpenGLStateLibraryAPI(){
		g_openglStates = 0;
	}
	OpenGLStateLibrary* getTable(){
		return &m_stateMap;
	}
};

typedef SingletonModule<OpenGLStateLibraryAPI> OpenGLStateLibraryModule;
typedef Static<OpenGLStateLibraryModule> StaticOpenGLStateLibraryModule;
StaticRegisterModule staticRegisterOpenGLStateLibrary( StaticOpenGLStateLibraryModule::instance() );

class ShaderCacheDependencies : public GlobalShadersModuleRef, public GlobalTexturesModuleRef, public GlobalOpenGLStateLibraryModuleRef
{
public:
	ShaderCacheDependencies() :
		GlobalShadersModuleRef( GlobalRadiant().getRequiredGameDescriptionKeyValue( "shaders" ) ){
	}
};

class ShaderCacheAPI
{
	ShaderCache* m_shaderCache;
public:
	typedef ShaderCache Type;
	STRING_CONSTANT( Name, "*" );

	ShaderCacheAPI(){
		ShaderCache_Construct();

		m_shaderCache = GetShaderCache();
	}
	~ShaderCacheAPI(){
		ShaderCache_Destroy();
	}
	ShaderCache* getTable(){
		return m_shaderCache;
	}
};

typedef SingletonModule<ShaderCacheAPI, ShaderCacheDependencies> ShaderCacheModule;
typedef Static<ShaderCacheModule> StaticShaderCacheModule;
StaticRegisterModule staticRegisterShaderCache( StaticShaderCacheModule::instance() );
