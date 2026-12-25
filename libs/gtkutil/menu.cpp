#include "menu.h"

#include "ui/ui.h"
#include "shell/shell.h"

#include <algorithm>
#include <cctype>
#include <cstring>

Action::Action() = default;
Action::~Action() = default;

std::string mnemonic_strip( const char* mnemonic ){
	std::string text;
	for ( ; *mnemonic != '\0'; ++mnemonic )
	{
		if ( *mnemonic == '&' && *++mnemonic == '\0' ) {
			break;
		}
		text += *mnemonic;
	}
	return text;
}

static char mnemonic_key( const char* mnemonic ){
	for ( const char* c = mnemonic; ( c = strchr( c, '&' ) ) != nullptr && c[1] != '\0'; c += 2 )
		if ( c[1] != '&' ) {
			return char( toupper( static_cast<unsigned char>( c[1] ) ) );
		}
	return 0;
}

void Action::setText( const char* mnemonic ){
	text = mnemonic_strip( mnemonic );
	this->mnemonic = mnemonic_key( mnemonic );
}

Menu::Menu( const char* mnemonic ) : title( mnemonic_strip( mnemonic ) ), mnemonic( mnemonic_key( mnemonic ) ){
}

Action* Menu::addAction( const char* mnemonic, std::function<void()> triggered ){
	auto& action = actions.emplace_back( std::make_unique<Action>() );
	action->setText( mnemonic );
	action->triggered = std::move( triggered );
	return action.get();
}

Action* Menu::addSeparator(){
	auto& action = actions.emplace_back( std::make_unique<Action>() );
	action->separator = true;
	return action.get();
}

Menu* Menu::addMenu( const char* mnemonic ){
	Action* action = addAction( mnemonic );
	action->submenu = std::make_unique<Menu>( mnemonic );
	return action->submenu.get();
}

Menu* MenuBar::addMenu( const char* mnemonic ){
	return menus.emplace_back( std::make_unique<Menu>( mnemonic ) ).get();
}

Action* create_menu_item_with_mnemonic( Menu* menu, const char* mnemonic, const Callback<void()>& callback ){
	return menu->addAction( mnemonic, [callback]{ callback(); } );
}

/// \brief Items chosen by the keyboard, for each level of open menus.
static struct Highlight
{
	const Menu* menu;
	int index;
	int frame; ///< when the menu was built
	bool shown;
} g_highlights[16];
static constexpr int c_firstItem = -2;
static bool g_inMenuBar; ///< building a menu of the menu bar
static int g_menuStep; ///< to the next or previous menu of the menu bar
static bool g_closeSubmenu; ///< asked for by the submenu that is being built

/// \brief Selects items by the keyboard.
/// \return item to activate, or -1
static int Menu_handleKeys( ui::Ui& ui, const Menu& menu, int& highlighted, bool& close ){
	const int count = int( menu.actions.size() );
	const auto usable = [&menu]( int index ){
		const Action& action = *menu.actions[index];
		return action.visible && !action.separator && action.enabled;
	};
	int activate = -1;
	for ( ui::Event& event : ui.events() )
	{
		const uint16_t code = event.key.code;
		if ( event.type != ui::Event::KeyDown || event.consumed || code == ui::KeyEscape
		  || code == ui::KeyShift || code == ui::KeyControl || code == ui::KeyAlt || code == ui::KeyMeta ) {
			continue;
		}
		event.consumed = true; // no shortcuts while a menu is open
		if ( code == ui::KeyDown || code == ui::KeyUp ) {
			const int step = code == ui::KeyDown ? 1 : count - 1;
			int index = highlighted < 0 ? ( code == ui::KeyDown ? count - 1 : 0 ) : highlighted;
			for ( int i = 0; i < count; ++i )
				if ( index = ( index + step ) % count; usable( index ) ) {
					highlighted = index;
					break;
				}
		}
		else if ( code == ui::KeyLeft ) {
			close = true;
		}
		else if ( highlighted >= 0 && highlighted < count && usable( highlighted )
		       && ( code == ui::KeyReturn || code == ui::KeyEnter || ( code == ui::KeyRight && menu.actions[highlighted]->submenu ) ) ) {
			activate = highlighted;
		}
		else if ( code == ui::KeyRight && g_inMenuBar ) {
			g_menuStep = 1;
		}
		else if ( ( event.key.mods & ~ui::ModShift ) == 0 ) {
			for ( int i = 0; i < count; ++i )
				if ( usable( i ) && menu.actions[i]->mnemonic != 0 && static_cast<unsigned char>( menu.actions[i]->mnemonic ) == code ) {
					activate = highlighted = i;
					break;
				}
		}
	}
	return activate;
}

