#pragma once

/// \file
/// \brief Window, input, timers and system dialogs with SDL3; drives a Ui.

#include "ui/ui.h"
#include "ui/renderer.h"
#include "gfx/device.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

struct SDL_Window;
struct SDL_Cursor;
union SDL_Event;

namespace shell
{
struct FileFilter
{
	const char* name;
	const char* extensions; // separated by ';', without dots
};

class Shell
{
public:
	/// \param dataPath directory of fonts/, bitmaps/ and shaders/, with trailing slash
	bool init( const char* title, int width, int height, const std::string& dataPath );
	/// \brief Works without a window, for tests. Input comes from ui().push() only; capture() gets the image.
	/// \param width,height size in pixels
	bool initOffscreen( int width, int height, float scale, const std::string& dataPath );
	void shutdown();
	/// \brief Pixels per unit of the interface. Valid before the first frame, unlike Ui::px().
	float scale() const;
	bool offscreen() const {
		return m_offscreen;
	}
	/// \brief Shows a picture (SVG) in the middle of the screen until show(). Call before init().
	void showSplash( const std::string& path );
	/// \brief Icon of the window and the application: a PNG image in an .ico file. Call after init().
	void setIcon( const std::string& path );
	struct Placement
	{
		int x{}, y{}, width{}, height{}; ///< of the normal window, not of the maximized one. No place if the width is 0
		bool maximized{}, fullscreen{};
	};
	/// \brief Call between init() and show(). A place that is on no screen any more is not used.
	void setPlacement( const Placement& placement );
	/// \brief The last one, also after shutdown().
	const Placement& placement() const {
		return m_placement;
	}
	/// \brief The window is hidden until this is called, or until something is drawn: run(), processEvents() or a dialog.
	void show();
	bool initialized() const {
		return m_initialized;
	}

	/// \brief Sets the main interface. Modal dialogs also work without one.
	// extra windows

	/// \brief Place of a window in units of the screen, without its title bar.
	struct WindowPlace
	{
		int x{}, y{}, width{}, height{};
		bool operator==( const WindowPlace& ) const = default;
	};
	struct WindowOptions
	{
		bool title = true; ///< title bar of the system. Windows without one never get the keyboard
		bool resizable = true;
		bool raise = false; ///< put it in front and give it the keyboard
	};
	struct WindowState
	{
		ui::Rect area; ///< build the content here
		bool closed{}; ///< the close button was pressed
	};
	/// \brief Whether window() works. Offscreen this is only the case after simulateWindows().
	bool hasWindows() const {
		return m_initialized && ( !m_offscreen || m_simulateWindows );
	}
	/// \brief The place of the main window is known.
	bool ready() const {
		return m_offscreen || m_ready;
	}
	void simulateWindows( bool simulate ){
		m_simulateWindows = simulate;
		m_ui.requestRedraw();
	}
	/// \brief Shows a window of the system as long as this is called in each build function. It shows \c area of the interface.
	/// \param name unique
	/// \param place changing it moves the window. It is changed if the user does that
	WindowState window( const std::string& name, const std::string& title, WindowPlace& place, const WindowOptions& options );
	/// \brief Place on the screen for something at \p rect in the main window. \p rect is in units of the interface.
	WindowPlace placeFromMain( const ui::Rect& rect ) const;
	/// \brief The opposite.
	ui::Rect rectInMain( const WindowPlace& place ) const;
	/// \brief Converts a position in any window to one of the main window, also if it is outside of it.
	void toMain( int& x, int& y ) const;
	/// \brief Where the mouse is in units of the main window, also if its window is moved meanwhile.
	/// While a button is held it is the current place on the screen: a window that follows the mouse gets no events for that.
	mu_Vec2 mouseInMain() const;
	/// \brief For simulated windows: input at a place of the main window goes to the window in front of it, like on a screen.
	void push( ui::Event event );
	/// \brief For simulated windows: presses the close button of the last one with a title.
	bool pressClose();
	/// \brief Another window of the program has got the keyboard: its name, or an empty one for the main window.
	std::function<void( const std::string& name )> onWindowFocus;
	/// \brief Area of the shown window with this title, else an empty one. For tests.
	ui::Rect windowArea( std::string_view title ) const;

