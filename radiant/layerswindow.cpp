/*
   Copyright (C) 1999-2006 Id Software, Inc. and contributors.
   For a list of contributors, see the accompanying CONTRIBUTORS file.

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

#include "layerswindow.h"

#include "layers.h"
#include "map.h"
#include "ientity.h"
#include "generic/callback.h"
#include "signal/signal.h"
#include "gtkmisc.h"
#include "gtkdlgs.h"
#include "panel.h"
#include "browserwidgets.h"
#include "shell/shell.h"

#include <chrono>
#include <set>

/*
	?todo operator[] range check // checked during loading
	layer color
	restrict " in the name, empty name
	'move to layer' context menu on keybind
? tree 'move to layer' menu
	def line format extensible
? extensibility with new root keywords
	handle paste, clone, map import
	new layer = make current
	hide recursively
	always nullptr layer for group ents node
	hide/show group entity nodes automatically
	don't select hidden nodes
	non locked 0 layer //may be confusing for user when falling back to default layer in operations, it's implicitly 1st in the list//?write 0 layer for future
? feedback which layers are selected //highlight tree items
? feedback items count in a layer
? undo
	button to add a layer
	buttons to hide/show all layers
? tree item highlight is torn with 'default' theme in windows
*/

class LayerAssignVisitor : public SelectionSystem::Visitor
{
	Layer *m_layer;
public:
	LayerAssignVisitor( Layer *layer ) : m_layer( layer ){
	}
	void visit( scene::Instance& instance ) const override {
		scene::Node& node = instance.path().top().get();
		if( Entity *entity = Node_getEntity( node ); entity != nullptr && string_equal( entity->getClassName(), "misc_prefab" ) )
			Prefab_SetLayerCascade( node, m_layer );
		else if( entity == nullptr || !entity->isContainer() )
			node.m_layer = m_layer;
	}
};

class LayerCollectVisitor : public SelectionSystem::Visitor
{
	std::vector<Layer*>& m_layers;
public:
	LayerCollectVisitor( std::vector<Layer*>& layers ) : m_layers( layers ){
	}
	void visit( scene::Instance& instance ) const override {
		Layer *layer = instance.path().top().get().m_layer;
		if( layer != nullptr && std::ranges::find( m_layers, layer ) == m_layers.cend() )
			m_layers.push_back( layer );
	}
};

class LayerHideWalker : public scene::Graph::Walker
{
	const std::vector<Layer*>& m_layers;
public:
	LayerHideWalker( const std::vector<Layer*>& layers ) : m_layers( layers ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		scene::Node& node = path.top().get();
		if( std::ranges::find( m_layers, node.m_layer ) != m_layers.cend() ){
			node.enable( scene::Node::eLayerHidden );
			if( Selectable* selectable = Instance_getSelectable( instance ) )
				selectable->setSelected( false );
		}
		return true;
	}
	void post( const scene::Path& path, scene::Instance& instance ) const override {
		scene::Node& node = path.top().get();
		if( Node_isEntity( node ) ) // hide group entity labels, when their content is entirely hidden
			if( scene::Traversable* traversable = Node_getTraversable( node ) )
				if( Traversable_all_of_children( traversable, []( const scene::Node& node ){ return node.excluded( scene::Node::eLayerHidden ); } ) )
					node.enable( scene::Node::eLayerHidden );
	}
};
class LayerShowWalker : public scene::Graph::Walker
{
	const std::vector<Layer*>& m_layers;
public:
	LayerShowWalker( const std::vector<Layer*>& layers ) : m_layers( layers ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		scene::Node& node = path.top().get();
		if( std::ranges::find( m_layers, node.m_layer ) != m_layers.cend() ){
			node.disable( scene::Node::eLayerHidden );
		}
		return true;
	}
	void post( const scene::Path& path, scene::Instance& instance ) const override {
		scene::Node& node = path.top().get();
		if( Node_isEntity( node ) ) // unhide group entity labels, when their content is partially visible
			if( scene::Traversable* traversable = Node_getTraversable( node ) )
				if( Traversable_any_of_children( traversable, []( const scene::Node& node ){
				return !node.excluded( scene::Node::eLayerHidden ) && !node.isRoot(); } ) ) // also not misc_model content node
					node.disable( scene::Node::eLayerHidden );
	}
};

