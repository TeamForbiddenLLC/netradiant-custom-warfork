#pragma once

/// \file
/// \brief Base of all views that draw with gfx::DrawContext: 2D views, camera, texture browser and so on.

#include "gfx/draw_ri.h"
#include "gtkutil/event.h"
#include "shell/shell.h"

#include <memory>
#include <string>

class ViewWidget
{
public:
	/// \param depth has a depth buffer
	explicit ViewWidget( const char* name, bool depth = true );
	virtual ~ViewWidget();
	ViewWidget( const ViewWidget& ) = delete;
	ViewWidget& operator=( const ViewWidget& ) = delete;

	/// \brief The view that was constructed with \p name; null if there is none. For scripts.
	static ViewWidget* find( const std::string& name );

	/// \brief Shows the view in \p rect and handles its input. Has to be called for each frame in which the view is visible.
	void build( ui::Ui& ui, const ui::Rect& rect );
	/// \brief Asks for paint(), which runs once before the next frame.
	void queueDraw();
	/// \brief Asks for paintOverlay() only.
	void queueOverlay();

	/// \brief Size in pixels; 0 until the view has been visible.
	int width() const {
		return m_width;
	}
	int height() const {
		return m_height;
	}
	/// \brief Pixels per unit of the interface: 2 on high resolution displays. For sizes of handles and text.
	float scale() const;
	bool visible() const;
	/// \brief The mouse is over the view.
	bool hovered() const {
		return m_hovered;
	}
	/// \brief Position of the mouse in the view.
	int mouseX() const;
	int mouseY() const;

	/// \brief The view that was clicked last. This is not the keyboard focus: shortcuts work regardless of it.
	bool hasFocus() const {
		return s_focus == this;
	}
	void setFocus();
	void setCursor( shell::Shell::Cursor cursor );

	/// \brief Draws all visible views that have to be drawn. Called by the shell before it draws the interface.
	static void renderAll( RICmd& cmd );
	/// \brief Lets all views calculate their layout again and draws them. Has to be called when the size of the text has changed.
	static void layoutAll();
	/// \brief Has to be called when the window has lost the focus.
	/// A dialog, a popup, a text field and hiding the view also end what the frozen pointer does, as they take the focus from the view.
	static void focusLost();

protected:
	/// \brief Draws the view. The previous content is still there; call context.clear() first, unless it is useful.
	virtual void paint( gfx::DrawContext& context ) = 0;
	/// \brief Draws on top of what paint() has drawn, without changing it. There is no depth buffer.
	/// \return false if there is no overlay
	virtual bool hasOverlay() const {
		return false;
	}
	virtual void paintOverlay( gfx::DrawContext& context ){}
	/// \brief 1, 2, 4 or 8
	virtual int samples() const {
		return 1;
	}
	/// \brief The size has changed. paint() follows.
	virtual void resized( int width, int height ){}

	// Input. The handlers run outside of build functions, so they may do anything, including modal dialogs.
	// A view gets all events from the first press inside of it until all buttons are released.
	virtual void mousePress( const MouseEvent& event ){}
	virtual void mouseRelease( const MouseEvent& event ){}
	virtual void mouseMove( const MouseEvent& event ){}
	virtual void wheel( const WheelEvent& event ){}
	/// \brief The handlers have got everything that has arrived. Handle deferred motion here, so that the next frame shows it.
	virtual void eventsHandled(){}
	/// \brief Sideways scrolling is as good as the wheel. Some systems scroll sideways while a modifier is pressed.
	virtual bool wheelSideways() const {
		return false;
	}
	virtual void focusIn(){}
	/// \brief The mouse has left the view.
	virtual void mouseLeave(){}

private:
	void dispatch( const ui::Event& event );
	void releaseButtons();
	void render( RICmd& cmd );

	const std::string m_name;
	const bool m_depth;
	std::unique_ptr<gfx::View> m_view;
	gfx::TextureId m_texture{};
	int m_width{}, m_height{};
	int m_x{}, m_y{};
	uint8_t m_buttons{};
	shell::Shell::Cursor m_cursor{};
	uint64_t m_builtFrame{};
	bool m_hovered{};
	bool m_paint{ true }, m_overlay{ true };
	std::shared_ptr<bool> m_alive;
	static ViewWidget* s_focus;
};

/// \brief Creates the device of GlobalDraw(). Needs the shell.
bool Draw_init();
void Draw_shutdown();
/// \brief Registers the command and the preference for the size of the text in the views.
void ViewFont_construct();
