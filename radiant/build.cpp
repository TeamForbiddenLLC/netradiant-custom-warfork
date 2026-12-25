/*
   Copyright (C) 2001-2006, William Joseph.
   All Rights Reserved.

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

#include "build.h"
#include "debugging/debugging.h"

#include <map>
#include <list>
#include "stream/stringstream.h"
#include "versionlib.h"

#include "qe3.h"
#include "mainframe.h"

typedef std::map<CopiedString, CopiedString> Variables;
Variables g_build_variables;

void build_clear_variables(){
	g_build_variables.clear();
}

void build_set_variable( const char* name, const char* value ){
	g_build_variables[name] = value;
}

const char* build_get_variable( const char* name ){
	Variables::iterator i = g_build_variables.find( name );
	if ( i != g_build_variables.end() ) {
		return ( *i ).second.c_str();
	}
	globalErrorStream() << "undefined build variable: " << Quoted( name ) << '\n';
	return "";
}

#include "xml/ixml.h"
#include "xml/xmlelement.h"

class Evaluatable
{
public:
	virtual Evaluatable* clone() const = 0;
	virtual StringBuffer evaluate() const = 0;
	virtual void exportXML( XMLImporter& importer ) const = 0;
};

class VariableString final : public Evaluatable
{
	CopiedString m_string;
public:
	VariableString() = default;
	VariableString( const char* string ) : m_string( string ){
	}
	Evaluatable* clone() const override {
		return new VariableString( *this );
	}
	const char* c_str() const {
		return m_string.c_str();
	}
	void setString( const char* string ){
		m_string = string;
	}
	StringBuffer evaluate() const override {
		StringBuffer variable( 32 ), output( 256 );
		bool in_variable = false;
		for ( const char* i = m_string.c_str(); *i != '\0'; ++i )
		{
			if ( !in_variable ) {
				switch ( *i )
				{
				case '[':
					in_variable = true;
					break;
				default:
					output.push_back( *i );
					break;
				}
			}
			else
			{
				switch ( *i )
				{
				case ']':
					in_variable = false;
					output.push_string( build_get_variable( variable.c_str() ) );
					variable.clear();
					break;
				default:
					variable.push_back( *i );
					break;
				}
			}
		}
		return output;
	}
	void exportXML( XMLImporter& importer ) const override {
		importer << c_str();
	}
};

class Conditional final : public Evaluatable
{
	VariableString m_test;
public:
	VariableString m_result;
	Conditional( VariableString&& test ) : m_test( std::move( test ) ){
	}
	Evaluatable* clone() const override {
		return new Conditional( *this );
	}
	StringBuffer evaluate() const override {
		if ( !m_test.evaluate().empty() ) {
			return m_result.evaluate();
		}
		return {};
	}
	void exportXML( XMLImporter& importer ) const override {
		StaticElement conditionElement( "cond" );
		conditionElement.insertAttribute( "value", m_test.c_str() );
		importer.pushElement( conditionElement );
		m_result.exportXML( importer );
		importer.popElement( conditionElement.name() );
	}
};

typedef std::vector<std::unique_ptr<Evaluatable>> Evaluatables;

class Tool
{
	Evaluatables m_evaluatables;
public:
	Tool() = default;
	Tool( const Tool& other ){
		m_evaluatables.reserve( other.m_evaluatables.size() );
		for ( const auto& e : other.m_evaluatables )
			push_back( e->clone() );
	}
	Tool( Tool&& other ) noexcept = default;
	Tool& operator=( Tool&& other ) noexcept = default;
	void push_back( Evaluatable* evaluatable ){
		m_evaluatables.emplace_back( evaluatable );
	}
	StringBuffer evaluate() const {
		StringBuffer output( 256 );
		for ( const auto& e : m_evaluatables )
			output.push_string( e->evaluate().c_str() );
		return output;
	}
	void exportXML( XMLImporter& importer ) const {
		for ( const auto& e : m_evaluatables )
			e->exportXML( importer );
	}
};


class XMLElementParser : public TextOutputStream
{
public:
	virtual XMLElementParser& pushElement( const XMLElement& element ) = 0;
	virtual void popElement( const char* name ) = 0;
};

class VariableStringXMLConstructor final : public XMLElementParser
{
	StringBuffer m_buffer{ 256 };
	VariableString& m_variableString;
public:
	VariableStringXMLConstructor( VariableString& variableString ) : m_variableString( variableString ){
	}
	~VariableStringXMLConstructor(){
		m_variableString.setString( m_buffer.c_str() );
	}
	std::size_t write( const char* buffer, std::size_t length ) override {
		m_buffer.push_range( buffer, buffer + length );
		return length;
	}
	XMLElementParser& pushElement( const XMLElement& element ) override {
		ERROR_MESSAGE( "parse error: invalid element " << Quoted( element.name() ) );
		return *this;
	}
	void popElement( const char* name ) override {
	}
};

class ConditionalXMLConstructor final : public XMLElementParser
{
	StringBuffer m_buffer{ 256 };
	Conditional& m_conditional;
public:
	ConditionalXMLConstructor( Conditional& conditional ) : m_conditional( conditional ){
	}
	~ConditionalXMLConstructor(){
		m_conditional.m_result.setString( m_buffer.c_str() );
	}
	std::size_t write( const char* buffer, std::size_t length ) override {
		m_buffer.push_range( buffer, buffer + length );
		return length;
	}
	XMLElementParser& pushElement( const XMLElement& element ) override {
		ERROR_MESSAGE( "parse error: invalid element " << Quoted( element.name() ) );
		return *this;
	}
	void popElement( const char* name ) override {
	}
};

class ToolXMLConstructor final : public XMLElementParser
{
	StringBuffer m_buffer{ 256 };
	Tool& m_tool;
	ConditionalXMLConstructor* m_conditional;
public:
	ToolXMLConstructor( Tool& tool ) : m_tool( tool ){
	}
	~ToolXMLConstructor(){
		flush();
	}
	std::size_t write( const char* buffer, std::size_t length ) override {
		m_buffer.push_range( buffer, buffer + length );
		return length;
	}
	XMLElementParser& pushElement( const XMLElement& element ) override {
		if ( string_equal( element.name(), "cond" ) ) {
			flush();
			auto *conditional = new Conditional( VariableString( element.attribute( "value" ) ) );
			m_tool.push_back( conditional );
			m_conditional = new ConditionalXMLConstructor( *conditional );
			return *m_conditional;
		}
		else
		{
			ERROR_MESSAGE( "parse error: invalid element " << Quoted( element.name() ) );
			return *this;
		}
	}
	void popElement( const char* name ) override {
		if ( string_equal( name, "cond" ) ) {
			delete m_conditional;
		}
	}

	void flush(){
		if ( !m_buffer.empty() ) {
			m_tool.push_back( new VariableString( m_buffer.c_str() ) );
			// q3map2 ExtraResourcePaths hack
			if( strstr( m_buffer.c_str(), "[RadiantPath]q3map2.[ExecutableType]" ) != nullptr // is q3map2
			 && strstr( m_buffer.c_str(), "[ExtraResourcePaths]" ) == nullptr ){ // has no extra path right away (could have been added by this before)
				m_tool.push_back( new VariableString( "[ExtraResourcePaths]" ) );
			}
			m_buffer.clear();
		}
	}
};

typedef VariableString BuildCommand;
typedef std::list<BuildCommand> Build;

class BuildXMLConstructor final : public XMLElementParser
{
	VariableStringXMLConstructor* m_variableString;
	Build& m_build;
public:
	BuildXMLConstructor( Build& build ) : m_build( build ){
	}
	std::size_t write( const char* buffer, std::size_t length ) override {
		return length;
	}
	XMLElementParser& pushElement( const XMLElement& element ) override {
		if ( string_equal( element.name(), "command" ) ) {
			m_build.push_back( BuildCommand() );
			m_variableString = new VariableStringXMLConstructor( m_build.back() );
			return *m_variableString;
		}
		else
		{
			ERROR_MESSAGE( "parse error: invalid element" );
			return *this;
		}
	}
	void popElement( const char* name ) override {
		delete m_variableString;
	}
};

typedef std::pair<CopiedString, Build> BuildPair;
constexpr char SEPARATOR_STRING[] = "-";
inline bool is_separator( const CopiedString& name, const Build& commands ){
	return string_equal( name.c_str(), SEPARATOR_STRING )
		&& std::ranges::all_of( commands, string_empty, &BuildCommand::c_str ); // true for empty range
}


typedef std::list<BuildPair> Project;

Project::iterator Project_find( Project& project, std::size_t index ){
	return index < project.size()
	       ? std::next( project.begin(), index )
	       : project.end();
}
// returns either found index or fallback to 0
size_t Project_find( const Project& project, const Project::const_iterator iterator ){
	size_t idx = 0;
	for( auto i = project.cbegin(); i != project.cend(); ++i, ++idx )
		if( i == iterator )
			return idx;
	return 0;
}

Build::iterator Build_find( Build& build, std::size_t index ){
	Build::iterator i = build.begin();
	while ( index-- != 0 && i != build.end() )
	{
		++i;
	}
	return i;
}

typedef std::map<CopiedString, Tool> Tools;

class ProjectXMLConstructor : public XMLElementParser
{
	ToolXMLConstructor* m_tool;
	BuildXMLConstructor* m_build;
	Project& m_project;
	Tools& m_tools;
public:
	ProjectXMLConstructor( Project& project, Tools& tools ) : m_project( project ), m_tools( tools ){
	}
	std::size_t write( const char* buffer, std::size_t length ) override {
		return length;
	}
	XMLElementParser& pushElement( const XMLElement& element ) override {
		if ( string_equal( element.name(), "var" ) ) {
			Tools::iterator i = m_tools.insert( Tools::value_type( element.attribute( "name" ), Tool() ) ).first;
			m_tool = new ToolXMLConstructor( ( *i ).second );
			return *m_tool;
		}
		else if ( string_equal( element.name(), "build" ) ) {
			m_project.push_back( Project::value_type( element.attribute( "name" ), Build() ) );
			m_build = new BuildXMLConstructor( m_project.back().second );
			return *m_build;
		}
		else if ( string_equal( element.name(), "separator" ) ) {
			m_project.push_back( Project::value_type( SEPARATOR_STRING, Build() ) );
			return *this;
		}
		else
		{
			ERROR_MESSAGE( "parse error: invalid element" );
			return *this;
		}
	}
	void popElement( const char* name ) override {
		if ( string_equal( name, "var" ) ) {
			delete m_tool;
		}
		else if ( string_equal( name, "build" ) ) {
			delete m_build;
		}
	}
};

class SkipAllParser : public XMLElementParser
{
public:
	std::size_t write( const char* buffer, std::size_t length ) override {
		return length;
	}
	XMLElementParser& pushElement( const XMLElement& element ) override {
		return *this;
	}
	void popElement( const char* name ) override {
	}
};

class RootXMLConstructor : public XMLElementParser
{
	CopiedString m_elementName;
	XMLElementParser& m_parser;
	SkipAllParser m_skip;
	Version m_version;
	bool m_compatible;
public:
	RootXMLConstructor( const char* elementName, XMLElementParser& parser, const char* version ) :
		m_elementName( elementName ),
		m_parser( parser ),
		m_version( version_parse( version ) ),
		m_compatible( false ){
	}
	std::size_t write( const char* buffer, std::size_t length ) override {
		return length;
	}
	XMLElementParser& pushElement( const XMLElement& element ) override {
		if ( string_equal( element.name(), m_elementName.c_str() ) ) {
			Version dataVersion( version_parse( element.attribute( "version" ) ) );
			if ( version_compatible( m_version, dataVersion ) ) {
				m_compatible = true;
				return m_parser;
			}
			else
			{
				return m_skip;
			}
		}
		else
		{
			//ERROR_MESSAGE( "parse error: invalid element " << Quoted( element.name() ) );
			return *this;
		}
	}
	void popElement( const char* name ) override {
	}

	bool versionCompatible() const {
		return m_compatible;
	}
};

namespace
{
Project g_build_project;
bool g_build_changed = false;
Project::const_iterator g_lastExecutedBuild;
Tools g_build_tools;
bool g_tools_changed = false;
}

void build_error_undefined_tool( const char* build, const char* tool ){
	globalErrorStream() << "build " << Quoted( build ) << " refers to undefined tool " << Quoted( tool ) << '\n';
}

void project_verify( Project& project, Tools& tools ){
#if 0
	for ( Project::iterator i = project.begin(); i != project.end(); ++i )
	{
		Build& build = ( *i ).second;
		for ( Build::iterator j = build.begin(); j != build.end(); ++j )
		{
			Tools::iterator k = tools.find( ( *j ).first );
			if ( k == g_build_tools.end() ) {
				build_error_undefined_tool( ( *i ).first.c_str(), ( *j ).first.c_str() );
			}
		}
	}
#endif
}

void build_init_tools(){
	for ( const auto& [ name, tool ] : g_build_tools )
	{
		build_set_variable( name.c_str(), tool.evaluate().c_str() );
	}
}

std::vector<CopiedString> build_construct_commands( size_t buildIdx, bool* allowRunEngine ){
	build_init_variables();
	build_init_tools();

	std::vector<CopiedString> commands;
	bool runEngineAllowed = true;

	if ( const auto buildIt = Project_find( g_build_project, buildIdx ); buildIt != g_build_project.end() )
	{
		g_lastExecutedBuild = buildIt;
		for ( const auto& command : buildIt->second )
		{
			if ( const StringBuffer output = command.evaluate(); !output.empty() )
			{
				if ( string_equal( output.c_str(), RADIANT_NO_AUTO_RUN_MARKER ) ) {
					runEngineAllowed = false;
					continue;
				}
				commands.emplace_back( output.c_str() );
			}
		}
	}
	else
	{
		globalErrorStream() << "build #" << buildIdx << " not defined";
	}
	build_clear_variables();
	if ( allowRunEngine != nullptr ) {
		*allowRunEngine = runEngineAllowed;
	}
	return commands;
}


typedef std::vector<XMLElementParser*> XMLElementStack;

class XMLParser : public XMLImporter
{
	XMLElementStack m_stack;
public:
	XMLParser( XMLElementParser& parser ){
		m_stack.push_back( &parser );
	}
	std::size_t write( const char* buffer, std::size_t length ) override {
		return m_stack.back()->write( buffer, length );
	}
	void pushElement( const XMLElement& element ) override {
		m_stack.push_back( &m_stack.back()->pushElement( element ) );
	}
	void popElement( const char* name ) override {
		m_stack.pop_back();
		m_stack.back()->popElement( name );
	}
};

#include "stream/textfilestream.h"
#include "xml/xmlparser.h"

constexpr char BUILDMENU_VERSION[] = "2.0";

bool build_commands_parse( const char* filename ){
	TextFileInputStream projectFile( filename );
	if ( !projectFile.failed() ) {
		ProjectXMLConstructor projectConstructor( g_build_project, g_build_tools );
		RootXMLConstructor rootConstructor( "project", projectConstructor, BUILDMENU_VERSION );
		XMLParser importer( rootConstructor );
		XMLStreamParser parser( projectFile );
		parser.exportXML( importer );

		if ( rootConstructor.versionCompatible() ) {
			project_verify( g_build_project, g_build_tools );

			return true;
		}
		globalErrorStream() << "failed to parse build menu: " << Quoted( filename ) << '\n';
	}
	return false;
}

void build_commands_clear(){
	g_build_project.clear();
	g_build_tools.clear();
}

class BuildXMLExporter
{
	const Build& m_build;
public:
	BuildXMLExporter( const Build& build ) : m_build( build ){
	}
	void exportXML( XMLImporter& importer ) const {
		importer << '\n';
		for ( const auto& command : m_build )
		{
			StaticElement commandElement( "command" );
			importer.pushElement( commandElement );
			command.exportXML( importer );
			importer.popElement( commandElement.name() );
			importer << '\n';
		}
	}
};

class ProjectXMLExporter
{
	const Project& m_project;
	const Tools& m_tools;
public:
	ProjectXMLExporter( const Project& project, const Tools& tools ) : m_project( project ), m_tools( tools ){
	}
	void exportXML( XMLImporter& importer ) const {
		StaticElement projectElement( "project" );
		projectElement.insertAttribute( "version", BUILDMENU_VERSION );
		importer.pushElement( projectElement );
		importer << '\n';

		for ( const auto& [ name, tool ] : m_tools )
		{
			StaticElement toolElement( "var" );
			toolElement.insertAttribute( "name", name.c_str() );
			importer.pushElement( toolElement );
			tool.exportXML( importer );
			importer.popElement( toolElement.name() );
			importer << '\n';
		}
		for ( const auto& [ name, build ] : m_project )
		{
			if ( is_separator( name, build ) ) {
				StaticElement buildElement( "separator" );
				importer.pushElement( buildElement );
				importer.popElement( buildElement.name() );
				importer << '\n';
			}
			else
			{
				StaticElement buildElement( "build" );
				buildElement.insertAttribute( "name", name.c_str() );
				importer.pushElement( buildElement );
				BuildXMLExporter buildExporter( build );
				buildExporter.exportXML( importer );
				importer.popElement( buildElement.name() );
				importer << '\n';
			}
		}
		importer.popElement( projectElement.name() );
	}
};

#include "xml/xmlwriter.h"

void build_commands_write( const char* filename ){
	TextFileOutputStream projectFile( filename );
	if ( !projectFile.failed() ) {
		XMLStreamWriter writer( projectFile );
		ProjectXMLExporter projectExporter( g_build_project, g_build_tools );
		writer << '\n';
		projectExporter.exportXML( writer );
		writer << '\n';
	}
}


#include "gtkutil/menu.h"
#include "shell/shell.h"
#include "stream/memstream.h"

void Build_refreshMenu( Menu* menu );

constexpr char LAST_ITER_STRING[] = "+";

/// \brief List whose rows are edited in place. The last row adds a new one.
class EditableList
{
	int m_edited{ -1 };
	bool m_focusEditor{};
	std::string m_text;
	int m_pressed{ -1 }; ///< row that may be dragged
	int m_pressedX{}, m_pressedY{};
	bool m_copyDragged{};
	int m_target{ -1 }; ///< the dragged row goes in front of this one

	void startEditing( ui::Ui& ui, const std::string& text ){
		m_edited = selected;
		m_focusEditor = true;
		m_text = text;
		ui.requestRedraw();
	}
public:
	int selected{ -1 };

	virtual ~EditableList() = default;
	/// \brief Number of rows without the last one.
	virtual int count() const = 0;
	virtual std::string text( int row ) const = 0;
	/// \brief \p row was edited; it is count() for a new one.
	virtual void edited( int row, const char* text ) = 0;
	/// \brief Moves or copies the row \p from in front of the row \p to.
	virtual void dropped( int from, int to, bool copy ) = 0;
	virtual void remove( int row ) = 0;
	virtual void copy( int row ) = 0;
	/// \brief Inserts what was copied in front of \p row.
	/// \return false if nothing was copied
	virtual bool paste( int row ) = 0;

	void build( ui::Ui& ui, const char* name, const ui::Rect& rect ){
		const int rows = count() + 1;
		const int rowHeight = ui.px( 20 ), padding = ui.px( 5 );
		selected = std::min( selected, rows - 1 );
		int width = 0;
		for ( int i = 0; i < rows - 1; ++i )
			width = std::max( width, ui.font().width( text( i ) ) + padding * 2 );

		int finished = -1; // rows must not change while they are drawn
		bool dropAllowed = false;
		const ui::ListEvent event = ui::list( ui, name, rect, rows, selected, [&]( const ui::ListRow& row ){
			if ( row.index == m_edited ) {
				if ( std::exchange( m_focusEditor, false ) ) {
					ui.field.focusNext = true;
				}
				if ( ui::textFieldRaw( ui, ui.id( "!edit" ), row.rect, m_text, {} ) & ui::Finished ) {
					finished = m_edited;
				}
				return;
			}
			ui.drawText( { row.rect.x + padding, row.rect.y, row.rect.w - padding * 2, row.rect.h }, row.index < rows - 1 ? text( row.index ) : LAST_ITER_STRING, ui.theme().text );
			if ( row.index == m_target ) {
				ui.drawRect( { row.rect.x, row.rect.y, row.rect.w, ui.px( 2 ) }, ui.theme().accent );
				dropAllowed = true;
			}
		}, 0, width );

		if ( event.clicked >= 0 && event.button == ui::MouseLeft && event.clicks == 1 && event.clicked < rows - 1 ) {
			m_pressed = event.clicked;
			m_pressedX = ui.mouseX();
			m_pressedY = ui.mouseY();
			m_copyDragged = ui.modifiers() == ui::ModCtrl;
		}
		if ( event.clicked >= 0 && event.clicked != m_edited && event.clicks == 2 ) {
			m_pressed = -1;
			startEditing( ui, text( event.clicked ) );
		}
		drag( ui, event, rowHeight, dropAllowed );

		if ( finished >= 0 ) {
			m_edited = -1;
			finish( finished );
			ui.requestRedraw();
		}
		else if ( event.focused && m_edited < 0 && selected >= 0 ) {
			if ( ui.keyPressed( { ui::KeyF1 + 1 } ) ) {
				startEditing( ui, text( selected ) );
			}
			else if ( ui.keyPressed( { ui::KeyDelete } ) && selected < count() ) {
				remove( selected );
			}
			else if ( ui.keyPressed( { 'C', ui::ModCtrl } ) && selected < count() ) {
				copy( selected );
			}
			else if ( ui.keyPressed( { 'V', ui::ModCtrl } ) && paste( selected ) ) {
				++selected; // stays at the same one
			}
		}
	}
private:
	void finish( int row ){
		const int before = count();
		const bool isNew = row == before;
		if ( isNew ? m_text.empty() || m_text == LAST_ITER_STRING : m_text == text( row ) ) {
			return;
		}
		edited( row, m_text.c_str() );
		if ( count() < before && selected > row ) { // was deleted
			--selected;
		}
	}
	void drag( ui::Ui& ui, const ui::ListEvent& event, int rowHeight, bool dropAllowed ){
		if ( m_pressed < 0 ) {
			return;
		}
		if ( ui.mu().mouse_down == 0 ) {
			const int from = std::exchange( m_pressed, -1 ), to = std::exchange( m_target, -1 );
			if ( dropAllowed && ( m_copyDragged || ( to != from && to != from + 1 ) ) ) {
				dropped( from, to, m_copyDragged );
				selected = to > from && !m_copyDragged ? to - 1 : to;
			}
			ui.requestRedraw();
			return;
		}
		if ( m_target < 0 && std::abs( ui.mouseX() - m_pressedX ) + std::abs( ui.mouseY() - m_pressedY ) <= ui.px( 6 ) ) {
			return;
		}
		// rows are at a multiple of the height from the one that was pressed
		const int target = m_pressed + int( std::floor( float( ui.mouseY() - m_pressedY ) / rowHeight + .5f ) );
		const int wanted = target >= m_pressed ? target + ( target != m_pressed ) : target;
		m_target = wanted >= 0 && wanted <= count() ? wanted : -2; // not below the last row
		ui.requestRedraw();
	}
};

class ProjectList final : public EditableList
{
	BuildPair m_copied;
public:
	Project& m_project;
	bool m_changed{};
	ProjectList( Project& project ) : m_project( project ){
	}
	int count() const override {
		return int( m_project.size() );
	}
	std::string text( int row ) const override {
		return row < count() ? Project_find( m_project, row )->first.c_str() : LAST_ITER_STRING;
	}
	Build* build(){
		const auto i = selected < 0 ? m_project.end() : Project_find( m_project, selected );
		return i != m_project.end() ? &i->second : nullptr;
	}
	void edited( int row, const char* text ) override {
		Project::iterator i = Project_find( m_project, row );
		if ( i == m_project.end() ) { // add new
			m_project.push_back( Project::value_type( text, Build() ) );
		}
		else if ( string_empty( text ) ) { // empty = delete
			m_project.erase( i );
		}
		else
		{
			i->first = text;
		}
		changed();
	}
	void dropped( int from, int to, bool copy ) override {
		const auto source = Project_find( m_project, from ), target = Project_find( m_project, to );
		if ( copy ) {
			m_project.insert( target, *source );
		}
		else{
			m_project.splice( target, m_project, source );
		}
		changed();
	}
	void remove( int row ) override {
		m_project.erase( Project_find( m_project, row ) );
		changed();
	}
	void copy( int row ) override {
		m_copied = *Project_find( m_project, row );
	}
	bool paste( int row ) override {
		if ( m_copied.first.empty() ) {
			return false;
		}
		m_project.insert( Project_find( m_project, row ), m_copied );
		changed();
		return true;
	}
private:
	void changed(){
		m_changed = true;
		Build_refreshMenu( g_bsp_menu );
	}
};

class CommandList final : public EditableList
{
	BuildCommand m_copied;
public:
	Build* m_build{}; ///< of the selected menu item
	int count() const override {
		return int( m_build->size() );
	}
	std::string text( int row ) const override {
		return row < count() ? Build_find( *m_build, row )->c_str() : LAST_ITER_STRING;
	}
	void edited( int row, const char* text ) override {
		Build::iterator i = Build_find( *m_build, row );
		if ( i == m_build->end() ) { // add new
			m_build->push_back( VariableString( text ) );
		}
		else if ( string_empty( text ) ) { // empty = delete
			m_build->erase( i );
		}
		else
		{
			i->setString( text );
		}
		changed();
	}
	void dropped( int from, int to, bool copy ) override {
		const auto source = Build_find( *m_build, from ), target = Build_find( *m_build, to );
		if ( copy ) {
			m_build->insert( target, *source );
		}
		else{
			m_build->splice( target, *m_build, source );
		}
		changed();
	}
	void remove( int row ) override {
		m_build->erase( Build_find( *m_build, row ) );
		changed();
	}
	void copy( int row ) override {
		m_copied = *Build_find( *m_build, row );
	}
	bool paste( int row ) override {
		if ( string_empty( m_copied.c_str() ) ) {
			return false;
		}
		m_build->insert( Build_find( *m_build, row ), m_copied );
		changed();
		return true;
	}
private:
	void changed(){
		g_build_changed = true;
		Build_refreshMenu( g_bsp_menu );
	}
};

/// \brief Tables of the variables that commands can use.
class VariablesView
{
	struct Variable
	{
		std::string name, value;
	};
	std::vector<Variable> m_constants, m_tools; // evaluated
	int m_selectedConstant{ -1 }, m_selectedTool{ -1 };
	int m_copied{ -1 };
	shell::CallbackTimer m_copiedTimer{ [this]{ m_copied = -1; shell::globalShell().ui().requestRedraw(); }, 666 };
	int m_edited{ -1 }, m_editedColumn{};
	bool m_focusEditor{};
	std::string m_text;
public:
	void update(){
		m_constants.clear();
		m_tools.clear();
		build_init_variables();
		for ( const auto& [ name, value ] : g_build_variables )
			m_constants.push_back( { StringStream( '[', name, ']' ).c_str(), value.c_str() } );
		build_init_tools();
		for ( const auto& [ name, tool ] : g_build_tools )
			m_tools.push_back( { name.c_str(), g_build_variables[name].c_str() } );
		build_clear_variables();
	}
	int height( ui::Ui& ui ) const {
		return ui.rowHeight() * 2 + ui.px( 20 ) * int( m_constants.size() + m_tools.size() + 1 ) + ui.px( 6 );
	}
	void build( ui::Ui& ui, ui::Rect rect ){
		const int available = rect.h - ui.rowHeight() * 2;
		const int constantsHeight = std::min( ui.px( 20 ) * int( m_constants.size() ), available / 2 );
		int nameWidth = ui.px( 80 );
		for ( const auto* list : { &m_constants, &m_tools } )
			for ( const Variable& variable : *list )
				nameWidth = std::max( nameWidth, ui.font().width( variable.name ) + ui.px( 30 ) );
		ui.drawText( ui::cutTop( rect, ui.rowHeight() ), "Constants:", ui.theme().text );
		buildConstants( ui, ui::cutTop( rect, constantsHeight ), nameWidth );
		ui.drawText( ui::cutTop( rect, ui.rowHeight() ), "Editables:", ui.theme().text );
		buildTools( ui, rect, nameWidth );
	}
private:
	static int width( ui::Ui& ui, const std::vector<Variable>& variables, int nameWidth ){
		int width = 0;
		for ( const Variable& variable : variables )
			width = std::max( width, ui.font().width( variable.value ) );
		return nameWidth + width + ui.px( 10 );
	}
	void buildConstants( ui::Ui& ui, const ui::Rect& rect, int nameWidth ){
		const ui::ListEvent event = ui::list( ui, "!constants", rect, int( m_constants.size() ), m_selectedConstant, [&]( const ui::ListRow& row ){
			ui::Rect place = row.rect;
			ui::Rect name = ui::cutLeft( place, nameWidth );
			ui.drawIcon( ui::cutLeft( name, ui.px( 22 ) ), "copy.png", ui.px( 16 ) );
			ui.drawText( name, m_constants[row.index].name, ui.theme().text );
			ui.drawText( place, row.index == m_copied ? "Copied to clipboard." : m_constants[row.index].value, row.index == m_copied ? ui.theme().accent : ui.theme().text );
		}, 0, width( ui, m_constants, nameWidth ) );
		if ( event.clicked >= 0 && event.button == ui::MouseLeft && event.x < nameWidth ) {
			ui.clipboard.set( m_constants[event.clicked].name );
			m_copied = event.clicked;
			m_copiedTimer.start();
		}
	}
	void buildTools( ui::Ui& ui, const ui::Rect& rect, int nameWidth ){
		const int count = int( m_tools.size() );
		bool finished = false;
		const ui::ListEvent event = ui::list( ui, "!editables", rect, count + 1, m_selectedTool, [&]( const ui::ListRow& row ){
			ui::Rect value = row.rect;
			ui::Rect name = ui::cutLeft( value, nameWidth );
			const auto cell = [&]( const ui::Rect& cell, int column, const std::string& text ){
				if ( row.index != m_edited || column != m_editedColumn ) {
					ui.drawText( { cell.x + ui.px( 5 ), cell.y, cell.w - ui.px( 5 ), cell.h }, text, ui.theme().text );
					return;
				}
				if ( std::exchange( m_focusEditor, false ) ) {
					ui.field.focusNext = true;
				}
				finished |= ( ui::textFieldRaw( ui, ui.id( "!edit" ), cell, m_text, {} ) & ui::Finished ) != 0;
			};
			cell( name, 0, row.index < count ? m_tools[row.index].name : LAST_ITER_STRING );
			value.w = std::min( value.w, std::max( ui.px( 80 ), rect.x + rect.w - value.x ) ); // the visible part, for the field
			if ( row.index != m_edited ) {
				value.w = row.rect.x + row.rect.w - value.x;
			}
			cell( value, 1, row.index < count ? m_tools[row.index].value : std::string() );
		}, 0, width( ui, m_tools, nameWidth ) );
		if ( finished ) {
			const int row = std::exchange( m_edited, -1 );
			if ( m_editedColumn == 0 ) {
				nameEdited( row );
			}
			else{
				valueEdited( row );
			}
			ui.requestRedraw();
		}
		else if ( m_edited < 0 ) {
			const bool key = event.focused && m_selectedTool >= 0 && ui.keyPressed( { ui::KeyF1 + 1 } );
			if ( key || ( event.clicked >= 0 && event.clicks == 2 ) ) {
				const int column = event.button != 0 && event.x >= nameWidth;
				if ( m_selectedTool < count || column == 0 ) { // the last row has no value
					m_edited = m_selectedTool;
					m_editedColumn = column;
					m_focusEditor = true;
					m_text = m_selectedTool == count ? LAST_ITER_STRING : column == 0 ? m_tools[m_selectedTool].name : source( m_tools[m_selectedTool].name.c_str() );
					ui.requestRedraw();
				}
			}
		}
	}
	/// \brief The value as XML.
	static std::string source( const char* name ){
		StringOutputStream stream( 256 );
		{
			XMLStreamWriter writer( stream ); // destructor dumps to stream
			g_build_tools[name].exportXML( writer );
		}
		return strchr( stream, '>' ) + 1; // skip xml header
	}
	void nameEdited( int row ){
		if ( m_text == LAST_ITER_STRING || g_build_tools.contains( m_text.c_str() ) ) { // nothing new
			return;
		}
		if ( row == int( m_tools.size() ) ) {   // new tool
			g_build_tools[ m_text.c_str() ]; // insert
		}
		else{ // new name
			auto tool = g_build_tools.extract( m_tools[row].name.c_str() );
			tool.key() = m_text.c_str();
			g_build_tools.insert( std::move( tool ) );
		}
		g_tools_changed = true;
		update();
		m_selectedTool = int( std::ranges::find( m_tools, m_text, &Variable::name ) - m_tools.begin() );
	}
	void valueEdited( int row ){
		const char* name = m_tools[row].name.c_str();
		if ( m_text == source( name ) ) {
			return;
		}
		const std::string text = "<var name=\"DUMMY\">" + m_text + "</var>";
		BufferInputStream projectLine( text.c_str(), text.size() );
		XMLStreamParser parser( projectLine );
		Project project;
		Tools tools;
		struct Constructor final : ProjectXMLConstructor
		{
			using ProjectXMLConstructor::ProjectXMLConstructor;
			bool complete{};
			void popElement( const char* name ) override {
				ProjectXMLConstructor::popElement( name );
				complete = true;
			}
		} constructor( project, tools );
		XMLParser importer( constructor );

		parser.exportXML( importer );

		if ( !constructor.complete ) {
			globalErrorStream() << "build variable " << Quoted( name ) << " was not changed: the text is not valid XML\n";
			return;
		}
		g_build_tools[name] = std::move( tools.begin()->second );
		g_tools_changed = true;
		update();
	}
};

/// \return as if the button of a message box was pressed; eIDCANCEL if closed
EMessageBoxReturn BuildMenuDialog_construct( ProjectList& projectList ){
	EMessageBoxReturn ret = eIDCANCEL;
	bool open = true;
	CommandList commandList;
	VariablesView variables;
	variables.update();
	bool showVariables = false;

	shell::globalShell().ui().runModal( [&, last = -1]( ) mutable {
		ui::Ui& ui = shell::globalShell().ui();
		const auto close = [&]( EMessageBoxReturn result ){
			ret = result;
			open = false;
		};
		ui::beginDialog( ui, "Build Menu", 700, showVariables ? 760 : 500, true );
		ui::Rect area = ui::inset( mu_get_current_container( &ui.mu() )->body, ui.px( 8 ) );
		ui::Rect buttons = ui::cutRight( area, ui.px( 80 ) );
		ui::cutRight( area, ui.px( 10 ) );

		commandList.m_build = projectList.build();
		// from the bottom to the top
		const int spacing = ui.px( 6 );
		const int commandsHeight = ui.px( 20 ) * std::clamp( commandList.m_build != nullptr ? commandList.count() + 1 : 0, 4, 10 ) + ui.px( 12 );
		ui::Rect variablesRect{};
		if ( showVariables ) {
			variablesRect = ui::cutBottom( area, std::clamp( variables.height( ui ), 0, std::max( 0, area.h - commandsHeight - ui.rowHeight() * 3 - spacing * 2 - ui.px( 100 ) ) ) );
		}
		const ui::Rect check = ui::cutBottom( area, ui.rowHeight() );
		ui::cutBottom( area, spacing );
		const ui::Rect commands = ui::cutBottom( area, commandsHeight );
		const ui::Rect commandsTitle = ui::cutBottom( area, ui.rowHeight() );
		ui::cutBottom( area, spacing );

		ui.drawText( ui::cutTop( area, ui.rowHeight() ), "Build menu", ui.theme().text );
		projectList.EditableList::build( ui, "!builds", area );
		commandList.m_build = projectList.build(); // the list may have changed
		if ( last != projectList.selected ) {
			last = projectList.selected;
			commandList.selected = -1;
		}
		ui.drawText( commandsTitle, "Commandline", ui.theme().text );
		if ( commandList.m_build != nullptr ) {
			commandList.build( ui, "!commands", commands );
		}
		else{
			ui.drawRect( commands, ui.theme().field );
			ui.drawBox( commands, ui.theme().border );
		}
		mu_layout_set_next( &ui.mu(), check, 0 );
		if ( ui::checkbox( ui, "Build Variables", showVariables ) ) {
			ui.requestRedraw();
		}
		if ( variablesRect.h > 0 ) {
			variables.build( ui, variablesRect );
		}

		const auto button = [&]( const char* text, const ui::Rect& rect ){
			mu_layout_set_next( &ui.mu(), rect, 0 );
			return ui::button( ui, text );
		};
		if ( button( "OK", ui::cutTop( buttons, ui.px( 26 ) ) ) ) {
			close( eIDOK );
		}
		ui::cutTop( buttons, spacing );
		if ( button( "Cancel", ui::cutTop( buttons, ui.px( 26 ) ) ) ) {
			close( eIDCANCEL );
		}
		if ( button( "Reset", ui::cutBottom( buttons, ui.px( 26 ) ) ) ) {
			close( eIDNO );
		}
		if ( mu_mouse_over( &ui.mu(), ui.mu().last_rect ) ) {
			ui.tooltip( "Reset to editor start state" );
		}
		// what the lists didn't use
		if ( ui.keyPressed( { ui::KeyReturn } ) || ui.keyPressed( { ui::KeyEnter } ) ) {
			close( eIDOK );
		}
		if ( ui.keyPressed( { ui::KeyEscape } ) ) {
			close( eIDCANCEL );
		}
		ui::endDialog( ui );
		return open;
	} );
	return ret;
}

void LoadBuildMenu();

void DoBuildMenu(){
	ProjectList projectList( g_build_project );
	Project bakProj = g_build_project;
	const size_t bakLastIdx = Project_find( g_build_project, g_lastExecutedBuild );
	Tools bakTools( g_build_tools );

	const EMessageBoxReturn ret = BuildMenuDialog_construct( projectList );

	if ( ret == eIDCANCEL || ret == 0 ) {
		if ( projectList.m_changed || g_build_changed || g_tools_changed ){
			g_build_project.swap( bakProj );
			g_lastExecutedBuild = std::next( g_build_project.cbegin(), bakLastIdx );
			g_build_tools.swap( bakTools );
			Build_refreshMenu( g_bsp_menu );
		}
	}
	else if( ret == eIDNO ){//RESET
		build_commands_clear();
		LoadBuildMenu();

		Build_refreshMenu( g_bsp_menu );
	}
	else if ( projectList.m_changed || g_tools_changed ) {
		g_build_changed = true;
	}
}


#include "preferences.h"

class BuildMenuItem
{
	/* using build index to pass build reference: it is okay for now, as we rebuild g_BuildMenuItems entirely on any modification
	   using build name before was faulty design, as builds may have equal names */
	const size_t m_buildIdx;
