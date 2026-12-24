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

   Issue Browser originally ported from VibeRadiant.
*/

#include "issuebrowser.h"

#include "ientity.h"
#include "iscenegraph.h"
#include "iselection.h"
#include "iundo.h"
#include "browserwidgets.h"
#include "map.h"
#include "panel.h"
#include "scenelib.h"
#include "select.h"
#include "shell/shell.h"
#include "string/string.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
enum class IssueKind
{
	MissingClassname,
	MissingTargetReference,
};

struct IssueEntry
{
	IssueKind kind;
	std::string value;
	int count = 0;
};

struct EntityRecord
{
	Entity* entity = nullptr;
	std::string classname;
	std::string target;
	std::string targetname;
};

inline std::string trim_copy( const std::string& value ){
	std::size_t begin = 0;
	while( begin < value.size() && std::isspace( static_cast<unsigned char>( value[begin] ) ) ){
		++begin;
	}
	std::size_t end = value.size();
	while( end > begin && std::isspace( static_cast<unsigned char>( value[end - 1] ) ) ){
		--end;
	}
	return value.substr( begin, end - begin );
}

inline std::string key_copy( const char* value ){
	return value == nullptr ? std::string() : trim_copy( std::string( value ) );
}

inline bool key_empty( const char* value ){
	return key_copy( value ).empty();
}

std::vector<EntityRecord> collect_entities(){
	std::vector<EntityRecord> entities;

	class EntityCollectWalker final : public scene::Graph::Walker
	{
		std::vector<EntityRecord>& m_entities;
		mutable std::set<scene::Node*> m_seen;
	public:
		explicit EntityCollectWalker( std::vector<EntityRecord>& entities ) : m_entities( entities ){
		}
		bool pre( const scene::Path& path, scene::Instance& instance ) const override {
			scene::Node& node = path.top().get();
			if( !m_seen.insert( &node ).second ){
				return false;
			}
			if( Entity* entity = Node_getEntity( node ) ){
				EntityRecord record;
				record.entity = entity;
				record.classname = key_copy( entity->getKeyValue( "classname" ) );
				record.target = key_copy( entity->getKeyValue( "target" ) );
				record.targetname = key_copy( entity->getKeyValue( "targetname" ) );
				m_entities.push_back( std::move( record ) );
			}
			return true;
		}
	};

	GlobalSceneGraph().traverse( EntityCollectWalker( entities ) );
	return entities;
}

const char* issue_kind_text( IssueKind kind ){
	switch ( kind )
	{
	case IssueKind::MissingClassname:
		return "Missing classname";
	case IssueKind::MissingTargetReference:
		return "Broken target reference";
	}
	return "Issue";
}

const char* issue_severity_text( IssueKind kind ){
	switch ( kind )
	{
	case IssueKind::MissingClassname:
		return "Error";
	case IssueKind::MissingTargetReference:
		return "Warning";
	}
	return "Info";
}

std::vector<IssueEntry> build_issues(){
	const std::vector<EntityRecord> entities = collect_entities();
	std::vector<IssueEntry> issues;

	std::unordered_set<std::string> allTargetnames;
	int missingClassnameCount = 0;

	for( const EntityRecord& entity : entities ){
		if( entity.classname.empty() ){
			++missingClassnameCount;
		}
		if( !entity.targetname.empty() ){
			allTargetnames.insert( entity.targetname );
		}
	}

	if( missingClassnameCount > 0 ){
		issues.push_back( { IssueKind::MissingClassname, "", missingClassnameCount } );
	}

	std::unordered_map<std::string, int> missingTargetCounts;
	for( const EntityRecord& entity : entities ){
		if( !entity.target.empty() && !allTargetnames.count( entity.target ) ){
			++missingTargetCounts[entity.target];
		}
	}
	for( const auto& [missingTarget, count] : missingTargetCounts ){
		issues.push_back( { IssueKind::MissingTargetReference, missingTarget, count } );
	}

	std::sort( issues.begin(), issues.end(), []( const IssueEntry& a, const IssueEntry& b ){
		if( a.kind != b.kind ){
			return static_cast<int>( a.kind ) < static_cast<int>( b.kind );
		}
		if( a.count != b.count ){
			return a.count > b.count;
		}
		return string_less_nocase( a.value.c_str(), b.value.c_str() );
	} );

	return issues;
}

