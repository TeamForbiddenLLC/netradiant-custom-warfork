#include "ui.h"

#include "utf8.h"

#include "debugging/debugging.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace ui
{
namespace
{
int muTextWidth( mu_Font font, const char* text, int length ){
	return static_cast<Font*>( font )->width( length < 0 ? std::string_view( text ) : std::string_view( text, length ) );
}
int muTextHeight( mu_Font font ){
	return static_cast<Font*>( font )->height();
}
void muDrawFrame( mu_Context* mu, Rect rect, int colour ){
	mu_draw_rect( mu, rect, mu->style->colors[colour] );
	if ( colour != MU_COLOR_SCROLLBASE && colour != MU_COLOR_SCROLLTHUMB && colour != MU_COLOR_TITLEBG && colour != MU_COLOR_PANELBG && colour != MU_COLOR_WINDOWBG ) {
		mu_draw_box( mu, rect, mu->style->colors[MU_COLOR_BORDER] );
	}
}
uint64_t milliseconds(){
	return std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now().time_since_epoch() ).count();
}
constexpr int c_offscreen = -0x100000;
constexpr int c_tooltipDelay = 500;
}

Rect cutLeft( Rect& r, int size ){
	size = std::clamp( size, 0, r.w );
	const Rect part{ r.x, r.y, size, r.h };
	r.x += size;
	r.w -= size;
	return part;
}
Rect cutRight( Rect& r, int size ){
	size = std::clamp( size, 0, r.w );
	r.w -= size;
	return { r.x + r.w, r.y, size, r.h };
}
Rect cutTop( Rect& r, int size ){
	size = std::clamp( size, 0, r.h );
	const Rect part{ r.x, r.y, r.w, size };
	r.y += size;
	r.h -= size;
	return part;
}
Rect cutBottom( Rect& r, int size ){
	size = std::clamp( size, 0, r.h );
	r.h -= size;
	return { r.x, r.y + r.h, r.w, size };
}

Theme Theme::dark(){
	return {
		.text = rgb( 230, 230, 230 ), .textDisabled = rgb( 130, 130, 130 ), .border = rgb( 38, 38, 38 ),
		.window = rgb( 70, 70, 70 ), .title = rgb( 50, 50, 50 ), .panel = rgb( 62, 62, 62 ),
		.button = rgb( 92, 92, 92 ), .buttonHover = rgb( 108, 108, 108 ), .buttonActive = rgb( 122, 122, 122 ),
		.field = rgb( 46, 50, 52 ), .fieldHover = rgb( 52, 56, 58 ), .fieldFocus = rgb( 40, 44, 46 ),
		.scrollBase = rgb( 54, 54, 54 ), .scrollThumb = rgb( 111, 105, 100 ),
		.accent = rgb( 229, 144, 36 ), .selection = rgb( 60, 92, 130 ), .tooltip = rgb( 36, 38, 36 ),
	};
}
Theme Theme::darker(){
	Theme theme = dark();
	theme.border = rgb( 16, 16, 16 );
	theme.window = rgb( 40, 40, 40 );
	theme.title = rgb( 26, 26, 26 );
	theme.panel = rgb( 34, 34, 34 );
	theme.button = rgb( 58, 58, 58 );
	theme.buttonHover = rgb( 74, 74, 74 );
	theme.buttonActive = rgb( 88, 88, 88 );
	theme.field = rgb( 24, 26, 27 );
	theme.fieldHover = rgb( 30, 32, 33 );
	theme.fieldFocus = rgb( 20, 21, 22 );
	theme.scrollBase = rgb( 28, 28, 28 );
	theme.scrollThumb = rgb( 84, 80, 77 );
	return theme;
}
Theme Theme::light(){
	return {
		.text = rgb( 24, 24, 24 ), .textDisabled = rgb( 140, 140, 140 ), .border = rgb( 160, 160, 160 ),
		.window = rgb( 228, 228, 228 ), .title = rgb( 206, 206, 206 ), .panel = rgb( 238, 238, 238 ),
		.button = rgb( 212, 212, 212 ), .buttonHover = rgb( 198, 208, 220 ), .buttonActive = rgb( 176, 194, 216 ),
		.field = rgb( 252, 252, 252 ), .fieldHover = rgb( 246, 249, 252 ), .fieldFocus = rgb( 255, 255, 255 ),
		.scrollBase = rgb( 218, 218, 218 ), .scrollThumb = rgb( 168, 168, 168 ),
		.accent = rgb( 214, 120, 10 ), .selection = rgb( 164, 200, 240 ), .tooltip = rgb( 255, 255, 232 ),
	};
}

