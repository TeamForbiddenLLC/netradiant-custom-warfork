#include "demo.h"

using namespace ui;

Demo::Demo( Ui& ui, Renderer& renderer ) : ui( ui ), renderer( renderer ){
	for ( int t = 0; t < 12; ++t )
	{
		std::vector<uint8_t> pixels( 64 * 64 * 4 );
		for ( int i = 0; i < 64 * 64; ++i )
		{
			const int x = i % 64, y = i / 64;
			const bool light = ( ( x >> 3 ) + ( y >> 3 ) ) & 1;
			pixels[i * 4] = light ? 200 : 40 + t * 16;
			pixels[i * 4 + 1] = light ? 120 + t * 10 : 60;
			pixels[i * 4 + 2] = uint8_t( x * 2 + y );
			pixels[i * 4 + 3] = 255;
		}
		textures.push_back( renderer.createTexture( 64, 64, pixels.data() ) );
	}
	editor.edit.reset( "textures/demo/wall\n{\n\tqer_editorimage textures/demo/wall.tga\n\tsurfaceparm nomarks\n\t{\n\t\tmap $lightmap\n\t\trgbGen identity\n\t}\n}\n" );
}

void Demo::menus( Rect& area ){
	beginMenuBar( ui, cutTop( area, ui.px( 26 ) ) );
	if ( beginMenu( ui, "File" ) ) {
		if ( menuItem( ui, "Open...", { .shortcut = Key::fromString( "Ctrl+O" ), .icon = "file_open.svg" } ) && openFile ) {
			ui.post( openFile );
		}
		menuItem( ui, "Save", { .shortcut = Key::fromString( "Ctrl+S" ), .enabled = false } );
		if ( beginMenu( ui, "Recent" ) ) {
			for ( const char* map : { "arena.map", "bridge.map", "canyon.map" } )
				if ( menuItem( ui, map ) ) {
					status = map;
				}
			endMenu( ui );
		}
		menuSeparator( ui );
		if ( menuItem( ui, "Quit", { .shortcut = Key::fromString( "Ctrl+Q" ) } ) && quit ) {
			ui.post( quit );
		}
		endMenu( ui );
	}
	if ( beginMenu( ui, "View" ) ) {
		if ( menuItem( ui, "Show grid", { .shortcut = Key::fromString( "0" ), .checked = &grid } ) ) {
			grid = !grid;
		}
		if ( beginMenu( ui, "Theme" ) ) {
			const char* const names[] = { "Dark", "Darker", "Light" };
			for ( int i = 0; i < 3; ++i )
			{
				const bool current = theme == i;
				if ( menuItem( ui, names[i], { .checked = &current } ) ) {
					theme = i;
					ui.setTheme( i == 0 ? Theme::dark() : i == 1 ? Theme::darker() : Theme::light() );
				}
			}
			endMenu( ui );
		}
		endMenu( ui );
	}
	endMenuBar( ui );
}

void Demo::controls(){
	heading( ui, "Buttons" );
	row( ui, { ui.px( 90 ), ui.px( 90 ), ui.px( 130 ) } );
	if ( button( ui, "Press" ) ) {
		status = "Pressed " + std::to_string( ++presses );
	}
	button( ui, "Disabled", false );
	if ( button( ui, "Dialog..." ) ) {
		ui.post( [this]{
			const char* const buttons[] = { "Save", "Discard", "Cancel" };
			dialog = true;
			answer = messageBox( ui, "Unsaved changes", "The map has been modified. Do you want to save it before closing? This text is long enough to be wrapped.", buttons );
			dialog = false;
			status = "Answer " + std::to_string( answer );
		} );
	}
	row( ui, { ui.px( 110 ), ui.px( 130 ), ui.px( 80 ), ui.px( 80 ) } );
	checkbox( ui, "Show grid", grid );
	checkbox( ui, "Snap to grid", snap );
	radio( ui, "Vertex", mode, 0 );
	radio( ui, "Edge", mode, 1 );
	heading( ui, "Values" );
	const int labels = ui.px( 90 );
	row( ui, { labels, -1 } );
	label( ui, "Amount" );
	slider( ui, "amount", amount, 0, 1 );
	label( ui, "Grid size" );
	spinBox( ui, "spin", spin, { .min = 1, .max = 512 } );
	label( ui, "Class" );
	if ( textField( ui, "class", name, { .placeholder = "class name", .suggestions = classes } ) & Submitted ) {
		status = "Class " + name;
	}
	label( ui, "Target" );
	textField( ui, "target", other, { .placeholder = "none" } );
	label( ui, "Render mode" );
	combo( ui, "mode", option, options );
	row( ui, { labels, -1 }, ui.px( 110 ) );
	label( ui, "Colour" );
	colourPicker( ui, "colour", colour );
}

