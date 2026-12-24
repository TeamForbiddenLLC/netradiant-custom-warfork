#include "menu.h"

#include "ui/ui.h"
#include "shell/shell.h"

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

void Action::setText( const char* mnemonic ){
	text = mnemonic_strip( mnemonic );
}

Menu::Menu( const char* mnemonic ) : title( mnemonic_strip( mnemonic ) ){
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

void Menu_build( ui::Ui& ui, Menu& menu ){
	if ( menu.aboutToShow ) {
		menu.aboutToShow();
	}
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
		if ( action.submenu ) {
			if ( ui::beginMenu( ui, action.text ) ) {
				Menu_build( ui, *action.submenu );
				ui::endMenu( ui );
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
			const bool special = action.triggeredRight || action.keepOpen;
			const int width = special ? mu_get_current_container( &ui.mu() )->body.w : 0;
			const int top = special ? ui.mu().layout_stack.items[ui.mu().layout_stack.idx - 1].next_row : 0;
			if ( special && action.enabled ) { // before the item sees the click
				const ui::Rect body = mu_get_current_container( &ui.mu() )->body;
				const ui::Rect rect{ body.x, body.y + top - mu_get_current_container( &ui.mu() )->scroll.y, width, ui.rowHeight() };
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
				const ui::Rect rect = ui.mu().last_rect;
				const int size = rect.h - ui.px( 8 );
				ui.drawRect( { rect.x + ui.px( 4 ), rect.y + ui.px( 4 ), size, size }, ui::rgb( action.colour >> 16 & 255, action.colour >> 8 & 255, action.colour & 255 ) );
			}
		}
		mu_pop_id( &ui.mu() );
	}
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