public:
	Action* m_item{};
	BuildMenuItem( size_t buildIdx ) : m_buildIdx( buildIdx ){
	}
	void run() const {
		RunBSP( m_buildIdx );
	}
	typedef ConstMemberCaller<BuildMenuItem, void(), &BuildMenuItem::run> RunCaller;
};

typedef std::list<BuildMenuItem> BuildMenuItems;
BuildMenuItems g_BuildMenuItems;


Menu* g_bsp_menu;

void Build_constructMenu( Menu* menu ){
	size_t buildIdx{};
	for ( const auto& [ name, commands ] : g_build_project )
	{
		g_BuildMenuItems.push_back( BuildMenuItem( buildIdx++ ) );
		if ( is_separator( name, commands ) ) {
			g_BuildMenuItems.back().m_item = menu->addSeparator();
		}
		else
		{
			g_BuildMenuItems.back().m_item = create_menu_item_with_mnemonic( menu, name.c_str(), BuildMenuItem::RunCaller( g_BuildMenuItems.back() ) );
			{
				std::string str;
				for( const BuildCommand& cmd : commands ){
					if( !str.empty() )
						str += '\n';
					str += cmd.c_str();
				}
				g_BuildMenuItems.back().m_item->tooltip = str;
			}
		}
	}
}


