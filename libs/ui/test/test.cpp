/// \file
/// \brief Tests of libs/ui. Drives the demo page with simulated input and renders it offscreen.
/// Usage: ui-test <data directory with trailing slash> [directory for screenshots]

#include "demo.h"

#include "stream/textstream.h"
#include "itextstream.h"

#include <cstdio>
#include <cstring>
#include <deque>

#if defined( __GNUC__ )
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "ui/extern/stb_image_write.h"
#if defined( __GNUC__ )
#pragma GCC diagnostic pop
#endif

using namespace ui;

class StdioOutputStream : public TextOutputStream
{
	FILE* m_file;
public:
	explicit StdioOutputStream( FILE* file ) : m_file( file ){
	}
	std::size_t write( const char* buffer, std::size_t length ) override {
		return fwrite( buffer, 1, length, m_file );
	}
};

static int g_failures, g_checks;
#define CHECK( condition ) do { ++g_checks; if ( !( condition ) ) { ++g_failures; fprintf( stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #condition ); } } while ( 0 )

static void testKeys(){
	for ( const char* text : { "Ctrl+Shift+A", "Alt+Left", "Ctrl+Alt+Shift+F12", "PgDown", "[", "Space", "Ctrl++", "Ctrl+Num++", "Num+7", "Meta+K", "Del", "Esc", "Shift+PgUp", "\\", "+" } )
		CHECK( Key::fromString( text ).toString() == text );
	CHECK( Key::fromString( "Delete" ).toString() == "Del" );
	CHECK( Key::fromString( "ctrl+z" ) == ( Key{ 'Z', ModCtrl } ) );
	CHECK( Key::fromString( "F1" ).code == KeyF1 );
	CHECK( Key::fromString( "F" ).code == 'F' );
	CHECK( !Key::fromString( "" ).valid() );
	CHECK( !Key::fromString( "Nonsense" ).valid() );
	CHECK( Key{}.toString().empty() );
}

static void testTextEdit(){
	std::string board;
	const Clipboard clipboard{ [&]{ return board; }, [&]( const std::string& text ){ board = text; } };
	TextEdit edit;
	const auto key = [&]( const char* text ){ return edit.key( Key::fromString( text ), clipboard ); };
	for ( const char* c : { "a", "\xc3\xa4", "b" } )
		edit.insert( c );
	CHECK( edit.text() == "a\xc3\xa4" "b" );
	key( "Left" );
	key( "Backspace" ); // a whole character
	CHECK( edit.text() == "ab" && edit.cursor() == 1 );
	key( "Ctrl+Z" );
	CHECK( edit.text() == "a\xc3\xa4" "b" );
	key( "Ctrl+Z" ); // typing is one step
	CHECK( edit.text().empty() );
	key( "Ctrl+Shift+Z" );
	key( "Ctrl+Y" );
	CHECK( edit.text() == "ab" );
	edit.reset( "one two three" );
	key( "End" );
	key( "Alt+Left" );
	key( "Shift+Home" );
	CHECK( edit.selected() == "one two " );
#if defined( __APPLE__ ) // to the ends of the line
	key( "End" );
	key( "Ctrl+Shift+Left" );
	CHECK( edit.selected() == "one two three" );
	key( "Ctrl+Right" );
	key( "Alt+Left" );
	key( "Ctrl+Shift+Left" );
	CHECK( edit.selected() == "one two " );
#endif
	key( "Ctrl+X" );
	CHECK( edit.text() == "three" && board == "one two " );
	key( "End" );
	key( "Ctrl+V" );
	CHECK( edit.text() == "threeone two " );
	edit.insert( "x\ny" );
	CHECK( edit.text() == "threeone two xy" ); // single line
	CHECK( !key( "Up" ) && !key( "Ctrl+S" ) );

	TextEdit lines( true );
	const auto press = [&]( const char* text ){ return lines.key( Key::fromString( text ), clipboard ); };
	lines.reset( "first line\r\n\r\nthird" );
	CHECK( lines.lineCount() == 3 && lines.line( 0 ) == "first line" && lines.line( 1 ).empty() && lines.line( 2 ) == "third" );
	press( "End" );
	press( "Down" );
	CHECK( lines.cursor() == lines.lineStart( 1 ) );
	press( "Down" ); // the column is remembered
	CHECK( lines.cursor() == lines.text().size() );
	press( "Return" );
	CHECK( lines.lineCount() == 4 );
	CHECK( lines.find( "LINE" ) && lines.selected() == "line" );
	lines.reset( "ab ab ab" );
	CHECK( lines.find( "ab" ) && lines.selectionBegin() == 0 );
	CHECK( lines.find( "ab" ) && lines.selectionBegin() == 3 );
	CHECK( lines.find( "ab", true ) && lines.selectionBegin() == 0 );
	CHECK( lines.find( "ab", true ) && lines.selectionBegin() == 6 ); // wraps
	CHECK( !lines.find( "x" ) );
}

