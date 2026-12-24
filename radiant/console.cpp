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

#include <deque>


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
	struct Line
	{
		std::string text;
		int level;
	};
	std::deque<Line> m_lines{ { "", SYS_STD } }; // the last one is not finished
	int m_selected = -1;
	bool m_scroll{};
	static constexpr size_t c_maxLines = 20000;

	std::string text() const {
		std::string all;
		for ( const Line& line : m_lines )
			all += line.text + '\n';
		return all;
	}
public:
	void print( int level, const char* buf, std::size_t length ){
		for ( const char* end = buf + length; buf != end; )
		{
			const char* newline = std::find( buf, end, '\n' );
			Line& line = m_lines.back();
			if ( line.text.empty() || level == SYS_ERR ) {
				line.level = level;
			}
			line.text.append( buf, newline );
			buf = newline;
			if ( buf != end ) {
				++buf;
				m_lines.push_back( { "", level } );
				if ( m_lines.size() > c_maxLines ) {
					m_lines.pop_front();
				}
			}
		}
		m_scroll = true;
	}
	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		ui::Font& font = ui.monoFont();
		const int height = font.height() + ui.px( 1 );
		const int count = int( m_lines.size() ) - ( m_lines.back().text.empty() ? 1 : 0 );
		if ( std::exchange( m_scroll, false ) ) {
			ui::listScrollTo( ui, "!lines", count - 1, height );
		}
		const ui::ListEvent event = ui::list( ui, "!lines", rect, count, m_selected, [&]( const ui::ListRow& row ){
			const Line& line = m_lines[row.index];
			const ui::Color colour = line.level == SYS_ERR ? ui::rgb( 255, 60, 60 ) : line.level == SYS_WRN ? ui::rgb( 255, 127, 0 ) : ui.theme().text;
			ui.drawTextAt( font, line.text, row.rect.x + ui.px( 4 ), row.rect.y, colour );
		}, height );
		if ( event.clicked >= 0 && event.button == ui::MouseRight ) {
			ui.openPopup( "!menu", { ui.mouseX(), ui.mouseY(), 0, 0 } );
		}
		if ( ui.beginPopup( ui.id( "!menu" ) ) ) {
			if ( ui::menuItem( ui, "Copy Line", { .enabled = m_selected >= 0 && m_selected < count } ) ) {
				ui.clipboard.set( m_lines[m_selected].text );
			}
			if ( ui::menuItem( ui, "Copy All" ) ) {
				ui.clipboard.set( text() );
			}
			if ( ui::menuItem( ui, "Clear" ) ) {
				ui.post( [this]{ m_lines.assign( 1, { "", SYS_STD } ); } );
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
