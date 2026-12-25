#include "messagebox.h"

#include "shell/shell.h"

#include <SDL3/SDL_messagebox.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>

static bool g_native;
static std::string g_answer;

void message_box_allowNative( bool allow ){
	g_native = allow;
}

void message_box_answer( const char* label ){
	g_answer = label;
}

namespace
{
struct Buttons
{
	std::vector<const char*> labels;
	std::vector<EMessageBoxReturn> ids;
	EMessageBoxReturn closed;

	Buttons( EMessageBoxType type, int buttons ){
		if ( buttons == 0 ) {
			buttons = type == EMessageBoxType::Question ? eIDYES | eIDNO : eIDOK;
		}
		constexpr struct { EMessageBoxReturn id; const char* label; } c_buttons[] = { { eIDOK, "OK" }, { eIDYES, "Yes" }, { eIDNO, "No" }, { eIDCANCEL, "Cancel" } };
		for ( const auto& button : c_buttons )
			if ( buttons & button.id ) {
				labels.push_back( button.label );
				ids.push_back( button.id );
			}
		closed = ( buttons & eIDCANCEL ) ? eIDCANCEL : ( buttons & eIDNO ) ? eIDNO : ids.back();
	}
	EMessageBoxReturn result( int index ) const {
		return index < 0 || index >= int( ids.size() ) ? closed : ids[index];
	}
};
}

EMessageBoxReturn message_box_native( const char* text, const char* title, EMessageBoxType type, int buttons ){
	const Buttons options( type, buttons );
	fprintf( stderr, "%s: %s\n", title, text );
	if ( !g_native ) {
		return options.closed;
	}
	std::vector<SDL_MessageBoxButtonData> data;
	for ( int i = 0; i < int( options.ids.size() ); ++i )
		data.push_back( { .flags = ( i == 0 ? SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT : 0 )
		                         | ( options.ids[i] == options.closed ? SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT : 0 ),
		                  .buttonID = i, .text = options.labels[i] } );
	const SDL_MessageBoxData box{
		.flags = type == EMessageBoxType::Error ? SDL_MESSAGEBOX_ERROR : type == EMessageBoxType::Warning ? SDL_MESSAGEBOX_WARNING : SDL_MESSAGEBOX_INFORMATION,
		.title = title, .message = text, .numbuttons = int( data.size() ), .buttons = data.data() };
	int result = -1;
	return SDL_ShowMessageBox( &box, &result ) ? options.result( result ) : options.closed;
}

EMessageBoxReturn message_box( const char* text, const char* title, EMessageBoxType type, int buttons ){
	shell::Shell& shell = shell::globalShell();
	if ( !shell.initialized() ) {
		return message_box_native( text, title, type, buttons );
	}
	const Buttons options( type, buttons );
	if ( shell.offscreen() ) {
		fprintf( stderr, "%s: %s\n", title, text );
		const std::string answer = std::exchange( g_answer, {} );
		return options.result( int( std::ranges::find( options.labels, answer ) - options.labels.begin() ) );
	}
	return options.result( ui::messageBox( shell.ui(), title, text, options.labels ) );
}
