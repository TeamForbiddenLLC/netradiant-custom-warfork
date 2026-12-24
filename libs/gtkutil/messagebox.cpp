#include "messagebox.h"

#include "shell/shell.h"

#include <cstdio>

EMessageBoxReturn message_box( const char* text, const char* title, EMessageBoxType type, int buttons ){
	if ( buttons == 0 ) {
		buttons = type == EMessageBoxType::Question ? eIDYES | eIDNO : eIDOK;
	}
	constexpr struct { EMessageBoxReturn id; const char* label; } c_buttons[] = { { eIDOK, "OK" }, { eIDYES, "Yes" }, { eIDNO, "No" }, { eIDCANCEL, "Cancel" } };
	std::vector<const char*> labels;
	std::vector<EMessageBoxReturn> ids;
	for ( const auto& button : c_buttons )
		if ( buttons & button.id ) {
			labels.push_back( button.label );
			ids.push_back( button.id );
		}
	const EMessageBoxReturn closed = ( buttons & eIDCANCEL ) ? eIDCANCEL : ( buttons & eIDNO ) ? eIDNO : ids.back();

	shell::Shell& shell = shell::globalShell();
	if ( !shell.initialized() || shell.offscreen() ) {
		fprintf( stderr, "%s: %s\n", title, text );
		return closed;
	}
	const int result = ui::messageBox( shell.ui(), title, text, labels );
	return result < 0 ? closed : ids[result];
}
