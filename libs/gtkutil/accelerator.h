#pragma once

/// \file
/// \brief Keyboard shortcuts, commands and toggles.

#include "ui/keys.h"

#include "generic/callback.h"

/// \brief Key with modifiers. The text form is the one of shortcuts.ini, for example "Ctrl+Shift+A" or "Num++".
struct Accelerator : ui::Key
{
	Accelerator() = default;
	Accelerator( ui::Key key ) : ui::Key( key ){
	}
	/// \brief Understands what this and the Qt editor have written.
	explicit Accelerator( const char* text );
	bool isEmpty() const {
		return !valid();
	}
	bool operator<( const Accelerator& other ) const {
		return code != other.code ? code < other.code : mods < other.mods;
	}
	bool operator==( const Accelerator& other ) const = default;
};

inline bool accelerator_valid( const Accelerator& accelerator ){
	return accelerator.valid();
}


class TextOutputStream;
void accelerator_write( const Accelerator& accelerator, TextOutputStream& ostream );

template<typename TextOutputStreamType>
TextOutputStreamType& ostream_write( TextOutputStreamType& ostream, const Accelerator& accelerator ){
	accelerator_write( accelerator, ostream );
	return ostream;
}

// keys that act while they are held down, regardless of the order of presses
void keydown_accelerators_add( Accelerator accelerator, const Callback<void()>& callback );
void keydown_accelerators_remove( Accelerator accelerator );
void keyup_accelerators_add( Accelerator accelerator, const Callback<void()>& callback );
void keyup_accelerators_remove( Accelerator accelerator );

/// \return true if the key is used by one of the above
bool GlobalPressedKeys_key( const ui::Key& key, bool down );
void GlobalPressedKeys_releaseAll();


class Command
{
public:
	Callback<void()> m_callback;
	const Accelerator& m_accelerator;
	Command( const Callback<void()>& callback, const Accelerator& accelerator ) : m_callback( callback ), m_accelerator( accelerator ){
	}
};

class Toggle
{
public:
	Command m_command;
	BoolExportCallback m_exportCallback;
	Toggle( const Callback<void()>& callback, const Accelerator& accelerator, const BoolExportCallback& exportCallback ) : m_command( callback, accelerator ), m_exportCallback( exportCallback ){
	}
	bool active() const {
		bool active = false;
		m_exportCallback( ReferenceCaller<bool, void(bool), +[]( bool& self, bool value ){ self = value; }>( active ) );
		return active;
	}
};

class KeyEvent
{
public:
	const Accelerator& m_accelerator;
	Callback<void()> m_keyDown;
	Callback<void()> m_keyUp;
	KeyEvent( const Accelerator& accelerator, const Callback<void()>& keyDown, const Callback<void()>& keyUp ) : m_accelerator( accelerator ), m_keyDown( keyDown ), m_keyUp( keyUp ){
	}
};
