#pragma once

/// \file
/// \brief Window, input, timers and system dialogs with SDL3; drives a Ui.

#include "ui/ui.h"
#include "ui/renderer.h"
#include "gfx/device.h"

#include <functional>
#include <string>
#include <vector>

struct SDL_Window;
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
	void shutdown();

	/// \brief Runs until quit() is called.
	void run( std::function<void()> build );
	void quit(){
		m_running = false;
	}
	/// \brief Handles pending events and draws, if something has changed. Sleeps when idle.
	void frame();

	/// \brief Asked before the window closes.
	std::function<bool()> onClose;
	/// \brief Records rendering of views before the UI is drawn.
	std::function<void( RICmd& )> onRender;

	/// \return id for removeTimer()
	int addTimer( unsigned milliseconds, bool repeat, std::function<void()> callback );
	void removeTimer( int id );

	/// \brief Hides the cursor and reports relative motion, for dragging without limits.
	void captureMouse( bool capture );
	void setTitle( const std::string& title );

	// system dialogs; must not be called from a build function. The result is empty if cancelled
	std::vector<std::string> openFiles( const std::string& path, const std::vector<FileFilter>& filters, bool multiple = false );
	std::string saveFile( const std::string& path, const std::vector<FileFilter>& filters );
	std::string chooseFolder( const std::string& path );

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
	};
	enum class FileDialog { Open, Save, Folder };

	void handle( const SDL_Event& event );
	void draw();
	void runTimers();
	int waitTime() const;
	std::vector<std::string> fileDialog( FileDialog type, const std::string& path, const std::vector<FileFilter>& filters, bool multiple );

	SDL_Window* m_window{};
	void* m_metalView{};
	gfx::Device m_device;
	ui::Renderer m_renderer;
	ui::Ui m_ui;
	std::function<void()> m_build;
	std::vector<Timer> m_timers;
	int m_nextTimer = 1;
	bool m_running{};
	bool m_drawing{};
	bool m_visible{ true };
};
}
