#include "draw_gl.h"

#include "debugging/debugging.h"

#include "idraw.h"
#include "igl.h"
#include "qerplugin.h"
#include "qgl.h"

#include "container/array.h"
#include "gtkutil/glfont.h"
#include "os/file.h"
#include "stream/filestream.h"
#include "stream/stringstream.h"

using namespace gfx;

namespace
{
// GLSL programs

const GLuint c_attr_TexCoord0 = 1;
const GLuint c_attr_Tangent = 3;
const GLuint c_attr_Binormal = 4;

void printShaderLog( GLuint shader ){
	GLint log_length = 0;
	gl().glGetShaderiv( shader, GL_INFO_LOG_LENGTH, &log_length );

	Array<char> log( log_length );
	gl().glGetShaderInfoLog( shader, log_length, &log_length, log.data() );

	globalErrorStream() << StringRange( log.begin(), log_length ) << '\n';
}

void printProgramLog( GLuint program ){
	GLint log_length = 0;
	gl().glGetProgramiv( program, GL_INFO_LOG_LENGTH, &log_length );

	Array<char> log( log_length );
	gl().glGetProgramInfoLog( program, log_length, &log_length, log.data() );

	globalErrorStream() << StringRange( log.begin(), log_length ) << '\n';
}

void createShader( GLuint program, const char* filename, GLenum type ){
	GLuint shader = gl().glCreateShader( type );
	GlobalOpenGL_debugAssertNoErrors();

	// load shader
	{
		std::size_t size = file_size( filename );
		FileInputStream file( filename );
		ASSERT_MESSAGE( !file.failed(), "failed to open " << Quoted( filename ) );
		Array<GLchar> buffer( size );
		size = file.read( reinterpret_cast<StreamBase::byte_type*>( buffer.data() ), size );

		const GLchar* string = buffer.data();
		GLint length = GLint( size );
		gl().glShaderSource( shader, 1, &string, &length );
	}

	// compile shader
	{
		gl().glCompileShader( shader );

		GLint compiled = 0;
		gl().glGetShaderiv( shader, GL_COMPILE_STATUS, &compiled );

		if ( !compiled ) {
			printShaderLog( shader );
		}

		ASSERT_MESSAGE( compiled, "shader compile failed: " << Quoted( filename ) );
	}

	// attach shader
	gl().glAttachShader( program, shader );

	gl().glDeleteShader( shader );

	GlobalOpenGL_debugAssertNoErrors();
}

void GLSLProgram_link( GLuint program ){
	gl().glLinkProgram( program );

	GLint linked = false;
	gl().glGetProgramiv( program, GL_LINK_STATUS, &linked );

	if ( !linked ) {
		printProgramLog( program );
	}

	ASSERT_MESSAGE( linked, "program link failed" );
}

void GLSLProgram_validate( GLuint program ){
	gl().glValidateProgram( program );

	GLint validated = false;
	gl().glGetProgramiv( program, GL_VALIDATE_STATUS, &validated );

	if ( !validated ) {
		printProgramLog( program );
	}

#ifndef __APPLE__ // OS X fails validation when no framebuffer is bound yet, which is the case during creation
	ASSERT_MESSAGE( validated, "program validation failed" );
#endif
}

GLuint GLSLProgram_create( const char* vertexShader, const char* fragmentShader ){
	const GLuint program = gl().glCreateProgram();

	StringOutputStream filename( 256 );
	createShader( program, filename( GlobalRadiant().getAppPath(), vertexShader ), GL_VERTEX_SHADER );
	createShader( program, filename( GlobalRadiant().getAppPath(), fragmentShader ), GL_FRAGMENT_SHADER );
	return program;
}

class GLSLBumpProgram
{
	GLint u_view_origin;
	GLint u_light_origin;
	GLint u_light_color;
	GLint u_bump_scale;
	GLint u_specular_exponent;
public:
	GLuint m_program = 0;

