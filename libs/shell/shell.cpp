#include "shell.h"

#if defined( __APPLE__ )
#include <objc/message.h>
#include <CoreGraphics/CoreGraphics.h>
#include <objc/runtime.h>
#endif
#include <SDL3/SDL.h>
#if defined( __APPLE__ )
#include <SDL3/SDL_metal.h>
#endif

#include "stream/textstream.h"
#include "itextstream.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace shell
{
namespace
{
uint8_t modifiers( SDL_Keymod state ){
	uint8_t mods = 0;
	if ( state & SDL_KMOD_SHIFT ) {
		mods |= ui::ModShift;
	}
	if ( state & SDL_KMOD_ALT ) {
		mods |= ui::ModAlt;
	}
#if defined( __APPLE__ ) // like Qt
	if ( state & SDL_KMOD_GUI ) {
		mods |= ui::ModCtrl;
	}
	if ( state & SDL_KMOD_CTRL ) {
		mods |= ui::ModMeta;
	}
#else
	if ( state & SDL_KMOD_CTRL ) {
		mods |= ui::ModCtrl;
	}
	if ( state & SDL_KMOD_GUI ) {
		mods |= ui::ModMeta;
	}
#endif
	return mods;
}

ui::Key translate( const SDL_KeyboardEvent& event ){
	ui::Key key;
	key.mods = modifiers( event.mod );
	const auto named = [&]( uint16_t code, bool keypad = false ){
		key.code = code;
		if ( keypad ) {
			key.mods |= ui::ModKeypad;
		}
		return key;
	};
	switch ( event.key )
	{
	case SDLK_ESCAPE: return named( ui::KeyEscape );
	case SDLK_TAB: return named( ui::KeyTab );
	case SDLK_BACKSPACE: return named( ui::KeyBackspace );
	case SDLK_RETURN: return named( ui::KeyReturn );
	case SDLK_KP_ENTER: return named( ui::KeyEnter, true );
	case SDLK_INSERT: return named( ui::KeyInsert );
	case SDLK_DELETE: return named( ui::KeyDelete );
	case SDLK_PAUSE: return named( ui::KeyPause );
	case SDLK_PRINTSCREEN: return named( ui::KeyPrint );
	case SDLK_HOME: return named( ui::KeyHome );
	case SDLK_END: return named( ui::KeyEnd );
	case SDLK_LEFT: return named( ui::KeyLeft );
	case SDLK_UP: return named( ui::KeyUp );
	case SDLK_RIGHT: return named( ui::KeyRight );
	case SDLK_DOWN: return named( ui::KeyDown );
	case SDLK_PAGEUP: return named( ui::KeyPageUp );
	case SDLK_PAGEDOWN: return named( ui::KeyPageDown );
	case SDLK_CAPSLOCK: return named( ui::KeyCapsLock );
	case SDLK_NUMLOCKCLEAR: return named( ui::KeyNumLock );
	case SDLK_SCROLLLOCK: return named( ui::KeyScrollLock );
	case SDLK_APPLICATION: return named( ui::KeyMenu );
	case SDLK_LSHIFT: case SDLK_RSHIFT: return named( ui::KeyShift );
	case SDLK_LALT: case SDLK_RALT: return named( ui::KeyAlt );
#if defined( __APPLE__ )
	case SDLK_LGUI: case SDLK_RGUI: return named( ui::KeyControl );
	case SDLK_LCTRL: case SDLK_RCTRL: return named( ui::KeyMeta );
#else
	case SDLK_LCTRL: case SDLK_RCTRL: return named( ui::KeyControl );
	case SDLK_LGUI: case SDLK_RGUI: return named( ui::KeyMeta );
#endif
	case SDLK_KP_PLUS: return named( '+', true );
	case SDLK_KP_MINUS: return named( '-', true );
	case SDLK_KP_MULTIPLY: return named( '*', true );
	case SDLK_KP_DIVIDE: return named( '/', true );
	case SDLK_KP_PERIOD: return named( '.', true );
	case SDLK_KP_0: return named( '0', true );
	default: break;
	}
	if ( event.key >= SDLK_KP_1 && event.key <= SDLK_KP_9 ) {
		return named( uint16_t( '1' + event.key - SDLK_KP_1 ), true );
	}
	if ( event.key >= SDLK_F1 && event.key <= SDLK_F12 ) {
		return named( uint16_t( ui::KeyF1 + event.key - SDLK_F1 ) );
	}
	if ( event.key >= SDLK_F13 && event.key <= SDLK_F24 ) {
		return named( uint16_t( ui::KeyF1 + 12 + event.key - SDLK_F13 ) );
	}
	if ( event.key >= 'a' && event.key <= 'z' ) {
		return named( uint16_t( event.key - 32 ) );
	}
	if ( event.key >= 32 && event.key < 0x10000 && !( event.key >= 0x100 && event.key < 0x300 ) ) {
		return named( uint16_t( event.key ) );
	}
	return {};
}

int mouseButton( int button ){
	return button == SDL_BUTTON_LEFT ? ui::MouseLeft : button == SDL_BUTTON_RIGHT ? ui::MouseRight : button == SDL_BUTTON_MIDDLE ? ui::MouseMiddle : 0;
}
}

void Shell::showSplash( const std::string& path ){
	constexpr int size = 512;
	if ( !SDL_Init( SDL_INIT_VIDEO ) ) {
		return; // init() reports it
	}
	const SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_NOT_FOCUSABLE;
	SDL_Renderer* renderer;
	if ( !SDL_CreateWindowAndRenderer( "NetRadiant", size, size, flags, &m_splash, &renderer ) ) {
		return;
	}
	int width, height;
	SDL_GetWindowSizeInPixels( m_splash, &width, &height );
	std::vector<uint8_t> pixels = ui::rasterizeSvg( path, width );
	if ( pixels.empty() ) {
		SDL_DestroyWindow( std::exchange( m_splash, nullptr ) );
		return;
	}
	SDL_PumpEvents(); // the window has to exist
	if ( SDL_Surface* surface = SDL_CreateSurfaceFrom( width, width, SDL_PIXELFORMAT_RGBA32, pixels.data(), width * 4 ) ) {
		SDL_Texture* texture = SDL_CreateTextureFromSurface( renderer, surface );
		SDL_SetRenderDrawColor( renderer, 0, 0, 0, 0 );
		SDL_RenderClear( renderer );
		SDL_RenderTexture( renderer, texture, nullptr, nullptr );
		SDL_RenderPresent( renderer );
		SDL_DestroySurface( surface );
	}
	SDL_PumpEvents();
}

void Shell::setIcon( const std::string& path ){
#if SDL_VERSION_ATLEAST( 3, 4, 0 )
	if ( m_offscreen ) {
		return;
	}
	size_t size = 0;
	uint8_t* data = static_cast<uint8_t*>( SDL_LoadFile( path.c_str(), &size ) );
	if ( data == nullptr ) {
		return;
	}
	const auto read = [&]( size_t at, int bytes ){
		size_t value = 0;
		for ( int i = 0; i < bytes; ++i )
			value |= size_t( data[at + i] ) << i * 8;
		return value;
	};
	const size_t count = size >= 6 ? read( 4, 2 ) : 0;
	for ( size_t i = 0; i < count && 6 + ( i + 1 ) * 16 <= size; ++i )
	{
		const size_t length = read( 6 + i * 16 + 8, 4 ), offset = read( 6 + i * 16 + 12, 4 );
		if ( offset > size || length > size - offset || length < 4 || memcmp( data + offset, "\x89PNG", 4 ) != 0 ) {
			continue;
		}
		if ( SDL_Surface* surface = SDL_LoadPNG_IO( SDL_IOFromConstMem( data + offset, length ), true ) ) {
			SDL_SetWindowIcon( m_window, surface );
			SDL_DestroySurface( surface );
		}
		break;
	}
	SDL_free( data );
#endif
}

void Shell::show(){
	if ( m_offscreen || std::exchange( m_shown, true ) ) {
		return;
	}
	const Placement placement = m_placement;
	SDL_ShowWindow( m_window );
	SDL_RaiseWindow( m_window );
	if ( placement.maximized ) {
		SDL_MaximizeWindow( m_window );
	}
	if ( placement.fullscreen ) {
		SDL_SetWindowFullscreen( m_window, true );
	}
	SDL_SyncWindow( m_window ); // this also draws
	m_ready = true;
	if ( m_splash != nullptr ) {
		SDL_DestroyWindow( std::exchange( m_splash, nullptr ) ); // with its renderer
	}
	m_ui.requestRedraw();
}

void Shell::setPlacement( const Placement& placement ){
	m_placement = placement;
	if ( m_offscreen || placement.width <= 0 || placement.height <= 0 ) {
		return;
	}
	const SDL_Rect rect{ placement.x, placement.y, placement.width, placement.height };
	SDL_Rect usable;
	const SDL_DisplayID display = SDL_GetDisplayForRect( &rect ); // the closest one
	if ( display == 0 || !SDL_GetDisplayUsableBounds( display, &usable ) ) {
		return;
	}
	const int width = std::min( rect.w, usable.w ), height = std::min( rect.h, usable.h );
	SDL_SetWindowSize( m_window, width, height );
	SDL_SetWindowPosition( m_window, std::clamp( rect.x, usable.x, usable.x + usable.w - width ), std::clamp( rect.y, usable.y, usable.y + usable.h - height ) );
}

void Shell::updatePlacement(){
	const SDL_WindowFlags flags = SDL_GetWindowFlags( m_window );
	if ( !m_shown || ( flags & ( SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN ) ) != 0 ) {
		return;
	}
	m_placement.fullscreen = flags & SDL_WINDOW_FULLSCREEN;
	if ( m_placement.fullscreen ) {
		return;
	}
	m_placement.maximized = flags & SDL_WINDOW_MAXIMIZED;
	if ( !m_placement.maximized ) {
		SDL_GetWindowPosition( m_window, &m_placement.x, &m_placement.y );
		SDL_GetWindowSize( m_window, &m_placement.width, &m_placement.height );
	}
}

#if defined( __APPLE__ )
/// \brief SDL makes a menu whose shortcuts would be taken from the program: Cmd+W, Cmd+M and others. Hide and Quit keep theirs.
static void removeMenuShortcuts( id menu ){
	const auto send = []( id object, const char* name, auto... arguments ){
		return reinterpret_cast<id ( * )( id, SEL, decltype( arguments )... )>( objc_msgSend )( object, sel_registerName( name ), arguments... );
	};
	const long count = long( send( menu, "numberOfItems" ) );
	for ( long i = 0; i < count; ++i )
	{
		const id item = send( menu, "itemAtIndex:", i );
		if ( const id submenu = send( item, "submenu" ) ) {
			removeMenuShortcuts( submenu );
		}
		const SEL action = reinterpret_cast<SEL>( send( item, "action" ) );
		if ( action != sel_registerName( "hide:" ) && action != sel_registerName( "hideOtherApplications:" ) && action != sel_registerName( "terminate:" ) ) {
			send( item, "setKeyEquivalent:", send( reinterpret_cast<id>( objc_getClass( "NSString" ) ), "string" ) );
		}
	}
}
#endif

bool Shell::init( const char* title, int width, int height, const std::string& dataPath ){
	const auto failed = []( const char* what ){
		globalErrorStream() << "shell: " << what << ": " << SDL_GetError() << '\n';
		return false;
	};
	SDL_SetHint( SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE, "1" ); // accelerate the captured mouse like the cursor
	SDL_SetHint( SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0" ); // popups must not take the keyboard. Others are raised
	SDL_SetHint( SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1" ); // the first click in another window works at once, like in Qt
	SDL_SetHint( SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK, "1" ); // like Qt. This is the control key, not ModCtrl
	if ( !SDL_Init( SDL_INIT_VIDEO ) ) {
		return failed( "failed to initialize SDL" );
	}
#if defined( __APPLE__ )
	const id application = reinterpret_cast<id ( * )( id, SEL )>( objc_msgSend )( reinterpret_cast<id>( objc_getClass( "NSApplication" ) ), sel_registerName( "sharedApplication" ) );
	if ( const id menu = reinterpret_cast<id ( * )( id, SEL )>( objc_msgSend )( application, sel_registerName( "mainMenu" ) ) ) {
		removeMenuShortcuts( menu );
	}
#endif
	SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
#if defined( __APPLE__ )
	flags |= SDL_WINDOW_METAL;
#endif
	m_window = SDL_CreateWindow( title, width, height, flags );
	if ( m_window == nullptr ) {
		return failed( "failed to create a window" );
	}
	if ( !m_device.init( title ) ) {
		globalErrorStream() << "shell: no usable GPU\n";
		return false;
	}
	int pixelWidth, pixelHeight;
	SDL_GetWindowSizeInPixels( m_window, &pixelWidth, &pixelHeight );
	if ( !createSurface( m_window, m_metalView, m_surface, pixelWidth, pixelHeight ) || !initInterface( dataPath ) ) {
		return false;
	}

	m_ui.clipboard.get = []{
		char* text = SDL_GetClipboardText();
		std::string result = text;
		SDL_free( text );
		return result;
	};
	m_ui.clipboard.set = []( const std::string& text ){
		SDL_SetClipboardText( text.c_str() );
	};
	SDL_StartTextInput( m_window );
	// the event loop does not run while a window is being resized on some systems
	SDL_AddEventWatch( []( void* self, SDL_Event* event ){
		if ( event->type == SDL_EVENT_WINDOW_EXPOSED && SDL_IsMainThread() ) {
			static_cast<Shell*>( self )->draw();
		}
		return true;
	}, this );
	return true;
}

bool Shell::createSurface( SDL_Window* window, void*& metalView, gfx::Surface& surface, int width, int height ){
	RIWindowHandle handle{};
	const SDL_PropertiesID properties = SDL_GetWindowProperties( window );
#if defined( __APPLE__ )
	(void)properties;
	metalView = SDL_Metal_CreateView( window );
	if ( metalView == nullptr ) {
		globalErrorStream() << "shell: failed to create a Metal view: " << SDL_GetError() << '\n';
		return false;
	}
	handle.type = RI_WINDOW_METAL;
	handle.metal.caMetalLayer = SDL_Metal_GetLayer( metalView );
	// else the mouse is only noticed in the window that has got the keyboard
	const id system = static_cast<id>( SDL_GetPointerProperty( SDL_GetWindowProperties( window ), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr ) );
	const auto get = []( id object, const char* name ){
		return reinterpret_cast<id ( * )( id, SEL )>( objc_msgSend )( object, sel_registerName( name ) );
	};
	const long options = 0x02 | 0x80 | 0x200; // NSTrackingMouseMoved, ActiveAlways, InVisibleRect
	const id area = reinterpret_cast<id ( * )( id, SEL, CGRect, long, id, id )>( objc_msgSend )( get( id( objc_getClass( "NSTrackingArea" ) ), "alloc" ),
		sel_registerName( "initWithRect:options:owner:userInfo:" ), CGRect{}, options, get( system, "delegate" ), nullptr );
	reinterpret_cast<void ( * )( id, SEL, id )>( objc_msgSend )( get( system, "contentView" ), sel_registerName( "addTrackingArea:" ), area );
	get( area, "release" );
#elif defined( WIN32 )
	handle.type = RI_WINDOW_WIN32;
	handle.windows.hwnd = SDL_GetPointerProperty( properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr );
#else
	if ( void* display = SDL_GetPointerProperty( properties, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr ) ) {
		handle.type = RI_WINDOW_WAYLAND;
		handle.wayland.display = display;
		handle.wayland.surface = SDL_GetPointerProperty( properties, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr );
	}
	else{
		handle.type = RI_WINDOW_X11;
		handle.x11.dpy = SDL_GetPointerProperty( properties, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr );
		handle.x11.window = SDL_GetNumberProperty( properties, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0 );
	}
#endif
	if ( !m_device.createSurface( surface, handle, width, height ) ) {
		globalErrorStream() << "shell: failed to create a swapchain\n";
		return false;
	}
	return true;
}

bool Shell::initInterface( const std::string& dataPath ){
	if ( !m_renderer.init( m_device, dataPath + "shaders/" ) || !m_ui.init( dataPath ) ) {
		return false;
	}
	m_ui.pump = [this]{
		frame();
	};
	m_ui.placeOverlay = [this]( int index, ui::Rect anchor, int width, int height, bool beside ){
		return placeOverlay( index, anchor, width, height, beside );
	};
	m_initialized = true;
	return true;
}

bool Shell::initOffscreen( int width, int height, float scale, const std::string& dataPath ){
	m_offscreen = true;
	m_width = width;
	m_height = height;
	m_scale = scale;
	if ( !SDL_Init( SDL_INIT_EVENTS ) || !m_device.init( "offscreen" ) ) {
		globalErrorStream() << "shell: no usable GPU\n";
		return false;
	}
	auto text = std::make_shared<std::string>(); // the clipboard of the system stays untouched
	m_ui.clipboard.get = [text]{
		return *text;
	};
	m_ui.clipboard.set = [text]( const std::string& value ){
		*text = value;
	};
	return initInterface( dataPath );
}

void Shell::shutdown(){
	m_initialized = false;
	m_build = nullptr;
	for ( const auto& window : m_windows )
		destroySystemWindow( *window );
	m_windows.clear();
	m_renderer.shutdown();
	m_device.destroySurface( m_surface );
	m_device.shutdown();
	if ( m_offscreen ) {
		SDL_Quit();
		return;
	}
#if defined( __APPLE__ )
	SDL_Metal_DestroyView( m_metalView );
#endif
	SDL_DestroyWindow( m_window );
	SDL_Quit();
}

void Shell::setTitle( const std::string& title ){
	if ( !m_offscreen ) {
		SDL_SetWindowTitle( m_window, title.c_str() );
	}
}

void Shell::activate(){
	SDL_Window* window = m_lastWindow != nullptr ? m_lastWindow : m_window;
	if ( !m_offscreen && !( SDL_GetWindowFlags( window ) & ( SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_NOT_FOCUSABLE ) ) ) {
		SDL_RaiseWindow( window );
	}
}

float Shell::scale() const {
	return m_offscreen ? m_scale : SDL_GetWindowDisplayScale( m_window );
}

void Shell::captureMouse( bool capture ){
	if ( m_mouseCaptured == capture ) {
		return;
	}
	m_mouseCaptured = capture;
	if ( capture ) {
		m_captureX = m_ui.mouseX();
		m_captureY = m_ui.mouseY();
		m_motionX = m_motionY = 0;
	}
	if ( !m_offscreen ) {
		if ( capture ) {
			m_capturedWindow = systemWindow( m_captureX );
			if ( !( SDL_GetWindowFlags( m_capturedWindow ) & SDL_WINDOW_INPUT_FOCUS ) ) { // needed for it
				SDL_RaiseWindow( m_capturedWindow );
			}
		}
		SDL_SetWindowRelativeMouseMode( m_capturedWindow, capture );
		SDL_FlushEvent( SDL_EVENT_MOUSE_MOTION ); // of the other mode
	}
	if ( !capture ) {
		warpMouse( m_captureX, m_captureY );
	}
}

void Shell::warpMouse( int x, int y ){
	if ( !m_offscreen ) {
		const float density = pixelsPerUnit();
		const int slot = ui::Ui::windowAt( x );
		SDL_WarpMouseInWindow( systemWindow( x ), ( x - slot * ui::Ui::c_windowSpacing ) / density, y / density );
	}
	ui::Event event; // the system may report it later or not at all
	event.type = ui::Event::MouseMove;
	event.x = x;
	event.y = y;
	event.key.mods = m_ui.modifiers();
	m_ui.push( event );
}

void Shell::applyCursor(){
	if ( m_offscreen || m_cursor == m_wantedCursor ) {
		return;
	}
	constexpr SDL_SystemCursor cursors[] = { SDL_SYSTEM_CURSOR_DEFAULT, SDL_SYSTEM_CURSOR_POINTER, SDL_SYSTEM_CURSOR_CROSSHAIR, SDL_SYSTEM_CURSOR_MOVE,
		SDL_SYSTEM_CURSOR_EW_RESIZE, SDL_SYSTEM_CURSOR_NS_RESIZE, SDL_SYSTEM_CURSOR_NWSE_RESIZE, SDL_SYSTEM_CURSOR_NESW_RESIZE };
	m_cursors.resize( std::size( cursors ) );
	m_cursor = m_wantedCursor;
	SDL_Cursor*& cursor = m_cursors[size_t( m_cursor )];
	if ( cursor == nullptr ) {
		cursor = SDL_CreateSystemCursor( cursors[size_t( m_cursor )] );
	}
	SDL_SetCursor( cursor );
}

bool Shell::mouseDown() const {
	return !m_offscreen && SDL_GetMouseState( nullptr, nullptr ) != 0;
}

void Shell::setSize( int width, int height ){
	if ( m_offscreen ) {
		m_width = width;
		m_height = height;
		m_ui.requestRedraw();
	}
	else{
		SDL_SetWindowSize( m_window, width, height );
	}
}

void Shell::toggleFullscreen(){
	if ( !m_offscreen ) {
		SDL_SetWindowFullscreen( m_window, !( SDL_GetWindowFlags( m_window ) & SDL_WINDOW_FULLSCREEN ) );
	}
}

void Shell::handle( const SDL_Event& event ){
	if ( m_offscreen ) {
		return;
	}
	SDL_Window* const source = SDL_GetWindowFromEvent( &event );
	SubWindow* const sub = findWindow( source );
	if ( event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST ) {
		if ( sub != nullptr ) {
			handleWindow( event, *sub );
			return;
		}
		if ( source != m_window ) {
			return; // of the splash screen
		}
	}
	switch ( event.type )
	{
	case SDL_EVENT_WINDOW_MOVED:
	case SDL_EVENT_WINDOW_RESIZED:
	case SDL_EVENT_WINDOW_MAXIMIZED:
	case SDL_EVENT_WINDOW_RESTORED:
	case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
	case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
		updatePlacement();
#if defined( __APPLE__ )
		if ( event.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN || event.type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN ) {
			for ( const auto& window : m_windows ) // they are still on the old space
				if ( window->shown ) {
					const id system = static_cast<id>( SDL_GetPointerProperty( SDL_GetWindowProperties( window->window ), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr ) );
					reinterpret_cast<void ( * )( id, SEL )>( objc_msgSend )( system, sel_registerName( "orderFrontRegardless" ) );
				}
		}
#endif
	}
	const float density = pixelsPerUnit();
	ui::Event out;
	out.key.mods = modifiers( SDL_GetModState() );
	const auto place = [&]( float x, float y ){ // the system moves the position of a captured mouse on
		SDL_Window* window = source != nullptr ? source : m_window;
		m_lastWindow = window;
		if ( !m_mouseCaptured ) {
			float screenX, screenY; // not from the event: its window may have been moved since
			SDL_GetGlobalMouseState( &screenX, &screenY );
			const WindowPlace main = mainPlace();
			m_mouseInMain = { int( ( screenX - main.x ) * density ), int( ( screenY - main.y ) * density ) };
		}
		SDL_Window* target = m_pressedWindow != nullptr ? m_pressedWindow : window; // it may end outside
		int windowX, windowY, targetX = 0, targetY = 0;
		if ( m_ui.drag.active ) { // may be dropped in another window
			SDL_GetWindowPosition( window, &windowX, &windowY );
			target = windowBelow( windowX + x, windowY + y );
		}
		if ( target != window ) {
			SDL_GetWindowPosition( window, &windowX, &windowY );
			SDL_GetWindowPosition( target, &targetX, &targetY );
			x += windowX - targetX;
			y += windowY - targetY;
		}
		const SubWindow* const sub = findWindow( target );
		out.x = m_mouseCaptured ? m_captureX : int( x * density ) + ( sub != nullptr ? sub->slot * ui::Ui::c_windowSpacing : 0 );
		out.y = m_mouseCaptured ? m_captureY : int( y * density );
	};
	switch ( event.type )
	{
	case SDL_EVENT_QUIT:
	case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
		if ( !m_ui.modal() ) {
			m_ui.post( [this]{
				if ( !onClose || onClose() ) {
					quit();
				}
			} );
		}
		return;
	case SDL_EVENT_WINDOW_MINIMIZED:
	case SDL_EVENT_WINDOW_OCCLUDED:
		m_visible = false;
		return;
	case SDL_EVENT_WINDOW_EXPOSED:
	case SDL_EVENT_WINDOW_RESTORED:
		m_visible = true;
		m_ui.requestRedraw();
		return;
	case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
	case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
		m_ui.requestRedraw();
		return;
	case SDL_EVENT_WINDOW_FOCUS_GAINED:
		m_ui.post( [this]{
			if ( onWindowFocus ) {
				onWindowFocus( {} );
			}
		} );
		return;
	case SDL_EVENT_WINDOW_FOCUS_LOST:
		m_focusLost = true;
		return;
	case SDL_EVENT_MOUSE_MOTION:
		out.type = ui::Event::MouseMove;
		out.relative = m_mouseCaptured;
		if ( m_mouseCaptured ) {
			m_motionX += event.motion.xrel * density / scale();
			m_motionY += event.motion.yrel * density / scale();
			out.x = int( m_motionX );
			out.y = int( m_motionY );
			m_motionX -= out.x;
			m_motionY -= out.y;
			if ( out.x == 0 && out.y == 0 ) {
				return;
			}
		}
		else{
			place( event.motion.x, event.motion.y );
		}
		break;
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
	case SDL_EVENT_MOUSE_BUTTON_UP:
		out.type = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? ui::Event::MouseDown : ui::Event::MouseUp;
		if ( out.type == ui::Event::MouseDown && m_pressedWindow == nullptr ) {
			m_pressedWindow = source;
		}
		place( event.button.x, event.button.y );
		if ( out.type == ui::Event::MouseUp && SDL_GetMouseState( nullptr, nullptr ) == 0 ) {
			m_pressedWindow = nullptr;
		}
		out.button = mouseButton( event.button.button );
		out.clicks = event.button.clicks;
		if ( out.button == 0 ) {
			return;
		}
		SDL_CaptureMouse( out.type == ui::Event::MouseDown ); // get the release outside of the window too
		break;
	case SDL_EVENT_MOUSE_WHEEL: {
		out.type = ui::Event::Wheel;
		place( event.wheel.mouse_x, event.wheel.mouse_y );
		out.wheel = event.wheel.y;
		out.wheelX = event.wheel.x;
		break;
	}
	case SDL_EVENT_KEY_DOWN:
	case SDL_EVENT_KEY_UP:
		out.type = event.type == SDL_EVENT_KEY_DOWN ? ui::Event::KeyDown : ui::Event::KeyUp;
		out.key = translate( event.key );
		if ( !out.key.valid() ) {
			return;
		}
		break;
	case SDL_EVENT_TEXT_INPUT:
		out.type = ui::Event::Text;
		out.text = event.text.text;
		break;
	default:
		return;
	}
	m_ui.push( std::move( out ) );
}

int Shell::addTimer( unsigned milliseconds, bool repeat, std::function<void()> callback ){
	m_timers.push_back( { m_nextTimer, milliseconds, repeat, SDL_GetTicks() + milliseconds, std::move( callback ) } );
	return m_nextTimer++;
}

void Shell::removeTimer( int id ){
	std::erase_if( m_timers, [id]( const Timer& timer ){ return timer.id == id; } );
}

void Shell::runTimers(){
	const uint64_t now = SDL_GetTicks();
	std::vector<int> due;
	for ( const Timer& timer : m_timers )
		if ( timer.due <= now && !timer.running ) {
			due.push_back( timer.id );
		}
	for ( int id : due )
	{
		const auto timer = std::find_if( m_timers.begin(), m_timers.end(), [id]( const Timer& timer ){ return timer.id == id; } );
		if ( timer == m_timers.end() || timer->running ) { // removed by another one
			continue;
		}
		const std::function<void()> callback = timer->callback;
		if ( timer->repeat ) {
			timer->due = now + std::max( timer->interval, 1u );
			timer->running = true;
		}
		else{
			m_timers.erase( timer );
		}
		callback();
		for ( Timer& timer : m_timers )
			if ( timer.id == id ) {
				timer.running = false;
			}
	}
}

/// \return milliseconds until something has to be done without input; -1 for never
int Shell::waitTime() const {
	int time = m_ui.animating() ? 50 : -1;
	const uint64_t now = SDL_GetTicks();
	for ( const Timer& timer : m_timers )
	{
		if ( timer.running ) {
			continue;
		}
		const int left = timer.due > now ? int( timer.due - now ) : 0;
		time = time < 0 ? left : std::min( time, left );
	}
	return time;
}


void Shell::draw(){
	if ( m_drawing || !m_initialized ) {
		return;
	}
	if ( !m_offscreen ) {
		SDL_GetWindowSizeInPixels( m_window, &m_width, &m_height );
		observeWindows();
	}
	if ( m_width <= 0 || m_height <= 0 ) {
		return;
	}
	m_ui.update( m_width, m_height, scale(), [this]{
		m_wantedCursor = Cursor::Arrow;
		for ( const auto& window : m_windows )
			window->requested = false;
		if ( m_build ) {
			m_build();
		}
	} );
	applyCursor();
	if ( !m_initialized ) {
		return;
	}
	// posted actions may have opened a dialog, which draws its own frames, and changed the window
	m_drawing = true;
	if ( m_offscreen ) {
		m_pixels = m_device.capture( m_width, m_height, [this]( RICmd& cmd, const gfx::Target& target ){
			if ( onRender ) {
				onRender( cmd );
			}
			const ui::Renderer::Output output{ target, { 0, 0, m_width, m_height } };
			m_renderer.render( cmd, { &output, 1 }, m_ui );
		} );
	}
	else{
		applyWindows();
		std::vector<gfx::Surface*> surfaces;
		std::vector<ui::Rect> areas;
		bool ready = true;
		const auto add = [&]( gfx::Surface& surface, const ui::Rect& area ){
			if ( area.w <= 0 || area.h <= 0 || !m_device.resize( surface, area.w, area.h ) ) {
				ready = false;
				return;
			}
			surfaces.push_back( &surface );
			areas.push_back( area );
		};
		if ( m_visible ) {
			SDL_GetWindowSizeInPixels( m_window, &m_width, &m_height );
			add( m_surface, { 0, 0, m_width, m_height } );
		}
		for ( const auto& window : m_windows )
			if ( window->requested && window->window != nullptr && ( window->visible || !window->shown ) ) {
				add( window->surface, { window->slot * ui::Ui::c_windowSpacing, 0, window->width, window->height } );
			}
		if ( !surfaces.empty() ) {
			ready &= m_device.present( surfaces, [&]( RICmd& cmd, std::span<const gfx::Target> targets ){
				if ( onRender ) {
					onRender( cmd );
				}
				std::vector<ui::Renderer::Output> outputs;
				for ( size_t i = 0; i < targets.size(); ++i )
					outputs.push_back( { targets[i], areas[i] } );
				m_renderer.render( cmd, outputs, m_ui );
			} );
		}
		else{
			SDL_Delay( 10 ); // nothing waits for the screen
		}
		showWindows();
		if ( !ready ) {
			m_ui.requestRedraw();
			SDL_Delay( 10 );
		}
	}
	m_drawing = false;
}

const std::vector<uint8_t>& Shell::capture(){
	if ( m_pixels.size() != size_t( m_width ) * m_height * 4 || m_ui.takeRedraw() ) {
		draw();
	}
	return m_pixels;
}

std::vector<uint8_t> Shell::capture( const ui::Rect& area ){
	return m_device.capture( area.w, area.h, [&]( RICmd& cmd, const gfx::Target& target ){
		const ui::Renderer::Output output{ target, area };
		m_renderer.render( cmd, { &output, 1 }, m_ui );
	} );
}

// extra windows

/// \brief Pixels of the interface for each unit of the screen, the same in all windows.
float Shell::pixelsPerUnit() const {
	return m_offscreen ? m_scale : SDL_GetWindowPixelDensity( m_window );
}

Shell::WindowPlace Shell::mainPlace() const {
	WindowPlace place;
	if ( m_offscreen ) {
		return { 0, 0, int( m_width / m_scale ), int( m_height / m_scale ) };
	}
	SDL_GetWindowPosition( m_window, &place.x, &place.y );
	SDL_GetWindowSize( m_window, &place.width, &place.height );
	return place;
}

/// \brief Moves a window onto the closest screen.
/// \return true if the place was changed
bool Shell::clampPlace( WindowPlace& place, const WindowOptions& options ) const {
	const WindowPlace old = place, main = mainPlace();
	const int border = options.resizable ? 5 : 0;
	SDL_Rect usable{ main.x + border, main.y, main.width - border * 2, main.height - border }; // simulated windows have the space of those inside of the main one
	const SDL_Rect rect{ place.x, place.y, place.width, place.height };
	if ( !m_offscreen && !SDL_GetDisplayUsableBounds( SDL_GetDisplayForRect( &rect ), &usable ) ) {
		return false;
	}
	const int title = !options.title ? 0 : m_offscreen ? int( m_ui.rowHeight() / m_scale ) : 28;
	place.width = std::clamp( place.width, 1, std::max( 1, usable.w ) );
	place.height = std::clamp( place.height, 1, std::max( 1, usable.h - title ) );
	place.x = std::clamp( place.x, usable.x, usable.x + usable.w - place.width );
	place.y = std::clamp( place.y, usable.y + title, std::max( usable.y + title, usable.y + usable.h - place.height ) );
	return place != old;
}

Shell::WindowPlace Shell::placeFromMain( const ui::Rect& rect ) const {
	const WindowPlace main = mainPlace();
	const float unit = scale() / pixelsPerUnit();
	const auto convert = [unit]( int value ){ return int( std::lround( value * unit ) ); };
	return { main.x + convert( rect.x ), main.y + convert( rect.y ), convert( rect.w ), convert( rect.h ) };
}

mu_Vec2 Shell::mouseInMain() const {
	if ( !hasWindows() ) {
		return { m_ui.mouseX(), m_ui.mouseY() };
	}
	if ( !m_offscreen && m_pressedWindow != nullptr ) {
		float x, y;
		SDL_GetGlobalMouseState( &x, &y );
		const WindowPlace main = mainPlace();
		return { int( ( x - main.x ) * pixelsPerUnit() ), int( ( y - main.y ) * pixelsPerUnit() ) };
	}
	return m_mouseInMain;
}

ui::Rect Shell::rectInMain( const WindowPlace& place ) const {
	const WindowPlace main = mainPlace();
	const float unit = pixelsPerUnit() / scale();
	const auto convert = [unit]( int value ){ return int( std::lround( value * unit ) ); };
	return { convert( place.x - main.x ), convert( place.y - main.y ), convert( place.width ), convert( place.height ) };
}

void Shell::toMain( int& x, int& y ) const {
	const int slot = ui::Ui::windowAt( x );
	for ( const auto& window : m_windows )
		if ( slot != 0 && window->slot == slot ) {
			const WindowPlace main = mainPlace();
			const float density = pixelsPerUnit();
			x += int( std::lround( ( window->place.x - main.x ) * density ) ) - slot * ui::Ui::c_windowSpacing;
			y += int( std::lround( ( window->place.y - main.y ) * density ) );
			return;
		}
}

void Shell::push( ui::Event event ){
	const bool mouse = event.type == ui::Event::MouseMove || event.type == ui::Event::MouseDown || event.type == ui::Event::MouseUp || event.type == ui::Event::Wheel;
	if ( m_offscreen && m_simulateWindows && mouse && !event.relative && !m_ui.modal() ) {
		toMain( event.x, event.y );
		m_mouseInMain = { event.x, event.y };
		const SubWindow* found = nullptr;
		const float density = pixelsPerUnit();
		for ( const bool overlay : { false, true } )
			for ( const auto& window : m_windows )
				if ( const WindowPlace& place = window->place; window->requested && window->overlay == overlay && !window->passive
				  && ui::contains( { int( place.x * density ), int( place.y * density ), window->width, window->height }, event.x, event.y ) ) {
					found = window.get();
				}
		int slot = found != nullptr ? found->slot : 0;
		if ( m_pressedSlot >= 0 && !m_ui.drag.active ) {
			slot = m_pressedSlot;
		}
		for ( const auto& window : m_windows )
			if ( window->slot == slot ) {
				event.x += slot * ui::Ui::c_windowSpacing - int( window->place.x * density );
				event.y -= int( window->place.y * density );
			}
		if ( event.type == ui::Event::MouseDown ) {
			m_pressedSlot = slot;
		}
		else if ( event.type == ui::Event::MouseUp ) {
			m_pressedSlot = -1;
		}
	}
	m_ui.push( std::move( event ) );
}

bool Shell::pressClose(){
	SubWindow* last = nullptr;
	for ( const auto& window : m_windows )
		if ( window->requested && !window->overlay && window->options.title ) {
			last = window.get();
		}
	if ( last != nullptr ) {
		last->closed = true;
		m_ui.requestRedraw();
	}
	return last != nullptr;
}

ui::Rect Shell::windowArea( std::string_view title ) const {
	for ( const auto& window : m_windows )
		if ( window->requested && !window->title.empty() && window->title.find( title ) != std::string::npos ) {
			return { window->slot * ui::Ui::c_windowSpacing, 0, window->width, window->height };
		}
	return {};
}

SDL_Window* Shell::systemWindow( int x ) const {
	const int slot = ui::Ui::windowAt( x );
	for ( const auto& window : m_windows )
		if ( slot != 0 && window->slot == slot && window->window != nullptr ) {
			return window->window;
		}
	return m_window;
}

Shell::SubWindow* Shell::findWindow( SDL_Window* window ) const {
	for ( const auto& sub : m_windows )
		if ( window != nullptr && sub->window == window ) {
			return sub.get();
		}
	return nullptr;
}

/// \brief The window at this place of the screen. The extra ones are always in front of the main one.
SDL_Window* Shell::windowBelow( float x, float y ) const {
	SDL_Window* found = m_window;
	SDL_Window* const focused = SDL_GetKeyboardFocus();
	for ( const auto& sub : m_windows )
		if ( sub->shown && !sub->overlay && x >= sub->applied.x && y >= sub->applied.y && x < sub->applied.x + sub->applied.width && y < sub->applied.y + sub->applied.height ) {
			found = sub->window;
			if ( found == focused ) { // probably in front of the others
				break;
			}
		}
	return found;
}

Shell::SubWindow& Shell::requestWindow( const std::string& name, bool overlay ){
	auto found = std::ranges::find( m_windows, name, []( const auto& window ) -> const std::string& { return window->name; } );
	if ( found == m_windows.end() ) {
		auto window = std::make_unique<SubWindow>();
		window->name = name;
		window->slot = int( m_windows.size() ) + 1; // they are never removed
		window->overlay = overlay;
		found = m_windows.insert( m_windows.end(), std::move( window ) );
	}
	( *found )->requested = true;
	return **found;
}

Shell::WindowState Shell::window( const std::string& name, const std::string& title, WindowPlace& place, const WindowOptions& options ){
	SubWindow& window = requestWindow( name, false );
	window.title = title;
	window.options = options;
	window.raise |= options.raise;
	if ( std::exchange( window.moved, false ) ) {
		place = window.place;
	}
	place.width = std::max( place.width, 1 );
	place.height = std::max( place.height, 1 );
	window.place = place;
	if ( m_offscreen ) {
		clampPlace( window.place, options );
	}
	window.width = int( std::lround( window.place.width * pixelsPerUnit() ) );
	window.height = int( std::lround( window.place.height * pixelsPerUnit() ) );
	const bool closed = std::exchange( window.closed, false );
	if ( closed ) {
		m_ui.requestRedraw(); // the window disappears after a pass without it
	}
	return { { window.slot * ui::Ui::c_windowSpacing, 0, window.width, window.height }, closed };
}

ui::Rect Shell::placeOverlay( int index, const ui::Rect& anchor, int width, int height, bool beside ){
	const float density = pixelsPerUnit();
	const WindowPlace main = mainPlace();
	int x = anchor.x, y = anchor.y;
	toMain( x, y );
	// in units of the screen
	const int left = main.x + int( std::floor( x / density ) ), right = main.x + int( std::ceil( ( x + anchor.w ) / density ) );
	const int top = main.y + int( std::floor( y / density ) ), bottom = main.y + int( std::ceil( ( y + anchor.h ) / density ) );
	SDL_Rect screen{ main.x, main.y, main.width, main.height };
	if ( !m_offscreen ) {
		const SDL_Point point{ left, top };
		SDL_GetDisplayUsableBounds( SDL_GetDisplayForPoint( &point ), &screen );
	}
	SubWindow& window = requestWindow( "!overlay" + std::to_string( index ), true );
	window.options = { .title = false, .resizable = false };
	window.passive = index == 0;
	WindowPlace& place = window.place;
	place.width = std::clamp( int( std::ceil( width / density ) ), 1, std::max( 1, screen.w ) );
	place.height = std::clamp( int( std::ceil( height / density ) ), 1, std::max( 1, screen.h ) );
	place.x = beside ? right : left;
	place.y = beside ? top : bottom;
	if ( beside && place.x + place.width > screen.x + screen.w ) {
		place.x = left - place.width;
	}
	if ( !beside && place.y + place.height > screen.y + screen.h && top - place.height >= screen.y ) {
		place.y = top - place.height;
	}
	place.x = std::clamp( place.x, screen.x, screen.x + screen.w - place.width );
	place.y = std::clamp( place.y, screen.y, screen.y + screen.h - place.height );
	window.width = int( std::lround( place.width * density ) );
	window.height = int( std::lround( place.height * density ) );
	return { window.slot * ui::Ui::c_windowSpacing, 0, window.width, window.height };
}

/// \brief Finds out what the user has done to the windows.
void Shell::observeWindows(){
	for ( const auto& window : m_windows )
	{
		if ( !window->shown || window->overlay ) {
			continue;
		}
		WindowPlace place;
		SDL_GetWindowPosition( window->window, &place.x, &place.y );
		SDL_GetWindowSize( window->window, &place.width, &place.height );
		if ( place != window->applied ) {
			window->applied = window->place = place;
			window->moved = true;
		}
	}
}

void Shell::createSystemWindow( SubWindow& window ){
	SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN | SDL_WINDOW_UTILITY;
#if defined( __APPLE__ )
	flags |= SDL_WINDOW_METAL;
#endif
	if ( window.options.resizable ) {
		flags |= SDL_WINDOW_RESIZABLE;
	}
	if ( !window.options.title ) {
		flags |= SDL_WINDOW_BORDERLESS | SDL_WINDOW_NOT_FOCUSABLE;
	}
	window.window = SDL_CreateWindow( window.title.c_str(), window.place.width, window.place.height, flags );
	if ( window.window == nullptr ) {
		globalErrorStream() << "shell: failed to create a window: " << SDL_GetError() << '\n';
		return;
	}
	if ( !createSurface( window.window, window.metalView, window.surface, window.width, window.height ) ) {
		destroySystemWindow( window );
		return;
	}
	if ( window.options.title ) {
		SDL_StartTextInput( window.window );
		SDL_SetWindowMinimumSize( window.window, 100, 40 );
	}
#if defined( __APPLE__ )
	const id system = static_cast<id>( SDL_GetPointerProperty( SDL_GetWindowProperties( window.window ), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr ) );
	const auto set = [system]( const char* name, long value ){
		reinterpret_cast<void ( * )( id, SEL, long )>( objc_msgSend )( system, sel_registerName( name ), value );
	};
	// NSWindowCollectionBehaviorFullScreenAuxiliary and MoveToActiveSpace: also next to a full screen main window
	set( "setCollectionBehavior:", 1 << 8 | 1 << 1 );
	if ( window.overlay ) {
		set( "setLevel:", 101 ); // NSPopUpMenuWindowLevel
		set( "setIgnoresMouseEvents:", window.passive );
	}
#endif
	if ( !window.overlay ) {
		SDL_SetWindowAlwaysOnTop( window.window, m_topmost );
	}
}

void Shell::destroySystemWindow( SubWindow& window ){
	m_device.destroySurface( window.surface );
#if defined( __APPLE__ )
	if ( window.metalView != nullptr ) {
		SDL_Metal_DestroyView( std::exchange( window.metalView, nullptr ) );
	}
#endif
	if ( window.window != nullptr ) {
		SDL_DestroyWindow( std::exchange( window.window, nullptr ) );
	}
}

/// \brief Creates, moves and hides windows as the last pass has asked for. New ones are shown later, when they have a content.
void Shell::applyWindows(){
	bool focusLost = false;
	for ( const auto& pointer : m_windows )
	{
		SubWindow& window = *pointer;
		if ( !window.requested ) {
			if ( std::exchange( window.shown, false ) ) {
				focusLost |= ( SDL_GetWindowFlags( window.window ) & SDL_WINDOW_INPUT_FOCUS ) != 0;
				SDL_HideWindow( window.window );
				if ( m_pressedWindow == window.window ) {
					m_pressedWindow = nullptr;
				}
				if ( m_lastWindow == window.window ) {
					m_lastWindow = nullptr;
				}
			}
			window.raise = window.closed = window.moved = false;
			continue;
		}
		if ( window.window == nullptr ) {
			createSystemWindow( window );
			if ( window.window == nullptr ) {
				continue;
			}
			window.applied = {};
		}
		if ( SDL_GetWindowTitle( window.window ) != window.title ) {
			SDL_SetWindowTitle( window.window, window.title.c_str() );
		}
		WindowPlace place = window.place;
		if ( !window.shown && !window.overlay ) { // the screen may be gone
			if ( clampPlace( place, window.options ) ) {
				window.place = place;
				window.moved = true;
				m_ui.requestRedraw();
			}
		}
		if ( place == window.applied ) {
			continue;
		}
		if ( place.width != window.applied.width || place.height != window.applied.height ) {
			SDL_SetWindowSize( window.window, place.width, place.height );
		}
		SDL_SetWindowPosition( window.window, place.x, place.y );
		window.applied = place;
	}
	if ( focusLost ) {
		SDL_RaiseWindow( m_window );
	}
}

void Shell::showWindows(){
	for ( const auto& pointer : m_windows )
	{
		SubWindow& window = *pointer;
		if ( !window.requested || window.window == nullptr ) {
			continue;
		}
		if ( !std::exchange( window.shown, true ) ) {
			window.visible = true;
			SDL_ShowWindow( window.window );
		}
		if ( std::exchange( window.raise, false ) && window.options.title ) {
			SDL_RaiseWindow( window.window );
		}
	}
}

/// \brief Extra windows are in front of the main one, but not of other programs and of dialogs, which are inside of the main window.
void Shell::updateActivation(){
	if ( m_offscreen || !m_shown ) {
		return;
	}
	SDL_Window* const focus = SDL_GetKeyboardFocus();
	const bool modal = m_ui.modal();
	const bool any = std::ranges::any_of( m_windows, []( const auto& window ){ return window->shown && !window->overlay; } );
	if ( std::exchange( m_active, focus != nullptr ) && focus == nullptr ) {
		m_ui.closePopups(); // these are in front of everything
	}
	const bool topmost = m_active && !modal;
	if ( std::exchange( m_topmost, topmost ) != topmost ) {
		for ( const auto& window : m_windows )
			if ( window->window != nullptr && !window->overlay ) {
				SDL_SetWindowAlwaysOnTop( window->window, topmost );
			}
	}
	if ( std::exchange( m_wasModal, modal ) != modal && any && m_active ) {
		if ( modal ) {
			m_focusBeforeModal = focus;
			SDL_RaiseWindow( m_window );
		}
		else{
			const SubWindow* window = findWindow( std::exchange( m_focusBeforeModal, nullptr ) );
			if ( window != nullptr && window->shown ) {
				SDL_RaiseWindow( window->window );
			}
		}
	}
}

void Shell::handleWindow( const SDL_Event& event, SubWindow& window ){
	switch ( event.type )
	{
	case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
		window.closed = !m_ui.modal();
		break;
	case SDL_EVENT_WINDOW_MINIMIZED:
	case SDL_EVENT_WINDOW_OCCLUDED:
		window.visible = false;
		return;
	case SDL_EVENT_WINDOW_EXPOSED:
	case SDL_EVENT_WINDOW_RESTORED:
		window.visible = true;
		break;
	case SDL_EVENT_WINDOW_MOVED:
		if ( !window.overlay && m_ui.popupOpen() ) {
			m_ui.closePopups(); // they would stay where they are
		}
		break;
	case SDL_EVENT_WINDOW_FOCUS_GAINED:
		m_ui.post( [this, name = window.name]{
			if ( onWindowFocus ) {
				onWindowFocus( name );
			}
		} );
		break;
	case SDL_EVENT_WINDOW_FOCUS_LOST:
		m_focusLost = true;
		break;
	default:
		break;
	}
	m_ui.requestRedraw();
}

void Shell::step( bool wait ){
	show();
	SDL_Event event;
	bool redraw = m_ui.takeRedraw();
	if ( !redraw && SDL_WaitEventTimeout( &event, wait ? waitTime() : 0 ) ) {
		handle( event );
		if ( event.type == SDL_EVENT_USER ) { // somebody waits for a frame
			redraw = true;
		}
	}
	while ( SDL_PollEvent( &event ) )
		handle( event );
	if ( std::exchange( m_focusLost, false ) && SDL_GetKeyboardFocus() == nullptr ) { // else another window of the editor has got it
		m_pressedWindow = nullptr;
		if ( onFocusLost ) {
			m_ui.post( onFocusLost );
		}
		ui::Event out;
		out.type = ui::Event::FocusLost;
		out.key.mods = modifiers( SDL_GetModState() );
		m_ui.push( std::move( out ) );
	}
	updateActivation();
	runTimers();
	redraw |= m_ui.takeRedraw() || m_ui.animating();
	if ( redraw ) {
		draw();
	}
}

void Shell::frame(){
	step( true );
}

void Shell::processEvents(){
	step( false );
}

int Shell::run(){
	m_running = true;
	m_result = 0;
	m_ui.requestRedraw();
	while ( m_running )
		frame();
	return m_result;
}

Shell& globalShell(){
	static Shell& shell = *new Shell;
	return shell;
}

Shell::FileAnswer Shell::fileDialog( FileDialog type, const std::string& title, const std::string& path, const std::vector<FileFilter>& filters, bool multiple ){
	if ( m_offscreen ) {
		if ( onFileDialog ) {
			return onFileDialog( title, path, filters );
		}
		globalErrorStream() << "shell: there are no file dialogs without a window\n";
		return {};
	}
	struct State
	{
		FileAnswer answer;
		bool done{};
		SDL_Mutex* mutex{ SDL_CreateMutex() }; // the callback may run in any thread
	} state;
	std::vector<SDL_DialogFileFilter> sdlFilters;
	for ( const FileFilter& filter : filters )
		sdlFilters.push_back( { filter.name, filter.extensions } );
	const SDL_DialogFileCallback callback = []( void* userdata, const char* const* files, int filter ){
		State& state = *static_cast<State*>( userdata );
		SDL_LockMutex( state.mutex );
		if ( files == nullptr ) {
			globalErrorStream() << "shell: file dialog: " << SDL_GetError() << '\n';
		}
		for ( ; files != nullptr && *files != nullptr; ++files )
			state.answer.files.push_back( *files );
		state.answer.filter = filter;
		state.done = true;
		SDL_UnlockMutex( state.mutex );
		SDL_Event wake{};
		wake.type = SDL_EVENT_USER;
		SDL_PushEvent( &wake );
	};
	const SDL_PropertiesID options = SDL_CreateProperties();
	SDL_SetPointerProperty( options, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, m_window );
	if ( !title.empty() ) {
		SDL_SetStringProperty( options, SDL_PROP_FILE_DIALOG_TITLE_STRING, title.c_str() );
	}
	if ( !path.empty() ) {
		SDL_SetStringProperty( options, SDL_PROP_FILE_DIALOG_LOCATION_STRING, path.c_str() );
	}
	if ( !sdlFilters.empty() ) {
		SDL_SetPointerProperty( options, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, sdlFilters.data() );
		SDL_SetNumberProperty( options, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, Sint64( sdlFilters.size() ) );
	}
	SDL_SetBooleanProperty( options, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, multiple );
	SDL_ShowFileDialogWithProperties( type == FileDialog::Open ? SDL_FILEDIALOG_OPENFILE : type == FileDialog::Save ? SDL_FILEDIALOG_SAVEFILE : SDL_FILEDIALOG_OPENFOLDER, callback, &state, options );
	m_ui.runModal( [&]{ // blocks the interface meanwhile
		SDL_LockMutex( state.mutex );
		const bool done = state.done;
		SDL_UnlockMutex( state.mutex );
		return !done;
	} );
	SDL_DestroyProperties( options );
	SDL_DestroyMutex( state.mutex );
	return state.answer;
}

std::vector<std::string> Shell::openFiles( const std::string& title, const std::string& path, const std::vector<FileFilter>& filters, bool multiple ){
	return fileDialog( FileDialog::Open, title, path, filters, multiple ).files;
}

std::string Shell::saveFile( const std::string& title, const std::string& path, const std::vector<FileFilter>& filters, int* chosenFilter ){
	const FileAnswer answer = fileDialog( FileDialog::Save, title, path, filters, false );
	if ( chosenFilter != nullptr ) {
		*chosenFilter = answer.filter;
	}
	return answer.files.empty() ? std::string() : answer.files[0];
}

std::string Shell::chooseFolder( const std::string& title, const std::string& path ){
	const std::vector<std::string> files = fileDialog( FileDialog::Folder, title, path, {}, false ).files;
	return files.empty() ? std::string() : files[0];
}
}
