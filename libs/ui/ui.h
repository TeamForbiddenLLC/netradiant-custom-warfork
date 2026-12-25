#pragma once

/// \file
/// \brief Immediate mode user interface on top of microui.
///
/// Ui::update() calls a build function, which describes the whole interface each time by calling the widget functions.
/// Widgets return what happened to them. All coordinates are pixels; use Ui::px() for sizes.
/// Things that change the interface at large or open modal dialogs must not run inside of the build function:
/// pass them to Ui::post(). Menu items and shortcuts are meant to be used this way.

#include "microui/microui.h"

#include "atlas.h"
#include "keys.h"
#include "renderer.h"
#include "textedit.h"

#include <functional>
#include <unordered_map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{
using Rect = mu_Rect;
using Color = mu_Color;
using Id = mu_Id;

constexpr Color rgb( int r, int g, int b, int a = 255 ){
	return { static_cast<unsigned char>( r ), static_cast<unsigned char>( g ), static_cast<unsigned char>( b ), static_cast<unsigned char>( a ) };
}
inline bool contains( const Rect& r, int x, int y ){
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}
inline Rect inset( const Rect& r, int n ){
	return { r.x + n, r.y + n, std::max( 0, r.w - n * 2 ), std::max( 0, r.h - n * 2 ) };
}
// cut a part off a rectangle
Rect cutLeft( Rect& r, int size );
Rect cutRight( Rect& r, int size );
Rect cutTop( Rect& r, int size );
Rect cutBottom( Rect& r, int size );

struct Theme
{
	Color text, textDisabled, border;
	Color window, title, panel;
	Color button, buttonHover, buttonActive;
	Color field, fieldHover, fieldFocus;
	Color scrollBase, scrollThumb;
	Color accent, selection, tooltip;

	static Theme dark();
	static Theme darker();
	static Theme light();
};

enum MouseButton { MouseLeft = MU_MOUSE_LEFT, MouseRight = MU_MOUSE_RIGHT, MouseMiddle = MU_MOUSE_MIDDLE };

struct Event
{
	enum Type { MouseMove, MouseDown, MouseUp, Wheel, KeyDown, KeyUp, Text, FocusLost } type{};
	int x{}, y{}; // position; relative motion in MouseMove events of a captured mouse
	bool relative{};
	int button{};
	int clicks{}; // 2 for double click
	float wheel{}, wheelX{}; // positive is up, right
	Key key; // modifiers are valid in mouse events too
	std::string text;
	bool consumed{};
};

enum { c_commandImage = MU_COMMAND_MAX + 1, c_commandGradient };
struct ImageCommand
{
	mu_BaseCommand base;
	Rect rect;
	TextureId texture; // 0: region of the atlas
	AtlasRegion region;
	float uv[4];
	Color colour;
};
struct GradientCommand
{
	mu_BaseCommand base;
	Rect rect;
	Color colours[4]; // clockwise from the top left
};

enum Result
{
	Changed = 1 << 0,
	Submitted = 1 << 1, // Return was pressed
	Finished = 1 << 2, // editing ended for any reason
};

class Ui
{
public:
	/// \param dataPath directory of fonts/ and bitmaps/, with trailing slash
	bool init( const std::string& dataPath );
	void setTheme( const Theme& theme );
	const Theme& theme() const {
		return m_theme;
	}

	// input
	void push( Event event );
	/// \brief Processes input and builds the interface until it is up to date.
	void update( int width, int height, float scale, const std::function<void()>& build );
	/// \brief Asks for another update. Any thread that runs the UI may call it.
	void requestRedraw(){
		m_redraw = true;
	}
	bool takeRedraw(){
		return std::exchange( m_redraw, false );
	}
	/// \brief Runs \p action after the current build pass, or right after the next one.
	void post( std::function<void()> action );
	/// \brief Runs \p action before the other posted ones. For text that was being edited: it belongs to the state before the click that ended this.
	void postFirst( std::function<void()> action );
	/// \brief Called for keys, which no widget has used.
	std::function<bool( Key key, bool down )> onKey;
	Clipboard clipboard;