struct Page
{
	Ui& ui;
	Demo& demo;
	gfx::Device& device;
	Renderer& renderer;
	std::string output;
	int width = 1100, height = 720;
	float scale = 1;
	int passes{};
	std::deque<std::function<void()>> script; // steps while a modal dialog is open

	void update(){
		ui.update( width, height, scale, [this]{ ++passes; demo.build(); } );
	}
	Rect find( const char* text ){
		mu_Command* command = nullptr;
		Rect result{};
		while ( mu_next_command( &ui.mu(), &command ) )
			if ( command->type == MU_COMMAND_TEXT && strcmp( command->text.str, text ) == 0 ) {
				result = { command->text.pos.x, command->text.pos.y, ui.font().width( text ), ui.font().height() };
			}
		return result;
	}
	bool visible( const char* text ){
		return find( text ).w != 0;
	}
	void mouse( Event::Type type, int x, int y, int clicks = 1, int button = MouseLeft ){
		Event event;
		event.type = type;
		event.x = x;
		event.y = y;
		event.button = button;
		event.clicks = clicks;
		ui.push( event );
	}
	void move( int x, int y ){
		mouse( Event::MouseMove, x, y );
		update();
	}
	void click( int x, int y, int clicks = 1 ){
		mouse( Event::MouseMove, x, y );
		mouse( Event::MouseDown, x, y, clicks );
		mouse( Event::MouseUp, x, y, clicks );
		update();
	}
	void click( const char* text, int dx = 0, int clicks = 1 ){
		const Rect rect = find( text );
		if ( rect.w == 0 ) {
			fprintf( stderr, "not on screen: %s\n", text );
			++g_failures;
			return;
		}
		click( rect.x + rect.w / 2 + dx, rect.y + rect.h / 2, clicks );
	}
	void drag( int x0, int y0, int x1, int y1 ){
		mouse( Event::MouseMove, x0, y0 );
		mouse( Event::MouseDown, x0, y0 );
		mouse( Event::MouseMove, ( x0 + x1 ) / 2, ( y0 + y1 ) / 2 );
		mouse( Event::MouseMove, x1, y1 );
		mouse( Event::MouseUp, x1, y1 );
		update();
	}
	void key( const char* text ){
		Event event;
		event.type = Event::KeyDown;
		event.key = Key::fromString( text );
		ui.push( event );
		event.type = Event::KeyUp;
		ui.push( event );
		update();
	}
	void type( const char* text ){
		Event event;
		event.type = Event::Text;
		event.text = text;
		ui.push( event );
		update();
	}
	std::vector<uint8_t> capture( const char* name ){
		std::vector<uint8_t> pixels = device.capture( width, height, [this]( RICmd& cmd, const gfx::Target& target ){ renderer.render( cmd, target, ui ); } );
		if ( !output.empty() ) {
			stbi_write_png( ( output + "/" + name + ".png" ).c_str(), width, height, 4, pixels.data(), width * 4 );
		}
		return pixels;
	}
};

static void testControls( Page& page ){
	Demo& demo = page.demo;
	page.update();
	const auto pixels = page.capture( "controls" );
	const auto at = [&]( int x, int y ){ return &pixels[( y * page.width + x ) * 4]; };
	CHECK( at( 2, page.height - 2 )[0] == page.ui.theme().title.r ); // status bar
	const Rect view = page.find( "Press" );
	int bright = 0;
	for ( int y = view.y; y < view.y + view.h; ++y )
		for ( int x = view.x; x < view.x + view.w; ++x )
			bright += at( x, y )[0] > 200;
	CHECK( bright > 20 ); // text is drawn

	page.click( "Press" );
	page.click( "Press" );
	CHECK( demo.presses == 2 );
	page.click( "Disabled" );
	CHECK( demo.presses == 2 );
	page.click( "Show grid" );
	CHECK( !demo.grid );
	page.click( "Edge" );
	CHECK( demo.mode == 1 );
	// pressed inside and released outside in one go
	const Rect press = page.find( "Press" );
	page.mouse( Event::MouseDown, press.x, press.y );
	page.mouse( Event::MouseUp, 5, page.height - 5 );
	page.update();
	CHECK( demo.presses == 3 );

	// slider and splitter follow the mouse to the end of the motion
	const Rect amount = page.find( "0.40" );
	page.drag( amount.x, amount.y + 4, 4000, amount.y );
	CHECK( demo.amount == 1 );
	const int before = page.ui.width() * demo.columns;
	page.drag( before, 400, before - 150, 400 );
	CHECK( std::abs( page.ui.width() * demo.columns - ( before - 150 ) ) < 8 );
	page.drag( int( page.ui.width() * demo.columns ), 400, before, 400 );
}

