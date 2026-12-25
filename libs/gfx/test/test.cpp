/// \file
/// \brief Tests of the drawing interface on RI. Renders offscreen and checks pixels.
/// Usage: gfx-test <data directory with trailing slash> [directory for images]

#include "gfx/draw_ri.h"

#include "stream/textstream.h"
#include "itextstream.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#if defined( __GNUC__ )
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "ui/extern/stb_image_write.h"
#if defined( __GNUC__ )
#pragma GCC diagnostic pop
#endif

using namespace gfx;

class StdioOutputStream : public TextOutputStream
{
	FILE* m_file;
public:
	explicit StdioOutputStream( FILE* file ) : m_file( file ){
	}
	std::size_t write( const char* buffer, std::size_t length ) override {
		return fwrite( buffer, 1, length, m_file );
	}
};

static int g_failures, g_checks;
#define CHECK( condition ) do { ++g_checks; if ( !( condition ) ) { ++g_failures; fprintf( stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #condition ); } } while ( 0 )
/// Compares colours 0xRRGGBB with a tolerance.
#define CHECK_COLOUR( actual, expected, tolerance ) checkColour( actual, expected, tolerance, #actual, __LINE__ )

static void checkColour( uint32_t actual, uint32_t expected, int tolerance, const char* text, int line ){
	++g_checks;
	for ( int shift = 0; shift < 24; shift += 8 )
		if ( std::abs( int( actual >> shift & 255 ) - int( expected >> shift & 255 ) ) > tolerance ) {
			++g_failures;
			fprintf( stderr, "%s:%d: failed: %s is %06x, not %06x\n", __FILE__, line, text, actual, expected );
			return;
		}
}

constexpr uint32_t c_red = 0xff0000, c_green = 0x00ff00, c_blue = 0x0000ff, c_white = 0xffffff, c_black = 0;

struct Image
{
	int width{}, height{};
	std::vector<uint8_t> pixels;

	/// Starts at the bottom left, like window coordinates.
	uint32_t at( int x, int y ) const {
		const uint8_t* p = &pixels[( size_t( height - 1 - y ) * width + x ) * 4];
		return p[0] << 16 | p[1] << 8 | p[2];
	}
	int count( uint32_t colour, int x0 = 0, int y0 = 0, int x1 = 1 << 20, int y1 = 1 << 20 ) const {
		int result = 0;
		for ( int y = y0; y < std::min( y1, height ); ++y )
			for ( int x = x0; x < std::min( x1, width ); ++x )
				result += at( x, y ) == colour;
		return result;
	}
	/// One character per pixel from x0: '#' if it is not black.
	std::string row( int y, int x0, int x1 ) const {
		std::string result;
		for ( int x = x0; x < x1; ++x )
			result += at( x, y ) != 0 ? '#' : '.';
		return result;
	}
	std::string column( int x, int y0, int y1 ) const {
		std::string result;
		for ( int y = y0; y < y1; ++y )
			result += at( x, y ) != 0 ? '#' : '.';
		return result;
	}
};

static Device g_device;
static RIDrawDevice g_draw;
static std::string g_output;

typedef std::function<void( DrawContext& )> Draw;

static Image finish( const std::string& name, Image image ){
	for ( size_t i = 3; i < image.pixels.size(); i += 4 )
		if ( image.pixels[i] != 255 ) {
			fprintf( stderr, "%s: the image is not opaque\n", name.c_str() );
			++g_failures;
			break;
		}
	if ( !g_output.empty() ) {
		stbi_write_png( ( g_output + "/" + name + ".png" ).c_str(), image.width, image.height, 4, image.pixels.data(), image.width * 4 );
	}
	return image;
}

static Image render( const std::string& name, View& view, const Draw& draw, bool overlay = false ){
	return finish( name, { int( view.width() ), int( view.height() ), g_device.read( view.width(), view.height(), [&]( RICmd& cmd ) -> RITexture& {
		overlay ? view.overlay( cmd, draw ) : view.render( cmd, draw );
		return view.texture();
	} ) } );
}

/// Draws to a new view with pixel coordinates.
static Image render( const std::string& name, const Draw& draw, int samples = 1, int width = 64, int height = 64 ){
	View view( g_draw );
	view.resize( width, height, samples );
	return render( name, view, [&]( DrawContext& context ){
		context.pixelMatrices();
		draw( context );
	} );
}

static void rectangle( DrawContext& context, float x0, float y0, float x1, float y1, float z = 0 ){
	context.begin( Primitive::Quads );
	context.vertex( x0, y0, z );
	context.vertex( x1, y0, z );
	context.vertex( x1, y1, z );
	context.vertex( x0, y1, z );
	context.end();
}

static void line( DrawContext& context, float x0, float y0, float x1, float y1 ){
	context.begin( Primitive::Lines );
	context.vertex( x0, y0 );
	context.vertex( x1, y1 );
	context.end();
}

static void loop( DrawContext& context, float x0, float y0, float x1, float y1 ){
	context.begin( Primitive::LineLoop );
	context.vertex( x0, y0 );
	context.vertex( x1, y0 );
	context.vertex( x1, y1 );
	context.vertex( x0, y1 );
	context.end();
}

struct Vertex2
{
	float x, y;
};

static Arrays arrays2( const std::vector<Vertex2>& vertices ){
	Arrays arrays;
	arrays.position = { vertices.data(), sizeof( Vertex2 ), Attribute::Float2 };
	return arrays;
}

// ---- primitives

static void testPolygons(){
	// each primitive covers a known area: columns of 10 x 20 pixels
	struct
	{
		Primitive primitive;
		std::vector<Vertex2> vertices;
		int area;
	} const cases[] = {
		{ Primitive::Triangles, { { 0, 0 }, { 10, 0 }, { 10, 20 }, { 0, 0 }, { 10, 20 }, { 0, 20 }, { 0, 0 }, { 5, 5 } }, 200 }, // the rest is ignored
		{ Primitive::TriangleStrip, { { 0, 0 }, { 10, 0 }, { 0, 10 }, { 10, 10 }, { 0, 20 }, { 10, 20 } }, 200 },
		{ Primitive::TriangleFan, { { 0, 0 }, { 10, 0 }, { 10, 10 }, { 10, 20 }, { 0, 20 } }, 200 },
		{ Primitive::Quads, { { 0, 0 }, { 10, 0 }, { 10, 8 }, { 0, 8 }, { 0, 10 }, { 10, 10 }, { 10, 20 }, { 0, 20 }, { 3, 3 } }, 180 },
		{ Primitive::QuadStrip, { { 0, 0 }, { 10, 0 }, { 0, 10 }, { 10, 10 }, { 0, 20 }, { 10, 20 }, { 5, 5 } }, 200 },
		{ Primitive::Polygon, { { 0, 0 }, { 10, 0 }, { 10, 20 }, { 5, 20 }, { 0, 20 } }, 200 },
	};
	for ( const bool cull : { false, true } ) // all are counterclockwise
		for ( const bool indexed : { false, true } )
		{
			const Image image = render( std::string( "polygons" ) + ( cull ? "-cull" : "" ) + ( indexed ? "-indexed" : "" ), [&]( DrawContext& context ){
				context.state.cull = cull;
				context.state.blend = true; // shows pixels that are drawn twice
				context.state.blendSrc = context.state.blendDst = Blend::One;
				context.colour = Colour( .4f, .4f, .4f );
				float x = 1;
				for ( const auto& test : cases )
				{
					std::vector<Vertex2> vertices( 2 );
					std::vector<uint32_t> indices;
					for ( const Vertex2& vertex : test.vertices )
					{
						indices.push_back( uint32_t( vertices.size() ) );
						vertices.push_back( { vertex.x + x, vertex.y + 5 } );
					}
					if ( indexed ) {
						context.drawIndexed( test.primitive, arrays2( vertices ), indices.data(), indices.size() );
					}
					else{
						context.draw( test.primitive, arrays2( vertices ), 2, test.vertices.size() );
					}
					x += 10.f;
				}
			} );
			int x = 1;
			for ( const auto& test : cases )
			{
				CHECK( image.count( 0x666666, x, 0, x + 10 ) == test.area );
				x += 10;
			}
			CHECK( image.count( c_black ) == 64 * 64 - 1180 );
		}
}

static void testLines(){
	// the expected pixels are those of Apple's OpenGL
	const Image image = render( "lines", []( DrawContext& context ){
		loop( context, 2, 2, 8, 7 );
		loop( context, 11.5f, 2.5f, 17.5f, 7.5f );
		line( context, 21.5f, 1.5f, 29.2f, 4.7f );
		line( context, 38.5f, 8.5f, 31.3f, 1.2f );
		context.begin( Primitive::LineStrip );
		context.vertex( 42.5f, 2.5f );
		context.vertex( 48.5f, 2.5f );
		context.vertex( 48.5f, 7.5f );
		context.end();
		context.begin( Primitive::Lines );
		for ( float x : { 52.5f, 56.5f, 58.5f, 62.5f } )
			context.vertex( x, 2.5f );
		context.vertex( 1, 1 ); // ignored
		context.end();
		line( context, -5, 10.5f, 70, 10.5f );
		line( context, 30, 20.5f, 30, 20.5f ); // nothing
	} );
	CHECK( image.row( 1, 0, 10 ) == "..######.." );
	CHECK( image.row( 2, 0, 10 ) == ".#.....#.." );
	CHECK( image.row( 6, 0, 10 ) == ".#######.." );
	CHECK( image.row( 7, 0, 10 ) == ".........." );
	CHECK( image.row( 2, 10, 20 ) == ".#######.." );
	CHECK( image.row( 3, 10, 20 ) == ".#.....#.." );
	CHECK( image.row( 7, 10, 20 ) == ".#######.." );
	CHECK( image.count( c_white, 10, 0, 20, 10 ) == 22 );
	CHECK( image.row( 1, 20, 30 ) == ".##......." );
	CHECK( image.row( 2, 20, 30 ) == "...##....." );
	CHECK( image.row( 3, 20, 30 ) == ".....###.." );
	CHECK( image.row( 4, 20, 30 ) == "........#." );
	for ( int i = 1; i <= 8; ++i )
		CHECK( image.at( 30 + i, i ) == c_white );
	CHECK( image.count( c_white, 30, 0, 40, 10 ) == 8 );
	CHECK( image.row( 2, 40, 50 ) == "..#######." );
	CHECK( image.column( 48, 0, 10 ) == "..#####..." );
	CHECK( image.row( 2, 50, 64 ) == "..####..####.." );
	CHECK( image.row( 10, 0, 64 ) == std::string( 64, '#' ) );
	CHECK( image.count( c_white, 0, 11 ) == 0 );

	const Image wide = render( "lines-wide", []( DrawContext& context ){
		context.state.lineWidth = 2;
		line( context, 2, 3, 8, 3 );
		line( context, 2, 6.5f, 8, 6.5f );
		line( context, 12, 2, 12, 8 );
		line( context, 16.5f, 2, 16.5f, 8 );
		context.state.lineWidth = 3;
		line( context, 22, 3, 28, 3 );
		context.state.lineWidth = 2.6f;
		line( context, 22, 7.5f, 28, 7.5f );
		context.state.lineWidth = .5f;
		line( context, 32, 2, 32, 8 );
	} );
	CHECK( wide.column( 4, 0, 10 ) == "..##.##..." );
	CHECK( wide.row( 3, 0, 20 ) == "..######...##..##..." );
	CHECK( wide.column( 24, 0, 10 ) == ".###..###." );
	CHECK( wide.row( 3, 30, 40 ) == ".#........" );

	// with multisampling the ends are not aligned to pixels, but still parallel to an axis
	const Image smooth = render( "lines-multisampled", []( DrawContext& context ){
		line( context, 2, 3.5f, 8, 3.5f );
		line( context, 12, 3, 18, 3 );
		context.state.lineWidth = 3;
		line( context, 22, 5.5f, 28, 5.5f );
		context.state.lineWidth = 8;
		line( context, 36, 10, 56, 23 );
	}, 4 );
	CHECK( smooth.row( 3, 0, 10 ) == "..######.." );
	CHECK( smooth.at( 4, 3 ) == c_white && smooth.at( 4, 4 ) == 0 );
	CHECK_COLOUR( smooth.at( 14, 2 ), 0x808080, 1 );
	CHECK_COLOUR( smooth.at( 14, 3 ), 0x808080, 1 );
	CHECK( smooth.column( 24, 0, 10 ) == "....###..." );
	double area = 0;
	for ( int y = 0; y < 64; ++y )
		for ( int x = 31; x < 64; ++x )
			area += ( smooth.at( x, y ) & 255 ) / 255.;
	CHECK( std::fabs( area - 8 * 20 ) < 3 );

}

