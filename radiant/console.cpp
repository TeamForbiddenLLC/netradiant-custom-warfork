/*
   Copyright (C) 1999-2006 Id Software, Inc. and contributors.
   For a list of contributors, see the accompanying CONTRIBUTORS file.

   This file is part of GtkRadiant.

   GtkRadiant is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   GtkRadiant is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with GtkRadiant; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "console.h"

#include <ctime>

#include "gtkutil/accelerator.h"
#include "gtkutil/messagebox.h"
#include "stream/stringstream.h"

#include "version.h"
#include "aboutmsg.h"
#include "mainframe.h"
#include "panel.h"
#include "shell/shell.h"

#include <string>
#include <vector>


#ifndef WIN32
#include <unistd.h> // write()
#endif

// handle to the console log file
namespace
{
FILE* g_hLogFile;
}

// called whenever we need to open/close/check the console log file
void Sys_LogFile( bool enable ){
	if ( enable && !g_hLogFile ) {
		// we should be logging and we don't have a log file .. so create it
		if ( string_empty( SettingsPath_get() ) ) {
			return; // cannot open a log file yet
		}
		// open a file to log the console
		// the file handle is g_hLogFile
		// the log file is erased
		const auto name = StringStream( SettingsPath_get(), "radiant.log" );
		g_hLogFile = fopen( name, "w" );
		if ( g_hLogFile != 0 ) {
			globalOutputStream() << "Started logging to " << name << '\n';
			time_t localtime;
			time( &localtime );
			globalOutputStream() << "Today is: " << ctime( &localtime )
			                     << "This is NetRadiant '" RADIANT_VERSION "' compiled " __DATE__ "\n" RADIANT_ABOUTMSG "\n";
		}
		else{
			message_box( "Failed to create log file, check write permissions in Radiant directory.\n",
			                "Console logging", EMessageBoxType::Error );
		}
	}
	else if ( !enable && g_hLogFile != 0 ) {
		// we should not be logging but still we have an active logfile .. close it
		time_t localtime;
		time( &localtime );
		globalOutputStream() << "Closing log file at " << ctime( &localtime ) << '\n';
		fclose( g_hLogFile );
		g_hLogFile = 0;
	}
}

class ConsolePanel final : public Panel
{
	struct Run
	{
		size_t begin;
		int level;
	};
	std::string m_text;
	std::vector<Run> m_runs; // of text of the same level
	std::vector<size_t> m_rows; // beginnings, with long lines wrapped
	size_t m_wrapped{}; // the text before is in m_rows and does not change; is the beginning of a line
	int m_width{}, m_advance{}; // m_rows was made for these

	size_t m_anchor{}, m_cursor{}; // selected text is between these
	bool m_selecting{};

	int m_scroll{}, m_pageHeight{}; // of the last pass
	int m_frame{ -2 };

	void clear(){
		m_text.clear();
		m_runs.clear();
		m_rows.clear();
		m_wrapped = m_anchor = m_cursor = 0;
	}

	/// \brief Appends the rows of the text after m_wrapped.
	void wrap( ui::Font& font ){
		while ( !m_rows.empty() && m_rows.back() >= m_wrapped )
			m_rows.pop_back();
		const size_t columns = std::max( 1, m_width / m_advance ); // tabs are wider
		while ( m_wrapped < m_text.size() )
		{
			const size_t newline = m_text.find( '\n', m_wrapped );
			const size_t end = std::min( newline, m_text.size() );
			size_t begin = m_wrapped;
			m_rows.push_back( begin );
			for ( ;; )
			{
				const std::string_view rest( m_text.data() + begin, end - begin );
				if ( rest.size() <= columns && rest.find( '\t' ) == rest.npos ) {
					break;
				}
				const std::string_view part = rest.substr( 0, columns * 4 + 4 ); // UTF-8 has up to 4 bytes per character
				size_t fit = font.indexAt( part, m_width );
				if ( fit == rest.size() ) {
					break;
				}
				// at a space if there is one
				const size_t space = part.substr( 0, fit ).find_last_of( " \t" );
				fit = space != part.npos ? space + 1 : std::max<size_t>( fit, 1 );
				begin += fit;
				m_rows.push_back( begin );
			}
			if ( newline == m_text.npos ) {
				break; // goes on with the next text
			}
			m_wrapped = newline + 1;
		}
	}
	std::string_view row( int index ) const {
		const size_t end = index + 1 < int( m_rows.size() ) ? m_rows[index + 1] : m_text.size();
		std::string_view text( m_text.data() + m_rows[index], end - m_rows[index] );
		if ( text.ends_with( '\n' ) ) {
			text.remove_suffix( 1 );
		}
		return text;
	}
	static ui::Color colour( const ui::Ui& ui, int level ){
		return level == SYS_ERR ? ui::rgb( 255, 60, 60 ) : level == SYS_WRN ? ui::rgb( 255, 127, 0 ) : ui.theme().text;
	}
	void selectWord( size_t at ){
		const auto isWord = [this]( size_t i ){
			return isalnum( static_cast<unsigned char>( m_text[i] ) ) || m_text[i] == '_' || ( m_text[i] & 0x80 ) != 0;
		};
		for ( m_anchor = at; m_anchor > 0 && isWord( m_anchor - 1 ); )
			--m_anchor;
		for ( m_cursor = at; m_cursor < m_text.size() && isWord( m_cursor ); )
			++m_cursor;
	}
	void selectLine( size_t at ){
		const size_t before = at == 0 ? m_text.npos : m_text.rfind( '\n', at - 1 );
		m_anchor = before == m_text.npos ? 0 : before + 1;
		m_cursor = std::min( m_text.find( '\n', at ), m_text.size() );
	}
	void handleMouse( ui::Ui& ui, const ui::Rect& body, const ui::Rect& content, int height ){
		mu_Context& mu = ui.mu();
		const ui::Id id = ui.id( "!text" );
		mu_update_control( &mu, id, body, 0 );
		if ( m_rows.empty() || mu.focus != id ) {
			m_selecting = false;
			return;
		}
		const int index = std::clamp( ui.mouseY() < content.y ? 0 : ( ui.mouseY() - content.y ) / height, 0, int( m_rows.size() ) - 1 );
		const size_t at = m_rows[index] + ui.monoFont().indexAt( row( index ), ui.mouseX() - content.x );
		if ( ui.pressed( id ) ) {
			m_selecting = ui.clicks() == 1;
			if ( ui.clicks() == 2 ) {
				selectWord( at );
			}
			else if ( ui.clicks() > 2 ) {
				selectLine( at );
			}
			else{
				m_cursor = at;
				if ( !( ui.modifiers() & ui::ModShift ) ) {
					m_anchor = at;
				}
			}
		}
		else if ( m_selecting && mu.mouse_down == MU_MOUSE_LEFT ) {
			m_cursor = at;
			if ( const int beyond = std::min( 0, ui.mouseY() - body.y ) + std::max( 0, ui.mouseY() - body.y - body.h ) ) {
				mu_get_current_container( &mu )->scroll.y += std::clamp( beyond, -height, height );
				ui.requestRedraw();
			}
		}
		else{
			m_selecting = false;
		}
	}
public:
	void print( int level, const char* buf, std::size_t length ){
		if ( length != 0 && ( m_runs.empty() || m_runs.back().level != level ) ) {
			m_runs.push_back( { m_text.size(), level } );
		}
		m_text.append( buf, length );
	}
	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		mu_Context& mu = ui.mu();
		ui::Font& font = ui.monoFont();
		const int height = font.height() + ui.px( 1 );
		const int margin = ui.px( 4 );
		mu_Container& container = *mu_get_container( &mu, "!lines" );
		if ( mu.frame - std::exchange( m_frame, mu.frame ) > 1 ) { // was not shown
			container.scroll.y = m_scroll;
		}

		// stay at the end, or at the same text if the user has scrolled up
		const bool atEnd = !m_selecting && container.scroll.y + m_pageHeight >= int( m_rows.size() ) * height;
		const int width = std::max( ui.px( 40 ), rect.w - ui.style().scrollbar_size - margin * 2 );
		const int advance = std::max( 1, font.width( "M" ) );
		if ( width != m_width || advance != m_advance ) {
			const size_t top = m_rows.empty() ? 0 : m_rows[std::clamp( container.scroll.y / height, 0, int( m_rows.size() ) - 1 )];
			m_width = width;
			m_advance = advance;
			m_wrapped = 0;
			wrap( font );
			container.scroll.y = std::max( 0, int( std::ranges::upper_bound( m_rows, top ) - m_rows.begin() ) - 1 ) * height;
		}
		else if ( m_wrapped < m_text.size() ) {
			wrap( font );
		}
		const int count = int( m_rows.size() );
		container.content_size = { 0, count * height };
		if ( atEnd ) {
			container.scroll.y = count * height; // limited by the region
		}

		const int padding = std::exchange( mu.style->padding, 0 );
		ui::beginRegion( ui, "!lines", rect );
		mu.style->padding = padding;
		const ui::Rect body = container.body;
		mu_Layout& layout = mu.layout_stack.items[mu.layout_stack.idx - 1];
		const ui::Rect content{ layout.body.x + margin, layout.body.y, body.w - margin * 2, count * height };
		layout.max = { layout.body.x, content.y + content.h };
		m_pageHeight = body.h;
		m_scroll = container.scroll.y;

		handleMouse( ui, body, content, height );

		const size_t selectionBegin = std::min( m_anchor, m_cursor ), selectionEnd = std::max( m_anchor, m_cursor );
		const int last = std::min( count - 1, ( body.y + body.h - content.y ) / height );
		for ( int i = std::max( 0, ( body.y - content.y ) / height ); i <= last; ++i )
		{
			const std::string_view text = row( i );
			const size_t begin = m_rows[i], end = begin + text.size();
			const int y = content.y + i * height;
			const auto xAt = [&]( size_t at ){
				return content.x + font.width( text.substr( 0, at - begin ) );
			};
			if ( selectionBegin < selectionEnd && selectionBegin <= end && selectionEnd > begin ) {
				const int x = xAt( std::max( begin, selectionBegin ) );
				const int newline = selectionEnd > end ? advance / 2 : 0;
				ui.drawRect( { x, y, xAt( std::min( end, selectionEnd ) ) - x + newline, height }, ui.theme().selection );
			}
			auto run = std::ranges::upper_bound( m_runs, begin, {}, &Run::begin ) - 1;
			for ( size_t at = begin; at < end; ++run )
			{
				const size_t next = run + 1 == m_runs.end() ? end : std::min( end, ( run + 1 )->begin );
				ui.drawTextAt( font, text.substr( at - begin, next - at ), xAt( at ), y, colour( ui, run->level ) );
				at = next;
			}
		}
		ui::endRegion( ui );

		if ( mu.mouse_pressed == ui::MouseRight && mu_mouse_over( &mu, rect ) ) {
			ui.openPopup( "!menu", { ui.mouseX(), ui.mouseY(), 0, 0 } );
		}
		if ( ui.beginPopup( ui.id( "!menu" ) ) ) {
			if ( ui::menuItem( ui, "Copy", { .enabled = selectionBegin < selectionEnd } ) ) {
				ui.clipboard.set( m_text.substr( selectionBegin, selectionEnd - selectionBegin ) );
			}
			ui::menuSeparator( ui );
			if ( ui::menuItem( ui, "Select All", { .enabled = !m_text.empty() } ) ) {
				m_anchor = 0;
				m_cursor = m_text.size();
				ui.requestRedraw();
			}
			if ( ui::menuItem( ui, "Copy All" ) ) {
				ui.clipboard.set( m_text );
			}
			if ( ui::menuItem( ui, "Clear" ) ) {
				ui.post( [this]{ clear(); } );
			}
			ui.endPopup();
		}
	}
};

static ConsolePanel& Console_get(){
	static ConsolePanel* console = new ConsolePanel; // never destroyed, as anything may print at exit
	return *console;
}

Panel* Console_constructWindow(){
	return &Console_get();
}

std::size_t Sys_Print( int level, const char* buf, std::size_t length ){
	const bool contains_newline = std::find( buf, buf + length, '\n' ) != buf + length;

	if ( level == SYS_ERR ) {
		Sys_LogFile( true );
	}

	if ( g_hLogFile != 0 ) {
		fwrite( buf, 1, length, g_hLogFile );
		if ( contains_newline ) {
			fflush( g_hLogFile );
		}
	}

	if ( level != SYS_NOCON ) {
#ifndef WIN32
		{  // on linux/macos log also to terminal
			switch ( level )
			{
			case SYS_WRN:
			case SYS_ERR:
				write( 2, buf, length );
				break;
			case SYS_STD:
			case SYS_VRB:
			default:
				write( 1, buf, length );
				break;
			}
		}
#endif

		Console_get().print( level, buf, length );
		if ( contains_newline && shell::globalShell().initialized() ) {
			shell::globalShell().ui().requestRedraw();
			// update the console immediately if we're doing something time-consuming
			if ( !ScreenUpdates_Enabled() ) {
				ScreenUpdates_process();
			}
		}
	}
	return length;
}


template<int level>
class SysPrintStream : public TextOutputStream
{
public:
	std::size_t write( const char* buffer, std::size_t length ) override {
		return Sys_Print( level, buffer, length );
	}
};

TextOutputStream& getSysPrintOutputStream(){
	static SysPrintStream<SYS_STD> stream;
	return stream;
}

TextOutputStream& getSysPrintWarningStream(){
	static SysPrintStream<SYS_WRN> stream;
	return stream;
}

TextOutputStream& getSysPrintErrorStream(){
	static SysPrintStream<SYS_ERR> stream;
	return stream;
}