class IssueBrowserPanel final : public Panel
{
	std::string m_summary = "Scan to discover map issues.";
	std::vector<IssueEntry> m_issues;
	int m_current = -1;
	ui::Column m_columns[4]{ { "Severity" }, { "Issue" }, { "Value" }, { "Count" } };
	int m_fontWidth{}; // columns were measured with this one
	int m_lastFrame = -2;

	int fix_missing_classname() const{
		const std::vector<EntityRecord> entities = collect_entities();
		std::vector<Entity*> toFix;
		toFix.reserve( entities.size() );
		for( const EntityRecord& entity : entities ){
			if( entity.classname.empty() ){
				toFix.push_back( entity.entity );
			}
		}
		if( toFix.empty() ){
			return 0;
		}

		UndoableCommand undo( "Issue Browser: assign classname" );
		for( Entity* entity : toFix ){
			entity->setKeyValue( "classname", "info_null" );
		}
		SceneChangeNotify();
		return static_cast<int>( toFix.size() );
	}

	int fix_missing_target_reference( const std::string& targetValue ) const{
		if( targetValue.empty() ){
			return 0;
		}

		const std::vector<EntityRecord> entities = collect_entities();
		std::unordered_set<std::string> allTargetnames;
		for( const EntityRecord& entity : entities ){
			if( !entity.targetname.empty() ){
				allTargetnames.insert( entity.targetname );
			}
		}
		if( allTargetnames.count( targetValue ) ){
			return 0;
		}

		std::vector<Entity*> toFix;
		for( const EntityRecord& entity : entities ){
			if( entity.target == targetValue ){
				toFix.push_back( entity.entity );
			}
		}
		if( toFix.empty() ){
			return 0;
		}

		UndoableCommand undo( "Issue Browser: clear broken target" );
		for( Entity* entity : toFix ){
			entity->setKeyValue( "target", "" );
		}
		SceneChangeNotify();
		return static_cast<int>( toFix.size() );
	}

	void select_missing_classname_entities() const{
		UndoableCommand undo( "Issue Browser: select affected" );
		GlobalSelectionSystem().setSelectedAll( false );

		class SelectMissingClassnameWalker final : public scene::Graph::Walker
		{
			mutable std::set<scene::Node*> m_seen;
		public:
			bool pre( const scene::Path& path, scene::Instance& instance ) const override {
				scene::Node& node = path.top().get();
				if( !m_seen.insert( &node ).second ){
					return false;
				}
				Entity* entity = Node_getEntity( node );
				if( entity != nullptr && key_empty( entity->getKeyValue( "classname" ) ) ){
					if( Selectable* selectable = Instance_getSelectable( instance ) ){
						selectable->setSelected( true );
					}
				}
				return true;
			}
		};

		GlobalSceneGraph().traverse( SelectMissingClassnameWalker() );
	}

	int apply_issue( const IssueEntry& issue ) const{
		switch ( issue.kind )
		{
		case IssueKind::MissingClassname:
			return fix_missing_classname();
		case IssueKind::MissingTargetReference:
			return fix_missing_target_reference( issue.value );
		}
		return 0;
	}

	void select_issue( const IssueEntry& issue ) const{
		switch ( issue.kind )
		{
		case IssueKind::MissingClassname:
			select_missing_classname_entities();
			break;
		case IssueKind::MissingTargetReference:
			Select_EntitiesByKeyValue( "target", issue.value.c_str() );
			break;
		}
	}

	const IssueEntry* current_issue() const{
		if( m_current >= 0 && static_cast<std::size_t>( m_current ) < m_issues.size() ){
			return &m_issues[static_cast<std::size_t>( m_current )];
		}
		return nullptr;
	}