class LayerSelectWalker : public scene::Graph::Walker
{
	const std::vector<Layer*>& m_layers;
	const bool m_select;
public:
	LayerSelectWalker( const std::vector<Layer*>& layers, bool select ) : m_layers( layers ), m_select( select ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		scene::Node& node = path.top().get();
		if( node.visible() && std::ranges::find( m_layers, node.m_layer ) != m_layers.cend() ){
			Instance_setSelected( instance, m_select );
		}
		return true;
	}
};

class LayerDeletetWalker : public scene::Graph::Walker
{
	const std::vector<Layer*>& m_layers;
	Layer *m_currentLayer;
public:
	LayerDeletetWalker( const std::vector<Layer*>& layers, Layer *currentLayer ) : m_layers( layers ), m_currentLayer( currentLayer ){
	}
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		scene::Node& node = path.top().get();
		if( std::ranges::find( m_layers, node.m_layer ) != m_layers.cend() ){
			node.m_layer = m_currentLayer;
		}
		return true;
	}
};



Layers& layers_get(){
	return *Node_getLayers( GlobalSceneGraph().root() );
}
/// \return \p layer and all below it
std::vector<Layer*> layer_getLayers( Layer& layer ){
	std::vector<Layer*> layers{ &layer };
	layer.forEach( [&]( Layer& child ){ layers.push_back( &child ); } );
	return layers;
}
Layer::iterator layer_getIterator( Layer& layer ){
	return std::ranges::find_if( layer.m_parent->m_children, [&]( const Layer& other ){ return &other == &layer; } );
}

/// \return false if cancelled or empty
bool layer_nameDialog( std::string& name ){
	const bool accepted = ButtonDialog_run( "Layer Name", 300, 2, c_buttonsOkCancel, [&]( ui::Ui& ui ){
		ui::row( ui, { -1 } );
		ui::label( ui, "Enter layer name:" );
		ui::textField( ui, "!name", name );
	} ) == 0;
	std::erase( name, '"' ); // remove token bounds symbol
	return accepted && !name.empty();
}

void layer_new( Layer& parentLayer ){
	std::string name = "UnnamedpLayer";
	if( layer_nameDialog( name ) ){
		parentLayer.m_children.emplace_back( name.c_str(), &parentLayer );
		layers_get().m_currentLayer = &parentLayer.m_children.back();
	}
}

void layer_assignSelection( Layer *layer ){
	GlobalSelectionSystem().foreachSelected( LayerAssignVisitor( layer ) );
}


class LayersBrowser final : public Panel
{
	enum class Column
	{
		current,
		name,
		select,
		visible,
	};
	enum class DropPlace
	{
		none,
		above,
		on,
		below,
		end, // of the root
	};
	struct Row
	{
		Layer *layer;
		int depth;
	};
	std::vector<Row> m_rows; // of the current pass
	// these may point to deleted layers, so they are only compared
	std::set<const Layer*> m_hidden;
	const Layer *m_selected{};
	const Layer *m_pressed{}; // by the left mouse button; is the one that is dragged
	Column m_pressedColumn{};

	Menu m_menu;
	std::chrono::steady_clock::time_point m_scrolled; // while dragging

	void appendRows( Layer& parent, int depth ){
		for( Layer& layer : parent.m_children ){
			m_rows.push_back( { &layer, depth } );
			appendRows( layer, depth + 1 );
		}
	}
	int findRow( const Layer *layer ) const {
		const auto it = std::ranges::find( m_rows, layer, &Row::layer );
		return it == m_rows.end()? -1 : int( it - m_rows.begin() );
	}

	void setVisible( const std::vector<Layer*>& layers, bool visible ){
		for( const Layer *layer : layers )
			visible? void( m_hidden.erase( layer ) ) : void( m_hidden.insert( layer ) );

		if( visible ){
			GlobalSceneGraph().traverse( LayerShowWalker( layers ) );
		}
		else{
			GlobalSceneGraph().traverse( LayerHideWalker( layers ) );
			/* not hiding worldspawn node so that newly created brushes are visible */
			if( scene::Node* w = Map_FindWorldspawn( g_map ) )
				w->disable( scene::Node::eLayerHidden );
			if( GlobalSelectionSystem().countSelectedComponents() != 0 )
				GlobalSelectionSystem().setSelectedAllComponents( false );
		}
		SceneChangeNotify();
	}
	void setVisibleAll( bool visible ){
		std::vector<Layer*> layers;
		layers_get().forEach( [&]( Layer& layer ){ layers.push_back( &layer ); } );
		setVisible( layers, visible );
	}

