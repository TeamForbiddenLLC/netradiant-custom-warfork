#pragma once

/// \file
/// \brief Text editing without any drawing: cursor, selection, undo.

#include "keys.h"

#include <algorithm>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{
struct Clipboard
{
	std::function<std::string()> get;
	std::function<void( const std::string& )> set;
};

class TextEdit
{
public:
	explicit TextEdit( bool multiline = false ) : m_multiline( multiline ){
	}

	/// \brief Replaces everything and forgets the undo history.
	void reset( std::string text );
	const std::string& text() const {
		return m_text;
	}
	/// \brief Changes with each modification of the text.
	unsigned revision() const {
		return m_revision;
	}

	size_t cursor() const {
		return m_cursor;
	}
	size_t selectionBegin() const {
		return std::min( m_cursor, m_anchor );
	}
	size_t selectionEnd() const {
		return std::max( m_cursor, m_anchor );
	}
	bool hasSelection() const {
		return m_cursor != m_anchor;
	}
	std::string selected() const {
		return m_text.substr( selectionBegin(), selectionEnd() - selectionBegin() );
	}

	void setCursor( size_t at, bool select = false );
	void selectAll();
	void selectWord( size_t at );
	void select( size_t begin, size_t end );

	/// \brief Replaces the selection.
	void insert( std::string_view text );
	void undo();
	void redo();
	bool canUndo() const {
		return !m_undo.empty();
	}
	bool canRedo() const {
		return !m_redo.empty();
	}

	/// \brief Selects the next match after the cursor, wrapping around. Ignores ASCII case.
	bool find( std::string_view what, bool backwards = false );

	/// \param pageLines cursor movement of the Page Up and Page Down keys
	/// \return true if the key is used by the editor
	bool key( Key key, const Clipboard& clipboard, int pageLines = 20 );

	int lineCount() const {
		return int( m_lines.size() );
	}
	std::string_view line( int index ) const;
	size_t lineStart( int index ) const {
		return m_lines[index];
	}
	int lineAt( size_t at ) const;

private:
	struct Edit
	{
		size_t at;
		std::string removed, inserted;
		size_t cursor, anchor; // before
	};

	void replace( size_t begin, size_t end, std::string_view text );
	void apply( size_t at, size_t length, std::string_view text );
	void updateLines();
	size_t wordLeft( size_t at ) const;
	size_t wordRight( size_t at ) const;
	void moveLines( int count, bool select );

	bool m_multiline;
	std::string m_text;
	std::vector<size_t> m_lines{ 0 };
	size_t m_cursor{}, m_anchor{};
	int m_column = -1; // characters, wanted by vertical movement
	bool m_merge{}; // append typing to the last edit
	std::vector<Edit> m_undo, m_redo;
	unsigned m_revision{};
};
}