	/// \brief Shows a dialog until \p build returns false. Must not be called from a build function.
	/// Input does not reach the interface below.
	void runModal( const std::function<bool()>& build );
	/// \brief Processes window events and draws a frame. Set by the shell; needed by runModal().
	std::function<void()> pump;
	bool modal() const {
		return !m_modals.empty();
	}
	/// \brief Number of modal dialogs on top of each other.
	size_t modalDepth() const {
		return m_modals.size();
	}

	// state for widgets
	mu_Context& mu(){
		return *m_mu;
	}
	mu_Style& style(){
		return m_mu->_style;
	}
	Atlas& atlas(){
		return m_atlas;
	}
	Icons& icons(){
		return m_icons;
	}
	Font& font(){
		return m_font;
	}
	Font& monoFont(){
		return m_mono;
	}
	/// \param size in unscaled pixels. Only one size besides the default is kept, so don't mix several.
	Font& monoFont( float size );
	int px( float size ) const {
		return int( size * m_scale + .5f );
	}
	int rowHeight() const {
		return px( 24 );
	}
	int width() const {
		return m_width;
	}
	int height() const {
		return m_height;
	}
	Rect screen() const {
		return { 0, 0, m_width, m_height };
	}
	// All windows of the program share one interface. Extra ones show areas far to the right of the main one, so that
	// focus, popups and dragging work the same everywhere.
	static constexpr int c_windowSpacing = 0x10000;
	/// \brief Which window shows this place, also if it is a bit outside: 0 is the main one.
	static int windowAt( int x ){
		return std::max( 0, ( x + c_windowSpacing / 2 ) / c_windowSpacing );
	}
	/// \brief Finds a place on the screen for something that may not fit into an extra window: 0 the tooltip, 1 and more popups.
	/// \return where it has to be built; it may be smaller
	std::function<Rect( int index, Rect anchor, int width, int height, bool beside )> placeOverlay;
	int mouseX() const {
		return m_mu->mouse_pos.x;
	}
	int mouseY() const {
		return m_mu->mouse_pos.y;
	}
	uint8_t modifiers() const {
		return m_modifiers;
	}
	int clicks() const {
		return m_clicks;
	}
	/// \brief Input of the current pass in order. Empty for widgets below a modal dialog.
	std::vector<Event>& events(){
		return m_events;
	}
	/// \brief Consumes a press of \p key.
	bool keyPressed( Key key );
	/// \brief The mouse button was pressed on the widget, or a key activates it.
	bool pressed( Id id, int button = MouseLeft ) const {
		return ( m_mu->mouse_pressed == button && m_mu->focus == id ) || ( button == MouseLeft && id != 0 && navigation.activated == id );
	}
	Id id( std::string_view name ){
		return mu_get_id( m_mu.get(), name.data(), int( name.size() ) );
	}
	enum class Claim : uint8_t
	{
		None,
		Text, ///< keys that can type something. Function keys, and keys with Ctrl or Alt that type nothing, still trigger shortcuts, if the widget has not consumed them
		All,
	};
	/// \brief A widget has to call this while it uses the keyboard, so that shortcuts are not triggered.
	void claimKeyboard( Claim claim = Claim::All ){
		if ( m_layerActive ) {
			m_keyboardClaimed = std::max( m_keyboardClaimed, claim );
		}
	}
	bool keyboardClaimed() const {
		return keyboardClaim() != Claim::None;
	}
	/// \brief A key was pressed after the mouse was moved or clicked.
	bool keyboardUsedLast() const {
		return m_keyboardUsedLast;
	}
	/// \brief The mouse is over a popup or dialog, not over the main interface.
	bool popupOpen() const {
		return !m_popups.empty();
	}

	// navigation with the keyboard