	void create(){
		m_program = GLSLProgram_create( "gl/lighting_DBS_omni_vp.glsl", "gl/lighting_DBS_omni_fp.glsl" );

		gl().glBindAttribLocation( m_program, c_attr_TexCoord0, "attr_TexCoord0" );
		gl().glBindAttribLocation( m_program, c_attr_Tangent, "attr_Tangent" );
		gl().glBindAttribLocation( m_program, c_attr_Binormal, "attr_Binormal" );

		GLSLProgram_link( m_program );
		GLSLProgram_validate( m_program );

		gl().glUseProgram( m_program );

		gl().glUniform1i( gl().glGetUniformLocation( m_program, "u_diffusemap" ), 0 );
		gl().glUniform1i( gl().glGetUniformLocation( m_program, "u_bumpmap" ), 1 );
		gl().glUniform1i( gl().glGetUniformLocation( m_program, "u_specularmap" ), 2 );
		gl().glUniform1i( gl().glGetUniformLocation( m_program, "u_attenuationmap_xy" ), 3 );
		gl().glUniform1i( gl().glGetUniformLocation( m_program, "u_attenuationmap_z" ), 4 );

		u_view_origin = gl().glGetUniformLocation( m_program, "u_view_origin" );
		u_light_origin = gl().glGetUniformLocation( m_program, "u_light_origin" );
		u_light_color = gl().glGetUniformLocation( m_program, "u_light_color" );
		u_bump_scale = gl().glGetUniformLocation( m_program, "u_bump_scale" );
		u_specular_exponent = gl().glGetUniformLocation( m_program, "u_specular_exponent" );

		gl().glUseProgram( 0 );

		GlobalOpenGL_debugAssertNoErrors();
	}

	void setParameters( const ProgramParameters& parameters ){
		Matrix4 world2local( parameters.localToWorld );
		matrix4_affine_invert( world2local );

		Vector3 localLight( parameters.lightOrigin );
		matrix4_transform_point( world2local, localLight );

		Vector3 localViewer( parameters.viewer );
		matrix4_transform_point( world2local, localViewer );

		Matrix4 local2light( parameters.worldToLight );
		matrix4_multiply_by_matrix4( local2light, parameters.localToWorld ); // local->world->light

		gl().glUniform3f( u_view_origin, localViewer.x(), localViewer.y(), localViewer.z() );
		gl().glUniform3f( u_light_origin, localLight.x(), localLight.y(), localLight.z() );
		gl().glUniform3f( u_light_color, parameters.lightColour.x(), parameters.lightColour.y(), parameters.lightColour.z() );
		gl().glUniform1f( u_bump_scale, 1.f );
		gl().glUniform1f( u_specular_exponent, 32.f );

		gl().glActiveTexture( GL_TEXTURE3 );
		gl().glMatrixMode( GL_TEXTURE );
		gl().glLoadMatrixf( reinterpret_cast<const float*>( &local2light ) );
		gl().glMatrixMode( GL_MODELVIEW );
		gl().glActiveTexture( GL_TEXTURE0 );

		GlobalOpenGL_debugAssertNoErrors();
	}
};

class GLSLDepthFillProgram
{
public:
	GLuint m_program = 0;

	void create(){
		m_program = GLSLProgram_create( "gl/zfill_vp.glsl", "gl/zfill_fp.glsl" );
		GLSLProgram_link( m_program );
		GLSLProgram_validate( m_program );

		GlobalOpenGL_debugAssertNoErrors();
	}
};

class GLSLSkyboxProgram
{
	GLint u_view_origin;
public:
	GLuint m_program = 0;

	void create(){
		m_program = GLSLProgram_create( "gl/skybox_vp.glsl", "gl/skybox_fp.glsl" );
		GLSLProgram_link( m_program );
		GLSLProgram_validate( m_program );

		u_view_origin = gl().glGetUniformLocation( m_program, "u_view_origin" );

		GlobalOpenGL_debugAssertNoErrors();
	}