bool Ui::init( const std::string& dataPath ){
	m_mu = std::make_unique<mu_Context>();
	mu_init( m_mu.get() );
	m_mu->text_width = muTextWidth;
	m_mu->text_height = muTextHeight;
	m_mu->draw_frame = muDrawFrame;
	m_mu->userdata = this;
	m_mu->mouse_pos = { c_offscreen, c_offscreen }; // until the first event
	m_mu->textbox = []( mu_Context* mu, char* buffer, int size, Id id, Rect rect, int ){
		std::string value = buffer;
		const int result = textFieldRaw( *static_cast<Ui*>( mu->userdata ), id, rect, value, {} );
		if ( result & Changed ) {
			const size_t length = std::min( value.size(), size_t( size - 1 ) );
			memcpy( buffer, value.data(), length );
			buffer[length] = '\0';
		}
		return ( result & Changed ? MU_RES_CHANGE : 0 ) | ( result & Submitted ? MU_RES_SUBMIT : 0 );
	};
	m_mu->style->font = &m_font;
	m_icons.setPath( dataPath + "bitmaps/" );
	setTheme( Theme::dark() );
	return m_font.load( dataPath + "fonts/Roboto-Medium.ttf" ) && m_mono.load( dataPath + "fonts/Cousine-Regular.ttf" )
	       && m_monoZoomed.load( dataPath + "fonts/Cousine-Regular.ttf" );
}

Font& Ui::monoFont( float size ){
	const int pixels = std::max( 1, px( size ) );
	if ( pixels == m_mono.height() ) {
		return m_mono;
	}
	if ( pixels != m_monoZoomed.height() ) {
		m_monoZoomed.setSize( pixels );
	}
	return m_monoZoomed;
}

void Ui::setTheme( const Theme& theme ){
	m_theme = theme;
	m_icons.setLight( theme.panel.r + theme.panel.g + theme.panel.b > 3 * 128 );
	Color* colours = m_mu->_style.colors;
	colours[MU_COLOR_TEXT] = theme.text;
	colours[MU_COLOR_BORDER] = theme.border;
	colours[MU_COLOR_WINDOWBG] = theme.window;
	colours[MU_COLOR_TITLEBG] = theme.title;
	colours[MU_COLOR_TITLETEXT] = theme.text;
	colours[MU_COLOR_PANELBG] = theme.panel;
	colours[MU_COLOR_BUTTON] = theme.button;
	colours[MU_COLOR_BUTTONHOVER] = theme.buttonHover;
	colours[MU_COLOR_BUTTONFOCUS] = theme.buttonActive;
	colours[MU_COLOR_BASE] = theme.field;
	colours[MU_COLOR_BASEHOVER] = theme.fieldHover;
	colours[MU_COLOR_BASEFOCUS] = theme.fieldFocus;
	colours[MU_COLOR_SCROLLBASE] = theme.scrollBase;
	colours[MU_COLOR_SCROLLTHUMB] = theme.scrollThumb;
	requestRedraw();
}

