#pragma once

/// \file
/// \brief Parts of the main window: pages of the side panel, console and so on.

#include "ui/ui.h"

class Panel
{
public:
	virtual ~Panel() = default;
	/// \brief Builds the content in \p rect. Only called while the panel is visible. See libs/ui/README.md for what is allowed.
	virtual void build( ui::Ui& ui, const ui::Rect& rect ) = 0;
};

/// \brief Movable window inside of the main window.
class FloatingWindow
{
	const char* m_name;
	ui::Rect m_default; // in units of the interface
	bool m_raise{};
public:
	FloatingWindow( const char* name, const ui::Rect& rect ) : m_name( name ), m_default( rect ){
	}
	/// \brief Puts the window in front of the others.
	void raise(){
		m_raise = true;
	}
	/// \return false if the close button was pressed. \p content gets the free area.
	bool build( ui::Ui& ui, const char* title, const std::function<void( const ui::Rect& )>& content );
};