static void testPoints(){
	const auto points = []( DrawContext& context ){
		float x = 2;
		for ( const float size : { 1.f, 2.f, 3.f, 4.f } )
		{
			context.state.pointSize = size;
			context.begin( Primitive::Points );
			context.vertex( x, 5 );
			context.end();
			x += 10;
		}
		context.state.pointSize = 6;
		context.begin( Primitive::Points );
		context.vertex( -1, 30 ); // also visible if the centre is not
		context.vertex( 48.5f, 3.5f );
		context.end();
	};
	const Image image = render( "points", points );
	CHECK( image.count( c_white, 0, 0, 10, 10 ) == 1 && image.at( 1, 4 ) == c_white );
	CHECK( image.count( c_white, 10, 0, 20, 10 ) == 4 );
	CHECK( image.count( c_white, 20, 0, 30, 10 ) == 9 );
	CHECK( image.count( c_white, 30, 0, 40, 10 ) == 16 );
	CHECK( image.row( 4, 30, 40 ) == "####......" );
	CHECK( image.row( 30, 0, 5 ) == "##..." );
	CHECK( image.count( c_white, 40, 0, 60, 10 ) == 36 );
	const Image smooth = render( "points-multisampled", points, 4 ); // circles
	CHECK( smooth.at( 48, 3 ) == c_white && smooth.at( 45, 1 ) == c_black );
	const int covered = 36 * 4 - smooth.count( c_black, 45, 0, 51, 6 );
	CHECK( covered > 0 );
}

// ---- state

static void testColours(){
	// smooth shading, and flat shading with the colour of the last vertex, or the first for polygons
	const uint8_t colours[4][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 255, 255, 0, 255 } };
	const auto shape = [&]( DrawContext& context, Primitive primitive, float x, const std::vector<Vertex2>& corners ){
		std::vector<Vertex2> vertices;
		for ( const Vertex2& corner : corners )
			vertices.push_back( { corner.x + x, corner.y } );
		Arrays arrays = arrays2( vertices );
		arrays.colour = { colours, 4, Attribute::UByte4 };
		context.draw( primitive, arrays, 0, vertices.size() );
	};
	const std::vector<Vertex2> square = { { 1.5f, 1.5f }, { 8.5f, 1.5f }, { 8.5f, 8.5f }, { 1.5f, 8.5f } }, strip = { square[0], square[1], square[3], square[2] };
	for ( const int samples : { 1, 4 } )
	{
		const Image image = render( "flat" + std::to_string( samples ), [&]( DrawContext& context ){
			context.state.colourArray = true;
			context.state.smooth = false;
			for ( const bool fill : { true, false } )
			{
				context.state.fill = fill;
				shape( context, Primitive::Triangles, 0, square );
				shape( context, Primitive::Quads, 10, square );
				shape( context, Primitive::Polygon, 20, square );
				shape( context, Primitive::QuadStrip, 30, strip );
				shape( context, Primitive::TriangleStrip, 40, strip );
				shape( context, Primitive::TriangleFan, 50, square );
				context.modelview[13] += 10;
			}
			shape( context, Primitive::Lines, 0, square );
			shape( context, Primitive::LineStrip, 10, square );
			shape( context, Primitive::LineLoop, 20, square );
		}, samples );
		CHECK( image.at( 6, 3 ) == c_blue );
		CHECK( image.at( 13, 5 ) == 0xffff00 && image.at( 16, 4 ) == 0xffff00 );
		CHECK( image.at( 23, 5 ) == c_red && image.at( 26, 4 ) == c_red );
		CHECK( image.at( 33, 5 ) == 0xffff00 && image.at( 36, 4 ) == 0xffff00 );
		CHECK( image.at( 43, 3 ) == c_blue && image.at( 46, 7 ) == 0xffff00 );
		CHECK( image.at( 56, 3 ) == c_blue && image.at( 53, 6 ) == 0xffff00 );
		CHECK( image.at( 5, 11 ) == c_blue && image.at( 8, 15 ) == c_blue && image.at( 5, 15 ) != 0 && ( image.at( 5, 15 ) & 0xffff00 ) == 0 );
		CHECK( image.at( 15, 11 ) == 0xffff00 && image.at( 11, 15 ) == 0xffff00 && image.at( 15, 15 ) == 0 );
		CHECK( image.at( 25, 11 ) == c_red && image.at( 28, 15 ) == c_red && image.at( 25, 15 ) == 0 );
		CHECK( image.at( 35, 11 ) == 0xffff00 && image.at( 35, 15 ) == 0 );
		CHECK( image.at( 45, 11 ) == c_blue && image.at( 45, 18 ) == 0xffff00 );
		CHECK( image.at( 58, 15 ) == c_blue && image.at( 55, 18 ) == 0xffff00 );
		CHECK( image.at( 5, 21 ) == c_green && image.at( 5, 28 ) == 0xffff00 );
		CHECK( image.at( 15, 21 ) == c_green && image.at( 18, 25 ) == c_blue && image.at( 15, 28 ) == 0xffff00 && image.at( 11, 25 ) == 0 );
		CHECK( image.at( 21, 25 ) == c_red );
	}
	const Image image = render( "smooth", [&]( DrawContext& context ){
		context.state.colourArray = true;
		shape( context, Primitive::Quads, 0, { { 0, 0 }, { 32, 0 }, { 32, 32 }, { 0, 32 } } );
		shape( context, Primitive::Lines, 0, { { 0, 40.5f }, { 64, 40.5f } } );
		context.state.colourArray = false; // the current colour is used again
		context.colour = Colour( 0, 0, 1 );
		shape( context, Primitive::Quads, 32, { { 0, 0 }, { 32, 0 }, { 32, 32 }, { 0, 32 } } );
	} );
	CHECK_COLOUR( image.at( 0, 0 ), 0xfb0400, 6 );
	CHECK_COLOUR( image.at( 16, 0 ), 0x7c8304, 8 );
	CHECK_COLOUR( image.at( 0, 40 ), 0xfe0100, 2 );
	CHECK_COLOUR( image.at( 32, 40 ), 0x7e8100, 2 );
	CHECK( image.at( 40, 10 ) == c_blue );

	const Image immediate = render( "immediate", []( DrawContext& context ){
		context.begin( Primitive::Triangles ); // colours count without State::colourArray
		context.setColour( Colour( 1, 0, 0 ) );
		context.vertex( 0, 0 );
		context.vertex( 32, 0 );
		context.vertex( 32, 32 );
		context.setColour( Colour( 0, 1, 0 ) );
		context.vertex( 32, 0 );
		context.vertex( 64, 0 );
		context.vertex( 64, 32 );
		context.end();
	} );
	CHECK( immediate.at( 25, 5 ) == c_red && immediate.at( 57, 5 ) == c_green );
}

static void testBlend(){
	const float src[4] = { .8f, .4f, .2f, .6f }, dst[4] = { .2f, .6f, 1, .4f };
	const auto factor = [&]( Blend blend, int i ) -> float {
		switch ( blend )
		{
		case Blend::Zero: return 0;
		case Blend::One: return 1;
		case Blend::SrcColour: return src[i];
		case Blend::OneMinusSrcColour: return 1 - src[i];
		case Blend::SrcAlpha: return src[3];
		case Blend::OneMinusSrcAlpha: return 1 - src[3];
		case Blend::DstColour: return dst[i];
		case Blend::OneMinusDstColour: return 1 - dst[i];
		case Blend::DstAlpha: return dst[3];
		case Blend::OneMinusDstAlpha: return 1 - dst[3];
		case Blend::SrcAlphaSaturate: return std::min( src[3], 1 - dst[3] );
		}
		return 0;
	};
	const Image image = render( "blend", [&]( DrawContext& context ){
		context.colour = Colour( dst[0], dst[1], dst[2], dst[3] );
		rectangle( context, 0, 0, 64, 64 );
		context.state.blend = true;
		context.colour = Colour( src[0], src[1], src[2], src[3] );
		for ( int s = 0; s < 11; ++s )
			for ( int d = 0; d < 11; ++d )
			{
				context.state.blendSrc = Blend( s );
				context.state.blendDst = Blend( d );
				rectangle( context, s * 5, d * 5, s * 5 + 5, d * 5 + 5 );
			}
		context.state.blend = false;
		rectangle( context, 60, 0, 64, 4 );
	} );
	for ( int s = 0; s < 11; ++s )
		for ( int d = 0; d < 10; ++d ) // GL_SRC_ALPHA_SATURATE is only a source factor
		{
			uint32_t expected = 0;
			for ( int i = 0; i < 3; ++i )
				expected = expected << 8 | uint32_t( std::min( src[i] * factor( Blend( s ), i ) + dst[i] * factor( Blend( d ), i ), 1.f ) * 255 + .5f );
			CHECK_COLOUR( image.at( s * 5 + 2, d * 5 + 2 ), expected, 2 );
		}
	CHECK_COLOUR( image.at( 62, 2 ), 0xcc6633, 1 );
}

static void testDepth(){
	// three depths against the middle one
	for ( const int samples : { 1, 4 } )
	{
		const Image image = render( "depth" + std::to_string( samples ), []( DrawContext& context ){
			context.state.depthTest = context.state.depthWrite = true;
			context.colour = Colour( 1, 0, 0 );
			rectangle( context, 0, 0, 64, 64, 0 );
			context.colour = Colour( 0, 1, 0 );
			context.state.depthWrite = false;
			for ( int compare = 0; compare < 8; ++compare )
			{
				context.state.depthCompare = Compare( compare );
				for ( int i = 0; i < 3; ++i ) // near to far, as z looks to the viewer
					rectangle( context, compare * 8, i * 8, compare * 8 + 8, i * 8 + 8, 50 - i * 50 );
			}
			context.state.depthTest = false;
			rectangle( context, 0, 24, 8, 32, -50 );
			// depth is written, or not
			context.state.depthTest = true;
			context.state.depthCompare = Compare::Less;
			for ( const bool write : { false, true } )
			{
				const float x = write ? 8.f : 0;
				context.state.depthWrite = write;
				context.colour = Colour( 0, 0, 1 );
				rectangle( context, x, 32, x + 8, 40, 50 );
				context.colour = Colour( 1, 1, 0 );
				rectangle( context, x, 32, x + 8, 40, 25 );
			}
			// invisible, but in the depth buffer
			context.state.colourWrite = false;
			rectangle( context, 0, 40, 8, 48, 50 );
			context.state.colourWrite = true;
			rectangle( context, 0, 40, 16, 48, 25 );
			// clipped by the depth range
			rectangle( context, 0, 56, 8, 64, 101 );
			rectangle( context, 8, 56, 16, 64, -101 );
		}, samples );
		const bool expected[8][3] = {
			{ false, false, false }, { true, false, false }, { false, true, false }, { true, true, false },
			{ false, false, true }, { true, false, true }, { false, true, true }, { true, true, true },
		};
		for ( int compare = 0; compare < 8; ++compare )
			for ( int i = 0; i < 3; ++i )
				CHECK( image.at( compare * 8 + 4, i * 8 + 4 ) == ( expected[compare][i] ? c_green : c_red ) );
		CHECK( image.at( 4, 28 ) == c_green );
		CHECK( image.at( 4, 36 ) == 0xffff00 && image.at( 12, 36 ) == c_blue );
		CHECK( image.at( 4, 44 ) == c_red && image.at( 12, 44 ) == 0xffff00 );
		CHECK( image.at( 4, 60 ) == c_red && image.at( 12, 60 ) == c_red );
	}
}

