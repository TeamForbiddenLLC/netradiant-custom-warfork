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

#include "entityinspector.h"

#include "debugging/debugging.h"

#include "ientity.h"
#include "ifilesystem.h"
#include "iscenegraph.h"
#include "iselection.h"
#include "iundo.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "os/path.h"
#include "eclasslib.h"
#include "scenelib.h"
#include "generic/callback.h"
#include "os/file.h"
#include "stream/stringstream.h"
#include "moduleobserver.h"
#include "stringio.h"
#include "preferencesystem.h"

#include "gtkutil/accelerator.h"
#include "gtkutil/filechooser.h"
#include "gtkutil/idledraw.h"
#include "ui/utf8.h"

#include "qe3.h"
#include "gtkmisc.h"
#include "entity.h"
#include "mainframe.h"
#include "textureentry.h"
#include "groupdialog.h"
#include "camwindow.h"

#include "select.h"

namespace
{
typedef std::map<CopiedString, CopiedString> KeyValues;
KeyValues g_selectedKeyValues;
KeyValues g_selectedDefaultKeyValues;
}

const char* SelectedEntity_getValueForKey( const char* key ){
	{
		KeyValues::const_iterator i = g_selectedKeyValues.find( key );
		if ( i != g_selectedKeyValues.end() ) {
			return ( *i ).second.c_str();
		}
	}
	{
		KeyValues::const_iterator i = g_selectedDefaultKeyValues.find( key );
		if ( i != g_selectedDefaultKeyValues.end() ) {
			return ( *i ).second.c_str();
		}
	}
	return "";
}

bool SelectedEntity_getEditorHideColor(){
	class Visitor : public SelectionSystem::Visitor
	{
		mutable bool m_hideColor = false;
		mutable bool m_found = false;
	public:
		bool value() const {
			return m_hideColor;
		}
		void visit( scene::Instance& instance ) const override {
			if ( !m_found ) {
				if ( Entity* entity = path_getEntity( instance.path() ) ) {
					m_hideColor = entity->editorHideColor();
					m_found = true;
				}
			}
		}
	} visitor;
	GlobalSelectionSystem().foreachSelected( visitor );
	return visitor.value();
}

void Scene_EntitySetKeyValue_Selected_Undoable( const char* key, const char* value ){
	const auto command = StringStream( "entitySetKeyValue -key ", Quoted( key ), " -value ", Quoted( value ) );
	UndoableCommand undo( command );
	Scene_EntitySetKeyValue_Selected( key, value );
}


// interface helpers

static ui::Ui& globalUi(){
	return shell::globalShell().ui();
}
static void place( ui::Ui& ui, const ui::Rect& rect ){
	mu_layout_set_next( &ui.mu(), rect, 0 );
}
static bool mouseOver( ui::Ui& ui, const ui::Rect& rect ){
	return mu_mouse_over( &ui.mu(), rect );
}
/// \brief Makes something without a text known to scripts.
static void nameForScripts( ui::Ui& ui, const std::string& name, ui::Rect rect ){
	if ( ui.onShown ) {
		mu_push_clip_rect( &ui.mu(), rect );
		rect = mu_get_clip_rect( &ui.mu() );
		mu_pop_clip_rect( &ui.mu() );
		if ( rect.w > 0 && rect.h > 0 ) {
			ui.onShown( name, rect );
		}
	}
}
static void drawBold( ui::Ui& ui, const ui::Rect& rect, std::string_view text, int align = 0 ){
	ui.drawText( rect, text, ui.theme().text, align );
	ui.drawText( { rect.x + 1, rect.y, rect.w, rect.h }, text, ui.theme().text, align );
}

/// \brief Length of the first line, if \p text is wrapped between words. A space at the end belongs to the line.
static size_t wrappedLength( ui::Font& font, std::string_view text, int width ){
	if ( font.width( text ) <= width ) {
		return text.size();
	}
	size_t end = font.indexAt( text, width );
	while ( end > 0 && font.width( text.substr( 0, end ) ) > width )
		end = ui::utf8::previousIndex( text, end );
	if ( end < text.size() && text[end] == ' ' ) {
		return end + 1;
	}
	const size_t space = text.substr( 0, end ).rfind( ' ' );
	return space != std::string_view::npos ? space + 1 : std::max( end, ui::utf8::nextIndex( text, 0 ) );
}

static std::string wrapped( ui::Ui& ui, std::string_view text ){
	std::string result;
	while ( !text.empty() )
	{
		const size_t end = std::min( text.find( '\n' ), text.size() );
		for ( std::string_view line = text.substr( 0, end ); !line.empty(); )
		{
			const size_t length = wrappedLength( ui.font(), line, ui.px( 420 ) );
			result.append( line.substr( 0, length ) ) += '\n';
			line.remove_prefix( length );
		}
		text.remove_prefix( std::min( end + 1, text.size() ) );
	}
	if ( !result.empty() ) {
		result.pop_back();
	}
	return result;
}

/// \brief What must not be typed into a field.
struct Validator
{
	const char* characters;
	const char* message;
};
constexpr Validator c_keyValueValidator{ "\n\r\"", "No newlines & quotes are allowed in entity key values." };
constexpr Validator c_keyNameValidator{ " \n\r\t\v\"", "No spaces, newlines, tabs, quotes are allowed in entity key names." };

/// \brief Text field, which leaves the keys it doesn't use to the shortcuts. This includes undo and redo:
/// it's more useful to have working undo of editor.
/// \return bits of ui::Result
static int lineEdit( ui::Ui& ui, ui::Id id, const ui::Rect& rect, std::string& text, const Validator* validator, const ui::FieldOptions& options = {} ){
	static ui::Id s_rejected; // field that shows the message of its validator
	const auto activate = [&]( ui::Event& event ){
		event.consumed = true;
		ui.post( [key = event.key]{ GlobalShortcuts_activate( key ); } );
	};
	const auto forbidden = [validator]( char c ){
		return strchr( validator->characters, c ) != nullptr;
	};
	bool rejected = false;
	if ( ui.mu().focus == id && ui.field.id == id ) {
		for ( ui::Event& event : ui.events() )
			if ( event.consumed ) {
				continue;
			}
			else if ( event.type == ui::Event::Text && validator != nullptr ) {
				rejected |= std::erase_if( event.text, forbidden ) != 0;
			}
			else if ( event.type == ui::Event::KeyDown && ( event.key.mods & ui::ModCtrl ) && ( event.key.code == 'Z' || event.key.code == 'Y' ) ) {
				activate( event );
			}
	}
	const int result = ui::textFieldRaw( ui, id, rect, text, options );
	if ( ui.field.id == id ) {
		for ( ui::Event& event : ui.events() )
			if ( !event.consumed && event.type == ui::Event::KeyDown ) {
				if ( event.key.code == ui::KeyPageUp || event.key.code == ui::KeyPageDown ) {
					event.consumed = true;
				}
				else{
					activate( event );
				}
			}
	}
	if ( ( result & ui::Changed ) && validator != nullptr ) {
		rejected |= std::erase_if( text, forbidden ) != 0; // pasted
	}
	if ( rejected ) {
		s_rejected = id;
	}
	else if ( s_rejected == id && ( ( result & ui::Changed ) || ui.field.id != id ) ) {
		s_rejected = 0;
	}
	if ( s_rejected == id && validator != nullptr ) {
		ui.tooltip( validator->message );
	}
	return result;
}

/// \brief Runs a callback of an attribute after the build pass, unless the attributes were replaced in between.
static unsigned g_attributesSerial;
static bool g_updatingAfterApply;
static void EntityInspector_updateAfterApply();
static void postForAttribute( ui::Ui& ui, const Callback<void()>& callback, bool first = false ){
	const auto action = [callback, first, serial = g_attributesSerial]{
		if ( serial == g_attributesSerial ) {
			callback();
			if ( first ) { // now, as the next field may be used already
				EntityInspector_updateAfterApply();
			}
		}
	};
	first ? ui.postFirst( action ) : ui.post( action );
}

