/// \file
/// \brief Tests of the shell without a window. Usage: shell-test <data directory with trailing slash>

#include "shell.h"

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

	shell.setBuild( nullptr );
	shell.processEvents();
	shell.shutdown();
	printf( "shell-test: %d checks, %d failed\n", g_checks, g_failures );
	return g_failures != 0;
}
