/// \file
/// \brief Drives the editor from a file, to compare builds with each other.
///
/// One command per line, '#' starts a comment. World coordinates of the 2D view are given in its two dimensions.
///   window WIDTH HEIGHT               size of the main window, in units of the interface (2 pixels)
///   views CAMERA_WIDTH CAMERA_HEIGHT XY_WIDTH XY_HEIGHT
///                                     shows only the camera and the 2D view, with these sizes in pixels, except in 'grab NAME main'
///   camera X Y Z PITCH YAW
///   view XY|XZ|YZ X Y Z SCALE         active 2D view; SCALE is device pixels per unit
///   command NAME                      command or toggle, by the name in the shortcuts list
///   drag X0 Y0 X1 Y1 [BUTTON] [MODIFIER...]    in the 2D view: left right middle, shift ctrl alt
///   click X Y [BUTTON] [MODIFIER...]
///   camclick X Y [BUTTON] [MODIFIER...]        in the camera view, as a fraction of its size
///   cam ACTION                        one event at a time, for input in the camera view. ACTION is one of
///       move|down|up X Y [BUTTON] [MODIFIER...]    place as in camclick
///       look DX DY [MODIFIER...]      motion of the frozen pointer, in units of the interface
///       wheel DX DY [MODIFIER...]     notches; positive is right and up
///       keydown|keyup KEYS
///       focus-lost                    of the window
///       expect X Y Z PITCH YAW [TOLERANCE]
///       expect-moved X Y Z DISTANCE TOLERANCE      distance of the camera from a place
///       expect-idle MILLISECONDS      fails if anything asks for a frame meanwhile
///   in VIEW ACTION                    the same in another view, by its name in the program. BUTTON may be followed by 'double'
///   key KEYS                          to the main window, e.g. Ctrl+Z
///   press [double] [beside|above] [left|middle|right] [ctrl] [shift] [alt] [#N] TEXT
///                                     mouse button on the last shown text or icon that is TEXT, or contains it. #N: on the Nth that is TEXT;
///                                     'beside' is right of it, for example the field of a label; 'above' is for fields without one
///   mouse move|down|up X Y|TEXT [BUTTON]       one event at a time, at a place in units of the interface or on the text or icon, which has no spaces
///   windows                           tool windows and floating views are no longer inside of the main window
///   type TEXT
///   expect TEXT                       fails unless this is shown
///   expect-not TEXT
///   expect-at X Y TEXT                fails unless the last text or icon that is TEXT covers this place
///   wait MILLISECONDS
///   close TITLE                       closes a tool window or the dialog
///   grab NAME [AREA]                  writes NAME.png: 'main' (default), 'camera' or 'xy'. Else fails unless AREA is shown
///   time VIEW COUNT                   draws 'camera' or 'xy' repeatedly, and prints the average time
///   answer-file PATH [FILTER]         the next file dialog returns this file, as if the filter with this index was chosen.
///                                     An existing file is searched in the directory of the script too
///   answer-box BUTTON                 the next message box is answered with this button instead of the one that changes the least.
///                                     The text of message boxes is in log.txt
///   save PATH                         writes the map
///   expect-file PATH COUNT TEXT       fails unless the file has this many lines that contain TEXT within 5 seconds
/// Paths are relative to the directory of the script's output, which is the environment variable RADIANT_SCRIPT_OUTPUT.

#include "script.h"

#include "camwindow.h"
#include "commands.h"
#include "mainframe.h"
#include "panel.h"
#include "map.h"
#include "xywindow.h"
#include "shell/shell.h"
#include "viewwidget.h"
#include "gtkutil/messagebox.h"
#include "stream/stringstream.h"


#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include "ui/extern/stb_image_write.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
std::vector<std::string> g_lines;
std::filesystem::path g_directory; ///< of the script
std::size_t g_next;
int g_failures;

shell::Shell& shell(){
	return shell::globalShell();
}

std::function<void()> g_buildViews;
int g_windowWidth, g_windowHeight;

std::string outputPath( const std::string& name ){
	const char* directory = getenv( "RADIANT_SCRIPT_OUTPUT" );
	return std::string( directory != nullptr ? directory : "." ) + "/" + name;
}

double seconds(){
	return std::chrono::duration<double>( std::chrono::steady_clock::now().time_since_epoch() ).count();
}

void processEvents( int milliseconds ){
	const double end = seconds() + milliseconds / 1000.;
	do {
		shell().processEvents();
	} while ( seconds() < end );
}

