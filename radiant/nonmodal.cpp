#include "nonmodal.h"

#include "shell/shell.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

/// \brief Handles the keys that a field of a tool window treats in its own way. Call it before the field is built.
/// \return true if Escape was pressed
static bool field_keys( ui::Ui& ui ){
	bool escape = false;
	for ( ui::Event& event : ui.events() )
	{
		if ( event.type != ui::Event::KeyDown || event.consumed ) {
			continue;
		}
		const uint8_t mods = event.key.mods & ~ui::ModKeypad;
		if ( event.key.code == ui::KeyEscape ) {
			escape = true;
		}
		else if ( ( event.key.code == 'Z' && ( mods == ui::ModCtrl || mods == ( ui::ModCtrl | ui::ModShift ) ) ) || ( event.key.code == 'Y' && mods == ui::ModCtrl ) ) {
			event.consumed = true;
			if ( ui.onKey ) {
				ui.onKey( event.key, true );
			}
		}
	}
	return escape;
}

void NonModalEntry::build( ui::Ui& ui, const char* name, const ui::Rect& rect, const ui::FieldOptions& options ){
	const ui::Id id = ui.id( name );
	const bool escape = ui.field.id == id && field_keys( ui );
	const int result = ui::textFieldRaw( ui, id, rect, m_text, options );
	if ( result & ui::Changed ) {
		m_edited = true;
	}
	if ( result & ui::Finished ) {
		const bool edited = std::exchange( m_edited, false );
		if ( escape ) {
			ui.post( m_cancel );
		}
		else if ( result & ui::Submitted ) {
			ui.post( m_apply );
		}
		else if ( edited ) { // left by a click: before it changes the selection
			ui.postFirst( m_apply );
		}
	}
}


/// \brief The nearest number with \p decimals digits. Ties are rounded away from zero, unlike by printf.
static std::string number_text( double number, int decimals ){
	char text[1500];
	const int length = snprintf( text, sizeof( text ), "%.1100f", number ); // exact
	const char* rest = text + length - 1100 + decimals;
	if ( rest[0] == '5' && strspn( rest + 1, "0" ) == strlen( rest + 1 ) ) {
		number = std::nextafter( number, number < 0 ? -HUGE_VAL : HUGE_VAL );
	}
	snprintf( text, sizeof( text ), "%.*f", decimals, number );
	return text;
}

std::string SpinValue::text() const {
	return number_text( m_value == 0 ? 0 : m_value, m_decimals ); // without the sign of -0
}

void SpinValue::set( double value ){
	if ( value == 0 ) {
		value = 0; // not -0, although it can result from rounding
	}
	else if ( std::isfinite( value ) ) {
		value = strtod( number_text( value, m_decimals ).c_str(), nullptr );
	}
	m_value = value < m_min ? ( m_wrap ? m_max : m_min )
	        : !( value <= m_max ) ? ( m_wrap ? m_min : m_max ) // nan too: degenerate textures have it
	        : value;
}

void SpinValue::stepBy( int steps, double factor ){
	const double distance = m_step * factor * steps; // apart, else it may be fused with the sum, which rounds differently
	double value = m_value + distance;
	if ( value > m_max ) {
		value = m_wrap && m_value == m_max ? m_min : m_max;
	}
	else if ( value < m_min ) {
		value = m_wrap && ( m_value == m_min || m_value == m_max ) ? m_max : m_min;
	}
	m_value = value;
}


/// \brief Repeats steps while an arrow is held.
struct NonModalSpinner::Repeat
{
	shell::CallbackTimer timer;
	explicit Repeat( std::function<void()> callback ) : timer( std::move( callback ) ){
	}
};

NonModalSpinner::NonModalSpinner( double min, double max, double value, int decimals, double step, bool wrap, std::function<void()> apply, std::function<void()> cancel )
	: m_value( min, max, value, decimals, step, wrap ), m_text( m_value.text() ), m_apply( std::move( apply ) ), m_cancel( std::move( cancel ) ){
}

void NonModalSpinner::show(){
	m_text = m_value.text();
	m_edited = false;
	m_select = true;
}

void NonModalSpinner::setValue( double value ){
	m_value.set( value );
	show();
}

void NonModalSpinner::stepBy( int steps, double factor ){
	m_value.stepBy( steps, factor );
	show();
	if ( m_apply ) {
		m_apply();
	}
	shell::globalShell().ui().requestRedraw();
}