	void setBuild( std::function<void()> build ){
		m_build = std::move( build );
		m_ui.requestRedraw();
	}
	/// \brief Runs until quit() is called.
	/// \return value given to quit()
	int run();
	void quit( int result = 0 ){
		m_running = false;
		m_result = result;
	}
	/// \brief Handles what is pending and draws once, without waiting. For long operations; must not be called from a build function.
	void processEvents();
	/// \brief Handles pending events and draws, if something has changed. Sleeps when idle.
	void frame();

	/// \brief Asked before the window closes.
	std::function<bool()> onClose;
	/// \brief Another window has got the keyboard. Runs outside of the build function.
	std::function<void()> onFocusLost;
	/// \brief Records rendering of views before the UI is drawn.
	std::function<void( RICmd& )> onRender;

	/// \return id for removeTimer()
	int addTimer( unsigned milliseconds, bool repeat, std::function<void()> callback );
	void removeTimer( int id );

	/// \brief The last frame as RGBA8, only with initOffscreen(). Draws one if there is none yet.
	const std::vector<uint8_t>& capture();
	/// \brief The same for an extra window.
	std::vector<uint8_t> capture( const ui::Rect& area );
	int width() const {
		return m_width;
	}
	int height() const {
		return m_height;
	}
	void setSize( int width, int height );
	void toggleFullscreen();

	/// \brief Hides the cursor and reports relative motion, for dragging without limits. The motion is in units of the interface, not in pixels.
	/// Other events report the place where the mouse was captured; it returns there at the end.
	void captureMouse( bool capture );
	bool mouseCaptured() const {
		return m_mouseCaptured;
	}
	/// \brief Moves the cursor, also offscreen. The position is in pixels of the window.
	void warpMouse( int x, int y );
	/// \brief Any button is pressed.
	bool mouseDown() const;
	enum class Cursor { Arrow, Pointing, Crosshair, Move, SizeH, SizeV, SizeNWSE, SizeNESW };
	/// \brief Has to be called for each frame in which the cursor is not an arrow.
	void setCursor( Cursor cursor ){
		m_wantedCursor = cursor;
	}
	void setTitle( const std::string& title );
	/// \brief Gives the window the keyboard, if another one has it.
	void activate();

	// system dialogs; must not be called from a build function. The result is empty if cancelled
	std::vector<std::string> openFiles( const std::string& title, const std::string& path, const std::vector<FileFilter>& filters, bool multiple = false );
	/// \param chosenFilter receives the index of the filter that the user has chosen; -1 if the system doesn't tell it, like macOS
	std::string saveFile( const std::string& title, const std::string& path, const std::vector<FileFilter>& filters, int* chosenFilter = nullptr );
	std::string chooseFolder( const std::string& title, const std::string& path );

	struct FileAnswer
	{
		std::vector<std::string> files;
		int filter{ -1 };
	};
	/// \brief Answers file dialogs without a window, for tests. They are cancelled if it is not set.
	std::function<FileAnswer( const std::string& title, const std::string& path, const std::vector<FileFilter>& filters )> onFileDialog;

	ui::Ui& ui(){
		return m_ui;
	}
	ui::Renderer& renderer(){
		return m_renderer;
	}
	gfx::Device& device(){
		return m_device;
	}
	SDL_Window* window(){
		return m_window;
	}

private:
	struct Timer
	{
		int id;
		unsigned interval;
		bool repeat;
		uint64_t due;
		std::function<void()> callback;
		bool running{}; // it may open a dialog, which runs the timers
	};
	struct SubWindow
	{
		std::string name, title;
		int slot; // the area is at slot * ui::Ui::c_windowSpacing
		WindowOptions options;
		bool overlay{}; // popup or tooltip
		bool passive{}; // tooltip: the mouse goes through
		WindowPlace place; // that is wanted
		WindowPlace applied; // of the system window as far as we know
		bool moved{}; // by the user
		bool requested{}, raise{}, closed{};
		bool shown{}, visible{ true };
		int width{}, height{}; // in pixels of the interface
		SDL_Window* window{};
		void* metalView{};
		gfx::Surface surface;
	};
	enum class FileDialog { Open, Save, Folder };