struct Shown
{
	std::string text;
	ui::Rect rect;
};

/// \brief Builds the interface and searches a text or an icon name in it.
/// \param index 0: the last one; N: the Nth that is equal
const Shown* findShown( const std::string& text, int index = 0 ){
	static std::vector<Shown> all;
	all.clear();
	ui::Ui& ui = shell().ui();
	processEvents( 0 );
	ui.onShown = []( std::string_view text, const ui::Rect& rect ){
		all.push_back( { std::string( text ), rect } );
	};
	ui.requestRedraw();
	shell().processEvents();
	ui.onShown = {};
	const Shown* found = nullptr;
	if ( index > 0 ) {
		for ( const Shown& shown : all )
			if ( shown.text == text && --index == 0 ) {
				return &shown;
			}
		return nullptr;
	}
	for ( const Shown& shown : all )
		if ( shown.text == text || ( ( found == nullptr || found->text != text ) && shown.text.find( text ) != std::string::npos ) ) {
			found = &shown;
		}
	return found;
}

ViewWidget* findView( const std::string& name ){
	return name == "camera" ? &CamWnd_getWidget( *g_pParentWnd->GetCamWnd() ) : name == "xy" ? &g_pParentWnd->ActiveXY()->GetWidget() : ViewWidget::find( name );
}

ui::Rect viewRect( const ViewWidget& view ){
	const ui::Ui& ui = shell().ui();
	return { ui.mouseX() - view.mouseX(), ui.mouseY() - view.mouseY(), view.width(), view.height() };
}

void readButton( std::istream& in, int& button, uint8_t& modifiers ){
	button = ui::MouseLeft;
	for ( std::string word; in >> word; ) {
		if ( word == "right" ) button = ui::MouseRight;
		else if ( word == "middle" ) button = ui::MouseMiddle;
		else if ( word == "shift" ) modifiers |= ui::ModShift;
		else if ( word == "ctrl" ) modifiers |= ui::ModCtrl;
		else if ( word == "alt" ) modifiers |= ui::ModAlt;
	}
}

void mouse( const ViewWidget& view, ui::Event::Type type, double x, double y, int button, uint8_t modifiers, int clicks = 1 ){
	const ui::Rect rect = viewRect( view );
	ui::Event event;
	event.type = type;
	// whole units of the interface, as the reference was made with these
	const float scale = shell().scale();
	event.x = rect.x + int( std::lround( x / scale ) * scale );
	event.y = rect.y + int( std::lround( y / scale ) * scale );
	event.button = type == ui::Event::MouseMove ? 0 : button;
	event.clicks = clicks;
	event.key.mods = modifiers;
	shell().push( event );
	processEvents( 10 );
}

struct Point
{
	double x, y;
};

Point viewPoint( float x, float y ){
	XYWnd& view = *g_pParentWnd->ActiveXY();
	const Vector3& origin = view.GetOrigin();
	const int dim1 = view.GetViewType() == YZ ? 1 : 0;
	const int dim2 = view.GetViewType() == XY ? 1 : 2;
	return { view.Width() * .5 + ( x - origin[dim1] ) * view.Scale(),
	         view.Height() * .5 - ( y - origin[dim2] ) * view.Scale() };
}

bool runCommand( const char* name ){
	if ( const Command* command = GlobalCommands_tryFind( name ) ) {
		command->m_callback();
		return true;
	}
	if ( const Toggle* toggle = GlobalToggles_tryFind( name ) ) {
		toggle->m_command.m_callback();
		return true;
	}
	return false;
}

