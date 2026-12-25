#include "browserwidgets.h"

#include "string/string.h"

#include <algorithm>
#include <chrono>

int ScrollBar_size( ui::Ui& ui ){
	return ui.style().scrollbar_size;
}

bool ScrollBar_build( ui::Ui& ui, const char* name, const ui::Rect& rect, int& value, int total, int page ){
	const int before = value;
	const int range = std::max( 0, total - page );
	mu_Context& mu = ui.mu();
	const ui::Id id = ui.id( name );
	mu_update_control( &mu, id, rect, 0 );
	const int size = range == 0 ? rect.h : std::min( rect.h, std::max( ui.style().thumb_size, int( int64_t( rect.h ) * page / total ) ) );
	const int free = rect.h - size;
	const auto position = [&]{
		return range == 0 ? 0 : int( int64_t( free ) * value / range );
	};
	static int s_grabbed; // place in the thumb, or -1
	if ( ui.pressed( id ) ) {
		const int y = ui.mouseY() - rect.y - position();
		s_grabbed = y >= 0 && y < size ? y : -1;
		if ( s_grabbed == -1 ) {
			value += y < 0 ? -page : page;
		}
	}
	else if ( mu.focus == id && mu.mouse_down == MU_MOUSE_LEFT && s_grabbed != -1 && free > 0 && ui.mouseY() - rect.y - position() != s_grabbed ) {
		value = int( int64_t( ui.mouseY() - rect.y - s_grabbed ) * range / free );
	}
	if ( mu_mouse_over( &mu, rect ) ) {
		for ( ui::Event& event : ui.events() )
			if ( event.type == ui::Event::Wheel && !event.consumed ) {
				event.consumed = true;
				value -= int( event.wheel * ui.px( 60 ) );
			}
	}
	value = std::clamp( value, 0, range );

	ui.drawRect( rect, ui.theme().scrollBase );
	if ( range != 0 ) {
		ui.drawRect( { rect.x, rect.y + position(), rect.w, size }, ui.theme().scrollThumb );
	}
	return value != before;
}


int TypeAhead::find( ui::Ui& ui, int count, int current, const std::function<std::string_view( int )>& textAt ){
	for ( ui::Event& event : ui.events() )
	{
		if ( event.type != ui::Event::Text || event.consumed ) {
			continue;
		}
		event.consumed = true;
		const double now = std::chrono::duration<double>( std::chrono::steady_clock::now().time_since_epoch() ).count();
		if ( now - std::exchange( m_time, now ) > .4 ) {
			m_text.clear();
		}
		const bool first = m_text.empty();
		m_text += event.text;
		for ( int i = 0; i < count; ++i )
		{
			const int index = ( std::max( current, 0 ) + i + ( first && current != -1 ? 1 : 0 ) ) % count; // the same letter goes on to the next
			const std::string_view text = textAt( index );
			if ( text.size() >= m_text.size() && string_equal_nocase_n( text.data(), m_text.c_str(), m_text.size() ) ) {
				current = index;
				break;
			}
		}
	}
	return current;
}


void DirectoryTree::set( std::vector<Node> nodes ){
	m_nodes = std::move( nodes );
	m_rows.clear();
	m_selected = -1;
	m_changed = true;
}

void DirectoryTree::append( std::vector<Node>& nodes, int depth ){
	for ( Node& node : nodes )
	{
		m_rows.push_back( { &node, depth } );
		if ( node.expanded ) {
			append( node.children, depth + 1 );
		}
	}
}

void DirectoryTree::update( ui::Ui& ui ){
	const int fontWidth = ui.font().width( "Directories" ); // the font or the scale may change
	if ( !std::exchange( m_changed, false ) && fontWidth == m_fontWidth ) {
		return;
	}
	m_fontWidth = fontWidth;
	m_rows.clear();
	append( m_nodes, 0 );
	m_width = 0;
	for ( const Row& row : m_rows )
		m_width = std::max( m_width, row.depth * step( ui ) + ui.px( 22 ) + ui.font().width( row.node->text ) );
}

void DirectoryTree::toggle( int row ){
	Node& node = *m_rows[row].node;
	if ( node.expanded && m_selected > row ) { // follow the selected one, or select the parent instead of a hidden one
		int next = row + 1;
		while ( next < int( m_rows.size() ) && m_rows[next].depth > m_rows[row].depth )
			++next;
		m_selected = m_selected < next ? row : m_selected - ( next - row - 1 );
	}
	node.expanded = !node.expanded;
	m_changed = true;
}

std::string DirectoryTree::build( ui::Ui& ui, const char* name, const ui::Rect& rect ){
	update( ui );
	const FieldBackground background( ui );
	std::string activated;
	const auto arrow = [&]( const ui::Rect& rowRect, int depth ){
		return ui::Rect{ rowRect.x + depth * step( ui ) + ui.px( 2 ), rowRect.y, ui.px( 16 ), rowRect.h };
	};
	const ui::ListEvent event = ui::list( ui, name, rect, int( m_rows.size() ), m_selected, [&]( const ui::ListRow& row ){
		const Node& node = *m_rows[row.index].node;
		ui::Rect place = arrow( row.rect, m_rows[row.index].depth );
		if ( !node.children.empty() ) {
			ui.drawIcon( place, node.expanded ? ":down" : ":right", ui.px( 14 ), ui.theme().text );
		}
		place.x += place.w;
		place.w = row.rect.x + row.rect.w - place.x;
		ui.drawText( place, node.text, ui.theme().text );
		if ( row.hovered && !node.path.empty() ) {
			ui.tooltip( node.path );
		}
	}, 0, m_width );

	if ( event.clicked != -1 ) {
		const Row& row = m_rows[event.clicked];
		const ui::Rect place = arrow( {}, row.depth );
		if ( !row.node->children.empty() && event.button == ui::MouseLeft && event.x >= place.x && event.x < place.x + place.w ) {
			toggle( event.clicked );
		}
		else if ( event.clicks == 2 && event.button != ui::MouseRight ) {
			activated = row.node->path;
		}
	}
	if ( event.focused ) {
		ui.claimKeyboard( ui::Ui::Claim::Text ); // typing is not for shortcuts
		int target = m_typeAhead.find( ui, int( m_rows.size() ), m_selected, [this]( int i ){ return std::string_view( m_rows[i].node->text ); } );
		if ( target >= 0 && !m_changed ) {
			const Row& row = m_rows[target];
			if ( ui.keyPressed( { ui::KeyRight } ) && !row.node->children.empty() ) {
				row.node->expanded ? void( ++target ) : toggle( target );
			}
			else if ( ui.keyPressed( { ui::KeyLeft } ) ) {
				if ( row.node->expanded ) {
					toggle( target );
				}
				else{
					while ( target > 0 && m_rows[target].depth >= row.depth && row.depth != 0 )
						--target;
				}
			}
		}
		if ( target != m_selected && !m_changed ) {
			m_selected = target;
			ui::listScrollTo( ui, name, target );
		}
		if ( !activated.empty() ) {
			mu_set_focus( &ui.mu(), 0 );
		}
	}
	if ( m_changed ) {
		ui.requestRedraw();
	}
	return activated;
}
