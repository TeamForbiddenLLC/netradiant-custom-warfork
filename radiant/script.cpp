/// \file
/// \brief Drives the editor from a file, to compare builds with each other.
///
/// One command per line, '#' starts a comment. World coordinates of the 2D view are given in its two dimensions.
///   window WIDTH HEIGHT               size of the main window
///   camera X Y Z PITCH YAW
///   view XY|XZ|YZ X Y Z SCALE         active 2D view; SCALE is device pixels per unit
///   command NAME                      command or toggle, by the name in the shortcuts list
///   drag X0 Y0 X1 Y1 [BUTTON] [MODIFIER...]    in the 2D view: left right middle, shift ctrl alt
///   click X Y [BUTTON] [MODIFIER...]
///   camclick X Y [BUTTON] [MODIFIER...]        in the camera view, as a fraction of its size
///   key KEYS                          to the main window, e.g. Ctrl+Z
///   wait MILLISECONDS
///   grab NAME [WINDOW TITLE PART]     writes NAME.png: 'main', 'camera', 'xy' or the window with this title
///   close WINDOW TITLE PART
///   save PATH                         writes the map
/// Paths are relative to the directory of the script's output, which is the environment variable RADIANT_SCRIPT_OUTPUT.

#include "script.h"

#include "camwindow.h"
#include "commands.h"
#include "mainframe.h"
#include "map.h"
#include "xywindow.h"
#include "stream/stringstream.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMainWindow>
#include <QMouseEvent>
#include <QTimer>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
std::vector<std::string> g_lines;
std::size_t g_next;
int g_failures;
int g_wait;
bool g_busy; // a line is still running and handles events

QString outputPath( const std::string& name ){
	const char* directory = getenv( "RADIANT_SCRIPT_OUTPUT" );
	return QString( directory != nullptr ? directory : "." ) + "/" + name.c_str();
}

void processEvents( int milliseconds ){
	QElapsedTimer timer;
	timer.start();
	g_busy = true;
	while ( timer.elapsed() < milliseconds )
		QApplication::processEvents( QEventLoop::AllEvents, 5 );
	g_busy = false;
}

QWidget* findWindow( const std::string& name ){
	if ( name == "main" ) {
		return MainFrame_getWindow();
	}
	if ( name == "camera" ) {
		return CamWnd_getWidget( *g_pParentWnd->GetCamWnd() );
	}
	if ( name == "xy" ) {
		return g_pParentWnd->ActiveXY()->GetWidget();
	}
	for ( QWidget* window : QApplication::topLevelWidgets() )
		if ( window->isVisible() && window != MainFrame_getWindow() && window->windowTitle().contains( name.c_str(), Qt::CaseInsensitive ) ) {
			return window;
		}
	return nullptr;
}

void readButton( std::istream& in, Qt::MouseButton& button, Qt::KeyboardModifiers& modifiers ){
	button = Qt::LeftButton;
	for ( std::string word; in >> word; ) {
		if ( word == "right" ) button = Qt::RightButton;
		else if ( word == "middle" ) button = Qt::MiddleButton;
		else if ( word == "shift" ) modifiers |= Qt::ShiftModifier;
		else if ( word == "ctrl" ) modifiers |= Qt::ControlModifier;
		else if ( word == "alt" ) modifiers |= Qt::AltModifier;
	}
}

void mouse( QWidget* widget, QEvent::Type type, const QPointF& point, Qt::MouseButton button, Qt::KeyboardModifiers modifiers ){
	const Qt::MouseButtons buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : button;
	QMouseEvent event( type, point, widget->mapToGlobal( point.toPoint() ), type == QEvent::MouseMove ? Qt::NoButton : button, buttons, modifiers );
	QApplication::sendEvent( widget, &event );
	// the views handle motion later, in a timer: a button event right after it would discard it
	processEvents( 30 );
}

