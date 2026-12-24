#pragma once

/// \file
/// \brief Keyboard shortcuts. The text form is the one of QKeySequence, so that existing shortcut files stay valid.

#include <cstdint>
#include <string>
#include <string_view>

namespace ui
{
enum : uint16_t
{
	// printable keys are their upper case unicode character
	KeyNone = 0,
	KeySpace = ' ',
	KeyEscape = 0x100, KeyTab, KeyBackspace, KeyReturn, KeyEnter, KeyInsert, KeyDelete, KeyPause, KeyPrint,
	KeyHome, KeyEnd, KeyLeft, KeyUp, KeyRight, KeyDown, KeyPageUp, KeyPageDown,
	KeyCapsLock, KeyNumLock, KeyScrollLock, KeyMenu, KeyShift, KeyControl, KeyAlt, KeyMeta,
	KeyF1 = 0x200, // F1 - F35
};

enum : uint8_t
{
	ModShift = 1 << 0,
	ModCtrl = 1 << 1, // Command on macOS
	ModAlt = 1 << 2,
	ModMeta = 1 << 3, // Control on macOS
	ModKeypad = 1 << 4,
};

struct Key
{
	uint16_t code = KeyNone;
	uint8_t mods = 0;

	bool valid() const {
		return code != KeyNone;
	}
	bool operator==( const Key& ) const = default;

	std::string toString() const;
	/// \return invalid key, if \p text is not understood
	static Key fromString( std::string_view text );
};
}
