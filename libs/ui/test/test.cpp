/// \file
/// \brief Tests of libs/ui. Drives the demo page with simulated input and renders it offscreen.
/// Usage: ui-test <data directory with trailing slash> [directory for screenshots]

#include "demo.h"

#include "stream/textstream.h"
#include "itextstream.h"

#include <array>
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
		std::vector<uint8_t> pixels = device.capture( width, height, [this]( RICmd& cmd, const gfx::Target& target ){
			const ui::Renderer::Output output{ target, { 0, 0, width, height } };
			renderer.render( cmd, { &output, 1 }, ui );
		} );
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

/// \brief Dialog with every widget that Tab reaches.
struct Form
{
	int pressed{}, cancelled{};
	bool check{}, open{ true };
	int choice = 1, option{};
	float amount = 5;
	double number = 10;
	std::string text = "abc", more = "xyz";
	std::vector<std::string> options{ "First", "Second", "Third" };
	int row = -1;

	bool build( Ui& ui ){
		for ( const Event& event : ui.events() ) // like the dialogs of the editor
			if ( event.type == Event::KeyDown && !event.consumed && ( event.key.code == KeyReturn || event.key.code == KeyEscape ) ) {
				open = false;
			}
		beginDialog( ui, "Form", 300, 300 );
		row_( ui );
		textField( ui, "!text", text );
		row_( ui );
		pressed += button( ui, "Go" );
		button( ui, "Never", false );
		checkbox( ui, "Check", check );
		radio( ui, "One", choice, 0 );
		radio( ui, "Two", choice, 1 );
		radio( ui, "Three", choice, 2 );
		slider( ui, "!slider", amount, 0, 10, "%.1f", 1 );
		combo( ui, "!combo", option, options );
		spinBox( ui, "!spin", number, { .min = 0, .max = 100 } );
		textField( ui, "!more", more );
		Rect rect = next( ui );
		list( ui, "!list", rect, 3, row, []( const ListRow& ){} );
		// from right to left, as usual
		Rect bar = next( ui );
		mu_layout_set_next( &ui.mu(), cutRight( bar, ui.px( 60 ) ), 0 );
		cancelled += button( ui, "Cancel" );
		mu_layout_set_next( &ui.mu(), cutRight( bar, ui.px( 60 ) ), 0 );
		if ( button( ui, "OK" ) ) {
			open = false;
		}
		endDialog( ui );
		return open;
	}
	static void row_( Ui& ui ){
		mu_layout_row( &ui.mu(), 1, std::array{ -1 }.data(), 0 );
	}
};