	void clicked( Layer *layer, Column column, uint8_t modifiers ){
		if( column == Column::select ){
			if( modifiers == 0 || modifiers == ui::ModCtrl || modifiers == ui::ModAlt ){
				if( modifiers == 0 )
					GlobalSelectionSystem().setSelectedAll( false );
				GlobalSceneGraph().traverse( LayerSelectWalker( layer_getLayers( *layer ), modifiers != ui::ModAlt ) );
			}
			else if( modifiers == ui::ModShift ){
				layer_assignSelection( layer );
			}
		}
		else if( column == Column::visible ){
			setVisible( layer_getLayers( *layer ), m_hidden.contains( layer ) );
		}
		else if( column == Column::current ){
			layers_get().m_currentLayer = layer;
		}
	}

	void deleteLayer( Layer *layer ){
		Layers& layers = layers_get();
		const auto dels = layer_getLayers( *layer );
		// removed from the tree now, but it exists until its nodes are moved
		std::list<Layer> deleted;
		auto& siblings = layer->m_parent->m_children;
		deleted.splice( deleted.end(), siblings, layer_getIterator( *layer ) );
		// handle possible deletion of layers.m_currentLayer 1st, as it will be used as a destination later
		if( std::ranges::find( dels, layers.m_currentLayer ) != dels.cend() )
			layers.m_currentLayer = &layers.m_children.front();

		GlobalSceneGraph().traverse( LayerDeletetWalker( dels, layers.m_currentLayer ) );
		for( const Layer *del : dels )
			m_hidden.erase( del );
	}

	/// \param layer nullptr: below the tree
	void contextMenu( Layer *layer ){
		m_menu.clear();

		m_menu.addAction( "Move Selection to This Layer", [layer]{
			layer_assignSelection( layer );
		} )->enabled = layer != nullptr;

		m_menu.addAction( "New Layer", [layer]{
			layer_new( layer != nullptr? *layer : layers_get() );
		} )->icon = "plus.png";

		Action *del = m_menu.addAction( "Delete", [this, layer]{
			deleteLayer( layer );
		} );
		del->icon = "delete.png";
		del->enabled = layer != nullptr
		            && !( layer->m_parent == &layers_get() && layers_get().m_children.size() == 1 ); // trying to delete the only toplevel item

		m_menu.addAction( "Rename", [layer]{
			std::string name = layer->m_name.c_str();
			if( layer_nameDialog( name ) )
				layer->m_name = name.c_str();
		} )->enabled = layer != nullptr;

		m_menu.addAction( "Color", [layer]{
			Vector3 color( layer->m_color[ 0 ] / 255.f, layer->m_color[ 1 ] / 255.f, layer->m_color[ 2 ] / 255.f );
			if( color_dialog( color ) ){
				layer->m_color[ 0 ] = color[ 0 ] * 255;
				layer->m_color[ 1 ] = color[ 1 ] * 255;
				layer->m_color[ 2 ] = color[ 2 ] * 255;
			}
		} )->enabled = layer != nullptr;

		Menu_popup( m_menu );
	}

	static void drop( Layer *layer, Layer *target, DropPlace place ){
		Layer& parent = place == DropPlace::end? layers_get() : place == DropPlace::on? *target : *target->m_parent;
		auto before = parent.m_children.end();
		if( place == DropPlace::above || place == DropPlace::below ){
			before = layer_getIterator( *target );
			if( place == DropPlace::below )
				++before;
		}
		parent.m_children.splice( before, layer->m_parent->m_children, layer_getIterator( *layer ) );
		layer->m_parent = &parent;
	}
	/// \brief Zones of a row, like the ones of QAbstractItemView.
	DropPlace dropPlace( const ui::Ui& ui, const ui::Rect& rect, const Layer *target ) const {
		for( const Layer *layer = target; layer != nullptr; layer = layer->m_parent )
			if( layer == m_pressed ) // not into itself
				return DropPlace::none;
		const int margin = std::clamp( int( rect.h / 5.5 + .5 ), ui.px( 2 ), ui.px( 12 ) );
		const int y = ui.mouseY() - rect.y;
		return y < margin? DropPlace::above : y >= rect.h - margin? DropPlace::below : DropPlace::on;
	}
	/// \brief Scrolls while something is dragged near the edge.
	void scrollDragging( ui::Ui& ui, const ui::Rect& rect ){
		const int margin = ui.px( 16 );
		const int direction = ui.mouseY() < rect.y + margin? -1 : ui.mouseY() >= rect.y + rect.h - margin? 1 : 0;
		if( direction == 0 || !mu_mouse_over( &ui.mu(), rect ) )
			return;
		const auto now = std::chrono::steady_clock::now();
		if( now - m_scrolled > std::chrono::milliseconds( 50 ) ){
			m_scrolled = now;
			mu_get_container( &ui.mu(), "!layers" )->scroll.y += direction * ui.px( 12 ); // limited by the list
		}
		ui.requestRedraw();
	}

public:
	void mapChanged(){
		m_hidden.clear();
		m_selected = m_pressed = nullptr;
		if( Map_Valid( g_map ) ){
			Layers& layers = layers_get();
			layers.m_currentLayer = &layers.m_children.front(); // it still points to the old map after 'Save As'
		}
	}

	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		m_rows.clear();
		const bool valid = Map_Valid( g_map );
		if( valid )
			appendRows( layers_get(), 0 );