static void testCull(){
	const auto pair = []( DrawContext& context, float y ){ // counterclockwise, clockwise
		rectangle( context, 1.5f, y + 1.5f, 8.5f, y + 8.5f );
		rectangle( context, 18.5f, y + 1.5f, 11.5f, y + 8.5f );
	};
	for ( const bool fill : { true, false } )
	{
		const Image image = render( fill ? "cull" : "cull-outlines", [&]( DrawContext& context ){
			context.state.fill = fill;
			pair( context, 0 );
			context.state.cull = true;
			pair( context, 10 );
			context.state.frontClockwise = true;
			pair( context, 20 );
			context.state.cull = false;
			pair( context, 30 );
			// a perspective view from -z, which shows the back of the first
			context.state.cull = true;
			context.state.frontClockwise = false;
			context.projection = Matrix4( 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1.1f, -1, 0, 0, -2.1f, 0 );
			context.modelview = Matrix4( -.05f, 0, 0, 0, 0, .05f, 0, 0, 0, 0, -.05f, 0, 0, 0, -2, 1 );
			pair( context, 10 );
			context.modelview = Matrix4( .05f, 0, 0, 0, 0, .05f, 0, 0, 0, 0, .05f, 0, 0, 0, -2, 1 );
			pair( context, 10 );
		} );
		const auto visible = [&]( int x, int y ){ return image.count( c_white, x, y, x + 10, y + 10 ) > 20; };
		CHECK( visible( 0, 0 ) && visible( 10, 0 ) );
		CHECK( visible( 0, 10 ) && !visible( 10, 10 ) );
		CHECK( !visible( 0, 20 ) && visible( 10, 20 ) );
		CHECK( visible( 0, 30 ) && visible( 10, 30 ) );
		// window x = 32 + 32 * x * .05 / 2
		CHECK( image.count( c_white, 32, 40, 40, 52 ) > 10 && image.count( c_white, 41, 40, 48, 52 ) == 0 );
		CHECK( image.count( c_white, 24, 40, 31, 52 ) == 0 && image.count( c_white, 17, 40, 23, 52 ) > 5 );
	}
}

static void testOutlines(){
	const uint8_t edges[4] = { 1, 0, 1, 1 };
	const std::vector<Vertex2> square = { { 1.5f, 1.5f }, { 8.5f, 1.5f }, { 8.5f, 8.5f }, { 1.5f, 8.5f } };
	const Image image = render( "outlines", [&]( DrawContext& context ){
		context.state.fill = false;
		Arrays arrays = arrays2( square );
		context.draw( Primitive::Quads, arrays, 0, 4 );
		context.modelview[12] += 10;
		context.draw( Primitive::Polygon, arrays, 0, 4 );
		context.modelview[12] += 10;
		context.draw( Primitive::TriangleFan, arrays, 0, 4 ); // with the diagonal
		context.modelview[12] += 10;
		arrays.edges = edges;
		context.draw( Primitive::Quads, arrays, 0, 4 ); // not the right edge
		context.modelview[12] += 10;
		const uint32_t indices[] = { 1, 2, 3, 0 };
		context.drawIndexed( Primitive::Polygon, arrays, indices, 4 );
		context.modelview[12] += 10;
		context.state.fill = true; // edges have no effect
		context.draw( Primitive::Quads, arrays, 0, 4 );
	} );
	for ( const int x : { 0, 10 } )
		CHECK( image.count( c_white, x, 0, x + 10, 10 ) == 28 );
	CHECK( image.count( c_white, 20, 0, 30, 10 ) == 34 && image.at( 25, 5 ) == c_white );
	for ( const int x : { 30, 40 } )
		CHECK( image.count( c_white, x, 0, x + 10, 10 ) == 21 && image.at( x + 8, 5 ) == c_black );
	CHECK( image.count( c_white, 50, 0, 60, 10 ) == 49 );
}

static void testLight(){
	const auto square = []( DrawContext& context, float x, const Vector3& normal ){
		context.begin( Primitive::Quads );
		context.setNormal( normal );
		for ( const Vertex2 corner : { Vertex2{ 0, 0 }, { 10, 0 }, { 10, 10 }, { 0, 10 } } )
			context.vertex( corner.x + x, corner.y );
		context.end();
	};
	const Image image = render( "light", [&]( DrawContext& context ){
		context.colour = Colour( 1, .5f, 0 );
		square( context, 0, Vector3( 0, 0, 1 ) );
		context.state.lighting = true;
		context.setLight( Vector3( 0, 0, 2 ), Colour( 0, 0, 0 ), Colour( .6f, .6f, .6f ) );
		square( context, 10, Vector3( 0, 0, 1 ) ); // .2 + .6
		square( context, 20, Vector3( 0, 0, -1 ) ); // .2
		square( context, 30, Vector3( 0, 0, .5f ) ); // .2 + .3
		context.state.normalize = true;
		square( context, 40, Vector3( 0, 0, .5f ) );
		context.state.normalize = false;
		context.setLight( Vector3( 0, 0, 1 ), Colour( .3f, .3f, .3f ), Colour( .5f, 0, 0 ) );
		square( context, 50, Vector3( 0, 0, 1 ) ); // red: 1, green .5 * .5

		context.modelview[13] = 10;
		context.colour = Colour( 1, 1, 1 );
		context.setLight( Vector3( 1, 0, 0 ), Colour( 0, 0, 0 ), Colour( .5f, .5f, .5f ) );
		square( context, 0, Vector3( 1, 0, 0 ) );
		{ // the light does not follow the matrix, normals do
			const MatrixScope scope( context );
			context.modelview = Matrix4( 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 30, 10, 0, 1 );
			square( context, 0, Vector3( 1, 0, 0 ) ); // x 20..30
			square( context, 10, Vector3( 0, -1, 0 ) ); // y 20..30
			context.setLight( Vector3( 1, 0, 0 ), Colour( 0, 0, 0 ), Colour( .5f, .5f, .5f ) ); // now it is up
		}
		square( context, 40, Vector3( 0, 1, 0 ) );
		context.setLight( Vector3( 0, 0, 1 ), Colour( 0, 0, 0 ), Colour( .5f, .5f, .5f ) );
		rectangle( context, 55, 0, 60, 10 ); // the last normal
		{
			const std::vector<Vertex2> corners = { { 60, 0 }, { 64, 0 }, { 64, 10 }, { 60, 10 } };
			context.draw( Primitive::Quads, arrays2( corners ), 0, 4 ); // no normals: +z
		}
		context.modelview[0] = context.modelview[5] = context.modelview[10] = .5f;
		context.modelview[13] = 24;
		square( context, 100, Vector3( 0, 0, 1 ) ); // uniform scale does not matter
		// clamped, before it is interpolated; flat
		context.modelview = g_matrix4_identity;
		context.modelview[13] = 32;
		context.setLight( Vector3( 0, 0, 1 ), Colour( 0, 0, 0 ), Colour( 2, 2, 2 ) );
		for ( const bool smooth : { true, false } )
		{
			context.state.smooth = smooth;
			context.begin( Primitive::Triangles );
			const float x = smooth ? 0 : 32;
			context.setNormal( Vector3( 0, 0, 1 ) );
			context.vertex( x, 0 );
			context.vertex( x, 32 );
			context.setNormal( Vector3( 0, 0, 0 ) );
			context.vertex( x + 32, 0 );
			context.end();
		}
	} );
	CHECK_COLOUR( image.at( 5, 5 ), 0xff8000, 1 );
	CHECK_COLOUR( image.at( 15, 5 ), 0xcc6600, 1 );
	CHECK_COLOUR( image.at( 25, 5 ), 0x331a00, 1 );
	CHECK_COLOUR( image.at( 35, 5 ), 0x804000, 1 );
	CHECK_COLOUR( image.at( 45, 5 ), 0xcc6600, 1 );
	CHECK_COLOUR( image.at( 55, 5 ), 0xff4000, 1 );
	CHECK_COLOUR( image.at( 5, 15 ), 0xb3b3b3, 1 );
	CHECK_COLOUR( image.at( 25, 15 ), 0x333333, 1 );
	CHECK_COLOUR( image.at( 25, 25 ), 0xb3b3b3, 1 );
	CHECK_COLOUR( image.at( 45, 15 ), 0xb3b3b3, 1 );
	CHECK_COLOUR( image.at( 52, 26 ), 0xb3b3b3, 1 );
	CHECK_COLOUR( image.at( 57, 15 ), 0x333333, 1 );
	CHECK_COLOUR( image.at( 62, 15 ), 0xb3b3b3, 1 );
	CHECK_COLOUR( image.at( 0, 32 ), 0xfcfcfc, 3 );
	CHECK_COLOUR( image.at( 16, 32 ), 0x969696, 4 );
	CHECK_COLOUR( image.at( 34, 34 ), 0x333333, 1 );
}

static std::vector<uint8_t> solid( uint32_t width, uint32_t height, uint32_t rgb, uint8_t alpha = 255 ){
	std::vector<uint8_t> pixels;
	for ( uint32_t i = 0; i < width * height; ++i )
		pixels.insert( pixels.end(), { uint8_t( rgb >> 16 ), uint8_t( rgb >> 8 ), uint8_t( rgb ), alpha } );
	return pixels;
}

static TextureId texture( uint32_t width, uint32_t height, const std::vector<uint8_t>& pixels, Filter filter = Filter::Nearest ){
	TextureDesc desc;
	desc.width = width;
	desc.height = height;
	desc.pixels = pixels.data();
	desc.filter = filter;
	return g_draw.createTexture( desc );
}

static void texturedSquare( DrawContext& context, float x, float y, float size, float s0, float t0, float s1, float t1 ){
	context.begin( Primitive::Quads );
	context.setTexcoord( s0, t0 );
	context.vertex( x, y );
	context.setTexcoord( s1, t0 );
	context.vertex( x + size, y );
	context.setTexcoord( s1, t1 );
	context.vertex( x + size, y + size );
	context.setTexcoord( s0, t1 );
	context.vertex( x, y + size );
	context.end();
}