static void testFields( Page& page ){
	Demo& demo = page.demo;
	int shortcuts = 0;
	page.ui.onKey = [&]( Key, bool down ){ shortcuts += down; return true; };
	page.key( "Ctrl+D" );
	CHECK( shortcuts == 1 );

	page.click( "info_player_start" );
	CHECK( page.ui.field.id != 0 );
	page.key( "Ctrl+A" );
	page.type( "light" );
	CHECK( demo.name == "light" );
	CHECK( page.visible( "light_spot" ) ); // suggestion
	page.capture( "suggestions" );
	page.key( "Down" );
	page.key( "Return" );
	CHECK( demo.name == "light_spot" && page.ui.field.id == 0 );
	CHECK( demo.status == "Class light_spot" );
	CHECK( shortcuts == 1 ); // keys went to the field

	page.click( "light_spot" );
	page.key( "Ctrl+A" );
	page.type( "func" );
	page.click( "func_button" ); // with the mouse
	CHECK( demo.name == "func_button" );

	page.click( "func_button" );
	page.type( "zzz" );
	page.key( "Esc" );
	CHECK( demo.name == "func_button" );

	page.click( "func_button" );
	page.key( "Tab" ); // to the next field
	page.type( "t1" );
	CHECK( demo.other == "t1" );
	page.key( "Shift+Tab" );
	page.key( "Ctrl+A" );
	page.type( "light" );
	page.key( "Return" );
	CHECK( demo.name == "light" );

	page.click( "64" );
	page.key( "Ctrl+A" );
	page.type( "1000" );
	CHECK( demo.spin == 64 ); // not before it is finished
	page.click( "t1" ); // the focus moves to a field built later
	CHECK( demo.spin == 512 );
	page.click( "512" );
	page.key( "Down" );
	CHECK( demo.spin == 511 );
	page.click( "t1" );
	page.click( "511" ); // and to one built earlier
	CHECK( demo.other == "t1" );
	page.key( "Esc" );
	page.key( "Ctrl+D" );
	CHECK( shortcuts == 2 );
	page.ui.onKey = nullptr;
}

static void testPopups( Page& page ){
	Demo& demo = page.demo;
	page.click( "Wireframe" );
	CHECK( page.visible( "Lighting" ) );
	page.capture( "combo" );
	page.click( "Textured" );
	CHECK( demo.option == 2 && !page.visible( "Lighting" ) );
	page.click( "Textured" );
	page.click( 700, 700 );
	CHECK( !page.visible( "Lighting" ) && demo.option == 2 );

	page.click( "File" );
	CHECK( page.visible( "Open..." ) );
	const Rect recent = page.find( "Recent" );
	page.move( recent.x + 5, recent.y + 5 );
	CHECK( page.visible( "bridge.map" ) );
	page.capture( "menu" );
	page.click( "Save" ); // disabled
	page.move( recent.x + 5, recent.y + 5 );
	page.click( "bridge.map" );
	CHECK( demo.status == "bridge.map" && !page.visible( "Open..." ) );
	page.click( "File" );
	const Rect view = page.find( "View" );
	page.move( view.x + 5, view.y + 5 ); // switches menus
	CHECK( page.visible( "Theme" ) && !page.visible( "Open..." ) );
	page.key( "Esc" );
	CHECK( !page.visible( "Theme" ) );

	demo.status.clear(); // it shows the same name
	page.click( "File" );
	page.move( recent.x + 5, recent.y + 5 );
	CHECK( page.visible( "bridge.map" ) );
	page.key( "Esc" ); // the submenu stays closed until the mouse moves again
	page.update();
	CHECK( page.visible( "Open..." ) && !page.visible( "bridge.map" ) );
	page.key( "Esc" );
	CHECK( !page.visible( "Open..." ) );
}

static void testDialog( Page& page ){
	Demo& demo = page.demo;
	const int presses = demo.presses;
	page.script = {
		[&]{ page.capture( "dialog" ); },
		[&]{ // the interface below gets no input
			page.click( "Press" );
			CHECK( demo.presses == presses );
			CHECK( demo.dialog );
		},
		[&]{ page.click( "Discard" ); },
	};
	page.click( "Dialog..." );
	CHECK( !demo.dialog && demo.answer == 1 );
	page.script = { [&]{ page.key( "Esc" ); } };
	page.click( "Dialog..." );
	CHECK( demo.answer == -1 );
	page.click( "Press" );
	CHECK( demo.presses == presses + 1 );
}