	void setParameters( const ProgramParameters& parameters ){
		gl().glUniform3f( u_view_origin, parameters.viewer.x(), parameters.viewer.y(), parameters.viewer.z() );

		GlobalOpenGL_debugAssertNoErrors();
	}
};

GLSLBumpProgram g_bumpGLSL;
GLSLDepthFillProgram g_depthFillGLSL;
GLSLSkyboxProgram g_skyboxGLSL;

/// \brief Creates the program on its first use.
template<typename GLSLProgram>
GLuint program_get( GLSLProgram& program ){
	if ( program.m_program == 0 ) {
		program.create();
	}
	return program.m_program;
}

template<typename GLSLProgram>
void program_destroy( GLSLProgram& program ){
	if ( program.m_program != 0 ) {
		gl().glDeleteProgram( program.m_program );
		program.m_program = 0;
	}
}


GLenum gl_primitive( Primitive primitive ){
	switch ( primitive )
	{
	case Primitive::Points:
		return GL_POINTS;
	case Primitive::Lines:
		return GL_LINES;
	case Primitive::LineLoop:
		return GL_LINE_LOOP;
	case Primitive::LineStrip:
		return GL_LINE_STRIP;
	case Primitive::Triangles:
		return GL_TRIANGLES;
	case Primitive::TriangleStrip:
		return GL_TRIANGLE_STRIP;
	case Primitive::TriangleFan:
		return GL_TRIANGLE_FAN;
	case Primitive::Quads:
		return GL_QUADS;
	case Primitive::QuadStrip:
		return GL_QUAD_STRIP;
	case Primitive::Polygon:
		return GL_POLYGON;
	}
	return GL_POINTS;
}

GLenum gl_compare( Compare compare ){
	switch ( compare )
	{
	case Compare::Never:
		return GL_NEVER;
	case Compare::Less:
		return GL_LESS;
	case Compare::Equal:
		return GL_EQUAL;
	case Compare::LessEqual:
		return GL_LEQUAL;
	case Compare::Greater:
		return GL_GREATER;
	case Compare::NotEqual:
		return GL_NOTEQUAL;
	case Compare::GreaterEqual:
		return GL_GEQUAL;
	case Compare::Always:
		return GL_ALWAYS;
	}
	return GL_ALWAYS;
}

GLenum gl_blend( Blend blend ){
	switch ( blend )
	{
	case Blend::Zero:
		return GL_ZERO;
	case Blend::One:
		return GL_ONE;
	case Blend::SrcColour:
		return GL_SRC_COLOR;
	case Blend::OneMinusSrcColour:
		return GL_ONE_MINUS_SRC_COLOR;
	case Blend::SrcAlpha:
		return GL_SRC_ALPHA;
	case Blend::OneMinusSrcAlpha:
		return GL_ONE_MINUS_SRC_ALPHA;
	case Blend::DstColour:
		return GL_DST_COLOR;
	case Blend::OneMinusDstColour:
		return GL_ONE_MINUS_DST_COLOR;
	case Blend::DstAlpha:
		return GL_DST_ALPHA;
	case Blend::OneMinusDstAlpha:
		return GL_ONE_MINUS_DST_ALPHA;
	case Blend::SrcAlphaSaturate:
		return GL_SRC_ALPHA_SATURATE;
	}
	return GL_ZERO;
}

GLenum gl_fog( Fog::Mode mode ){
	return mode == Fog::Linear ? GL_LINEAR : mode == Fog::Exp ? GL_EXP : GL_EXP2;
}

GLenum gl_type( const Attribute& attribute ){
	return attribute.type == Attribute::Double3 ? GL_DOUBLE : attribute.type == Attribute::UByte4 ? GL_UNSIGNED_BYTE : GL_FLOAT;
}

void gl_enable( GLenum capability, bool enabled ){
	if ( enabled ) {
		gl().glEnable( capability );
	}
	else{
		gl().glDisable( capability );
	}
}

void gl_enableClientState( GLenum array, bool enabled, bool& current ){
	if ( enabled != current ) {
		if ( enabled ) {
			gl().glEnableClientState( array );
		}
		else{
			gl().glDisableClientState( array );
		}
		current = enabled;
	}
}

unsigned int g_textureBindings = 0; // changes when the device binds textures behind the back of the contexts
}


GLDrawContext::GLDrawContext( int width, int height ) : m_width( width ), m_height( height ){
	gl().glViewport( 0, 0, width, height );
	gl().glDisable( GL_SCISSOR_TEST );
	gl().glCullFace( GL_BACK );
	{
		GLubyte pattern[128];
		for ( std::size_t i = 0; i < std::size( pattern ); ++i )
			pattern[i] = i / 4 % 2 == 0 ? 0xAA : 0x55;
		gl().glPolygonStipple( pattern );
	}
	gl().glColorMaterial( GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE );
	gl().glEnable( GL_LIGHT0 );
	gl().glHint( GL_FOG_HINT, GL_NICEST );

	for ( int unit = 7; unit >= 0; --unit )
	{
		gl().glActiveTexture( GL_TEXTURE0 + unit );
		gl().glClientActiveTexture( GL_TEXTURE0 + unit );
		gl().glDisable( GL_TEXTURE_2D );
		gl().glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	}
	gl().glTexEnvi( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );

	gl().glBindBuffer( GL_ARRAY_BUFFER, 0 );
	gl().glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, 0 );
	gl().glEnableClientState( GL_VERTEX_ARRAY );
	gl().glDisableClientState( GL_COLOR_ARRAY );
	gl().glDisableClientState( GL_NORMAL_ARRAY );
	gl().glDisableClientState( GL_EDGE_FLAG_ARRAY );
	gl().glEdgeFlag( GL_TRUE );
	gl().glDisableVertexAttribArray( c_attr_TexCoord0 );
	gl().glDisableVertexAttribArray( c_attr_Tangent );
	gl().glDisableVertexAttribArray( c_attr_Binormal );

	applyMatrices( true );
	applyState( true );

	GlobalOpenGL_debugAssertNoErrors();
}

