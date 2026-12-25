#pragma once

/// \file
/// \brief Parts of the main window: pages of the side panel, console and so on.

#include "ui/ui.h"
#include "shell/shell.h"

#include <string>

class Panel
{
public:
	virtual ~Panel() = default;
	/// \brief Builds the content in \p rect. Only called while the panel is visible. See libs/ui/README.md for what is allowed.
	virtual void build( ui::Ui& ui, const ui::Rect& rect ) = 0;
};

struct FloatingWindowOptions
{
	bool title = true; ///< for moving and closing the window. Without it only setRect() moves it
	bool resizable = true; ///< by the user
	bool saved = true; ///< the place, in the preferences
};

/// \brief Movable window of the system. Without a screen, in tests, it is inside of the main window. The place is saved in the preferences.
class FloatingWindow
{
	const FloatingWindowOptions m_options;
	const std::string m_name;
	ui::Rect m_rect; // in units of the interface, relative to the main window
	shell::Shell::WindowPlace m_place; // of the system window; not known yet if the width is 0
	bool m_raise{};
	static FloatingWindow* s_active;
	shell::Shell::WindowPlace systemPlace() const;
public:
	/// \param name unique, also in the preferences
	/// \param rect default place in units of the interface
	FloatingWindow( const char* name, const ui::Rect& rect, const FloatingWindowOptions& options = {} );
	~FloatingWindow();
	FloatingWindow( const FloatingWindow& ) = delete;
	FloatingWindow& operator=( const FloatingWindow& ) = delete;
	const ui::Rect& rect() const {
		return m_rect;
	}
	/// \brief Moves the window relative to the main one. If only the size changes, it stays where the user has put it.
	void setRect( const ui::Rect& rect );
	/// \brief Where a window without a title is now. It doesn't follow the main one.
	ui::Rect currentRect() const {
		return m_place.width > 0 && shell::globalShell().hasWindows() ? shell::globalShell().rectInMain( m_place ) : m_rect;
	}
	/// \brief Puts the window in front of the others and activates it.
	void raise(){
		m_raise = true;
		s_active = this;
	}
	/// \brief The window was clicked or raised last. It gets keys like Escape.
	bool active() const {
		return s_active == this;
	}
	void deactivate(){
		if ( active() ) {
			s_active = nullptr;
		}
	}
	/// \return false if the close button was pressed. \p content gets the free area.
	bool build( ui::Ui& ui, const char* title, const std::function<void( const ui::Rect& )>& content );

	static void registerPreferences();
	/// \brief A window of the system has got the keyboard; an empty name is the main one.
	static void focusChanged( const std::string& name );
};

/// \brief Window of a tool, which stays open while the user works in the views. The main window builds all that are shown.
/// Derive from it and make a static object. See RotateDialog in select.cpp for a small example.
class ToolWindow
{
	FloatingWindow m_window;
	bool m_shown{};
	bool m_focusField{};
public:
	std::string title;

	/// \param name unique, see FloatingWindow
	ToolWindow( const char* name, const char* title, const ui::Rect& rect, const FloatingWindowOptions& options = {} );
	virtual ~ToolWindow();

	bool shown() const {
		return m_shown;
	}
	/// \brief Shows the window in front of the others.
	void show();
	void hide();
	void toggle(){
		m_shown ? hide() : show();
	}

	static void buildAll( ui::Ui& ui );
	/// \brief Closes the shown window whose title contains \p title, like its close button. For scripts.
	static bool closeByTitle( std::string_view title );

protected:
	FloatingWindow& window(){
		return m_window;
	}
	/// \brief It was clicked or shown last, so it gets keys.
	bool active() const {
		return m_window.active();
	}
	/// \brief Builds the content. The same rules as for Panel::build().
	virtual void build( ui::Ui& ui, const ui::Rect& rect ) = 0;
	// The following run outside of build functions.
	/// \brief Close button, or Escape while the window is active.
	virtual void close(){
		hide();
	}
	/// \brief Return while the window is active, also in a text field.
	/// \return false if the key is not used
	virtual bool usesReturn() const {
		return false;
	}
	virtual void accept(){}
	/// \brief The first text field gets the keyboard when the window is shown. Else typed keys are shortcuts, which change the map.
	virtual bool startsWithField() const {
		return false;
	}
	/// \brief After show() and hide().
	virtual void shownChanged(){}
};
