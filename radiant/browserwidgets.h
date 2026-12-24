#pragma once

/// \file
/// \brief Parts of the browsers of the side panel, which show thumbnails in a ViewWidget next to a tree of directories.

#include "ui/ui.h"

#include <string>
#include <vector>

/// \brief Vertical scroll bar beside of something that scrolls itself, such as a ViewWidget.
/// \param value first visible pixel, from 0 to \p total - \p page
/// \param total size of the content, \p page is the visible part of it
/// \return true if \p value was changed
bool ScrollBar_build( ui::Ui& ui, const char* name, const ui::Rect& rect, int& value, int total, int page );
/// \brief Width in pixels.
int ScrollBar_size( ui::Ui& ui );

/// \brief While it exists, lists have the background of a text field, like the ones of the Qt editor.
class FieldBackground
{
	mu_Color& m_colour;
	const mu_Color m_previous;
public:
	explicit FieldBackground( ui::Ui& ui ) : m_colour( ui.style().colors[MU_COLOR_PANELBG] ), m_previous( std::exchange( m_colour, ui.theme().field ) ){
	}
	~FieldBackground(){
		m_colour = m_previous;
	}
	FieldBackground( const FieldBackground& ) = delete;
	FieldBackground& operator=( const FieldBackground& ) = delete;
};

/// \brief Finds rows by typing the beginning of their text, while a list has the keyboard.
class TypeAhead
{
	std::string m_text;
	double m_time{};
public:
	/// \brief Uses the text events of the current pass.
	/// \return index of the found row, or \p current
	int find( ui::Ui& ui, int count, int current, const std::function<std::string_view( int )>& textAt );
};

class DirectoryTree
{
public:
	struct Node
	{
		std::string text;
		std::string path; ///< also the tooltip; empty if it can't be activated
		std::vector<Node> children;
		bool expanded{};
	};

	void set( std::vector<Node> nodes );
	/// \return path that was activated by a double click or Return, else empty. The tree gives up the keyboard then.
	std::string build( ui::Ui& ui, const char* name, const ui::Rect& rect );

private:
	struct Row
	{
		Node* node;
		int depth;
	};
	std::vector<Node> m_nodes;
	std::vector<Row> m_rows; // visible ones, valid if !m_changed
	bool m_changed{ true };
	int m_selected{ -1 };
	int m_width{}, m_fontWidth{};
	TypeAhead m_typeAhead;

	void append( std::vector<Node>& nodes, int depth );
	void update( ui::Ui& ui );
	void toggle( int row );
	int step( ui::Ui& ui ) const {
		return ui.px( 14 );
	}
};
