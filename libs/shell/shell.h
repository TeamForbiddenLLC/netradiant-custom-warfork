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
	enum class FileDialog { Open, Save, Folder };

	void handle( const SDL_Event& event );
	void updatePlacement();
	void step( bool wait );
	void applyCursor();
	void draw();
	void render( RICmd& cmd, const gfx::Target& target );
	bool initInterface( const std::string& dataPath );
	void runTimers();
	int waitTime() const;
	FileAnswer fileDialog( FileDialog type, const std::string& title, const std::string& path, const std::vector<FileFilter>& filters, bool multiple );

	SDL_Window* m_window{};
	void* m_metalView{};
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