namespace // surfacedialog.cpp uses another class of this name
{
/// \brief Text field that applies its text when it is left, and restores it with Escape.
class NonModalEntry
{
	std::string m_text;
	bool m_editing{};
	const Validator* m_validator;
	Callback<void()> m_apply;
	Callback<void()> m_cancel;
public:
	NonModalEntry( const Callback<void()>& apply, const Callback<void()>& cancel, const Validator* validator = nullptr )
		: m_validator( validator ), m_apply( apply ), m_cancel( cancel ){
	}
	const char* text() const {
		return m_text.c_str();
	}
	void setText( const char* text ){
		if ( m_editing && g_updatingAfterApply ) { // the update is for another field, which was left for this one
			return;
		}
		m_text = text;
		m_editing = false; // else the shown value of one entity would be applied to all
	}
	void setFloat( float f ){
		char buf[32];
		snprintf( buf, sizeof( buf ), "%g", f );
		setText( buf );
	}
	double getFloat() const {
		return atof( text() );
	}
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect, const ui::FieldOptions& options = {} ){
		const ui::Id id = ui.id( name );
		const bool escape = ui.field.id == id && ui.mu().focus == id && std::ranges::any_of( ui.events(), []( const ui::Event& event ){
			return !event.consumed && event.type == ui::Event::KeyDown && event.key.code == ui::KeyEscape;
		} );
		const bool active = ui.field.id == id;
		const std::string before = m_text;
		const int result = lineEdit( ui, id, rect, m_text, m_validator, options );
		if ( !active && ui.field.id == id ) {
			ui.field.edit.selectAll(); // also by a click
			ui.field.dragging = false;
			// it may have got the focus by Tab
			mu_Container& container = *mu_get_current_container( &ui.mu() );
			const int above = container.body.y - rect.y, below = rect.y + rect.h - container.body.y - container.body.h;
			if ( above > 0 || below > 0 ) {
				container.scroll.y = std::max( 0, container.scroll.y + ( above > 0 ? -above : below ) );
				ui.requestRedraw();
			}
		}
		if ( escape ) {
			m_editing = false;
			postForAttribute( ui, m_cancel );
			return;
		}
		// on Enter m_apply() is always wanted, since not every selected instance necessarily has shown property applied
		m_editing |= ( result & ( ui::Changed | ui::Submitted ) ) != 0;
		if ( result & ui::Finished ) {
			if ( std::exchange( m_editing, false ) ) {
				postForAttribute( ui, m_apply, true );
			}
			else{
				m_text = before; // the field may bring text of a time when other attributes were shown
			}
		}
	}
	/// \return true if the button at the end of the field was pressed
	bool buildWithButton( ui::Ui& ui, const char* name, ui::Rect rect ){
		place( ui, ui::cutRight( rect, rect.h ) );
		const bool pressed = ui::iconButton( ui, "ellipsis.png", "" );
		build( ui, name, rect );
		return pressed;
	}
};
}


class EntityAttribute
{
public:
	/// \param name key, for scripts
	virtual void build( ui::Ui& ui, const char* name, const ui::Rect& rect ) = 0;
	virtual void update() = 0;
	virtual void release() = 0;
};

class SeparatorAttribute final : public EntityAttribute
{
	const std::string m_text;
public:
	SeparatorAttribute( const char* text ) : m_text( text ){
	}
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect ) override {
		drawBold( ui, rect, m_text, MU_OPT_ALIGNCENTER );
	}
	void update() override {
	}
	void release() override {
		delete this;
	}
};

class BooleanAttribute final : public EntityAttribute
{
	const CopiedString m_key;
	bool m_checked{};
public:
	BooleanAttribute( const char* key ) :
		m_key( key )
	{
		update();
	}
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect ) override {
		place( ui, { rect.x, rect.y, rect.h, rect.h } );
		if ( ui::checkbox( ui, "", m_checked ) ) {
			postForAttribute( ui, ApplyCaller( *this ) );
		}
		nameForScripts( ui, StringStream<64>( name, " check" ).c_str(), { rect.x, rect.y, rect.h, rect.h } );
	}
	void release() override {
		delete this;
	}
	void apply(){
		Scene_EntitySetKeyValue_Selected_Undoable( m_key.c_str(), m_checked ? "1" : "" );
	}
	typedef MemberCaller<BooleanAttribute, void(), &BooleanAttribute::apply> ApplyCaller;

	void update() override {
		const char* value = SelectedEntity_getValueForKey( m_key.c_str() );
		m_checked = atoi( value ) != 0; // atoi( empty ) is also 0
	}
};

class EditorHideColorAttribute final : public EntityAttribute
{
	bool m_checked{};
public:
	EditorHideColorAttribute(){
		update();
	}
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect ) override {
		place( ui, { rect.x, rect.y, rect.h, rect.h } );
		if ( ui::checkbox( ui, "", m_checked ) ) {
			postForAttribute( ui, ApplyCaller( *this ) );
		}
		nameForScripts( ui, StringStream<64>( name, " check" ).c_str(), { rect.x, rect.y, rect.h, rect.h } );
	}
	void release() override {
		delete this;
	}
	void apply(){
		Scene_EntitySetEditorHideColor_Selected( m_checked );
	}
	typedef MemberCaller<EditorHideColorAttribute, void(), &EditorHideColorAttribute::apply> ApplyCaller;
	void update() override {
		m_checked = SelectedEntity_getEditorHideColor();
	}
};


class StringAttribute : public EntityAttribute
{
	const CopiedString m_key;
protected:
	NonModalEntry m_entry;
	virtual ui::FieldOptions options() const {
		return {};
	}
public:
	StringAttribute( const char* key ) :
		m_key( key ),
		m_entry( ApplyCaller( *this ), UpdateCaller( *this ), &c_keyValueValidator ){
	}
	virtual ~StringAttribute() = default;
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect ) override {
		m_entry.build( ui, "!entry", rect, options() );
		nameForScripts( ui, StringStream<64>( name, " field" ).c_str(), rect );
	}

	void release() override {
		delete this;
	}
	void apply(){
		Scene_EntitySetKeyValue_Selected_Undoable( m_key.c_str(), m_entry.text() );
	}
	typedef MemberCaller<StringAttribute, void(), &StringAttribute::apply> ApplyCaller;

	void update() override {
		m_entry.setText( SelectedEntity_getValueForKey( m_key.c_str() ) );
	}
	typedef MemberCaller<StringAttribute, void(), &StringAttribute::update> UpdateCaller;
};

class ShaderAttribute final : public StringAttribute
{
	ui::FieldOptions options() const override {
		return { .suggestions = GlobalShaderEntryCompletion::instance().suggestions() };
	}
public:
	ShaderAttribute( const char* key ) : StringAttribute( key ){
	}
};

class TextureAttribute final : public StringAttribute
{
	ui::FieldOptions options() const override {
		if( string_empty( GlobalRadiant().getGameDescriptionKeyValue( "show_wads" ) ) )
			return { .suggestions = GlobalAllShadersEntryCompletion::instance().suggestions() };	// with textures/
		else
			return { .suggestions = GlobalTextureEntryCompletion::instance().suggestions() };	// w/o
	}
public:
	TextureAttribute( const char* key ) : StringAttribute( key ){
	}
};

/// \brief Text with a button for a dialog.
class BrowseAttribute : public StringAttribute
{
	/// \brief Shows the dialog.
	/// \return false if it was cancelled
	virtual bool browse( std::string& value ) = 0;
	void browseAndApply(){
		std::string value = m_entry.text();
		const unsigned serial = g_attributesSerial;
		if ( browse( value ) && serial == g_attributesSerial ) {
			m_entry.setText( value.c_str() );
			apply();
		}
	}
	typedef MemberCaller<BrowseAttribute, void(), &BrowseAttribute::browseAndApply> BrowseCaller;
public:
	BrowseAttribute( const char* key ) : StringAttribute( key ){
	}
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect ) override {
		if ( m_entry.buildWithButton( ui, "!entry", rect ) ) {
			postForAttribute( ui, BrowseCaller( *this ) );
		}
		nameForScripts( ui, StringStream<64>( name, " field" ).c_str(), { rect.x, rect.y, rect.w - rect.h, rect.h } );
		nameForScripts( ui, StringStream<64>( name, " browse" ).c_str(), { rect.x + rect.w - rect.h, rect.y, rect.h, rect.h } );
	}
};

class ColorAttribute final : public BrowseAttribute
{
	bool browse( std::string& value ) override {
		Vector3 color( 1, 1, 1 );
		string_parse_colour( value.c_str(), color );
		if( color_dialog( color ) ){
			char buffer[64];
			snprintf( buffer, sizeof( buffer ), "%g %g %g", color[0], color[1], color[2] );
			value = buffer;
			return true;
		}
		return false;
	}
public:
	ColorAttribute( const char* key ) : BrowseAttribute( key ){
	}
};


class ModelAttribute final : public BrowseAttribute
{
	bool browse( std::string& value ) override {
		const char *filename = misc_model_dialog( value.c_str() );

		if ( filename != 0 ) {
			value = filename;
			return true;
		}
		return false;
	}
public:
	ModelAttribute( const char* key ) : BrowseAttribute( key ){
	}
};

