#include "toolbar.h"

#include "ui/ui.h"

static std::vector<ToolBar*> g_toolbars;

ToolBar::ToolBar( const char* title ) : title( title ){
	g_toolbars.push_back( this );
}

ToolBar::~ToolBar(){
	std::erase( g_toolbars, this );
}

const std::vector<ToolBar*>& ToolBar::all(){
	return g_toolbars;
}

Action* ToolBar::addAction( const char* icon, const char* tooltip, std::function<void()> triggered ){
	auto& action = actions.emplace_back( std::make_unique<Action>() );
	action->icon = icon;
	action->tooltip = tooltip;
	action->triggered = std::move( triggered );
	return action.get();
}

Action* ToolBar::addSeparator(){
	auto& action = actions.emplace_back( std::make_unique<Action>() );
	action->separator = true;
	return action.get();
}

Action* toolbar_append_button( ToolBar* toolbar, const char* description, const char* icon, const Callback<void()>& callback ){
	return toolbar->addAction( icon, description, [callback]{ callback(); } );
}

/// \brief Puts the shortcut behind the first line of the tooltip.
static std::string tooltip( const Action& action ){
	if ( action.accelerator == nullptr || !action.accelerator->valid() ) {
		return action.tooltip;
	}
	const size_t line = std::min( action.tooltip.find( '\n' ), action.tooltip.size() );
	return action.tooltip.substr( 0, line ) + " (" + action.accelerator->toString() + ")" + action.tooltip.substr( line );
}

int ToolBar_size( ui::Ui& ui ){
	return ui.px( 28 );
}

/// \brief Shows the buttons beginning with \p first as a menu.
static void ToolBar_showRest( ToolBar& toolbar, size_t first ){
	static std::unique_ptr<Menu> menu;
	menu = std::make_unique<Menu>();
	for ( size_t i = first; i < toolbar.actions.size(); ++i )
	{
		const Action& action = *toolbar.actions[i];
		if ( !action.visible ) {
			continue;
		}
		if ( action.separator ) {
			menu->addSeparator();
			continue;
		}
		Action* item = menu->addAction( "", action.triggered );
		item->text = action.tooltip.substr( 0, action.tooltip.find( '\n' ) );
		item->icon = action.icon;
		item->accelerator = action.accelerator;
		item->checked = action.checked;
		item->triggeredRight = action.triggeredRight;
		item->enabled = action.enabled;
	}
	Menu_popup( *menu );
}

static int buttonSize( ui::Ui& ui ){
	return ui.px( 26 );
}
static int separatorSize( ui::Ui& ui ){
	return ui.px( 7 );
}

int ToolBar_length( ui::Ui& ui, const ToolBar& toolbar ){
	int length = ui.px( 1 );
	bool separator = false, any = false;
	for ( const auto& action : toolbar.actions )
		if ( action->visible ) {
			if ( action->separator ) {
				separator = any;
			}
			else{
				length += buttonSize( ui ) + ( std::exchange( separator, false ) ? separatorSize( ui ) : 0 );
				any = true;
			}
		}
	return length;
}

bool ToolBar_build( ui::Ui& ui, const char* name, ToolBar& toolbar, const mu_Rect& rect, bool vertical ){
	const int size = buttonSize( ui );
	const int gap = separatorSize( ui );
	const int length = vertical ? rect.h : rect.w;
	int position = ui.px( 1 );
	bool separator = false, any = false;
	const int end = ToolBar_length( ui, toolbar ) > length ? length - ui.px( 18 ) : length; // space for the button that shows the rest
	ui.drawRect( rect, ui.theme().panel );
	const bool hovered = mu_mouse_over( &ui.mu(), rect );
	if ( hovered && !std::exchange( toolbar.hovered, hovered ) && toolbar.entered ) {
		toolbar.entered();
	}
	toolbar.hovered = hovered;
	mu_push_id( &ui.mu(), name, int( strlen( name ) ) );
	for ( size_t i = 0; i < toolbar.actions.size(); ++i )
	{
		Action& action = *toolbar.actions[i];
		if ( !action.visible ) {
			continue;
		}
		if ( action.separator ) {
			separator = any;
			continue;
		}
		if ( std::exchange( separator, false ) ) {
			const int middle = position + gap / 2;
			ui.drawRect( vertical ? ui::Rect{ rect.x + ui.px( 4 ), rect.y + middle, rect.w - ui.px( 8 ), 1 }
			                      : ui::Rect{ rect.x + middle, rect.y + ui.px( 4 ), 1, rect.h - ui.px( 8 ) }, ui.theme().border );
			position += gap;
		}
		if ( position + size > end ) {
			mu_layout_set_next( &ui.mu(), vertical ? ui::Rect{ rect.x + ( rect.w - size ) / 2, rect.y + end, size, length - end }
			                                       : ui::Rect{ rect.x + end, rect.y + ( rect.h - size ) / 2, length - end, size }, 0 );
			if ( ui::iconButton( ui, vertical ? ":down" : ":right", "More" ) ) {
				ui.post( [&toolbar, i]{ ToolBar_showRest( toolbar, i ); } );
			}
			break;
		}
		any = true;
		const ui::Rect place = vertical ? ui::Rect{ rect.x + ( rect.w - size ) / 2, rect.y + position, size, size }
		                                : ui::Rect{ rect.x + position, rect.y + ( rect.h - size ) / 2, size, size };
		position += size;
		if ( action.triggeredRight ) {
			for ( ui::Event& event : ui.events() )
				if ( event.type == ui::Event::MouseDown && event.button == ui::MouseRight && !event.consumed && !ui.popupOpen() && mu_mouse_over( &ui.mu(), place ) ) {
					event.consumed = true;
					ui.post( action.triggeredRight );
				}
		}
		mu_push_id( &ui.mu(), &i, sizeof( i ) ); // icons may repeat
		mu_layout_set_next( &ui.mu(), place, 0 );
		if ( ui::iconButton( ui, action.icon, tooltip( action ), action.checked && action.checked(), action.enabled ) && action.triggered ) {
			ui.post( action.triggered );
		}
		mu_pop_id( &ui.mu() );
	}
	mu_pop_id( &ui.mu() );

	for ( ui::Event& event : ui.events() )
		if ( event.type == ui::Event::MouseDown && event.button == ui::MouseRight && !event.consumed && !ui.popupOpen() && mu_mouse_over( &ui.mu(), rect ) ) {
			event.consumed = true;
			return true;
		}
	return false;
}
