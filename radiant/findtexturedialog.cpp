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

//
// Find/Replace textures dialogs
//
// Leonardo Zide (leo@lokigames.com)
//

#include "findtexturedialog.h"

#include "debugging/debugging.h"

#include "shell/shell.h"
#include "stream/stringstream.h"
#include "os/path.h"

#include "commands.h"
#include "panel.h"
#include "select.h"
#include "textureentry.h"


static bool g_bFindActive = true;

class FindTextureDialog final : public ToolWindow
{
	void build( ui::Ui& ui, const ui::Rect& rect ) override;
	bool startsWithField() const override {
		return true;
	}
	void apply();
	ui::Id m_editing{}; // field that has the keyboard
public:
	bool m_bSelectedOnly{};
	std::string m_strFind;
	std::string m_strReplace;

	FindTextureDialog() : ToolWindow( "!findTexture", "Find / Replace Texture(s)", { 400, 300, 380, 128 } ){
	}
	void updateTextures( const char* name );
};

static FindTextureDialog g_FindTextureDialog;

void FindTextureDialog::apply(){
	const auto find = StringStream<64>( "textures/", m_strFind.c_str() );
	const auto replace = StringStream<64>( "textures/", PathCleaned( m_strReplace.c_str() ) );
	FindReplaceTextures( find, replace, m_bSelectedOnly );
}

void FindTextureDialog::build( ui::Ui& ui, const ui::Rect& rect ){
	mu_Context& mu = ui.mu();
	ui::Rect form = ui::inset( rect, ui.px( 6 ) );
	const int spacing = ui.px( 6 );
	ui::Rect buttons = ui::cutRight( form, ui.px( 80 ) );
	ui::cutRight( form, spacing );
	const int labels = std::max( ui.font().width( "Find:" ), ui.font().width( "Replace:" ) ) + spacing;

	const auto entry = [&]( const char* name, std::string& value, const char* placeholder, bool findActive ){
		ui::Rect row = ui::cutTop( form, ui.rowHeight() );
		ui::cutTop( form, spacing );
		ui.drawText( ui::cutLeft( row, labels ), name, ui.theme().text );
		mu_layout_set_next( &mu, row, 0 );
		ui::FieldOptions options;
		options.placeholder = placeholder;
		options.suggestions = GlobalTextureEntryCompletion::instance().suggestions();
		ui::textField( ui, name, value, options );
		if ( ui.field.id == ui.id( name ) ) {
			g_bFindActive = findActive;
			m_editing = ui.field.id;
		}
	};
	m_editing = 0;
	entry( "Find:", m_strFind, "", true );
	entry( "Replace:", m_strReplace, "Empty = search mode", false );
	ui::Rect row = ui::cutTop( form, ui.rowHeight() );
	ui::cutLeft( row, labels );
	mu_layout_set_next( &mu, row, 0 );
	ui::checkbox( ui, "Within selected brushes only", m_bSelectedOnly );

	mu_layout_set_next( &mu, ui::cutTop( buttons, ui.rowHeight() ), 0 );
	if ( ui::button( ui, "Close" ) ) {
		ui.post( [this]{ hide(); } );
	}
	ui::cutTop( buttons, ui.rowHeight() + spacing * 2 );
	mu_layout_set_next( &mu, ui::cutTop( buttons, ui.rowHeight() ), 0 );
	if ( ui::button( ui, "Apply" ) ) {
		ui.post( [this]{ apply(); } );
	}
}

void FindTextureDialog::updateTextures( const char* name ){
	if ( shown() ) {
		ui::Ui& ui = shell::globalShell().ui();
		if ( m_editing != 0 && ui.field.id == m_editing ) { // it would write its text back
			ui.field.id = 0;
		}
		( g_bFindActive ? m_strFind : m_strReplace ) = name + strlen( "textures/" );
	}
}


bool FindTextureDialog_isOpen(){
	return g_FindTextureDialog.shown();
}

void FindTextureDialog_selectTexture( const char* name ){
	g_FindTextureDialog.updateTextures( name );
}

static void FindTextureDialog_show(){
	g_FindTextureDialog.show();
}

void FindTextureDialog_Construct(){
	GlobalCommands_insert( "FindReplaceTextures", makeCallbackF( FindTextureDialog_show ) );
}

void FindTextureDialog_Destroy(){
}
