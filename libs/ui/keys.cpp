#include "keys.h"

#include "utf8.h"

namespace ui
{
namespace
{
struct KeyName
{
	uint16_t code;
	const char* name;
};
// first name of each key is used for output
const KeyName c_keyNames[] = {
	{ KeySpace, "Space" },
	{ KeyEscape, "Esc" }, { KeyEscape, "Escape" },
	{ KeyTab, "Tab" },
	{ KeyBackspace, "Backspace" },
	{ KeyReturn, "Return" },
	{ KeyEnter, "Enter" },
	{ KeyInsert, "Ins" }, { KeyInsert, "Insert" },
	{ KeyDelete, "Del" }, { KeyDelete, "Delete" },
	{ KeyPause, "Pause" },
	{ KeyPrint, "Print" }, { KeyPrint, "Print Screen" },
	{ KeyHome, "Home" },
	{ KeyEnd, "End" },
	{ KeyLeft, "Left" },
	{ KeyUp, "Up" },
	{ KeyRight, "Right" },
	{ KeyDown, "Down" },
	{ KeyPageUp, "PgUp" }, { KeyPageUp, "Page Up" },
	{ KeyPageDown, "PgDown" }, { KeyPageDown, "Page Down" },
	{ KeyCapsLock, "CapsLock" }, { KeyCapsLock, "Caps Lock" },
	{ KeyNumLock, "NumLock" }, { KeyNumLock, "Num Lock" },
	{ KeyScrollLock, "ScrollLock" }, { KeyScrollLock, "Scroll Lock" },
	{ KeyMenu, "Menu" },
	{ KeyShift, "Shift" }, { KeyControl, "Control" }, { KeyAlt, "Alt" }, { KeyMeta, "Meta" },
};
// in output order
const KeyName c_modNames[] = {
	{ ModMeta, "Meta+" }, { ModCtrl, "Ctrl+" }, { ModAlt, "Alt+" }, { ModShift, "Shift+" }, { ModKeypad, "Num+" },
};

char lower( char c ){
	return c >= 'A' && c <= 'Z' ? char( c + 32 ) : c;
}

bool equalNoCase( std::string_view a, std::string_view b ){
	if ( a.size() != b.size() ) {
		return false;
	}
	for ( size_t i = 0; i < a.size(); ++i )
		if ( lower( a[i] ) != lower( b[i] ) ) {
			return false;
		}
	return true;
}
}

std::string Key::toString() const {
	std::string text;
	if ( !valid() ) {
		return text;
	}
	for ( const KeyName& mod : c_modNames )
		if ( mods & mod.code ) {
			text += mod.name;
		}
	if ( code > KeyF1 - 1 && code < KeyF1 + 35 ) {
		return text + 'F' + std::to_string( code - KeyF1 + 1 );
	}
	for ( const KeyName& key : c_keyNames )
		if ( key.code == code ) {
			return text + key.name;
		}
	utf8::append( text, code );
	return text;
}

Key Key::fromString( std::string_view text ){
	Key key;
	for ( bool found = true; found; )
	{
		found = false;
		for ( const KeyName& mod : c_modNames )
		{
			const std::string_view name = mod.name;
			// the text after a modifier must not be empty: "Ctrl++" is Ctrl and the plus key
			if ( text.size() > name.size() && equalNoCase( text.substr( 0, name.size() ), name ) ) {
				key.mods |= mod.code;
				text.remove_prefix( name.size() );
				found = true;
			}
		}
	}
	for ( const KeyName& name : c_keyNames )
		if ( equalNoCase( text, name.name ) ) {
			key.code = name.code;
			return key;
		}
	if ( text.size() >= 2 && lower( text[0] ) == 'f' && text.find_first_not_of( "0123456789", 1 ) == text.npos && text.size() <= 3 ) {
		const int number = atoi( std::string( text.substr( 1 ) ).c_str() );
		if ( number >= 1 && number <= 35 ) {
			key.code = KeyF1 + number - 1;
			return key;
		}
	}
	size_t at = 0;
	const uint32_t character = utf8::next( text, at );
	if ( text.empty() || at != text.size() || character >= 0x10000 || ( character >= 0x100 && character < 0x300 ) ) {
		return {};
	}
	key.code = character < 0x80 && character >= 'a' && character <= 'z' ? character - 32 : character;
	return key;
}
}