bool run( const std::string& line ){
	std::istringstream in( line );
	std::string word;
	in >> word;
	if ( word == "window" ) {
		int width, height;
		in >> width >> height;
		g_windowWidth = width * 2;
		g_windowHeight = height * 2;
		shell().setSize( g_windowWidth, g_windowHeight );
		return !in.fail();
	}
	if ( word == "windows" ) { // tool windows are windows of the system, as far as possible without a screen
		shell().simulateWindows( true );
		return true;
	}
	if ( word == "views" ) {
		int size[4];
		for ( int& value : size )
			in >> value;
		if ( in.fail() ) {
			return false;
		}
		g_buildViews = [size0 = size[0], size1 = size[1], size2 = size[2], size3 = size[3]]{
			ui::Ui& ui = shell().ui();
			mu_Container& container = *mu_get_container( &ui.mu(), "!script" );
			container.rect = { 0, 0, ui.width(), ui.height() };
			container.open = 1;
			if ( mu_begin_window_ex( &ui.mu(), "!script", container.rect, MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL | MU_OPT_NOFRAME ) ) {
				findView( "camera" )->build( ui, { 0, 0, size0, size1 } );
				findView( "xy" )->build( ui, { size0, 0, size2, size3 } );
				mu_end_window( &ui.mu() );
			}
		};
		shell().setSize( size[0] + size[2], std::max( size[1], size[3] ) );
		shell().setBuild( g_buildViews );
		return true;
	}
	if ( word == "camera" ) {
		Vector3 origin, angles( 0, 0, 0 );
		in >> origin[0] >> origin[1] >> origin[2] >> angles[CAMERA_PITCH] >> angles[CAMERA_YAW];
		Camera_setOrigin( *g_pParentWnd->GetCamWnd(), origin );
		Camera_setAngles( *g_pParentWnd->GetCamWnd(), angles );
		return !in.fail();
	}
	if ( word == "view" ) {
		std::string type;
		Vector3 origin;
		float scale;
		in >> type >> origin[0] >> origin[1] >> origin[2] >> scale;
		XYWnd& view = *g_pParentWnd->ActiveXY();
		view.SetViewType( type == "XY" ? XY : type == "XZ" ? XZ : YZ );
		view.SetScale( scale );
		view.SetOrigin( origin );
		return !in.fail();
	}
	if ( word == "command" ) {
		in >> word;
		return runCommand( word.c_str() );
	}
	if ( word == "drag" || word == "click" ) {
		float x0, y0;
		in >> x0 >> y0;
		float x1 = x0, y1 = y0;
		if ( word == "drag" ) {
			in >> x1 >> y1;
		}
		if ( in.fail() ) {
			return false;
		}
		int button;
		uint8_t modifiers = 0;
		readButton( in, button, modifiers );
		const ViewWidget& view = g_pParentWnd->ActiveXY()->GetWidget();
		const Point from = viewPoint( x0, y0 ), to = viewPoint( x1, y1 );
		mouse( view, ui::Event::MouseMove, from.x, from.y, 0, modifiers );
		mouse( view, ui::Event::MouseDown, from.x, from.y, button, modifiers );
		if ( from.x != to.x || from.y != to.y ) {
			for ( int i = 1; i <= 8; ++i )
				mouse( view, ui::Event::MouseMove, from.x + ( to.x - from.x ) * i / 8, from.y + ( to.y - from.y ) * i / 8, 0, modifiers );
		}
		mouse( view, ui::Event::MouseUp, to.x, to.y, button, modifiers );
		return true;
	}
	if ( word == "camclick" ) {
		float x, y;
		in >> x >> y;
		if ( in.fail() ) {
			return false;
		}
		int button;
		uint8_t modifiers = 0;
		readButton( in, button, modifiers );
		const ViewWidget& view = *findView( "camera" );
		for ( const auto type : { ui::Event::MouseMove, ui::Event::MouseDown, ui::Event::MouseUp } )
			mouse( view, type, x * view.width(), y * view.height(), button, modifiers );
		return true;
	}
	if ( word == "cam" || word == "in" ) {
		std::string name = "camera";
		if ( word == "in" ) {
			in >> name;
		}
		if ( findView( name ) == nullptr || !findView( name )->visible() ) {
			return false;
		}
		const ViewWidget& view = *findView( name );
		const Vector3& origin = Camera_getOrigin( *g_pParentWnd->GetCamWnd() );
		in >> word;
		int button = 0;
		ui::Event event;
		if ( word == "move" || word == "down" || word == "up" ) {
			float x, y;
			in >> x >> y;
			if ( in.fail() ) {
				return false;
			}
			readButton( in, button, event.key.mods );
			mouse( view, word == "move" ? ui::Event::MouseMove : word == "down" ? ui::Event::MouseDown : ui::Event::MouseUp,
			       x * view.width(), y * view.height(), button, event.key.mods, line.find( " double" ) != std::string::npos ? 2 : 1 );
			return true;
		}
		if ( word == "look" || word == "wheel" ) {
			float x, y;
			in >> x >> y;
			if ( in.fail() ) {
				return false;
			}
			readButton( in, button, event.key.mods );
			if ( word == "look" ) {
				event.type = ui::Event::MouseMove;
				event.relative = true;
				event.x = int( x );
				event.y = int( y );
			}
			else{
				event.type = ui::Event::Wheel;
				event.x = shell().ui().mouseX();
				event.y = shell().ui().mouseY();
				event.wheelX = x;
				event.wheel = y;
			}
			if ( event.relative && !shell().mouseCaptured() ) {
				return false;
			}
			shell().push( event );
			processEvents( 10 );
			return true;
		}
		if ( word == "keydown" || word == "keyup" ) {
			event.type = word == "keydown" ? ui::Event::KeyDown : ui::Event::KeyUp;
			in >> word;
			event.key = ui::Key::fromString( word );
			shell().push( event );
			processEvents( 0 );
			return event.key.valid();
		}
		if ( word == "focus-lost" ) { // as the shell does it
			event.type = ui::Event::FocusLost;
			shell().ui().post( shell().onFocusLost );
			shell().push( event );
			processEvents( 0 );
			return true;
		}
		if ( word == "expect" || word == "expect-moved" ) {
			const Vector3& angles = Camera_getAngles( *g_pParentWnd->GetCamWnd() );
			Vector3 place;
			float a, b, tolerance = .1f;
			in >> place[0] >> place[1] >> place[2] >> a >> b;
			if ( in.fail() ) {
				return false;
			}
			in >> tolerance;
			const float distance = vector3_length( origin - place );
			const float turn = std::remainder( angles[CAMERA_YAW] - b, 360.f );
			fprintf( stderr, "script: camera %g %g %g %g %g\n", origin[0], origin[1], origin[2], angles[CAMERA_PITCH], angles[CAMERA_YAW] );
			return word == "expect" ? distance <= tolerance && std::fabs( angles[CAMERA_PITCH] - a ) <= tolerance && std::fabs( turn ) <= tolerance
			                        : std::fabs( distance - a ) <= b;
		}
		if ( word == "expect-idle" ) {
			int milliseconds, frames = 0;
			in >> milliseconds;
			if ( in.fail() ) {
				return false;
			}
			processEvents( 100 );
			const auto render = shell().onRender;
			shell().onRender = [&]( RICmd& cmd ){
				++frames;
				render( cmd );
			};
			processEvents( milliseconds );
			shell().onRender = render;
			fprintf( stderr, "script: %i frames while idle\n", frames );
			return frames == 0;
		}
		return false;
	}
	if ( word == "press" ) {
		int button = ui::MouseLeft, clicks = 1;
		uint8_t modifiers = 0;
		bool beside = false, above = false;
		std::string text;
		while ( std::getline( in >> std::ws, text ) ) {
			const std::string first = text.substr( 0, text.find( ' ' ) );
			if ( first == "double" ) clicks = 2;
			else if ( first == "beside" ) beside = true;
			else if ( first == "above" ) above = true;
			else if ( first == "right" ) button = ui::MouseRight;
			else if ( first == "middle" ) button = ui::MouseMiddle;
			else if ( first == "shift" ) modifiers |= ui::ModShift;
			else if ( first == "ctrl" ) modifiers |= ui::ModCtrl;
			else if ( first == "alt" ) modifiers |= ui::ModAlt;
			else break;
			in.clear();
			in.str( text.substr( std::min( text.size(), first.size() + 1 ) ) );
		}
		int index = 0;
		if ( const size_t space = text.find( ' ' ); text[0] == '#' && space != std::string::npos ) { // else it is a colour
			index = atoi( text.c_str() + 1 );
			text.erase( 0, space + 1 );
		}
		const Shown* shown = findShown( text, index );
		if ( shown == nullptr ) {
			const bool closed = text == ":close" && shell().pressClose(); // drawn by the system
			processEvents( 0 );
			return closed;
		}
		ui::Event event;
		event.x = shown->rect.x + ( beside ? shown->rect.w + shell().ui().px( 20 ) : shown->rect.w / 2 );
		event.y = above ? shown->rect.y - shell().ui().px( 14 ) : shown->rect.y + shown->rect.h / 2;
		event.key.mods = modifiers;
		event.type = ui::Event::MouseMove;
		shell().push( event );
		processEvents( 0 );
		event.button = button;
		for ( event.clicks = 1; event.clicks <= clicks; ++event.clicks )
			for ( const auto type : { ui::Event::MouseDown, ui::Event::MouseUp } ) {
				event.type = type;
				shell().push( event );
				processEvents( 0 );
			}
		processEvents( 0 );
		return true;
	}
	if ( word == "mouse" ) {
		std::string x;
		int y;
		in >> word >> x;
		ui::Event event;
		event.type = word == "down" ? ui::Event::MouseDown : word == "up" ? ui::Event::MouseUp : ui::Event::MouseMove;
		if ( isdigit( static_cast<unsigned char>( x[0] ) ) ) {
			in >> y;
			event.x = shell().ui().px( atoi( x.c_str() ) );
			event.y = shell().ui().px( y );
		}
		else if ( const Shown* shown = findShown( x ) ) {
			event.x = shown->rect.x + shown->rect.w / 2;
			event.y = shown->rect.y + shown->rect.h / 2;
		}
		else{
			return false;
		}
		if ( in.fail() ) {
			return false;
		}
		readButton( in, event.button, event.key.mods );
		event.clicks = 1;
		shell().push( event );
		processEvents( 0 );
		return true;
	}
	if ( word == "expect-at" ) {
		int x, y;
		std::string text;
		in >> x >> y >> std::ws;
		std::getline( in, text );
		const Shown* shown = findShown( text );
		if ( shown == nullptr || shown->text != text ) {
			return false;
		}
		const float scale = shell().ui().px( 100 ) / 100.f;
		ui::Rect rect = shown->rect;
		shell().toMain( rect.x, rect.y );
		fprintf( stderr, "script: %s is at %g %g, size %g %g\n", text.c_str(), rect.x / scale, rect.y / scale, rect.w / scale, rect.h / scale );
		return ui::contains( rect, shell().ui().px( x ), shell().ui().px( y ) );
	}
	if ( word == "type" ) {
		ui::Event event;
		event.type = ui::Event::Text;
		std::getline( in >> std::ws, event.text );
		shell().push( event );
		processEvents( 0 );
		return true;
	}
	if ( word == "expect" || word == "expect-not" ) {
		std::string text;
		std::getline( in >> std::ws, text );
		return ( findShown( text ) != nullptr ) == ( word == "expect" );
	}
	if ( word == "key" ) {
		in >> word;
		const ui::Key key = ui::Key::fromString( word );
		for ( const auto type : { ui::Event::KeyDown, ui::Event::KeyUp } ) {
			ui::Event event;
			event.type = type;
			event.key = key;
			shell().push( event );
			processEvents( 0 );
		}
		return key.valid();
	}
	if ( word == "wait" ) {
		int milliseconds;
		in >> milliseconds;
		if ( !in.fail() ) {
			processEvents( milliseconds );
		}
		return !in.fail();
	}
	if ( word == "grab" ) {
		std::string name, area;
		in >> name >> area;
		if ( area.empty() ) {
			area = name;
		}
		const int width = shell().width(), height = shell().height();
		if ( const ui::Rect window = shell().windowArea( line.substr( line.find( area, 5 + name.size() ) == std::string::npos ? 5 : line.find( area, 5 + name.size() ) ) ); window.w > 0 ) {
			processEvents( 0 );
			const std::vector<uint8_t> pixels = shell().capture( window );
			return stbi_write_png( outputPath( name + ".png" ).c_str(), window.w, window.h, 4, pixels.data(), window.w * 4 ) != 0;
		}
		const bool whole = findView( area ) == nullptr;
		if ( whole && g_buildViews ) { // the normal layout
			shell().setSize( g_windowWidth, g_windowHeight );
			shell().setBuild( []{ g_pParentWnd->Build( shell().ui() ); } );
		}
		processEvents( 0 );
		ui::Rect rect{ 0, 0, shell().width(), shell().height() };
		if ( const ViewWidget* view = findView( area ) ) {
			if ( !view->visible() ) {
				return false;
			}
			rect = viewRect( *view );
		}
		else if ( area != "main" && area != name && findShown( line.substr( line.find( area ) ) ) == nullptr ) { // a title, only to check it
			return false;
		}
		const std::vector<uint8_t>& pixels = shell().capture();
		const bool written = stbi_write_png( outputPath( name + ".png" ).c_str(), rect.w, rect.h, 4, pixels.data() + ( size_t( rect.y ) * shell().width() + rect.x ) * 4, shell().width() * 4 ) != 0;
		if ( whole && g_buildViews ) {
			shell().setSize( width, height );
			shell().setBuild( g_buildViews );
			processEvents( 0 );
		}
		return written;
	}
	if ( word == "time" ) { // draws a view repeatedly and reports the average
		int count;
		in >> word >> count;
		ViewWidget* view = findView( word );
		if ( in.fail() || view == nullptr || count <= 0 ) {
			return false;
		}
		const double start = seconds();
		for ( int i = 0; i < count; ++i ) {
			view->queueDraw();
			shell().processEvents();
		}
		fprintf( stderr, "script: time %s: %.2f ms\n", word.c_str(), ( seconds() - start ) * 1000 / count );
		return true;
	}
	if ( word == "close" ) {
		std::string title;
		std::getline( in >> std::ws, title );
		if ( ToolWindow::closeByTitle( title ) ) {
			return true;
		}
		if ( !shell().ui().modal() || findShown( title ) == nullptr ) {
			return false;
		}
		ui::Event event;
		event.type = ui::Event::KeyDown;
		event.key = { ui::KeyEscape };
		shell().push( event );
		processEvents( 0 );
		return true;
	}
	if ( word == "answer-file" ) {
		in >> word;
		int filter = -1;
		if ( !in.eof() ) {
			in >> filter;
		}
		std::error_code err;
		const std::filesystem::path own = g_directory / word;
		shell().onFileDialog = [file = std::filesystem::exists( own, err ) ? own.string() : outputPath( word ), filter]( const std::string& title, const std::string& path, const std::vector<shell::FileFilter>& filters ){
			fprintf( stderr, "script: file dialog '%s', %s\n", title.c_str(), path.c_str() );
			for ( const shell::FileFilter& filter : filters )
				fprintf( stderr, "script: filter '%s' %s\n", filter.name, filter.extensions );
			const shell::Shell::FileAnswer answer{ { file }, filter };
			shell().onFileDialog = {};
			return answer;
		};
		return !in.fail();
	}
	if ( word == "answer-box" ) {
		in >> word;
		message_box_answer( word.c_str() );
		return !in.fail();
	}
	if ( word == "save" ) {
		in >> word;
		return Map_SaveFile( outputPath( word ).c_str() );
	}
	if ( word == "expect-file" ) {
		int count = 0;
		in >> word >> count >> std::ws;
		std::string text;
		std::getline( in, text );
		for ( const double end = seconds() + 5; ; processEvents( 50 ) ) // another program may still write it
		{
			std::ifstream file( outputPath( word ) );
			int found = 0;
			for ( std::string line; std::getline( file, line ); )
				found += line.find( text ) != std::string::npos;
			if ( file.eof() && found == count ) {
				break;
			}
			if ( seconds() > end ) {
				fprintf( stderr, "script: %s has %d lines with '%s'\n", word.c_str(), found, text.c_str() );
				return false;
			}
		}
		return true;
	}
	return false;
}

