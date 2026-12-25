#include "viewwidget.h"

#include "theme.h"

#include "gtkutil/accelerator.h"
#include "gtkutil/cursor.h"
#include "commands.h"
#include "mainframe.h"
#include "preferences.h"
#include "windowobservers.h"

#include "idraw.h"
#include "preferencesystem.h"
#include "stream/stringstream.h"
#include "stringio.h"

#include <algorithm>
#include <cmath>

static std::vector<ViewWidget*> g_views;
static uint64_t g_frame = 1; // number of the frame that is being built
static gfx::RIDrawDevice g_drawDevice;
ViewWidget* ViewWidget::s_focus;

ViewWidget::ViewWidget( const char* name, bool depth ) : m_name( name ), m_depth( depth ), m_alive( std::make_shared<bool>( true ) ){
	g_views.push_back( this );
}

ViewWidget::~ViewWidget(){
	*m_alive = false;
	std::erase( g_views, this );
	if ( s_focus == this ) {
		s_focus = nullptr;
	}
	if ( m_texture != 0 ) {
		shell::globalShell().renderer().removeTexture( m_texture );
	}
}

ViewWidget* ViewWidget::find( const std::string& name ){
	const auto view = std::ranges::find_if( g_views, [&]( const ViewWidget* view ){ return view->m_name == name; } );
	return view == g_views.end() ? nullptr : *view;
}

void ViewWidget::queueDraw(){
	m_paint = true;
	shell::globalShell().ui().requestRedraw();
}

void ViewWidget::layoutAll(){
	for ( ViewWidget* view : g_views )
		if ( view->m_width > 0 ) {
			view->resized( view->m_width, view->m_height );
			view->queueDraw();
		}
}

void ViewWidget::queueOverlay(){
	m_overlay = true;
	shell::globalShell().ui().requestRedraw();
}

float ViewWidget::scale() const {
	return shell::globalShell().scale();
}

bool ViewWidget::visible() const {
	return m_builtFrame + 1 >= g_frame;
}

int ViewWidget::mouseX() const {
	return shell::globalShell().ui().mouseX() - m_x;
}

int ViewWidget::mouseY() const {
	return shell::globalShell().ui().mouseY() - m_y;
}

void ViewWidget::setFocus(){
	if ( s_focus != this ) {
		s_focus = this;
		focusIn();
	}
}

void ViewWidget::setCursor( shell::Shell::Cursor cursor ){
	m_cursor = cursor;
	shell::globalShell().ui().requestRedraw();
}

static MouseButton button_for_event( int button ){
	return button == ui::MouseLeft ? MouseButton::Left : button == ui::MouseRight ? MouseButton::Right : button == ui::MouseMiddle ? MouseButton::Middle : MouseButton::None;
}

static Modifiers modifiers_for_event( uint8_t mods ){
	return Modifiers( uint8_t( ( mods & ui::ModShift ? Modifiers::Shift : 0 ) | ( mods & ui::ModCtrl ? Modifiers::Control : 0 ) | ( mods & ui::ModAlt ? Modifiers::Alt : 0 ) ) );
}

void ViewWidget::build( ui::Ui& ui, const ui::Rect& rect ){
	if ( rect.w <= 0 || rect.h <= 0 ) {
		return;
	}
	m_builtFrame = g_frame;
	m_x = rect.x;
	m_y = rect.y;
	if ( m_width != rect.w || m_height != rect.h ) {
		m_width = rect.w;
		m_height = rect.h;
		m_paint = true;
		resized( m_width, m_height );
	}
	if ( !m_view ) {
		m_view = std::make_unique<gfx::View>( g_drawDevice );
	}
	if ( m_view->resize( m_width, m_height, samples(), m_depth ) || m_texture == 0 ) {
		if ( m_texture != 0 ) {
			ui::Renderer& renderer = shell::globalShell().renderer();
			ui.post( [&renderer, texture = m_texture]{ renderer.removeTexture( texture ); } ); // commands of this pass may use it
		}
		m_texture = shell::globalShell().renderer().addTexture( m_view->textureView() );
		m_paint = true;
	}

	const FreezePointer* frozen = FreezePointer::active();
	const auto handle = [&]( const ui::Event& event ){
		ui.post( [this, alive = m_alive, event]{
			if ( *alive ) {
				dispatch( event );
			}
		} );
	};
	const ui::ViewInput input = ui::viewport( ui, m_name, rect, m_texture );
	const auto handled = [&]{
		ui.post( [this, alive = m_alive]{
			if ( *alive ) {
				eventsHandled();
			}
		} );
	};
	const bool wasHovered = std::exchange( m_hovered, input.hovered && ( frozen == nullptr || frozen->view() == this ) );
	if ( frozen != nullptr ) {
		if ( frozen->view() == this ) { // gets everything, wherever the mouse is
			for ( const ui::Event& event : input.events )
				handle( event );
			for ( ui::Event& event : ui.events() )
				if ( !event.consumed && ( event.type == ui::Event::MouseMove || event.type == ui::Event::MouseDown || event.type == ui::Event::MouseUp || event.type == ui::Event::Wheel ) ) {
					const bool handled = std::ranges::any_of( input.events, [&]( const ui::Event& other ){ return other.type == event.type && event.relative && other.relative; } );
					event.consumed = true;
					if ( !handled ) {
						handle( event );
					}
				}
			if ( !input.events.empty() || !ui.events().empty() ) {
				handled();
			}
			const mu_Id focus = ui.mu().focus;
			if ( ui.popupOpen() || ( focus != 0 && !input.captured && ui.keyboardClaimed() ) ) {
				ui.post( focusLost );
			}
		}
		return;
	}
	for ( const ui::Event& event : input.events )
		handle( event );
	if ( !input.events.empty() ) {
		handled();
	}
	if ( m_buttons != 0 && !input.captured && !ui.modal() ) { // a dialog or another window has got the release
		ui.post( [this, alive = m_alive]{
			if ( *alive && FreezePointer::active() == nullptr ) {
				releaseButtons();
			}
		} );
	}
	if ( wasHovered && !m_hovered ) {
		ui.post( [this, alive = m_alive]{
			if ( *alive ) {
				mouseLeave();
			}
		} );
	}
	if ( m_hovered || m_buttons != 0 ) {
		shell::globalShell().setCursor( m_cursor );
	}
}

