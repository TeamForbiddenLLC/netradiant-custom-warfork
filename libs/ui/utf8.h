#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace ui::utf8
{
inline bool continuation( char c ){
	return ( c & 0xc0 ) == 0x80;
}

/// \brief Decodes the character at \p at and advances behind it. Invalid bytes give U+FFFD.
inline uint32_t next( std::string_view text, size_t& at ){
	if ( at >= text.size() ) {
		return 0;
	}
	const unsigned char first = text[at++];
	if ( first < 0x80 ) {
		return first;
	}
	const int extra = first >= 0xf0 ? 3 : first >= 0xe0 ? 2 : first >= 0xc0 ? 1 : 0;
	if ( extra == 0 ) {
		return 0xfffd;
	}
	uint32_t character = first & ( 0x3f >> extra );
	for ( int i = 0; i < extra; ++i )
	{
		if ( at >= text.size() || !continuation( text[at] ) ) {
			return 0xfffd;
		}
		character = character << 6 | ( text[at++] & 0x3f );
	}
	return character;
}

inline size_t nextIndex( std::string_view text, size_t at ){
	if ( at < text.size() ) {
		do {
			++at;
		} while ( at < text.size() && continuation( text[at] ) );
	}
	return at;
}

inline size_t previousIndex( std::string_view text, size_t at ){
	if ( at > 0 ) {
		do {
			--at;
		} while ( at > 0 && continuation( text[at] ) );
	}
	return at;
}

inline void append( std::string& text, uint32_t c ){
	if ( c < 0x80 ) {
		text += char( c );
	}
	else if ( c < 0x800 ) {
		text += char( 0xc0 | c >> 6 );
		text += char( 0x80 | ( c & 0x3f ) );
	}
	else if ( c < 0x10000 ) {
		text += char( 0xe0 | c >> 12 );
		text += char( 0x80 | ( c >> 6 & 0x3f ) );
		text += char( 0x80 | ( c & 0x3f ) );
	}
	else{
		text += char( 0xf0 | c >> 18 );
		text += char( 0x80 | ( c >> 12 & 0x3f ) );
		text += char( 0x80 | ( c >> 6 & 0x3f ) );
		text += char( 0x80 | ( c & 0x3f ) );
	}
}
}
