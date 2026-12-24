#pragma once

/// \file
/// \brief One texture with everything the UI draws often: glyphs, icons and a white area.

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct stbtt_fontinfo;

namespace ui
{
struct AtlasRegion
{
	uint16_t x{}, y{}, w{}, h{};
	explicit operator bool() const {
		return w != 0;
	}
};

class Atlas
{
public:
	static constexpr int c_size = 2048;

	Atlas();

	/// \brief Allocates space and copies \p rgba there. The result is empty if the atlas is full.
	AtlasRegion add( int width, int height, const uint8_t* rgba );
	/// \brief Drops the content, if something did not fit. Call only between frames.
	/// \return true if all regions became invalid
	bool resetIfFull();
	bool full() const {
		return m_full;
	}
	AtlasRegion white() const {
		return m_white;
	}

	/// \brief Rows changed since the last call.
	bool takeDirtyRows( int& begin, int& end );
	const uint8_t* row( int y ) const {
		return &m_pixels[size_t( y ) * c_size * 4];
	}

private:
	void clear();

	std::vector<uint8_t> m_pixels;
	int m_x{}, m_y{}, m_shelf{};
	int m_dirtyBegin{}, m_dirtyEnd{};
	bool m_full{};
	AtlasRegion m_white;
};

class Font
{
public:
	struct Glyph
	{
		AtlasRegion region;
		int left{}, top{}; // offset from the pen position at the top of the line
		float advance{};
	};

	Font( Atlas& atlas ) : m_atlas( atlas ){
	}
	~Font();
	Font( const Font& ) = delete;
	Font& operator=( const Font& ) = delete;

	bool load( const std::string& path );
	/// \param size line height in pixels
	void setSize( int size );
	void forgetGlyphs(){
		m_glyphs.clear();
	}

	int height() const {
		return m_height;
	}
	/// \brief Distance between the top of the line and the baseline.
	int ascent() const {
		return m_baseline;
	}
	/// \brief Width in pixels.
	int width( std::string_view text );
	/// \brief Byte index of the character boundary closest to \p x.
	size_t indexAt( std::string_view text, int x );
	const Glyph& glyph( uint32_t character );

private:
	Atlas& m_atlas;
	std::vector<uint8_t> m_file;
	stbtt_fontinfo* m_info{};
	int m_height{};
	float m_scale{};
	int m_baseline{};
	std::unordered_map<uint32_t, Glyph> m_glyphs;
};

/// \brief SVG icons, rasterized at the sizes they are used in.
/// \brief Draws an SVG file into a square of RGBA8 with straight alpha. Embedded bitmaps are ignored.
/// \return empty if it can't be loaded
std::vector<uint8_t> rasterizeSvg( const std::string& path, int size );

class Icons
{
public:
	explicit Icons( Atlas& atlas ) : m_atlas( atlas ){
	}
	void setPath( std::string path ){
		m_path = std::move( path );
	}
	void forget(){
		m_regions.clear();
	}
	/// \brief Replaces the light grey of the icons, which is invisible on a light background.
	void setLight( bool light ){
		if ( m_light != light ) {
			m_light = light;
			forget();
		}
	}
	/// \param name file name in the icon directory, or a builtin name starting with ':'
	AtlasRegion get( const std::string& name, int size );

private:
	Atlas& m_atlas;
	std::string m_path;
	bool m_light{};
	std::map<std::pair<std::string, int>, AtlasRegion> m_regions;
};
}
