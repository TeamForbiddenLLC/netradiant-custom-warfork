/*
   Copyright (C) 2001-2006, William Joseph.
   All Rights Reserved.

   This file is part of GtkRadiant.

   GtkRadiant is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   GtkRadiant is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with GtkRadiant; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "entitylist.h"

#include "iselection.h"

#include "string/string.h"
#include "scenelib.h"
#include "signal/isignal.h"
#include "preferencesystem.h"
#include "stringio.h"
#include "stream/stringstream.h"

#include "gtkutil/idledraw.h"

#include "treemodel.h"
#include "panel.h"

#include "mainframe.h"
#include "gtkmisc.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

GraphTreeModel* scene_graph_get_tree_model();

class EntityList final : public ToolWindow
{
	struct Row
	{
		GraphTreeNode* node;
		int depth;
	};
	std::vector<Row> m_rows; // of the expanded nodes
	unsigned m_revision{ ~0u }; // of the model
	bool m_dirty = true; // the rows have to be collected again
	int m_fontHeight{};
	int m_contentWidth{};

	std::unordered_set<GraphTreeNode*> m_selected;
	GraphTreeNode* m_current{}; // the keyboard starts here
	GraphTreeNode* m_anchor{}; // other end of a range
	GraphTreeNode* m_pressed{}; // selected already, so the others get deselected by the release
	bool m_dragging{};
	unsigned m_erased{}; // number of nodes, to notice that pointers became invalid

	std::string m_filter;
	bool m_filterHovered{};
	bool m_escaped{}; // Escape was pressed in this pass
	bool m_autoFocus{};

	IdleDraw m_deselect{ MemberCaller<EntityList, void(), &EntityList::deselect>( *this ) };

	static Selectable* getSelectable( const GraphTreeNode* node ){
		return Instance_getSelectable( node->m_instance.get() );
	}
	bool matches( const GraphTreeNode* node ) const {
		return m_search_from_start
		       ? string_equal_prefix_nocase( node->m_name.c_str(), m_filter.c_str() )
		       : string_in_string_nocase( node->m_name.c_str(), m_filter.c_str() ) != nullptr;
	}
	/// \brief Adds what is shown of \p node and its children.
	/// \param collect false: only tells if there is something
	bool addRows( GraphTreeNode* node, int depth, bool collect ){
		const std::size_t row = m_rows.size();
		if ( collect ) {
			m_rows.push_back( { node, depth } );
		}
		bool visible = m_filter.empty() || matches( node );
		if ( ( collect && node->m_expanded ) || !visible ) {
			for ( GraphTreeNode* child : *node )
			{
				visible |= addRows( child, depth + 1, collect && node->m_expanded );
				if ( visible && !( collect && node->m_expanded ) ) {
					break;
				}
			}
		}
		if ( collect && !visible ) {
			m_rows.resize( row, {} );
		}
		return visible;
	}
	int indent( ui::Ui& ui, int depth ) const {
		return depth * ui.px( 14 ) + ui.px( 18 );
	}
	void updateRows( ui::Ui& ui ){
		const GraphTreeModel& model = *scene_graph_get_tree_model();
		if ( !m_dirty && m_revision == model.m_revision && m_fontHeight == ui.font().height() ) {
			return;
		}
		m_dirty = false;
		m_revision = model.m_revision;
		m_fontHeight = ui.font().height();
		m_rows.clear();
		for ( GraphTreeNode* node : model.root() )
			addRows( node, 0, true );
		m_contentWidth = 0;
		for ( std::size_t i = 0; i < m_rows.size(); ++i )
		{
			m_rows[i].node->m_row = int( i );
			m_contentWidth = std::max( m_contentWidth, indent( ui, m_rows[i].depth ) + ui.font().width( m_rows[i].node->m_name.c_str() ) + ui.px( 8 ) );
		}
	}
	/// \return -1 if it is not shown
	int rowOf( const GraphTreeNode* node ) const {
		return node != nullptr && node->m_row < int( m_rows.size() ) && m_rows[node->m_row].node == node ? node->m_row : -1;
	}

	void setExpanded( GraphTreeNode* node, bool expanded ){
		if ( node->m_expanded != expanded ) {
			node->m_expanded = expanded;
			m_dirty = true;
			shell::globalShell().ui().requestRedraw();
		}
	}
	/// \brief Selects the nodes here and in the scene. Nodes that were selected here get deselected, everything else keeps its state.
	void select( const std::vector<GraphTreeNode*>& nodes ){
		const std::unordered_set<GraphTreeNode*> selected( nodes.begin(), nodes.end() );
		const std::unordered_set<GraphTreeNode*> before = std::exchange( m_selected, selected );
		for ( GraphTreeNode* node : before )
			if ( !selected.contains( node ) ) {
				node->m_selected = false;
				if ( Selectable* selectable = getSelectable( node ) ) {
					selectable->setSelected( false );
				}
			}
		bool added = false;
		for ( GraphTreeNode* node : nodes )
			if ( !before.contains( node ) ) {
				node->m_selected = true;
				added = true;
				if ( Selectable* selectable = getSelectable( node ) ) {
					selectable->setSelected( true );
				}
			}
		if ( added && m_autoFocus ) {
			FocusAllViews();
		}
	}
	/// \brief Deselects rows on deselection in the scene for some degree of consistency.
	void deselect(){
		std::erase_if( m_selected, []( GraphTreeNode* node ){
			const Selectable* selectable = getSelectable( node );
			if ( selectable != nullptr && !selectable->isSelected() ) {
				node->m_selected = false;
				return true;
			}
			return false;
		} );
		shell::globalShell().ui().requestRedraw();
	}

	std::vector<GraphTreeNode*> range( int from, int to ) const {
		std::vector<GraphTreeNode*> nodes;
		for ( int i = std::max( 0, std::min( from, to ) ); i <= std::max( from, to ) && i < int( m_rows.size() ); ++i )
			nodes.push_back( m_rows[i].node );
		return nodes;
	}
	void postSelect( ui::Ui& ui, std::vector<GraphTreeNode*> nodes ){
		ui.post( [this, nodes = std::move( nodes ), erased = m_erased]{
			if ( erased == m_erased ) {
				select( nodes );
			}
		} );
	}

	void buildTree( ui::Ui& ui, const ui::Rect& rect );
	void buildFilter( ui::Ui& ui, ui::Rect rect );
	void build( ui::Ui& ui, const ui::Rect& rect ) override;
	void close() override;
	void shownChanged() override;
public:
	bool m_search_from_start{};

	EntityList() : ToolWindow( "!entityList", "Entity List", { 300, 100, 350, 500 } ){
		GraphTreeModel& model = *scene_graph_get_tree_model();
		model.onChange = []{
			shell::globalShell().ui().requestRedraw();
		};
		model.onErase = [this]( GraphTreeNode* node ){
			++m_erased;
			if ( node->m_selected ) {
				m_selected.erase( node );
			}
			for ( GraphTreeNode** pointer : { &m_current, &m_anchor, &m_pressed } )
				if ( *pointer == node ) {
					*pointer = nullptr;
				}
		};
	}
	~EntityList(){
		if ( GraphTreeModel* model = scene_graph_get_tree_model() ) {
			model->onChange = {};
			model->onErase = {};
		}
	}
	void selectionChanged(){
		if ( shown() ) {
			if ( !m_selected.empty() ) {
				m_deselect.queueDraw();
			}
			shell::globalShell().ui().requestRedraw(); // the background of the rows
		}
	}
};

namespace
{
EntityList* g_EntityList;

inline EntityList& getEntityList(){
	ASSERT_NOTNULL( g_EntityList );
	return *g_EntityList;
}
}

void EntityList_SelectionChanged( const Selectable& selectable ){
	getEntityList().selectionChanged();
}

void EntityList_toggleShown(){
	getEntityList().toggle();
}

void EntityList::shownChanged(){
	if ( shown() ) { /* expand map's root node for convenience */
		const GraphTreeNode& root = scene_graph_get_tree_model()->root();
		if ( !root.empty() ) {
			setExpanded( *root.begin(), true );
		}
		deselect();
	}
	else if ( !m_filter.empty() ) {
		m_filter.clear();
		m_dirty = true;
	}
}