	/// \brief The following widgets are reached with Tab, until endNavigation(). For dialogs and the active tool window; elsewhere these keys are shortcuts.
	void beginNavigation();
	void endNavigation(){
		navigation.collecting = false;
	}
	enum class Control : uint8_t { Button, Toggle, Radio, Combo, Slider, Field, List, Editor };
	/// \brief mu_update_control() for widgets, which the keyboard can reach too.
	/// \param group same for the radio buttons that belong together
	void control( Id id, Rect rect, Control kind, bool enabled = true, const void* group = nullptr, bool checked = false );
	/// \brief The widget was reached by the keyboard.
	bool focused( Id id ) const {
		return navigation.visible && m_mu->focus == id;
	}
	/// \brief Frame of the widget that has the keyboard.
	void drawFocus( Id id, Rect rect );
	/// \brief Steps that the keyboard moves a slider or combo box. \see Navigation::toEnd
	int keySteps( Id id ) const {
		return navigation.stepped == id ? navigation.steps : 0;
	}
	/// \brief Steps of a button, which repeats while it is held.
	int heldSteps( Id id, Rect rect );
	/// \brief Whole notches of the wheel over the widget, positive is up. They don't scroll the page.
	/// \param always false: 0 on a page that can scroll, so that it doesn't change values that happen to be below the mouse
	int wheelSteps( Id id, Rect rect, bool always );

	// drawing
	void drawRect( Rect rect, Color colour ){
		mu_draw_rect( m_mu.get(), rect, colour );
	}
	void drawBox( Rect rect, Color colour ){
		mu_draw_box( m_mu.get(), rect, colour );
	}
	/// \brief Draws one line, vertically centered and shortened to fit.
	/// \brief For tests: gets all visible texts and names of icons with their place.
	std::function<void( std::string_view text, const Rect& rect )> onShown;
	void drawText( Rect rect, std::string_view text, Color colour, int align = 0 );
	void drawTextAt( Font& font, std::string_view text, int x, int y, Color colour );
	void drawIcon( Rect rect, const std::string& name, int size, Color colour = rgb( 255, 255, 255 ) );
	void drawImage( Rect rect, TextureId texture, Color colour = rgb( 255, 255, 255 ), float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1 );
	void drawGradient( Rect rect, Color topLeft, Color topRight, Color bottomRight, Color bottomLeft );

	// popups
	void openPopup( std::string_view name, Rect anchor, bool beside = false );
	void openPopup( Id id, Rect anchor, bool beside = false );
	/// \brief Popup of menu items, which gets all keys.
	/// \param highlighted index of the enabled item to begin with, or -1
	void openList( Id id, Rect anchor, int highlighted = -1 );
	enum class ItemState : uint8_t { None, Highlighted, Activated };
	/// \brief What the keyboard does with the next item of openList(). For menuItem().
	ItemState nextItem( Rect rect, bool enabled );
	/// \brief The keyboard and not the mouse chooses in the current popup.
	bool itemsByKeyboard() const {
		return m_popupDepth > 0 && m_popupDepth <= int( m_popups.size() ) && m_popups[m_popupDepth - 1].highlighted >= 0;
	}
	/// \brief The mouse is over an open popup, not over the widget it belongs to.
	bool popupHovered() const;
	bool isPopupOpen( Id id ) const;
	/// \brief Starts the content of an open popup.
	bool beginPopup( Id id, int minWidth = 0 );
	void endPopup();
	void closePopups();
	/// \brief Tells how wide the content of the current popup wants to be.
	void popupContentWidth( int width );

	/// \brief Shows \p text after a delay, as long as it is called. Call it while the mouse is over the described thing.
	void tooltip( std::string_view text );
	/// \brief The interface changes soon without any input.
	bool animating() const {
		return m_tooltipPending || m_repeating;
	}
	/// \brief Milliseconds, for delays. Tests can replace it.
	std::function<uint64_t()> clock;
	uint64_t time() const;
	/// \brief Opens an address. Links in texts can only be clicked if this is set.
	std::function<void( const std::string& address )> openLink;

