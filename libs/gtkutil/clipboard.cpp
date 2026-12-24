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

#include "clipboard.h"

#include "stream/memstream.h"
#include "stream/textstream.h"


/// \file
/// \brief Platform-independent clipboard support.

#include "shell/shell.h"

#include <SDL3/SDL_clipboard.h>

#include <cstdint>
#include <cstring>
#include <vector>

static const char* c_clipboard_format = "RadiantClippings";

static std::vector<char> g_clipboard; // what SDL gives to others

void clipboard_copy( ClipboardCopyFunc copy ){
	BufferOutputStream ostream;
	copy( ostream );

	const std::size_t length = ostream.size();
	std::vector<char> data( sizeof( std::size_t ) + length );
	memcpy( data.data(), &length, sizeof( length ) );
	memcpy( data.data() + sizeof( std::size_t ), ostream.data(), length );

	if ( !shell::globalShell().offscreen() ) {
		SDL_ClearClipboardData();
	}
	g_clipboard = std::move( data );
	if ( !shell::globalShell().offscreen() ) {
		SDL_SetClipboardData( []( void*, const char* format, size_t* size ) -> const void* {
			*size = format != nullptr ? g_clipboard.size() : 0;
			return g_clipboard.data();
		}, nullptr, nullptr, &c_clipboard_format, 1 );
	}
}

void clipboard_paste( ClipboardPasteFunc paste ){
	std::vector<char> data;
	if ( shell::globalShell().offscreen() ) {
		data = g_clipboard;
	}
	else{
		size_t size = 0;
		if ( void* found = SDL_GetClipboardData( c_clipboard_format, &size ) ) {
			data.assign( static_cast<char*>( found ), static_cast<char*>( found ) + size );
			SDL_free( found );
		}
	}
	if ( data.empty() ) {
		return;
	}
	/* 32 & 64 bit radiants use the same clipboard signature
	   handle varying sizeof( std::size_t ), also try to be safe */
	uint64_t length64;
	uint32_t length32;
	if ( data.size() >= sizeof( length64 ) && ( memcpy( &length64, data.data(), sizeof( length64 ) ), data.size() == length64 + sizeof( length64 ) ) ) {
		BufferInputStream istream( data.data() + sizeof( length64 ), length64 );
		paste( istream );
	}
	else if ( data.size() >= sizeof( length32 ) && ( memcpy( &length32, data.data(), sizeof( length32 ) ), data.size() == length32 + sizeof( length32 ) ) ) {
		BufferInputStream istream( data.data() + sizeof( length32 ), length32 );
		paste( istream );
	}
	else{
		globalWarningStream() << "Unrecognized clipboard contents\n";
	}
}