void EntityList::close(){
	if ( !m_escaped ) {
		hide();
	}
	else if ( !m_filterHovered ) { // Escape does the same as elsewhere, or clears the filter
		GlobalShortcuts_activate( ui::Key{ ui::KeyEscape } );
	}
}

void EntityList::buildTree( ui::Ui& ui, const ui::Rect& rect ){
	constexpr const char* name = "!tree";
	updateRows( ui );
	const int count = int( m_rows.size() );
	int current = rowOf( m_current );
	const int before = current;
	const int rowHeight = ui.px( 20 );
	int top = 0;
	bool any = false;
	const ui::ListEvent event = ui::list( ui, name, rect, count, current, [&]( const ui::ListRow& row ){
		if ( !std::exchange( any, true ) ) {
			top = row.rect.y - row.index * rowHeight;
		}
		const ui::Theme& theme = ui.theme();
		const auto [ node, depth ] = m_rows[row.index];
		const auto mix = [&theme]( const ui::Color& colour, float part ){
			const auto channel = [part]( int from, int to ){
				return int( from + ( to - from ) * part );
			};
			return ui::rgb( channel( theme.panel.r, colour.r ), channel( theme.panel.g, colour.g ), channel( theme.panel.b, colour.b ) );
		};
		ui::Rect area = row.rect;
		ui.drawRect( area, theme.panel ); // the list marks one row
		ui::Rect arrow = ui::cutLeft( area, indent( ui, depth ) );
		arrow = ui::cutRight( arrow, ui.px( 18 ) );
		if ( node->m_selected ) {
			ui.drawRect( area, theme.selection );
		}
		else if ( node->m_instance.get().isSelected() ) {
			ui.drawRect( area, mix( theme.accent, .5f ) );
		}
		else if ( node->m_instance.get().childSelected() ) {
			ui.drawRect( area, mix( theme.accent, .25f ) );
		}
		else if ( row.hovered ) {
			ui.drawRect( area, mix( theme.selection, .35f ) );
		}
		if ( node == m_current && !node->m_selected && row.selected ) {
			ui.drawBox( area, theme.border );
		}
		if ( !node->empty() ) {
			ui.drawIcon( arrow, node->m_expanded ? ":down" : ":right", ui.px( 14 ), theme.text );
		}
		ui::cutLeft( area, ui.px( 3 ) );
		ui.drawText( area, node->m_name.c_str(), theme.text );
		if ( ui.onShown ) { // for scripts
			ui.onShown( StringStream<128>( node->m_name.c_str(), " node ", row.index, node->m_selected ? " selected" : node->m_instance.get().isSelected() ? " marked" : "" ).c_str(), area );
		}
	}, rowHeight, m_contentWidth );

	const uint8_t mods = ui.modifiers();
	const bool shift = mods & ui::ModShift, ctrl = mods & ui::ModCtrl;
	const auto toggled = [this]( GraphTreeNode* node ){
		std::vector<GraphTreeNode*> nodes( m_selected.begin(), m_selected.end() );
		if ( std::erase( nodes, node ) == 0 ) {
			nodes.push_back( node );
		}
		return nodes;
	};
	const auto rangeTo = [&]( int row ){
		const int anchor = rowOf( m_anchor );
		return range( anchor >= 0 ? anchor : row, row );
	};
	const bool left = event.button == ui::MouseLeft, right = event.button == ui::MouseRight;
	if ( event.clicked >= 0 && ( left || right ) ) {
		const auto [ node, depth ] = m_rows[event.clicked];
		const int arrow = event.x - indent( ui, depth ) + ui.px( 18 );
		m_dragging = false;
		m_pressed = nullptr;
		if ( left && !node->empty() && arrow >= 0 && arrow < ui.px( 18 ) ) {
			setExpanded( node, !node->m_expanded );
		}
		else{
			m_current = node;
			if ( left && event.clicks == 2 && !shift && !ctrl ) {
				setExpanded( node, !node->m_expanded );
			}
			if ( right && ( shift || ctrl || node->m_selected ) ) {
				// nothing
			}
			else if ( shift ) {
				postSelect( ui, rangeTo( event.clicked ) );
				m_dragging = left;
			}
			else if ( ctrl ) {
				m_anchor = node;
				postSelect( ui, toggled( node ) );
			}
			else{
				m_anchor = node;
				if ( node->m_selected ) {
					m_pressed = node;
				}
				else{
					postSelect( ui, { node } );
				}
				m_dragging = left;
			}
		}
	}
	else if ( event.focused && ui.mu().mouse_pressed == MU_MOUSE_LEFT && any && ui.mouseY() >= top + count * rowHeight && !shift && !ctrl ) { // below the rows
		postSelect( ui, {} );
	}
	else if ( m_dragging && event.focused && ui.mu().mouse_down == MU_MOUSE_LEFT && any ) {
		const int row = std::clamp( int( std::floor( float( ui.mouseY() - top ) / rowHeight ) ), 0, count - 1 );
		if ( m_rows[row].node != m_current ) {
			m_current = m_rows[row].node;
			m_pressed = nullptr;
			postSelect( ui, rangeTo( row ) );
			ui::listScrollTo( ui, name, row, rowHeight );
		}
	}
	else if ( ui.mu().mouse_down == 0 ) {
		m_dragging = false;
		if ( GraphTreeNode* node = std::exchange( m_pressed, nullptr ) ) {
			postSelect( ui, { node } );
		}
	}

	if ( event.focused && event.clicked < 0 && current >= 0 && current < count ) {
		if ( current != before ) { // by the keyboard
			m_current = m_rows[current].node;
			if ( shift ) {
				postSelect( ui, rangeTo( current ) );
			}
			else{
				m_anchor = m_current;
				postSelect( ui, { m_current } );
			}
		}
		GraphTreeNode* node = m_rows[current].node;
		const auto go = [&]( GraphTreeNode* target ){
			const int row = rowOf( target );
			if ( row >= 0 ) {
				m_current = m_anchor = target;
				postSelect( ui, { target } );
				ui::listScrollTo( ui, name, row, rowHeight );
			}
		};
		if ( ui.keyPressed( { ui::KeyRight } ) ) {
			if ( !node->m_expanded && !node->empty() ) {
				setExpanded( node, true );
			}
			else if ( current + 1 < count && m_rows[current + 1].depth > m_rows[current].depth ) {
				go( m_rows[current + 1].node );
			}
		}
		if ( ui.keyPressed( { ui::KeyLeft } ) ) {
			if ( node->m_expanded && !node->empty() ) {
				setExpanded( node, false );
			}
			else{
				go( node->m_parent );
			}
		}
	}
}