	// shared state of widgets, there is only one of these at a time

	struct Field
	{
		Id id{}; // field being edited
		TextEdit edit;
		std::string original;
		int scroll{};
		bool dragging{};
		int suggestion{}, hovered{ -1 }; // in the list of suggestions
		// field, which lost the focus to another one before it was built
		Id finishedId{};
		std::string finishedText;
		// keyboard navigation
		Id lastBuilt{}, previous{};
		Id focusRequest{};
		bool focusNext{};
	} field;
	/// \brief Widgets that Tab goes through, in the order of the last pass.
	struct Navigation
	{
		struct Item
		{
			Id id;
			Control kind;
			Rect rect;
			const void* group;
			bool checked;
		};
		static constexpr int toEnd = 1 << 20; ///< steps of the Home and End keys
		std::vector<Item> items, building;
		bool collecting{};
		bool visible{}; ///< the keyboard was used last to choose a widget
		Id origin{}; ///< the last used widget, where Tab goes on
		Id activated{}, stepped{}; // valid for one pass
		int steps{};
		Id reveal{}; ///< scrolls the page to this widget
	} navigation;
	/// \brief Pages around the current widget; null if they don't scroll.
	std::vector<mu_Container*> pages;
	std::unordered_map<Id, mu_Vec2> dialogSizes; ///< that resizable dialogs have asked for
	std::unordered_map<Id, int> listScroll; ///< rows that lists have to show as soon as their size is known
	struct Drag
	{
		Id id{};
		std::string type, payload, label;
		int x{}, y{};
		bool active{};
	} drag;
	struct MenuBar
	{
		bool active{};
		Rect rest{};
		Id opened{}; ///< the last menu that was opened
	} menuBar;
	struct Picker
	{
		Id id{};
		float hue{};
	} picker;
	int popupDepth() const {
		return m_popupDepth;
	}
	/// \brief Closes popups, which were opened by the current one.
	void closeSubPopups(){
		if ( int( m_popups.size() ) > m_popupDepth ) {
			m_popups.resize( m_popupDepth );
			m_redraw = true;
		}
	}

private:
	struct Popup
	{
		Id id;
		Rect anchor;
		bool beside;
		int width{}, wantedWidth{}, height{};
		int openedPass{};
		mu_Container* container{};
		mu_Container* shown{}; ///< container of the last pass
		// of openList()
		bool list{};
		int highlighted{ -1 }, items{}, next{}; ///< only enabled items count
		bool activate{}, reveal{};
	};
	struct Input
	{
		mu_Vec2 mouse;
		int down, pressed;
		std::vector<Event> events;
	};

	bool navigates( const Event& event ) const;
	void navigate();
	void navigatePopup( Popup& popup );
	void focusNext( bool back );
	void focusItem( Id id );
	bool takeInput();
	void pass( const std::function<void()>& build );
	Input disableInput();
	void restoreInput( Input& input );
	void applyScale( float scale );
	void drawTooltip();

	std::unique_ptr<mu_Context> m_mu;
	Theme m_theme;
	Atlas m_atlas;
	Font m_font{ m_atlas }, m_mono{ m_atlas }, m_monoZoomed{ m_atlas };
	Icons m_icons{ m_atlas };
	int m_width{}, m_height{};
	float m_scale{};
	bool m_redraw{ true };
	bool m_keyboardUsedLast{};
	bool m_building{};
	bool m_layerActive{ true }; ///< not below a modal dialog
	bool m_repeating{};
	struct Repeat
	{
		Id id;
		uint64_t next;
	} m_repeat{};
	struct WheelRest
	{
		Id id;
		float notches;
	} m_wheelRest{};

	std::vector<Event> m_queue, m_events;
	bool m_unsettled{}; // the mouse has moved since the last two passes
	uint8_t m_modifiers{};
	int m_clicks{};
	int m_pass{};
	Claim m_keyboardClaimed{}, m_keyboardClaimedBefore{};
	Claim keyboardClaim() const {
		return std::max( m_keyboardClaimed, m_keyboardClaimedBefore );
	}