void Ui::applyScale( float scale ){
	if ( scale == m_scale ) {
		return;
	}
	m_scale = scale;
	m_font.setSize( px( 15 ) );
	m_mono.setSize( px( 15 ) );
	mu_Style& style = m_mu->_style;
	style.padding = px( 5 );
	style.spacing = px( 4 );
	style.indent = px( 16 );
	style.size = { px( 68 ), rowHeight() - style.padding * 2 };
	style.title_height = px( 26 );
	style.scrollbar_size = px( 11 );
	style.thumb_size = px( 10 );
}

void Ui::push( Event event ){
	// a long series of motion events is only needed by views that captured the mouse
	if ( event.type == Event::MouseMove && !event.relative && !m_queue.empty() && m_queue.back().type == Event::MouseMove && !m_queue.back().relative && m_mu->mouse_down == 0 ) {
		m_queue.pop_back();
	}
	m_queue.push_back( std::move( event ) );
	m_redraw = true;
}

void Ui::post( std::function<void()> action ){
	m_posted.push_back( std::move( action ) );
	m_redraw = true;
}

void Ui::postFirst( std::function<void()> action ){
	m_posted.insert( m_posted.begin(), std::move( action ) );
	m_redraw = true;
}

/// \brief Moves events to the current pass. microui sees one button change per pass, and only after it has noticed what is below the mouse.
/// \return true if there was something
bool Ui::takeInput(){
	size_t taken = 0;
	bool button = false;
	while ( taken < m_queue.size() && !button )
	{
		Event& event = m_queue[taken];
		button = event.type == Event::MouseDown || event.type == Event::MouseUp;
		if ( ( event.type == Event::MouseMove && !event.relative ) || ( button && ( event.x != mouseX() || event.y != mouseY() ) ) ) {
			mu_input_mousemove( m_mu.get(), event.x, event.y );
			m_unsettled = true;
		}
		if ( button && m_unsettled ) {
			break; // comes again after two passes
		}
		++taken;
		m_modifiers = event.key.mods;
		if ( event.type == Event::KeyDown ) {
			m_keyboardUsedLast = true;
		}
		else if ( event.type == Event::MouseMove || event.type == Event::MouseDown ) {
			m_keyboardUsedLast = false;
		}
		switch ( event.type )
		{
		case Event::MouseDown:
			m_clicks = event.clicks;
			mu_input_mousedown( m_mu.get(), event.x, event.y, event.button );
			break;
		case Event::MouseUp:
			mu_input_mouseup( m_mu.get(), event.x, event.y, event.button );
			break;
		case Event::Wheel:
			mu_input_scroll( m_mu.get(), int( event.wheelX * px( 48 ) ), int( -event.wheel * px( 48 ) ) );
			break;
		case Event::FocusLost:
			m_mu->mouse_down = 0;
			break;
		default:
			break;
		}
	}
	m_mu->key_down = m_modifiers & ModShift ? MU_KEY_SHIFT : 0;
	m_events.assign( std::make_move_iterator( m_queue.begin() ), std::make_move_iterator( m_queue.begin() + taken ) );
	m_queue.erase( m_queue.begin(), m_queue.begin() + taken );
	return taken != 0;
}

void Ui::update( int width, int height, float scale, const std::function<void()>& build ){
	ASSERT_MESSAGE( !m_building, "Ui::update() called from a build function" );
	m_width = width;
	m_height = height;
	applyScale( scale );

	int settle = 1; // passes until all widgets have seen the current state
	for ( int i = 0; i < 1000 && settle > 0; ++i )
	{
		const bool input = takeInput();
		if ( input || m_unsettled || !m_queue.empty() ) {
			settle = 2;
		}
		if ( m_atlas.resetIfFull() ) {
			m_font.forgetGlyphs();
			m_mono.forgetGlyphs();
			m_monoZoomed.forgetGlyphs();
			m_icons.forget();
			settle = 2;
		}
		m_redraw = false;
		pass( build );
		if ( m_unsettled ) { // the first pass finds the window below the mouse, this one the widget in it
			pass( build );
			m_unsettled = false;
		}
		--settle;

		if ( !m_posted.empty() ) {
			std::vector<std::function<void()>> posted;
			posted.swap( m_posted );
			for ( const auto& action : posted )
				action();
			settle = std::max( settle, 1 );
		}
		if ( m_redraw ) {
			settle = std::max( settle, 1 );
			if ( i > 8 && m_queue.empty() ) { // continuous animation: leave the rest to the next frame
				break;
			}
		}
	}
}