	void handle( const SDL_Event& event );
	void handleWindow( const SDL_Event& event, SubWindow& window );
	SDL_Window* windowBelow( float x, float y ) const;
	void updatePlacement();
	void step( bool wait );
	SubWindow& requestWindow( const std::string& name, bool overlay );
	ui::Rect placeOverlay( int index, const ui::Rect& anchor, int width, int height, bool beside );
	void observeWindows();
	void applyWindows();
	void showWindows();
	void createSystemWindow( SubWindow& window );
	void destroySystemWindow( SubWindow& window );
	void updateActivation();
	SDL_Window* systemWindow( int x ) const;
	SubWindow* findWindow( SDL_Window* window ) const;
	WindowPlace mainPlace() const;
	bool clampPlace( WindowPlace& place, const WindowOptions& options ) const;
	float pixelsPerUnit() const;
	bool createSurface( SDL_Window* window, void*& metalView, gfx::Surface& surface, int width, int height );
	void applyCursor();
	void draw();
	bool initInterface( const std::string& dataPath );
	void runTimers();
	int waitTime() const;
	FileAnswer fileDialog( FileDialog type, const std::string& title, const std::string& path, const std::vector<FileFilter>& filters, bool multiple );

	SDL_Window* m_window{};
	void* m_metalView{};
	gfx::Surface m_surface;
	std::vector<std::unique_ptr<SubWindow>> m_windows;
	bool m_simulateWindows{};
	bool m_ready{};
	bool m_focusLost{};
	mu_Vec2 m_mouseInMain{};
	int m_pressedSlot = -1; // while they are simulated
	SDL_Window* m_pressedWindow{}; // gets the motion while a button is held
	SDL_Window* m_lastWindow{}; // of the last mouse event
	SDL_Window* m_capturedWindow{};
	SDL_Window* m_focusBeforeModal{};
	bool m_active{ true }, m_topmost{ true }, m_wasModal{};
	gfx::Device m_device;
	ui::Renderer m_renderer;
	ui::Ui m_ui;
	std::function<void()> m_build;
	std::vector<Timer> m_timers;
	int m_nextTimer = 1;
	std::vector<uint8_t> m_pixels;
	int m_width{}, m_height{}; // only offscreen, or as of the last frame
	float m_scale{ 1 };
	int m_result{};
	bool m_offscreen{};
	bool m_initialized{};
	bool m_running{};
	bool m_drawing{};
	bool m_visible{ true };
	bool m_shown{};
	Placement m_placement;
	SDL_Window* m_splash{};
	bool m_mouseCaptured{};
	int m_captureX{}, m_captureY{};
	float m_motionX{}, m_motionY{}; // fractions that were not reported yet
	Cursor m_cursor{}, m_wantedCursor{};
	std::vector<SDL_Cursor*> m_cursors;
};

/// \brief The one of the program. It is never destroyed, so timers of static objects can use it at any time.
Shell& globalShell();

/// \brief Timer of the global shell with a fixed callback.
class CallbackTimer
{
	std::function<void()> m_callback;
	unsigned m_interval;
	bool m_repeat;
	int m_id{};
public:
	explicit CallbackTimer( std::function<void()> callback, unsigned milliseconds = 0, bool repeat = false )
		: m_callback( std::move( callback ) ), m_interval( milliseconds ), m_repeat( repeat ){
	}
	CallbackTimer( const CallbackTimer& ) = delete;
	CallbackTimer& operator=( const CallbackTimer& ) = delete;
	~CallbackTimer(){
		stop();
	}
	/// \brief Starts again if it is active already.
	void start(){
		stop();
		m_id = globalShell().addTimer( m_interval, m_repeat, [this]{
			if ( !m_repeat ) {
				m_id = 0;
			}
			m_callback();
		} );
	}
	void start( unsigned milliseconds ){
		m_interval = milliseconds;
		start();
	}
	void stop(){
		if ( m_id != 0 ) {
			globalShell().removeTimer( std::exchange( m_id, 0 ) );
		}
	}
	bool active() const {
		return m_id != 0;
	}
	/// \brief Runs the callback now instead of later.
	void flush(){
		stop();
		m_callback();
	}
};
}