const char* browse_sound( const char* filepath ){
	StringOutputStream buffer( 256 );

	if( !string_empty( filepath ) ){
		const char* root = GlobalFileSystem().findFile( filepath );
		if( !string_empty( root ) && file_is_directory( root ) )
			buffer << root << filepath;
	}
	if( buffer.empty() ){
		buffer << g_qeglobals.m_userGamePath << "sound/";

		if ( !file_readable( buffer ) ) {
			// just go to fsmain
			buffer( g_qeglobals.m_userGamePath );
		}
	}

	const char* filename = file_dialog( true, "Open Sound File", buffer, "sound" );
	if ( filename != 0 ) {
		const char* relative = path_make_relative( filename, GlobalFileSystem().findRoot( filename ) );
		if ( relative == filename ) {
			globalWarningStream() << "WARNING: could not extract the relative path, using full path instead\n";
		}
		return relative;
	}
	return filename;
}

class SoundAttribute final : public BrowseAttribute
{
	bool browse( std::string& value ) override {
		const char *filename = browse_sound( value.c_str() );

		if ( filename != 0 ) {
			value = filename;
			return true;
		}
		return false;
	}
public:
	SoundAttribute( const char* key ) : BrowseAttribute( key ){
	}
};


inline double angle_normalised( double angle ){
	return float_mod( angle, 360.0 );
}

static Vector3 camera_angles_for_entity(){
	Vector3 angles( Camera_getAngles( *g_pParentWnd->GetCamWnd() ) );
	if( !string_equal( GlobalRadiant().getRequiredGameDescriptionKeyValue( "entities" ), "quake" ) ) /* stupid quake bug */
		angles[0] = -angles[0];
	return angles;
}

/// \brief Cuts the button off \p rect.
static bool camAnglesButton( ui::Ui& ui, ui::Rect& rect ){
	place( ui, ui::cutRight( rect, ui.font().width( "<-cam" ) + ui.px( 16 ) ) );
	ui::cutRight( rect, ui.px( 4 ) );
	return ui::button( ui, "<-cam" );
}

class AngleAttribute final : public EntityAttribute
{
	const CopiedString m_key;
	NonModalEntry m_entry;
public:
	AngleAttribute( const char* key ) :
		m_key( key ),
		m_entry( ApplyCaller( *this ), UpdateCaller( *this ) ){
	}
	void release() override {
		delete this;
	}
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect ) override {
		ui::Rect area = rect;
		if ( camAnglesButton( ui, area ) ) {
			postForAttribute( ui, ApplyCamCaller( *this ) );
		}
		m_entry.build( ui, "!entry", area );
		nameForScripts( ui, StringStream<64>( name, " field" ).c_str(), area );
	}
	void apply(){
		const auto angle = StringStream<32>( angle_normalised( m_entry.getFloat() ) );
		Scene_EntitySetKeyValue_Selected_Undoable( m_key.c_str(), angle );
	}
	typedef MemberCaller<AngleAttribute, void(), &AngleAttribute::apply> ApplyCaller;

	void update() override {
		const char* value = SelectedEntity_getValueForKey( m_key.c_str() );
		if ( !string_empty( value ) ) {
			const auto angle = StringStream<32>( angle_normalised( atof( value ) ) );
			m_entry.setText( angle.c_str() );
		}
		else
		{
			m_entry.setText( "0" );
		}
	}
	typedef MemberCaller<AngleAttribute, void(), &AngleAttribute::update> UpdateCaller;

	void applyCam(){
		m_entry.setFloat( camera_angles_for_entity()[1] );
		apply();
	}
	typedef MemberCaller<AngleAttribute, void(), &AngleAttribute::applyCam> ApplyCamCaller;
};

class DirectionAttribute final : public EntityAttribute
{
	const CopiedString m_key;
	NonModalEntry m_entry;
	bool m_entryEnabled = true;
	int m_radio = 2;
	static constexpr const char *const buttons[] = { "up", "down", "yaw" };
public:
	DirectionAttribute( const char* key ) :
		m_key( key ),
		m_entry( ApplyCaller( *this ), UpdateCaller( *this ) ){
	}
	void release() override {
		delete this;
	}
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect ) override {
		ui::Rect area = rect;
		if ( camAnglesButton( ui, area ) ) {
			postForAttribute( ui, ApplyCamCaller( *this ) );
		}
		for ( int i = 0; i < 3; ++i )
		{
			const ui::Rect button = ui::cutLeft( area, ui.font().width( buttons[i] ) + ui.px( 32 ) );
			place( ui, button );
			ui::radio( ui, buttons[i], m_radio, i );
			nameForScripts( ui, StringStream<64>( name, ' ', buttons[i] ).c_str(), button );
			if ( ui.pressed( ui.id( buttons[i] ) ) ) { // also if it was active: other selected entities may differ
				postForAttribute( ui, ApplyRadioCaller( *this ) );
			}
		}
		m_entry.build( ui, "!entry", area, { .enabled = m_entryEnabled } );
		nameForScripts( ui, StringStream<64>( name, " field" ).c_str(), area );
	}
	void apply(){
		const auto angle = StringStream<32>( angle_normalised( m_entry.getFloat() ) );
		Scene_EntitySetKeyValue_Selected_Undoable( m_key.c_str(), angle );
	}
	typedef MemberCaller<DirectionAttribute, void(), &DirectionAttribute::apply> ApplyCaller;

	void update() override {
		const char* value = SelectedEntity_getValueForKey( m_key.c_str() );
		m_entryEnabled = true;
		if ( !string_empty( value ) ) {
			const float f = atof( value );
			if ( f == -1 ) {
				m_entryEnabled = false;
				m_radio = 0;
				m_entry.setText( "" );
			}
			else if ( f == -2 ) {
				m_entryEnabled = false;
				m_radio = 1;
				m_entry.setText( "" );
			}
			else
			{
				m_radio = 2;
				const auto angle = StringStream<32>( angle_normalised( f ) );
				m_entry.setText( angle.c_str() );
			}
		}
		else
		{
			m_radio = 2;
			m_entry.setText( "0" );
		}
	}
	typedef MemberCaller<DirectionAttribute, void(), &DirectionAttribute::update> UpdateCaller;

	void applyRadio(){
		if ( m_radio == 0 ) {
			Scene_EntitySetKeyValue_Selected_Undoable( m_key.c_str(), "-1" );
		}
		else if ( m_radio == 1 ) {
			Scene_EntitySetKeyValue_Selected_Undoable( m_key.c_str(), "-2" );
		}
		else if ( m_radio == 2 ) {
			apply();
		}
	}
	typedef MemberCaller<DirectionAttribute, void(), &DirectionAttribute::applyRadio> ApplyRadioCaller;

	void applyCam(){
		m_entry.setFloat( camera_angles_for_entity()[1] );
		apply();
	}
	typedef MemberCaller<DirectionAttribute, void(), &DirectionAttribute::applyCam> ApplyCamCaller;
};


/// \brief Three fields side by side.
static void buildEntries( ui::Ui& ui, const char* name, NonModalEntry ( &entries )[3], ui::Rect rect ){
	constexpr const char* names[] = { "!0", "!1", "!2" };
	const int gap = ui.px( 4 );
	const int width = ( rect.w - gap * 2 ) / 3;
	for ( int i = 0; i < 3; ++i )
	{
		const ui::Rect place = i == 2 ? rect : ui::cutLeft( rect, width );
		ui::cutLeft( rect, gap );
		entries[i].build( ui, names[i], place );
		nameForScripts( ui, StringStream<64>( name, " field ", i ).c_str(), place );
	}
}

class AnglesAttribute final : public EntityAttribute
{
	const CopiedString m_key;
	NonModalEntry m_angles[3]; // pitch, yaw, roll
public:
	AnglesAttribute( const char* key ) :
		m_key( key ),
		m_angles{ { ApplyCaller( *this ), UpdateCaller( *this ) }, { ApplyCaller( *this ), UpdateCaller( *this ) }, { ApplyCaller( *this ), UpdateCaller( *this ) } }{
	}
	void release() override {
		delete this;
	}
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect ) override {
		ui::Rect area = rect;
		if ( camAnglesButton( ui, area ) ) {
			postForAttribute( ui, ApplyCamCaller( *this ) );
		}
		buildEntries( ui, name, m_angles, area );
	}
	void apply(){
		const auto angles = StringStream<64>( angle_normalised( m_angles[0].getFloat() ),
		                                 ' ', angle_normalised( m_angles[1].getFloat() ),
		                                 ' ', angle_normalised( m_angles[2].getFloat() ) );
		Scene_EntitySetKeyValue_Selected_Undoable( m_key.c_str(), angles );
	}
	typedef MemberCaller<AnglesAttribute, void(), &AnglesAttribute::apply> ApplyCaller;

	void update() override {
		const char* value = SelectedEntity_getValueForKey( m_key.c_str() );
		DoubleVector3 pitch_yaw_roll( 0, 0, 0 );
		if ( !string_empty( value ) && !string_parse_vector3( value, pitch_yaw_roll ) ) {
			pitch_yaw_roll = DoubleVector3( 0, 0, 0 );
		}
		for ( int i = 0; i < 3; ++i )
			m_angles[i].setText( StringStream<32>( angle_normalised( pitch_yaw_roll[i] ) ).c_str() );
	}
	typedef MemberCaller<AnglesAttribute, void(), &AnglesAttribute::update> UpdateCaller;

	void applyCam(){
		const Vector3 angles = camera_angles_for_entity();
		m_angles[0].setFloat( angles[0] );
		m_angles[1].setFloat( angles[1] );
		m_angles[2].setFloat( 0 );
		apply();
	}
	typedef MemberCaller<AnglesAttribute, void(), &AnglesAttribute::applyCam> ApplyCamCaller;
};

