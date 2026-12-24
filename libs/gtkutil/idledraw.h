#pragma once

#include "shell/shell.h"

#include "generic/callback.h"

/// \brief Runs a callback once, when the program is idle the next time.
class IdleDraw
{
	Callback<void()> m_draw;
	shell::CallbackTimer m_timer;
public:
	IdleDraw( const Callback<void()>& draw ) : m_draw( draw ), m_timer( [this]{ m_draw(); } ){
	}
	void queueDraw(){
		if ( !m_timer.active() ) {
			m_timer.start();
		}
	}
	typedef MemberCaller<IdleDraw, void(), &IdleDraw::queueDraw> QueueDrawCaller;

	void flush(){
		if ( m_timer.active() ) {
			m_timer.stop();
			m_draw();
		}
	}
};