void GLDrawContext::applyMatrices( bool force ){
	const auto equal = []( const Matrix4& a, const Matrix4& b ){
		return memcmp( &a, &b, sizeof( Matrix4 ) ) == 0;
	};
	if ( force || !equal( projection, m_appliedProjection ) ) {
		gl().glMatrixMode( GL_PROJECTION );
		gl().glLoadMatrixf( reinterpret_cast<const float*>( &projection ) );
		gl().glMatrixMode( GL_MODELVIEW );
		m_appliedProjection = projection;
	}
	if ( force || !equal( modelview, m_appliedModelview ) ) {
		gl().glMatrixMode( GL_MODELVIEW );
		gl().glLoadMatrixf( reinterpret_cast<const float*>( &modelview ) );
		m_appliedModelview = modelview;
	}
}

void GLDrawContext::applyState( bool force ){
	const State& a = m_appliedState;
	const State& s = state;

	if ( force || a.blend != s.blend ) {
		gl_enable( GL_BLEND, s.blend );
	}
	if ( force || a.blendSrc != s.blendSrc || a.blendDst != s.blendDst ) {
		gl().glBlendFunc( gl_blend( s.blendSrc ), gl_blend( s.blendDst ) );
	}

	if ( force || a.depthTest != s.depthTest ) {
		gl_enable( GL_DEPTH_TEST, s.depthTest );
	}
	if ( force || a.depthWrite != s.depthWrite ) {
		gl().glDepthMask( s.depthWrite );
	}
	if ( force || a.depthCompare != s.depthCompare ) {
		gl().glDepthFunc( gl_compare( s.depthCompare ) );
	}
	if ( force || a.colourWrite != s.colourWrite ) {
		gl().glColorMask( s.colourWrite, s.colourWrite, s.colourWrite, s.colourWrite );
	}

	if ( force || a.cull != s.cull ) {
		gl_enable( GL_CULL_FACE, s.cull );
	}
	if ( force || a.frontClockwise != s.frontClockwise ) {
		gl().glFrontFace( s.frontClockwise ? GL_CW : GL_CCW );
	}

	if ( force || a.fill != s.fill ) {
		gl().glPolygonMode( GL_FRONT_AND_BACK, s.fill ? GL_FILL : GL_LINE );
	}
	if ( force || a.smooth != s.smooth ) {
		gl().glShadeModel( s.smooth ? GL_SMOOTH : GL_FLAT );
	}
	if ( force || a.lighting != s.lighting ) {
		gl_enable( GL_LIGHTING, s.lighting );
		gl_enable( GL_COLOR_MATERIAL, s.lighting );
		gl_enable( GL_RESCALE_NORMAL, s.lighting );
	}
	if ( force || a.normalize != s.normalize ) {
		gl_enable( GL_NORMALIZE, s.normalize );
	}

	if ( force || a.alphaTest != s.alphaTest ) {
		gl_enable( GL_ALPHA_TEST, s.alphaTest );
	}
	if ( force || a.alphaCompare != s.alphaCompare || a.alphaReference != s.alphaReference ) {
		gl().glAlphaFunc( gl_compare( s.alphaCompare ), s.alphaReference );
	}

	if ( force || a.fog != s.fog ) {
		gl_enable( GL_FOG, s.fog );
	}
	if ( force || s.fog ) {
		const Fog& fog = s.fogParameters;
		gl().glFogi( GL_FOG_MODE, gl_fog( fog.mode ) );
		gl().glFogf( GL_FOG_DENSITY, fog.density );
		gl().glFogf( GL_FOG_START, fog.start );
		gl().glFogf( GL_FOG_END, fog.end );
		gl().glFogfv( GL_FOG_COLOR, vector4_to_array( fog.colour ) );
	}

	if ( force || a.lineStipple != s.lineStipple || a.lineStippleFactor != s.lineStippleFactor ) {
		gl_enable( GL_LINE_STIPPLE, s.lineStipple != 0xFFFF );
		gl().glLineStipple( s.lineStippleFactor, s.lineStipple );
	}
	if ( force || a.polygonStipple != s.polygonStipple ) {
		gl_enable( GL_POLYGON_STIPPLE, s.polygonStipple );
	}

	if ( force || a.offsetFill != s.offsetFill ) {
		gl_enable( GL_POLYGON_OFFSET_FILL, s.offsetFill );
	}
	if ( force || a.offsetLine != s.offsetLine ) {
		gl_enable( GL_POLYGON_OFFSET_LINE, s.offsetLine );
	}
	if ( force || a.offsetFactor != s.offsetFactor || a.offsetUnits != s.offsetUnits ) {
		gl().glPolygonOffset( s.offsetFactor, s.offsetUnits );
	}

	if ( force || a.lineWidth != s.lineWidth ) {
		gl().glLineWidth( s.lineWidth );
	}
	if ( force || a.pointSize != s.pointSize ) {
		gl().glPointSize( s.pointSize );
	}

	applyTextures( force );
	applyProgram( force );

	m_appliedState = state;

	GlobalOpenGL_debugAssertNoErrors();
}