QPointF viewPoint( float x, float y ){
	XYWnd& view = *g_pParentWnd->ActiveXY();
	const Vector3& origin = view.GetOrigin();
	const int dim1 = view.GetViewType() == YZ ? 1 : 0;
	const int dim2 = view.GetViewType() == XY ? 1 : 2;
	const qreal ratio = view.GetWidget()->devicePixelRatioF();
	return QPointF( view.Width() * .5 + ( x - origin[dim1] ) * view.Scale(),
	                view.Height() * .5 - ( y - origin[dim2] ) * view.Scale() ) / ratio;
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
		MainFrame_getWindow()->resize( width, height );
		return !in.fail();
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
		Qt::MouseButton button;
		Qt::KeyboardModifiers modifiers;
		readButton( in, button, modifiers );
		QWidget* widget = g_pParentWnd->ActiveXY()->GetWidget();
		const QPointF from = viewPoint( x0, y0 ), to = viewPoint( x1, y1 );
		mouse( widget, QEvent::MouseMove, from, Qt::NoButton, modifiers );
		mouse( widget, QEvent::MouseButtonPress, from, button, modifiers );
		if ( from != to ) {
			for ( int i = 1; i <= 8; ++i )
				mouse( widget, QEvent::MouseMove, from + ( to - from ) * i / 8, button, modifiers );
		}
		mouse( widget, QEvent::MouseButtonRelease, to, button, modifiers );
		return true;
	}
	if ( word == "camclick" ) {
		float x, y;
		in >> x >> y;
		if ( in.fail() ) {
			return false;
		}
		Qt::MouseButton button;
		Qt::KeyboardModifiers modifiers;
		readButton( in, button, modifiers );
		QWidget* widget = findWindow( "camera" );
		const QPointF point( x * widget->width(), y * widget->height() );
		mouse( widget, QEvent::MouseMove, point, Qt::NoButton, modifiers );
		mouse( widget, QEvent::MouseButtonPress, point, button, modifiers );
		mouse( widget, QEvent::MouseButtonRelease, point, button, modifiers );
		return true;
	}
	if ( word == "key" ) {
		in >> word;
		const int key = QKeySequence( word.c_str() )[0];
		QWidget* target = QApplication::focusWidget() != nullptr ? QApplication::focusWidget() : MainFrame_getWindow();
		for ( const QEvent::Type type : { QEvent::KeyPress, QEvent::KeyRelease } ) {
			QKeyEvent event( type, key & ~Qt::KeyboardModifierMask, Qt::KeyboardModifiers( key & Qt::KeyboardModifierMask ) );
			QApplication::sendEvent( target, &event );
		}
		return key != 0;
	}
	if ( word == "wait" ) {
		in >> g_wait;
		return !in.fail();
	}
	if ( word == "grab" ) {
		std::string name, title;
		in >> name;
		std::getline( in >> std::ws, title );
		QWidget* window = findWindow( title.empty() ? name : title );
		for ( int i = 0; window == nullptr && i < 60; ++i ) { // may take a while to open
			processEvents( 50 );
			window = findWindow( title );
		}
		if ( window != nullptr && window != MainFrame_getWindow() && window->isWindow() ) {
			// whether the window is active depends on other programs, and changes how it looks
			QApplication::setActiveWindow( window );
			if ( window->focusWidget() != nullptr ) {
				window->focusWidget()->clearFocus();
			}
		}
		return window != nullptr && window->grab().save( outputPath( name + ".png" ) );
	}
	if ( word == "time" ) { // draws a view repeatedly and reports the average
		int count;
		in >> word >> count;
		QWidget* window = findWindow( word );
		if ( in.fail() || window == nullptr || count <= 0 ) {
			return false;
		}
		window->grab();
		QElapsedTimer timer;
		timer.start();
		for ( int i = 0; i < count; ++i )
			window->grab();
		fprintf( stderr, "script: time %s: %.2f ms\n", word.c_str(), timer.nsecsElapsed() / 1e6 / count );
		return true;
	}
	if ( word == "close" ) {
		std::string title;
		std::getline( in >> std::ws, title );
		QWidget* window = findWindow( title );
		return window != nullptr && window->close();
	}
	if ( word == "save" ) {
		in >> word;
		return Map_SaveFile( outputPath( word ).toUtf8().constData() );
	}
	return false;
}

void step(){
	if ( g_busy ) {
		QTimer::singleShot( 20, step );
		return;
	}
	if ( g_next == g_lines.size() ) {
		QTimer::singleShot( 100, step ); // again, as it has no effect while a modal dialog closes
		QCoreApplication::exit( g_failures != 0 );
		return;
	}
	const std::string line = g_lines[g_next++];
	g_wait = 60;
	const bool wait = line.compare( 0, 5, "wait " ) == 0;
	// scheduled first, as the command may run an event loop of its own, for example a modal dialog
	if ( !wait ) {
		QTimer::singleShot( g_wait, step );
	}
	if ( !run( line ) ) {
		++g_failures;
		globalErrorStream() << "script: failed: " << line.c_str() << '\n';
		fprintf( stderr, "script: failed: %s\n", line.c_str() );
	}
	if ( wait ) {
		QTimer::singleShot( g_wait, step );
	}
}
}

bool Script_start( const char* path ){
	std::ifstream file( path );
	if ( !file ) {
		return false;
	}
	for ( std::string line; std::getline( file, line ); )
		if ( !line.empty() && line[0] != '#' ) {
			g_lines.push_back( line );
		}
	QTimer::singleShot( 500, step );
	return true;
}
