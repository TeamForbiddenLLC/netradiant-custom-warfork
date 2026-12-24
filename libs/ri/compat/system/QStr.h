#pragma once

/// \file
/// \brief The few string helpers RIRenderer.cpp uses to log and match extension names.

#include <cstddef>
#include <cstring>

struct QStr
{
	size_t alloc;
	size_t len;
	char* buf;
};

struct QStrSpan
{
	char* buf;
	size_t len;
};

inline QStrSpan qCToStrRef( const char* c ){
	return { const_cast<char*>( c ), c != nullptr ? strlen( c ) : 0 };
}
int qStrCompare( QStrSpan a, QStrSpan b );

void qStrFree( QStr* str );
bool qStrSetLen( QStr* str, size_t len );
bool qstrcatprintf( QStr* str, const char* fmt, ... ) __attribute__( ( format( printf, 2, 3 ) ) );
bool qstrcatjoin( QStr* str, const QStrSpan* slices, size_t count, QStrSpan separator );