Ui::Input Ui::disableInput(){
	Input input{ m_mu->mouse_pos, m_mu->mouse_down, m_mu->mouse_pressed, {} };
	input.events.swap( m_events );
	m_mu->mouse_pos = { c_offscreen, c_offscreen };
	m_mu->mouse_down = m_mu->mouse_pressed = 0;
	return input;
}

void Ui::restoreInput( Input& input ){
	m_mu->mouse_pos = input.mouse;
	m_mu->mouse_down = input.down;
	m_mu->mouse_pressed = input.pressed;
	m_events.swap( input.events );
}

void Ui::pass( const std::function<void()>& build ){
	m_building = true;
	++m_pass;
	m_keyboardClaimedBefore = std::exchange( m_keyboardClaimed, Claim::None );
	m_tooltip.clear();
	for ( Popup& popup : m_popups )
		popup.container = nullptr;
	const int pressed = m_mu->mouse_pressed;
	mu_Container* const root = m_mu->next_hover_root;

	mu_begin( m_mu.get() );
	if ( field.focusRequest != 0 ) {
		mu_set_focus( m_mu.get(), field.focusRequest );
		field.focusRequest = 0;
	}

	const auto window = [this]( const char* name, const std::function<void()>& content ){
		mu_Container* container = mu_get_container( m_mu.get(), name );
		container->rect = screen();
		container->zindex = -1; // never in front of anything
		mu_begin_window_ex( m_mu.get(), name, screen(), MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL | MU_OPT_NOFRAME );
		content();
		mu_end_window( m_mu.get() );
	};

	const size_t modals = m_modals.size();
	for ( size_t layer = 0; layer <= modals; ++layer )
	{
		const bool active = layer == modals;
		Input input;
		if ( !active ) {
			input = disableInput();
		}
		if ( layer == 0 ) {
			window( "!main", [&]{
				drawRect( screen(), m_theme.window );
				build();
			} );
		}
		else{
			Modal& modal = *m_modals[layer - 1];
			if ( modal.open && !( *modal.build )() ) {
				modal.open = false;
				m_redraw = true;
			}
		}
		if ( !active ) {
			restoreInput( input );
		}
	}
	drawTooltip();

	// clicks elsewhere close popups
	if ( pressed != 0 && std::none_of( m_popups.begin(), m_popups.end(), [&]( const Popup& popup ){
		return popup.openedPass == m_pass || ( popup.container != nullptr && popup.container == root );
	} ) ) {
		m_popups.clear();
	}
	std::erase_if( m_popups, [this]( const Popup& popup ){ // not built any more
		return popup.container == nullptr && popup.openedPass < m_pass;
	} );
	if ( !m_popups.empty() && keyPressed( { KeyEscape } ) ) {
		m_popups.pop_back();
		m_redraw = true;
	}

	if ( m_mu->mouse_down == 0 ) {
		drag = {};
	}
	mu_end( m_mu.get() );

	for ( Event& event : m_events )
		if ( ( event.type == Event::KeyDown || event.type == Event::KeyUp ) && !event.consumed && onKey && modals == 0 ) {
			const bool types = ( event.key.code < KeyF1 || event.key.code >= KeyF1 + 35 ) && ( event.key.mods & ( ModCtrl | ModAlt ) ) != ModCtrl; // Ctrl+Alt is AltGr on some systems
			if ( event.type == Event::KeyUp || keyboardClaim() == Claim::None || ( keyboardClaim() == Claim::Text && !types ) ) {
				event.consumed = onKey( event.key, event.type == Event::KeyDown );
			}
		}
	m_events.clear();
	m_building = false;
}