void GLDrawContext::applyTextures( bool force ){
	const bool rebind = force || m_textureBindings != g_textureBindings || state.program != m_appliedState.program;
	m_textureBindings = g_textureBindings;

	if ( force || ( m_appliedState.texture != 0 ) != ( state.texture != 0 ) ) {
		gl_enable( GL_TEXTURE_2D, state.texture != 0 );
	}

	switch ( state.program )
	{
	case Program::Fixed:
	case Program::DepthFill:
		if ( rebind || m_appliedState.texture != state.texture ) {
			gl().glBindTexture( GL_TEXTURE_2D, state.texture );
		}
		break;
	case Program::Bump:
		for ( int unit = 4; unit >= 0; --unit )
		{
			if ( rebind || m_appliedState.textures[unit] != state.textures[unit] ) {
				gl().glActiveTexture( GL_TEXTURE0 + unit );
				gl().glBindTexture( GL_TEXTURE_2D, state.textures[unit] );
				if ( unit >= 3 ) { // light attenuation
					gl().glTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER );
					gl().glTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, unit == 3 ? GL_CLAMP_TO_BORDER : GL_CLAMP_TO_EDGE );
				}
			}
		}
		gl().glActiveTexture( GL_TEXTURE0 );
		break;
	case Program::Skybox:
		if ( rebind || m_appliedState.textures[0] != state.textures[0] ) {
			gl().glBindTexture( GL_TEXTURE_CUBE_MAP, state.textures[0] );
		}
		break;
	}
}

void GLDrawContext::applyProgram( bool force ){
	const bool changed = force || state.program != m_appliedState.program;
	if ( changed ) {
		GLuint program = 0;
		switch ( state.program )
		{
		case Program::Fixed:
			break;
		case Program::DepthFill:
			program = program_get( g_depthFillGLSL );
			break;
		case Program::Bump:
			program = program_get( g_bumpGLSL );
			break;
		case Program::Skybox:
			program = program_get( g_skyboxGLSL );
			break;
		}
		gl().glUseProgram( program );
	}
	if ( changed || m_parametersChanged ) {
		if ( state.program == Program::Bump ) {
			g_bumpGLSL.setParameters( m_parameters );
			m_parametersChanged = false;
		}
		else if ( state.program == Program::Skybox ) {
			g_skyboxGLSL.setParameters( m_parameters );
			m_parametersChanged = false;
		}
	}
}

void GLDrawContext::applyArrays( const Arrays& arrays ){
	gl().glVertexPointer( arrays.position.type == Attribute::Float2 ? 2 : 3, gl_type( arrays.position ), arrays.position.stride, arrays.position.data );

	const bool colourArray = state.colourArray && arrays.colour;
	gl_enableClientState( GL_COLOR_ARRAY, colourArray, m_colourArray );
	if ( colourArray ) {
		gl().glColorPointer( 4, GL_UNSIGNED_BYTE, arrays.colour.stride, arrays.colour.data );
		m_colourKnown = false;
	}
	else if ( !m_colourKnown || colour != m_appliedColour ) {
		gl().glColor4f( colour.r, colour.g, colour.b, colour.a );
		m_appliedColour = colour;
		m_colourKnown = true;
	}

	const bool program = state.program != Program::Fixed;

	const bool texcoordArray = ( state.texture != 0 || program ) && arrays.texcoord;
	gl_enableClientState( GL_TEXTURE_COORD_ARRAY, texcoordArray, m_texcoordArray );
	if ( texcoordArray ) {
		gl().glTexCoordPointer( 2, GL_FLOAT, arrays.texcoord.stride, arrays.texcoord.data );
	}
	else if ( state.texture != 0 ) {
		gl().glTexCoord2f( 0, 0 );
	}

	const bool normalArray = ( state.lighting || program ) && arrays.normal;
	gl_enableClientState( GL_NORMAL_ARRAY, normalArray, m_normalArray );
	if ( normalArray ) {
		gl().glNormalPointer( GL_FLOAT, arrays.normal.stride, arrays.normal.data );
	}
	else if ( state.lighting ) {
		gl().glNormal3f( 0, 0, 1 );
	}

	if ( state.program == Program::Bump ) {
		const auto attribute = []( GLuint index, const Attribute& array, int size ){
			if ( array ) {
				gl().glEnableVertexAttribArray( index );
				gl().glVertexAttribPointer( index, size, GL_FLOAT, GL_FALSE, array.stride, array.data );
			}
			else{
				gl().glDisableVertexAttribArray( index );
				gl().glVertexAttrib4f( index, 0, 0, 0, 1 );
			}
		};
		attribute( c_attr_TexCoord0, arrays.texcoord, 2 );
		attribute( c_attr_Tangent, arrays.tangent, 3 );
		attribute( c_attr_Binormal, arrays.bitangent, 3 );
	}
}

