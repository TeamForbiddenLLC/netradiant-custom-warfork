#pragma once

/// \file
/// \brief Mouse events of views.

#include <cstdint>

enum class MouseButton : uint8_t
{
	None = 0,
	Left = 1,
	Right = 2,
	Middle = 4,
};

class Modifiers
{
	uint8_t m_bits{};
public:
	enum Modifier : uint8_t { None = 0, Shift = 1, Control = 2, Alt = 4 }; // Control is Command on macOS

	Modifiers() = default;
	Modifiers( Modifier modifier ) : m_bits( modifier ){
	}
	explicit Modifiers( uint8_t bits ) : m_bits( bits ){
	}
	bool testFlag( Modifier modifier ) const {
		return modifier == None ? m_bits == 0 : ( m_bits & modifier ) != 0;
	}
	Modifiers operator|( Modifiers other ) const {
		return Modifiers( uint8_t( m_bits | other.m_bits ) );
	}
	uint8_t bits() const {
		return m_bits;
	}
	bool operator==( const Modifiers& ) const = default;
};

/// \brief Positions are pixels of the display from the top left of the view, so they match the size of the view and need no scaling.
class MouseEvent
{
	int m_x{}, m_y{};
	MouseButton m_button{};
	uint8_t m_buttons{};
	Modifiers m_modifiers;
public:
	MouseEvent() = default;
	MouseEvent( int x, int y, MouseButton button, uint8_t buttons, Modifiers modifiers )
		: m_x( x ), m_y( y ), m_button( button ), m_buttons( buttons ), m_modifiers( modifiers ){
	}
	int x() const {
		return m_x;
	}
	int y() const {
		return m_y;
	}
	/// \brief The button that was pressed or released; None for motion.
	MouseButton button() const {
		return m_button;
	}
	/// \brief All buttons that are down after the event.
	uint8_t buttons() const {
		return m_buttons;
	}
	bool pressed( MouseButton button ) const {
		return ( m_buttons & uint8_t( button ) ) != 0;
	}
	/// \brief \p button is the only one that is down.
	bool pressedOnly( MouseButton button ) const {
		return m_buttons == uint8_t( button );
	}
	Modifiers modifiers() const {
		return m_modifiers;
	}
};

class WheelEvent : public MouseEvent
{
	float m_delta{};
public:
	WheelEvent() = default;
	WheelEvent( int x, int y, uint8_t buttons, Modifiers modifiers, float delta )
		: MouseEvent( x, y, MouseButton::None, buttons, modifiers ), m_delta( delta ){
	}
	/// \brief Notches; positive is up. Trackpads give fractions.
	float delta() const {
		return m_delta;
	}
};