void EntityList::buildFilter( ui::Ui& ui, ui::Rect rect ){
	const int size = rect.h;
	mu_layout_set_next( &ui.mu(), ui::cutLeft( rect, size ), 0 );
	if ( ui::iconButton( ui, m_search_from_start ? "search_from_start.png" : "search.png", "toggle match mode ( start / any position )" ) ) {
		m_search_from_start ^= 1;
		m_dirty = true;
	}
	if ( !m_filter.empty() ) {
		const ui::Rect clear = ui::cutRight( rect, size );
		mu_layout_set_next( &ui.mu(), clear, 0 );
		if ( ui.onShown ) { // for scripts
			ui.onShown( "Clear filter", clear );
		}
		mu_push_id( &ui.mu(), "clear", 5 ); // the window has the same button
		if ( ui::iconButton( ui, ":close", "Clear" ) ) {
			m_filter.clear();
			m_dirty = true;
		}
		mu_pop_id( &ui.mu() );
	}
	// has the keyboard while the mouse is over it
	const ui::Id id = ui.id( "!filter" );
	const bool hovered = mu_mouse_over( &ui.mu(), rect );
	if ( hovered != std::exchange( m_filterHovered, hovered ) ) {
		if ( hovered ) {
			ui.field.focusRequest = id;
			ui.requestRedraw();
		}
		else if ( ui.mu().focus == id ) {
			mu_set_focus( &ui.mu(), 0 );
		}
	}
	const bool active = ui.field.id == id;
	if ( active && ui.mu().focus == id ) {
		for ( ui::Event& event : ui.events() )
			if ( event.type == ui::Event::KeyDown && !event.consumed && event.key.code == ui::KeyEscape ) {
				event.consumed = true;
				m_filter.clear();
				m_dirty = true;
			}
	}
	const int result = ui::textFieldRaw( ui, id, rect, m_filter, {} );
	if ( ui.onShown ) { // for scripts
		ui.onShown( "Filter field", rect );
	}
	if ( result & ui::Changed ) {
		m_dirty = true;
	}
	if ( !active && ui.field.id == id ) {
		ui.field.edit.setCursor( m_filter.size() ); // nothing was clicked
	}
}