static void testTextures(){
	const std::vector<uint8_t> four = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255 }; // t = 0: red, green
	const TextureId quarters = texture( 2, 2, four );
	TextureDesc desc;
	desc.width = desc.height = 2;
	desc.pixels = four.data();
	desc.filter = Filter::Nearest;
	desc.clamp = true;
	const TextureId clamped = g_draw.createTexture( desc );
	const TextureId linear = texture( 2, 2, four, Filter::Linear );
	CHECK( quarters != 0 && clamped != 0 && linear != 0 && quarters != clamped );

	const Image image = render( "textures", [&]( DrawContext& context ){
		context.state.texture = quarters;
		texturedSquare( context, 0, 0, 16, 0, 0, 1, 1 );
		context.colour = Colour( .5f, 1, .5f ); // modulates
		texturedSquare( context, 16, 0, 16, 0, 0, 1, 1 );
		context.colour = Colour();
		texturedSquare( context, 32, 0, 16, 1, 1, 3, 3 ); // repeated
		context.state.texture = clamped;
		texturedSquare( context, 48, 0, 16, 1, 1, 3, 3 );
		context.state.texture = linear;
		texturedSquare( context, 0, 16, 16, .25f, .25f, .75f, .75f );
		context.state.texture = 0;
		texturedSquare( context, 16, 16, 16, 0, 0, 1, 1 );
		context.state.texture = quarters;
		// lines have texture coordinates too
		context.begin( Primitive::Lines );
		context.setTexcoord( 0, 0 );
		context.vertex( 0, 40.5f );
		context.setTexcoord( 1, 0 );
		context.vertex( 16, 40.5f );
		context.end();
	} );
	CHECK( image.at( 4, 4 ) == c_red && image.at( 12, 4 ) == c_green && image.at( 4, 12 ) == c_blue && image.at( 12, 12 ) == c_white );
	CHECK_COLOUR( image.at( 20, 4 ), 0x800000, 1 );
	CHECK_COLOUR( image.at( 28, 12 ), 0x80ff80, 1 );
	CHECK( image.at( 34, 2 ) == c_red && image.at( 38, 2 ) == c_green && image.at( 42, 2 ) == c_red );
	CHECK( image.at( 50, 2 ) == c_white && image.at( 62, 14 ) == c_white );
	CHECK_COLOUR( image.at( 7, 23 ), 0x787878, 10 );
	CHECK( image.at( 24, 24 ) == c_white );
	CHECK( image.at( 4, 40 ) == c_red && image.at( 12, 40 ) == c_green );

	const Image perspective = render( "texture-perspective", [&]( DrawContext& context ){
		context.state.texture = quarters;
		context.projection = context.modelview = g_matrix4_identity;
		context.modelview[7] = .5f; // w = 1 + y / 2
		for ( const float x : { -.6f, 0.f } ) // a line and a surface
		{
			context.begin( x == 0 ? Primitive::Quads : Primitive::Lines );
			context.setTexcoord( 0, 0 );
			context.vertex( x, -.5f );
			if ( x == 0 ) {
				context.vertex( .5f, -.5f );
			}
			context.setTexcoord( 0, 1 );
			context.vertex( x == 0 ? .5f : x, 1 );
			if ( x == 0 ) {
				context.vertex( 0, 1 );
			}
			context.end();
		}
	} );
	// the middle of the texture is at y = .25, which is 32 + 32 * .25 / 1.125 = 39.1 in the window
	for ( const int x : { 36, 12 } )
		for ( int y = 12; y < 50; ++y )
			for ( int offset = -3; offset <= 3; ++offset )
				if ( const uint32_t colour = perspective.at( x + offset, y ) ) {
					CHECK( colour == ( y < 39 ? c_red : c_blue ) );
				}
	CHECK( perspective.count( c_red, 0, 0, 30 ) > 20 && perspective.count( c_blue, 0, 0, 30 ) > 10 && perspective.count( c_blue, 32 ) > 50 );

	const Image missing = render( "texture-coordinates-missing", [&]( DrawContext& context ){
		context.state.texture = quarters;
		rectangle( context, 0, 0, 64, 64 ); // ( 0, 0 )
	} );
	CHECK( missing.count( c_red ) == 64 * 64 );

	// setFilter() and destroyTexture() during recording apply to what follows
	const TextureId temporary = texture( 1, 1, solid( 1, 1, c_blue ) );
	const Image changes = render( "texture-changes", [&]( DrawContext& context ){
		context.state.texture = quarters;
		texturedSquare( context, 0, 0, 16, 0, 0, 1, 1 );
		g_draw.setFilter( quarters, Filter::Linear, false );
		context.colour = Colour( 1, 1, .99f );
		context.state.texture = 0;
		context.state.texture = quarters;
		context.state.depthCompare = Compare::Always; // any change of the state
		texturedSquare( context, 16, 0, 16, .25f, .25f, .75f, .75f );
		context.colour = Colour();
		context.state.texture = temporary;
		texturedSquare( context, 32, 0, 16, 0, 0, 1, 1 );
		g_draw.destroyTexture( temporary );
		const TextureId created = texture( 1, 1, solid( 1, 1, c_green ) );
		CHECK( created != temporary );
		context.state.texture = created;
		texturedSquare( context, 48, 0, 16, 0, 0, 1, 1 );
		g_draw.destroyTexture( created );
	} );
	CHECK( changes.at( 4, 4 ) == c_red && changes.at( 40, 8 ) == c_blue && changes.at( 56, 8 ) == c_green );
	CHECK_COLOUR( changes.at( 23, 7 ), 0x787878, 10 );
	for ( const TextureId id : { quarters, clamped, linear } )
		g_draw.destroyTexture( id );

	desc = TextureDesc();
	CHECK( g_draw.createTexture( desc ) == 0 );
	desc.pixels = four.data();
	desc.width = g_draw.maxTextureSize() + 1;
	desc.height = 1;
	CHECK( g_draw.createTexture( desc ) == 0 );
	CHECK( g_draw.maxTextureSize() >= 4096 );
	g_draw.destroyTexture( 0 );
	g_draw.destroyTexture( 12345 );
}

static void testMipmaps(){
	// vertical stripes, 1 texel wide: grey in all smaller images
	constexpr uint32_t size = 64;
	std::vector<uint8_t> stripes;
	for ( uint32_t i = 0; i < size * size; ++i )
	{
		const uint8_t value = i & 1 ? 255 : 0;
		stripes.insert( stripes.end(), { value, value, value, 255 } );
	}
	TextureDesc desc;
	desc.width = desc.height = size;
	desc.pixels = stripes.data();
	desc.mipmaps = true;
	const auto sample = [&]( Filter filter, bool anisotropic, int firstMip, float texels ){
		desc.filter = filter;
		desc.anisotropic = anisotropic;
		desc.firstMip = firstMip;
		const TextureId id = g_draw.createTexture( desc );
		const Image image = render( "mipmaps-" + std::to_string( int( filter ) ) + ( anisotropic ? "-anisotropic" : "" ) + "-" + std::to_string( firstMip ) + "-" + std::to_string( texels ), [&]( DrawContext& context ){
			context.state.texture = id;
			const float s = 16 * texels / size;
			texturedSquare( context, 0, 0, 16, .5f / size, 0, .5f / size + s, 1 / 4.f );
		} );
		g_draw.destroyTexture( id );
		return image;
	};
	// 1 texel per pixel: stripes; 2.5 texels: grey if there are mipmaps
	const Image all = sample( Filter::NearestMipmapNearest, false, 0, 1 );
	CHECK( all.count( c_white, 0, 0, 16, 16 ) == 128 );
	for ( const Filter filter : { Filter::NearestMipmapNearest, Filter::LinearMipmapNearest, Filter::NearestMipmapLinear, Filter::LinearMipmapLinear } )
	{
		const Image image = sample( filter, false, 0, 4 );
		CHECK_COLOUR( image.at( 5, 5 ), 0x808080, 1 );
		CHECK_COLOUR( image.at( 6, 5 ), 0x808080, 1 );
	}
	const Image nearest = sample( Filter::Nearest, false, 0, 3 );
	CHECK( nearest.count( c_white, 0, 0, 16, 16 ) + nearest.count( c_black, 0, 0, 16, 16 ) == 256 );
	const Image first = sample( Filter::NearestMipmapNearest, false, 1, 1 );
	CHECK_COLOUR( first.at( 5, 5 ), 0x808080, 1 );
	// between two images: 1.4 texels are half of each
	const Image between = sample( Filter::NearestMipmapLinear, false, 0, std::sqrt( 2.f ) );
	int greys = 0;
	for ( int x = 0; x < 16; ++x )
		greys += between.at( x, 5 ) != c_black && between.at( x, 5 ) != c_white && std::abs( int( between.at( x, 5 ) & 255 ) - 128 ) > 20;
	CHECK( greys > 10 );
	const Image single = sample( Filter::NearestMipmapNearest, false, 0, std::sqrt( 2.f ) * .9f );
	CHECK( single.count( c_white, 0, 0, 16, 16 ) + single.count( c_black, 0, 0, 16, 16 ) == 256 );

	// horizontal stripes seen from the side: one texel per pixel in s, many in t
	std::vector<uint8_t> columns = stripes;
	const auto oblique = [&]( bool anisotropic ){
		desc.pixels = columns.data();
		desc.filter = Filter::LinearMipmapLinear;
		desc.anisotropic = anisotropic;
		desc.firstMip = 0;
		const TextureId id = g_draw.createTexture( desc );
		const Image image = render( anisotropic ? "anisotropic" : "isotropic", [&]( DrawContext& context ){
			context.state.texture = id;
			texturedSquare( context, 0, 0, 64, 0, 0, 1, 8 );
		} );
		g_draw.destroyTexture( id );
		return image;
	};
	CHECK_COLOUR( oblique( false ).at( 20, 20 ), 0x808080, 2 );
	const Image anisotropic = oblique( true );
	CHECK( std::abs( int( anisotropic.at( 20, 20 ) & 255 ) - int( anisotropic.at( 21, 20 ) & 255 ) ) > 200 );

	// sizes that are not powers of two
	std::vector<uint8_t> odd = solid( 13, 7, 0x204060 );
	desc.width = 13;
	desc.height = 7;
	desc.pixels = odd.data();
	desc.anisotropic = false;
	const TextureId id = g_draw.createTexture( desc );
	const Image image = render( "mipmaps-odd", [&]( DrawContext& context ){
		context.state.texture = id;
		for ( int i = 0; i < 6; ++i )
			texturedSquare( context, i * 10.f, 0, 10.f / ( 1 << i ), 0, 0, 2, 2 );
	} );
	CHECK( image.at( 5, 5 ) == 0x204060 && image.at( 11, 1 ) == 0x204060 && image.at( 30, 0 ) == 0x204060 );
	g_draw.destroyTexture( id );
}

/// Pixels of the finest level that is used, as RGBA. Starts at the bottom left, which is the first row.
static std::vector<uint8_t> texels( const std::string& name, const TextureDesc& desc ){
	const int width = std::max( int( desc.width ) >> desc.firstMip, 1 ), height = std::max( int( desc.height ) >> desc.firstMip, 1 );
	const TextureId id = g_draw.createTexture( desc );
	CHECK( id != 0 );
	const auto draw = [&]( bool alpha ){
		return render( name + ( alpha ? "-alpha" : "" ), [&]( DrawContext& context ){
			rectangle( context, 0, 0, width, height );
			context.state.texture = id;
			context.state.blend = alpha; // white is multiplied with the alpha of the texture
			context.state.blendSrc = Blend::Zero;
			context.state.blendDst = Blend::SrcAlpha;
			context.begin( Primitive::Quads );
			for ( const auto& [ s, t ] : { std::pair( 0, 0 ), std::pair( 1, 0 ), std::pair( 1, 1 ), std::pair( 0, 1 ) } )
			{
				context.setTexcoord( s, t );
				context.vertex( s * width, t * height );
			}
			context.end();
		}, 1, width, height );
	};
	const Image colours = draw( false ), alphas = draw( true );
	g_draw.setFilter( id, Filter::Nearest, false ); // has no effect on the pixels
	CHECK( draw( false ).pixels == colours.pixels );
	g_draw.destroyTexture( id );
	std::vector<uint8_t> result;
	for ( int y = 0; y < height; ++y )
		for ( int x = 0; x < width; ++x )
		{
			const uint32_t colour = colours.at( x, y );
			result.insert( result.end(), { uint8_t( colour >> 16 ), uint8_t( colour >> 8 ), uint8_t( colour ), uint8_t( alphas.at( x, y ) ) } );
		}
	return result;
}

