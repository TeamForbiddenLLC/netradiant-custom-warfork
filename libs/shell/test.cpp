/// \file
/// \brief Tests of the shell without a window. Usage: shell-test <data directory with trailing slash>

#include "shell.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

using namespace shell;

static int g_failures, g_checks;
#define CHECK( condition ) do { ++g_checks; if ( !( condition ) ) { ++g_failures; fprintf( stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #condition ); } } while ( 0 )

static void click( ui::Ui& ui, int x, int y ){
	for ( const auto type : { ui::Event::MouseMove, ui::Event::MouseDown, ui::Event::MouseUp } )
	{
		ui::Event event;
		event.type = type;
		event.x = x;
		event.y = y;
		event.button = ui::MouseLeft;
		event.clicks = 1;
		ui.push( event );
	}
	ui.requestRedraw();
}

static void moveAway( Shell& shell ){
	ui::Event event;
	event.type = ui::Event::MouseMove;
	event.x = 390;
	event.y = 290;
	shell.ui().push( event );
	shell.ui().requestRedraw();
	shell.processEvents();
}

int main( int argc, char* argv[] ){
	if ( argc < 2 ) {
		return 1;
	}
	std::vector<int> order;
	static CallbackTimer early( [&]{ order.push_back( 0 ); } );
	early.start(); // before the shell exists

	Shell& shell = globalShell();
	if ( !shell.initOffscreen( 400, 300, 1, argv[1] ) ) {
		return 1;
	}
	ui::Ui& ui = shell.ui();
	int builds = 0, clicks = 0;
	ui::Rect button{};
	shell.setBuild( [&]{
		++builds;
		ui::beginRegion( ui, "main", ui.screen() );
		ui::row( ui, { 100 } );
		if ( ui::button( ui, "Press" ) ) {
			++clicks;
		}
		button = ui.mu().last_rect;
		ui::endRegion( ui );
	} );

	CallbackTimer repeated( [&]{ order.push_back( 1 ); }, 10, true );
	CallbackTimer stopped( [&]{ order.push_back( 2 ); }, 5 );
	CallbackTimer end( [&]{ shell.quit( 7 ); }, 55 );
	CallbackTimer restarted( [&]{ order.push_back( 3 ); }, 25 );
	repeated.start();
	stopped.start();
	stopped.stop();
	restarted.start();
	restarted.start();
	end.start();
	CHECK( repeated.active() && !stopped.active() );
	CHECK( shell.run() == 7 );
	CHECK( !end.active() && !early.active() );
	repeated.stop();
	CHECK( !order.empty() && order[0] == 0 );
	CHECK( std::count( order.begin(), order.end(), 1 ) >= 3 && std::count( order.begin(), order.end(), 1 ) <= 6 );
	CHECK( std::count( order.begin(), order.end(), 2 ) == 0 );
	CHECK( std::count( order.begin(), order.end(), 3 ) == 1 );
	CHECK( builds > 0 );

	{ // a repeating timer doesn't run again while its own callback handles events, for example of a dialog
		int depth = 0, deepest = 0, calls = 0;
		CallbackTimer nested( [&]{
			deepest = std::max( deepest, ++depth );
			if ( ++calls <= 2 ) {
				for ( const auto start = std::chrono::steady_clock::now(); std::chrono::steady_clock::now() - start < std::chrono::milliseconds( 20 ); )
					shell.processEvents();
			}
			--depth;
		}, 2, true );
		nested.start();
		for ( const auto start = std::chrono::steady_clock::now(); calls < 4 && std::chrono::steady_clock::now() - start < std::chrono::seconds( 5 ); )
			shell.processEvents();
		nested.stop();
		CHECK( deepest == 1 && calls == 4 );
	}

	{ // answers instead of file dialogs
		std::string title, path;
		size_t count = 0;
		shell.onFileDialog = [&]( const std::string& t, const std::string& p, const std::vector<FileFilter>& filters ){
			title = t;
			path = p;
			count = filters.size();
			return Shell::FileAnswer{ { "/a/b.map", "/a/c.map" }, 1 };
		};
		const std::vector<FileFilter> filters{ { "maps", "map" }, { "regions", "reg" } };
		int filter = -1;
		CHECK( shell.saveFile( "Save it", "/a/", filters, &filter ) == "/a/b.map" && filter == 1 );
		CHECK( title == "Save it" && path == "/a/" && count == 2 );
		CHECK( shell.openFiles( "Open some", "", filters, true ).size() == 2 && title == "Open some" );
		CHECK( shell.chooseFolder( "Where", "/" ) == "/a/b.map" && title == "Where" && count == 0 );
		shell.onFileDialog = {};
		CHECK( shell.saveFile( "Nobody", "", filters, &filter ).empty() && filter == -1 );
	}

	click( ui, button.x + 5, button.y + 5 );
	shell.processEvents();
	CHECK( clicks == 1 );

	// nothing is drawn while nothing changes
	for ( int i = 0; i < 5; ++i )
		shell.processEvents();
	const int before = builds;
	for ( int i = 0; i < 20; ++i )
		shell.processEvents();
	CHECK( builds == before );

	moveAway( shell );
	const std::vector<uint8_t> main = shell.capture();
	CHECK( main.size() == 400 * 300 * 4 );

	// a modal dialog blocks the interface below, and timers keep running
	int shown = 0;
	CallbackTimer clickBelow( [&]{ click( ui, button.x + 5, button.y + 5 ); }, 10 );
	CallbackTimer closing( [&]{ shown = -1; ui.requestRedraw(); }, 60 );
	std::vector<uint8_t> withDialog;
	CallbackTimer look( [&]{ withDialog = shell.capture(); }, 40 );
	clickBelow.start();
	closing.start();
	look.start();
	ui.runModal( [&]{
		ui::beginDialog( ui, "Title", 200, 100 );
		ui::label( ui, "Text" );
		ui::endDialog( ui );
		return shown >= 0;
	} );
	CHECK( clicks == 1 );
	CHECK( withDialog.size() == main.size() && withDialog != main );
	moveAway( shell );
	CHECK( shell.capture() == main );

	shell.setSize( 200, 100 );
	shell.processEvents();
	CHECK( shell.capture().size() == 200 * 100 * 4 );

	{ // extra windows are areas of the same interface
		CHECK( !shell.hasWindows() );
		shell.simulateWindows( true );
		CHECK( shell.hasWindows() );
		Shell::WindowPlace place{ 50, 30, 100, 60 };
		bool open = true;
		int inWindow = 0, inPopup = 0;
		ui::Rect area{}, inner{}, item{};
		shell.setBuild( [&]{
			ui::beginRegion( ui, "main", ui.screen() );
			ui::endRegion( ui );
			if ( !open ) {
				return;
			}
			area = shell.window( "tool", "Tool", place, {} ).area;
			mu_get_container( &ui.mu(), "!tool" )->open = 1;
			mu_get_container( &ui.mu(), "!tool" )->rect = area;
			mu_begin_window_ex( &ui.mu(), "!tool", area, MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL );
			ui::beginRegion( ui, "tool", area );
			ui::row( ui, { 80 } );
			if ( ui::button( ui, "Open" ) ) {
				++inWindow;
				ui.openPopup( "list", { area.x, area.y + area.h - 10, area.w, 10 } );
			}
			inner = ui.mu().last_rect;
			if ( ui.beginPopup( ui.id( "list" ), 150 ) ) {
				ui::row( ui, { 80 } );
				if ( ui::button( ui, "Item" ) ) {
					++inPopup;
					ui.closePopups();
				}
				item = ui.mu().last_rect;
				ui.endPopup();
			}
			ui::endRegion( ui );
			mu_end_window( &ui.mu() );
		} );
		const auto settle = [&]{
			for ( int i = 0; i < 5; ++i )
				shell.processEvents();
		};
		settle();
		CHECK( area.x == ui::Ui::c_windowSpacing && area.w == 100 && area.h == 60 );
		CHECK( shell.windowArea( "Tool" ).w == 100 && shell.windowArea( "Other" ).w == 0 );
		int x = area.x + 7, y = 8;
		shell.toMain( x, y );
		CHECK( x == 57 && y == 38 );
		CHECK( shell.placeFromMain( { 1, 2, 3, 4 } ) == ( Shell::WindowPlace{ 1, 2, 3, 4 } ) );
		const std::vector<uint8_t> pixels = shell.capture( area );
		CHECK( pixels.size() == 100 * 60 * 4 && std::ranges::any_of( pixels, [&]( uint8_t value ){ return value != pixels[0] && value != 255; } ) );

		click( ui, inner.x + 5, inner.y + 5 );
		settle();
		CHECK( inWindow == 1 && ui.popupOpen() );
		// the popup is wider than the window: it has its own one, completely on the screen
		CHECK( ui::Ui::windowAt( item.x ) > 1 );
		x = item.x;
		y = item.y;
		shell.toMain( x, y );
		CHECK( x >= 0 && x + item.w <= 200 && y >= 0 && y + item.h <= 100 );
		click( ui, item.x + 5, item.y + 5 );
		settle();
		CHECK( inPopup == 1 && !ui.popupOpen() );

		// a dialog in the main window blocks the others
		CallbackTimer below( [&]{ click( ui, inner.x + 5, inner.y + 5 ); }, 10 );
		CallbackTimer done( [&]{ shown = -1; ui.requestRedraw(); }, 40 );
		shown = 0;
		below.start();
		done.start();
		ui.runModal( [&]{
			ui::beginDialog( ui, "Title", 100, 50 );
			ui::endDialog( ui );
			return shown >= 0;
		} );
		CHECK( inWindow == 1 );
		settle();

		open = false;
		ui.requestRedraw();
		settle();
		CHECK( shell.windowArea( "Tool" ).w == 0 );
		open = true;
		ui.requestRedraw();
		settle();
		CHECK( area.x == ui::Ui::c_windowSpacing ); // the same one again
		shell.simulateWindows( false );
	}

	shell.setBuild( nullptr );
	shell.processEvents();
	shell.shutdown();
	printf( "shell-test: %d checks, %d failed\n", g_checks, g_failures );
	return g_failures != 0;
}