class Vector3Attribute final : public EntityAttribute
{
	const CopiedString m_key;
	NonModalEntry m_vector3[3];
public:
	Vector3Attribute( const char* key ) :
		m_key( key ),
		m_vector3{ { ApplyCaller( *this ), UpdateCaller( *this ) }, { ApplyCaller( *this ), UpdateCaller( *this ) }, { ApplyCaller( *this ), UpdateCaller( *this ) } }{
	}
	void release() override {
		delete this;
	}
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect ) override {
		buildEntries( ui, name, m_vector3, rect );
	}
	void apply(){
		const auto vector3 = StringStream<64>( m_vector3[0].getFloat(),
		                                  ' ', m_vector3[1].getFloat(),
		                                  ' ', m_vector3[2].getFloat() );
		Scene_EntitySetKeyValue_Selected_Undoable( m_key.c_str(), vector3 );
	}
	typedef MemberCaller<Vector3Attribute, void(), &Vector3Attribute::apply> ApplyCaller;

	void update() override {
		const char* value = SelectedEntity_getValueForKey( m_key.c_str() );
		DoubleVector3 x_y_z( 0, 0, 0 );
		if ( !string_empty( value ) && !string_parse_vector3( value, x_y_z ) ) {
			x_y_z = DoubleVector3( 0, 0, 0 );
		}
		for ( int i = 0; i < 3; ++i )
			m_vector3[i].setText( StringStream<32>( x_y_z[i] ).c_str() );
	}
	typedef MemberCaller<Vector3Attribute, void(), &Vector3Attribute::update> UpdateCaller;
};

class ListAttribute final : public EntityAttribute
{
	const CopiedString m_key;
	int m_index{};
	const ListAttributeType& m_type;
public:
	ListAttribute( const char* key, const ListAttributeType& type ) :
		m_key( key ),
		m_type( type ){
	}
	void release() override {
		delete this;
	}
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect ) override {
		// ui::combo() doesn't tell when the current item is chosen again, which applies it to all selected entities
		const ui::Id id = ui.id( "!combo" );
		mu_update_control( &ui.mu(), id, rect, 0 );
		const bool open = ui.isPopupOpen( id );
		const ui::Theme& theme = ui.theme();
		ui.drawRect( rect, open ? theme.buttonActive : ui.mu().hover == id ? theme.buttonHover : theme.button );
		ui.drawBox( rect, open ? theme.accent : theme.border );
		ui::Rect area = rect;
		ui.drawIcon( ui::cutRight( area, area.h ), ":down", ui.px( 14 ), theme.text );
		ui::cutLeft( area, ui.px( 6 ) );
		const int count = int( std::distance( m_type.begin(), m_type.end() ) );
		if ( m_index < count ) {
			ui.drawText( area, m_type[m_index].first.c_str(), theme.text );
		}
		nameForScripts( ui, StringStream<64>( name, " combo" ).c_str(), rect );
		if ( ui.pressed( id ) ) {
			open ? ui.closePopups() : ui.openPopup( id, rect );
		}
		if ( ui.beginPopup( id, rect.w ) ) {
			for ( int i = 0; i < count; ++i )
			{
				const bool checked = i == m_index;
				mu_push_id( &ui.mu(), &i, sizeof( i ) );
				if ( ui::menuItem( ui, m_type[i].first.c_str(), { .checked = &checked } ) ) {
					m_index = i;
					postForAttribute( ui, ApplyCaller( *this ) );
				}
				mu_pop_id( &ui.mu() );
			}
			ui.endPopup();
		}
	}
	void apply(){
		Scene_EntitySetKeyValue_Selected_Undoable( m_key.c_str(), m_type[m_index].second.c_str() );
	}
	typedef MemberCaller<ListAttribute, void(), &ListAttribute::apply> ApplyCaller;

	void update() override {
		const char* value = SelectedEntity_getValueForKey( m_key.c_str() );
		ListAttributeType::const_iterator i = m_type.findValue( value );
		if ( i != m_type.end() ) {
			m_index = static_cast<int>( std::distance( m_type.begin(), i ) );
		}
		else
		{
			m_index = 0;
		}
	}
	typedef MemberCaller<ListAttribute, void(), &ListAttribute::update> UpdateCaller;
};


namespace
{
bool g_entityInspector_windowConstructed = false;

std::vector<EntityClass*> g_entityClassList; // sorted by name
int g_entityClassCurrent = -1;
bool g_entityClassScroll; // make the current one visible

/// \brief Read-only text, wrapped, with a selection that can be copied.
class CommentView
{
	struct Line
	{
		size_t begin, end;
		size_t bold; // end of the bold part
	};
	ui::TextEdit m_edit{ true };
	std::vector<Line> m_lines;
	int m_width{};
	int m_fontHeight{};
	bool m_focused{};
	bool m_dragging{};
	bool m_scrollToTop{};

	void wrap( ui::Font& font, int width );
public:
	void setText( const char* text ){
		m_edit.reset( text );
		m_width = 0;
		m_scrollToTop = true;
	}
	bool focused() const {
		return m_focused;
	}
	void build( ui::Ui& ui, const ui::Rect& rect );
}
g_entityClassComment;

struct Spawnflag
{
	std::string name;
	std::string tooltip;
	bool checked;
};
Spawnflag g_entitySpawnflagsCheck[MAX_FLAGS];

std::string g_entityKeyEntry;
std::string g_entityValueEntry;

bool g_focusToggleButton;

std::vector<std::pair<std::string, std::string>> g_entprops_store;
int g_entpropsCurrent = -1;
ui::Id g_entpropsId; // of the list, while it is the last thing that was used

const EntityClass* g_current_flags = 0;
const EntityClass* g_current_comment = 0;
const EntityClass* g_current_attributes = 0;

// the number of active spawnflags
int g_spawnflag_count;
// table: index, match spawnflag item to the spawnflag index (i.e. which bit)
int spawn_table[MAX_FLAGS];

typedef std::vector<EntityAttribute*> EntityAttributes;
EntityAttributes g_entityAttributes;

/// \brief Line of the attribute list.
struct AttributeRow
{
	std::string key; // empty: separator
	std::string tooltip;
	EntityAttribute* attribute;
};
std::vector<AttributeRow> g_attributeBox;

// places of the lines between the parts, relative to the height
float g_splitter[3] = { 55 / 740.f, 230 / 740.f, 485 / 740.f };
}

void GlobalEntityAttributes_clear(){
	for ( EntityAttribute* attr : g_entityAttributes )
	{
		attr->release();
	}
	g_entityAttributes.clear();
	g_attributeBox.clear();
	++g_attributesSerial;
}

class GetKeyValueVisitor : public Entity::Visitor
{
	KeyValues& m_keyvalues;
public:
	GetKeyValueVisitor( KeyValues& keyvalues )
		: m_keyvalues( keyvalues ){
	}

	void visit( const char* key, const char* value ) override {
		m_keyvalues.insert( KeyValues::value_type( CopiedString( key ), CopiedString( value ) ) );
	}
};

void Entity_GetKeyValues( const Entity& entity, KeyValues& keyvalues, KeyValues& defaultValues ){
	GetKeyValueVisitor visitor( keyvalues );

	entity.forEachKeyValue( visitor );

	for ( const auto& [ key, value ] : entity.getEntityClass().m_attributes )
	{
		if( EntityClassAttribute_isSeparator( value ) ) {
			continue;
		}
		defaultValues.insert( KeyValues::value_type( key, value.m_value ) );
	}
}