static void testLists( Page& page ){
	Demo& demo = page.demo;
	page.click( "Lists" );
	page.capture( "lists" );
	page.click( "Row 5" );
	CHECK( demo.listRow == 5 );
	page.key( "Down" );
	page.key( "PgDown" );
	CHECK( demo.listRow > 20 && page.visible( ( "Row " + std::to_string( demo.listRow ) ).c_str() ) );
	page.key( "End" );
	CHECK( demo.listRow == 99999 && page.visible( "Row 99999" ) );
	page.key( "Home" );
	CHECK( demo.listRow == 0 && page.visible( "Row 0" ) );
	const Rect row = page.find( "Row 3" );
	Event wheel;
	wheel.type = Event::Wheel;
	wheel.wheel = -3;
	page.move( row.x, row.y );
	page.ui.push( wheel );
	page.update();
	CHECK( !page.visible( "Row 0" ) );

	CHECK( !page.visible( "model1.md3" ) );
	const Rect group = page.find( "models/group0" );
	page.click( group.x - 8, group.y + 5 );
	CHECK( page.visible( "model1.md3" ) );
	page.key( "Left" );
	CHECK( !page.visible( "model1.md3" ) );
	page.click( "models/group1", 0, 2 );
	CHECK( page.visible( "model11.md3" ) );

	const int width = demo.tableColumns[0].width;
	const Rect id = page.find( "Id" );
	page.drag( id.x - 5, id.y + 5, id.x + 35, id.y + 5 );
	CHECK( std::abs( demo.tableColumns[0].width - width - 40 ) < 4 );
	CHECK( !page.visible( "Origin" ) ); // too wide: scroll sideways
	Event sideways;
	sideways.type = Event::Wheel;
	sideways.wheelX = 5;
	page.move( id.x, id.y + 100 );
	page.ui.push( sideways );
	page.update();
	page.click( "Origin" );
	CHECK( demo.sorted == 2 );
	page.click( "8 0 64" );
	CHECK( demo.tableRow == 1 );
	page.capture( "lists2" );
}

static void testImages( Page& page ){
	Demo& demo = page.demo;
	page.click( "Images" );
	page.capture( "images" );
	page.click( "wall_3" );
	CHECK( demo.tile == 3 );
	const Rect tile = page.find( "wall_5" );
	page.drag( tile.x, tile.y - 30, 950, 200 );
	CHECK( demo.dropped == "wall_5" && demo.tile == 5 );
	page.click( 950, 200 );
	CHECK( demo.status.rfind( "View clicked", 0 ) == 0 );
	const auto pixels = page.capture( "view" );
	const uint8_t* pixel = &pixels[( 180 * page.width + 950 ) * 4];
	CHECK( pixel[0] == 200 || pixel[0] == 40 + 5 * 16 ); // the texture

	// a second button outside of the view doesn't end the capture of the mouse
	const int releases = demo.viewReleases;
	const auto button = [&page]( Event::Type type, int x, int y, int button ){
		Event event;
		event.type = type;
		event.x = x;
		event.y = y;
		event.button = button;
		event.clicks = 1;
		page.ui.push( event );
		page.update();
	};
	page.move( 950, 200 );
	button( Event::MouseDown, 950, 200, MouseLeft );
	page.move( 300, 700 );
	button( Event::MouseDown, 300, 700, MouseRight );
	button( Event::MouseUp, 300, 700, MouseRight );
	button( Event::MouseUp, 300, 700, MouseLeft );
	CHECK( demo.viewReleases == releases + 2 );
}

