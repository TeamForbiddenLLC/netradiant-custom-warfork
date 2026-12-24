#include "accelerator.h"

#include "stream/stringstream.h"
#include "stream/textstream.h"

#include <map>
#include <set>

Accelerator::Accelerator( const char* text ) : ui::Key( ui::Key::fromString( text ) ){
	const std::string_view name = text;
	constexpr std::string_view backtab = "Backtab"; // Qt has an own key for Shift+Tab
	if ( name.ends_with( backtab ) ) {
		static_cast<ui::Key&>( *this ) = ui::Key::fromString( std::string( name.substr( 0, name.size() - backtab.size() ) ) + "Tab" );
		mods |= ui::ModShift;
	}
	else if ( const auto last = name.empty() ? '\0' : static_cast<unsigned char>( name.back() );
	          last >= 0x80 && ( name.size() == 1 || static_cast<unsigned char>( name[name.size() - 2] ) < 0x80 ) ) { // Latin-1
		static_cast<ui::Key&>( *this ) = ui::Key::fromString( std::string( name.substr( 0, name.size() - 1 ) ) + 'A' );
		code = last;
	}
#if defined( __APPLE__ ) // Qt treats the arrow keys as a part of the keypad here
	if ( code == ui::KeyLeft || code == ui::KeyRight || code == ui::KeyUp || code == ui::KeyDown ) {
		mods &= ~ui::ModKeypad;
	}
#endif
}

void accelerator_write( const Accelerator& accelerator, TextOutputStream& ostream ){
	ostream << accelerator.toString().c_str();
}

typedef std::map<Accelerator, Callback<void()>> AcceleratorMap;

static AcceleratorMap g_keydown_accelerators;
static AcceleratorMap g_keyup_accelerators;
static std::set<Accelerator> g_pressedKeys;

static bool AcceleratorMap_activate( const AcceleratorMap& map, const Accelerator& accelerator ){
	const auto i = map.find( accelerator );
	if ( i == map.end() ) {
		return false;
	}
	i->second();
	return true;
}

bool GlobalPressedKeys_key( const ui::Key& key, bool down ){
	Accelerator plain( key );
	plain.mods = 0;
	if ( down ) {
		if ( ( key.mods & ~ui::ModKeypad ) != 0 ) {
			return false;
		}
		// key repeat arrives as further presses
		return g_pressedKeys.insert( plain ).second ? AcceleratorMap_activate( g_keydown_accelerators, plain ) : g_keydown_accelerators.contains( plain );
	}
	return g_pressedKeys.erase( plain ) != 0 ? AcceleratorMap_activate( g_keyup_accelerators, plain ) : g_keyup_accelerators.contains( plain );
}

void GlobalPressedKeys_releaseAll(){
	const std::set<Accelerator> keys = std::exchange( g_pressedKeys, {} );
	for ( const Accelerator& key : keys )
		AcceleratorMap_activate( g_keyup_accelerators, key );
}

static void accelerators_add( AcceleratorMap& map, const char* function, const Accelerator& accelerator, const Callback<void()>& callback ){
	if ( accelerator.valid() && !map.insert( { accelerator, callback } ).second ) {
		globalErrorStream() << function << ": already exists: " << Quoted( accelerator ) << '\n';
	}
}
static void accelerators_remove( AcceleratorMap& map, const char* function, const Accelerator& accelerator ){
	if ( accelerator.valid() && map.erase( accelerator ) == 0 ) {
		globalErrorStream() << function << ": not found: " << Quoted( accelerator ) << '\n';
	}
}

void keydown_accelerators_add( Accelerator accelerator, const Callback<void()>& callback ){
	accelerators_add( g_keydown_accelerators, "keydown_accelerators_add", accelerator, callback );
}
void keydown_accelerators_remove( Accelerator accelerator ){
	accelerators_remove( g_keydown_accelerators, "keydown_accelerators_remove", accelerator );
}
void keyup_accelerators_add( Accelerator accelerator, const Callback<void()>& callback ){
	accelerators_add( g_keyup_accelerators, "keyup_accelerators_add", accelerator, callback );
}
void keyup_accelerators_remove( Accelerator accelerator ){
	accelerators_remove( g_keyup_accelerators, "keyup_accelerators_remove", accelerator );
}