void Entity_GetKeyValues_Selected( KeyValues& keyvalues, KeyValues& defaultValues ){
	class EntityGetKeyValues : public SelectionSystem::Visitor
	{
		KeyValues& m_keyvalues;
		KeyValues& m_defaultValues;
		mutable std::set<Entity*> m_visited;
	public:
		EntityGetKeyValues( KeyValues& keyvalues, KeyValues& defaultValues )
			: m_keyvalues( keyvalues ), m_defaultValues( defaultValues ){
		}
		void visit( scene::Instance& instance ) const override {
			Entity* entity = Node_getEntity( instance.path().top() );
			if ( entity == 0 && instance.path().size() != 1 ) {
				entity = Node_getEntity( instance.path().parent() );
			}
			if ( entity != 0 && m_visited.insert( entity ).second ) {
				Entity_GetKeyValues( *entity, m_keyvalues, m_defaultValues );
			}
		}
	} visitor( keyvalues, defaultValues );
	GlobalSelectionSystem().foreachSelected( visitor );
}

const char* keyvalues_valueforkey( KeyValues& keyvalues, const char* key ){
	KeyValues::iterator i = keyvalues.find( CopiedString( key ) );
	if ( i != keyvalues.end() ) {
		return ( *i ).second.c_str();
	}
	return "";
}

class EntityClassListStoreAppend : public EntityClassVisitor
{
public:
	void visit( EntityClass* e ) override {
		g_entityClassList.push_back( e );
	}
};

void EntityClassList_fill(){
	EntityClassListStoreAppend append;
	GlobalEntityClassManager().forEach( append );
	std::ranges::stable_sort( g_entityClassList, []( const EntityClass* one, const EntityClass* other ){
		return string_less( one->name(), other->name() );
	} );
}

void EntityClassList_clear(){
	g_entityClassList.clear();
	g_entityClassCurrent = -1;
}

void CommentView::wrap( ui::Font& font, int width ){
	m_lines.clear();
	const std::string_view text = m_edit.text();
	const auto word = []( char c ){
		return ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_';
	};
	for ( size_t begin = 0; ; )
	{
		const size_t end = std::min( text.find( '\n', begin ), text.size() );
		// Catch patterns like "\nstuff :" used to describe keys and spawnflags, and make them bold for readability.
		size_t bold = begin;
		while ( bold < end && char_is_whitespace( text[bold] ) )
			++bold;
		const size_t wordBegin = bold;
		while ( bold < end && word( text[bold] ) )
			++bold;
		size_t colon = bold;
		while ( colon < end && char_is_whitespace( text[colon] ) )
			++colon;
		if ( bold == wordBegin || colon == end || text[colon] != ':' ) {
			bold = begin;
		}
		do {
			const size_t length = wrappedLength( font, text.substr( begin, end - begin ), width );
			m_lines.push_back( { begin, begin + length, std::clamp( bold, begin, begin + length ) } );
			begin += length;
		} while ( begin < end );
		if ( end == text.size() ) {
			break;
		}
		begin = end + 1;
	}
}

void CommentView::build( ui::Ui& ui, const ui::Rect& rect ){
	ui::Font& font = ui.font();
	const int padding = ui.px( 5 ), rowHeight = font.height();
	const int width = rect.w - padding * 2 - ui.px( 11 ); // of the scroll bar
	if ( ( m_width != width || m_fontHeight != rowHeight ) && width > 0 ) {
		m_width = width;
		m_fontHeight = rowHeight;
		wrap( font, width );
	}
	const std::string_view text = m_edit.text();
	const int count = text.empty() ? 0 : int( m_lines.size() );
	constexpr const char* name = "!comment";
	if ( std::exchange( m_scrollToTop, false ) ) {
		ui::listScrollTo( ui, name, 0, rowHeight );
	}
	if ( m_focused ) {
		const int page = std::max( 1, rect.h / rowHeight - 1 );
		const auto scroll = [&]( int lines ){
			mu_Container& container = *mu_get_container( &ui.mu(), name );
			container.scroll.y = std::clamp( container.scroll.y + lines * rowHeight, 0, std::max( 0, count * rowHeight - container.body.h ) );
			ui.requestRedraw();
		};
		for ( const auto& [ key, lines ] : { std::pair<uint16_t, int>( ui::KeyUp, -1 ), { ui::KeyDown, 1 }, { ui::KeyPageUp, -page }, { ui::KeyPageDown, page }, { ui::KeyHome, -count }, { ui::KeyEnd, count } } )
			if ( ui.keyPressed( { key } ) ) {
				scroll( lines );
			}
		if ( ui.keyPressed( { 'C', ui::ModCtrl } ) && m_edit.hasSelection() && ui.clipboard.set ) {
			ui.clipboard.set( m_edit.selected() );
		}
		if ( ui.keyPressed( { 'A', ui::ModCtrl } ) ) {
			m_edit.selectAll();
		}
	}
	ui::Rect first{}; // row that is shown at the top
	int firstIndex = -1;
	int none = -1;
	const ui::ListEvent event = ui::list( ui, name, rect, count, none, [&]( const ui::ListRow& row ){
		if ( firstIndex < 0 ) {
			firstIndex = row.index;
			first = row.rect;
		}
		const ui::Theme& theme = ui.theme();
		ui.drawRect( row.rect, theme.panel ); // no mark below the mouse
		const Line& line = m_lines[row.index];
		const int x = row.rect.x + padding, y = row.rect.y;
		const std::string_view content = text.substr( line.begin, line.end - line.begin );
		if ( m_edit.hasSelection() && m_edit.selectionBegin() < line.end && m_edit.selectionEnd() > line.begin ) {
			const int begin = font.width( content.substr( 0, std::max( m_edit.selectionBegin(), line.begin ) - line.begin ) );
			const int end = font.width( content.substr( 0, std::min( m_edit.selectionEnd(), line.end ) - line.begin ) );
			ui.drawRect( { x + begin, y, end - begin, row.rect.h }, theme.selection );
		}
		if ( !content.empty() ) {
			ui.drawTextAt( font, content, x, y, theme.text );
			if ( line.bold > line.begin ) {
				ui.drawTextAt( font, content.substr( 0, line.bold - line.begin ), x + 1, y, theme.text );
			}
			nameForScripts( ui, std::string( content ), row.rect );
		}
	}, rowHeight );
	m_focused = event.focused;

	if ( firstIndex >= 0 ) {
		const int row = std::clamp( firstIndex + int( std::floor( float( ui.mouseY() - first.y ) / rowHeight ) ), 0, count - 1 );
		const Line& line = m_lines[row];
		const size_t at = line.begin + font.indexAt( text.substr( line.begin, line.end - line.begin ), ui.mouseX() - first.x - padding );
		if ( event.clicked >= 0 && event.button == ui::MouseLeft ) {
			m_dragging = event.clicks == 1;
			if ( event.clicks == 2 ) {
				m_edit.selectWord( at );
			}
			else if ( event.clicks > 2 ) {
				m_edit.select( line.begin, line.end );
			}
			else{
				m_edit.setCursor( at, ui.modifiers() & ui::ModShift );
			}
		}
		else if ( m_dragging && m_focused && ui.mu().mouse_down == MU_MOUSE_LEFT ) {
			if ( m_edit.cursor() != at ) {
				m_edit.setCursor( at, true );
				ui::listScrollTo( ui, name, row, rowHeight );
			}
		}
		else{
			m_dragging = false;
		}
	}
}

void SetComment( EntityClass* eclass ){
	if ( eclass == g_current_comment ) {
		return;
	}

	g_current_comment = eclass;

	g_entityClassComment.setText( eclass == nullptr ? "" : eclass->comments() );
}

std::string EntityAttribute_getTooltip( const char* name, const char* description ){
	StringOutputStream stream( 256 );
	if( string_not_empty( name ) )
		stream << name;
	if( string_not_empty( description ) ){
		if( !stream.empty() )
			stream << '\n';
		stream << description;
	}
	return stream.c_str();
}

void SpawnFlags_setEntityClass( EntityClass* eclass ){
	if ( eclass == g_current_flags ) {
		return;
	}

	g_current_flags = eclass;

	g_spawnflag_count = 0;

	// do a first pass to count the spawn flags, don't touch the widgets, we don't know in what state they are
	for ( int i = 0; i < MAX_FLAGS; ++i )
	{
		if ( !string_empty( eclass->flagnames[i] ) ) {
			spawn_table[g_spawnflag_count++] = i;
		}
	}

	for ( int i = 0; i < g_spawnflag_count; ++i )
	{
		const auto str = StringStream<16>( LowerCase( eclass->flagnames[spawn_table[i]] ) );

		Spawnflag& check = g_entitySpawnflagsCheck[i];
		check = {};
		check.name = str.c_str();

		if( const EntityClassAttribute* attribute = eclass->flagAttributes[spawn_table[i]] ){
			check.tooltip = EntityAttribute_getTooltip( attribute->m_name.c_str(), attribute->m_description.c_str() );
		}
	}
}