		ui::Rect area = rect;
		ui::Rect bar = ui::cutBottom( area, ui.px( 32 ) );

		const uint8_t modifiers = ui.modifiers() & ~ui::ModKeypad;
		const char* const selectIcon = modifiers == ui::ModCtrl?  "plus.png"
		                             : modifiers == ui::ModAlt?   "minus.png"
		                             : modifiers == ui::ModShift? "arrow_right.png"
		                             :                            "check_mark.png";
		const int cell = ui.px( 26 );
		const int iconSize = ui.px( 20 );
		const auto columnAt = [&]( const ui::Rect& row ){
			const int x = ui.mouseX() - row.x;
			return x < cell? Column::current : x >= row.w - cell? Column::visible : x >= row.w - cell * 2? Column::select : Column::name;
		};

		int selected = findRow( m_selected );
		int hovered = -1;
		Column hoveredColumn{};
		const bool dragging = ui.drag.active && ui.drag.type == "layer" && findRow( m_pressed ) != -1;
		DropPlace place = DropPlace::none;
		const Layer *current = valid? layers_get().m_currentLayer : nullptr;
		ui::ListEvent event;
		{
			const FieldBackground background( ui );
			event = ui::list( ui, "!layers", area, int( m_rows.size() ), selected, [&]( const ui::ListRow& row ){
				const auto& [layer, depth] = m_rows[row.index];
				if( row.index % 2 != 0 && !row.selected && !row.hovered )
					ui.drawRect( row.rect, ui.theme().fieldHover );
				ui::Rect rest = row.rect;

				const ui::Rect currentCell = ui::cutLeft( rest, cell );
				if( const auto& color = layer->m_color; color[ 0 ] != 0 || color[ 1 ] != 0 || color[ 2 ] != 0 )
					ui.drawRect( currentCell, ui::rgb( color[ 0 ], color[ 1 ], color[ 2 ] ) );
				const int size = ui.px( 16 );
				const ui::Rect box{ currentCell.x + ( cell - size ) / 2, currentCell.y + ( currentCell.h - size ) / 2, size, size };
				ui.drawRect( box, ui.theme().field );
				ui.drawBox( box, ui.theme().border );
				if( layer == current )
					ui.drawIcon( box, ":check", size, ui.theme().accent );

				ui.drawIcon( ui::cutRight( rest, cell ), m_hidden.contains( layer )? "eye_closed.png" : "eye_open.png", iconSize );
				ui.drawIcon( ui::cutRight( rest, cell ), selectIcon, iconSize );

				ui::cutLeft( rest, depth * ui.px( 14 ) + ui.px( 2 ) );
				const ui::Rect arrow = ui::cutLeft( rest, ui.px( 16 ) );
				if( !layer->m_children.empty() ) // always expanded
					ui.drawIcon( arrow, ":down", ui.px( 14 ), ui.theme().text );
				ui.drawText( rest, layer->m_name.c_str(), ui.theme().text );

				ui::dragSource( ui, row.rect, "layer", std::to_string( reinterpret_cast<uintptr_t>( layer ) ), layer->m_name.c_str() );
				if( row.hovered ){
					hovered = row.index;
					hoveredColumn = columnAt( row.rect );
					if( dragging ){
						place = dropPlace( ui, row.rect, layer );
						if( place == DropPlace::on )
							ui.drawBox( row.rect, ui.theme().accent );
						else if( place != DropPlace::none )
							ui.drawRect( { row.rect.x, place == DropPlace::above? row.rect.y : row.rect.y + row.rect.h - ui.px( 2 ), row.rect.w, ui.px( 2 ) }, ui.theme().accent );
					}
					else if( hoveredColumn == Column::current )
						ui.tooltip( "Set current layer" );
					else if( hoveredColumn == Column::select )
						ui.tooltip( "CLICK = Select\nCTRL = multiple\nALT = deselect\nSHIFT = Move to layer" );
					else if( hoveredColumn == Column::visible )
						ui.tooltip( "Toggle visibility" );
				}
			}, ui.px( 24 ) );
		}
		if( selected >= 0 && event.changed )
			m_selected = m_rows[selected].layer;
		const bool below = hovered == -1 && mu_mouse_over( &ui.mu(), area );