	std::vector<std::function<void()>> m_posted;
	struct Modal
	{
		const std::function<bool()>* build;
		bool open;
	};
	std::vector<Modal*> m_modals;
	std::vector<Popup> m_popups; // outermost first
	int m_popupDepth{};

	std::string m_tooltip, m_tooltipShown;
	uint64_t m_tooltipSince{};
	bool m_tooltipPending{};
};

// layout

/// \brief Widths of the following widgets. Negative widths are measured from the right edge, 0 is the default size.
void row( Ui& ui, std::initializer_list<int> widths, int height = 0 );
Rect next( Ui& ui );
/// \brief Scrolling area at a fixed place. Every call needs endRegion().
void beginRegion( Ui& ui, std::string_view name, Rect rect, bool scroll = true );
void endRegion( Ui& ui );
/// \brief Divides \p area by a line, which can be dragged.
/// \param columns true: the parts are side by side
struct Split
{
	Rect first, second;
};
Split splitter( Ui& ui, std::string_view name, Rect area, bool columns, float& ratio );
/// \return index of the selected tab
int tabs( Ui& ui, std::string_view name, std::span<const char* const> labels, int& current );

// simple widgets

void label( Ui& ui, std::string_view text, int align = 0 );
/// \brief Wrapped text in the full width. Web and mail addresses can be clicked, see Ui::openLink.
void paragraph( Ui& ui, const std::string& text );
void heading( Ui& ui, std::string_view text );
bool button( Ui& ui, std::string_view text, bool enabled = true );
/// \param name icon file, also identifies the button
bool iconButton( Ui& ui, const std::string& name, std::string_view tooltip, bool active = false, bool enabled = true );
bool checkbox( Ui& ui, std::string_view text, bool& value, bool enabled = true );
/// \param group address that the buttons of one group have in common, if it is not the one of \p value
bool radio( Ui& ui, std::string_view text, int& value, int option, bool enabled = true, const void* group = nullptr );
/// \param step of the arrow keys, 0: a hundredth of the range. The wheel moves by three, Page Up and Page Down by ten of them
bool slider( Ui& ui, std::string_view name, float& value, float min, float max, const char* format = "%.2f", float step = 0, bool enabled = true );
bool combo( Ui& ui, std::string_view name, int& current, std::span<const std::string> options );

struct FieldOptions
{
	const char* placeholder = "";
	std::span<const std::string> suggestions = {}; // autocompletion
	bool enabled = true;
};
/// \return bits of Result
int textField( Ui& ui, std::string_view name, std::string& value, const FieldOptions& options = {} );
int textFieldRaw( Ui& ui, Id id, Rect rect, std::string& value, const FieldOptions& options );

struct SpinOptions
{
	double min = -1e9, max = 1e9, step = 1;
	int decimals = 0;
};
bool spinBox( Ui& ui, std::string_view name, double& value, const SpinOptions& options = {} );
bool colourPicker( Ui& ui, std::string_view name, float ( &rgb )[3] );
/// \brief The colour picker \p name shows this hue (0 to 1) for grey, which has none.
void setPickerHue( Ui& ui, std::string_view name, float hue );
// all values are from 0 to 1
void hsvToRgb( const float ( &hsv )[3], float ( &colour )[3] );
void rgbToHsv( const float ( &colour )[3], float ( &hsv )[3] );

// menus

/// \brief Starts a menu in a menu bar or a submenu in a menu. Call endMenu() if true.
bool beginMenuBar( Ui& ui, Rect rect );
void endMenuBar( Ui& ui );
/// \param open opens the menu, if it is in a menu bar
bool beginMenu( Ui& ui, std::string_view text, bool open = false );
void endMenu( Ui& ui );
struct ItemOptions
{
	Key shortcut = {};
	const bool* checked = nullptr;
	bool enabled = true;
	const char* icon = nullptr;
};
bool menuItem( Ui& ui, std::string_view text, const ItemOptions& options = {} );
void menuSeparator( Ui& ui );