MenuTearOff g_menuTearOff;

/// \brief Dashed line that detaches the menu.
static void Menu_buildTearOff( ui::Ui& ui, Menu& menu ){
	ui::row( ui, { -1 }, ui.px( 8 ) );
	const ui::Rect rect = ui::next( ui );
	const ui::Id id = ui.id( "!tearoff" );
	mu_update_control( &ui.mu(), id, rect, 0 );
	if ( mu_mouse_over( &ui.mu(), rect ) && !ui.keyboardUsedLast() ) {
		ui.drawRect( rect, ui.theme().selection );
		ui.closeSubPopups();
	}
	const int dash = ui.px( 6 );
	for ( int x = rect.x; x + dash <= rect.x + rect.w; x += dash * 2 )
		ui.drawRect( { x, rect.y + rect.h / 2, dash, ui.px( 1 ) }, ui.theme().textDisabled );
	if ( ui.onShown ) {
		ui.onShown( "!tearoff", rect );
	}
	if ( ui.pressed( id ) ) {
		ui.post( [&menu, alive = std::weak_ptr( menu.alive ), place = mu_get_current_container( &ui.mu() )->rect]{
			if ( !alive.expired() ) {
				g_menuTearOff.detach( menu, place );
			}
		} );
		ui.closePopups();
	}
}