void Ui::runModal( const std::function<bool()>& build ){
	ASSERT_MESSAGE( !m_building, "Ui::runModal() called from a build function: use Ui::post()" );
	ASSERT_MESSAGE( pump, "Ui::pump is not set" );
	closePopups();
	const Id edited = field.id != 0 && m_mu->focus == field.id ? field.id : 0;
	mu_set_focus( m_mu.get(), 0 );
	m_mu->mouse_down = 0;
	Modal modal{ &build, true };
	m_modals.push_back( &modal );
	m_redraw = true;
	while ( modal.open )
		pump();
	std::erase( m_modals, &modal );
	mu_set_focus( m_mu.get(), 0 );
	field.focusRequest = edited; // typing goes on where it was, not to the shortcuts
	m_redraw = true;
}

bool Ui::keyPressed( Key key ){
	for ( Event& event : m_events )
		if ( event.type == Event::KeyDown && !event.consumed && event.key == key ) {
			event.consumed = true;
			return true;
		}
	return false;
}

void Ui::drawTextAt( Font& font, std::string_view text, int x, int y, Color colour ){
	mu_draw_text( m_mu.get(), &font, text.data(), int( text.size() ), { x, y }, colour );
}

void Ui::drawText( Rect rect, std::string_view text, Color colour, int align ){
	if ( rect.w <= 0 || text.empty() ) {
		return;
	}
	const int y = rect.y + ( rect.h - m_font.height() ) / 2;
	const std::string_view full = text;
	int width = m_font.width( text );
	std::string shortened;
	if ( width > rect.w ) {
		constexpr std::string_view dots = "...";
		size_t end = m_font.indexAt( text, std::max( 0, rect.w - m_font.width( dots ) ) );
		while ( end > 0 && m_font.width( text.substr( 0, end ) ) + m_font.width( dots ) > rect.w )
			end = utf8::previousIndex( text, end );
		shortened = std::string( text.substr( 0, end ) ) + std::string( dots );
		text = shortened;
		width = m_font.width( text );
	}
	const int x = align & MU_OPT_ALIGNCENTER ? rect.x + ( rect.w - width ) / 2 : align & MU_OPT_ALIGNRIGHT ? rect.x + rect.w - width : rect.x;
	mu_push_clip_rect( m_mu.get(), rect );
	const Rect clip = mu_get_clip_rect( m_mu.get() );
	if ( clip.w > 0 && clip.h > 0 ) {
		drawTextAt( m_font, text, x, y, colour );
		if ( onShown ) {
			onShown( shortened.empty() ? text : full, clip );
		}
	}
	mu_pop_clip_rect( m_mu.get() );
}

template<typename Draw>
static void clipped( mu_Context& mu, Rect rect, const Draw& draw ){
	const int clip = mu_check_clip( &mu, rect );
	if ( clip == MU_CLIP_ALL || rect.w <= 0 || rect.h <= 0 ) {
		return;
	}
	if ( clip ) {
		mu_set_clip( &mu, mu_get_clip_rect( &mu ) );
	}
	draw();
	if ( clip ) {
		mu_set_clip( &mu, { 0, 0, 0x1000000, 0x1000000 } );
	}
}

void Ui::drawImage( Rect rect, TextureId texture, Color colour, float u0, float v0, float u1, float v1 ){
	if ( texture == 0 ) {
		return;
	}
	clipped( *m_mu, rect, [&]{
		ImageCommand& command = *reinterpret_cast<ImageCommand*>( mu_push_command( m_mu.get(), c_commandImage, sizeof( ImageCommand ) ) );
		command.rect = rect;
		command.texture = texture;
		command.region = {};
		const float uv[4] = { u0, v0, u1, v1 };
		std::copy_n( uv, 4, command.uv );
		command.colour = colour;
	} );
}