// lists. Only visible rows are drawn, so they can be long

struct ListRow
{
	int index;
	Rect rect;
	bool selected, hovered;
};
struct ListEvent
{
	int clicked = -1; // row
	int button = 0; // mouse button; 0 for keyboard
	int clicks = 0;
	int x = 0; // of the mouse in the row
	bool changed = false; // of the selection
	bool focused = false; // the list has the keyboard
};
/// \param selected updated by clicks and cursor keys
/// \param contentWidth scrolls sideways if this is wider than \p rect
ListEvent list( Ui& ui, std::string_view name, Rect rect, int count, int& selected, const std::function<void( const ListRow& )>& draw, int rowHeight = 0, int contentWidth = 0 );
/// \brief Scrolls the list so that \p index becomes visible the next time it is built.
void listScrollTo( Ui& ui, std::string_view name, int index, int rowHeight = 0 );

struct Column
{
	const char* title;
	int width; // unscaled
};
/// \param sorted column with the sort mark; columns can be clicked if not null
ListEvent table( Ui& ui, std::string_view name, Rect rect, std::span<Column> columns, int count, int& selected, const std::function<std::string( int row, int column )>& cell, int* sorted = nullptr );

struct TreeRow
{
	std::string text;
	int depth = 0;
	bool hasChildren = false;
	bool expanded = false;
	const char* icon = nullptr;
};
struct TreeEvent : ListEvent
{
	int toggled = -1; // row, whose children shall be shown or hidden
};
TreeEvent tree( Ui& ui, std::string_view name, Rect rect, int count, int& selected, const std::function<TreeRow( int )>& rowAt );

// images and views

/// \brief Tile of an image browser.
bool imageTile( Ui& ui, std::string_view name, TextureId texture, bool selected );
struct ViewInput
{
	Rect rect;
	bool hovered{}, captured{};
	std::vector<Event> events; // positions are relative to the view
};
/// \brief Shows a rendered view. It gets all events from a mouse press inside of it until all buttons are released.
ViewInput viewport( Ui& ui, std::string_view name, Rect rect, TextureId texture );

/// \brief Text editor with line numbers and search.
struct Editor
{
	struct Span
	{
		size_t begin, end; // in the line
		Color text;
		Color background{}; // alpha 0: none
	};
	/// \brief Colours of a line, only called for the visible ones. Where spans overlap the last one is valid.
	std::function<void( int line, std::vector<Span>& spans )> highlight;
	Color text{}, background{}; // alpha 0: of the theme
	float fontSize = 15; // changed by the wheel with Ctrl
	Rect cursor{}; // where it was drawn, for popups

	TextEdit edit{ true };
	bool readOnly{}; ///< the menu of the right mouse button can only copy. Keys that change the text have to be filtered by the owner
	std::string search;
	bool searching{};
	int scrollX{};
	bool dragging{};
	size_t shownCursor = ~size_t( 0 );
	int columns{}; // of the longest line
	unsigned measured{ ~0u };
};
bool textEditor( Ui& ui, std::string_view name, Rect rect, Editor& editor );

// dialogs and more

/// \brief Centered window with a title. The size is in unscaled pixels. Call endDialog() after the content.
/// \param resizable the corner can be dragged; \p width and \p height are the size at first, and later changes of them are added
void beginDialog( Ui& ui, std::string_view title, int width, int height, bool resizable = false );
void endDialog( Ui& ui );
/// \return index of the pressed button; -1 if closed by Escape
int messageBox( Ui& ui, std::string_view title, std::string_view text, std::span<const char* const> buttons );

/// \brief Makes the last clicked area draggable.
bool dragSource( Ui& ui, Rect rect, std::string_view type, std::string_view payload, std::string_view label );
/// \return true if something of \p type was dropped here
bool dropTarget( Ui& ui, Rect rect, std::string_view type, std::string& payload );
}
