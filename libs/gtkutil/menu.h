#pragma once

/// \file
/// \brief Menus and what is in them. They are constructed once and drawn by Menu_build().

#include "accelerator.h"
#include "microui/microui.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ui
{
class Ui;
}

class Menu;

/// \brief Item of a menu or toolbar.
class Action
{
public:
	std::string text; ///< without the & of mnemonics
	char mnemonic{}; ///< upper case, 0 for none
	std::string icon; ///< file in bitmaps/ or absolute path
	uint32_t colour{}; ///< 0xffRRGGBB: shown instead of an icon
	std::string tooltip;
	std::string commandName; ///< empty if it is not a registered command
	const Accelerator* accelerator{};
	std::function<void()> triggered;
	std::function<bool()> checked; ///< empty if not checkable
	std::function<void()> triggeredRight; ///< by the right mouse button
	/// \brief Whether the menu stays open after a click with these modifiers (ui::Mod*).
	std::function<bool( uint8_t modifiers )> keepOpen;
	bool enabled{ true };
	bool visible{ true };
	bool separator{};
	std::unique_ptr<Menu> submenu;

	Action();
	~Action();
	Action( const Action& ) = delete;
	Action& operator=( const Action& ) = delete;

	void setText( const char* mnemonic );
	void trigger() const {
		if ( triggered ) {
			triggered();
		}
	}
};

class Menu
{
public:
	std::string title;
	char mnemonic{}; ///< upper case, 0 for none
	std::vector<std::unique_ptr<Action>> actions;
	/// \brief Runs each time before the menu is shown.
	std::function<void()> aboutToShow;
	bool tearOff{}; ///< the menu can be detached
	const std::shared_ptr<const void> alive = std::make_shared<char>(); ///< tells others when the menu is deleted

	Menu() = default;
	explicit Menu( const char* mnemonic );

	Action* addAction( const char* mnemonic, std::function<void()> triggered = {} );
	Action* addSeparator();
	Menu* addMenu( const char* mnemonic );
	void clear(){
		actions.clear();
	}
	bool isEmpty() const {
		return actions.empty();
	}
};

class MenuBar
{
public:
	std::vector<std::unique_ptr<Menu>> menus;
	int openNext{ -1 }; ///< menu to open by the keyboard

	Menu* addMenu( const char* mnemonic );
};

/// \brief Text without & mnemonics; && becomes &.
std::string mnemonic_strip( const char* mnemonic );

Action* create_menu_item_with_mnemonic( Menu* menu, const char* mnemonic, const Callback<void()>& callback );

/// \brief Builds the items of \p menu into the current popup. Actions are passed to Ui::post().
void Menu_build( ui::Ui& ui, Menu& menu );
/// \brief Builds the items of \p menu into the current region of a window that stays open.
void Menu_buildDetached( ui::Ui& ui, Menu& menu );
/// \brief Size in pixels of the region for Menu_buildDetached().
mu_Vec2 Menu_size( ui::Ui& ui, const Menu& menu );
/// \brief What happens to menus with Menu::tearOff. They have a line on their top if this is enabled.
struct MenuTearOff
{
	bool enabled{ true };
	std::function<void( Menu& menu, const mu_Rect& place )> detach;
};
extern MenuTearOff g_menuTearOff;
/// \return true if the bar was clicked with the right mouse button
bool MenuBar_build( ui::Ui& ui, MenuBar& bar, const mu_Rect& rect );
/// \brief Opens the menu with this mnemonic.
/// \return false if there is none
bool MenuBar_open( MenuBar& bar, uint16_t key );
/// \brief Shows \p menu at the mouse until something is chosen. It has to stay alive meanwhile.
void Menu_popup( Menu& menu );
/// \brief Has to be called at the end of the main build function; draws the menu of Menu_popup().
void Menu_buildPopup( ui::Ui& ui );