void ViewWidget::dispatch( const ui::Event& event ){
	const Modifiers modifiers = modifiers_for_event( event.key.mods );
	const MouseButton button = button_for_event( event.button );
	switch ( event.type )
	{
	case ui::Event::MouseMove: {
		FreezePointer* frozen = FreezePointer::active();
		const MouseEvent move( event.x, event.y, MouseButton::None, m_buttons, modifiers );
		GlobalWindowObservers_updateModifiers( modifiers );
		if ( frozen == nullptr ) {
			if ( !event.relative ) {
				mouseMove( move );
			}
		}
		else if ( event.relative && frozen->view() == this ) {
			frozen->motion( event.x, event.y, move );
		}
		break;
	}
	case ui::Event::MouseDown:
		m_buttons |= uint8_t( button );
		GlobalWindowObservers_updateModifiers( modifiers );
		setFocus();
		mousePress( MouseEvent( event.x, event.y, button, m_buttons, modifiers ) );
		break;
	case ui::Event::MouseUp:
		m_buttons &= ~uint8_t( button );
		GlobalWindowObservers_updateModifiers( modifiers );
		mouseRelease( MouseEvent( event.x, event.y, button, m_buttons, modifiers ) );
		break;
	case ui::Event::Wheel:
		setFocus();
		shell::globalShell().activate();
		wheel( WheelEvent( event.x, event.y, m_buttons, modifiers,
		                   wheelSideways() && std::abs( event.wheelX ) >= std::abs( event.wheel ) ? -event.wheelX : event.wheel ) );
		break;
	default:
		break;
	}
}

void ViewWidget::releaseButtons(){
	for ( const MouseButton button : { MouseButton::Left, MouseButton::Right, MouseButton::Middle } )
		if ( m_buttons & uint8_t( button ) ) {
			m_buttons &= ~uint8_t( button );
			mouseRelease( MouseEvent( mouseX(), mouseY(), button, m_buttons, modifiers_for_event( shell::globalShell().ui().modifiers() ) ) );
		}
}

void ViewWidget::render( RICmd& cmd ){
	if ( m_paint ) {
		m_paint = false;
		m_view->render( cmd, [this]( gfx::DrawContext& context ){ paint( context ); } );
		m_overlay = true;
	}
	if ( std::exchange( m_overlay, false ) && hasOverlay() ) {
		m_view->overlay( cmd, [this]( gfx::DrawContext& context ){ paintOverlay( context ); } );
	}
}

static void updateFont();

void ViewWidget::renderAll( RICmd& cmd ){
	updateFont();
	if ( ScreenUpdates_Enabled() ) { // the scene is incomplete otherwise
		for ( ViewWidget* view : g_views )
			if ( view->m_builtFrame == g_frame && view->m_view && ( view->m_paint || view->m_overlay ) ) {
				view->render( cmd );
			}
	}
	ui::Ui& ui = shell::globalShell().ui();
	static size_t s_modalDepth;
	if ( std::exchange( s_modalDepth, ui.modalDepth() ) < ui.modalDepth() ) { // the dialog gets the releases of keys
		ui.post( []{
			GlobalPressedKeys_releaseAll();
			focusLost();
		} );
	}
	else if ( const FreezePointer* frozen = FreezePointer::active(); frozen != nullptr && static_cast<const ViewWidget*>( frozen->view() )->m_builtFrame != g_frame ) {
		ui.post( focusLost );
	}
	++g_frame;
}

