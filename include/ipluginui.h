#pragma once

/// \file
/// \brief Windows of plugins. The functions of GlobalPluginUi() run in the editor.
///
/// Plugins are linked with libui, and use its widgets with the ui::Ui object of the editor.
/// They must neither create another one nor keep anything of it. See libs/ui/README.md for the rules of build functions.

#include "ui/ui.h"
#include "qerplugin.h"

#include <functional>
#include <span>

inline constexpr const char* c_buttonsOkCancel[] = { "OK", "Cancel" };

struct SpinnerOptions
{
	double min{}, max{};
	int decimals{};
	bool wrap{}; ///< steps go on at the other end
	double step{}; ///< 0: depends on the value
};

/// \brief Window that stays open while the user works in the views. Owned by the editor.
class IToolWindow
{
public:
	virtual bool shown() const = 0;
	/// \brief Shows the window in front of the others.
	virtual void show() = 0;
	virtual void hide() = 0;
	/// \brief It was clicked or shown last, so it gets keys.
	virtual bool active() const = 0;
	virtual void setTitle( const char* title ) = 0;
protected:
	~IToolWindow() = default;
};

/// \brief Content of an IToolWindow. Has to exist until the editor quits.
class PluginWindow
{
public:
	virtual void build( ui::Ui& ui, const ui::Rect& rect ) = 0;
	// The following run outside of build functions.
	/// \brief Close button, or Escape while the window is active.
	virtual void close( IToolWindow& window ){
		window.hide();
	}
	/// \brief Return while the window is active, also in a text field.
	/// \return false if the key is not used
	virtual bool usesReturn() const {
		return false;
	}
	virtual void accept(){}
	/// \brief The first text field gets the keyboard when the window is shown.
	virtual bool startsWithField() const {
		return false;
	}
	/// \brief After it was shown or hidden.
	virtual void shownChanged( bool shown ){}
protected:
	~PluginWindow() = default;
};

struct PluginUi
{
	ui::Ui& ( *ui )();
	/// \brief Shows a modal dialog with buttons below its content. Return presses the first one. Must not be called from a build function.
	/// \param rows height of the content in lines
	/// \return index of the pressed button; -1 if closed by Escape
	int ( *runDialog )( const char* title, int width, int rows, std::span<const char* const> buttons, const std::function<void( ui::Ui& )>& build );
	/// \brief Line of a dialog: label, which can be dragged to change the value, and spin box.
	/// \return true if \p value was changed
	bool ( *dialogSpinner )( ui::Ui& ui, const char* label, double& value, const SpinnerOptions& options );
	/// \brief Spin box at the next place of the layout.
	/// \param label place of its name, which can be dragged to change the value
	bool ( *spinner )( ui::Ui& ui, const char* name, double& value, const SpinnerOptions& options, const ui::Rect& label );
	/// \param name unique, its place is saved by this name in the preferences. No spaces
	/// \param rect default place in units of the interface
	IToolWindow& ( *createWindow )( PluginWindow& content, const char* name, const char* title, const ui::Rect& rect );
};

inline const PluginUi& GlobalPluginUi(){
	return GlobalRadiant().getPluginUi();
}