static void testCompression(){
	const Compression all[] = { Compression::Generic, Compression::DXT1, Compression::DXT3, Compression::DXT5 };
	CHECK( g_draw.supportsCompression( Compression::None ) );
	const bool supported = g_draw.supportsCompression( Compression::Generic );
	for ( const Compression compression : all )
		CHECK( g_draw.supportsCompression( compression ) == supported );
#ifdef __APPLE__
	CHECK( supported ); // by all Macs with Metal 3
#endif
	if ( !supported ) {
		printf( "the GPU has no block compression\n" );
		return;
	}
	TextureDesc desc;
	desc.mipmaps = true;
	desc.filter = Filter::NearestMipmapNearest;
	desc.clamp = true;
	// all levels of a gradient, compared with the uncompressed texture
	const uint32_t sizes[][2] = { { 64, 64 }, { 13, 7 }, { 1, 1 }, { 2, 3 }, { 3, 1 }, { 5, 4 }, { 6, 130 }, { 130, 6 }, { 257, 2 }, { 300, 259 } }; // the last one uses threads
	for ( const auto& [ width, height ] : sizes )
		for ( const bool opaque : { true, false } )
		{
			std::vector<uint8_t> pixels;
			for ( uint32_t y = 0; y < height; ++y )
				for ( uint32_t x = 0; x < width; ++x )
				{
					const uint8_t value = uint8_t( ( x * 150 / width + y * 100 / height ) ), alpha = uint8_t( opaque ? 255 : 255 - y * 250 / height );
					pixels.insert( pixels.end(), { value, uint8_t( 255 - value ), 64, alpha } );
				}
			desc.width = width;
			desc.height = height;
			desc.pixels = pixels.data();
			for ( desc.firstMip = 0; std::max( width, height ) >> desc.firstMip != 0; ++desc.firstMip )
			{
				const std::string name = "compressed-" + std::to_string( width ) + "x" + std::to_string( height ) + ( opaque ? "-" : "-alpha-" ) + std::to_string( desc.firstMip ) + "-";
				desc.compression = Compression::None;
				const std::vector<uint8_t> expected = texels( name + "none", desc );
				if ( desc.firstMip == 0 ) {
					CHECK( expected == pixels );
				}
				const uint32_t w = std::max( width >> desc.firstMip, 1u ), h = std::max( height >> desc.firstMip, 1u );
				int range = 0; // of a colour in a block, which is a gradient to the right and down
				for ( uint32_t y = 0; y < h; y += 4 )
					for ( uint32_t x = 0; x < w; x += 4 )
						range = std::max( range, expected[( std::min( y + 3, h - 1 ) * w + std::min( x + 3, w - 1 ) ) * 4] - expected[( y * w + x ) * 4] );
				for ( const Compression compression : all )
				{
					desc.compression = compression;
					const std::vector<uint8_t> actual = texels( name + std::to_string( int( compression ) ), desc );
					int colourError = 0, alphaError = 0;
					double sum = 0;
					for ( size_t i = 0; i < expected.size(); i += 4 )
					{
						const bool transparent = compression == Compression::DXT1 && expected[i + 3] < 128;
						for ( int c = 0; c < 3; ++c )
						{
							const int error = std::abs( int( actual[i + c] ) - ( transparent ? 0 : expected[i + c] ) );
							colourError = std::max( colourError, error );
							sum += error;
						}
						alphaError = std::max( alphaError, std::abs( int( actual[i + 3] ) - ( compression != Compression::DXT1 ? expected[i + 3] : transparent ? 0 : 255 ) ) );
					}
					CHECK( colourError <= range / 4 + 6 ); // a block has 4 colours, or 3
					CHECK( sum / ( expected.size() / 4 * 3 ) <= range / 16. + 3 );
					CHECK( alphaError <= ( compression == Compression::DXT1 || opaque ? 0 : compression == Compression::DXT3 ? 9 : 20 ) );
				}
			}
		}
	desc.firstMip = 0;

	// colours that are not on a line show that the texture is really compressed, and alpha shows the format
	desc.width = desc.height = 4;
	std::vector<uint8_t> pixels;
	for ( int i = 0; i < 16; ++i )
		pixels.insert( pixels.end(), { uint8_t( i % 3 == 0 ? 255 : 0 ), uint8_t( i % 3 == 1 ? 255 : 0 ), uint8_t( i % 3 == 2 ? 255 : 0 ), uint8_t( i < 8 ? 100 : 200 ) } );
	desc.pixels = pixels.data();
	const auto alphas = [&]( Compression compression ){
		desc.compression = compression;
		const std::vector<uint8_t> result = texels( "compressed-colours-" + std::to_string( int( compression ) ), desc );
		CHECK( ( result == pixels ) == ( compression == Compression::None ) );
		return result[3] << 8 | result[63];
	};
	CHECK( alphas( Compression::None ) == ( 100 << 8 | 200 ) );
	CHECK( alphas( Compression::Generic ) == ( 100 << 8 | 200 ) );
	CHECK( alphas( Compression::DXT1 ) == ( 0 << 8 | 255 ) );
	CHECK( alphas( Compression::DXT3 ) == ( 102 << 8 | 204 ) );
	CHECK( alphas( Compression::DXT5 ) == ( 100 << 8 | 200 ) );

	// transparent pixels do not affect the colours of others in the block
	for ( int i = 0; i < 16; ++i )
	{
		const uint8_t hidden[4] = { 255, 0, 255, 0 }, shown[4] = { 20, uint8_t( i / 4 % 2 ? 200 : 40 ), 60, 255 };
		std::copy_n( i % 4 == 0 ? hidden : shown, 4, &pixels[i * 4] );
	}
	desc.compression = Compression::DXT1;
	const std::vector<uint8_t> result = texels( "compressed-hidden", desc );
	for ( int i = 0; i < 16; ++i )
	{
		const bool hidden = i % 4 == 0;
		CHECK_COLOUR( uint32_t( result[i * 4] << 16 | result[i * 4 + 1] << 8 | result[i * 4 + 2] ), hidden ? 0u : i / 4 % 2 ? 0x14c83cu : 0x14283cu, hidden ? 0 : 6 );
		CHECK( result[i * 4 + 3] == ( hidden ? 0 : 255 ) );
	}
}

static void testAlphaTest(){
	std::vector<uint8_t> alphas;
	for ( const uint8_t alpha : { 64, 128, 192 } )
		alphas.insert( alphas.end(), { 255, 255, 255, alpha } );
	const TextureId id = texture( 3, 1, alphas );
	for ( const bool textured : { true, false } )
	{
		const Image image = render( textured ? "alpha-test" : "alpha-test-colour", [&]( DrawContext& context ){
			context.state.alphaTest = true;
			context.state.alphaReference = 128 / 255.f;
			for ( int compare = 0; compare < 8; ++compare )
			{
				context.state.alphaCompare = Compare( compare );
				for ( int i = 0; i < 3; ++i )
				{
					context.colour = Colour( 1, 1, 1, textured ? 1 : alphas[i * 4 + 3] / 255.f );
					context.state.texture = textured ? id : 0;
					texturedSquare( context, i * 8.f, compare * 8.f, 8, ( i + .5f ) / 3, 0, ( i + .5f ) / 3, 1 );
				}
			}
			context.state.alphaTest = false;
			context.colour = Colour( 1, 1, 1, .1f );
			context.state.texture = 0;
			rectangle( context, 32, 0, 40, 8 );
			context.state.alphaTest = true;
			context.state.alphaCompare = Compare::Greater;
			context.state.alphaReference = .05f;
			rectangle( context, 40, 0, 48, 8 );
			context.state.alphaReference = .5f;
			line( context, 32, 20.5f, 48, 20.5f );
			context.state.alphaReference = .05f;
			line( context, 32, 22.5f, 48, 22.5f );
		} );
		const bool expected[8][3] = {
			{ false, false, false }, { true, false, false }, { false, true, false }, { true, true, false },
			{ false, false, true }, { true, false, true }, { false, true, true }, { true, true, true },
		};
		for ( int compare = 0; compare < 8; ++compare )
			for ( int i = 0; i < 3; ++i )
				CHECK( image.at( i * 8 + 4, compare * 8 + 4 ) == ( expected[compare][i] ? c_white : c_black ) );
		CHECK( image.at( 36, 4 ) == c_white && image.at( 44, 4 ) == c_white );
		CHECK( image.at( 40, 20 ) == c_black && image.at( 40, 22 ) == c_white );
	}
	g_draw.destroyTexture( id );
}

static void testFog(){
	const float distance = 40;
	const auto fogged = [&]( float f ){ // white in the colour .2 .4 .6
		uint32_t result = 0;
		for ( const float c : { .2f, .4f, .6f } )
			result = result << 8 | uint32_t( ( f + ( 1 - f ) * c ) * 255 + .5f );
		return result;
	};
	const Image image = render( "fog", [&]( DrawContext& context ){
		context.state.fogParameters.colour = Vector4( .2f, .4f, .6f, 1 );
		context.state.fogParameters.density = .01f;
		context.state.fogParameters.start = 20;
		context.state.fogParameters.end = 100;
		rectangle( context, 0, 0, 10, 10, -distance );
		context.state.fog = true;
		int x = 10;
		for ( const Fog::Mode mode : { Fog::Linear, Fog::Exp, Fog::Exp2 } )
		{
			context.state.fogParameters.mode = mode;
			rectangle( context, x, 0, x + 10, 10, -distance );
			context.begin( Primitive::Lines );
			context.vertex( x, 20.5f, -distance );
			context.vertex( x + 10, 20.5f, -distance );
			context.end();
			context.state.pointSize = 3;
			context.begin( Primitive::Points );
			context.vertex( x + 5, 30, -distance );
			context.end();
			x += 10;
		}
		context.state.fogParameters.mode = Fog::Exp;
		context.state.fogParameters.density = .02f;
		rectangle( context, 40, 0, 50, 10, -distance );
	} );
	CHECK( image.at( 5, 5 ) == c_white );
	const float expected[3] = { .75f, std::exp( -.4f ), std::exp( -.16f ) };
	for ( int i = 0; i < 3; ++i )
		for ( const int y : { 5, 20, 29 } )
			CHECK_COLOUR( image.at( 15 + i * 10, y ), fogged( expected[i] ), 1 );
	CHECK_COLOUR( image.at( 45, 5 ), fogged( std::exp( -.8f ) ), 1 );
}

static void testStipple(){
	// the expected pixels are those of Apple's OpenGL
	const Image image = render( "line-stipple", []( DrawContext& context ){
		context.state.lineStipple = 0xF0F0;
		loop( context, 2.5f, 2.5f, 8.5f, 7.5f );
		context.state.lineStipple = 0xAAAA;
		line( context, 11.5f, 2.5f, 18.5f, 2.5f );
		line( context, 18.5f, 4.5f, 11.5f, 4.5f );
		context.state.lineStippleFactor = 2;
		line( context, 11.5f, 7.5f, 18.5f, 7.5f );
		context.state.lineStippleFactor = 1;
		context.state.lineStipple = 0xFFF0;
		line( context, -5, 12.5f, 18.5f, 12.5f ); // starts at the border
		context.state.lineStipple = 0x00FF;
		context.begin( Primitive::LineStrip ); // continues around corners
		context.vertex( 22.5f, 2.5f );
		context.vertex( 28.5f, 2.5f );
		context.vertex( 28.5f, 22.5f );
		context.end();
		context.begin( Primitive::Lines ); // starts again
		context.vertex( 32.5f, 2.5f );
		context.vertex( 44.5f, 2.5f );
		context.vertex( 44.5f, 4.5f );
		context.vertex( 56.5f, 4.5f );
		context.end();
		context.state.fill = false;
		context.state.lineStipple = 0xF0F0;
		rectangle( context, 32.5f, 12.5f, 38.5f, 17.5f );
		context.state.fill = true;
		rectangle( context, 42, 12, 48, 18 ); // no effect
	} );
	CHECK( image.row( 2, 10, 20 ) == "..#.#.#..." );
	CHECK( image.row( 4, 10, 20 ) == "...#.#.#.." );
	CHECK( image.row( 7, 10, 20 ) == "...##..#.." );
	CHECK( image.row( 12, 0, 20 ) == "....############...." );
	for ( const int offset : { 0, 1 } )
	{
		const int x = offset * 30, y = offset * 10;
		CHECK( image.row( y + 2, x + 2, x + 9 ) == "....###" );
		CHECK( image.column( x + 8, y + 2, y + 8 ) == "##...." );
		CHECK( image.row( y + 7, x + 2, x + 9 ) == ".####.." || image.row( y + 7, x + 2, x + 9 ) == "..####." );
	}
	CHECK( image.row( 2, 22, 29 ) == "#######" );
	CHECK( image.column( 28, 2, 24 ) == "##........########...." );
	CHECK( image.row( 2, 32, 46 ) == "########......" );
	CHECK( image.row( 4, 44, 58 ) == "########......" );
	CHECK( image.count( c_white, 42, 12, 48, 18 ) == 36 );

	const Image polygon = render( "polygon-stipple", []( DrawContext& context ){
		context.state.polygonStipple = true;
		rectangle( context, 0, 0, 20, 20 );
		line( context, 0, 30.5f, 20, 30.5f );
		context.state.fill = false;
		rectangle( context, 30.5f, 0.5f, 40.5f, 10.5f );
		context.state.polygonStipple = false;
		context.state.fill = true;
		rectangle( context, 40, 40, 60, 60 );
	}, 1, 64, 63 );
	CHECK( polygon.count( c_white, 0, 0, 20, 20 ) == 200 && polygon.at( 0, 0 ) == c_white && polygon.at( 1, 0 ) == c_black && polygon.at( 1, 1 ) == c_white );
	CHECK( polygon.row( 30, 0, 20 ) == std::string( 20, '#' ) );
	CHECK( polygon.count( c_white, 30, 0, 42, 12 ) == 40 );
	CHECK( polygon.count( c_white, 40, 40, 60, 60 ) == 400 );

	const Image smooth = render( "line-stipple-multisampled", []( DrawContext& context ){
		context.state.lineStipple = 0x00FF;
		line( context, 0, 10.5f, 64, 10.5f );
		line( context, 5, 20, 45, 60 );
	}, 4 );
	CHECK( smooth.row( 10, 0, 32 ) == "########........########........" );
}

