/// \file
/// \brief Implementation of the small set of helpers the RI sources expect from their host.

#include "system/Hasher.h"
#include "system/Platform.h"
#include "system/QStr.h"
#include "system/Trace.h"
#include "resources/FileSearcher.h"

#include "itextstream.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

#define STB_DS_IMPLEMENTATION
#include "system/stb_ds.h"

namespace
{
std::string format( const char* fmt, va_list args ){
	va_list copy;
	va_copy( copy, args );
	const int length = vsnprintf( nullptr, 0, fmt, copy );
	va_end( copy );
	if ( length <= 0 )
		return {};
	std::string text( length + 1, '\0' );
	vsnprintf( text.data(), text.size(), fmt, args );
	text.resize( length );
	return text;
}

void write( TextOutputStream& stream, const char* window, const std::string& message ){
	std::string line = std::string( "[" ) + window + "] " + message;
	if ( line.back() != '\n' )
		line += '\n';
	stream.write( line.data(), line.size() );
}
}

namespace ri_compat
{
void log( const char* window, const char* fmt, ... ){
	va_list args;
	va_start( args, fmt );
	write( globalOutputStream(), window, format( fmt, args ) );
	va_end( args );
}

void warning( const char* window, const char* fmt, ... ){
	va_list args;
	va_start( args, fmt );
	write( globalWarningStream(), window, format( fmt, args ) );
	va_end( args );
}

void error( const char* window, const char* fmt, ... ){
	va_list args;
	va_start( args, fmt );
	write( globalErrorStream(), window, format( fmt, args ) );
	va_end( args );
}

// also print to stderr: the console window does not outlive abort()
void fatal( const char* file, int line, const char* window, const char* fmt, ... ){
	va_list args;
	va_start( args, fmt );
	const std::string message = format( fmt, args );
	va_end( args );
	write( globalErrorStream(), window, message );
	fprintf( stderr, "%s:%d: fatal: %s\n", file, line, message.c_str() );
	abort();
}

void assertFailed( const char* file, int line, const char* expression, const char* fmt, ... ){
	std::string message;
	if ( fmt != nullptr ) {
		va_list args;
		va_start( args, fmt );
		message = format( fmt, args );
		va_end( args );
	}
	fprintf( stderr, "%s:%d: assertion failed: %s %s\n", file, line, expression, message.c_str() );
	abort();
}
}


hash_t hash_random(){
	static thread_local std::mt19937_64 generator( std::random_device{}() );
	return generator();
}



unsigned long cPlatform::GetFileSize( const tWString& path ){
	FILE* file = fopen( path.c_str(), "rb" );
	if ( file == nullptr )
		return 0;
	fseek( file, 0, SEEK_END );
	const long size = ftell( file );
	fclose( file );
	return size > 0 ? size : 0;
}

bool cPlatform::CopyFileToBuffer( const tWString& path, void* buffer, unsigned long size ){
	FILE* file = fopen( path.c_str(), "rb" );
	if ( file == nullptr )
		return false;
	const bool ok = fread( buffer, 1, size, file ) == size;
	fclose( file );
	return ok;
}

tWString cFileSearcher::GetFilePath( const tString& name ) const {
	tWString path = m_root + name;
	FILE* file = fopen( path.c_str(), "rb" );
	if ( file == nullptr )
		return {};
	fclose( file );
	return path;
}



int qStrCompare( QStrSpan a, QStrSpan b ){
	const size_t common = std::min( a.len, b.len );
	if ( const int result = common != 0 ? memcmp( a.buf, b.buf, common ) : 0 )
		return result;
	return a.len == b.len ? 0 : a.len < b.len ? -1 : 1;
}

void qStrFree( QStr* str ){
	free( str->buf );
	*str = {};
}

bool qStrSetLen( QStr* str, size_t len ){
	if ( len + 1 > str->alloc ) {
		const size_t alloc = std::max( len + 1, str->alloc * 2 );
		char* buf = static_cast<char*>( realloc( str->buf, alloc ) );
		if ( buf == nullptr )
			return false;
		str->buf = buf;
		str->alloc = alloc;
	}
	str->len = len;
	str->buf[len] = '\0';
	return true;
}

static bool append( QStr* str, const char* data, size_t len ){
	const size_t offset = str->len;
	if ( !qStrSetLen( str, offset + len ) )
		return false;
	if ( len != 0 )
		memcpy( str->buf + offset, data, len );
	return true;
}

bool qstrcatprintf( QStr* str, const char* fmt, ... ){
	va_list args;
	va_start( args, fmt );
	const std::string text = format( fmt, args );
	va_end( args );
	return append( str, text.data(), text.size() );
}

bool qstrcatjoin( QStr* str, const QStrSpan* slices, size_t count, QStrSpan separator ){
	for ( size_t i = 0; i < count; ++i )
	{
		if ( i != 0 && !append( str, separator.buf, separator.len ) )
			return false;
		if ( !append( str, slices[i].buf, slices[i].len ) )
			return false;
	}
	return true;
}
