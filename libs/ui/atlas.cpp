#include "atlas.h"

#include "utf8.h"

#include "stream/textstream.h"
#include "itextstream.h"
#include "os/path.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#if defined( __GNUC__ )
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-align"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "extern/stb_truetype.h"
#define NANOSVG_IMPLEMENTATION
#include "extern/nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "extern/nanosvgrast.h"
#if defined( __GNUC__ )
#pragma GCC diagnostic pop
#endif

namespace ui
{
Atlas::Atlas() : m_pixels( size_t( c_size ) * c_size * 4 ){
	clear();
}

void Atlas::clear(){
	std::fill( m_pixels.begin(), m_pixels.end(), 0 );
	m_x = m_y = 1;
	m_shelf = 0;
	m_full = false;
	const std::vector<uint8_t> white( 4 * 4 * 4, 255 );
	const AtlasRegion region = add( 4, 4, white.data() );
	// the inside, so that filtering does not reach the border
	m_white = { uint16_t( region.x + 1 ), uint16_t( region.y + 1 ), 2, 2 };
	m_dirtyBegin = 0;
	m_dirtyEnd = c_size;
}

bool Atlas::resetIfFull(){
	if ( !m_full ) {
		return false;
	}
	clear();
	return true;
}

AtlasRegion Atlas::add( int width, int height, const uint8_t* rgba ){
	if ( m_x + width + 1 > c_size ) {
		m_x = 1;
		m_y += m_shelf + 1;
		m_shelf = 0;
	}
	if ( width + 2 > c_size || m_y + height + 1 > c_size ) {
		m_full = true;
		return {};
	}
	const AtlasRegion region{ uint16_t( m_x ), uint16_t( m_y ), uint16_t( width ), uint16_t( height ) };
	for ( int y = 0; y < height; ++y )
		memcpy( &m_pixels[( size_t( m_y + y ) * c_size + m_x ) * 4], rgba + size_t( y ) * width * 4, size_t( width ) * 4 );
	m_dirtyBegin = std::min( m_dirtyBegin, m_y );
	m_dirtyEnd = std::max( m_dirtyEnd, m_y + height );
	m_x += width + 1;
	m_shelf = std::max( m_shelf, height );
	return region;
}

bool Atlas::takeDirtyRows( int& begin, int& end ){
	if ( m_dirtyBegin >= m_dirtyEnd ) {
		return false;
	}
	begin = m_dirtyBegin;
	end = m_dirtyEnd;
	m_dirtyBegin = c_size;
	m_dirtyEnd = 0;
	return true;
}

static bool readFile( const std::string& path, std::vector<uint8_t>& data ){
	FILE* file = fopen( path.c_str(), "rb" );
	if ( file == nullptr ) {
		return false;
	}
	uint8_t buffer[16384];
	for ( size_t size; ( size = fread( buffer, 1, sizeof( buffer ), file ) ) != 0; )
		data.insert( data.end(), buffer, buffer + size );
	fclose( file );
	return true;
}

Font::~Font(){
	delete m_info;
}

bool Font::load( const std::string& path ){
	if ( !readFile( path, m_file ) ) {
		globalErrorStream() << "ui: failed to open font " << path.c_str() << '\n';
		return false;
	}
	m_info = new stbtt_fontinfo;
	return !m_file.empty() && stbtt_InitFont( m_info, m_file.data(), stbtt_GetFontOffsetForIndex( m_file.data(), 0 ) );
}

void Font::setSize( int size ){
	m_height = size;
	m_scale = stbtt_ScaleForPixelHeight( m_info, float( size ) );
	int ascent;
	stbtt_GetFontVMetrics( m_info, &ascent, nullptr, nullptr );
	m_baseline = int( std::lround( ascent * m_scale ) );
	m_glyphs.clear();
}

const Font::Glyph& Font::glyph( uint32_t character ){
	const auto found = m_glyphs.find( character );
	if ( found != m_glyphs.end() ) {
		return found->second;
	}
	Glyph glyph;
	int advance;
	const int index = stbtt_FindGlyphIndex( m_info, int( character ) );
	stbtt_GetGlyphHMetrics( m_info, index, &advance, nullptr );
	glyph.advance = character == '\t' ? this->glyph( ' ' ).advance * 4 : advance * m_scale;
	if ( character >= 32 ) {
		int width = 0, height = 0;
		uint8_t* coverage = stbtt_GetGlyphBitmap( m_info, m_scale, m_scale, index, &width, &height, &glyph.left, &glyph.top );
		if ( coverage != nullptr ) {
			std::vector<uint8_t> rgba( size_t( width ) * height * 4, 255 );
			for ( size_t i = 0; i < size_t( width ) * height; ++i )
				rgba[i * 4 + 3] = coverage[i];
			glyph.region = m_atlas.add( width, height, rgba.data() );
			stbtt_FreeBitmap( coverage, nullptr );
		}
		glyph.top += m_baseline;
	}
	return m_glyphs.emplace( character, glyph ).first->second;
}

int Font::width( std::string_view text ){
	float width = 0;
	for ( size_t at = 0; at < text.size(); )
		width += glyph( utf8::next( text, at ) ).advance;
	return int( std::ceil( width ) );
}

size_t Font::indexAt( std::string_view text, int x ){
	float position = 0;
	for ( size_t at = 0; at < text.size(); )
	{
		const size_t begin = at;
		const float advance = glyph( utf8::next( text, at ) ).advance;
		if ( x < position + advance / 2 ) {
			return begin;
		}
		position += advance;
	}
	return text.size();
}

static const char* builtinIcon( const std::string& name ){
	if ( name == ":close" ) {
		return "<svg viewBox='0 0 16 16'><path d='M4.5 4.5L11.5 11.5M11.5 4.5L4.5 11.5' stroke='#fff' stroke-width='1.6'/></svg>";
	}
	if ( name == ":check" ) {
		return "<svg viewBox='0 0 16 16'><path d='M3.5 8.5L6.5 11.5L12.5 4.5' fill='none' stroke='#fff' stroke-width='2'/></svg>";
	}
	if ( name == ":right" ) {
		return "<svg viewBox='0 0 16 16'><path d='M6 4L11 8L6 12Z' fill='#fff'/></svg>";
	}
	if ( name == ":down" ) {
		return "<svg viewBox='0 0 16 16'><path d='M4 6L12 6L8 11Z' fill='#fff'/></svg>";
	}
	if ( name == ":up" ) {
		return "<svg viewBox='0 0 16 16'><path d='M4 10L12 10L8 5Z' fill='#fff'/></svg>";
	}
	if ( name == ":dot" ) {
		return "<svg viewBox='0 0 16 16'><circle cx='8' cy='8' r='4' fill='#fff'/></svg>";
	}
	if ( name == ":circle" ) {
		return "<svg viewBox='0 0 16 16'><circle cx='8' cy='8' r='7' fill='#fff'/></svg>";
	}
	return nullptr;
}

/// \param file text of the image, terminated by '\0'
static std::vector<uint8_t> rasterize( std::vector<uint8_t>& file, int size ){
	std::vector<uint8_t> pixels;
	NSVGimage* image = nsvgParse( reinterpret_cast<char*>( file.data() ), "px", 96 );
	if ( image != nullptr && image->width > 0 && image->height > 0 && size > 0 ) {
		const float scale = size / std::max( image->width, image->height );
		pixels.resize( size_t( size ) * size * 4 );
		NSVGrasterizer* rasterizer = nsvgCreateRasterizer();
		nsvgRasterize( rasterizer, image, ( size - image->width * scale ) / 2, ( size - image->height * scale ) / 2, scale, pixels.data(), size, size, size * 4 );
		nsvgDeleteRasterizer( rasterizer );
	}
	if ( image != nullptr ) {
		nsvgDelete( image );
	}
	return pixels;
}

std::vector<uint8_t> rasterizeSvg( const std::string& path, int size ){
	std::vector<uint8_t> file;
	if ( !readFile( path, file ) ) {
		return {};
	}
	file.push_back( '\0' );
	return rasterize( file, size );
}

AtlasRegion Icons::get( const std::string& name, int size ){
	const auto key = std::make_pair( name, size );
	const auto found = m_regions.find( key );
	if ( found != m_regions.end() ) {
		return found->second;
	}
	AtlasRegion region;
	std::vector<uint8_t> file, pixels;
	if ( const char* builtin = builtinIcon( name ) ) {
		file.assign( builtin, builtin + strlen( builtin ) );
	}
	else if ( readFile( ( path_is_absolute( name.c_str() ) ? "" : m_path ) + name.substr( 0, name.rfind( '.' ) ) + ".svg", file ) && m_light ) { // whatever type the caller names
		constexpr std::string_view grey = "#c0c0c0", replacement = "#505050";
		const auto same = []( uint8_t a, char b ){ return ( a >= 'A' && a <= 'Z' ? a + 32 : a ) == b; };
		for ( auto at = file.begin(); ( at = std::search( at, file.end(), grey.begin(), grey.end(), same ) ) != file.end(); )
			at = std::copy( replacement.begin(), replacement.end(), at );
	}
	if ( !file.empty() ) {
		file.push_back( '\0' );
		pixels = rasterize( file, size );
	}
	if ( !pixels.empty() ) {
		region = m_atlas.add( size, size, pixels.data() );
	}
	else{
		globalWarningStream() << "ui: failed to load icon " << name.c_str() << '\n';
	}
	m_regions.emplace( key, region ); // failures too, to warn once
	return region;
}
}