/// \brief Runs the next line. A line may open a modal dialog and return only after it was closed; the timer goes on meanwhile.
void step();
shell::CallbackTimer g_step( step, 10 );
bool g_running; ///< a line is being run
size_t g_runningDepth; ///< number of modal dialogs when it started

void step(){
	const size_t depth = shell().ui().modalDepth();
	if ( ( g_running && depth <= g_runningDepth ) || ( g_next == g_lines.size() && depth != 0 ) ) {
		g_step.start();
		return;
	}
	if ( g_next == g_lines.size() ) {
		shell().quit( g_failures != 0 );
		return;
	}
	const std::string line = g_lines[g_next++];
	const bool outerRunning = std::exchange( g_running, true );
	const size_t outerDepth = std::exchange( g_runningDepth, depth );
	g_step.start();
	if ( !run( line ) ) {
		++g_failures;
		globalErrorStream() << "script: failed: " << line.c_str() << '\n';
		fprintf( stderr, "script: failed: %s\n", line.c_str() );
	}
	processEvents( 0 );
	g_running = outerRunning;
	g_runningDepth = outerDepth;
	g_step.start();
}
}

bool Script_start( const char* path ){
	std::ifstream file( path );
	if ( !file ) {
		return false;
	}
	g_directory = std::filesystem::path( path ).parent_path();
	if ( getenv( "RADIANT_SCRIPT_WINDOWS" ) != nullptr ) { // like the command "windows" in all scripts
		shell::globalShell().simulateWindows( true );
	}
	for ( std::string line; std::getline( file, line ); )
		if ( !line.empty() && line[0] != '#' ) {
			g_lines.push_back( line );
		}
	g_step.start();
	return true;
}