		if( event.clicked != -1 && event.button == ui::MouseLeft ){
			m_pressed = m_rows[event.clicked].layer;
			m_pressedColumn = hoveredColumn;
		}
		else if( valid && ui.mu().mouse_pressed == ui::MouseRight && ( event.clicked != -1 || below ) ){
			ui.post( [this, layer = event.clicked != -1? m_rows[event.clicked].layer : nullptr]{ contextMenu( layer ); } );
		}

		if( dragging ){
			scrollDragging( ui, area );
			if( below )
				place = DropPlace::end;
		}
		if( ui.mu().mouse_down == 0 && m_pressed != nullptr ){
			const int pressed = findRow( m_pressed );
			if( dragging ){
				if( place != DropPlace::none )
					ui.post( [layer = m_rows[pressed].layer, target = hovered != -1? m_rows[hovered].layer : nullptr, place]{ drop( layer, target, place ); } );
			}
			else if( pressed != -1 && pressed == hovered && m_pressedColumn == hoveredColumn ){
				ui.post( [this, layer = m_rows[pressed].layer, hoveredColumn, modifiers]{ clicked( layer, hoveredColumn, modifiers ); } );
			}
			m_pressed = nullptr;
		}

		const auto button = [&]( const char* icon, const char* tooltip ){
			ui::Rect place = ui::cutRight( bar, ui.px( 30 ) );
			mu_layout_set_next( &ui.mu(), ui::inset( place, ui.px( 3 ) ), 0 );
			return ui::iconButton( ui, icon, tooltip, false, valid );
		};
		if( button( "eye_closed.png", "Hide All Layers" ) )
			ui.post( [this]{ setVisibleAll( false ); } );
		if( button( "eye_open.png", "Show All Layers" ) )
			ui.post( [this]{ setVisibleAll( true ); } );
		if( button( "plus.png", "New Layer" ) )
			ui.post( []{ layer_new( layers_get() ); } );
	}
};

LayersBrowser g_lbro;

void LayersBrowser_mapChanged(){
	g_lbro.mapChanged();
}


void context_moveto_menu(){
	static Menu menu;
	menu.clear();
	layers_get().forEach( []( Layer& layer ){
		menu.addAction( ( std::string( "-> " ) + layer.m_name.c_str() ).c_str(), [layer = &layer]{
			layer_assignSelection( layer );
		} )->enabled = GlobalSelectionSystem().countSelected() != 0;
	} );
	Menu_popup( menu );
}

Menu* LayersBrowser_createMoveSelectionMenu( Menu* parent ){
	Menu* menu = parent->addMenu( "Move selection to layer" );
	menu->aboutToShow = [menu]{
		menu->clear();
		layers_get().forEach( [menu]( Layer& layer ){
			menu->addAction( layer.m_name.c_str(), [layer = &layer]{
				layer_assignSelection( layer );
			} );
		} );
	};
	return menu;
}

Panel* LayersBrowser_constructWindow(){
	Map_addValidCallback( g_map, FreeCaller<void(), LayersBrowser_mapChanged>() );
	return &g_lbro;
}

void LayersBrowser_destroyWindow(){
}


void Scene_ExpandSelectionToLayers(){
	std::vector<Layer*> layers;
	GlobalSelectionSystem().foreachSelected( LayerCollectVisitor( layers ) );
	for( size_t i = 0, end = layers.size(); i < end; ++i ){ // vector may be changed during loop
		layers[ i ]->forEach( [&]( Layer& layer ){
			if( std::ranges::find( layers, &layer ) == layers.cend() )
				layers.push_back( &layer );
		} );
	}
	GlobalSceneGraph().traverse( LayerSelectWalker( layers, true ) );
}

#include "commands.h"
void Layers_registerCommands(){
	GlobalCommands_insert( "ExpandSelectionToLayers", makeCallbackF( Scene_ExpandSelectionToLayers ), Accelerator( "Ctrl+Q" ) );
	GlobalCommands_insert( "LayersMenu", makeCallbackF( context_moveto_menu ), Accelerator( "Shift+Q" ) );
}

void Layers_registerShortcuts(){
	command_connect_accelerator( "LayersMenu" );
}

