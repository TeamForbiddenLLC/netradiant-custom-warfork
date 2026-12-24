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

#pragma once


#include "generic/static.h"
#include "signal/isignal.h"
#include "shaderlib.h"

#include "texwindow.h"

#include <span>
#include <string>
#include <vector>

/// \brief Names for ui::FieldOptions::suggestions.
template<typename StringList>
class EntryCompletion
{
	std::vector<std::string> m_names;
	bool m_connected{};
	bool m_invalid = true;

	void append( const char* string ){
		m_names.push_back( string );
	}
	void invalidate(){
		m_invalid = true;
	}
public:
	/// \brief Collects the names, if they have changed. May be called from a build function.
	std::span<const std::string> suggestions(){
		if ( !std::exchange( m_connected, true ) ) {
			StringList().connect( MemberCaller<EntryCompletion, void(), &EntryCompletion::invalidate>( *this ) );
		}
		if ( std::exchange( m_invalid, false ) ) {
			m_names.clear();
			StringList().forEach( MemberCaller<EntryCompletion, void(const char*), &EntryCompletion::append>( *this ) );
		}
		return m_names;
	}
};

/* loaded ( shaders + textures ) */
class TextureNameList
{
public:
	void forEach( const ShaderNameCallback& callback ) const {
		for ( QERApp_ActiveShaders_IteratorBegin(); !QERApp_ActiveShaders_IteratorAtEnd(); QERApp_ActiveShaders_IteratorIncrement() )
		{
			const IShader *shader = QERApp_ActiveShaders_IteratorCurrent();

			if ( shader_equal_prefix( shader->getName(), "textures/" ) ) {
				callback( shader->getName() + 9 );
			}
		}
	}
	void connect( const SignalHandler& update ) const {
		TextureBrowser_addActiveShadersChangedCallback( update );
	}
};

typedef Static< EntryCompletion<TextureNameList> > GlobalTextureEntryCompletion;

/* shaders + loaded textures */
class AllShadersNameList
{
public:
	void forEach( const ShaderNameCallback& callback ) const {
		GlobalShaderSystem().foreachShaderName( callback );
	}
	void connect( const SignalHandler& update ) const {
		TextureBrowser_addActiveShadersChangedCallback( update );
	}
};

typedef Static< EntryCompletion<AllShadersNameList> > GlobalAllShadersEntryCompletion;

/* shaders + may also include plain textures, loaded before first use */
class ShaderList
{
public:
	void forEach( const ShaderNameCallback& callback ) const {
		GlobalShaderSystem().foreachShaderName( callback );
	}
	void connect( const SignalHandler& update ) const {
		TextureBrowser_addShadersRealiseCallback( update );
	}
};

typedef Static< EntryCompletion<ShaderList> > GlobalShaderEntryCompletion;