static void testOffset(){
	// a sloped surface, and again with an offset
	const auto surface = []( DrawContext& context, float x ){
		context.begin( Primitive::Quads );
		context.vertex( x + .5f, 0.5f, 0 );
		context.vertex( x + 10.5f, 0.5f, 50 );
		context.vertex( x + 10.5f, 10.5f, 50 );
		context.vertex( x + .5f, 10.5f, 0 );
		context.end();
	};
	const Image image = render( "offset", [&]( DrawContext& context ){
		context.state.depthTest = context.state.depthWrite = true;
		context.state.depthCompare = Compare::Less;
		struct
		{
			bool fill, line, outline;
			float factor, units;
		} const cases[] = {
			{ false, false, false, -1, -4 }, { true, false, false, -1, -4 }, { true, false, false, 1, 4 }, { true, false, false, 0, -4 }, { true, false, false, -1, 0 },
			{ true, false, true, -1, -4 }, { false, true, true, -1, -4 }, { false, true, true, 1, 4 }, { false, true, true, 0, -4 }, { false, true, true, -1, 0 }, { false, true, false, -1, -4 },
		};
		int i = 0;
		for ( const auto& test : cases )
		{
			context.modelview = g_matrix4_identity;
			context.modelview[13] = i / 5 * 12.f;
			const float x = i % 5 * 12.f;
			++i;
			context.state.offsetFill = context.state.offsetLine = false;
			context.colour = Colour( 1, 0, 0 );
			surface( context, x );
			context.colour = Colour( 0, 1, 0 );
			context.state.offsetFill = test.fill;
			context.state.offsetLine = test.line;
			context.state.offsetFactor = test.factor;
			context.state.offsetUnits = test.units;
			context.state.fill = !test.outline;
			surface( context, x );
			context.state.fill = true;
		}
	} );
	const auto greens = [&]( int i ){ return image.count( c_green, i % 5 * 12, i / 5 * 12, i % 5 * 12 + 12, i / 5 * 12 + 12 ); };
	CHECK( greens( 0 ) == 0 );
	CHECK( greens( 1 ) == 100 );
	CHECK( greens( 2 ) == 0 );
	CHECK( greens( 3 ) == 100 );
	CHECK( greens( 4 ) == 100 );
	CHECK( greens( 5 ) < 40 ); // the outline without an offset
	CHECK( greens( 6 ) == 40 );
	// parts of outlines are outside of the filled area
	CHECK( greens( 7 ) < 25 );
	CHECK( greens( 8 ) >= 30 );
	CHECK( greens( 9 ) == 40 );
	CHECK( greens( 10 ) == 0 );
}

// ---- programs

static void testPrograms(){
	const TextureId alpha = texture( 2, 1, { 255, 0, 0, 255, 255, 0, 0, 0 } );
	const Image depthFill = render( "depth-fill", [&]( DrawContext& context ){
		context.colour = Colour( 0, 1, 0 );
		rectangle( context, 0, 0, 40, 40 );
		context.state.program = Program::DepthFill;
		context.state.depthTest = context.state.depthWrite = true;
		context.state.textures[0] = alpha;
		context.state.alphaTest = true;
		context.state.alphaCompare = Compare::GreaterEqual;
		context.state.alphaReference = .5f;
		texturedSquare( context, 0, 0, 20, 0, 0, 1, 1 );
		context.state.program = Program::Fixed;
		context.state.alphaTest = false;
		context.state.depthCompare = Compare::Equal;
		context.state.depthWrite = false;
		context.colour = Colour( 0, 0, 1 );
		rectangle( context, 0, 0, 20, 10 );
	} );
	CHECK( depthFill.at( 5, 15 ) == c_black && depthFill.at( 15, 15 ) == c_green && depthFill.at( 30, 15 ) == c_green );
	CHECK( depthFill.at( 5, 5 ) == c_blue && depthFill.at( 15, 5 ) == c_green );
	g_draw.destroyTexture( alpha );

	// cube map: +x -x +y -y +z -z
	const uint32_t colours[6] = { 0xff0000, 0x00ff00, 0x0000ff, 0xffff00, 0xff00ff, 0x00ffff };
	std::vector<uint8_t> faces[6];
	TextureDesc desc;
	desc.width = desc.height = 4;
	for ( int i = 0; i < 6; ++i )
	{
		faces[i] = solid( 4, 4, colours[i] );
		desc.faces[i] = faces[i].data();
	}
	desc.mipmaps = true;
	for ( const Compression compression : { Compression::DXT5, Compression::DXT3, Compression::DXT1, Compression::Generic, Compression::None } )
	{
		desc.compression = compression;
		const TextureId cube = g_draw.createTexture( desc );
		CHECK( cube != 0 );
		// the shader samples ( -y, z, x )
		const struct
		{
			Vector3 direction;
			uint32_t colour;
		} directions[] = {
			{ { 0, -1, 0 }, colours[0] }, { { 0, 1, 0 }, colours[1] }, { { 0, 0, 1 }, colours[2] }, { { 0, 0, -1 }, colours[3] }, { { 1, 0, 0 }, colours[4] }, { { -1, 0, 0 }, colours[5] },
		};
		const Image sky = render( "skybox", [&]( DrawContext& context ){
			context.state.program = Program::Skybox;
			context.state.textures[0] = cube;
			int x = 0;
			for ( const auto& test : directions )
			{
				ProgramParameters parameters; // the square is seen from far away
				parameters.viewer = Vector3( x + 5, 5, 0 ) - test.direction * 100.f;
				context.setProgramParameters( parameters );
				rectangle( context, x, 0, x + 10, 10 );
				x += 10;
			}
		} );
		for ( int i = 0; i < 6; ++i )
			CHECK( sky.at( i * 10 + 5, 5 ) == directions[i].colour );
		g_draw.destroyTexture( cube );
	}

	// bump: a square with the light in front of it
	const TextureId diffuse = texture( 1, 1, solid( 1, 1, 0x808080 ) );
	const TextureId flat = texture( 1, 1, solid( 1, 1, 0x8080ff ) ), sideways = texture( 1, 1, solid( 1, 1, 0xff8080 ) );
	const TextureId dark = texture( 1, 1, solid( 1, 1, 0 ) ), bright = texture( 64, 64, solid( 64, 64, c_white ) );
	const TextureId halfZ = texture( 2, 1, { 255, 255, 255, 255, 128, 128, 128, 255 } );
	struct BumpVertex
	{
		float position[3], texcoord[2], normal[3], tangent[3], bitangent[3];
	};
	const auto bump = [&]( const char* name, TextureId bumpMap, TextureId specular, TextureId attenuationZ, const Colour& light, float lightX, const Matrix4& localToWorld ){
		return render( name, [&]( DrawContext& context ){
			std::vector<BumpVertex> vertices;
			for ( const Vertex2 corner : { Vertex2{ 8, 8 }, { 56, 8 }, { 56, 56 }, { 8, 56 } } )
				vertices.push_back( { { corner.x, corner.y, 0 }, { 0, 0 }, { 0, 0, 1 }, { 1, 0, 0 }, { 0, 1, 0 } } );
			Arrays arrays;
			arrays.position = { vertices[0].position, sizeof( BumpVertex ), Attribute::Float3 };
			arrays.texcoord = { vertices[0].texcoord, sizeof( BumpVertex ), Attribute::Float2 };
			arrays.normal = { vertices[0].normal, sizeof( BumpVertex ), Attribute::Float3 };
			arrays.tangent = { vertices[0].tangent, sizeof( BumpVertex ), Attribute::Float3 };
			arrays.bitangent = { vertices[0].bitangent, sizeof( BumpVertex ), Attribute::Float3 };
			context.state.program = Program::Bump;
			const TextureId textures[] = { diffuse, bumpMap, specular, bright, attenuationZ };
			std::copy( textures, textures + 5, context.state.textures );
			ProgramParameters parameters;
			parameters.localToWorld = localToWorld;
			parameters.viewer = Vector3( 32 + localToWorld[12], 32, 1000 );
			parameters.lightOrigin = Vector3( lightX + localToWorld[12], 32, 1000 );
			parameters.lightColour = Vector3( light.r, light.g, light.b );
			// world x 16..48 -> 0..1, z in the middle of the first texel
			parameters.worldToLight = Matrix4( 1 / 32.f, 0, 0, 0, 0, 1 / 32.f, 0, 0, 0, 0, 1, 0, -.5f - localToWorld[12] / 32, -.5f, .25f, 1 );
			context.setProgramParameters( parameters );
			context.draw( Primitive::Quads, arrays, 0, 4 );
		} );
	};
	const Colour orange( 1, .5f, 0 );
	Image image = bump( "bump", flat, dark, bright, orange, 32, g_matrix4_identity );
	CHECK_COLOUR( image.at( 32, 32 ), 0x804000, 1 );
	CHECK( image.at( 10, 32 ) == c_black && image.at( 32, 10 ) == c_black ); // outside of the light
	CHECK( image.at( 60, 32 ) == c_black );
	image = bump( "bump-moved", flat, dark, bright, orange, 32, matrix4_translation_for_vec3( Vector3( 100, 0, 0 ) ) );
	CHECK_COLOUR( image.at( 32, 32 ), 0x804000, 1 );
	image = bump( "bump-specular", flat, bright, bright, orange, 32, g_matrix4_identity );
	CHECK_COLOUR( image.at( 32, 32 ), 0xffc000, 2 ); // clamped red
	image = bump( "bump-sideways", sideways, dark, bright, orange, 32, g_matrix4_identity );
	CHECK_COLOUR( image.at( 32, 32 ), 0x000000, 3 );
	image = bump( "bump-sideways-light", sideways, dark, bright, orange, 100000, g_matrix4_identity );
	CHECK_COLOUR( image.at( 32, 32 ), 0x804000, 2 );
	image = bump( "bump-attenuation", flat, dark, halfZ, orange, 32, g_matrix4_identity );
	CHECK_COLOUR( image.at( 32, 32 ), 0x804000, 1 );
	image = bump( "bump-attenuation-far", flat, dark, halfZ, orange, 32, matrix4_translation_for_vec3( Vector3( 0, 0, .5f ) ) );
	CHECK_COLOUR( image.at( 32, 32 ), 0x402000, 1 );
	for ( const TextureId id : { diffuse, flat, sideways, dark, bright, halfZ } )
		g_draw.destroyTexture( id );
}

// ---- occlusion points