/// \param detached the menu is in a window, so it doesn't get the keyboard and stays open
static void Menu_buildItems( ui::Ui& ui, Menu& menu, bool detached ){
	const int depth = std::min( ui.popupDepth(), int( std::size( g_highlights ) ) - 2 );
	Highlight& highlight = g_highlights[depth];
	if ( detached ) {
		highlight = { &menu, -1, ui.mu().frame, true };
	}
	if ( highlight.menu != &menu || highlight.frame < ui.mu().frame - 1 ) { // opened now
		highlight = { &menu, -1 };
	}
	highlight.frame = ui.mu().frame;
	if ( !std::exchange( highlight.shown, true ) && menu.aboutToShow ) {
		menu.aboutToShow();
	}
	if ( highlight.index == c_firstItem ) {
		const auto first = std::ranges::find_if( menu.actions, []( const auto& item ){ return item->visible && !item->separator && item->enabled; } );
		highlight.index = first == menu.actions.end() ? -1 : int( first - menu.actions.begin() );
	}
	if ( std::ranges::any_of( ui.events(), []( const ui::Event& event ){ return event.type == ui::Event::MouseMove; } ) ) {
		highlight.index = -1; // the mouse chooses again
	}
	if ( !detached && menu.tearOff && g_menuTearOff.enabled && g_menuTearOff.detach ) {
		Menu_buildTearOff( ui, menu );
	}
	bool submenuOpen = false; // it gets the keys
	for ( size_t i = 0; i < menu.actions.size(); ++i )
		if ( menu.actions[i]->submenu ) {
			mu_push_id( &ui.mu(), &i, sizeof( i ) );
			submenuOpen |= ui.isPopupOpen( ui.id( menu.actions[i]->text ) );
			mu_pop_id( &ui.mu() );
		}
	const mu_Vec2 mouse = ui.mu().mouse_pos;
	if ( detached && ui.popupOpen() ) {
		if ( !submenuOpen ) {
			ui.mu().mouse_pos = { -0x100000, -0x100000 }; // the mouse belongs to the popup of someone else
		}
		else if ( ui.mu().hover_root != nullptr && ui.mu().hover_root->zindex < 0 && !ui.keyboardUsedLast() ) {
			ui.closePopups(); // it was opened without a click, so leaving it for the main interface closes it
		}
	}
	bool close = false;
	const int activate = submenuOpen || detached ? -1 : Menu_handleKeys( ui, menu, highlight.index, close );
	bool wanted = false; // a separator, as soon as there is something after it
	bool any = false;
	for ( size_t i = 0; i < menu.actions.size(); ++i )
	{
		Action& action = *menu.actions[i];
		if ( !action.visible ) {
			continue;
		}
		if ( action.separator ) {
			wanted = any;
			continue;
		}
		if ( std::exchange( wanted, false ) ) {
			ui::menuSeparator( ui );
		}
		any = true;
		mu_push_id( &ui.mu(), &i, sizeof( i ) ); // texts may repeat
		// place of the item, before it is built
		const mu_Container& container = *mu_get_current_container( &ui.mu() );
		const mu_Layout& layout = ui.mu().layout_stack.items[ui.mu().layout_stack.idx - 1];
		const ui::Rect rect{ container.body.x, layout.body.y + layout.next_row, container.body.w, ui.rowHeight() };
		if ( highlight.index == int( i ) ) {
			ui.drawRect( rect, ui.theme().selection );
		}
		if ( action.submenu ) {
			if ( activate == int( i ) ) {
				ui.openPopup( ui.id( action.text ), rect, true );
				g_highlights[depth + 1] = { action.submenu.get(), c_firstItem, ui.mu().frame };
			}
			if ( ui::beginMenu( ui, action.text ) ) {
				g_closeSubmenu = false;
				Menu_build( ui, *action.submenu );
				ui::endMenu( ui );
				if ( std::exchange( g_closeSubmenu, false ) ) {
					ui.closeSubPopups();
				}
			}
		}
		else{
			const bool checked = action.checked && action.checked();
			ui::ItemOptions options;
			options.enabled = action.enabled;
			options.icon = action.icon.empty() ? nullptr : action.icon.c_str();
			options.checked = action.checked ? &checked : nullptr;
			if ( action.accelerator != nullptr ) {
				options.shortcut = *action.accelerator;
			}
			if ( activate == int( i ) ) {
				if ( action.triggered ) {
					ui.post( action.triggered );
				}
				if ( !action.keepOpen || !action.keepOpen( 0 ) ) {
					ui.closePopups();
				}
			}
			if ( ( action.triggeredRight || action.keepOpen ) && action.enabled ) { // before the item sees the click
				for ( ui::Event& event : ui.events() )
				{
					if ( event.type != ui::Event::MouseDown || event.consumed || !mu_mouse_over( &ui.mu(), rect ) ) {
						continue;
					}
					const bool stay = action.keepOpen && action.keepOpen( event.key.mods & ~ui::ModKeypad );
					if ( event.button == ui::MouseRight && action.triggeredRight ) {
						event.consumed = true;
						ui.post( action.triggeredRight );
						if ( !stay ) {
							ui.closePopups();
						}
					}
					else if ( event.button == ui::MouseLeft && stay && action.triggered ) {
						event.consumed = true;
						ui.mu().mouse_pressed = 0;
						ui.post( action.triggered );
					}
				}
			}
			if ( ui::menuItem( ui, action.text, options ) && action.triggered ) {
				ui.post( action.triggered ); // a copy, as it may change the menu
			}
			if ( action.colour != 0 ) {
				const int size = rect.h - ui.px( 8 );
				ui.drawRect( { rect.x + ui.px( 4 ), rect.y + ui.px( 4 ), size, size }, ui::rgb( action.colour >> 16 & 255, action.colour >> 8 & 255, action.colour & 255 ) );
			}
			if ( !action.tooltip.empty() && mu_mouse_over( &ui.mu(), rect ) ) {
				ui.tooltip( action.tooltip );
			}
		}
		mu_pop_id( &ui.mu() );
	}
	ui.mu().mouse_pos = mouse;
	g_closeSubmenu = close;
	if ( close && g_inMenuBar && depth == 1 ) {
		g_menuStep = -1;
	}
}