void GLDrawContext::apply( const Arrays& arrays ){
	if ( m_appliedState.program == Program::Bump && state.program != Program::Bump ) {
		gl().glDisableVertexAttribArray( c_attr_TexCoord0 );
		gl().glDisableVertexAttribArray( c_attr_Tangent );
		gl().glDisableVertexAttribArray( c_attr_Binormal );
	}
	applyMatrices();
	applyState();
	applyArrays( arrays );

	if ( arrays.edges != nullptr ) {
		gl().glEnableClientState( GL_EDGE_FLAG_ARRAY );
		gl().glEdgeFlagPointer( 0, arrays.edges );
	}
}

void GLDrawContext::clear( const Colour* colour, bool depth ){
	GLbitfield mask = 0;
	if ( colour != nullptr ) {
		gl().glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		m_appliedState.colourWrite = true;
		gl().glClearColor( colour->r, colour->g, colour->b, colour->a );
		mask |= GL_COLOR_BUFFER_BIT;
	}
	if ( depth ) {
		gl().glDepthMask( GL_TRUE );
		m_appliedState.depthWrite = true;
		mask |= GL_DEPTH_BUFFER_BIT;
	}
	gl().glClear( mask );
}

void GLDrawContext::draw( Primitive primitive, const Arrays& arrays, std::size_t first, std::size_t count ){
	if ( count != 0 ) {
		apply( arrays );
		gl().glDrawArrays( gl_primitive( primitive ), GLint( first ), GLsizei( count ) );
		if ( arrays.edges != nullptr ) {
			gl().glDisableClientState( GL_EDGE_FLAG_ARRAY );
			gl().glEdgeFlag( GL_TRUE );
		}
		GlobalOpenGL_debugAssertNoErrors();
	}
}

void GLDrawContext::drawIndexed( Primitive primitive, const Arrays& arrays, const uint32_t* indices, std::size_t count ){
	if ( count != 0 ) {
		apply( arrays );
		gl().glDrawElements( gl_primitive( primitive ), GLsizei( count ), GL_UNSIGNED_INT, indices );
		if ( arrays.edges != nullptr ) {
			gl().glDisableClientState( GL_EDGE_FLAG_ARRAY );
			gl().glEdgeFlag( GL_TRUE );
		}
		GlobalOpenGL_debugAssertNoErrors();
	}
}

void GLDrawContext::drawOcclusionPoints( const Attribute& position, std::size_t count, const Colour& visible, const Colour& occluded ){
	if ( count == 0 ) {
		return;
	}
	const State saved = state;

	Arrays arrays;
	arrays.position = position;
	std::vector<GLuint> queries( count );
	gl().glGenQueries( GLsizei( count ), queries.data() );

	state.depthTest = true;
	state.depthCompare = Compare::LessEqual;
	state.depthWrite = false;
	state.colourWrite = false;
	state.colourArray = false;
	for ( std::size_t i = 0; i < count; ++i )
	{
		gl().glBeginQuery( GL_SAMPLES_PASSED, queries[i] );
		draw( Primitive::Points, arrays, i, 1 );
		gl().glEndQuery( GL_SAMPLES_PASSED );
	}

	struct Bytes
	{
		uint8_t rgba[4];
	};
	const auto bytes = []( const Colour& colour ){
		return Bytes{ { uint8_t( colour.r * 255 + .5f ), uint8_t( colour.g * 255 + .5f ), uint8_t( colour.b * 255 + .5f ), uint8_t( colour.a * 255 + .5f ) } };
	};
	std::vector<Bytes> colours( count );
	for ( std::size_t i = 0; i < count; ++i )
	{
		GLuint samples = 0;
		gl().glGetQueryObjectuiv( queries[i], GL_QUERY_RESULT, &samples );
		colours[i] = bytes( samples == 0 ? occluded : visible );
	}
	gl().glDeleteQueries( GLsizei( count ), queries.data() );

	state = saved;
	state.depthTest = false;
	state.colourArray = true;
	arrays.colour = { colours.data(), sizeof( Bytes ), Attribute::UByte4 };
	draw( Primitive::Points, arrays, 0, count );

	state = saved;
}