void ViewWidget::focusLost(){
	if ( FreezePointer* frozen = FreezePointer::active() ) {
		frozen->focusOut();
	}
}


void FreezePointer::freeze_pointer( const void* view, decltype( m_motion ) motion, decltype( m_focusOut ) focusOut ){
	ASSERT_MESSAGE( s_active == nullptr, "can't freeze pointer: already frozen" );
	s_active = this;
	m_view = view;
	m_motion = std::move( motion );
	m_focusOut = std::move( focusOut );
	shell::globalShell().captureMouse( true );
}

void FreezePointer::unfreeze_pointer( bool centerize ){
	ASSERT_MESSAGE( s_active == this, "can't unfreeze pointer: is not frozen" );
	s_active = nullptr;
	shell::globalShell().captureMouse( false );
	if ( centerize ) {
		const auto* view = static_cast<const ViewWidget*>( m_view );
		const ui::Ui& ui = shell::globalShell().ui();
		shell::globalShell().warpMouse( ui.mouseX() - view->mouseX() + view->width() / 2, ui.mouseY() - view->mouseY() + view->height() / 2 );
	}
	m_view = nullptr;
}


#include "modulesystem/singletonmodule.h"
#include "modulesystem/moduleregistry.h"

class DrawAPI
{
	DrawModule m_module;
public:
	typedef DrawModule Type;
	STRING_CONSTANT( Name, "*" );

	DrawAPI(){
		m_module.device = &g_drawDevice;
	}
	DrawModule* getTable(){
		return &m_module;
	}
};

typedef SingletonModule<DrawAPI> DrawRIModule;
typedef Static<DrawRIModule> StaticDrawModule;
StaticRegisterModule staticRegisterDraw( StaticDrawModule::instance() );

static constexpr int c_fontSizeMin = 9, c_fontSizeMax = 64; // the smallest one is that of the Qt version, which ignored the scale of the display
static int g_viewFontSize = 0; // pixels of the display; 0 is the default size
static int s_fontSize;
static int defaultFontSize(){
	return int( ( 11 + g_GuiFontOffset ) * shell::globalShell().scale() + .5f );
}
static int fontSize(){
	return g_viewFontSize == 0 ? defaultFontSize() : std::clamp( g_viewFontSize, c_fontSizeMin, c_fontSizeMax );
}
/// \brief Follows the preferences and the scale of the display.
static void updateFont(){
	if ( const int size = fontSize(); std::exchange( s_fontSize, size ) != size ) {
		g_drawDevice.setFontSize( size );
		ViewWidget::layoutAll();
	}
}

static void viewFontSize_construct( PreferencesPage& page ){
	DialogItem* item = page.appendSpinner( "View font size", g_viewFontSize, c_fontSizeMin, c_fontSizeMax );
	item->suffix = "px";
	// shows the size in use; the user chooses the default by its value
	static int s_shown;
	item->importData = []( DialogItem& item ){
		item.number = s_shown = fontSize();
		item.tooltip = StringStream( "Height of the text in the views, in pixels of the display. ", defaultFontSize(),
		                             " is the default, which follows the scale of the display and the font size of the interface." ).c_str();
	};
	item->exportData = []( const DialogItem& item ){
		if ( const int size = int( std::lround( item.number ) ); size != s_shown ) {
			g_viewFontSize = size == defaultFontSize() ? 0 : size;
			shell::globalShell().ui().requestRedraw();
		}
	};
}

class ViewFontDialog final : public Dialog
{
public:
	void BuildDialog() override {
		title = "View font size";
		width = 420;
		height = 130;
		PreferencesPage page( *this, addForm( "Text in the views" ) );
		viewFontSize_construct( page );
	}
};

static void viewFontSize_choose(){
	static ViewFontDialog s_dialog;
	s_dialog.DoModal();
}

void ViewFont_construct(){
	GlobalCommands_insert( "ViewFontSize", makeCallbackF( viewFontSize_choose ) );
	GlobalPreferenceSystem().registerPreference( "ViewFontSize", IntImportStringCaller( g_viewFontSize ), IntExportStringCaller( g_viewFontSize ) );
	PreferencesDialog_addInterfacePreferences( makeCallbackF( viewFontSize_construct ) );
}

bool Draw_init(){
	shell::Shell& shell = shell::globalShell();
	const std::string path = AppPath_get();
	return g_drawDevice.init( shell.device(), path + "shaders/", path + "fonts/Roboto-Medium.ttf", s_fontSize = fontSize() );
}

void Draw_shutdown(){
	g_drawDevice.shutdown();
}