void EntityClassList_setCurrent( int index ){
	if ( g_entityClassCurrent != index ) {
		g_entityClassCurrent = index;
		SetComment( index >= 0 ? g_entityClassList[index] : nullptr );
	}
}

void EntityClassList_selectEntityClass( EntityClass* eclass ){
	const auto found = std::ranges::find_if( g_entityClassList, [eclass]( const EntityClass* other ){
		return string_equal_nocase( other->name(), eclass->name() );
	} );
	const int index = found != g_entityClassList.end() ? int( std::distance( g_entityClassList.begin(), found ) ) : -1;
	g_entityClassScroll |= index != g_entityClassCurrent;
	EntityClassList_setCurrent( index );
	// g_entityClassComment is only updated via g_entityClassList selection change
	// using special -1 case to also update it on selection of unknown entity added during runtime
	// hence SetComment() must handle nullptr
}

void EntityInspector_appendAttribute( const EntityClassAttributePair& attributePair, EntityAttribute& attribute ){
	if( EntityClassAttribute_isSeparator( attributePair.second ) ) {
		g_attributeBox.push_back( { "", "", &attribute } );
		return;
	}

	const char* keyname = attributePair.first.c_str(); //EntityClassAttributePair_getName( attributePair );
	g_attributeBox.push_back( { keyname, EntityAttribute_getTooltip( attributePair.second.m_name.c_str(), attributePair.second.m_description.c_str() ), &attribute } );
}


template<typename Attribute>
class StatelessAttributeCreator
{
public:
	static EntityAttribute* create( const char* name ){
		return new Attribute( name );
	}
};

class EntityAttributeFactory
{
	typedef EntityAttribute* ( *CreateFunc )( const char* name );
	typedef std::map<const char*, CreateFunc, RawStringLess> Creators;
	Creators m_creators;
public:
	EntityAttributeFactory(){
		m_creators.insert( Creators::value_type( "string", &StatelessAttributeCreator<StringAttribute>::create ) );
		m_creators.insert( Creators::value_type( "array", &StatelessAttributeCreator<StringAttribute>::create ) );
		m_creators.insert( Creators::value_type( "integer", &StatelessAttributeCreator<StringAttribute>::create ) );
		m_creators.insert( Creators::value_type( "boolean", &StatelessAttributeCreator<BooleanAttribute>::create ) );
		m_creators.insert( Creators::value_type( "real", &StatelessAttributeCreator<StringAttribute>::create ) );
		m_creators.insert( Creators::value_type( "angle", &StatelessAttributeCreator<AngleAttribute>::create ) );
		m_creators.insert( Creators::value_type( "direction", &StatelessAttributeCreator<DirectionAttribute>::create ) );
		m_creators.insert( Creators::value_type( "vector3", &StatelessAttributeCreator<Vector3Attribute>::create ) );
		m_creators.insert( Creators::value_type( "real3", &StatelessAttributeCreator<Vector3Attribute>::create ) );
		m_creators.insert( Creators::value_type( "angles", &StatelessAttributeCreator<AnglesAttribute>::create ) );
		m_creators.insert( Creators::value_type( "color", &StatelessAttributeCreator<ColorAttribute>::create ) );
		m_creators.insert( Creators::value_type( "target", &StatelessAttributeCreator<StringAttribute>::create ) );
		m_creators.insert( Creators::value_type( "targetname", &StatelessAttributeCreator<StringAttribute>::create ) );
		m_creators.insert( Creators::value_type( "sound", &StatelessAttributeCreator<SoundAttribute>::create ) );
		m_creators.insert( Creators::value_type( "shader", &StatelessAttributeCreator<ShaderAttribute>::create ) );
		m_creators.insert( Creators::value_type( "texture", &StatelessAttributeCreator<TextureAttribute>::create ) );
		m_creators.insert( Creators::value_type( "model", &StatelessAttributeCreator<ModelAttribute>::create ) );
		m_creators.insert( Creators::value_type( "skin", &StatelessAttributeCreator<StringAttribute>::create ) );
	}
	EntityAttribute* create( const char* type, const char* key, const char* name ){
		if( string_equal( type, "separator" ) ) {
			return new SeparatorAttribute( name );
		}

		Creators::iterator i = m_creators.find( type );
		if ( i != m_creators.end() ) {
			return ( *i ).second( key );
		}
		const ListAttributeType* listType = GlobalEntityClassManager().findListType( type );
		if ( listType != 0 ) {
			return new ListAttribute( key, *listType );
		}
		return 0;
	}
};

typedef Static<EntityAttributeFactory> GlobalEntityAttributeFactory;

bool EntityInspector_hasColorVisualization( const EntityClass& eclass ){
	if ( g_selectedKeyValues.contains( "vertexcolor" ) ) {
		return true;
	}
	for ( const auto& attribute : eclass.m_attributes ) {
		if ( string_equal( attribute.first.c_str(), "vertexcolor" ) ) {
			return true;
		}
	}
	return false;
}

void EntityInspector_setEntityClass( EntityClass *eclass ){
	EntityClassList_selectEntityClass( eclass );
	SpawnFlags_setEntityClass( eclass );

	if ( eclass != g_current_attributes ) {
		g_current_attributes = eclass;

		GlobalEntityAttributes_clear();

		for ( const EntityClassAttributePair &pair : eclass->m_attributes )
		{
			EntityAttribute* attribute = GlobalEntityAttributeFactory::instance().create( pair.second.m_type.c_str(), pair.first.c_str(), pair.second.m_name.c_str() );
			if ( attribute != 0 ) {
				g_entityAttributes.push_back( attribute );
				EntityInspector_appendAttribute( pair, *g_entityAttributes.back() );
			}
		}

		if ( EntityInspector_hasColorVisualization( *eclass ) ) {
			auto *attribute = new EditorHideColorAttribute();
			g_entityAttributes.push_back( attribute );
			const EntityClassAttributePair pair( CopiedString( "editor_hidecolor" ),
				EntityClassAttribute( "boolean", "Hide Color", "",
					"Disable this entity's color visualization in the 3D view." ) );
			EntityInspector_appendAttribute( pair, *attribute );
		}
	}
}

void EntityInspector_updateSpawnflags(){
	{
		const int f = atoi( SelectedEntity_getValueForKey( "spawnflags" ) );
		for ( int i = 0; i < g_spawnflag_count; ++i )
		{
			const bool v = !!( f & ( 1 << spawn_table[i] ) );

			g_entitySpawnflagsCheck[i].checked = v;
		}
	}
}

void EntityInspector_applySpawnflags(){
	int f = 0;

	for ( int i = 0; i < g_spawnflag_count; ++i )
	{
		const int v = g_entitySpawnflagsCheck[i].checked;
		f |= v << spawn_table[i];
	}

	char value[32] = {};
	if( f != 0 )
		sprintf( value, "%i", f );

	{
		const auto command = StringStream<64>( "entitySetSpawnflags -flags ", f );
		UndoableCommand undo( command );

		Scene_EntitySetKeyValue_Selected( "spawnflags", value );
	}
}


void EntityInspector_updateKeyValues(){
	if ( !g_entityInspector_windowConstructed ) {
		return;
	}
	g_selectedKeyValues.clear();
	g_selectedDefaultKeyValues.clear();
	Entity_GetKeyValues_Selected( g_selectedKeyValues, g_selectedDefaultKeyValues );

	EntityInspector_setEntityClass( GlobalEntityClassManager().findOrInsert( keyvalues_valueforkey( g_selectedKeyValues, "classname" ), false ) );

	EntityInspector_updateSpawnflags();

	g_entprops_store.clear();
	g_entpropsCurrent = -1;
	// Walk through list and add pairs
	for ( const auto&[ key, value ] : g_selectedKeyValues )
	{
		g_entprops_store.emplace_back( key.c_str(), value.c_str() );
	}

	for ( EntityAttribute *attr : g_entityAttributes )
	{
		attr->update();
	}
	globalUi().requestRedraw();
}

std::string EntityInspector_selectedColorKey(){
	if ( !g_entityInspector_windowConstructed || g_entpropsCurrent < 0 || g_entpropsId == 0 || globalUi().mu().focus != g_entpropsId ) {
		return {};
	}

	const std::string& key = g_entprops_store[g_entpropsCurrent].first;
	if ( string_in_string_nocase( key.c_str(), "color" ) == nullptr ) {
		return {};
	}
	return key;
}

class EntityInspectorDraw
{
	IdleDraw m_idleDraw;
public:
	EntityInspectorDraw() : m_idleDraw( makeCallbackF( EntityInspector_updateKeyValues ) ){
	}
	void queueDraw(){
		m_idleDraw.queueDraw();
	}
	void flush(){
		m_idleDraw.flush();
	}
};

EntityInspectorDraw g_EntityInspectorDraw;