void EntityList::build( ui::Ui& ui, const ui::Rect& rect ){
	if ( std::ranges::any_of( ui.events(), []( const ui::Event& event ){
		return event.type == ui::Event::KeyDown && !event.consumed && event.key.code == ui::KeyEscape;
	} ) ) {
		m_escaped = true;
		ui.post( [this]{ m_escaped = false; } ); // after close()
	}
	ui::Rect area = rect;
	ui::Rect bar = ui::cutBottom( area, ui.rowHeight() );
	ui::cutBottom( area, ui.px( 4 ) );
	buildTree( ui, area );
	mu_layout_set_next( &ui.mu(), ui::cutLeft( bar, bar.w / 2 ), 0 );
	if ( ui::checkbox( ui, "AutoFocus on Selection", m_autoFocus ) && m_autoFocus ) {
		ui.post( FocusAllViews );
	}
	buildFilter( ui, bar );
}

void EntityList_Construct(){
	g_EntityList = new EntityList;

	GlobalPreferenceSystem().registerPreference( "EntListSearchFromStart", BoolImportStringCaller( getEntityList().m_search_from_start ), BoolExportStringCaller( getEntityList().m_search_from_start ) );

	typedef FreeCaller<void(const Selectable&), EntityList_SelectionChanged> EntityListSelectionChangedCaller;
	GlobalSelectionSystem().addSelectionChangeCallback( EntityListSelectionChangedCaller() );
}
void EntityList_Destroy(){
	delete g_EntityList;
}
