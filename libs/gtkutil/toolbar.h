#pragma once

/// \file
/// \brief Rows or columns of icon buttons.

#include "menu.h"
#include "microui/microui.h"

namespace ui
{
class Ui;
}


class ToolBar
{
public:
	const std::string title;
	bool visible{ true };
	std::vector<std::unique_ptr<Action>> actions;

	std::function<void()> entered; ///< the mouse has come to the toolbar
	bool hovered{};

	explicit ToolBar( const char* title );
	~ToolBar();
	ToolBar( const ToolBar& ) = delete;
	ToolBar& operator=( const ToolBar& ) = delete;

	/// \brief All existing toolbars, in the order of their creation.
	static const std::vector<ToolBar*>& all();

	Action* addAction( const char* icon, const char* tooltip, std::function<void()> triggered );
	Action* addSeparator();
};

Action* toolbar_append_button( ToolBar* toolbar, const char* description, const char* icon, const Callback<void()>& callback );

/// \brief Thickness of a toolbar in pixels.
int ToolBar_size( ui::Ui& ui );
/// \brief Length in pixels that shows all buttons.
int ToolBar_length( ui::Ui& ui, const ToolBar& toolbar );
/// \return true if the free area or a button was clicked with the right mouse button
bool ToolBar_build( ui::Ui& ui, const char* name, ToolBar& toolbar, const mu_Rect& rect, bool vertical = false );
