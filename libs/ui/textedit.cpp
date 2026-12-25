#include "textedit.h"

#include "utf8.h"

#include <algorithm>

namespace ui
{
namespace
{
bool wordCharacter( char c ){
	return ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || c == '_' || ( c & 0x80 );
}
char lower( char c ){
	return c >= 'A' && c <= 'Z' ? char( c + 32 ) : c;
}
bool newline( char c ){
	return c == '\n' || c == '\r';
}
}

void TextEdit::reset( std::string text ){
	std::erase( text, '\r' );
	m_text = std::move( text );
	m_cursor = m_anchor = 0;
	m_column = -1;
	m_merge = false;
	m_undo.clear();
	m_redo.clear();
	updateLines();
}

void TextEdit::updateLines(){
	++m_revision;
	m_lines.assign( 1, 0 );
	for ( size_t at = m_text.find( '\n' ); at != m_text.npos; at = m_text.find( '\n', at + 1 ) )
		m_lines.push_back( at + 1 );
}

std::string_view TextEdit::line( int index ) const {
	const size_t begin = m_lines[index];
	const size_t end = index + 1 < lineCount() ? m_lines[index + 1] - 1 : m_text.size();
	return std::string_view( m_text ).substr( begin, end - begin );
}

int TextEdit::lineAt( size_t at ) const {
	return int( std::upper_bound( m_lines.begin(), m_lines.end(), at ) - m_lines.begin() ) - 1;
}

void TextEdit::setCursor( size_t at, bool select ){
	m_cursor = std::min( at, m_text.size() );
	while ( m_cursor > 0 && m_cursor < m_text.size() && utf8::continuation( m_text[m_cursor] ) )
		--m_cursor;
	if ( !select ) {
		m_anchor = m_cursor;
	}
	m_column = -1;
	m_merge = false;
}

void TextEdit::select( size_t begin, size_t end ){
	setCursor( begin );
	setCursor( end, true );
}

void TextEdit::selectAll(){
	select( 0, m_text.size() );
}

void TextEdit::selectWord( size_t at ){
	size_t begin = std::min( at, m_text.size() ), end = begin;
	while ( begin > 0 && wordCharacter( m_text[begin - 1] ) )
		--begin;
	while ( end < m_text.size() && wordCharacter( m_text[end] ) )
		++end;
	select( begin, end );
}

void TextEdit::apply( size_t at, size_t length, std::string_view text ){
	m_text.replace( at, length, text );
	updateLines();
}

void TextEdit::replace( size_t begin, size_t end, std::string_view text ){
	if ( begin == end && text.empty() ) {
		return;
	}
	const bool typing = begin == end && text.size() <= 4 && !newline( text[0] );
	if ( typing && m_merge && !m_undo.empty() && m_undo.back().at + m_undo.back().inserted.size() == begin ) {
		m_undo.back().inserted += text;
	}
	else{
		m_undo.push_back( { begin, m_text.substr( begin, end - begin ), std::string( text ), m_cursor, m_anchor } );
	}
	m_redo.clear();
	apply( begin, end - begin, text );
	setCursor( begin + text.size() );
	m_merge = typing;
}

void TextEdit::insert( std::string_view text ){
	std::string clean( text );
	std::erase_if( clean, [this]( char c ){
		return c == '\r' || ( !m_multiline && c == '\n' ) || ( static_cast<unsigned char>( c ) < 32 && c != '\n' && c != '\t' );
	} );
	replace( selectionBegin(), selectionEnd(), clean );
}

void TextEdit::undo(){
	if ( m_undo.empty() ) {
		return;
	}
	Edit edit = std::move( m_undo.back() );
	m_undo.pop_back();
	apply( edit.at, edit.inserted.size(), edit.removed );
	select( edit.anchor, edit.cursor );
	m_redo.push_back( std::move( edit ) );
}

void TextEdit::redo(){
	if ( m_redo.empty() ) {
		return;
	}
	Edit edit = std::move( m_redo.back() );
	m_redo.pop_back();
	apply( edit.at, edit.removed.size(), edit.inserted );
	setCursor( edit.at + edit.inserted.size() );
	m_undo.push_back( std::move( edit ) );
}

bool TextEdit::find( std::string_view what, bool backwards ){
	const size_t size = m_text.size();
	if ( what.empty() || what.size() > size ) {
		return false;
	}
	const size_t positions = size - what.size() + 1;
	const auto matches = [&]( size_t at ){
		return std::equal( what.begin(), what.end(), m_text.begin() + at, []( char a, char b ){ return lower( a ) == lower( b ); } );
	};
	// starts behind the beginning of the current match
	const size_t start = std::min( selectionBegin(), positions - 1 );
	const size_t first = hasSelection() || backwards ? 1 : 0;
	for ( size_t i = 0; i < positions; ++i )
	{
		const size_t step = ( i + first ) % positions;
		const size_t at = ( backwards ? start + positions - step : start + step ) % positions;
		if ( matches( at ) ) {
			select( at, at + what.size() );
			return true;
		}
	}
	return false;
}

size_t TextEdit::wordLeft( size_t at ) const {
	while ( at > 0 && !wordCharacter( m_text[at - 1] ) )
		--at;
	while ( at > 0 && wordCharacter( m_text[at - 1] ) )
		--at;
	return at;
}

size_t TextEdit::wordRight( size_t at ) const {
	while ( at < m_text.size() && !wordCharacter( m_text[at] ) )
		++at;
	while ( at < m_text.size() && wordCharacter( m_text[at] ) )
		++at;
	return at;
}

void TextEdit::moveLines( int count, bool select ){
	const int current = lineAt( m_cursor );
	int column = m_column;
	if ( column < 0 ) {
		column = 0;
		for ( size_t at = m_lines[current]; at < m_cursor; at = utf8::nextIndex( m_text, at ) )
			++column;
	}
	const int target = current + count;
	if ( target < 0 ) {
		setCursor( 0, select );
	}
	else if ( target >= lineCount() ) {
		setCursor( m_text.size(), select );
	}
	else{
		size_t at = m_lines[target];
		const size_t end = at + line( target ).size();
		for ( int i = 0; i < column && at < end; ++i )
			at = utf8::nextIndex( m_text, at );
		setCursor( at, select );
	}
	m_column = column;
}

bool TextEdit::key( Key key, const Clipboard& clipboard, int pageLines ){
	const bool shift = key.mods & ModShift;
	const bool ctrl = key.mods & ModCtrl;
	// macOS moves by words with Option; Control does this elsewhere
	const bool word = key.mods & ( ModCtrl | ModAlt );
	if ( ( key.mods & ModAlt ) && key.code != KeyLeft && key.code != KeyRight && key.code != KeyUp && key.code != KeyDown && key.code != KeyBackspace && key.code != KeyDelete ) {
		return false; // may be a shortcut
	}
	const int lineIndex = lineAt( m_cursor );
#if defined( __APPLE__ )
	if ( ctrl && !( key.mods & ModAlt ) && ( key.code == KeyLeft || key.code == KeyRight || ( m_multiline && ( key.code == KeyUp || key.code == KeyDown ) ) ) ) {
		const bool all = key.code == KeyUp || key.code == KeyDown;
		const bool back = key.code == KeyLeft || key.code == KeyUp;
		setCursor( all ? ( back ? 0 : m_text.size() ) : m_lines[lineIndex] + ( back ? 0 : line( lineIndex ).size() ), shift );
		return true;
	}
#endif
	const auto remove = [this]( size_t to ){
		if ( hasSelection() ) {
			replace( selectionBegin(), selectionEnd(), {} );
		}
		else{
			replace( std::min( to, m_cursor ), std::max( to, m_cursor ), {} );
		}
	};

	switch ( key.code )
	{
	case KeyLeft:
		if ( hasSelection() && !shift && !word ) {
			setCursor( selectionBegin() );
		}
		else{
			setCursor( word ? wordLeft( m_cursor ) : utf8::previousIndex( m_text, m_cursor ), shift );
		}
		return true;
	case KeyRight:
		if ( hasSelection() && !shift && !word ) {
			setCursor( selectionEnd() );
		}
		else{
			setCursor( word ? wordRight( m_cursor ) : utf8::nextIndex( m_text, m_cursor ), shift );
		}
		return true;
	case KeyHome:
		setCursor( ctrl ? 0 : m_lines[lineIndex], shift );
		return true;
	case KeyEnd:
		setCursor( ctrl ? m_text.size() : m_lines[lineIndex] + line( lineIndex ).size(), shift );
		return true;
	case KeyBackspace:
		remove( word ? wordLeft( m_cursor ) : utf8::previousIndex( m_text, m_cursor ) );
		return true;
	case KeyDelete:
		remove( word ? wordRight( m_cursor ) : utf8::nextIndex( m_text, m_cursor ) );
		return true;
	}

	if ( m_multiline ) {
		switch ( key.code )
		{
		case KeyUp:
			moveLines( -1, shift );
			return true;
		case KeyDown:
			moveLines( 1, shift );
			return true;
		case KeyPageUp:
			moveLines( -pageLines, shift );
			return true;
		case KeyPageDown:
			moveLines( pageLines, shift );
			return true;
		case KeyReturn:
		case KeyEnter:
			if ( !word ) {
				insert( "\n" );
				return true;
			}
			return false;
		case KeyTab:
			if ( key.mods == 0 ) {
				insert( "\t" );
				return true;
			}
			return false;
		}
	}

	if ( ctrl && !( key.mods & ModAlt ) ) {
		switch ( key.code )
		{
		case 'A':
			selectAll();
			return true;
		case 'C':
		case 'X':
			if ( hasSelection() && clipboard.set ) {
				clipboard.set( selected() );
				if ( key.code == 'X' ) {
					remove( m_cursor );
				}
			}
			return true;
		case 'V':
			if ( clipboard.get ) {
				insert( clipboard.get() );
				m_merge = false;
			}
			return true;
		case 'Z':
			shift ? redo() : undo();
			return true;
		case 'Y':
			redo();
			return true;
		}
	}
	return false;
}
}