static void EntityInspector_updateAfterApply(){
	g_updatingAfterApply = true;
	g_EntityInspectorDraw.flush();
	g_updatingAfterApply = false;
}

void EntityInspector_keyValueChanged(){
	g_EntityInspectorDraw.queueDraw();
}
void EntityInspector_selectionChanged( const Selectable& ){
	EntityInspector_keyValueChanged();
}

void EntityInspector_applyKeyValue(){
	// Get current selection text
	const std::string key = g_entityKeyEntry;
	const std::string value = g_entityValueEntry;

	// TTimo: if you change the classname to worldspawn you won't merge back in the structural brushes but create a parasite entity
//	if ( !strcmp( key.c_str(), "classname" ) && !strcmp( value.c_str(), "worldspawn" ) ) {
//		message_box( "Cannot change \"classname\" key back to worldspawn." );
//		return;
//	}

	// avoid empty key name; empty value is okay: deletes key
	if( key.empty() )
		return;

	if ( key == "classname" ) {
		Scene_EntitySetClassname_Selected( value.c_str() );
	}
	else
	{
		Scene_EntitySetKeyValue_Selected_Undoable( key.c_str(), value.c_str() );
	}
}

void EntityInspector_clearKeyValue(){
	// Get current selection text
	if( g_entpropsCurrent >= 0 ){
		const std::string key = g_entprops_store[g_entpropsCurrent].first;

		if ( key != "classname" ) {
			const auto command = StringStream<64>( "entityDeleteKey -key ", key.c_str() );
			UndoableCommand undo( command );
			Scene_EntitySetKeyValue_Selected( key.c_str(), "" );
		}
	}
}

void EntityInspector_clearAllKeyValues(){
	UndoableCommand undo( "entityClear" );

	// remove all keys except classname and origin
	for ( const auto&[ key, value ] : g_selectedKeyValues )
	{
		if ( !string_equal( key.c_str(), "classname" ) && !string_equal( key.c_str(), "origin" ) ) {
			Scene_EntitySetKeyValue_Selected( key.c_str(), "" );
		}
	}
}

// =============================================================================
// interface

class EntityInspectorPanel final : public Panel
{
	bool m_listFocused{}; // a list or the comment has the keyboard

	void buildClassList( ui::Ui& ui, const ui::Rect& rect ){
		constexpr const char* name = "!classes";
		if ( std::exchange( g_entityClassScroll, false ) && g_entityClassCurrent >= 0 ) {
			ui::listScrollTo( ui, name, g_entityClassCurrent );
		}
		int current = g_entityClassCurrent;
		const ui::ListEvent event = ui::list( ui, name, rect, int( g_entityClassList.size() ), current, [&]( const ui::ListRow& row ){
			ui.drawText( ui::inset( row.rect, ui.px( 4 ) ), g_entityClassList[row.index]->name(), ui.theme().text );
			nameForScripts( ui, std::string( g_entityClassList[row.index]->name() ) + " class", row.rect );
		} );
		if ( event.changed ) {
			ui.post( [current]{
				if ( current < int( g_entityClassList.size() ) ) {
					EntityClassList_setCurrent( current );
				}
			} );
		}
		if ( event.clicks == 2 && event.button != ui::MouseRight && event.button != ui::MouseMiddle ) { // also Return
			ui.post( [classname = std::string( g_entityClassList[event.clicked]->name() )]{
				Scene_EntitySetClassname_Selected( classname.c_str() );
			} );
		}
		m_listFocused |= event.focused;
	}

	void buildSpawnflags( ui::Ui& ui, ui::Rect& area ){
		if ( g_spawnflag_count == 0 ) {
			return;
		}
		// 4 colums wide max, or window gets too wide
		int columns = std::min( 4, g_spawnflag_count );
		int widths[4];
		for ( ; ; --columns )
		{
			int total = 0;
			std::ranges::fill( widths, 0 );
			for ( int i = 0; i < g_spawnflag_count; ++i )
				widths[i % columns] = std::max( widths[i % columns], ui.font().width( g_entitySpawnflagsCheck[i].name ) + ui.px( 34 ) );
			for ( int i = 0; i < columns; ++i )
				total += widths[i];
			if ( total <= area.w || columns == 1 ) {
				break;
			}
		}
		ui::Rect line{};
		for ( int i = 0; i < g_spawnflag_count; ++i )
		{
			if ( i % columns == 0 ) {
				line = ui::cutTop( area, ui.rowHeight() );
				ui::cutLeft( line, ui.px( 4 ) );
			}
			Spawnflag& check = g_entitySpawnflagsCheck[i];
			const ui::Rect rect = ui::cutLeft( line, widths[i % columns] );
			mu_push_id( &ui.mu(), &i, sizeof( i ) );
			place( ui, rect );
			if ( ui::checkbox( ui, check.name, check.checked ) ) {
				ui.post( EntityInspector_applySpawnflags );
			}
			mu_pop_id( &ui.mu() );
			if ( !check.tooltip.empty() && mouseOver( ui, rect ) ) {
				ui.tooltip( wrapped( ui, check.tooltip ) );
			}
		}
		ui::cutTop( area, ui.px( 2 ) );
	}

	void buildKeyValues( ui::Ui& ui, const ui::Rect& rect ){
		int keyWidth = 0;
		for ( const auto& [ key, value ] : g_entprops_store )
			keyWidth = std::max( keyWidth, ui.font().width( key ) );
		keyWidth += ui.px( 12 );
		const ui::ListEvent event = ui::list( ui, "!keyvalues", rect, int( g_entprops_store.size() ), g_entpropsCurrent, [&]( const ui::ListRow& row ){
			ui::Rect area = ui::inset( row.rect, ui.px( 2 ) );
			ui::cutLeft( area, ui.px( 3 ) );
			ui.drawText( ui::cutLeft( area, keyWidth ), g_entprops_store[row.index].first, ui.theme().text );
			ui.drawText( area, g_entprops_store[row.index].second, ui.theme().text );
			nameForScripts( ui, g_entprops_store[row.index].first + " row " + g_entprops_store[row.index].second, row.rect );
		} );
		if ( event.button != 0 ) {
			std::tie( g_entityKeyEntry, g_entityValueEntry ) = g_entprops_store[event.clicked];
		}
		g_entpropsId = event.focused ? ui.mu().focus : 0;
		if ( event.focused ) {
			m_listFocused = true;
			for ( ui::Event& keyEvent : ui.events() )
				if ( keyEvent.type == ui::Event::KeyDown && !keyEvent.consumed && keyEvent.key.code == ui::KeyDelete ) {
					keyEvent.consumed = true;
					ui.post( EntityInspector_clearKeyValue );
				}
		}
	}

