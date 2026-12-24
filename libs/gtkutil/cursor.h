#pragma once

#include "event.h"
#include "shell/shell.h"

#include "generic/callback.h"

#include <functional>

/// \brief Handles only the last of several mouse moves per frame.
class DeferredMotion
{
	MouseEvent m_event;
	shell::CallbackTimer m_timer;
public:
	template<class Functor>
	DeferredMotion( Functor func ) : m_timer( [this, func]{ func( m_event ); } ){
	}
	void motion( const MouseEvent& event ){
		m_event = event;
		if ( !m_timer.active() ) {
			m_timer.start();
		}
	}
	/// \brief Handles a pending move now. Call it before a button event.
	void flush(){
		if ( m_timer.active() ) {
			m_timer.flush();
		}
	}
};

class DeferredMotion2
{
	MouseEvent m_event;
	const std::function<void( const MouseEvent& )> m_func;
public:
	template<class Functor>
	DeferredMotion2( Functor func ) : m_func( func ){
	}
	void motion( const MouseEvent& event ){
		m_event = event;
	}
	void invoke(){
		m_func( m_event );
	}
	typedef MemberCaller<DeferredMotion2, void(), &DeferredMotion2::invoke> InvokeCaller;
};

class DeferredMotionDelta2
{
	MouseEvent m_event;
	std::function<void( int, int, const MouseEvent& )> m_func;
	int m_delta_x = 0;
	int m_delta_y = 0;
public:
	template<class Functor>
	DeferredMotionDelta2( Functor func ) : m_func( func ){
	}
	void motion_delta( int x, int y, const MouseEvent& event ){
		m_delta_x += x;
		m_delta_y += y;
		m_event = event;
	}
	void invoke(){
		m_func( std::exchange( m_delta_x, 0 ), std::exchange( m_delta_y, 0 ), m_event );
	}
	typedef MemberCaller<DeferredMotionDelta2, void(), &DeferredMotionDelta2::invoke> InvokeCaller;
};

/// \brief Hides the mouse, and passes its motion on without limits.
/// While frozen, all mouse events go to the view that called freeze_pointer(); moves only arrive here.
class FreezePointer
{
	const void* m_view{};
	std::function<void( int, int, const MouseEvent& )> m_motion;
	std::function<void()> m_focusOut;
	static inline FreezePointer* s_active{};
public:
	FreezePointer() = default;
	FreezePointer( const FreezePointer& ) = delete;
	FreezePointer& operator=( const FreezePointer& ) = delete;
	~FreezePointer(){
		if ( s_active == this ) {
			unfreeze_pointer( false );
		}
	}

	/// \param view the ViewWidget
	/// \param focusOut called when the window loses the focus; it should unfreeze
	void freeze_pointer( const void* view, decltype( m_motion ) motion, decltype( m_focusOut ) focusOut );
	/// \param centerize puts the cursor to the center of the view, instead of where it was frozen
	void unfreeze_pointer( bool centerize );

	static FreezePointer* active(){
		return s_active;
	}
	const void* view() const {
		return m_view;
	}
	void motion( int x, int y, const MouseEvent& event ){
		const auto function = m_motion; // may unfreeze
		function( x, y, event );
	}
	void focusOut(){
		const auto function = m_focusOut;
		function();
	}
};
