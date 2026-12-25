#pragma once

/// \file
/// \brief Compresses images to the block formats BC1, BC2 and BC3, which are also known as S3TC DXT1, DXT3 and DXT5.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <thread>

#if defined( __GNUC__ )
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-align"
#pragma GCC diagnostic ignored "-Wcast-qual"
#endif
#define STB_DXT_IMPLEMENTATION
#define STB_DXT_STATIC
#include "ui/extern/stb_dxt.h"
#if defined( __GNUC__ )
#pragma GCC diagnostic pop
#endif

namespace gfx
{
enum class BlockFormat : uint8_t { BC1, BC2, BC3 };

constexpr uint32_t blockBytes( BlockFormat format ){
	return format == BlockFormat::BC1 ? 8 : 16;
}

namespace detail
{
/// \brief BC1 block with transparent pixels, which stb_dxt does not know: its third index is transparent black.
/// \param block the colours; alpha is the one of the image
/// \param transparent bit per pixel, at least one is set
inline void compressTransparentBlock( uint8_t ( &block )[64], uint32_t transparent, uint8_t* out ){
	int sum[3]{}, count = 0;
	bool constant = true;
	const uint8_t* first = nullptr;
	for ( int i = 0; i < 16; ++i )
		if ( !( transparent >> i & 1 ) ) {
			const uint8_t* pixel = block + i * 4;
			if ( first == nullptr ) {
				first = pixel;
			}
			constant = constant && memcmp( pixel, first, 3 ) == 0;
			for ( int c = 0; c < 3; ++c )
				sum[c] += pixel[c];
			++count;
		}
	if ( count == 0 ) {
		memset( out, 0, 4 );
		memset( out + 4, 0xff, 4 );
		return;
	}
	uint16_t ends[2];
	if ( constant ) {
		ends[0] = ends[1] = stb__As16Bit( first[0], first[1], first[2] );
	}
	else{
		// the hidden pixels must not affect the choice of the colours
		for ( int i = 0; i < 16; ++i )
		{
			if ( transparent >> i & 1 ) {
				for ( int c = 0; c < 3; ++c )
					block[i * 4 + c] = uint8_t( sum[c] / count );
			}
		}
		stb__OptimizeColorsBlock( block, &ends[1], &ends[0] ); // the refinement of a whole block assumes two colours between the ends
		if ( ends[0] > ends[1] ) { // this order selects the mode with a transparent index
			std::swap( ends[0], ends[1] );
		}
	}
	uint8_t colours[3][4];
	stb__From16Bit( colours[0], ends[0] );
	stb__From16Bit( colours[1], ends[1] );
	for ( int c = 0; c < 3; ++c )
		colours[2][c] = uint8_t( ( colours[0][c] + colours[1][c] ) / 2 );
	uint32_t indices = 0;
	for ( int i = 0; i < 16; ++i )
	{
		uint32_t index = 3;
		if ( !( transparent >> i & 1 ) ) {
			int best = INT32_MAX;
			for ( uint32_t k = 0; k < 3; ++k )
			{
				int distance = 0;
				for ( int c = 0; c < 3; ++c )
				{
					const int d = block[i * 4 + c] - colours[k][c];
					distance += d * d;
				}
				if ( distance < best ) {
					best = distance;
					index = k;
				}
			}
		}
		indices |= index << i * 2;
	}
	for ( int i = 0; i < 2; ++i )
	{
		out[i * 2] = uint8_t( ends[i] );
		out[i * 2 + 1] = uint8_t( ends[i] >> 8 );
	}
	for ( int i = 0; i < 4; ++i )
		out[4 + i] = uint8_t( indices >> i * 8 );
}
}

/// \param block 4 x 4 pixels, RGBA8, aligned like an int. Used as working memory
inline void compressBlock( BlockFormat format, uint8_t ( &block )[64], uint8_t* out ){
	if ( format == BlockFormat::BC3 ) {
		stb_compress_dxt_block( out, block, 1, STB_DXT_NORMAL );
		return;
	}
	if ( format == BlockFormat::BC1 ) { // pixels are either opaque or transparent
		uint32_t transparent = 0;
		for ( int i = 0; i < 16; ++i )
			transparent |= uint32_t( block[i * 4 + 3] < 128 ) << i;
		if ( transparent != 0 ) {
			detail::compressTransparentBlock( block, transparent, out );
			return;
		}
	}
	else{ // 4 bits of alpha per pixel
		for ( int i = 0; i < 8; ++i )
		{
			const auto bits = [&]( int pixel ){ return ( block[pixel * 4 + 3] * 15 + 127 ) / 255; };
			*out++ = uint8_t( bits( i * 2 ) | bits( i * 2 + 1 ) << 4 );
		}
	}
	for ( int i = 0; i < 16; ++i )
		block[i * 4 + 3] = 255;
	stb_compress_dxt_block( out, block, 0, STB_DXT_NORMAL );
}

/// \brief Blocks beyond the right and lower edge repeat the last pixels.
/// \param pixels RGBA8, tightly packed
/// \param pitch bytes between rows of blocks in \p out
/// \param first,last rows of blocks to compress
inline void compressRows( BlockFormat format, const uint8_t* pixels, uint32_t width, uint32_t height, uint8_t* out, size_t pitch, uint32_t first, uint32_t last ){
	out += first * pitch;
	for ( uint32_t y = first * 4; y < last * 4; y += 4, out += pitch )
	{
		uint8_t* row = out;
		for ( uint32_t x = 0; x < width; x += 4, row += blockBytes( format ) )
		{
			alignas( 4 ) uint8_t block[64];
			for ( uint32_t i = 0; i < 4; ++i )
			{
				const uint8_t* line = pixels + ( size_t( std::min( y + i, height - 1 ) ) * width + x ) * 4;
				if ( x + 4 <= width ) {
					memcpy( block + i * 16, line, 16 );
				}
				else{
					for ( uint32_t k = 0; k < 4; ++k )
						memcpy( block + i * 16 + k * 4, line + std::min( k, width - 1 - x ) * 4, 4 );
				}
			}
			compressBlock( format, block, row );
		}
	}
}

/// \brief Compresses the whole image, see compressRows(). Large ones are shared between threads, as rows do not depend on each other.
inline void compressImage( BlockFormat format, const uint8_t* pixels, uint32_t width, uint32_t height, uint8_t* out, size_t pitch ){
	const uint32_t rows = ( height + 3 ) / 4;
	const uint32_t threads = uint64_t( width ) * height < 256 * 256 ? 1 : std::min( { std::max( std::thread::hardware_concurrency(), 1u ), 4u, rows } );
	const auto run = [=]( uint32_t part ){
		compressRows( format, pixels, width, height, out, pitch, rows * part / threads, rows * ( part + 1 ) / threads );
	};
	std::thread others[3];
	for ( uint32_t i = 1; i < threads; ++i )
		others[i - 1] = std::thread( run, i );
	run( 0 );
	for ( uint32_t i = 1; i < threads; ++i )
		others[i - 1].join();
}
}