static void testOcclusionPoints(){
	for ( const int samples : { 1, 4 } )
	{
		const Image image = render( "occlusion-points" + std::to_string( samples ), []( DrawContext& context ){
			context.state.depthTest = context.state.depthWrite = true;
			context.colour = Colour( 0, 0, 1 );
			rectangle( context, 0, 0, 30, 64, 0 );
			context.state.pointSize = 6;
			const double positions[][3] = { { 10, 10, 50 }, { 10, 30, -50 }, { 30, 10, -50 }, { 50, 10, -50 }, { 30, 30, 50 }, { 27, 45, -50 } };
			context.drawOcclusionPoints( { positions, sizeof( positions[0] ), Attribute::Double3 }, 5, Colour( 0, 1, 0 ), Colour( 1, 0, 0 ) );
			context.drawOcclusionPoints( { positions[5], sizeof( positions[0] ), Attribute::Double3 }, 1, Colour( 1, 1, 0 ), Colour( 1, 0, 1 ) );
			context.state.depthTest = false; // something without depth in between
			context.colour = Colour( 0, 1, 1 );
			rectangle( context, 50, 60, 60, 64, 0 );
			context.colour = Colour( 0, 0, 1 );
			context.state.depthTest = true;
			context.modelview[13] = 15; // other matrices
			context.drawOcclusionPoints( { positions[5], sizeof( positions[0] ), Attribute::Double3 }, 1, Colour( 1, 1, 0 ), Colour( 1, 0, 1 ) );
			context.modelview[13] = 0;
			// drawing goes on, with the depth from before
			rectangle( context, 40, 40, 60, 60, -10 );
			context.colour = Colour( 1, 1, 1 );
			rectangle( context, 5, 50, 60, 55, -20 );
			context.drawOcclusionPoints( { positions[5], sizeof( positions[0] ), Attribute::Double3 }, 0, Colour(), Colour() );
		}, samples );
		const auto circle = [&]( int x, int y ){ return image.at( x - 1, y - 1 ) == image.at( x + 1, y + 1 ) ? image.at( x, y ) : 0; };
		CHECK( circle( 10, 10 ) == c_green ); // in front
		CHECK( circle( 10, 30 ) == c_red ); // behind
		CHECK( image.at( 28, 10 ) == c_green && image.at( 31, 10 ) == c_green ); // half behind: all of it is visible
		CHECK( circle( 50, 10 ) == c_green );
		CHECK( circle( 30, 30 ) == c_green );
		CHECK( circle( 27, 45 ) == 0xff00ff ); // touches the edge, but is behind
		CHECK( circle( 27, 60 ) == 0xff00ff );
		CHECK( image.count( 0x00ffff ) == 40 );
		CHECK( image.at( 45, 52 ) == c_blue && image.at( 35, 52 ) == c_white && image.at( 10, 52 ) == c_blue );
		if ( samples == 1 ) {
			CHECK( image.count( c_red ) == 36 );
			CHECK( image.count( c_green ) == 4 * 36 );
		}
	}
	// without a depth buffer everything is visible
	View view( g_draw );
	view.resize( 32, 32, 1, false );
	const Image image = render( "occlusion-points-no-depth", view, []( DrawContext& context ){
		context.pixelMatrices();
		context.state.depthTest = context.state.depthWrite = true;
		rectangle( context, 0, 0, 32, 32, 50 );
		context.state.pointSize = 6;
		const Vector3 position( 10, 10, 0 );
		context.drawOcclusionPoints( { position.data(), sizeof( position ), Attribute::Float3 }, 1, Colour( 0, 1, 0 ), Colour( 1, 0, 0 ) );
	} );
	CHECK( image.count( c_green ) == 36 );
}

// ---- text

static void testText(){
	CHECK( g_draw.fontHeight() == 16 );
	CHECK( g_draw.fontAscent() + g_draw.fontDescent() == 16 && g_draw.fontDescent() > 0 );
	CHECK( g_draw.textWidth( "" ) == 0 && g_draw.textWidth( "ii" ) > 0 && g_draw.textWidth( "WWW" ) > g_draw.textWidth( "W" ) * 2 );
	for ( const int samples : { 1, 4 } )
	{
		const Image image = render( "text" + std::to_string( samples ), []( DrawContext& context ){
			context.state.depthTest = true; // text ignores the state
			context.state.fill = false;
			context.colour = Colour( 1, 0, 0 );
			context.drawText( Vector3( 10, 20, 0 ), "HLgp" );
			context.colour = Colour( 0, 1, 0 );
			context.drawText( Vector3( 10.3f, 39.8f, 0 ), "H" );
			context.drawText( Vector3( -1, 10, 0 ), "outside" );
			context.drawText( Vector3( 10, 65, 0 ), "outside" );
			context.drawText( Vector3( 10, 10, 200 ), "outside" );
			context.drawText( Vector3( 60, 0, 0 ), "W\xc3\xa4" );
			context.state.colourWrite = false;
			context.drawText( Vector3( 80, 0, 0 ), "H" );
			context.state.colourWrite = true;
			loop( context, 50.5f, 40.5f, 60.5f, 50.5f ); // the state is as before
		}, samples, 128, 64 );
		// the bottom of the line is at the position: g and p end there, H stands above
		const int baseline = 20 + g_draw.fontDescent();
		int lowest = 64, left = 128;
		for ( int y = 0; y < 38; ++y )
			for ( int x = 0; x < 60; ++x )
				if ( image.at( x, y ) >> 16 > 100 ) {
					lowest = std::min( lowest, y );
					left = std::min( left, x );
				}
		CHECK( lowest >= 20 && lowest < 20 + g_draw.fontDescent() );
		CHECK( left >= 10 && left <= 13 );
		CHECK( image.count( c_black, 10, 10, 10 + g_draw.textWidth( "H" ), baseline ) == ( baseline - 10 ) * g_draw.textWidth( "H" ) );
		int bright = 0;
		for ( int x = 10; x < 20; ++x )
			bright += ( image.at( x, baseline ) >> 16 ) > 100;
		CHECK( bright >= 2 );
		// the same pixels, two whole pixels away
		for ( int y = 0; y < 16; ++y )
			for ( int x = 10; x < 10 + g_draw.textWidth( "H" ); ++x )
				CHECK( image.at( x, 20 + y ) >> 16 == ( image.at( x, 40 + y ) >> 8 & 255 ) );
		CHECK( image.count( c_black, 0, 0, 10 ) == 640 );
		CHECK( image.count( c_black, 60, 0, 70, 10 ) < 100 );
		CHECK( image.count( c_black, 80, 0, 90, 10 ) < 100 );
	}
	const Image black = render( "text-blended", []( DrawContext& context ){
		context.colour = Colour( 1, 1, 1 );
		rectangle( context, 0, 0, 64, 64 );
		context.colour = Colour( 0, 0, 0 );
		context.drawText( Vector3( 5, 20, 0 ), "black" );
	} );
	CHECK( black.count( c_white ) > 3000 && black.count( c_white ) < 4000 );

	unsigned int width = 0, height = 0;
	const TextureId label = g_draw.createLabel( "Label", Colour( 0, .5f, 1 ), width, height );
	CHECK( label != 0 && width == unsigned( g_draw.textWidth( "Label" ) + 2 ) && height == 18 );
	const Image image = render( "label", [&]( DrawContext& context ){
		context.colour = Colour( .5f, .5f, .5f );
		rectangle( context, 0, 0, 256, 64 );
		context.colour = Colour();
		context.state.blend = true;
		context.state.texture = label;
		context.begin( Primitive::Quads );
		context.setTexcoord( 0, 1 );
		context.vertex( 10, 10 );
		context.setTexcoord( 1, 1 );
		context.vertex( 10 + width * 3.f, 10 );
		context.setTexcoord( 1, 0 );
		context.vertex( 10 + width * 3.f, 10.f + height );
		context.setTexcoord( 0, 0 );
		context.vertex( 10, 10.f + height );
		context.end();
	}, 1, 256, 64 );
	const uint32_t variants[3] = { 0x0080ff, 0xffff00, 0xff8000 };
	for ( int i = 0; i < 3; ++i )
	{
		int text = 0, shadow = 0;
		for ( int y = 10; y < 28; ++y )
			for ( int x = 10 + i * width; x < 10 + int( width ) * ( i + 1 ); ++x )
			{
				text += image.at( x, y ) == variants[i];
				shadow += image.at( x, y ) == c_black;
			}
		CHECK( text >= 8 && shadow >= 5 );
	}
	g_draw.destroyTexture( label );
	CHECK( g_draw.createLabel( "", Colour(), width, height ) == 0 && width == 0 && height == 0 );
}

// ---- views

static void testViews(){
	for ( const int samples : { 1, 2, 4, 8 } )
	{
		View view( g_draw );
		CHECK( view.resize( 40, 30, samples ) );
		CHECK( !view.resize( 40, 30, samples ) );
		CHECK( int( view.samples() ) <= samples && ( samples > 4 || int( view.samples() ) == samples ) );
		const std::string name = "view" + std::to_string( samples );
		Image image = render( name + "-new", view, []( DrawContext& context ){
			CHECK( context.width() == 40 && context.height() == 30 );
		} );
		CHECK( image.count( c_black ) == 1200 );
		image = render( name + "-cleared", view, []( DrawContext& context ){
			const Colour colour( 1, 0, 0, .5f );
			context.state.colourWrite = context.state.depthWrite = false; // don't apply
			context.clear( &colour, true );
			context.state = State();
			context.pixelMatrices();
			context.state.depthTest = context.state.depthWrite = true;
			context.colour = Colour( 0, 1, 0 );
			rectangle( context, 0, 0, 10, 10 );
		} );
		CHECK( image.count( c_red ) == 1100 && image.count( c_green ) == 100 );
		// the content and depth are kept
		image = render( name + "-kept", view, []( DrawContext& context ){
			context.pixelMatrices();
			context.state.depthTest = context.state.depthWrite = true;
			context.colour = Colour( 0, 0, 1 );
			rectangle( context, 5, 5, 15, 15, -10 );
		} );
		CHECK( image.count( c_red ) == 1025 && image.count( c_green ) == 100 && image.count( c_blue ) == 75 );
		image = render( name + "-overlay", view, []( DrawContext& context ){
			context.pixelMatrices();
			context.state.depthTest = true; // there is no depth buffer
			rectangle( context, 0, 0, 20, 1, -99 );
			context.colour = Colour( 1, 1, 0, 0 );
			context.state.lineWidth = 1;
			line( context, 0, 20.5f, 40, 20.5f );
		}, true );
		CHECK( image.count( c_white ) == 20 && image.row( 20, 0, 40 ) == std::string( 40, '#' ) && image.at( 7, 20 ) == 0xffff00 && image.count( c_blue ) == 75 );
		image = render( name + "-without-overlay", view, []( DrawContext& context ){
			context.clear( nullptr, true ); // only the depth
			context.pixelMatrices();
			context.state.depthTest = context.state.depthWrite = true;
			context.colour = Colour( 1, 1, 1 );
			rectangle( context, 0, 0, 5, 5, -50 );
		} );
		CHECK( image.count( c_red ) == 1025 && image.count( c_green ) == 75 && image.count( c_blue ) == 75 && image.count( c_white ) == 25 );
		image = render( name + "-cleared-colour", view, []( DrawContext& context ){
			context.pixelMatrices();
			rectangle( context, 0, 0, 40, 30 );
			const Colour colour( 0, 0, 1 );
			context.clear( &colour, false ); // only the colours
			context.state.depthTest = true;
			context.colour = Colour( 0, 1, 0 );
			rectangle( context, 0, 0, 10, 10, -60 );
		} );
		CHECK( image.count( c_blue ) == 1125 && image.count( c_green ) == 75 );
		CHECK( view.resize( 20, 20, samples ) );
		image = render( name + "-overlay-first", view, []( DrawContext& context ){
			context.pixelMatrices();
			rectangle( context, 0, 0, 5, 5 );
		}, true );
		CHECK( image.count( c_white ) == 25 && image.count( c_black ) == 375 );
	}

	// several views and passes in one command buffer
	View first( g_draw ), second( g_draw );
	first.resize( 32, 32, 4 );
	second.resize( 48, 16, 1 );
	const auto pixels = g_device.read( 32, 32, [&]( RICmd& cmd ) -> RITexture& {
		first.render( cmd, []( DrawContext& context ){
			context.pixelMatrices();
			context.colour = Colour( 1, 0, 0 );
			rectangle( context, 0, 0, 16, 32 );
		} );
		second.render( cmd, []( DrawContext& context ){
			context.pixelMatrices();
			rectangle( context, 0, 0, 10, 10 );
		} );
		first.render( cmd, []( DrawContext& context ){
			context.pixelMatrices();
			context.colour = Colour( 0, 1, 0 );
			rectangle( context, 16, 0, 32, 32 );
		} );
		return first.texture();
	} );
	const Image both = finish( "view-twice", { 32, 32, pixels } );
	CHECK( both.count( c_red ) == 512 && both.count( c_green ) == 512 );
	const Image other = render( "view-second", second, []( DrawContext& ){} );
	CHECK( other.count( c_white ) == 100 );
}

