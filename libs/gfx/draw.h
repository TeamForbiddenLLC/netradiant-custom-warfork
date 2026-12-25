#pragma once

/// \file
/// \brief Drawing interface of the editor and its modules. Knows neither OpenGL nor RI.
///
/// Conventions are those of OpenGL, which all callers were written for:
/// - Clip space depth is -1..1. Implementations for other APIs convert it.
/// - Viewport and window coordinates start at the bottom left. Texture coordinate t = 0 is the first row of the pixels.
/// - Matrices are column major (math/matrix.h).
///
/// Everything is virtual or inline, so modules (shared libraries) can use it without linking to libgfx.

#include "math/matrix.h"
#include "math/vector.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace gfx
{
enum class Primitive : uint8_t
{
	Points,
	Lines,
	LineLoop,
	LineStrip,
	Triangles,
	TriangleStrip,
	TriangleFan,
	Quads,
	QuadStrip,
	Polygon,
};

enum class Compare : uint8_t
{
	Never,
	Less,
	Equal,
	LessEqual,
	Greater,
	NotEqual,
	GreaterEqual,
	Always,
};

enum class Blend : uint8_t
{
	Zero,
	One,
	SrcColour,
	OneMinusSrcColour,
	SrcAlpha,
	OneMinusSrcAlpha,
	DstColour,
	OneMinusDstColour,
	DstAlpha,
	OneMinusDstAlpha,
	SrcAlphaSaturate,
};

enum class Program : uint8_t
{
	Fixed, // the fixed function pipeline
	DepthFill,
	Bump,
	Skybox,
};

typedef uint32_t TextureId; // 0 is no texture

struct Colour
{
	float r = 1, g = 1, b = 1, a = 1;

	Colour() = default;
	Colour( float r_, float g_, float b_, float a_ = 1 ) : r( r_ ), g( g_ ), b( b_ ), a( a_ ){
	}
	explicit Colour( const Vector3& rgb, float alpha = 1 ) : r( rgb[0] ), g( rgb[1] ), b( rgb[2] ), a( alpha ){
	}
	explicit Colour( const Vector4& rgba ) : r( rgba[0] ), g( rgba[1] ), b( rgba[2] ), a( rgba[3] ){
	}
	static Colour bytes( const uint8_t* rgb, uint8_t alpha = 255 ){
		return Colour( rgb[0] / 255.f, rgb[1] / 255.f, rgb[2] / 255.f, alpha / 255.f );
	}
	bool operator==( const Colour& ) const = default;
};

struct Fog
{
	enum Mode : uint8_t { Linear, Exp, Exp2 };
	Mode mode = Exp;
	float density = 0, start = 0, end = 0;
	Vector4 colour{ 1, 1, 1, 1 };
};

/// \brief Everything that affects drawing, except matrices and the current colour.
/// It is plain data: set the members of DrawContext::state and they apply to the following draws.
struct State
{
	bool blend = false;
	Blend blendSrc = Blend::SrcAlpha;
	Blend blendDst = Blend::OneMinusSrcAlpha;

	bool depthTest = false;
	bool depthWrite = false;
	Compare depthCompare = Compare::Less;
	bool colourWrite = true;

	bool cull = false; // back faces
	bool frontClockwise = false;

	bool fill = true; // false: triangles, quads and polygons are drawn as their outlines, without inner diagonals
	bool smooth = true; // false: flat shading, with the colour of the last vertex of each primitive
	bool colourArray = false; // use Arrays::colour in place of the current colour
	bool lighting = false; // directional light, see DrawContext::setLight(); needs normals
	bool normalize = false; // normals

	TextureId texture = 0; // modulates the colour; 0: not textured
	TextureId textures[8]{}; // of programs other than Fixed; Skybox uses a cube map in [0]

	bool alphaTest = false;
	Compare alphaCompare = Compare::Always;
	float alphaReference = 0;

	bool fog = false;
	Fog fogParameters;

	uint16_t lineStipple = 0xFFFF; // 0xFFFF: solid
	int lineStippleFactor = 1;
	bool polygonStipple = false; // checkerboard of 1 pixel

	bool offsetFill = false; // applies to filled polygons
	bool offsetLine = false; // applies to outlines of polygons ( fill = false )
	float offsetFactor = -1;
	float offsetUnits = 1;

	float lineWidth = 1; // pixels
	float pointSize = 1; // pixels, square

	Program program = Program::Fixed;
};

/// \brief Per light parameters of Program::Bump, and the viewer for Program::Skybox.
struct ProgramParameters
{
	Vector3 viewer{ 0, 0, 0 };
	Matrix4 localToWorld = g_matrix4_identity;
	Vector3 lightOrigin{ 0, 0, 0 };
	Vector3 lightColour{ 0, 0, 0 };
	Matrix4 worldToLight = g_matrix4_identity;
};

/// \brief One vertex attribute in client memory. The memory is not used after the draw call returns.
struct Attribute
{
	enum Type : uint8_t { None, Float2, Float3, Double3, UByte4 };
	const void* data{};
	uint32_t stride{}; // bytes between vertices, never 0
	Type type = None;

	explicit operator bool() const {
		return type != None;
	}
};

struct Arrays
{
	Attribute position; // Float2, Float3 or Double3
	Attribute colour; // UByte4, RGBA
	Attribute texcoord; // Float2
	Attribute normal; // Float3
	Attribute tangent; // Float3
	Attribute bitangent; // Float3
	const uint8_t* edges{}; // one per vertex: 0 omits the edge to the next vertex if State::fill is false
};

class DrawContext
{
public:
	State state;
	Matrix4 projection = g_matrix4_identity;
	Matrix4 modelview = g_matrix4_identity;
	Colour colour; // current colour

	/// \brief Target size in pixels.
	virtual int width() const = 0;
	virtual int height() const = 0;

	virtual void clear( const Colour* colour, bool depth ) = 0; // null: keeps the colours

	virtual void draw( Primitive primitive, const Arrays& arrays, std::size_t first, std::size_t count ) = 0;
	virtual void drawIndexed( Primitive primitive, const Arrays& arrays, const uint32_t* indices, std::size_t count ) = 0;

	/// \brief Draws points in \p visible, or in \p occluded if all of the point's pixels are behind the depth buffer.
	/// The points themselves are drawn without depth test. Size is State::pointSize, colours are RGBA bytes.
	virtual void drawOcclusionPoints( const Attribute& position, std::size_t count, const Colour& visible, const Colour& occluded ) = 0;

	/// \brief Direction to the light. It is transformed by the current modelview matrix when this is called,
	/// like GL_POSITION of GL_LIGHT0 with w = 0, and does not depend on later matrices.
	virtual void setLight( const Vector3& direction, const Colour& ambient, const Colour& diffuse ) = 0;
	virtual void setProgramParameters( const ProgramParameters& parameters ) = 0;

	/// \brief Draws text in the current colour. \p position is the bottom left of the line, transformed by the matrices. State is ignored.
	/// The text keeps its size and is aligned to pixels. Nothing is drawn if the position is outside of the view,
	/// as with glRasterPos().
	virtual void drawText( const Vector3& position, const char* text ) = 0;

	// matrix helpers
	void ortho( float left, float right, float bottom, float top, float zNear, float zFar ){
		Matrix4 m( g_matrix4_identity );
		m[0] = 2 / ( right - left );
		m[5] = 2 / ( top - bottom );
		m[10] = -2 / ( zFar - zNear );
		m[12] = -( right + left ) / ( right - left );
		m[13] = -( top + bottom ) / ( top - bottom );
		m[14] = -( zFar + zNear ) / ( zFar - zNear );
		projection = m;
	}
	/// \brief Pixel coordinates, starting at the bottom left.
	void pixelMatrices(){
		ortho( 0, float( width() ), 0, float( height() ), -100, 100 );
		modelview = g_matrix4_identity;
	}

	// Immediate mode, for small amounts of vertices. Use draw() for the rest.
	// Attributes set before a vertex apply to it and all later ones, up to end().
	// If lighting is enabled, vertices without a normal get the last one that was set, or +z.
	void begin( Primitive primitive ){
		m_primitive = primitive;
		m_vertices.clear();
		m_colours = m_normals = m_texcoords = false;
	}
	void setColour( const Colour& value ){
		colour = value;
		m_colours = true;
	}
	void setNormal( const Vector3& value ){
		m_normal = value;
		m_normals = true;
	}
	void setTexcoord( float s, float t ){
		m_texcoord[0] = s;
		m_texcoord[1] = t;
		m_texcoords = true;
	}
	void vertex( const Vector3& position ){
		vertex( position[0], position[1], position[2] );
	}
	void vertex( float x, float y, float z = 0 ){
		const auto byte = []( float value ){
			return uint8_t( ( value < 0 ? 0 : value > 1 ? 1 : value ) * 255 + .5f );
		};
		m_vertices.push_back( { { x, y, z }, { m_texcoord[0], m_texcoord[1] }, { m_normal[0], m_normal[1], m_normal[2] },
		                        { byte( colour.r ), byte( colour.g ), byte( colour.b ), byte( colour.a ) } } );
	}
	/// \brief Colours given after begin() are used regardless of State::colourArray.
	void end(){
		if ( m_vertices.empty() ) {
			return;
		}
		const Vertex& first = m_vertices.front();
		Arrays arrays;
		arrays.position = { first.position, sizeof( Vertex ), Attribute::Float3 };
		if ( m_texcoords ) {
			arrays.texcoord = { first.texcoord, sizeof( Vertex ), Attribute::Float2 };
		}
		if ( m_normals || state.lighting ) {
			arrays.normal = { first.normal, sizeof( Vertex ), Attribute::Float3 };
		}
		const bool colourArray = state.colourArray;
		state.colourArray = m_colours;
		if ( m_colours ) {
			arrays.colour = { first.colour, sizeof( Vertex ), Attribute::UByte4 };
		}
		draw( m_primitive, arrays, 0, m_vertices.size() );
		state.colourArray = colourArray;
	}

protected:
	~DrawContext() = default;

private:
	struct Vertex
	{
		float position[3];
		float texcoord[2];
		float normal[3];
		uint8_t colour[4];
	};
	std::vector<Vertex> m_vertices;
	Primitive m_primitive{};
	float m_texcoord[2]{};
	Vector3 m_normal{ 0, 0, 1 };
	bool m_colours{}, m_normals{}, m_texcoords{};
};

/// \brief Restores the matrices at the end of the scope.
class MatrixScope
{
	DrawContext& m_context;
	const Matrix4 m_projection, m_modelview;
public:
	explicit MatrixScope( DrawContext& context ) : m_context( context ), m_projection( context.projection ), m_modelview( context.modelview ){
	}
	~MatrixScope(){
		m_context.projection = m_projection;
		m_context.modelview = m_modelview;
	}
	MatrixScope( const MatrixScope& ) = delete;
	MatrixScope& operator=( const MatrixScope& ) = delete;
};

enum class Filter : uint8_t
{
	Nearest,
	NearestMipmapNearest,
	NearestMipmapLinear,
	Linear,
	LinearMipmapNearest,
	LinearMipmapLinear,
};

enum class Compression : uint8_t
{
	None,
	Generic, // DXT1 for opaque images, else DXT5
	DXT1, // alpha is 0 or 1
	DXT3,
	DXT5,
};

struct TextureDesc
{
	uint32_t width{}, height{};
	const uint8_t* pixels{}; // RGBA8, tightly packed; for cube maps null
	const uint8_t* faces[6]{}; // cube map if set: +x -x +y -y +z -z
	bool mipmaps = false; // generated
	int firstMip = 0; // finest level that is used
	Filter filter = Filter::Linear;
	bool anisotropic = false;
	bool clamp = false; // to edge; false: repeat
	Compression compression = Compression::None; // a hint: ignored if it is not supported, see DrawDevice::supportsCompression()
};

/// \brief Textures and fonts, which are shared by all contexts.
class DrawDevice
{
public:
	/// \return 0 on failure
	virtual TextureId createTexture( const TextureDesc& desc ) = 0;
	virtual void destroyTexture( TextureId texture ) = 0;
	virtual void setFilter( TextureId texture, Filter filter, bool anisotropic ) = 0;
	virtual uint32_t maxTextureSize() const = 0;
	virtual bool supportsCompression( Compression compression ) const {
		return compression == Compression::None;
	}

	// the font of DrawContext::drawText(), in pixels
	virtual int fontHeight() const = 0;
	virtual int fontAscent() const = 0;
	virtual int fontDescent() const = 0;
	virtual int textWidth( const char* text ) const = 0;

	/// \brief Renders a label to a texture with three variants side by side: normal in \p colour,
	/// selected in yellow ( 255 255 0 ) and child selected in orange ( 255 128 0 ), each with a black shadow.
	/// \param width,height size of one variant in pixels
	virtual TextureId createLabel( const char* text, const Colour& colour, unsigned int& width, unsigned int& height ) = 0;

protected:
	~DrawDevice() = default;
};
}