void Ui::drawIcon( Rect rect, const std::string& name, int size, Color colour ){
	const AtlasRegion region = m_icons.get( name, size );
	if ( !region ) {
		return;
	}
	const Rect place{ rect.x + ( rect.w - size ) / 2, rect.y + ( rect.h - size ) / 2, size, size };
	if ( onShown ) {
		onShown( name, place );
	}
	clipped( *m_mu, place, [&]{
		ImageCommand& command = *reinterpret_cast<ImageCommand*>( mu_push_command( m_mu.get(), c_commandImage, sizeof( ImageCommand ) ) );
		command.rect = place;
		command.texture = 0;
		command.region = region;
		command.colour = colour;
	} );
}

void Ui::drawGradient( Rect rect, Color topLeft, Color topRight, Color bottomRight, Color bottomLeft ){
	clipped( *m_mu, rect, [&]{
		GradientCommand& command = *reinterpret_cast<GradientCommand*>( mu_push_command( m_mu.get(), c_commandGradient, sizeof( GradientCommand ) ) );
		command.rect = rect;
		command.colours[0] = topLeft;
		command.colours[1] = topRight;
		command.colours[2] = bottomRight;
		command.colours[3] = bottomLeft;
	} );
}

void Ui::openPopup( std::string_view name, Rect anchor, bool beside ){
	openPopup( id( name ), anchor, beside );
}

void Ui::openPopup( Id id, Rect anchor, bool beside ){
	m_popups.resize( std::min( m_popups.size(), size_t( m_popupDepth ) ) );
	Popup popup{};
	popup.id = id;
	popup.anchor = anchor;
	popup.beside = beside;
	popup.openedPass = m_pass;
	m_popups.push_back( popup );
	m_redraw = true;
}

bool Ui::isPopupOpen( Id id ) const {
	return m_popupDepth < int( m_popups.size() ) && m_popups[m_popupDepth].id == id;
}

void Ui::closePopups(){
	m_popups.clear();
	m_redraw = true;
}

bool Ui::beginPopup( Id id, int minWidth ){
	if ( !isPopupOpen( id ) ) {
		return false;
	}
	Popup& popup = m_popups[m_popupDepth];
	const bool measured = popup.width != 0;
	const int width = std::max( popup.width, minWidth );
	const int height = std::min( popup.height, m_height );
	Rect rect{ popup.anchor.x, popup.anchor.y + popup.anchor.h, width, height };
	if ( popup.beside ) {
		rect.x = popup.anchor.x + popup.anchor.w;
		rect.y = popup.anchor.y;
		if ( rect.x + width > m_width ) {
			rect.x = popup.anchor.x - width;
		}
	}
	else if ( rect.y + height > m_height && popup.anchor.y >= height ) {
		rect.y = popup.anchor.y - height;
	}
	rect.x = std::clamp( rect.x, 0, std::max( 0, m_width - width ) );
	rect.y = std::clamp( rect.y, 0, std::max( 0, m_height - height ) );
	if ( !measured ) { // the first pass finds the size
		rect.x = c_offscreen;
	}

	const std::string name = "!popup" + std::to_string( id );
	mu_push_id( m_mu.get(), &id, sizeof( id ) );
	mu_Container* container = mu_get_container( m_mu.get(), name.c_str() );
	container->rect = rect;
	container->open = 1;
	bool covered = false; // a click brings the window of the popup to the front, after the popup was opened
	for ( int i = 0; i < m_mu->container_stack.idx; ++i )
		covered |= container->zindex < m_mu->container_stack.items[i]->zindex;
	if ( popup.openedPass == m_pass || !measured || covered || ( m_popupDepth > 0 && m_popups[m_popupDepth - 1].container != nullptr && container->zindex < m_popups[m_popupDepth - 1].container->zindex ) ) {
		mu_bring_to_front( m_mu.get(), container );
	}
	mu_begin_window_ex( m_mu.get(), name.c_str(), rect, MU_OPT_NOTITLE | MU_OPT_NORESIZE | ( popup.height > m_height ? 0 : MU_OPT_NOSCROLL ) );
	mu_pop_clip_rect( m_mu.get() );
	drawBox( rect, m_theme.border );
	mu_push_clip_rect( m_mu.get(), rect );
	popup.container = container;
	popup.wantedWidth = 0;
	++m_popupDepth;
	return true;
}

