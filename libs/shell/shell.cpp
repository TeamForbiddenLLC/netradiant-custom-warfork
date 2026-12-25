#include "shell.h"

#if defined( __APPLE__ )
#include <objc/message.h>
#include <objc/runtime.h>
#endif
#include <SDL3/SDL.h>
#if defined( __APPLE__ )
#include <SDL3/SDL_metal.h>
#endif

#include "stream/textstream.h"
#include "itextstream.h"

#include <algorithm>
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

	RIWindowHandle handle{};
	const SDL_PropertiesID properties = SDL_GetWindowProperties( m_window );
#if defined( __APPLE__ )
	(void)properties;
	m_metalView = SDL_Metal_CreateView( m_window );
	if ( m_metalView == nullptr ) {
		return failed( "failed to create a Metal view" );
	}
	handle.type = RI_WINDOW_METAL;
	handle.metal.caMetalLayer = SDL_Metal_GetLayer( m_metalView );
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
	int pixelWidth, pixelHeight;
	SDL_GetWindowSizeInPixels( m_window, &pixelWidth, &pixelHeight );
	if ( !m_device.setWindow( handle, pixelWidth, pixelHeight ) ) {
		globalErrorStream() << "shell: failed to create a swapchain\n";
		return false;
	}
	if ( !initInterface( dataPath ) ) {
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

bool Shell::initInterface( const std::string& dataPath ){
	if ( !m_renderer.init( m_device, dataPath + "shaders/" ) || !m_ui.init( dataPath ) ) {
		return false;
	}
	m_ui.pump = [this]{
		frame();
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
	m_renderer.shutdown();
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
	if ( !m_offscreen && !( SDL_GetWindowFlags( m_window ) & SDL_WINDOW_INPUT_FOCUS ) ) {
		SDL_RaiseWindow( m_window );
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
		SDL_SetWindowRelativeMouseMode( m_window, capture );
		SDL_FlushEvent( SDL_EVENT_MOUSE_MOTION ); // of the other mode
	}
	if ( !capture ) {
		warpMouse( m_captureX, m_captureY );
	}
}

void Shell::warpMouse( int x, int y ){
	if ( !m_offscreen ) {
		const float density = SDL_GetWindowPixelDensity( m_window );
		SDL_WarpMouseInWindow( m_window, x / density, y / density );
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
	if ( event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST && event.window.windowID != SDL_GetWindowID( m_window ) ) {
		return; // of the splash screen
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
	}
	const float density = SDL_GetWindowPixelDensity( m_window );
	ui::Event out;
	out.key.mods = modifiers( SDL_GetModState() );
	const auto place = [&]( float x, float y ){ // the system moves the position of a captured mouse on
		out.x = m_mouseCaptured ? m_captureX : int( x * density );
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
	case SDL_EVENT_WINDOW_FOCUS_LOST:
		out.type = ui::Event::FocusLost;
		if ( onFocusLost ) {
			m_ui.post( onFocusLost );
		}
		break;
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
		place( event.button.x, event.button.y );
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

void Shell::render( RICmd& cmd, const gfx::Target& target ){
	if ( onRender ) {
		onRender( cmd );
	}
	m_renderer.render( cmd, target, m_ui );
}

void Shell::draw(){
	if ( m_drawing || !m_initialized ) {
		return;
	}
	if ( !m_offscreen ) {
		SDL_GetWindowSizeInPixels( m_window, &m_width, &m_height );
	}
	if ( m_width <= 0 || m_height <= 0 ) {
		return;
	}
	m_ui.update( m_width, m_height, scale(), [this]{
		m_wantedCursor = Cursor::Arrow;
		if ( m_build ) {
			m_build();
		}
	} );
	applyCursor();
	if ( !m_visible || !m_initialized ) {
		return;
	}
	// posted actions may have opened a dialog, which draws its own frames, and changed the window
	const auto record = [this]( RICmd& cmd, const gfx::Target& target ){
		render( cmd, target );
	};
	m_drawing = true;
	if ( m_offscreen ) {
		m_pixels = m_device.capture( m_width, m_height, record );
	}
	else{
		SDL_GetWindowSizeInPixels( m_window, &m_width, &m_height );
		if ( !m_device.resize( m_width, m_height ) || !m_device.present( record ) ) {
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