void NonModalSpinner::build( ui::Ui& ui, const char* name, const ui::Rect& rect, const ui::Rect* label ){
	mu_Context& mu = ui.mu();
	const ui::Id id = ui.id( name );
	const bool editing = ui.field.id == id;
	bool stepped = false;
	const auto step = [&]( int steps, uint8_t modifiers, bool fine = false ){
		const bool ctrl = modifiers & ui::ModCtrl;
		const double factor = fine && ( modifiers & ui::ModShift ) ? ctrl ? .01 : .1 : 1;
		if ( factor == 1 && ctrl ) {
			steps *= 10;
		}
		stepped = true;
		ui.post( [this, steps, factor]{ stepBy( steps, factor ); } );
	};

	if ( label != nullptr ) {
		const ui::Id drag = ui.id( std::string( name ) + "!drag" );
		mu_update_control( &mu, drag, *label, 0 );
		if ( ui.pressed( drag ) ) {
			m_dragging = true;
			m_dragged = 0;
			ui.field.focusRequest = id; // the next pass gives it the keyboard
			ui.requestRedraw();
		}
		else if ( m_dragging && mu.mouse_down == ui::MouseLeft ) {
			m_dragged += mu.mouse_delta.x;
			if ( const int steps = m_dragged / ui.px( 20 ) ) {
				m_dragged %= ui.px( 20 );
				step( steps, ui.modifiers(), true );
			}
		}
		else{
			m_dragging = false;
		}
		if ( m_dragging || mu.hover == drag ) {
			shell::globalShell().setCursor( shell::Shell::Cursor::SizeH );
		}
	}

	ui::Rect field = rect;
	ui::Rect arrows = ui::cutRight( field, ui.px( 16 ) );
	bool held = false;
	for ( const char* icon : { ":up", ":down" } )
	{
		const int direction = icon[1] == 'u' ? 1 : -1;
		const ui::Rect part = direction > 0 ? ui::cutTop( arrows, arrows.h / 2 ) : arrows;
		const ui::Id arrow = ui.id( std::string( name ) + icon );
		mu_update_control( &mu, arrow, part, 0 );
		ui.drawRect( part, mu.hover == arrow ? ui.theme().buttonHover : ui.theme().button );
		ui.drawBox( part, ui.theme().border );
		ui.drawIcon( part, icon, ui.px( 12 ), ui.theme().text );
		if ( ui.pressed( arrow ) ) {
			step( direction, ui.modifiers() );
			m_repeatSteps = ui.modifiers() & ui::ModCtrl ? direction * 10 : direction;
			if ( !m_repeat ) {
				m_repeat = std::make_shared<Repeat>( [this]{
					if ( shell::globalShell().mouseDown() ) {
						stepBy( m_repeatSteps, 1 );
						m_repeat->timer.start( 75 );
					}
				} );
			}
			ui.post( [this]{ m_repeat->timer.start( 500 ); } );
			held = true;
		}
		held |= mu.focus == arrow && mu.mouse_down == ui::MouseLeft;
	}
	if ( !held && m_repeat ) {
		m_repeat->timer.stop();
	}

	const bool escape = editing && field_keys( ui );
	for ( ui::Event& event : ui.events() )
	{
		if ( event.consumed ) {
			continue;
		}
		if ( event.type == ui::Event::KeyDown && editing ) {
			const uint16_t code = event.key.code;
			const int direction = code == ui::KeyUp || code == ui::KeyPageUp ? 1 : code == ui::KeyDown || code == ui::KeyPageDown ? -1 : 0;
			if ( direction != 0 ) {
				event.consumed = true;
				const bool page = code == ui::KeyPageUp || code == ui::KeyPageDown;
				step( page ? direction * 10 : direction, page ? 0 : event.key.mods );
			}
		}
		// a page that scrolls doesn't change numbers that happen to be below the mouse
		else if ( event.type == ui::Event::Wheel && mu_mouse_over( &mu, rect )
		          && ( editing || mu_get_current_container( &mu )->content_size.y <= mu_get_current_container( &mu )->body.h ) ) {
			event.consumed = true;
			mu.scroll_delta = {};
			m_wheel += event.wheel;
			if ( const int steps = int( m_wheel ) ) {
				m_wheel -= steps;
				step( steps, event.key.mods, true );
			}
		}
	}

	if ( std::exchange( m_select, false ) && editing && !stepped ) {
		ui.field.edit.reset( m_text );
		ui.field.edit.selectAll();
	}
	const int result = ui::textFieldRaw( ui, id, field, m_text, {} );
	if ( result & ui::Changed ) {
		m_edited = true;
		char* end;
		const double number = strtod( m_text.c_str(), &end );
		if ( end != m_text.c_str() && *end == '\0' && number >= m_value.min() && number <= m_value.max() ) {
			m_value.set( number );
		}
	}
	if ( result & ui::Finished ) {
		const bool edited = std::exchange( m_edited, false );
		if ( escape ) {
			show();
			if ( m_cancel ) {
				ui.post( m_cancel );
			}
			return;
		}
		if ( edited ) { // numbers out of the range are valid now
			char* end;
			const double number = strtod( m_text.c_str(), &end );
			if ( end != m_text.c_str() && std::isfinite( number ) ) {
				m_value.set( number );
			}
			m_text = m_value.text();
		}
		if ( stepped || !m_apply ) {
			return;
		}
		if ( result & ui::Submitted ) {
			ui.post( m_apply );
		}
		else if ( edited ) { // left by a click: before it changes the selection
			ui.postFirst( m_apply );
		}
	}
}