void Build_refreshMenu( Menu* menu ){
	std::erase_if( menu->actions, []( const std::unique_ptr<Action>& action ){
		return std::ranges::find( g_BuildMenuItems, action.get(), &BuildMenuItem::m_item ) != g_BuildMenuItems.end();
	} );

	g_BuildMenuItems.clear();

	Build_constructMenu( menu );
}


namespace
{
#include "os/path.h"

CopiedString g_buildMenu;

const char* g_buildMenuFullPah(){
	if( path_is_absolute( g_buildMenu.c_str() ) )
		return g_buildMenu.c_str();

	static StringOutputStream buffer( 256 );
	return buffer( SettingsPath_get(), g_pGameDescription->mGameFile, '/', g_buildMenu );
}
}

void LoadBuildMenu(){
	if ( g_buildMenu.empty() || !build_commands_parse( g_buildMenuFullPah() ) ) {
		if( !string_equal_nocase( g_buildMenu.c_str(), "build_menu.xml" ) ){
			g_buildMenu = "build_menu.xml";
			if( build_commands_parse( g_buildMenuFullPah() ) )
				return;
		}
		{
			const auto buffer = StringStream( GameToolsPath_get(), "default_build_menu.xml" );

			const bool success = build_commands_parse( buffer );
			ASSERT_MESSAGE( success, "failed to parse default build commands: " << buffer );
		}
	}
}

void SaveBuildMenu(){
	if ( g_build_changed ) {
		g_build_changed = false;
		build_commands_write( g_buildMenuFullPah() );
	}
}

#include "preferencesystem.h"
#include "stringio.h"

void BuildMenu_Construct(){
	GlobalPreferenceSystem().registerPreference( "BuildMenu", CopiedStringImportStringCaller( g_buildMenu ), CopiedStringExportStringCaller( g_buildMenu ) );
	LoadBuildMenu();
}
void BuildMenu_Destroy(){
	SaveBuildMenu();
}


void Build_runRecentExecutedBuild(){
	if( !g_build_project.empty() )
		RunBSP( Project_find( g_build_project, g_lastExecutedBuild ) );
}
