

#include "callbacks.h"

#include <algorithm>
#include <set>

#include "qerplugin.h"
#include "debugging/debugging.h"
#include "os/path.h"
#include "os/file.h"
#include "stream/stringstream.h"
#include "export.h"




namespace callbacks {

static std::string s_export_path;

void OnExportClicked( bool choose_path ){
	if( choose_path ){
		StringOutputStream buffer( 256 );

		if( !s_export_path.empty() ){
			buffer << s_export_path.c_str();
		}
		if( buffer.empty() ){
			buffer << GlobalRadiant().getEnginePath() << GlobalRadiant().getGameName() << "/models/";

			if ( !file_readable( buffer ) ) {
				// just go to fsmain
				buffer( GlobalRadiant().getEnginePath(), GlobalRadiant().getGameName() );
			}
		}

		const char* cpath = GlobalRadiant().m_pfnFileDialog( false, "Save as Obj", buffer, "*.obj", false, false, true );
		if ( !cpath ) {
			return;
		}
		s_export_path = cpath;
		if( !string_equal_suffix_nocase( s_export_path.c_str(), ".obj" ) )
			s_export_path += ".obj";
		// enable button to reexport with the selected name
		g_dialog.exportTooltip = "ReExport to " + s_export_path;
	}
	else if( s_export_path.empty() ){
		return;
	}

	// get ignore list from ui
	StringSetWithLambda ignore
	( []( const std::string& lhs, const std::string& rhs )->bool{
		return string_less_nocase( lhs.c_str(), rhs.c_str() );
	} );

	ignore.insert( g_dialog.materialist.begin(), g_dialog.materialist.end() );
#ifdef _DEBUG
	for ( const std::string& str : ignore )
		globalOutputStream() << str.c_str() << '\n';
#endif
	// export
	ExportSelection( ignore, collapsemode( g_dialog.mode ), g_dialog.exportmaterials, s_export_path, g_dialog.limitmatnames, g_dialog.objects, g_dialog.weld );
}

void OnAddMaterial(){
	const char* name = path_get_filename_start( g_dialog.materialname.c_str() );
	if ( strlen( name ) > 0 ) {
		g_dialog.materialist.push_back( name );
	}
}

void OnRemoveMaterial(){
	const int selected = g_dialog.selected;
	if ( selected >= 0 && selected < int( g_dialog.materialist.size() ) ) {
		g_dialog.materialist.erase( g_dialog.materialist.begin() + selected );
		g_dialog.selected = std::min( selected, int( g_dialog.materialist.size() ) - 1 );
	}
	g_dialog.editing = false;
}


} // callbacks