static void testNavigation( Page& page ){
	Ui& ui = page.ui;
	int shortcuts = 0;
	ui.onKey = [&]( Key, bool down ){ shortcuts += down; return true; };

	// in the main window these keys are shortcuts, also after a click on a button
	const int presses = page.demo.presses;
	page.click( "Press" );
	page.click( "Snap to grid" );
	const bool snap = page.demo.snap;
	for ( const char* key : { "Space", "Tab", "Shift+Tab", "Down", "Return" } )
		page.key( key );
	CHECK( shortcuts == 5 && page.demo.presses == presses + 1 && page.demo.snap == snap );
	CHECK( ui.mu().focus == 0 );

	Form form;
	const auto keys = [&]( const char* text, int count = 1 ){
		for ( int i = 0; i < count; ++i )
			page.key( text );
	};
	page.script = {
		[&]{
			keys( "Tab" );
			page.type( "typed" );
			CHECK( form.text == "typed" );
			keys( "Tab" );
			keys( "Space" );
			keys( "Return" ); // presses the button and doesn't close the dialog
			CHECK( form.pressed == 2 && form.open );
			page.capture( "navigation" );
			keys( "Tab" ); // not to the disabled one
			keys( "Space" );
			CHECK( form.check );
			keys( "Tab" ); // to the chosen radio button
			keys( "Down" );
			CHECK( form.choice == 2 );
			keys( "Down" );
			CHECK( form.choice == 2 );
			keys( "Up", 2 );
			CHECK( form.choice == 0 );
			keys( "Tab" );
			keys( "Right" );
			CHECK( form.amount == 6 );
			keys( "Down", 2 );
			CHECK( form.amount == 4 );
			keys( "End" );
			CHECK( form.amount == 10 );
		},
		[&]{
			keys( "Tab" );
			keys( "Down" );
			CHECK( form.option == 1 && !page.visible( "Third" ) );
			keys( "Space" );
			CHECK( page.visible( "Third" ) );
			page.capture( "navigation-combo" );
			keys( "Down" );
			CHECK( form.option == 1 );
			keys( "Return" );
			CHECK( form.option == 2 && !page.visible( "First" ) && form.open );
			keys( "Space" );
			keys( "Up" );
			keys( "Esc" ); // only the list
			CHECK( form.option == 2 && !page.visible( "First" ) && form.open );
			keys( "Home" );
			CHECK( form.option == 0 );
			keys( "Tab" );
			keys( "Up" );
			CHECK( form.number == 11 );
			keys( "Tab" );
			page.type( "last" );
			CHECK( form.more == "last" );
			keys( "Tab" );
			keys( "Down" );
			CHECK( form.row == 0 );
			keys( "Tab", 2 ); // over OK, which is built after it
			keys( "Space" );
			CHECK( form.cancelled == 1 );
			keys( "Tab" ); // around
			page.type( "again" );
			CHECK( form.text == "again" );
			keys( "Shift+Tab", 3 );
			CHECK( form.row == 0 );
			keys( "Up" );
			keys( "Shift+Tab" );
			page.type( "back" );
			CHECK( form.more == "back" );
		},
		[&]{ // everything in one frame
			for ( const char* key : { "Tab", "Tab", "Tab", "Space", "Tab", "Tab" } )
			{
				Event event;
				event.type = Event::KeyDown;
				event.key = Key::fromString( key );
				ui.push( event );
				if ( event.key.code == KeySpace ) {
					event.type = Event::Text;
					event.text = " ";
					ui.push( event );
				}
			}
			page.update();
			CHECK( form.text == "again" && form.pressed == 2 && form.cancelled == 2 );
			CHECK( ui.mu().focus != 0 );
		},
		[&]{ // a click goes on from there
			page.click( "Go" );
			CHECK( form.pressed == 3 );
			CHECK( !ui.focused( ui.mu().focus ) );
			keys( "Space" );
			CHECK( form.pressed == 4 );
			page.click( "Check" );
			keys( "Tab" );
			keys( "Down" );
			CHECK( form.choice == 1 );
			keys( "Return" ); // only buttons use it
			CHECK( !form.open );
		},
	};
	ui.runModal( [&]{ return form.build( ui ); } );
	CHECK( page.script.empty() && shortcuts == 5 );

	// buttons of a message box
	const char* const buttons[] = { "Yes", "No" };
	page.script = { [&]{ keys( "Right" ); keys( "Return" ); } };
	CHECK( messageBox( ui, "Question", "Which?", buttons ) == 1 );
	page.script = { [&]{ keys( "Space" ); } };
	CHECK( messageBox( ui, "Question", "Which?", buttons ) == 0 );
	page.script = { [&]{ keys( "Return" ); } };
	CHECK( messageBox( ui, "Question", "Which?", buttons ) == 0 );

	// size of a dialog
	Rect size{};
	const auto corner = [&]( int dx, int dy ){
		const int x = size.x + size.w - 3, y = size.y + size.h - 3;
		page.mouse( Event::MouseMove, x, y );
		page.mouse( Event::MouseDown, x, y );
		page.mouse( Event::MouseMove, x + dx, y + dy );
		page.mouse( Event::MouseUp, x + dx, y + dy );
		page.update();
	};
	page.script = {
		[&]{ CHECK( size.w == 300 && size.h == 200 ); corner( 50, 30 ); },
		[&]{ CHECK( size.w == 350 && size.h == 230 ); corner( -300, -300 ); },
		[&]{ CHECK( size.w == 240 && size.h == 160 ); keys( "Esc" ); },
	};
	ui.runModal( [&]{
		bool open = true;
		for ( const Event& event : ui.events() )
			open &= event.type != Event::KeyDown;
		beginDialog( ui, "Resizable", 300, 200, true );
		size = mu_get_current_container( &ui.mu() )->rect;
		endDialog( ui );
		return open;
	} );

	// addresses
	std::string opened;
	ui.openLink = [&]( const std::string& address ){ opened = address; };
	page.script = {
		[&]{ page.capture( "links" ); page.click( "http://example.com/a" ); CHECK( opened == "http://example.com/a" ); },
		[&]{ page.click( "me@example.com" ); CHECK( opened == "mailto:me@example.com" ); keys( "Esc" ); },
	};
	messageBox( ui, "About", "Plugin by somebody (me@example.com)\nSee http://example.com/a.", buttons );
	ui.openLink = nullptr;
	ui.onKey = nullptr;
}