void Menu_build( ui::Ui& ui, Menu& menu ){
	Menu_buildItems( ui, menu, false );
}

void Menu_buildDetached( ui::Ui& ui, Menu& menu ){
	Menu_buildItems( ui, menu, true );
}

mu_Vec2 Menu_size( ui::Ui& ui, const Menu& menu ){
	// the same as in ui::menuItem() and ui::menuSeparator()
	const int spacing = ui.style().spacing;
	int width = 0, height = 0;
	bool wanted = false;
	for ( const auto& action : menu.actions )
	{
		if ( !action->visible ) {
			continue;
		}
		if ( action->separator ) {
			wanted = height != 0;
			continue;
		}
		if ( std::exchange( wanted, false ) ) {
			height += ui.px( 3 ) + spacing;
		}
		height += ui.px( 24 ) + spacing;
		const std::string shortcut = action->accelerator != nullptr ? action->accelerator->toString() : std::string();
		const int extra = action->submenu || !shortcut.empty() ? ui.px( 24 ) + ui.font().width( shortcut ) : 0;
		width = std::max( width, ui.px( 24 ) + ui.font().width( action->text ) + extra + ui.px( 8 ) * 2 );
	}
	const int padding = ui.style().padding * 2;
	return { width + padding, std::max( 0, height - spacing ) + padding };
}

bool MenuBar_build( ui::Ui& ui, MenuBar& bar, const mu_Rect& rect ){
	const int count = int( bar.menus.size() );
	const int openNext = std::exchange( bar.openNext, -1 );
	ui::beginMenuBar( ui, rect );
	for ( int i = 0; i < count; ++i )
	{
		Menu& menu = *bar.menus[i];
		if ( i == openNext ) {
			g_highlights[1] = { &menu, c_firstItem, ui.mu().frame };
		}
		if ( ui::beginMenu( ui, menu.title, i == openNext ) ) {
			g_inMenuBar = true;
			g_menuStep = 0;
			Menu_build( ui, menu );
			g_inMenuBar = false;
			ui::endMenu( ui );
			if ( const int step = std::exchange( g_menuStep, 0 ) ) {
				bar.openNext = ( i + step + count ) % count;
				ui.requestRedraw();
			}
		}
	}
	ui::endMenuBar( ui );
	for ( ui::Event& event : ui.events() )
		if ( event.type == ui::Event::MouseDown && event.button == ui::MouseRight && !event.consumed && !ui.popupOpen() && ui::contains( rect, event.x, event.y ) ) {
			event.consumed = true;
			return true;
		}
	return false;
}

bool MenuBar_open( MenuBar& bar, uint16_t key ){
	for ( size_t i = 0; i < bar.menus.size(); ++i )
		if ( bar.menus[i]->mnemonic != 0 && static_cast<unsigned char>( bar.menus[i]->mnemonic ) == key ) {
			bar.openNext = int( i );
			shell::globalShell().ui().requestRedraw();
			return true;
		}
	return false;
}

static Menu* g_popup;

static constexpr ui::Id c_popupMenu = 0x706d656e; // not Ui::id(), which depends on the window that is being built

void Menu_popup( Menu& menu ){
	ui::Ui& ui = shell::globalShell().ui();
	g_popup = &menu;
	ui.closePopups();
	ui.openPopup( c_popupMenu, { ui.mouseX(), ui.mouseY(), 0, 0 } );
}

void Menu_buildPopup( ui::Ui& ui ){
	const ui::Id id = c_popupMenu;
	if ( g_popup == nullptr ) {
		return;
	}
	if ( ui.beginPopup( id ) ) {
		Menu_build( ui, *g_popup );
		ui.endPopup();
	}
	if ( !ui.isPopupOpen( id ) ) {
		g_popup = nullptr;
	}
}
