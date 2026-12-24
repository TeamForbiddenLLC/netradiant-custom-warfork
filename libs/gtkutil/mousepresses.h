#pragma once

#include "event.h"
#include "timer.h"

#include <utility>

/// \brief manages mouse button presses in a way:
/// 1st pressed button determines the release result
/// release has result, when last button is released
/// press has result only for 1st button press
class MousePresses
{
public:
	enum Result
	{
		None,
		Left,
		Right,
		Middle,
		Left2x,
		Right2x,
		Middle2x,
	};
private:
	static Result result_to_2x( Result button ){
		return button == None ? None : Result( button + ( Left2x - Left ) );
	}
	static Result result_for_button( MouseButton button ){
		return button == MouseButton::Left ? Left : button == MouseButton::Right ? Right : button == MouseButton::Middle ? Middle : None;
	}
	DoubleClickTimer m_doubleClick;
	Result m_button{};
	Result m_buttonPrev{};
public:
	Result press( const MouseEvent& event ){
		const Result newbutton = result_for_button( event.button() );
		if ( newbutton != None && event.pressedOnly( event.button() ) ) { // brand new press definitely; process even if release event was lost, for responsiveness
			m_button = newbutton;
			m_doubleClick.click();
			return ( m_doubleClick.fired() && m_button == m_buttonPrev )? result_to_2x( m_button ) : m_button;
		}
		return None;
	}
	Result release( const MouseEvent& event ){
		if ( m_button != None && event.buttons() == 0 ) { // last button is released
			const auto result = ( m_doubleClick.fired() && m_button == m_buttonPrev )? result_to_2x( m_button ) : m_button;
			m_buttonPrev = std::exchange( m_button, None );
			return result;
		}
		return None;
	}
};
