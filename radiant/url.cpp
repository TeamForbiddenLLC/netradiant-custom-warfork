/*
   Copyright (C) 1999-2006 Id Software, Inc. and contributors.
   For a list of contributors, see the accompanying CONTRIBUTORS file.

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

#include "url.h"

#include <SDL3/SDL_misc.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "mainframe.h"
#include "gtkutil/messagebox.h"

void OpenURL( const char *url ){
	// let's put a little comment
	globalOutputStream() << "OpenURL: " << url << '\n';
	// local paths need the scheme and must not contain special characters of addresses
	const bool local = strstr( url, "://" ) == nullptr && strncmp( url, "mailto:", 7 ) != 0;
	std::string address = local ? url[0] == '/' ? "file://" : "file:///" : "";
	for ( const char* c = url; *c != '\0'; ++c )
	{
		if ( *c == ' ' || ( local && strchr( "%#?", *c ) != nullptr ) ) {
			char escaped[4];
			snprintf( escaped, sizeof( escaped ), "%%%02X", *c );
			address += escaped;
		}
		else{
			address += *c;
		}
	}
	if ( !SDL_OpenURL( address.c_str() ) ) {
		message_box( "Failed to launch browser!" );
	}
}
