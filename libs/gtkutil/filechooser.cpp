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

#include "filechooser.h"

#include "ifiletypes.h"

#include <list>
#include <vector>
#include "string/string.h"
#include "stream/stringstream.h"
#include "os/path.h"
#include "messagebox.h"
#include "shell/shell.h"

#include <algorithm>


struct filetype_pair_t
{
	filetype_pair_t()
		: m_moduleName( "" ){
	}
	filetype_pair_t( const char* moduleName, filetype_t type )
		: m_moduleName( moduleName ), m_type( type ){
	}
	const char* m_moduleName;
	filetype_t m_type;
};

class FileTypeList : public IFileTypeList
{
	struct filetype_copy_t
	{
		filetype_copy_t( const filetype_pair_t& other )
			: m_moduleName( other.m_moduleName ), m_name( other.m_type.name ), m_pattern( other.m_type.pattern ){
		}
		CopiedString m_moduleName;
		CopiedString m_name;
		CopiedString m_pattern;
	};

	std::list<filetype_copy_t> m_types;
public:
	auto begin() const {
		return m_types.cbegin();
	}
	auto end() const {
		return m_types.cend();
	}
	std::size_t size() const {
		return m_types.size();
	}

	void addType( const char* moduleName, filetype_t type ) override {
		m_types.push_back( filetype_pair_t( moduleName, type ) );
	}
};


class GTKMasks
{
public:
	std::vector<CopiedString> m_filters;
	std::vector<CopiedString> m_masks;

	GTKMasks( const FileTypeList& types ){
		m_masks.reserve( types.size() );
		m_filters.reserve( types.size() );
		for ( const auto& type : types )
		{
			m_masks.push_back( StringStream<64>( type.m_name, " (", type.m_pattern, ')' ).c_str() );
			m_filters.push_back( type.m_pattern );
		}
	}
	GTKMasks( const char *patterns ){
		while( ( patterns = strstr( patterns, "*." ) ) )
		{
			const char *end = patterns + 1;
			while( std::isalnum( *++end ) ){}
			m_filters.push_back( StringRange( patterns, end ) );
			patterns = end;
		}
	}
};

static std::string g_file_dialog_file;

const char* file_dialog( bool open, const char* title, const char* path, const char* pattern, bool want_load, bool want_import, bool want_save ){
	if ( pattern == 0 ) {
		pattern = "*";
	}
	if ( title == nullptr ) {
		title = "";
	}

	FileTypeList typelist;
	GlobalFiletypes().getTypeList( pattern, &typelist, want_load, want_import, want_save );

	const auto masks = typelist.size()? GTKMasks( typelist ) : GTKMasks( pattern ); // pattern is moduleType or explicit patterns

	if ( path != 0 && !string_empty( path ) ) {
		ASSERT_MESSAGE( path_is_absolute( path ), "file_dialog_show: path not absolute: " << Quoted( path ) );
	}

	// "*.map" -> "map"
	const auto extension = []( const CopiedString& mask ){
		const char* text = mask.c_str();
		return std::string( string_equal_n( text, "*.", 2 ) ? text + 2 : text );
	};
	std::string all;
	for ( const CopiedString& mask : masks.m_filters )
		all += ( all.empty() ? "" : ";" ) + extension( mask );
	std::vector<std::string> extensions;
	for ( const CopiedString& mask : masks.m_filters )
		extensions.push_back( extension( mask ) );

	std::vector<shell::FileFilter> filters;
	if ( !all.empty() ) {
		if ( typelist.size() == 0 ) { // explicit patterns
			filters.push_back( { title, all.c_str() } );
		}
		else if ( open && masks.m_filters.size() > 1 ) {
			filters.push_back( { "All supported formats", all.c_str() } );
		}
		for ( size_t i = 0; i < masks.m_masks.size(); ++i )
			filters.push_back( { masks.m_masks[i].c_str(), extensions[i].c_str() } );
	}

	shell::Shell& shell = shell::globalShell();
	const std::string location = path == nullptr ? "" : path;
	size_t chosenType = 0; // whose extension is added
	if ( open ) {
		const std::vector<std::string> files = shell.openFiles( title, location, filters );
		g_file_dialog_file = files.empty() ? "" : files[0];
	}
	else{
		int filter = -1;
		g_file_dialog_file = shell.saveFile( title, location, filters, &filter );
		if ( typelist.size() != 0 && filter >= 0 && filter < int( extensions.size() ) ) { // there is one filter for each type
			chosenType = filter;
		}
	}
	std::ranges::replace( g_file_dialog_file, '\\', '/' );

	// it is possible to pick a file that does not respect the filter, and the extension may be missing
	if ( !g_file_dialog_file.empty() && !string_equal( pattern, "*" ) && !masks.m_filters.empty() ) {
		const char* chosen = path_get_extension( g_file_dialog_file.c_str() );
		if ( string_empty( chosen ) ) {
			g_file_dialog_file += '.' + extensions[chosenType];
		}
		else if ( std::ranges::none_of( masks.m_filters, [chosen]( const CopiedString& filter ){ return extension_equal( chosen, path_get_extension( filter.c_str() ) ); } ) ) {
			message_box( StringStream<64>( Quoted( chosen ), " is unsupported file type for requested operation\n" ), chosen, EMessageBoxType::Error );
			g_file_dialog_file.clear();
		}
	}
	return g_file_dialog_file.empty() ? nullptr : g_file_dialog_file.c_str();
}

std::string dir_dialog( const std::string& path ){
	return shell::globalShell().chooseFolder( {}, path );
}