static void testSpinBox( Page& page ){
	Demo& demo = page.demo;
	Ui& ui = page.ui;
	uint64_t now = 1000;
	ui.clock = [&]{ return now; };
	demo.spin = 100;
	page.update();
	const Rect value = page.find( "100" );
	const Rect view = page.find( "Amount" );
	const int x = page.width * demo.columns - 14; // arrow at the right edge of the page
	page.mouse( Event::MouseMove, x, value.y );
	page.mouse( Event::MouseDown, x, value.y );
	page.update();
	CHECK( demo.spin == 101 && ui.animating() );
	for ( int i = 0; i < 20; ++i ) // time counts, not frames
		page.update();
	CHECK( demo.spin == 101 );
	now += 499;
	page.update();
	CHECK( demo.spin == 101 );
	now += 1;
	page.update();
	CHECK( demo.spin == 102 );
	for ( int i = 0; i < 30; ++i )
	{
		now += 25;
		page.update();
	}
	CHECK( demo.spin == 112 );
	page.mouse( Event::MouseUp, x, value.y );
	page.update();
	now += 1000;
	page.update();
	CHECK( demo.spin == 112 && !ui.animating() );

	// the wheel works without a click
	const auto wheel = [&]( float notches ){
		Event event;
		event.type = Event::Wheel;
		event.wheel = notches;
		ui.push( event );
		page.update();
	};
	page.move( value.x + 5, value.y );
	wheel( 1 );
	CHECK( demo.spin == 113 );
	for ( int i = 0; i < 4; ++i )
		wheel( -.5f );
	CHECK( demo.spin == 111 );
	// but not if it scrolls the page
	const int height = std::exchange( page.height, 340 );
	page.update();
	const Rect small = page.find( "111" );
	CHECK( small.w != 0 );
	page.move( small.x + 5, small.y );
	wheel( -1 );
	CHECK( demo.spin == 111 && page.find( "111" ).y < small.y );
	page.click( "111" );
	const int y = page.find( "111" ).y;
	page.move( small.x + 5, y + 3 );
	wheel( -1 );
	CHECK( demo.spin == 110 && page.find( "110" ).y == y );
	page.key( "Esc" );
	page.move( small.x + 5, view.y );
	wheel( 100 );
	page.height = height;
	page.update();
	ui.clock = nullptr;
}

static void testFieldMenu( Page& page ){
	Demo& demo = page.demo;
	Ui& ui = page.ui;
	const auto menu = [&]{
		const Rect rect = page.find( demo.other.c_str() );
		page.mouse( Event::MouseMove, rect.x + 3, rect.y + 3 );
		page.mouse( Event::MouseDown, rect.x + 3, rect.y + 3, 1, MouseRight );
		page.mouse( Event::MouseUp, rect.x + 3, rect.y + 3, 1, MouseRight );
		page.update();
	};
	demo.other = "one two";
	ui.clipboard.set( "" );
	page.update();
	page.click( "one two" );
	page.key( "Home" );
	for ( int i = 0; i < 3; ++i )
		page.key( "Shift+Right" );
	menu();
	CHECK( page.visible( "Select All" ) && ui.field.edit.selected() == "one" );
	page.capture( "field-menu" );
	page.click( "Paste" ); // disabled: nothing to paste
	page.click( "Undo" );
	CHECK( page.visible( "Select All" ) && demo.other == "one two" );
	page.click( "Cut" );
	CHECK( !page.visible( "Select All" ) && demo.other == " two" && ui.clipboard.get() == "one" );
	page.type( "1" ); // it still has the keyboard
	CHECK( demo.other == "1 two" );
	menu();
	page.click( "Select All" );
	CHECK( ui.field.edit.selected() == "1 two" );
	menu();
	page.click( "Paste" );
	CHECK( demo.other == "one" );
	menu();
	page.click( "Undo" );
	CHECK( demo.other == "1 two" );
	menu();
	page.click( "Redo" );
	CHECK( demo.other == "one" );
	// by keyboard; Escape closes only the menu
	page.key( "Ctrl+A" );
	menu();
	page.key( "Esc" );
	CHECK( !page.visible( "Select All" ) && ui.field.id != 0 );
	menu();
	page.key( "Down" ); // Undo
	page.key( "Down" ); // Cut, as there is nothing to redo
	page.key( "Return" );
	CHECK( demo.other.empty() && ui.field.id != 0 );
	page.key( "Esc" );

	// Alt with a key is a shortcut, unless it types something or moves the cursor
	std::string keys;
	ui.onKey = [&]( Key key, bool down ){ keys += down ? key.toString() + ' ' : ""; return true; };
	demo.other = "one two";
	page.update();
	page.click( "one two" );
	page.key( "End" );
	for ( const char* key : { "Alt+D", "Alt+Left", "Alt+Up", "Alt+Backspace", "Alt+Return", "Q", "Ctrl+D" } )
		page.key( key );
	Event event;
	event.type = Event::KeyDown;
	event.key = Key::fromString( "Alt+S" );
	ui.push( event );
	page.type( "x" );
	CHECK( keys == "Alt+D Alt+Return Ctrl+D " );
	CHECK( demo.other == "xtwo" );
	page.key( "Esc" );
	ui.onKey = nullptr;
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
	page.click( group.x - 8, group.y + 5 );
	page.click( "model3.md3" );
	page.key( "Left" ); // to the parent
	CHECK( demo.treeRow == 0 && page.visible( "model3.md3" ) );
	page.key( "Left" );
	CHECK( !page.visible( "model3.md3" ) );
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
		testNavigation( page );
		testSpinBox( page );
		testFieldMenu( page );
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