void Demo::lists( Rect area ){
	const Rect left = inset( cutLeft( area, area.w / 3 ), 2 );
	list( ui, "long list", left, 100000, listRow, [&]( const ListRow& row ){
		ui.drawText( { row.rect.x + ui.px( 6 ), row.rect.y, row.rect.w, row.rect.h }, "Row " + std::to_string( row.index ), ui.theme().text );
	} );
	const Rect middle = inset( cutLeft( area, area.w / 2 ), 2 );
	// every tenth row is a folder with 9 children
	std::vector<int> rows;
	for ( int i = 0; i < 200; ++i )
		if ( i % 10 == 0 || expanded[i / 10 * 10] ) {
			rows.push_back( i );
		}
	const TreeEvent event = tree( ui, "tree", middle, int( rows.size() ), treeRow, [&]( int index ){
		const int i = rows[index];
		return i % 10 == 0 ? TreeRow{ "models/group" + std::to_string( i / 10 ), 0, true, expanded[i] } : TreeRow{ "model" + std::to_string( i ) + ".md3", 1 };
	} );
	if ( event.toggled >= 0 ) {
		expanded[rows[event.toggled]] = !expanded[rows[event.toggled]];
		ui.requestRedraw();
	}
	table( ui, "table", inset( area, 2 ), tableColumns, 500, tableRow, [&]( int row, int column ){
		return column == 0 ? classes[row % classes.size()] : column == 1 ? std::to_string( row ) : std::to_string( row * 8 ) + " 0 64";
	}, &sorted );
}

void Demo::images( Rect area ){
	beginRegion( ui, "tiles", area );
	const int size = ui.px( 84 );
	const int perRow = std::max( 1, area.w / ( size + ui.style().spacing ) );
	for ( int i = 0; i < int( textures.size() ); ++i )
	{
		if ( i % perRow == 0 ) {
			std::vector<int> widths( std::min( perRow, 16 ), size );
			mu_layout_row( &ui.mu(), int( widths.size() ), widths.data(), size + ui.px( 14 ) );
		}
		const std::string label = "wall_" + std::to_string( i );
		if ( imageTile( ui, label, textures[i], tile == i ) ) {
			tile = i;
		}
		dragSource( ui, ui.mu().last_rect, "texture", label, label );
	}
	endRegion( ui );
}

void Demo::build(){
	Rect area = ui.screen();
	menus( area );
	Rect statusBar = cutBottom( area, ui.px( 24 ) );
	ui.drawRect( statusBar, ui.theme().title );
	ui.drawText( inset( statusBar, ui.px( 3 ) ), status, ui.theme().text );

	Rect toolbar = cutTop( area, ui.px( 36 ) );
	beginRegion( ui, "toolbar", toolbar, false );
	const int size = ui.px( 28 );
	row( ui, { size, size, size, size, size } );
	int index = 0;
	for ( const char* icon : { "brush_flip_hor.svg", "brush_rotate_clock.svg", "csgtool_pull.svg", "select_mousetransform.svg" } )
	{
		if ( iconButton( ui, icon, icon, mode == index ) ) {
			mode = index;
		}
		++index;
	}
	iconButton( ui, "copy.svg", "Copy", false, false );
	endRegion( ui );

	const Split split = splitter( ui, "columns", area, true, columns );
	const Split right = splitter( ui, "rows", split.second, false, rows );
	Rect left = split.first;
	const char* const names[] = { "Controls", "Lists", "Images", "Text" };
	mu_layout_set_next( &ui.mu(), cutTop( left, ui.px( 28 ) ), 0 );
	switch ( tabs( ui, "pages", names, tab ) )
	{
	case 0:
		beginRegion( ui, "controls", left );
		controls();
		endRegion( ui );
		break;
	case 1:
		lists( left );
		break;
	case 2:
		images( left );
		break;
	case 3:
		textEditor( ui, "shader", left, editor );
		break;
	}

	const ViewInput view = viewport( ui, "view", right.first, textures[tile] );
	for ( const Event& event : view.events )
		if ( event.type == Event::MouseDown ) {
			status = "View clicked at " + std::to_string( event.x ) + ", " + std::to_string( event.y );
		}
		else if ( event.type == Event::MouseUp ) {
			++viewReleases;
		}
	if ( dropTarget( ui, right.first, "texture", dropped ) ) {
		status = "Dropped " + dropped;
		tile = atoi( dropped.c_str() + 5 );
	}
	beginRegion( ui, "info", right.second );
	paragraph( ui, "The view above shows a texture. Drag a tile from the Images page onto it." );
	endRegion( ui );
}
