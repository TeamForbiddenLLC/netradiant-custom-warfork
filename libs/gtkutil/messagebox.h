#pragma once

#include "qerplugin.h"

/// \brief Shows a modal message box. Must not be called from a build function. Without an interface the text is printed only,
/// and the answer is the one that changes the least: Cancel, No or OK.
/// Before the interface is there, system message boxes are used, if they are allowed.
EMessageBoxReturn message_box( const char* text, const char* title = "NetRadiant", EMessageBoxType type = EMessageBoxType::Info, int buttons = 0 );

/// \brief Shows the message box of the system, if allowed. Works at any time, even while the interface is built or not usable.
EMessageBoxReturn message_box_native( const char* text, const char* title, EMessageBoxType type, int buttons = 0 );
/// \brief Default is false, as scripts and tests must not open windows.
void message_box_allowNative( bool allow );
/// \brief For scripts: the next message box without an interface is answered with the button \p label.
void message_box_answer( const char* label );
