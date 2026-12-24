#pragma once

/// \file
/// \brief Stand-in for the logging header the RI sources include.
/// Provides only the macros RI uses, routed to the editor's console streams.

namespace ri_compat
{
void log( const char* window, const char* fmt, ... ) __attribute__( ( format( printf, 2, 3 ) ) );
void warning( const char* window, const char* fmt, ... ) __attribute__( ( format( printf, 2, 3 ) ) );
void error( const char* window, const char* fmt, ... ) __attribute__( ( format( printf, 2, 3 ) ) );
[[noreturn]] void fatal( const char* file, int line, const char* window, const char* fmt, ... ) __attribute__( ( format( printf, 4, 5 ) ) );
[[noreturn]] void assertFailed( const char* file, int line, const char* expression, const char* fmt = nullptr, ... ) __attribute__( ( format( printf, 4, 5 ) ) );
}

#if defined( _DEBUG )
#define HPL_Assert( expression, ... ) \
	do { if ( !( expression ) ) ::ri_compat::assertFailed( __FILE__, __LINE__, #expression __VA_OPT__(,) __VA_ARGS__ ); } while ( 0 )
#else
#define HPL_Assert( expression, ... ) ( (void)0 )
#endif

// Error and Warning report when the expression is false
#define HPL_Error( window, expression, ... ) \
	do { if ( !( expression ) ) ::ri_compat::error( window, __VA_ARGS__ ); } while ( 0 )
#define HPL_Warning( window, expression, ... ) \
	do { if ( !( expression ) ) ::ri_compat::warning( window, __VA_ARGS__ ); } while ( 0 )
#define HPL_Info( window, ... ) ::ri_compat::log( window, __VA_ARGS__ )
#define HPL_Fatal( window, ... ) ::ri_compat::fatal( __FILE__, __LINE__, window, __VA_ARGS__ )