	void buildEntries( ui::Ui& ui, ui::Rect area ){
		const int height = ui.rowHeight(), gap = ui.px( 4 );
		ui::cutLeft( area, gap );
		ui::cutRight( area, gap );
		const auto button = [&]( const char* icon, const char* tooltip, const ui::Rect& rect, bool active, const auto& action ){
			mu_push_id( &ui.mu(), tooltip, int( strlen( tooltip ) ) );
			place( ui, rect );
			const bool wide = rect.w > rect.h; // the icon too
			if ( wide ? ui::button( ui, "" ) : ui::iconButton( ui, icon, tooltip, active ) ) {
				ui.post( action );
			}
			if ( wide ) {
				ui.drawIcon( rect, icon, rect.w - ui.px( 6 ) );
				if ( mouseOver( ui, rect ) ) {
					ui.tooltip( tooltip );
				}
			}
			mu_pop_id( &ui.mu() );
			nameForScripts( ui, tooltip, rect );
		};

		ui::cutTop( area, gap );
		ui::Rect entries = ui::cutTop( area, height * 2 + gap );
		/* select by key/value buttons */
		const ui::Rect both = ui::cutRight( entries, height );
		button( "select.png", "Select by key + value", { both.x, both.y + ( both.h - height ) / 2, height, height }, false, []{
			Select_EntitiesByKeyValue( g_entityKeyEntry.c_str(), g_entityValueEntry.c_str() );
		} );
		ui::cutRight( entries, gap );
		const ui::Rect single = ui::cutRight( entries, height );
		button( "select.png", "Select by key", { single.x, single.y, height, height }, false, []{
			Select_EntitiesByKeyValue( g_entityKeyEntry.c_str(), nullptr );
		} );
		button( "select.png", "Select by value", { single.x, single.y + height + gap, height, height }, false, []{
			Select_EntitiesByKeyValue( nullptr, g_entityValueEntry.c_str() );
		} );
		ui::cutRight( entries, gap );

		const int labelWidth = ui.font().width( "Value" ) + ui.px( 8 );
		ui::Rect keyRect = ui::cutTop( entries, height );
		ui.drawText( ui::cutLeft( keyRect, labelWidth ), "Key", ui.theme().text );
		ui::cutTop( entries, gap );
		ui::Rect valueRect = entries;
		ui.drawText( ui::cutLeft( valueRect, labelWidth ), "Value", ui.theme().text );

		// both keep the focus and their text, whatever keys are pressed
		const ui::Id keyId = ui.id( "!key" ), valueId = ui.id( "!value" );
		const auto pressed = [&]( ui::Id id, const auto& action ){
			if ( ui.mu().focus != id || ui.field.id != id ) {
				return;
			}
			for ( ui::Event& event : ui.events() )
				if ( event.type == ui::Event::KeyDown && !event.consumed ) {
					if ( event.key.code == ui::KeyReturn || event.key.code == ui::KeyEnter ) {
						event.consumed = true;
						action();
					}
					else if ( event.key.code == ui::KeyEscape ) {
						event.consumed = true;
						ui.post( [key = event.key]{ GlobalShortcuts_activate( key ); } );
					}
				}
		};
		pressed( keyId, [&]{
			ui.field.focusRequest = valueId;
			ui.requestRedraw();
		} );
		lineEdit( ui, keyId, keyRect, g_entityKeyEntry, &c_keyNameValidator );
		nameForScripts( ui, "Key field", keyRect );
		pressed( valueId, [&]{ ui.post( EntityInspector_applyKeyValue ); } );
		lineEdit( ui, valueId, valueRect, g_entityValueEntry, &c_keyValueValidator );
		nameForScripts( ui, "Value field", valueRect );

		ui::cutTop( area, gap );
		ui::Rect bar = ui::cutTop( area, height );
		button( "eyes.png", "AutoFocus on Selection", ui::cutRight( bar, height ), g_focusToggleButton, []{
			g_focusToggleButton ^= 1;
			if( g_focusToggleButton )
				FocusAllViews();
		} );
		ui::cutRight( bar, gap );
		button( "arrow_right.png", "Select targets", ui::cutRight( bar, height ), false, []{ Select_ConnectedEntities( false, true, g_focusToggleButton ); } );
		ui::cutRight( bar, gap );
		button( "arrow_left_right.png", "Select connected entities", ui::cutRight( bar, height * 3 / 2 ), false, []{ Select_ConnectedEntities( true, true, g_focusToggleButton ); } );
		ui::cutRight( bar, gap );
		button( "arrow_left.png", "Select targeting entities", ui::cutRight( bar, height ), false, []{ Select_ConnectedEntities( true, false, g_focusToggleButton ); } );
		ui::cutRight( bar, gap );
		place( ui, ui::cutLeft( bar, ( bar.w - gap ) / 2 ) );
		if ( ui::button( ui, "Clear All" ) ) {
			ui.post( EntityInspector_clearAllKeyValues );
		}
		ui::cutLeft( bar, gap );
		place( ui, bar );
		if ( ui::button( ui, "Delete Key" ) ) {
			ui.post( EntityInspector_clearKeyValue );
		}
	}

	void buildAttributes( ui::Ui& ui, const ui::Rect& rect ){
		ui::beginRegion( ui, "!attributes", rect );
		int labelWidth = 0;
		for ( const AttributeRow& row : g_attributeBox )
			labelWidth = std::max( labelWidth, ui.font().width( row.key ) );
		for ( const AttributeRow& row : g_attributeBox )
		{
			ui::row( ui, { -1 } );
			ui::Rect area = ui::next( ui );
			mu_push_id( &ui.mu(), &row.attribute, sizeof( row.attribute ) );
			if ( row.key.empty() ) {
				row.attribute->build( ui, "", area );
			}
			else{
				const ui::Rect label = ui::cutLeft( area, std::clamp( labelWidth, area.w / 4, std::max( area.w / 4, area.w / 2 ) ) );
				ui::cutLeft( area, ui.px( 6 ) );
				ui.drawText( label, row.key, ui.theme().text, MU_OPT_ALIGNRIGHT );
				if ( !row.tooltip.empty() && mouseOver( ui, label ) ) {
					ui.tooltip( wrapped( ui, row.tooltip ) );
				}
				row.attribute->build( ui, row.key.c_str(), area );
			}
			mu_pop_id( &ui.mu() );
		}
		ui::endRegion( ui );
	}

public:
	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		m_listFocused = false;
		// each line only changes the parts beside it
		ui::Rect parts[4], rest = rect;
		constexpr const char* names[] = { "!split0", "!split1", "!split2" };
		const int thickness = ui.px( 5 );
		for ( int i = 0; i < 3; ++i )
		{
			const float height = std::max( 1, rest.h - thickness ), top = rest.y - rect.y;
			float ratio = std::clamp( ( g_splitter[i] * rect.h - top ) / height, 0.f, 1.f );
			const float before = ratio;
			const ui::Split split = ui::splitter( ui, names[i], rest, false, ratio );
			if ( ratio != before ) {
				g_splitter[i] = ( top + ratio * height ) / std::max( 1, rect.h );
				for ( int j = i + 1; j < 3; ++j )
					g_splitter[j] = std::max( g_splitter[j], g_splitter[j - 1] );
			}
			parts[i] = split.first;
			rest = split.second;
		}
		parts[3] = rest;

		buildClassList( ui, parts[0] );
		g_entityClassComment.build( ui, parts[1] );
		m_listFocused |= g_entityClassComment.focused();
		ui::Rect area = parts[2];
		buildSpawnflags( ui, area );
		const ui::Rect entries = ui::cutBottom( area, ui.rowHeight() * 3 + ui.px( 4 ) * 4 );
		buildKeyValues( ui, area );
		ui.drawBox( area, ui.theme().border );
		buildEntries( ui, entries );
		buildAttributes( ui, parts[3] );

		if ( m_listFocused ) { // these keys don't get to the shortcuts
			for ( ui::Event& event : ui.events() )
				if ( event.type == ui::Event::KeyDown && !event.consumed ) {
					constexpr uint16_t keys[] = { ui::KeyReturn, ui::KeyEnter, ui::KeyTab, ui::KeyUp, ui::KeyDown, ui::KeyPageUp, ui::KeyPageDown };
					event.consumed = std::ranges::find( keys, event.key.code ) != std::end( keys );
				}
		}
	}
};

Panel* EntityInspector_constructWindow(){
	static EntityInspectorPanel panel;

	g_entityInspector_windowConstructed = true;
	EntityClassList_clear();
	EntityClassList_fill();

	typedef FreeCaller<void(const Selectable&), EntityInspector_selectionChanged> EntityInspectorSelectionChangedCaller;
	GlobalSelectionSystem().addSelectionChangeCallback( EntityInspectorSelectionChangedCaller() );
	GlobalEntityCreator().setKeyValueChangedFunc( EntityInspector_keyValueChanged );

	return &panel;
}

class EntityInspector : public ModuleObserver
{
	std::size_t m_unrealised;
public:
	EntityInspector() : m_unrealised( 1 ){
	}
	void realise() override {
		if ( --m_unrealised == 0 ) {
			if ( g_entityInspector_windowConstructed ) {
				//globalOutputStream() << "Entity Inspector: realise\n";
				EntityClassList_fill();
				EntityInspector_keyValueChanged();
			}
		}
	}
	void unrealise() override {
		if ( ++m_unrealised == 1 ) {
			if ( g_entityInspector_windowConstructed ) {
				//globalOutputStream() << "Entity Inspector: unrealise\n";
				EntityClassList_clear();
				// everything that refers to the classes
				GlobalEntityAttributes_clear();
				g_spawnflag_count = 0;
				g_current_flags = g_current_attributes = nullptr;
				SetComment( nullptr );
			}
		}
	}
};

EntityInspector g_EntityInspector;

static void SplitterImport( const char* string ){
	float sizes[3];
	if ( sscanf( string, "%f %f %f", &sizes[0], &sizes[1], &sizes[2] ) == 3 && std::ranges::is_sorted( sizes ) && sizes[0] >= 0 && sizes[2] <= 1 ) {
		std::ranges::copy( sizes, g_splitter );
	}
}
static void SplitterExport( const StringImportCallback& importer ){
	importer( StringStream<64>( g_splitter[0], ' ', g_splitter[1], ' ', g_splitter[2] ) );
}

void EntityInspector_construct(){
	GlobalPreferenceSystem().registerPreference( "EntityInspectorSplitter", makeCallbackF( SplitterImport ), makeCallbackF( SplitterExport ) );
	GlobalEntityClassManager().attach( g_EntityInspector );
}

void EntityInspector_destroy(){
	g_entityInspector_windowConstructed = false;
	GlobalEntityAttributes_clear();
	GlobalEntityClassManager().detach( g_EntityInspector );
}