void Ui::popupContentWidth( int width ){
	if ( m_popupDepth > 0 && m_popupDepth <= int( m_popups.size() ) ) {
		Popup& popup = m_popups[m_popupDepth - 1];
		popup.wantedWidth = std::max( popup.wantedWidth, width );
	}
}

void Ui::endPopup(){
	mu_end_window( m_mu.get() );
	mu_pop_id( m_mu.get() );
	--m_popupDepth;
	if ( m_popupDepth >= int( m_popups.size() ) ) { // closed by its content
		return;
	}
	Popup& popup = m_popups[m_popupDepth];
	const int width = std::max( popup.wantedWidth + m_mu->style->padding * 2, px( 40 ) );
	const int height = popup.container->content_size.y + m_mu->style->padding * 2;
	if ( width != popup.width || height != popup.height ) {
		popup.width = width;
		popup.height = height;
		m_redraw = true;
	}
}

void Ui::tooltip( std::string_view text ){
	m_tooltip = text;
}

void Ui::drawTooltip(){
	m_tooltipPending = false;
	if ( drag.active ) {
		m_tooltip = drag.label;
	}
	else if ( m_mu->mouse_down != 0 || m_tooltip.empty() ) {
		m_tooltipShown.clear();
		return;
	}
	else if ( m_tooltip != m_tooltipShown ) {
		m_tooltipShown = m_tooltip;
		m_tooltipSince = milliseconds();
	}
	if ( !drag.active && milliseconds() - m_tooltipSince < c_tooltipDelay ) {
		m_tooltipPending = true;
		return;
	}
	const int padding = px( 5 );
	std::vector<std::string_view> lines;
	for ( std::string_view rest = m_tooltip; ; )
	{
		const size_t end = rest.find( '\n' );
		lines.push_back( rest.substr( 0, end ) );
		if ( end == std::string_view::npos ) {
			break;
		}
		rest.remove_prefix( end + 1 );
	}
	int textWidth = 0;
	for ( const std::string_view line : lines )
		textWidth = std::max( textWidth, m_font.width( line ) );
	const int width = std::min( textWidth + padding * 2, m_width );
	const int height = m_font.height() * int( lines.size() ) + padding * 2;
	Rect rect{ std::min( mouseX() + px( 12 ), m_width - width ), mouseY() + px( 18 ), width, height };
	if ( rect.y + height > m_height ) {
		rect.y = mouseY() - height - px( 4 );
	}
	Input input = disableInput(); // must not get in the way of what it describes
	mu_Container* container = mu_get_container( m_mu.get(), "!tooltip" );
	container->rect = rect;
	mu_bring_to_front( m_mu.get(), container );
	mu_begin_window_ex( m_mu.get(), "!tooltip", rect, MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL | MU_OPT_NOFRAME );
	mu_pop_clip_rect( m_mu.get() );
	mu_push_clip_rect( m_mu.get(), rect );
	drawRect( rect, m_theme.tooltip );
	drawBox( rect, m_theme.border );
	Rect text = inset( rect, padding );
	for ( const std::string_view line : lines )
		drawText( cutTop( text, m_font.height() ), line, m_theme.text );
	mu_end_window( m_mu.get() );
	restoreInput( input );
}
}