	static std::string cell( const IssueEntry& issue, int column ){
		switch ( column )
		{
		case 0: return issue_severity_text( issue.kind );
		case 1: return issue_kind_text( issue.kind );
		case 2: return issue.value.empty() ? "-" : issue.value;
		default: return std::to_string( issue.count );
		}
	}

	/// \brief Makes the columns as wide as their content.
	void measure_columns( ui::Ui& ui ){
		const float scale = shell::globalShell().scale();
		for( int i = 0; i < 4; ++i ){
			int width = ui.font().width( m_columns[i].title );
			for( const IssueEntry& issue : m_issues ){
				width = std::max( width, ui.font().width( cell( issue, i ) ) );
			}
			m_columns[i].width = static_cast<int>( width / scale ) + 12;
		}
	}

	void update_summary(){
		int affectedCount = 0;
		for( const IssueEntry& issue : m_issues ){
			affectedCount += issue.count;
		}
		if( m_issues.empty() ){
			m_summary = "No map issues found.";
		}
		else{
			m_summary = std::to_string( m_issues.size() ) + " issue groups, " + std::to_string( affectedCount ) + " affected entities";
		}
	}

	void refresh(){
		m_issues = build_issues();
		m_current = m_issues.empty() ? -1 : 0;
		m_fontWidth = 0;
		update_summary();
		shell::globalShell().ui().requestRedraw();
	}

	void select_current() const{
		if( const IssueEntry* issue = current_issue(); issue != nullptr ){
			select_issue( *issue );
		}
	}
	void fix_current(){
		if( const IssueEntry* issue = current_issue(); issue != nullptr ){
			apply_issue( *issue );
			refresh();
		}
	}
	void fix_all(){
		const std::vector<IssueEntry> issuesToFix = m_issues;
		for( const IssueEntry& issue : issuesToFix ){
			apply_issue( issue );
		}
		refresh();
	}

public:
	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		const int frame = ui.mu().frame;
		if( frame - std::exchange( m_lastFrame, frame ) > 1 ){ // is shown again
			ui.post( [this]{ refresh(); } );
		}
		if( const int width = ui.font().width( "Severity" ); std::exchange( m_fontWidth, width ) != width ){
			measure_columns( ui );
		}

		const int spacing = ui.px( 6 );
		ui::Rect area = ui::inset( rect, spacing );
		ui::Rect top = ui::cutTop( area, ui.rowHeight() );
		ui::Rect bottom = ui::cutBottom( area, ui.rowHeight() );
		ui::cutTop( area, spacing );
		ui::cutBottom( area, spacing );
		const auto button = [&]( ui::Rect place, const char* text ){
			mu_layout_set_next( &ui.mu(), place, 0 );
			return ui::button( ui, text );
		};

		if( button( ui::cutRight( top, ui.px( 80 ) ), "Scan" ) ){
			ui.post( [this]{ refresh(); } );
		}
		ui::cutRight( top, spacing );
		ui.drawText( top, m_summary, ui.theme().text );

		ui::ListEvent event;
		{
			const FieldBackground background( ui );
			event = ui::table( ui, "!issues", area, m_columns, static_cast<int>( m_issues.size() ), m_current, [this]( int row, int column ){
				return cell( m_issues[row], column );
			} );
		}
		if( event.clicked != -1 && event.button == ui::MouseLeft && event.clicks == 2 ){
			ui.post( [this]{ select_current(); } );
		}

		const int width = ( bottom.w - spacing * 2 ) / 3;
		const ui::Rect select = ui::cutLeft( bottom, width );
		ui::cutLeft( bottom, spacing );
		const ui::Rect fix = ui::cutLeft( bottom, width );
		ui::cutLeft( bottom, spacing );
		if( button( select, "Select Affected" ) ){
			ui.post( [this]{ select_current(); } );
		}
		if( button( fix, "Fix Selected" ) ){
			ui.post( [this]{ fix_current(); } );
		}
		if( button( bottom, "Fix All" ) ){
			ui.post( [this]{ fix_all(); } );
		}
	}
};
}

Panel* IssueBrowser_constructWindow(){
	static IssueBrowserPanel panel;
	return &panel;
}

void IssueBrowser_destroyWindow(){
}