void GLDrawContext::setLight( const Vector3& direction, const Colour& ambient, const Colour& diffuse ){
	applyMatrices();
	const GLfloat position[4] = { GLfloat( direction[0] ), GLfloat( direction[1] ), GLfloat( direction[2] ), 0 };
	gl().glLightfv( GL_LIGHT0, GL_POSITION, position );
	gl().glLightfv( GL_LIGHT0, GL_AMBIENT, &ambient.r );
	gl().glLightfv( GL_LIGHT0, GL_DIFFUSE, &diffuse.r );
}

void GLDrawContext::setProgramParameters( const ProgramParameters& parameters ){
	m_parameters = parameters;
	m_parametersChanged = true;
}

void GLDrawContext::drawText( const Vector3& position, const char* text ){
	const State saved = state;
	state = State();
	const float point[3] = { position[0], position[1], position[2] };
	Arrays arrays;
	arrays.position = { point, sizeof( point ), Attribute::Float3 };
	apply( arrays );

	gl().glRasterPos3fv( point );
	GlobalOpenGL().m_font->printString( text );
	++g_textureBindings; // has bound the texture of the font

	state = saved;
}


class GLDrawDevice final : public DrawDevice
{
	static GLint internalFormat( Compression compression ){
		switch ( compression )
		{
		case Compression::None:
			return GL_RGBA;
		case Compression::Generic:
			return GL_COMPRESSED_RGBA_ARB;
		case Compression::DXT1:
			return GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
		case Compression::DXT3:
			return GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
		case Compression::DXT5:
			return GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
		}
		return GL_RGBA;
	}
	static void setFilterParameters( GLenum target, Filter filter ){
		GLint min = GL_NEAREST;
		GLint mag = GL_NEAREST;
		switch ( filter )
		{
		case Filter::Nearest:
			break;
		case Filter::NearestMipmapNearest:
			min = GL_NEAREST_MIPMAP_NEAREST;
			break;
		case Filter::NearestMipmapLinear:
			min = GL_NEAREST_MIPMAP_LINEAR;
			break;
		case Filter::Linear:
			min = mag = GL_LINEAR;
			break;
		case Filter::LinearMipmapNearest:
			min = GL_LINEAR_MIPMAP_NEAREST;
			mag = GL_LINEAR;
			break;
		case Filter::LinearMipmapLinear:
			min = GL_LINEAR_MIPMAP_LINEAR;
			mag = GL_LINEAR;
			break;
		}
		gl().glTexParameteri( target, GL_TEXTURE_MIN_FILTER, min );
		gl().glTexParameteri( target, GL_TEXTURE_MAG_FILTER, mag );
	}
	static void setAnisotropyParameter( bool anisotropic ){
		const float maxAniso = QGL_maxTextureAnisotropy();
		if ( maxAniso > 1 ) {
			gl().glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, anisotropic ? maxAniso : 1.f );
		}
	}
	static void createCube( const TextureDesc& desc ){
		const GLenum target = GL_TEXTURE_CUBE_MAP;
		gl().glTexParameteri( target, GL_GENERATE_MIPMAP, GL_FALSE );
		gl().glTexParameteri( target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		gl().glTexParameteri( target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		gl().glTexParameteri( target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE );
		setFilterParameters( target, Filter::Linear );
		gl().glTexParameteri( target, GL_TEXTURE_BASE_LEVEL, 0 );
		gl().glTexParameteri( target, GL_TEXTURE_MAX_LEVEL, 0 ); // this or mipmaps are required for samplerCube to work
		for ( int i = 0; i < 6; ++i )
		{
			gl().glTexImage2D( GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, internalFormat( desc.compression ), desc.width, desc.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, desc.faces[i] );
		}
	}
	static void create2D( const TextureDesc& desc ){
		const GLenum target = GL_TEXTURE_2D;
		setFilterParameters( target, desc.filter );
		setAnisotropyParameter( desc.anisotropic );
		const GLint wrap = desc.clamp ? GL_CLAMP_TO_EDGE : GL_REPEAT;
		gl().glTexParameteri( target, GL_TEXTURE_WRAP_S, wrap );
		gl().glTexParameteri( target, GL_TEXTURE_WRAP_T, wrap );
		gl().glTexParameteri( target, GL_GENERATE_MIPMAP, desc.mipmaps );
		gl().glTexImage2D( target, 0, internalFormat( desc.compression ), desc.width, desc.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, desc.pixels );
		gl().glTexParameteri( target, GL_TEXTURE_BASE_LEVEL, desc.firstMip );
		if ( !desc.mipmaps ) {
			gl().glTexParameteri( target, GL_TEXTURE_MAX_LEVEL, 0 );
		}
	}
public:
	TextureId createTexture( const TextureDesc& desc ) override {
		GLuint texture = 0;
		gl().glGenTextures( 1, &texture );
		if ( texture != 0 ) {
			const bool cube = desc.faces[0] != nullptr;
			const GLenum target = cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
			gl().glBindTexture( target, texture );
			if ( cube ) {
				createCube( desc );
			}
			else{
				create2D( desc );
			}
			gl().glBindTexture( target, 0 );
			++g_textureBindings;
			GlobalOpenGL_debugAssertNoErrors();
		}
		return texture;
	}
	void destroyTexture( TextureId texture ) override {
		if ( GlobalOpenGL().contextValid && texture != 0 ) {
			gl().glDeleteTextures( 1, &texture );
			++g_textureBindings;
			GlobalOpenGL_debugAssertNoErrors();
		}
	}
	void setFilter( TextureId texture, Filter filter, bool anisotropic ) override {
		gl().glBindTexture( GL_TEXTURE_2D, texture );
		setFilterParameters( GL_TEXTURE_2D, filter );
		setAnisotropyParameter( anisotropic );
		gl().glBindTexture( GL_TEXTURE_2D, 0 );
		++g_textureBindings;
	}
	uint32_t maxTextureSize() const override {
		GLint size = 0;
		gl().glGetIntegerv( GL_MAX_TEXTURE_SIZE, &size );
		return size > 0 ? size : 1024;
	}
	bool supportsCompression( Compression compression ) const override {
		switch ( compression )
		{
		case Compression::None:
			return true;
		case Compression::Generic:
			return GlobalOpenGL().ARB_texture_compression();
		default:
			return GlobalOpenGL().EXT_texture_compression_s3tc();
		}
	}

	int fontHeight() const override {
		return GlobalOpenGL().m_font->getPixelHeight();
	}
	int fontAscent() const override {
		return GlobalOpenGL().m_font->getPixelAscent();
	}
	int fontDescent() const override {
		return GlobalOpenGL().m_font->getPixelDescent();
	}
	int textWidth( const char* text ) const override {
		return GlobalOpenGL().m_font->getPixelWidth( text );
	}

	TextureId createLabel( const char* text, const Colour& colour, unsigned int& width, unsigned int& height ) override {
		GLuint texture = 0;
		gl().glGenTextures( 1, &texture );
		if ( texture != 0 ) {
			const unsigned char rgb[3] = { static_cast<unsigned char>( colour.r * 255.f ),
			                               static_cast<unsigned char>( colour.g * 255.f ),
			                               static_cast<unsigned char>( colour.b * 255.f ) };
			GlobalOpenGL().m_font->renderString( text, texture, rgb, width, height );
			++g_textureBindings;
		}
		return texture;
	}
};


DrawGLInfo DrawGL_getInfo(){
	const auto string = []( GLenum name ){
		return reinterpret_cast<const char*>( gl().glGetString( name ) );
	};
	return { string( GL_VENDOR ), string( GL_RENDERER ), string( GL_VERSION ), string( GL_EXTENSIONS ) };
}

void DrawGL_sharedContextCreated(){
	const DrawGLInfo info = DrawGL_getInfo();
	globalOutputStream() << "GL_VENDOR: " << info.vendor << '\n';
	globalOutputStream() << "GL_RENDERER: " << info.renderer << '\n';
	globalOutputStream() << "GL_VERSION: " << info.version << '\n';
	globalOutputStream() << "GL_EXTENSIONS: " << info.extensions << '\n';

	QGL_sharedContextCreated( GlobalOpenGL() );
	GlobalOpenGL().m_font = nullptr; // the one of a previous context is gone with it
}

void DrawGL_sharedContextDestroyed(){
	program_destroy( g_bumpGLSL );
	program_destroy( g_depthFillGLSL );
	program_destroy( g_skyboxGLSL );

	QGL_sharedContextDestroyed( GlobalOpenGL() );
}

void DrawGL_setFont( const char* family, int size ){
	delete GlobalOpenGL().m_font;
	GlobalOpenGL().m_font = glfont_create( family, size, GlobalRadiant().getAppPath() );
}


#include "modulesystem/singletonmodule.h"
#include "modulesystem/moduleregistry.h"

class DrawGLDependencies : public GlobalOpenGLModuleRef
{
};

class DrawGLAPI
{
	GLDrawDevice m_device;
	DrawModule m_module;
public:
	typedef DrawModule Type;
	STRING_CONSTANT( Name, "*" );

	DrawGLAPI(){
		m_module.device = &m_device;
	}
	DrawModule* getTable(){
		return &m_module;
	}
};

typedef SingletonModule<DrawGLAPI, DrawGLDependencies> DrawGLModule;
typedef Static<DrawGLModule> StaticDrawGLModule;
StaticRegisterModule staticRegisterDrawGL( StaticDrawGLModule::instance() );
