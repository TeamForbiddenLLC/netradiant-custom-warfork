#include "ui.h"

#include "utf8.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ui
{
namespace
{
const mu_Layout& layout( Ui& ui ){
	return ui.mu().layout_stack.items[ui.mu().layout_stack.idx - 1];
}
mu_Layout& mutableLayout( Ui& ui ){
	return ui.mu().layout_stack.items[ui.mu().layout_stack.idx - 1];
}
bool over( Ui& ui, Rect rect ){
	return mu_mouse_over( &ui.mu(), rect );
}
Color faded( Color colour ){
	colour.a /= 3;
	return colour;
}
/// \brief Frame of a button like widget.
void drawButton( Ui& ui, Id id, Rect rect, bool active, bool enabled ){
	const Theme& theme = ui.theme();
	ui.drawRect( rect, active ? theme.buttonActive : enabled && ui.mu().hover == id ? theme.buttonHover : theme.button );
	ui.drawBox( rect, active ? theme.accent : theme.border );
	ui.drawFocus( id, rect );
}
bool containsNoCase( std::string_view text, std::string_view part ){
	return std::search( text.begin(), text.end(), part.begin(), part.end(), []( char a, char b ){ return tolower( static_cast<unsigned char>( a ) ) == tolower( static_cast<unsigned char>( b ) ); } ) != text.end();
}
}

// layout

void row( Ui& ui, std::initializer_list<int> widths, int height ){
	mu_layout_row( &ui.mu(), int( widths.size() ), widths.begin(), height );
}

Rect next( Ui& ui ){
	return mu_layout_next( &ui.mu() );
}

void beginRegion( Ui& ui, std::string_view name, Rect rect, bool scroll ){
	mu_layout_set_next( &ui.mu(), rect, 0 );
	mu_begin_panel_ex( &ui.mu(), std::string( name ).c_str(), scroll ? 0 : MU_OPT_NOSCROLL );
	ui.pages.push_back( scroll ? mu_get_current_container( &ui.mu() ) : nullptr );
}

void endRegion( Ui& ui ){
	ui.pages.pop_back();
	mu_end_panel( &ui.mu() );
}

Split splitter( Ui& ui, std::string_view name, Rect area, bool columns, float& ratio ){
	const Id id = ui.id( name );
	const int thickness = ui.px( 5 );
	const int size = ( columns ? area.w : area.h ) - thickness;
	const int minimum = std::min( ui.px( 60 ), size / 2 );
	const auto position = [&]{
		return std::clamp( int( size * ratio + .5f ), minimum, std::max( minimum, size - minimum ) );
	};
	const auto bar = [&]{
		return columns ? Rect{ area.x + position(), area.y, thickness, area.h } : Rect{ area.x, area.y + position(), area.w, thickness };
	};
	mu_update_control( &ui.mu(), id, bar(), 0 );
	if ( ui.mu().focus == id && ui.mu().mouse_down == MU_MOUSE_LEFT && size > 0 ) {
		const int mouse = columns ? ui.mouseX() - area.x : ui.mouseY() - area.y;
		ratio = std::clamp( float( mouse - thickness / 2 ) / size, 0.f, 1.f );
	}
	const bool active = ui.mu().hover == id || ui.mu().focus == id;
	ui.drawRect( bar(), active ? ui.theme().accent : ui.theme().title );
	const int at = position();
	if ( columns ) {
		return { { area.x, area.y, at, area.h }, { area.x + at + thickness, area.y, size - at, area.h } };
	}
	return { { area.x, area.y, area.w, at }, { area.x, area.y + at + thickness, area.w, size - at } };
}

int tabs( Ui& ui, std::string_view name, std::span<const char* const> labels, int& current ){
	Rect bar = next( ui );
	mu_push_id( &ui.mu(), name.data(), int( name.size() ) );
	ui.drawRect( { bar.x, bar.y + bar.h - 1, bar.w, 1 }, ui.theme().border );
	for ( int i = 0; i < int( labels.size() ); ++i )
	{
		const Id id = ui.id( labels[i] );
		const Rect rect = cutLeft( bar, ui.font().width( labels[i] ) + ui.px( 20 ) );
		mu_update_control( &ui.mu(), id, rect, 0 );
		if ( ui.pressed( id ) ) {
			current = i;
		}
		const bool active = current == i;
		ui.drawRect( rect, active ? ui.theme().panel : ui.mu().hover == id ? ui.theme().buttonHover : ui.theme().title );
		if ( active ) {
			ui.drawRect( { rect.x, rect.y, rect.w, ui.px( 2 ) }, ui.theme().accent );
		}
		ui.drawText( rect, labels[i], active ? ui.theme().text : ui.theme().textDisabled, MU_OPT_ALIGNCENTER );
	}
	mu_pop_id( &ui.mu() );
	return current;
}

// simple widgets

void label( Ui& ui, std::string_view text, int align ){
	ui.drawText( next( ui ), text, ui.theme().text, align );
}

/// \brief Address in \p word, for example "(me@example.com)". Empty if there is none.
static std::string_view findLink( std::string_view word ){
	size_t begin = std::min( word.find( "http://" ), word.find( "https://" ) );
	if ( begin == word.npos ) {
		const size_t at = word.find( '@' );
		if ( at == word.npos ) {
			return {};
		}
		const auto usable = []( char c ){ return isalnum( static_cast<unsigned char>( c ) ) || c == '.' || c == '_' || c == '-' || c == '+'; };
		begin = at;
		while ( begin > 0 && usable( word[begin - 1] ) )
			--begin;
		size_t end = at + 1;
		while ( end < word.size() && usable( word[end] ) )
			++end;
		while ( word[end - 1] == '.' )
			--end;
		const std::string_view host = word.substr( at + 1, end - at - 1 );
		return begin == at || host.find( '.' ) == host.npos ? std::string_view() : word.substr( begin, end - begin );
	}
	size_t end = word.size();
	while ( strchr( ".,;:!?)>\"'", word[end - 1] ) != nullptr )
		--end;
	return word.substr( begin, end - begin );
}

/// \brief Wraps text like mu_text(), and makes the addresses in it clickable.
static void linkedText( Ui& ui, std::string_view text ){
	mu_Context& mu = ui.mu();
	Font& font = ui.font();
	mu_layout_begin_column( &mu );
	row( ui, { -1 }, font.height() );
	int index = 0;
	for ( size_t lineBegin = 0; lineBegin <= text.size(); )
	{
		const size_t lineEnd = std::min( text.find( '\n', lineBegin ), text.size() );
		std::string_view line = text.substr( lineBegin, lineEnd - lineBegin );
		lineBegin = lineEnd + 1;
		Rect rect = next( ui );
		int x = 0;
		while ( !line.empty() )
		{
			const std::string_view word = line.substr( 0, line.find( ' ' ) );
			line.remove_prefix( std::min( word.size() + 1, line.size() ) );
			if ( x > 0 && x + font.width( word ) > rect.w ) {
				rect = next( ui );
				x = 0;
			}
			const std::string_view link = findLink( word );
			const auto draw = [&]( std::string_view part, Color colour ){
				ui.drawTextAt( font, part, rect.x + x, rect.y, colour );
				x += font.width( part );
			};
			if ( link.empty() ) {
				draw( word, ui.theme().text );
			}
			else{
				const size_t before = link.data() - word.data();
				draw( word.substr( 0, before ), ui.theme().text );
				const Rect place{ rect.x + x, rect.y, font.width( link ), rect.h };
				const Id id = ui.id( "!link" + std::to_string( index++ ) );
				mu_update_control( &mu, id, place, 0 );
				draw( link, ui.theme().accent );
				if ( mu.hover == id ) {
					ui.drawRect( { place.x, place.y + place.h - 1, place.w, 1 }, ui.theme().accent );
				}
				if ( ui.onShown ) {
					ui.onShown( link, place );
				}
				if ( ui.pressed( id ) ) {
					ui.post( [&ui, address = ( link.find( "://" ) == link.npos ? "mailto:" : "" ) + std::string( link )]{ ui.openLink( address ); } );
				}
				draw( word.substr( before + link.size() ), ui.theme().text );
			}
			x += font.width( " " );
		}
	}
	mu_layout_end_column( &mu );
}

void paragraph( Ui& ui, const std::string& text ){
	row( ui, { -1 } );
	if ( ui.openLink && ( text.find( '@' ) != text.npos || text.find( "://" ) != text.npos ) ) {
		linkedText( ui, text );
	}
	else{
		mu_text( &ui.mu(), text.c_str() );
	}
	if ( ui.onShown ) {
		ui.onShown( text, ui.mu().last_rect ); // drawn by microui
	}
}

void heading( Ui& ui, std::string_view text ){
	row( ui, { -1 } );
	const Rect rect = next( ui );
	ui.drawText( rect, text, ui.theme().accent );
	const int x = rect.x + ui.font().width( text ) + ui.px( 8 );
	ui.drawRect( { x, rect.y + rect.h / 2, rect.x + rect.w - x, 1 }, ui.theme().border );
}

bool button( Ui& ui, std::string_view text, bool enabled ){
	const Id id = ui.id( text );
	const Rect rect = next( ui );
	ui.control( id, rect, Ui::Control::Button, enabled );
	drawButton( ui, id, rect, false, enabled );
	ui.drawText( inset( rect, ui.px( 3 ) ), text, enabled ? ui.theme().text : ui.theme().textDisabled, MU_OPT_ALIGNCENTER );
	return enabled && ui.pressed( id );
}

bool iconButton( Ui& ui, const std::string& name, std::string_view tooltip, bool active, bool enabled ){
	const Id id = ui.id( name );
	const Rect rect = next( ui );
	ui.control( id, rect, Ui::Control::Button, enabled );
	drawButton( ui, id, rect, active, enabled );
	const Color colour = name[0] == ':' ? ui.theme().text : rgb( 255, 255, 255 );
	ui.drawIcon( rect, name, std::min( rect.w, rect.h ) - ui.px( 4 ), enabled ? colour : faded( colour ) );
	if ( over( ui, rect ) ) {
		ui.tooltip( tooltip );
	}
	return enabled && ui.pressed( id );
}

/// \param group null for a check box
static bool choice( Ui& ui, std::string_view text, const char* frame, const char* mark, bool marked, bool enabled, const void* group ){
	const Id id = ui.id( text );
	const Rect rect = next( ui );
	ui.control( id, rect, group != nullptr ? Ui::Control::Radio : Ui::Control::Toggle, enabled, group, marked );
	const int size = std::min( ui.px( 16 ), rect.h );
	const Rect box{ rect.x, rect.y + ( rect.h - size ) / 2, size, size };
	const Theme& theme = ui.theme();
	const Color fill = !enabled ? theme.panel : ui.mu().hover == id ? theme.fieldHover : theme.field;
	if ( frame != nullptr ) {
		ui.drawIcon( box, frame, size, theme.border );
		ui.drawIcon( box, frame, size - 2, fill );
	}
	else{
		ui.drawRect( box, fill );
		ui.drawBox( box, theme.border );
	}
	if ( marked ) {
		ui.drawIcon( box, mark, size, enabled ? theme.accent : theme.textDisabled );
	}
	const int skip = size + ui.px( 6 );
	ui.drawText( { rect.x + skip, rect.y, rect.w - skip, rect.h }, text, enabled ? theme.text : theme.textDisabled );
	ui.drawFocus( id, { rect.x, rect.y, std::min( rect.w, skip + ui.font().width( text ) + ui.px( 4 ) ), rect.h } );
	return enabled && ui.pressed( id );
}

bool checkbox( Ui& ui, std::string_view text, bool& value, bool enabled ){
	if ( choice( ui, text, nullptr, ":check", value, enabled, nullptr ) ) {
		value = !value;
		return true;
	}
	return false;
}

bool radio( Ui& ui, std::string_view text, int& value, int option, bool enabled, const void* group ){
	if ( choice( ui, text, ":circle", ":dot", value == option, enabled, group != nullptr ? group : &value ) && value != option ) {
		value = option;
		return true;
	}
	return false;
}

bool slider( Ui& ui, std::string_view name, float& value, float min, float max, const char* format, float step, bool enabled ){
	const Id id = ui.id( name );
	const Rect rect = next( ui );
	ui.control( id, rect, Ui::Control::Slider, enabled );
	const float before = value;
	if ( enabled ) {
		if ( ui.mu().focus == id && ( ui.mu().mouse_down | ui.mu().mouse_pressed ) == MU_MOUSE_LEFT && rect.w > 0 ) {
			value = min + ( ui.mouseX() - rect.x ) * ( max - min ) / rect.w;
		}
		if ( const int steps = ui.keySteps( id ) + 3 * ui.wheelSteps( id, rect, false ) ) {
			value += steps * ( step != 0 ? step : ( max - min ) / 100 );
		}
	}
	value = std::clamp( value, min, max );
	const Theme& theme = ui.theme();
	ui.drawRect( rect, !enabled ? theme.panel : ui.mu().hover == id ? theme.fieldHover : theme.field );
	ui.drawRect( { rect.x, rect.y, int( rect.w * ( value - min ) / ( max - min ) ), rect.h }, enabled ? theme.selection : theme.button );
	ui.drawBox( rect, theme.border );
	ui.drawFocus( id, rect );
	char text[64];
	snprintf( text, sizeof( text ), format, value );
	ui.drawText( rect, text, enabled ? theme.text : theme.textDisabled, MU_OPT_ALIGNCENTER );
	return value != before;
}

bool combo( Ui& ui, std::string_view name, int& current, std::span<const std::string> options ){
	const Id id = ui.id( name );
	Rect rect = next( ui );
	const int count = int( options.size() );
	const int before = current;
	ui.control( id, rect, Ui::Control::Combo );
	if ( const int steps = ui.keySteps( id ); steps != 0 && count > 0 ) {
		current = std::clamp( current + steps, 0, count - 1 );
	}
	const bool open = ui.isPopupOpen( id );
	drawButton( ui, id, rect, open, true );
	const Rect anchor = rect;
	ui.drawIcon( cutRight( rect, rect.h ), ":down", ui.px( 14 ), ui.theme().text );
	cutLeft( rect, ui.px( 6 ) );
	if ( current >= 0 && current < count ) {
		ui.drawText( rect, options[current], ui.theme().text );
	}
	if ( ui.pressed( id ) ) {
		if ( open ) {
			ui.closePopups();
		}
		else{
			ui.openList( id, anchor, current < count ? current : -1 );
		}
	}
	if ( ui.beginPopup( id, anchor.w ) ) {
		bool chosen = false;
		for ( int i = 0; i < count; ++i )
		{
			const bool checked = i == current;
			mu_push_id( &ui.mu(), &i, sizeof( i ) );
			if ( menuItem( ui, options[i], { .checked = &checked } ) ) {
				current = i;
				chosen = true;
			}
			mu_pop_id( &ui.mu() );
		}
		ui.endPopup();
		if ( chosen && ui.navigation.collecting ) { // the click has moved the focus into the list
			mu_set_focus( &ui.mu(), id );
		}
	}
	return current != before;
}

/// \brief Menu of the right mouse button for a text. Call it after the text was built.
/// \param opened the button was pressed
/// \return true if an item was chosen. The click on it has taken the focus of the text
static bool editMenu( Ui& ui, Id id, TextEdit& edit, bool readOnly, bool opened ){
	if ( opened ) {
		ui.openList( id, { ui.mouseX(), ui.mouseY(), 0, 0 } );
	}
	if ( !ui.beginPopup( id ) ) {
		return false;
	}
	bool chosen = false;
	const auto item = [&]( const char* text, Key key, bool enabled ){
		if ( menuItem( ui, text, { .shortcut = key, .enabled = enabled } ) ) {
			key.code == KeyDelete ? edit.insert( {} ) : void( edit.key( key, ui.clipboard ) );
			chosen = true;
		}
	};
	const bool selection = edit.hasSelection();
	item( "Undo", { 'Z', ModCtrl }, !readOnly && edit.canUndo() );
	item( "Redo", { 'Z', ModCtrl | ModShift }, !readOnly && edit.canRedo() );
	menuSeparator( ui );
	item( "Cut", { 'X', ModCtrl }, !readOnly && selection );
	item( "Copy", { 'C', ModCtrl }, selection );
	item( "Paste", { 'V', ModCtrl }, !readOnly && ui.clipboard.get && !ui.clipboard.get().empty() );
	item( "Delete", { KeyDelete }, !readOnly && selection );
	menuSeparator( ui );
	item( "Select All", { 'A', ModCtrl }, edit.selectionEnd() - edit.selectionBegin() < edit.text().size() );
	ui.endPopup();
	return chosen;
}
constexpr Id c_editMenu = 0x7c3f2a19; // changes the id of the text

// text fields

int textField( Ui& ui, std::string_view name, std::string& value, const FieldOptions& options ){
	const Id id = ui.id( name );
	return textFieldRaw( ui, id, next( ui ), value, options );
}

int textFieldRaw( Ui& ui, Id id, Rect rect, std::string& value, const FieldOptions& options ){
	mu_Context& mu = ui.mu();
	Ui::Field& field = ui.field;
	const Theme& theme = ui.theme();
	int result = 0;

	if ( field.focusNext && options.enabled ) {
		field.focusNext = false;
		mu_set_focus( &mu, id );
	}
	const Id menu = id ^ c_editMenu;
	const bool menuPressed = field.id == id && mu.focus == id && mu.mouse_pressed != 0 && ui.isPopupOpen( menu ) && ui.popupHovered();
	ui.control( id, rect, Ui::Control::Field, options.enabled );
	if ( menuPressed ) {
		mu_set_focus( &mu, id ); // a click into the menu does not leave the field
	}
	const Id previous = field.lastBuilt;
	if ( options.enabled ) {
		field.lastBuilt = id;
	}

	const int padding = ui.px( 5 );
	const Rect inner{ rect.x + padding, rect.y, rect.w - padding * 2, rect.h };
	const Id popup = id ^ 0x5b9e33d1; // suggestions

	// a click on a suggestion takes the focus from the field, but still belongs to it
	const bool suggestionClicked = field.id == id && mu.focus != id && mu.mouse_pressed == MU_MOUSE_LEFT && field.hovered != -1 && ui.isPopupOpen( popup );
	if ( suggestionClicked ) {
		std::vector<const std::string*> matches;
		for ( const std::string& text : options.suggestions )
			if ( matches.size() < 12 && containsNoCase( text, field.edit.text() ) && text != field.edit.text() ) {
				matches.push_back( &text );
			}
		if ( field.hovered < int( matches.size() ) ) {
			field.edit.selectAll();
			field.edit.insert( *matches[field.hovered] );
			result |= Changed;
		}
		ui.closeSubPopups();
	}

	if ( field.finishedId == id ) {
		field.finishedId = 0;
		value = field.finishedText;
		result |= Finished;
	}
	else if ( field.id == id && mu.focus != id ) {
		field.id = 0;
		value = field.edit.text();
		result |= Finished;
	}
	else if ( mu.focus == id && field.id != id ) {
		if ( field.id != 0 ) {
			field.finishedId = field.id;
			field.finishedText = field.edit.text();
		}
		field.id = id;
		field.original = value;
		field.edit.reset( value );
		field.scroll = 0;
		field.dragging = false;
		field.suggestion = field.hovered = -1;
		field.edit.selectAll();
	}

	std::vector<const std::string*> suggestions;
	const auto suggest = [&]{
		suggestions.clear();
		for ( const std::string& text : options.suggestions )
			if ( suggestions.size() < 12 && containsNoCase( text, value ) && text != value ) {
				suggestions.push_back( &text );
			}
	};

	if ( field.id == id ) {
		TextEdit& edit = field.edit;
		field.previous = previous;
		ui.claimKeyboard( Ui::Claim::Text );
		if ( edit.text() != value ) {
			edit.reset( value );
			edit.setCursor( value.size() );
		}
		suggest();
		if ( field.suggestion >= int( suggestions.size() ) ) {
			field.suggestion = -1;
		}

		// mouse
		const size_t at = ui.font().indexAt( edit.text(), ui.mouseX() - inner.x + field.scroll );
		if ( menuPressed ) {
			field.dragging = false;
		}
		else if ( ui.pressed( id ) ) {
			field.dragging = ui.clicks() == 1;
			if ( ui.clicks() == 2 ) {
				edit.selectWord( at );
			}
			else if ( ui.clicks() > 2 ) {
				edit.selectAll();
			}
			else{
				edit.setCursor( at, ui.modifiers() & ModShift );
			}
		}
		else if ( field.dragging && mu.mouse_down == MU_MOUSE_LEFT ) {
			edit.setCursor( at, true );
		}
		else{
			field.dragging = false;
		}

		const unsigned revision = edit.revision();
		editMenu( ui, menu, edit, false, ui.pressed( id, MouseRight ) );
		if ( menuPressed ) {
			mu_set_focus( &mu, id );
		}

		// keyboard
		bool leave = false;
		for ( Event& event : ui.events() )
		{
			if ( event.consumed || leave ) {
				continue;
			}
			if ( event.type == Event::Text ) {
				edit.insert( event.text );
				event.consumed = true;
			}
			if ( event.type != Event::KeyDown ) {
				continue;
			}
			if ( ( event.key.mods & ModAlt ) && ( event.key.code == KeyReturn || event.key.code == KeyEnter || event.key.code == KeyEscape || event.key.code == KeyTab ) ) {
				continue; // may be a shortcut
			}
			event.consumed = true;
			const bool suggesting = ui.isPopupOpen( popup ) && !suggestions.empty();
			switch ( event.key.code )
			{
			case KeyReturn:
			case KeyEnter:
				if ( suggesting && field.suggestion >= 0 ) {
					edit.selectAll();
					edit.insert( *suggestions[field.suggestion] );
				}
				result |= Submitted;
				leave = true;
				break;
			case KeyEscape:
				edit.selectAll();
				edit.insert( field.original );
				leave = true;
				break;
			case KeyTab:
				if ( event.key.mods & ModShift ) {
					field.focusRequest = field.previous;
				}
				else{
					field.focusNext = true;
				}
				leave = true;
				break;
			case KeyUp:
			case KeyDown:
				if ( suggesting ) {
					const int count = int( suggestions.size() );
					field.suggestion = event.key.code == KeyDown ? ( field.suggestion + 1 ) % count : ( std::max( field.suggestion, 0 ) + count - 1 ) % count;
				}
				break;
			default:
				event.consumed = edit.key( event.key, ui.clipboard );
			}
		}
		if ( edit.revision() != revision && edit.text() != value ) {
			value = edit.text();
			result |= Changed;
			field.suggestion = -1;
			suggest();
			if ( !leave && !suggestions.empty() && !ui.isPopupOpen( popup ) ) {
				ui.openPopup( popup, rect );
			}
		}

		if ( ui.isPopupOpen( popup ) ) {
			if ( suggestions.empty() || leave ) {
				ui.closeSubPopups();
			}
			else if ( ui.beginPopup( popup, rect.w ) ) {
				field.hovered = -1;
				for ( int i = 0; i < int( suggestions.size() ); ++i )
				{
					row( ui, { -1 } );
					const Rect item = next( ui );
					ui.popupContentWidth( ui.font().width( *suggestions[i] ) + padding * 2 );
					if ( over( ui, item ) ) {
						field.hovered = i;
					}
					if ( i == field.hovered || i == field.suggestion ) {
						ui.drawRect( item, theme.selection );
					}
					ui.drawText( { item.x + padding, item.y, item.w - padding * 2, item.h }, *suggestions[i], theme.text );
				}
				ui.endPopup();
			}
		}
		if ( leave ) {
			field.id = 0;
			mu_set_focus( &mu, 0 );
			result |= Finished;
			ui.requestRedraw();
		}
	}

	// draw
	const bool editing = field.id == id;
	ui.drawRect( rect, editing ? theme.fieldFocus : options.enabled && mu.hover == id ? theme.fieldHover : options.enabled ? theme.field : theme.panel );
	ui.drawBox( rect, editing ? theme.accent : theme.border );
	if ( !editing ) {
		if ( value.empty() ) {
			ui.drawText( inner, options.placeholder, theme.textDisabled );
		}
		else{
			ui.drawText( inner, value, options.enabled ? theme.text : theme.textDisabled );
		}
		return result;
	}
	Font& font = ui.font();
	const std::string_view text = field.edit.text();
	const int cursor = font.width( text.substr( 0, field.edit.cursor() ) );
	field.scroll = std::clamp( field.scroll, cursor - inner.w + 1, cursor );
	field.scroll = std::clamp( field.scroll, 0, std::max( 0, font.width( text ) + 1 - inner.w ) );
	const int x = inner.x - field.scroll;
	const int y = rect.y + ( rect.h - font.height() ) / 2;
	mu_push_clip_rect( &mu, inner );
	if ( field.edit.hasSelection() ) {
		const int begin = font.width( text.substr( 0, field.edit.selectionBegin() ) ), end = font.width( text.substr( 0, field.edit.selectionEnd() ) );
		ui.drawRect( { x + begin, y, end - begin, font.height() }, theme.selection );
	}
	if ( !text.empty() ) {
		ui.drawTextAt( font, text, x, y, theme.text );
		if ( ui.onShown ) {
			ui.onShown( text, inner );
		}
	}
	ui.drawRect( { x + cursor, y, std::max( 1, ui.px( 1 ) ), font.height() }, theme.text );
	mu_pop_clip_rect( &mu );
	return result;
}

bool spinBox( Ui& ui, std::string_view name, double& value, const SpinOptions& options ){
	const Id id = ui.id( name );
	Rect rect = next( ui );
	const double before = value;
	const bool editing = ui.field.id == id;
	const auto format = [&]( double number ){
		char text[64];
		snprintf( text, sizeof( text ), "%.*f", options.decimals, number );
		return std::string( text );
	};
	const auto set = [&]( double number ){
		value = strtod( format( std::clamp( number, options.min, options.max ) ).c_str(), nullptr );
	};

	const int factor = ui.modifiers() & ModCtrl ? 10 : 1;
	double steps = ui.wheelSteps( id, rect, editing ) * factor;
	Rect arrows = cutRight( rect, ui.px( 16 ) );
	mu_push_id( &ui.mu(), &id, sizeof( id ) );
	for ( const char* icon : { ":up", ":down" } )
	{
		const Id arrow = ui.id( icon );
		const Rect part = icon[1] == 'u' ? cutTop( arrows, arrows.h / 2 ) : arrows;
		mu_update_control( &ui.mu(), arrow, part, 0 );
		drawButton( ui, arrow, part, false, true );
		ui.drawIcon( part, icon, ui.px( 12 ), ui.theme().text );
		if ( ui.pressed( arrow ) ) {
			ui.navigation.origin = id;
		}
		steps += ui.heldSteps( arrow, part ) * ( icon[1] == 'u' ? factor : -factor );
	}
	mu_pop_id( &ui.mu() );

	std::string text = editing ? ui.field.edit.text() : format( value );
	if ( editing ) {
		if ( ui.keyPressed( { KeyUp } ) ) {
			steps += 1;
		}
		if ( ui.keyPressed( { KeyDown } ) ) {
			steps -= 1;
		}
		if ( steps != 0 ) {
			set( strtod( text.c_str(), nullptr ) );
		}
	}
	if ( steps != 0 ) {
		set( value + steps * options.step );
		text = format( value );
	}
	if ( textFieldRaw( ui, id, rect, text, {} ) & Finished ) {
		char* end;
		const double number = strtod( text.c_str(), &end );
		if ( end != text.c_str() && std::isfinite( number ) ) {
			set( number );
		}
	}
	return value != before;
}

void hsvToRgb( const float ( &hsv )[3], float ( &colour )[3] ){
	for ( int i = 0; i < 3; ++i )
	{
		const float k = std::fmod( ( i == 0 ? 5 : i == 1 ? 3 : 1 ) + hsv[0] * 6, 6.f );
		colour[i] = hsv[2] - hsv[2] * hsv[1] * std::clamp( std::min( k, 4 - k ), 0.f, 1.f );
	}
}

void rgbToHsv( const float ( &colour )[3], float ( &hsv )[3] ){
	const float max = std::max( { colour[0], colour[1], colour[2] } ), min = std::min( { colour[0], colour[1], colour[2] } );
	const float range = max - min;
	float hue = 0;
	if ( range > 0 ) {
		hue = max == colour[0] ? ( colour[1] - colour[2] ) / range : max == colour[1] ? 2 + ( colour[2] - colour[0] ) / range : 4 + ( colour[0] - colour[1] ) / range;
		hue = hue < 0 ? hue / 6 + 1 : hue / 6;
	}
	hsv[0] = hue;
	hsv[1] = max > 0 ? range / max : 0;
	hsv[2] = max;
}

static Color toColour( const float ( &colour )[3] ){
	return rgb( int( colour[0] * 255 + .5f ), int( colour[1] * 255 + .5f ), int( colour[2] * 255 + .5f ) );
}

void setPickerHue( Ui& ui, std::string_view name, float hue ){
	mu_push_id( &ui.mu(), name.data(), int( name.size() ) );
	ui.picker = { ui.id( "!picker" ), hue };
	mu_pop_id( &ui.mu() );
}

bool colourPicker( Ui& ui, std::string_view name, float ( &colour )[3] ){
	mu_push_id( &ui.mu(), name.data(), int( name.size() ) );
	const Id owner = ui.id( "!picker" );
	float hsv[3];
	rgbToHsv( colour, hsv );
	if ( ui.picker.id == owner && ( hsv[1] == 0 || hsv[2] == 0 || std::abs( hsv[0] - ui.picker.hue ) == 1 ) ) {
		hsv[0] = ui.picker.hue; // grey has none
	}
	Rect area = next( ui );
	Rect preview = cutRight( area, ui.px( 40 ) );
	cutRight( area, ui.px( 6 ) );
	const Rect hueBar = cutRight( area, ui.px( 16 ) );
	cutRight( area, ui.px( 6 ) );
	bool changed = false;

	const Id areaId = ui.id( "!area" ), hueId = ui.id( "!hue" );
	mu_update_control( &ui.mu(), areaId, area, 0 );
	mu_update_control( &ui.mu(), hueId, hueBar, 0 );
	const bool down = ( ui.mu().mouse_down | ui.mu().mouse_pressed ) == MU_MOUSE_LEFT;
	if ( down && ui.mu().focus == areaId && area.w > 1 && area.h > 1 ) {
		hsv[1] = std::clamp( float( ui.mouseX() - area.x ) / ( area.w - 1 ), 0.f, 1.f );
		hsv[2] = 1 - std::clamp( float( ui.mouseY() - area.y ) / ( area.h - 1 ), 0.f, 1.f );
		changed = true;
	}
	if ( down && ui.mu().focus == hueId && hueBar.h > 1 ) {
		hsv[0] = std::clamp( float( ui.mouseY() - hueBar.y ) / ( hueBar.h - 1 ), 0.f, 1.f );
		changed = true;
	}
	if ( changed ) {
		hsvToRgb( hsv, colour );
		ui.picker = { owner, hsv[0] };
	}

	float pure[3];
	hsvToRgb( { hsv[0], 1, 1 }, pure );
	const Color white = rgb( 255, 255, 255 ), black = rgb( 0, 0, 0 );
	// bilinear interpolation is not exact with two triangles; two layers are
	ui.drawGradient( area, white, toColour( pure ), toColour( pure ), white );
	ui.drawGradient( area, rgb( 0, 0, 0, 0 ), rgb( 0, 0, 0, 0 ), black, black );
	for ( int i = 0; i < 6; ++i )
	{
		float from[3], to[3];
		hsvToRgb( { i / 6.f, 1, 1 }, from );
		hsvToRgb( { ( i + 1 ) / 6.f, 1, 1 }, to );
		const int y = hueBar.y + hueBar.h * i / 6;
		ui.drawGradient( { hueBar.x, y, hueBar.w, hueBar.y + hueBar.h * ( i + 1 ) / 6 - y }, toColour( from ), toColour( from ), toColour( to ), toColour( to ) );
	}
	const int r = ui.px( 4 );
	const Rect mark{ area.x + int( hsv[1] * ( area.w - 1 ) ) - r, area.y + int( ( 1 - hsv[2] ) * ( area.h - 1 ) ) - r, r * 2, r * 2 };
	mu_push_clip_rect( &ui.mu(), area );
	ui.drawBox( mark, black );
	ui.drawBox( inset( mark, 1 ), white );
	mu_pop_clip_rect( &ui.mu() );
	ui.drawRect( { hueBar.x, hueBar.y + int( hsv[0] * ( hueBar.h - 1 ) ), hueBar.w, ui.px( 2 ) }, white );
	ui.drawRect( preview, toColour( colour ) );
	for ( const Rect& rect : { area, hueBar, preview } )
		ui.drawBox( rect, ui.theme().border );
	mu_pop_id( &ui.mu() );
	return changed;
}

// menus

bool beginMenuBar( Ui& ui, Rect rect ){
	ui.drawRect( rect, ui.theme().title );
	ui.menuBar.active = true;
	ui.menuBar.rest = rect;
	return true;
}

void endMenuBar( Ui& ui ){
	ui.menuBar.active = false;
}

/// \brief A resting mouse doesn't undo what the keyboard does in menus.
static bool movedOver( Ui& ui, Rect rect ){
	return over( ui, rect ) && !ui.keyboardUsedLast();
}

/// \brief Row in a popup. \return rectangle for the text
static Rect popupRow( Ui& ui, Id id, std::string_view text, int extraWidth, bool enabled, bool highlighted, Rect& full ){
	row( ui, { -1 }, ui.px( 24 ) );
	full = next( ui );
	const int icon = ui.px( 24 ), padding = ui.px( 8 );
	ui.popupContentWidth( icon + ui.font().width( text ) + extraWidth + padding * 2 );
	mu_update_control( &ui.mu(), id, full, enabled ? 0 : MU_OPT_NOINTERACT );
	if ( highlighted || ( enabled && over( ui, full ) && !ui.itemsByKeyboard() ) ) {
		ui.drawRect( full, ui.theme().selection );
	}
	const Rect place{ full.x + icon, full.y, full.w - icon - padding, full.h };
	ui.drawText( place, text, enabled ? ui.theme().text : ui.theme().textDisabled );
	return place;
}

bool beginMenu( Ui& ui, std::string_view text, bool openNow ){
	const Id id = ui.id( text );
	if ( ui.menuBar.active && ui.popupDepth() == 0 ) {
		const Rect rect = cutLeft( ui.menuBar.rest, ui.font().width( text ) + ui.px( 16 ) );
		mu_update_control( &ui.mu(), id, rect, 0 );
		const bool open = ui.isPopupOpen( id );
		if ( open || ui.mu().hover == id ) {
			ui.drawRect( rect, ui.theme().selection );
		}
		ui.drawText( rect, text, ui.theme().text, MU_OPT_ALIGNCENTER );
		if ( ui.pressed( id ) ) {
			open ? ui.closePopups() : ui.openPopup( id, rect );
			ui.menuBar.opened = id;
		}
		else if ( !open && ( openNow || ( ui.isPopupOpen( ui.menuBar.opened ) && movedOver( ui, rect ) ) ) ) {
			ui.openPopup( id, rect );
			ui.menuBar.opened = id;
		}
	}
	else{
		const bool open = ui.isPopupOpen( id );
		Rect rect;
		const Rect place = popupRow( ui, id, text, ui.px( 24 ), true, open, rect );
		ui.drawIcon( { place.x + place.w - ui.px( 10 ), rect.y, ui.px( 14 ), rect.h }, ":right", ui.px( 14 ), ui.theme().text );
		if ( !open && ( movedOver( ui, rect ) || ui.pressed( id ) ) ) {
			ui.openPopup( id, rect, true );
		}
	}
	return ui.beginPopup( id );
}

void endMenu( Ui& ui ){
	ui.endPopup();
}

bool menuItem( Ui& ui, std::string_view text, const ItemOptions& options ){
	const Id id = ui.id( text );
	const std::string shortcut = options.shortcut.toString();
	const int shortcutWidth = shortcut.empty() ? 0 : ui.font().width( shortcut ) + ui.px( 24 );
	Rect rect;
	const Ui::ItemState state = ui.nextItem( [&ui]{
		const mu_Layout& items = layout( ui );
		return Rect{ items.body.x, items.body.y + items.next_row, items.body.w, ui.px( 24 ) };
	}(), options.enabled );
	const Rect place = popupRow( ui, id, text, shortcutWidth, options.enabled, state != Ui::ItemState::None, rect );
	ui.drawText( place, shortcut, ui.theme().textDisabled, MU_OPT_ALIGNRIGHT );
	const Rect icon{ rect.x, rect.y, ui.px( 24 ), rect.h };
	if ( options.checked != nullptr && *options.checked ) {
		ui.drawIcon( icon, ":check", ui.px( 14 ), ui.theme().accent );
	}
	else if ( options.icon != nullptr ) {
		ui.drawIcon( icon, options.icon, ui.px( 16 ) );
	}
	if ( movedOver( ui, rect ) ) {
		ui.closeSubPopups();
	}
	if ( state == Ui::ItemState::Activated || ( options.enabled && ui.pressed( id ) ) ) {
		ui.closePopups();
		return true;
	}
	return false;
}

void menuSeparator( Ui& ui ){
	row( ui, { -1 }, ui.px( 3 ) );
	const Rect rect = next( ui );
	ui.drawRect( { rect.x, rect.y + rect.h / 2, rect.w, 1 }, ui.theme().border );
}

// lists

ListEvent list( Ui& ui, std::string_view name, Rect rect, int count, int& selected, const std::function<void( const ListRow& )>& draw, int rowHeight, int contentWidth ){
	mu_Context& mu = ui.mu();
	if ( rowHeight == 0 ) {
		rowHeight = ui.px( 20 );
	}
	const auto wanted = ui.listScroll.find( ui.id( name ) );
	const int padding = std::exchange( mu.style->padding, 0 );
	beginRegion( ui, name, rect );
	mu.style->padding = padding;
	mu_Container& container = *mu_get_current_container( &mu );
	const Rect body = container.body;
	const Rect content = layout( ui ).body;
	if ( wanted != ui.listScroll.end() ) {
		if ( container.content_size.y > 0 || count == 0 ) {
			const int top = std::clamp( wanted->second, 0, std::max( 0, count - 1 ) ) * rowHeight;
			container.scroll.y = std::max( 0, std::clamp( container.scroll.y, std::min( top, top + rowHeight - body.h ), top ) );
			ui.listScroll.erase( wanted );
		}
		ui.requestRedraw();
	}
	mutableLayout( ui ).max = { content.x + contentWidth, content.y + count * rowHeight };

	const Id id = ui.id( "!rows" );
	ui.control( id, body, Ui::Control::List );
	ListEvent event;
	event.focused = mu.focus == id;
	const bool hovered = over( ui, body );
	const int below = hovered && ui.mouseY() >= content.y ? ( ui.mouseY() - content.y ) / rowHeight : -1;
	if ( mu.mouse_pressed != 0 && event.focused && below >= 0 && below < count ) {
		event.clicked = below;
		event.button = mu.mouse_pressed;
		event.clicks = ui.clicks();
		event.x = ui.mouseX() - content.x;
		event.changed = selected != below;
		selected = below;
	}
	if ( event.focused && count > 0 ) {
		int target = selected;
		const int page = std::max( 1, body.h / rowHeight - 1 );
		if ( ui.keyPressed( { KeyUp } ) ) {
			target = selected - 1;
		}
		if ( ui.keyPressed( { KeyDown } ) ) {
			target = selected + 1;
		}
		if ( ui.keyPressed( { KeyPageUp } ) ) {
			target = selected - page;
		}
		if ( ui.keyPressed( { KeyPageDown } ) ) {
			target = selected + page;
		}
		if ( ui.keyPressed( { KeyHome } ) ) {
			target = 0;
		}
		if ( ui.keyPressed( { KeyEnd } ) ) {
			target = count - 1;
		}
		if ( target != selected ) {
			selected = std::clamp( target, 0, count - 1 );
			event.changed = true;
			const int top = selected * rowHeight;
			container.scroll.y = std::clamp( container.scroll.y, std::min( top, top + rowHeight - body.h ), top );
			ui.requestRedraw();
		}
		if ( selected >= 0 && ui.keyPressed( { KeyReturn } ) ) {
			event.clicked = selected;
			event.clicks = 2;
		}
	}

	const int first = std::max( 0, ( body.y - content.y ) / rowHeight );
	const int last = std::min( count - 1, ( body.y + body.h - content.y ) / rowHeight );
	for ( int i = first; i <= last; ++i )
	{
		const ListRow item{ i, { content.x, content.y + i * rowHeight, std::max( body.w, contentWidth ), rowHeight }, i == selected, i == below };
		if ( item.selected ) {
			ui.drawRect( item.rect, ui.theme().selection );
		}
		else if ( item.hovered ) {
			ui.drawRect( item.rect, faded( ui.theme().selection ) );
		}
		draw( item );
	}
	ui.drawFocus( id, body );
	endRegion( ui );
	return event;
}

void listScrollTo( Ui& ui, std::string_view name, int index, int rowHeight ){
	if ( rowHeight == 0 ) {
		rowHeight = ui.px( 20 );
	}
	mu_Container& container = *mu_get_container( &ui.mu(), std::string( name ).c_str() );
	if ( container.content_size.y == 0 ) { // not built yet
		ui.listScroll[ui.id( name )] = index;
		ui.requestRedraw();
		return;
	}
	const int top = index * rowHeight;
	container.scroll.y = std::max( 0, std::clamp( container.scroll.y, std::min( top, top + rowHeight - container.body.h ), top ) );
	ui.requestRedraw();
}

ListEvent table( Ui& ui, std::string_view name, Rect rect, std::span<Column> columns, int count, int& selected, const std::function<std::string( int row, int column )>& cell, int* sorted ){
	Rect header = cutTop( rect, ui.rowHeight() );
	ui.drawRect( header, ui.theme().title );
	mu_push_id( &ui.mu(), name.data(), int( name.size() ) );
	const int padding = ui.px( 5 );
	int contentWidth = 0;
	for ( const Column& column : columns )
		contentWidth += ui.px( column.width );
	const ListEvent event = list( ui, "!list", rect, count, selected, [&]( const ListRow& row ){
		int x = row.rect.x;
		for ( int i = 0; i < int( columns.size() ); ++i )
		{
			const int width = ui.px( columns[i].width );
			ui.drawText( { x + padding, row.rect.y, width - padding * 2, row.rect.h }, cell( row.index, i ), ui.theme().text );
			x += width;
		}
	}, 0, contentWidth );
	// after the list, which limits the scroll position
	mu_push_clip_rect( &ui.mu(), header );
	int x = header.x - mu_get_container( &ui.mu(), "!list" )->scroll.x;
	for ( int i = 0; i < int( columns.size() ); ++i )
	{
		mu_push_id( &ui.mu(), &i, sizeof( i ) );
		Column& column = columns[i];
		// the separator is on top of the titles
		const Id separator = ui.id( "!width" );
		const int grip = ui.px( 4 );
		mu_update_control( &ui.mu(), separator, { x + ui.px( column.width ) - grip, header.y, grip * 2, header.h }, 0 );
		if ( ui.mu().focus == separator && ui.mu().mouse_down == MU_MOUSE_LEFT ) {
			column.width = std::max( 24, ( ui.mouseX() - x ) * 100 / std::max( 1, ui.px( 100 ) ) );
		}
		const int width = ui.px( column.width );
		const Rect title{ x, header.y, width, header.h };
		if ( sorted != nullptr ) {
			const Id id = ui.id( "!title" );
			mu_update_control( &ui.mu(), id, { title.x + grip, title.y, title.w - grip * 2, title.h }, 0 );
			if ( ui.pressed( id ) ) {
				*sorted = i;
			}
			if ( *sorted == i ) {
				ui.drawIcon( { title.x + title.w - ui.px( 18 ), title.y, ui.px( 14 ), title.h }, ":down", ui.px( 12 ), ui.theme().accent );
			}
		}
		ui.drawText( { x + padding, header.y, width - padding * 2, header.h }, column.title, ui.theme().text );
		ui.drawRect( { x + width - 1, header.y, 1, header.h }, ui.mu().hover == separator || ui.mu().focus == separator ? ui.theme().accent : ui.theme().border );
		x += width;
		mu_pop_id( &ui.mu() );
	}
	mu_pop_clip_rect( &ui.mu() );
	mu_pop_id( &ui.mu() );
	return event;
}

TreeEvent tree( Ui& ui, std::string_view name, Rect rect, int count, int& selected, const std::function<TreeRow( int )>& rowAt ){
	const int step = ui.px( 14 );
	TreeEvent event;
	static_cast<ListEvent&>( event ) = list( ui, name, rect, count, selected, [&]( const ListRow& row ){
		const TreeRow item = rowAt( row.index );
		Rect place = row.rect;
		cutLeft( place, item.depth * step + ui.px( 2 ) );
		const Rect arrow = cutLeft( place, ui.px( 16 ) );
		if ( item.hasChildren ) {
			ui.drawIcon( arrow, item.expanded ? ":down" : ":right", ui.px( 14 ), ui.theme().text );
		}
		if ( item.icon != nullptr ) {
			ui.drawIcon( cutLeft( place, ui.px( 20 ) ), item.icon, ui.px( 16 ) );
		}
		ui.drawText( place, item.text, ui.theme().text );
	} );
	if ( event.clicked >= 0 ) {
		const TreeRow item = rowAt( event.clicked );
		const int x = event.x - item.depth * step;
		if ( item.hasChildren && ( event.clicks == 2 || ( event.button == MouseLeft && x >= 0 && x < ui.px( 18 ) ) ) ) {
			event.toggled = event.clicked;
		}
	}
	if ( event.focused && selected >= 0 && selected < count ) {
		const TreeRow item = rowAt( selected );
		if ( item.hasChildren && ui.keyPressed( { item.expanded ? KeyLeft : KeyRight } ) ) {
			event.toggled = selected;
		}
		else if ( ( !item.hasChildren || !item.expanded ) && item.depth > 0 && ui.keyPressed( { KeyLeft } ) ) { // to the parent
			while ( selected > 0 && rowAt( --selected ).depth >= item.depth )
				;
			event.changed = true;
			listScrollTo( ui, name, selected );
		}
	}
	return event;
}

// images and views

bool imageTile( Ui& ui, std::string_view name, TextureId texture, bool selected ){
	const Id id = ui.id( name );
	Rect rect = next( ui );
	mu_update_control( &ui.mu(), id, rect, 0 );
	const Rect frame = rect;
	const Rect caption = cutBottom( rect, ui.font().height() + ui.px( 2 ) );
	if ( selected || ui.mu().hover == id ) {
		ui.drawRect( frame, selected ? ui.theme().selection : ui.theme().buttonHover );
	}
	ui.drawImage( inset( rect, ui.px( 3 ) ), texture );
	ui.drawText( inset( caption, 1 ), name, ui.theme().text, MU_OPT_ALIGNCENTER );
	if ( over( ui, frame ) ) {
		ui.tooltip( name );
	}
	return ui.pressed( id );
}

ViewInput viewport( Ui& ui, std::string_view name, Rect rect, TextureId texture ){
	const Id id = ui.id( name );
	const bool captured = ui.mu().focus == id;
	mu_update_control( &ui.mu(), id, rect, 0 );
	if ( captured && ui.mu().focus == 0 && ui.mu().mouse_down != 0 ) { // another button was pressed outside
		mu_set_focus( &ui.mu(), id );
	}
	ViewInput input;
	input.rect = rect;
	input.hovered = over( ui, rect ) && !ui.popupOpen();
	input.captured = ui.mu().focus == id;
	if ( texture != 0 ) {
		ui.drawImage( rect, texture );
	}
	else{
		ui.drawRect( rect, ui.theme().field );
	}
	for ( Event& event : ui.events() )
	{
		const bool mouse = event.type == Event::MouseMove || event.type == Event::MouseDown || event.type == Event::MouseUp || event.type == Event::Wheel;
		if ( event.type != Event::FocusLost && ( !mouse || event.consumed || !( captured || input.captured || ( input.hovered && !event.relative && event.type != Event::MouseUp ) ) ) ) {
			continue;
		}
		input.events.push_back( event );
		if ( mouse && !event.relative ) {
			input.events.back().x -= rect.x;
			input.events.back().y -= rect.y;
			event.consumed = true;
		}
	}
	return input;
}

bool textEditor( Ui& ui, std::string_view name, Rect rect, Editor& editor ){
	mu_Context& mu = ui.mu();
	TextEdit& edit = editor.edit;
	const Theme& theme = ui.theme();
	const Color textColour = editor.text.a != 0 ? editor.text : theme.text;
	const unsigned revision = edit.revision();
	mu_push_id( &mu, name.data(), int( name.size() ) );
	const Id id = ui.id( "!text" );
	const bool active = mu.focus == id || editor.searching;

	if ( active && ui.keyPressed( { 'F', ModCtrl } ) ) {
		editor.searching = true;
		ui.field.focusNext = true;
		if ( edit.hasSelection() ) {
			editor.search = edit.selected();
		}
	}
	if ( editor.searching ) {
		Rect bar = cutTop( rect, ui.rowHeight() + ui.px( 6 ) );
		ui.drawRect( bar, theme.title );
		bar = inset( bar, ui.px( 3 ) );
		bool closing = false;
		const auto place = [&]( int width ){
			mu_layout_set_next( &mu, cutRight( bar, ui.px( width ) ), 0 );
			cutRight( bar, ui.px( 3 ) );
		};
		place( 24 );
		closing = iconButton( ui, ":close", "Close" );
		place( 24 );
		const bool forward = iconButton( ui, ":down", "Next match" );
		place( 24 );
		const bool backward = iconButton( ui, ":up", "Previous match" );
		mu_layout_set_next( &mu, bar, 0 );
		const int result = textField( ui, "!search", editor.search, { .placeholder = "Find" } );
		if ( ( result & Submitted ) || forward || backward || ui.keyPressed( { KeyF1 + 2 } ) ) {
			edit.find( editor.search, backward );
			if ( result & Submitted ) {
				mu_set_focus( &mu, id );
			}
		}
		else if ( closing || ui.keyPressed( { KeyEscape } ) ) {
			editor.searching = false;
			mu_set_focus( &mu, id );
		}
	}

	float zoom = 1;
	if ( ( ui.modifiers() & ModCtrl ) && over( ui, rect ) ) {
		for ( Event& event : ui.events() )
			if ( event.type == Event::Wheel && !event.consumed ) {
				const float size = std::clamp( editor.fontSize + event.wheel, 6.f, 60.f );
				zoom *= size / editor.fontSize;
				editor.fontSize = size;
				event.consumed = true;
				mu.scroll_delta = {};
				ui.requestRedraw();
			}
	}
	Font& font = ui.monoFont( editor.fontSize );
	const int lineHeight = font.height() + ui.px( 2 );
	const int numbers = font.width( std::to_string( edit.lineCount() ) ) + ui.px( 12 );
	const int advance = std::max( 1, font.width( "MMMMMMMMMM" ) / 10 );
	if ( editor.measured != edit.revision() ) {
		editor.measured = edit.revision();
		editor.columns = 0;
		for ( int i = 0; i < edit.lineCount(); ++i )
		{
			const std::string_view line = edit.line( i );
			editor.columns = std::max( editor.columns, int( line.size() + 3 * std::count( line.begin(), line.end(), '\t' ) ) );
		}
	}

	const int padding = std::exchange( mu.style->padding, 0 );
	beginRegion( ui, "!lines", rect );
	mu.style->padding = padding;
	mu_Container& container = *mu_get_current_container( &mu );
	container.scroll.y = int( container.scroll.y * zoom ); // the same lines stay visible
	const Rect body = container.body;
	const Rect content = layout( ui ).body;
	mutableLayout( ui ).max = { content.x + numbers + ( editor.columns + 2 ) * advance, content.y + edit.lineCount() * lineHeight };
	const int textX = content.x + numbers;

	const Id menu = id ^ c_editMenu;
	const bool menuPressed = mu.focus == id && mu.mouse_pressed != 0 && ui.isPopupOpen( menu ) && ui.popupHovered();
	ui.control( id, body, Ui::Control::Editor );
	if ( menuPressed ) {
		mu_set_focus( &mu, id ); // a click into the menu does not leave the text
	}
	if ( mu.focus == id ) {
		editMenu( ui, menu, edit, editor.readOnly, ui.pressed( id, MouseRight ) );
		if ( menuPressed ) {
			mu_set_focus( &mu, id );
		}
		ui.claimKeyboard( Ui::Claim::Text );
		const int line = std::clamp( ( ui.mouseY() - content.y ) / lineHeight, 0, edit.lineCount() - 1 );
		const size_t at = edit.lineStart( line ) + font.indexAt( edit.line( line ), ui.mouseX() - textX );
		if ( menuPressed ) {
			editor.dragging = false;
		}
		else if ( ui.pressed( id ) ) {
			editor.dragging = ui.clicks() == 1;
			if ( ui.clicks() == 2 ) {
				edit.selectWord( at );
			}
			else if ( ui.clicks() > 2 ) {
				edit.select( edit.lineStart( line ), edit.lineStart( line ) + edit.line( line ).size() );
			}
			else{
				edit.setCursor( at, ui.modifiers() & ModShift );
			}
		}
		else if ( editor.dragging && mu.mouse_down == MU_MOUSE_LEFT ) {
			if ( edit.cursor() != at ) {
				edit.setCursor( at, true );
			}
		}
		else{
			editor.dragging = false;
		}
		for ( Event& event : ui.events() )
			if ( !event.consumed && event.type == Event::Text ) {
				edit.insert( event.text );
				event.consumed = true;
			}
			else if ( !event.consumed && event.type == Event::KeyDown ) {
				event.consumed = edit.key( event.key, ui.clipboard, std::max( 1, body.h / lineHeight - 1 ) );
			}
	}
	const int cursorLine = edit.lineAt( edit.cursor() );
	const int cursorX = font.width( edit.line( cursorLine ).substr( 0, edit.cursor() - edit.lineStart( cursorLine ) ) );
	if ( editor.shownCursor != edit.cursor() ) {
		editor.shownCursor = edit.cursor();
		const int top = cursorLine * lineHeight;
		container.scroll.y = std::max( 0, std::clamp( container.scroll.y, std::min( top, top + lineHeight - body.h ), top ) );
		container.scroll.x = std::max( 0, std::clamp( container.scroll.x, std::min( cursorX, cursorX + numbers + advance * 2 - body.w ), cursorX ) );
		ui.requestRedraw();
	}

	editor.cursor = { textX + cursorX, content.y + cursorLine * lineHeight, std::max( 1, ui.px( 1 ) ), lineHeight };
	ui.drawRect( body, editor.background.a != 0 ? editor.background : theme.field );
	std::vector<Editor::Span> spans;
	const int first = std::max( 0, ( body.y - content.y ) / lineHeight );
	const int last = std::min( edit.lineCount() - 1, ( body.y + body.h - content.y ) / lineHeight );
	mu_push_clip_rect( &mu, { body.x + numbers, body.y, body.w - numbers, body.h } );
	for ( int i = first; i <= last; ++i )
	{
		const int y = content.y + i * lineHeight;
		const std::string_view line = edit.line( i );
		const size_t start = edit.lineStart( i );
		spans.clear();
		if ( editor.highlight ) {
			editor.highlight( i, spans );
			std::erase_if( spans, [&]( const Editor::Span& span ){ return span.begin >= std::min( span.end, line.size() ); } );
		}
		// calls draw( begin, end, span ) for each part of the line; span is null outside of the spans
		const auto forEachPart = [&]( const auto& draw ){
			for ( size_t begin = 0; begin < line.size(); )
			{
				const Editor::Span* found = nullptr;
				size_t end = line.size();
				for ( const Editor::Span& span : spans )
				{
					if ( span.begin <= begin && begin < span.end ) {
						found = &span;
					}
					for ( const size_t edge : { span.begin, span.end } )
						if ( edge > begin ) {
							end = std::min( end, edge );
						}
				}
				draw( begin, end, found );
				begin = end;
			}
		};
		forEachPart( [&]( size_t begin, size_t end, const Editor::Span* span ){
			if ( span != nullptr && span->background.a != 0 ) {
				const int x = font.width( line.substr( 0, begin ) );
				ui.drawRect( { textX + x, y, font.width( line.substr( 0, end ) ) - x, lineHeight }, span->background );
			}
		} );
		if ( edit.hasSelection() && edit.selectionBegin() <= start + line.size() && edit.selectionEnd() > start ) {
			const size_t begin = std::max( edit.selectionBegin(), start ) - start;
			const size_t end = std::min( edit.selectionEnd() - start, line.size() );
			const int x = font.width( line.substr( 0, begin ) );
			const int newline = edit.selectionEnd() > start + line.size() ? advance / 2 : 0;
			ui.drawRect( { textX + x, y, font.width( line.substr( 0, end ) ) - x + newline, lineHeight }, theme.selection );
		}
		forEachPart( [&]( size_t begin, size_t end, const Editor::Span* span ){
			ui.drawTextAt( font, line.substr( begin, end - begin ), textX + font.width( line.substr( 0, begin ) ), y + ui.px( 1 ), span != nullptr ? span->text : textColour );
		} );
		if ( i == cursorLine && mu.focus == id ) {
			ui.drawRect( editor.cursor, textColour );
		}
	}
	mu_pop_clip_rect( &mu );
	ui.drawRect( { body.x, body.y, numbers - ui.px( 4 ), body.h }, theme.panel );
	for ( int i = first; i <= last; ++i )
	{
		const std::string number = std::to_string( i + 1 );
		ui.drawTextAt( font, number, body.x + numbers - ui.px( 8 ) - font.width( number ), content.y + i * lineHeight + ui.px( 1 ), i == cursorLine ? theme.text : theme.textDisabled );
	}
	endRegion( ui );
	mu_pop_id( &mu );
	return edit.revision() != revision;
}

// dialogs and more

void beginDialog( Ui& ui, std::string_view title, int width, int height, bool resizable ){
	const std::string name( title );
	if ( ui.onShown ) {
		ui.onShown( title, {} ); // drawn by microui
	}
	mu_Container& container = *mu_get_container( &ui.mu(), name.c_str() );
	int w = std::min( ui.px( width ), ui.width() ), h = std::min( ui.px( height ), ui.height() );
	if ( resizable ) {
		mu_Vec2& wanted = ui.dialogSizes[ui.id( name )];
		const mu_Vec2 change{ ui.px( width ) - wanted.x, ui.px( height ) - wanted.y };
		if ( container.rect.w != 0 && wanted.x != 0 ) {
			w = std::clamp( container.rect.w + change.x, std::min( ui.px( 240 ), ui.width() ), ui.width() );
			h = std::clamp( container.rect.h + change.y, std::min( ui.px( 160 ), ui.height() ), ui.height() );
		}
		wanted = { ui.px( width ), ui.px( height ) };
	}
	if ( container.rect.w == 0 ) {
		container.rect = { ( ui.width() - w ) / 2, ( ui.height() - h ) / 2, w, h };
	}
	container.rect = { std::clamp( container.rect.x, 0, ui.width() - w ), std::clamp( container.rect.y, 0, ui.height() - h ), w, h };
	container.open = 1;
	const Rect rect = container.rect;
	mu_begin_window_ex( &ui.mu(), name.c_str(), rect, MU_OPT_NOCLOSE | ( resizable ? 0 : MU_OPT_NORESIZE ) );
	ui.pages.push_back( &container );
	ui.beginNavigation();
	const Rect clip = mu_get_clip_rect( &ui.mu() );
	mu_pop_clip_rect( &ui.mu() );
	ui.drawBox( rect, ui.theme().accent );
	if ( resizable ) { // where microui has the handle
		const int size = ui.px( 2 );
		for ( const auto [ x, y ] : { std::pair( 1, 1 ), { 1, 3 }, { 3, 1 } } )
			ui.drawRect( { rect.x + rect.w - ( x + 1 ) * size, rect.y + rect.h - ( y + 1 ) * size, size, size }, ui.theme().textDisabled );
	}
	mu_push_clip_rect( &ui.mu(), clip );
}

void endDialog( Ui& ui ){
	ui.endNavigation();
	ui.pages.pop_back();
	mu_end_window( &ui.mu() );
}

int messageBox( Ui& ui, std::string_view title, std::string_view text, std::span<const char* const> buttons ){
	int result = -1;
	const std::string content( text );
	bool opened = true;
	ui.runModal( [&]{
		bool open = true;
		beginDialog( ui, title, 420, 170 );
		Rect area = inset( mu_get_current_container( &ui.mu() )->body, ui.px( 8 ) );
		Rect bar = cutBottom( area, ui.px( 26 ) );
		beginRegion( ui, "!message", area );
		paragraph( ui, content );
		endRegion( ui );
		for ( int i = int( buttons.size() ) - 1; i >= 0; --i )
		{
			mu_layout_set_next( &ui.mu(), cutRight( bar, std::max( ui.px( 80 ), ui.font().width( buttons[i] ) + ui.px( 20 ) ) ), 0 );
			cutRight( bar, ui.px( 6 ) );
			if ( i == 0 && std::exchange( opened, false ) ) {
				ui.field.focusRequest = ui.id( buttons[i] );
				ui.requestRedraw();
			}
			if ( button( ui, buttons[i] ) ) {
				result = i;
				open = false;
			}
		}
		if ( !buttons.empty() && ( ui.keyPressed( { KeyReturn } ) || ui.keyPressed( { KeyEnter } ) ) ) {
			result = 0;
			open = false;
		}
		if ( ui.keyPressed( { KeyEscape } ) ) {
			open = false;
		}
		endDialog( ui );
		return open;
	} );
	return result;
}

bool dragSource( Ui& ui, Rect rect, std::string_view type, std::string_view payload, std::string_view label ){
	Ui::Drag& drag = ui.drag;
	const Id id = ui.id( payload );
	if ( ui.mu().mouse_pressed == MU_MOUSE_LEFT && over( ui, rect ) ) {
		drag = { id, std::string( type ), std::string( payload ), std::string( label ), ui.mouseX(), ui.mouseY(), false };
	}
	if ( drag.id == id && std::abs( ui.mouseX() - drag.x ) + std::abs( ui.mouseY() - drag.y ) > ui.px( 6 ) ) {
		drag.active = true;
	}
	return drag.id == id && drag.active;
}

bool dropTarget( Ui& ui, Rect rect, std::string_view type, std::string& payload ){
	Ui::Drag& drag = ui.drag;
	if ( !drag.active || drag.type != type || !over( ui, rect ) ) {
		return false;
	}
	ui.drawBox( rect, ui.theme().accent );
	if ( ui.mu().mouse_down == 0 ) {
		payload = drag.payload;
		drag = {};
		return true;
	}
	return false;
}
}
