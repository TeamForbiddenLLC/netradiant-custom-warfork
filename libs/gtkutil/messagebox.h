#pragma once

#include "qerplugin.h"

/// \brief Shows a modal message box. Must not be called from a build function. Without an interface the text is printed only,
/// and the answer is the one that changes the least: Cancel, No or OK.
EMessageBoxReturn message_box( const char* text, const char* title = "NetRadiant", EMessageBoxType type = EMessageBoxType::Info, int buttons = 0 );