static void testMatrices(){
	const Image image = render( "matrices", []( DrawContext& context ){
		{
			const MatrixScope scope( context );
			context.modelview = matrix4_translation_for_vec3( Vector3( 10, 20, 0 ) );
			rectangle( context, 0, 0, 5, 5 );
			context.colour = Colour( 1, 0, 0 );
			context.modelview[0] = 2;
			rectangle( context, 5, 0, 10, 5 ); // x 20..30
			context.projection = g_matrix4_identity;
			context.modelview = g_matrix4_identity;
			context.colour = Colour( 0, 1, 0 );
			rectangle( context, .5f, .5f, 1, 1 ); // x, y 48..64
		}
		context.colour = Colour( 0, 0, 1 );
		rectangle( context, 0, 0, 5, 5 );
	} );
	CHECK( image.count( c_white, 10, 20, 15, 25 ) == 25 && image.count( c_white ) == 25 );
	CHECK( image.count( c_red, 20, 20, 30, 25 ) == 50 && image.count( c_red ) == 50 );
	CHECK( image.count( c_green, 48, 48 ) == 256 && image.count( c_blue, 0, 0, 5, 5 ) == 25 );
}

static void testStreaming(){
	// memory can be used again after each call, and more than one buffer is needed
	const Image image = render( "streaming", []( DrawContext& context ){
		std::vector<Vertex2> vertices( 4 );
		for ( int y = 0; y < 256; ++y )
			for ( int x = 0; x < 256; ++x )
			{
				context.colour = Colour( x / 255.f, y / 255.f, 0 );
				vertices = { { float( x ), float( y ) }, { x + 1.f, float( y ) }, { x + 1.f, y + 1.f }, { float( x ), y + 1.f } };
				context.draw( Primitive::Quads, arrays2( vertices ), 0, 4 );
				if ( x % 64 == 0 ) {
					context.draw( Primitive::Lines, arrays2( vertices ), 0, 0 );
				}
			}
		vertices.assign( 4, { 1e9f, 1e9f } );
	}, 1, 256, 256 );
	int wrong = 0;
	for ( int y = 0; y < 256; ++y )
		for ( int x = 0; x < 256; ++x )
			wrong += image.at( x, y ) != uint32_t( x << 16 | y << 8 );
	CHECK( wrong == 0 );

	// more lines than one GPU draw call takes
	const Image lines = render( "streaming-lines", []( DrawContext& context ){
		std::vector<Vertex2> vertices;
		for ( int y = 0; y < 512; ++y )
			for ( int x = 0; x < 512; x += 2 )
			{
				vertices.push_back( { float( x ), y + .5f } );
				vertices.push_back( { x + 1.f, y + .5f } );
			}
		context.draw( Primitive::Lines, arrays2( vertices ), 0, vertices.size() );
	}, 1, 512, 512 );
	CHECK( lines.count( c_white ) == 512 * 256 );
}

// ---- time

static double milliseconds(){
	return std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now().time_since_epoch() ).count();
}

static void measure( const char* name, int samples, const Draw& draw ){
	View view( g_draw );
	view.resize( 1920, 1080, samples );
	double bestCpu = 1e9, bestGpu = 1e9;
	std::vector<uint8_t> pixels;
	for ( int i = 0; i < 8; ++i )
	{
		double cpu = 0, gpu = 0;
		pixels = g_device.read( 1920, 1080, [&]( RICmd& cmd ) -> RITexture& {
			const double begin = milliseconds();
			view.render( cmd, [&]( DrawContext& context ){
				const Colour black( 0, 0, 0 );
				context.clear( &black, true );
				context.pixelMatrices();
				draw( context );
			} );
			cpu = milliseconds() - begin;
			return view.texture();
		}, &gpu );
		bestCpu = std::min( bestCpu, cpu );
		bestGpu = std::min( bestGpu, gpu );
	}
	const std::string label = std::string( name ) + "-" + std::to_string( samples );
	finish( "time-" + label, { 1920, 1080, pixels } );
	printf( "%-26s CPU %6.2f ms, GPU %6.2f ms\n", label.c_str(), bestCpu, bestGpu );
}

static void testTime(){
	constexpr int c_loops = 100000;
	std::vector<float> loops;
	for ( int i = 0; i < c_loops; ++i )
	{
		const float x = i % 400 * 4.8f + .5f, y = i / 400 * 4.3f + .5f;
		for ( const Vertex2 corner : { Vertex2{ 0, 0 }, { 3, 0 }, { 3, 3 }, { 0, 3 } } )
			loops.insert( loops.end(), { x + corner.x, y + corner.y, 0 } );
	}
	const auto drawLoops = [&]( DrawContext& context ){
		Arrays arrays;
		arrays.position = { nullptr, 12, Attribute::Float3 };
		for ( int i = 0; i < c_loops; ++i )
		{
			arrays.position.data = &loops[size_t( i ) * 12];
			context.draw( Primitive::LineLoop, arrays, 0, 4 );
		}
	};
	const auto drawColouredLoops = [&]( DrawContext& context ){
		Arrays arrays;
		arrays.position = { nullptr, 12, Attribute::Float3 };
		for ( int i = 0; i < c_loops; ++i )
		{
			arrays.position.data = &loops[size_t( i ) * 12];
			context.colour = Colour( 1, ( i & 15 ) / 15.f, 0 );
			context.draw( Primitive::LineLoop, arrays, 0, 4 );
		}
	};
	const auto drawOutlines = [&]( DrawContext& context ){
		Arrays arrays;
		arrays.position = { nullptr, 12, Attribute::Float3 };
		context.state.fill = false;
		context.state.cull = true;
		for ( int i = 0; i < c_loops; ++i )
		{
			arrays.position.data = &loops[size_t( i ) * 12];
			context.draw( Primitive::Polygon, arrays, 0, 4 );
		}
	};

	struct MeshVertex
	{
		float position[3], normal[3], texcoord[2];
	};
	constexpr uint32_t c_columns = 1000, c_rows = 250; // * 2 triangles
	std::vector<MeshVertex> mesh;
	std::vector<uint32_t> indices;
	for ( uint32_t y = 0; y <= c_rows; ++y )
		for ( uint32_t x = 0; x <= c_columns; ++x )
		{
			mesh.push_back( { { x * 1.92f, y * 4.32f, 0 }, { 0, 0, 1 }, { x / 32.f, y / 32.f } } );
			if ( x < c_columns && y < c_rows ) {
				const uint32_t a = y * ( c_columns + 1 ) + x, b = a + c_columns + 1;
				indices.insert( indices.end(), { a, a + 1, b + 1, a, b + 1, b } );
			}
		}
	CHECK( indices.size() == 1500000 );
	std::vector<uint8_t> checker;
	for ( int i = 0; i < 64 * 64; ++i )
	{
		const uint8_t value = ( ( i % 64 / 8 ) ^ ( i / 64 / 8 ) ) & 1 ? 255 : 100;
		checker.insert( checker.end(), { value, value, 255, 255 } );
	}
	TextureDesc desc;
	desc.width = desc.height = 64;
	desc.pixels = checker.data();
	desc.mipmaps = true;
	desc.filter = Filter::LinearMipmapLinear;
	const TextureId id = g_draw.createTexture( desc );
	const auto drawMesh = [&]( DrawContext& context ){
		context.state.texture = id;
		context.state.lighting = context.state.depthTest = context.state.depthWrite = true;
		Arrays arrays;
		arrays.position = { mesh[0].position, sizeof( MeshVertex ), Attribute::Float3 };
		arrays.normal = { mesh[0].normal, sizeof( MeshVertex ), Attribute::Float3 };
		arrays.texcoord = { mesh[0].texcoord, sizeof( MeshVertex ), Attribute::Float2 };
		context.drawIndexed( Primitive::Triangles, arrays, indices.data(), indices.size() );
	};
	const TextureId second = g_draw.createTexture( desc );
	const auto drawFaces = [&]( DrawContext& context ){ // 100000 polygons, a texture for each 100
		context.state.lighting = context.state.depthTest = context.state.depthWrite = context.state.cull = true;
		const float normal[] = { 0, 0, 1 }, texcoords[] = { 0, 0, 1, 0, 1, 1, 0, 1 };
		std::vector<float> normals;
		for ( int i = 0; i < 4; ++i )
			normals.insert( normals.end(), normal, normal + 3 );
		Arrays arrays;
		arrays.position = { nullptr, 12, Attribute::Float3 };
		arrays.normal = { normals.data(), 12, Attribute::Float3 };
		arrays.texcoord = { texcoords, 8, Attribute::Float2 };
		for ( int i = 0; i < c_loops; ++i )
		{
			context.state.texture = i / 100 % 2 ? id : second;
			arrays.position.data = &loops[size_t( i ) * 12];
			context.draw( Primitive::Polygon, arrays, 0, 4 );
		}
	};
	const auto drawChanges = [&]( DrawContext& context ){ // 10000 polygons, each with another texture and matrix than the last one
		const float texcoords[] = { 0, 0, 1, 0, 1, 1, 0, 1 };
		Arrays arrays;
		arrays.position = { nullptr, 12, Attribute::Float3 };
		arrays.texcoord = { texcoords, 8, Attribute::Float2 };
		for ( int i = 0; i < 10000; ++i )
		{
			context.state.texture = i % 2 ? id : second;
			context.modelview[12] = i % 3 * .1f;
			arrays.position.data = &loops[size_t( i ) * 12];
			context.draw( Primitive::Polygon, arrays, 0, 4 );
		}
	};
	const auto drawPoints = [&]( DrawContext& context ){ // the 8 corners of 10000 brushes, half of them are hidden
		context.state.depthTest = context.state.depthWrite = true;
		context.colour = Colour( 0, 0, .5f );
		rectangle( context, 0, 0, 960, 1080, 10 );
		context.state.pointSize = 4;
		for ( int i = 0; i < 10000; ++i )
			context.drawOcclusionPoints( { &loops[size_t( i ) * 24], 12, Attribute::Float3 }, 8, Colour( 0, 1, 0 ), Colour( 1, 0, 0 ) );
	};
	for ( const int samples : { 1, 4 } )
	{
		measure( "changes", samples, drawChanges );
		measure( "occlusion-points", samples, drawPoints );
		measure( "loops", samples, drawLoops );
		measure( "loops-coloured", samples, drawColouredLoops );
		measure( "outlines-culled", samples, drawOutlines );
		measure( "faces", samples, drawFaces );
		measure( "mesh", samples, drawMesh );
	}
	g_draw.destroyTexture( id );
	g_draw.destroyTexture( second );
}

int main( int argc, char* argv[] ){
	StdioOutputStream out( stdout ), err( stderr );
	GlobalOutputStream::instance().setOutputStream( out );
	GlobalWarningStream::instance().setOutputStream( err );
	GlobalErrorStream::instance().setOutputStream( err );
	if ( argc < 2 ) {
		fprintf( stderr, "usage: %s <data directory with trailing slash> [directory for images]\n", argv[0] );
		return 1;
	}
	const std::string data = argv[1];
	g_output = argc > 2 ? argv[2] : "";
	if ( !g_device.init( "gfx-test" ) || !g_draw.init( g_device, data + "shaders/", data + "fonts/Roboto-Medium.ttf", 16 ) ) {
		return 1;
	}
	testPolygons();
	testLines();
	testPoints();
	testColours();
	testBlend();
	testDepth();
	testCull();
	testOutlines();
	testLight();
	testTextures();
	testMipmaps();
	testCompression();
	testAlphaTest();
	testFog();
	testStipple();
	testOffset();
	testPrograms();
	testOcclusionPoints();
	testText();
	testViews();
	testMatrices();
	testStreaming();
	testTime();
	g_draw.shutdown();
	g_device.shutdown();
	printf( "gfx-test: %d checks, %d failed\n", g_checks, g_failures );
	return g_failures == 0 ? 0 : 1;
}