static void testEditor( Page& page ){
	Demo& demo = page.demo;
	page.click( "Text" );
	const std::string original = demo.editor.edit.text();
	page.click( 200, 200 );
	page.key( "Ctrl+Home" );
	page.type( "// shader" );
	page.key( "Return" );
	CHECK( demo.editor.edit.line( 0 ) == "// shader" );
	page.key( "Ctrl+F" );
	page.type( "LIGHTMAP" );
	page.key( "Return" );
	CHECK( demo.editor.edit.selected() == "lightmap" );
	page.capture( "editor" );
	page.type( "x" );
	CHECK( demo.editor.edit.text().find( "map $x" ) != std::string::npos );
	for ( int i = 0; i < 5; ++i )
		page.key( "Ctrl+Z" );
	CHECK( demo.editor.edit.text() == original );
	page.key( "Ctrl+A" );
	page.key( "Ctrl+C" );
	page.key( "Ctrl+End" );
	page.key( "Ctrl+V" );
	CHECK( demo.editor.edit.text() == original + original );

	// colours of overlapping parts, only asked for visible lines
	int highlighted = 0;
	demo.editor.edit.reset( "one two three\n" + std::string( 1000, '\n' ) );
	demo.editor.highlight = [&]( int line, std::vector<Editor::Span>& spans ){
		++highlighted;
		if ( line == 0 ) {
			spans.push_back( { 0, 7, rgb( 255, 0, 0 ) } );
			spans.push_back( { 4, 7, rgb( 0, 255, 0 ), rgb( 0, 0, 255 ) } );
		}
	};
	page.passes = 0;
	page.key( "Ctrl+Home" );
	CHECK( page.passes > 0 && highlighted > 0 && highlighted < page.passes * 100 );
	const auto colour = [&]( const char* text ){
		mu_Command* command = nullptr;
		while ( mu_next_command( &page.ui.mu(), &command ) )
			if ( command->type == MU_COMMAND_TEXT && strcmp( command->text.str, text ) == 0 ) {
				return command->text.color;
			}
		return Color{};
	};
	CHECK( colour( "one " ).r == 255 && colour( "one " ).g == 0 );
	CHECK( colour( "two" ).g == 255 && colour( "two" ).r == 0 );
	CHECK( colour( " three" ).r == page.ui.theme().text.r && colour( " three" ).a != 0 );

	// the wheel with Ctrl changes the size of the text and doesn't scroll
	const int lineHeight = demo.editor.cursor.h, top = demo.editor.cursor.y;
	const auto wheel = [&]( float notches, uint8_t mods ){
		Event event;
		event.type = Event::Wheel;
		event.key.mods = mods;
		event.x = event.y = 200;
		event.wheel = notches;
		page.ui.push( event );
		page.update();
	};
	page.move( 200, 200 );
	wheel( 5, ModCtrl );
	CHECK( demo.editor.fontSize == 20 && demo.editor.cursor.h == lineHeight + 5 && demo.editor.cursor.y == top );
	page.capture( "editor-zoomed" );
	wheel( -5, ModCtrl );
	CHECK( demo.editor.fontSize == 15 && demo.editor.cursor.h == lineHeight );
	wheel( -2, 0 );
	CHECK( demo.editor.fontSize == 15 && demo.editor.cursor.y < top );
	demo.editor.highlight = {};
	demo.editor.edit.reset( original );
}

static void testAppearance( Page& page ){
	page.click( "Controls" );
	page.ui.setTheme( Theme::light() );
	page.scale = 2;
	page.width *= 2;
	page.height *= 2;
	page.update();
	page.capture( "light_2x" );
	page.click( "Edge" );
	CHECK( page.demo.mode == 1 );
	const int passes = page.passes;
	page.update();
	CHECK( page.passes - passes <= 2 ); // settles
	CHECK( !page.ui.takeRedraw() );
}

int main( int argc, char* argv[] ){
	StdioOutputStream out( stdout ), err( stderr );
	GlobalOutputStream::instance().setOutputStream( out );
	GlobalWarningStream::instance().setOutputStream( err );
	GlobalErrorStream::instance().setOutputStream( err );
	if ( argc < 2 ) {
		fprintf( stderr, "usage: %s <data directory with trailing slash> [directory for screenshots]\n", argv[0] );
		return 1;
	}
	testKeys();
	testTextEdit();

	gfx::Device device;
	Renderer renderer;
	Ui ui;
	const std::string data = argv[1];
	if ( !device.init( "ui-test" ) || !renderer.init( device, data + "shaders/" ) || !ui.init( data ) ) {
		return 1;
	}
	std::string board;
	ui.clipboard = { [&]{ return board; }, [&]( const std::string& text ){ board = text; } };
	{
		Demo demo( ui, renderer );
		Page page{ ui, demo, device, renderer, argc > 2 ? argv[2] : "" };
		int pumped = 0;
		ui.pump = [&]{
			page.update();
			if ( !page.script.empty() ) {
				const auto step = page.script.front();
				page.script.pop_front();
				step();
			}
			else if ( ++pumped > 100 ) {
				fprintf( stderr, "a dialog does not close\n" );
				exit( 1 );
			}
		};
		testControls( page );
		testFields( page );
		testPopups( page );
		testDialog( page );
		testLists( page );
		testImages( page );
		testEditor( page );
		testAppearance( page );
	}
	renderer.shutdown();
	device.shutdown();
	printf( "ui-test: %d checks, %d failed\n", g_checks, g_failures );
	return g_failures != 0;
}
