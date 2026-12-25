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

//
// Texture Window
//
// Leonardo Zide (leo@lokigames.com)
//

#include "texwindow.h"

#include "debugging/debugging.h"

#include "ifilesystem.h"
#include "idraw.h"
#include "iarchive.h"
#include "moduleobserver.h"

#include <filesystem>
#include <set>
#include <vector>

#include "signal/signal.h"
#include "math/vector.h"
#include "texturelib.h"
#include "string/string.h"
#include "shaderlib.h"
#include "os/file.h"
#include "os/path.h"
#include "stream/stringstream.h"
#include "textures.h"

#include "browserwidgets.h"
#include "gtkutil/cursor.h"
#include "gtkutil/messagebox.h"
#include "gtkutil/mousepresses.h"
#include "gtkutil/toolbar.h"
#include "gtkutil/widget.h"
#include "panel.h"
#include "viewwidget.h"

#include "error.h"
#include "select.h"
#include "plugin.h"
#include "gtkdlgs.h"
#include "gtkmisc.h"
#include "mainframe.h"
#include "findtexturedialog.h"
#include "groupdialog.h"
#include "preferences.h"
#include "commands.h"

bool string_equal_start( const char* string, StringRange start ){
	return string_equal_n( string, start.data(), start.size() );
}

// sort case insensitively, as it is user friendly
// still preserve unequal names, as it is needed for linux case sensitive FS
struct TextureGroups_compare
{
	bool operator()( const CopiedString& a, const CopiedString& b ) const {
		const int cmp_nocase = string_compare_nocase( a.c_str(), b.c_str() );
		if( cmp_nocase != 0 )
			return cmp_nocase < 0;
		else
			return string_less( a.c_str(), b.c_str() );
	}
};

typedef std::set<CopiedString, TextureGroups_compare> TextureGroups;

void TextureGroups_addWad( TextureGroups& groups, const char* archive ){
	if ( path_extension_is( archive, "wad" ) ) {
#if 1
		groups.insert( archive );
#else
		CopiedString archiveBaseName( PathFilename( archive ) );
		groups.insert( archiveBaseName );
#endif
	}
}
typedef ReferenceCaller<TextureGroups, void(const char*), TextureGroups_addWad> TextureGroupsAddWadCaller;

void TextureGroups_addShader( TextureGroups& groups, const char* shaderName ){
	const char* texture = path_make_relative( shaderName, "textures/" );
	if ( texture != shaderName ) {
		const char* last = path_remove_directory( texture );
		if ( !string_empty( last ) ) {
			groups.insert( CopiedString( StringRange( texture, --last ) ) );
		}
	}
}
typedef ReferenceCaller<TextureGroups, void(const char*), TextureGroups_addShader> TextureGroupsAddShaderCaller;

void TextureGroups_addDirectory( TextureGroups& groups, const char* directory ){
	groups.insert( directory );
}
typedef ReferenceCaller<TextureGroups, void(const char*), TextureGroups_addDirectory> TextureGroupsAddDirectoryCaller;

namespace
{
bool g_TextureBrowser_shaderlistOnly = false;
bool g_TextureBrowser_fixedSize = true;
bool g_TextureBrowser_filterNotex = false;
bool g_TextureBrowser_enableAlpha = false;
bool g_TextureBrowser_filter_searchFromStart = false;
}


enum StartupShaders
{
	STARTUPSHADERS_NONE = 0,
	STARTUPSHADERS_COMMON,
};


class TexWndWidget;

/// \brief Row of the list of tags.
struct TagItem
{
	std::string name;
	bool checked{}, selected{};
};

class TextureBrowser
{
	int m_originy;
	int m_nTotalHeight;
public:
	int m_width, m_height;

	CopiedString m_shader;    // current shader

	std::unique_ptr<TexWndWidget> m_gl_widget;
	std::unique_ptr<ToolBar> m_toolbar;
	std::unique_ptr<Menu> m_viewMenu;
	std::unique_ptr<Menu> m_tagsMenu;
	DirectoryTree m_treeView;
	int m_treeWidth{ 100 }; // in units of the interface
	int m_tab{}; // 0: directories, 1: tags
	std::vector<TagItem> m_tagsList; // sorted
	std::string m_filter_string;

	std::vector<CopiedString> m_recent_folders;

	std::set<CopiedString> m_all_tags;
	std::vector<CopiedString> m_copied_tags;
	std::set<CopiedString> m_found_shaders;

	ToggleItem m_hideunused_item;
	ToggleItem m_showshaders_item;
	ToggleItem m_showtextures_item;
	ToggleItem m_showshaderlistonly_item;
	ToggleItem m_fixedsize_item;
	ToggleItem m_filternotex_item;
	ToggleItem m_enablealpha_item;
	ToggleItem m_tags_item;
	ToggleItem m_filter_searchFromStart_item;

	bool m_heightChanged;
	bool m_originInvalid;

	FreezePointer m_freezePointer;

	Vector3 m_color_textureback;
	// the increment step we use against the wheel mouse
	int m_mouseWheelScrollIncrement;
	std::size_t m_textureScale;

	bool m_showShaders;
	bool m_showTextures;
	bool m_showTextureScrollbar;
	StartupShaders m_startupShaders;
	// if true, the texture window will only display in-use shaders
	// if false, all the shaders in memory are displayed
	bool m_hideUnused;
	bool m_searchedTags;    // flag to show m_found_shaders
	bool m_tags;            // whether to show tags gui
	bool m_move_started;
	int m_move_amount;
	// The uniform size (in pixels) that textures are resized to when m_resizeTextures is true.
	int m_uniformTextureSize;
	int m_uniformTextureMinSize;

	bool m_hideNonShadersInCommon;

	static bool wads;

	TextureBrowser() :
		m_hideunused_item( BoolExportCaller( m_hideUnused ) ),
		m_showshaders_item( BoolExportCaller( m_showShaders ) ),
		m_showtextures_item( BoolExportCaller( m_showTextures ) ),
		m_showshaderlistonly_item( BoolExportCaller( g_TextureBrowser_shaderlistOnly ) ),
		m_fixedsize_item( BoolExportCaller( g_TextureBrowser_fixedSize ) ),
		m_filternotex_item( BoolExportCaller( g_TextureBrowser_filterNotex ) ),
		m_enablealpha_item( BoolExportCaller( g_TextureBrowser_enableAlpha ) ),
		m_tags_item( BoolExportCaller( m_tags ) ),
		m_filter_searchFromStart_item( BoolExportCaller( g_TextureBrowser_filter_searchFromStart ) ),
		m_heightChanged( true ),
		m_originInvalid( true ),
		m_color_textureback( 0.25f, 0.25f, 0.25f ),
		m_mouseWheelScrollIncrement( 64 ),
		m_textureScale( 50 ),
		m_showShaders( true ),
		m_showTextures( true ),
		m_showTextureScrollbar( true ),
		m_startupShaders( STARTUPSHADERS_NONE ),
		m_hideUnused( false ),
		m_searchedTags( false ),
		m_tags( false ),
		m_move_started( false ),
		m_uniformTextureSize( 160 ),
		m_uniformTextureMinSize( 48 ),
		m_hideNonShadersInCommon( true ){
	}
	void queueDraw() const;
	const void* viewWidget() const;
	void draw( gfx::DrawContext& context );
	void setOriginY( int originy ){
		m_originy = originy;
		clampOriginY();
		queueDraw();
	}
private:
	void clampOriginY(){
		const int minOrigin = std::min( m_height - totalHeight(), 0 );
		m_originy = std::clamp( m_originy, minOrigin, 0 );
	}
	void evaluateHeight();
public:
	int totalHeight(){
		evaluateHeight();
		return m_nTotalHeight;
	}
	int getOriginY(){
		if ( m_originInvalid ) {
			m_originInvalid = false;
			clampOriginY();
		}
		return m_originy;
	}
	void heightChanged(){
		m_heightChanged = true;
		queueDraw();
	}
	// Return the display width of a texture in the texture browser
	auto getTextureWH( const qtexture_t* tex ) const {
		// Don't use uniform size
		int W = std::max( std::size_t( 1 ), tex->width * m_textureScale / 100 );
		int H = std::max( std::size_t( 1 ), tex->height * m_textureScale / 100 );

		if ( g_TextureBrowser_fixedSize ){
			if	( W >= H ) {
				// Texture is square, or wider than it is tall
				if ( W > m_uniformTextureSize ){
					H = m_uniformTextureSize * H / W;
					W = m_uniformTextureSize;
				}
				else if ( W < m_uniformTextureMinSize ){
					H = m_uniformTextureMinSize * H / W;
					W = m_uniformTextureMinSize;
				}
			}
			else {
				// Texture taller than it is wide
				if ( H > m_uniformTextureSize ){
					W = m_uniformTextureSize * W / H;
					H = m_uniformTextureSize;
				}
				else if ( H < m_uniformTextureMinSize ){
					W = m_uniformTextureMinSize * W / H;
					H = m_uniformTextureMinSize;
				}
			}
		}
		return std::pair( W, H );
	}
};
bool TextureBrowser::wads = false;

static TextureBrowser g_TexBro;

void ( *TextureBrowser_textureSelected )( const char* shader );


inline const char* TextureBrowser_getCommonShadersName(){
	static const char* const value = string_empty( g_pGameDescription->getKeyValue( "common_shaders_name" ) )
	                                             ? "Common"
								                 : g_pGameDescription->getKeyValue( "common_shaders_name" );
	return value;
}

inline const char* TextureBrowser_getCommonShadersDir(){
	static const char* const value = string_empty( g_pGameDescription->getKeyValue( "common_shaders_dir" ) )
	                                             ? "common/"
								                 : g_pGameDescription->getKeyValue( "common_shaders_dir" );
	return value;
}

inline int TextureBrowser_fontHeight(){
	return GlobalDraw().fontHeight();
}

const char* TextureBrowser_GetSelectedShader(){
	return g_TexBro.m_shader.c_str();
}

void TextureBrowser_SetStatus( const char* name ){
	IShader* shader = QERApp_Shader_ForName( name );
	qtexture_t* q = shader->getTexture();
	const auto strTex = StringStream( ( string_equal_prefix_nocase( name, "textures/" )? name + 9 : name ),
	                                  " W: ", q->width,
	                                  " H: ", q->height );
	shader->DecRef();
	g_pParentWnd->SetStatusText( c_status_texture, strTex );
}

void TextureBrowser_Focus( TextureBrowser& textureBrowser, const char* name );
void TextureBrowser_tagsSetCheckboxesForShader( const char *shader );

void TextureBrowser_SetSelectedShader( TextureBrowser& textureBrowser, const char* shader ){
	textureBrowser.m_shader = shader;
	TextureBrowser_SetStatus( shader );
	TextureBrowser_Focus( textureBrowser, shader );
	textureBrowser.queueDraw(); // also if the marked one goes away

	if ( FindTextureDialog_isOpen() ) {
		FindTextureDialog_selectTexture( shader );
	}

	if( textureBrowser.m_tab == 1 )
		TextureBrowser_tagsSetCheckboxesForShader( shader );
}

void TextureBrowser_SetSelectedShader( const char* shader ){
	TextureBrowser_SetSelectedShader( g_TexBro, shader );
}


CopiedString g_TextureBrowser_currentDirectory;

/*
   ============================================================================

   TEXTURE LAYOUT

   TTimo: now based on a rundown through all the shaders
   NOTE: we expect the Active shaders count doesn't change during a Texture_StartPos .. Texture_NextPos cycle
   otherwise we may need to rely on a list instead of an array storage
   ============================================================================
 */

struct TextureLayout
{
// texture layout functions
// TTimo: now based on shaders
	int current_x = 8;
	int current_y = -4;
	int current_row = 0;

	// never go less than 96, or the names get all crunched up
	static int cellWidth( int textureWidth ){
		return std::max( textureWidth, 96 );
	}

	auto nextPos( const TextureBrowser& textureBrowser, qtexture_t* current_texture ){
		const auto [nWidth, nHeight] = textureBrowser.getTextureWH( current_texture );
		if ( current_x + nWidth > textureBrowser.m_width - 8 && current_row ) { // go to the next row unless the texture is the first on the row
			current_x = 8;
			current_y -= current_row + TextureBrowser_fontHeight() + 1;//+4
			current_row = 0;
		}

		const int x = current_x;
		const int y = current_y;

		// Is our texture larger than the row? If so, grow the
		// row height to match it

		if ( current_row < nHeight ) {
			current_row = nHeight;
		}

		current_x += cellWidth( nWidth ) + 8;

		return std::pair( x, y );
	}
};

bool Texture_filtered( const char* name, const TextureBrowser& textureBrowser ){
	const char* filter = textureBrowser.m_filter_string.c_str();
	if( string_empty( filter ) ){
		return false;
	}
	if( g_TextureBrowser_filter_searchFromStart ){
		if( string_equal_prefix_nocase( name, filter ) ){
			return false;
		}
	}
	else{
		if( string_in_string_nocase( name, filter ) != 0 ){
			return false;
		}
	}
	return true;
}

CopiedString g_notex;
CopiedString g_shadernotex;

// if texture_showinuse jump over non in-use textures
/*
bool show_shaders, bool show_textures, bool hideUnused, bool hideNonShadersInCommon
textureBrowser.m_showShaders, textureBrowser.m_showTextures, textureBrowser.m_hideUnused, textureBrowser.m_hideNonShadersInCommon
*/
bool Texture_IsShown( IShader* shader, const TextureBrowser& textureBrowser ){
	// filter notex / shadernotex images
	if ( g_TextureBrowser_filterNotex && ( string_equal( g_notex.c_str(), shader->getTexture()->name ) || string_equal( g_shadernotex.c_str(), shader->getTexture()->name ) ) ) {
		return false;
	}

	if ( !shader_equal_prefix( shader->getName(), "textures/" ) ) {
		return false;
	}

	// "textures/" is the editor's internal NULL-texture sentinel, not a
	// browsable texture. It can still become an active shader because every
	// Face/Patch starts with it before its real shader is parsed.
	const char* textureName = shader_get_textureName( shader->getName() );
	if ( string_empty( textureName ) ) {
		return false;
	}

	if ( !textureBrowser.m_showShaders && !shader->IsDefault() ) {
		return false;
	}

	if ( !textureBrowser.m_showTextures && shader->IsDefault() ) {
		return false;
	}

	if ( textureBrowser.m_hideUnused && !shader->IsInUse() ) {
		return false;
	}

	if( textureBrowser.m_hideNonShadersInCommon && shader->IsDefault() && !shader->IsInUse() //&& g_TextureBrowser_currentDirectory != ""
	 && shader_equal_prefix( textureName, TextureBrowser_getCommonShadersDir() ) ){
		return false;
	}

	if ( textureBrowser.m_searchedTags ) {
		return textureBrowser.m_found_shaders.contains( shader->getName() );
	}
	else {
		if ( !shader_equal_prefix( textureName, g_TextureBrowser_currentDirectory.c_str() ) ) {
			return false;
		}
	}

	if( Texture_filtered( path_get_filename_start( shader->getName() ), textureBrowser ) ){
		return false;
	}

	return true;
}

void TextureBrowser::evaluateHeight(){
	if ( m_heightChanged ) {
		m_heightChanged = false;

		m_nTotalHeight = 0;

		TextureLayout layout;
		for ( QERApp_ActiveShaders_IteratorBegin(); !QERApp_ActiveShaders_IteratorAtEnd(); QERApp_ActiveShaders_IteratorIncrement() )
		{
			IShader* shader = QERApp_ActiveShaders_IteratorCurrent();

			if ( Texture_IsShown( shader, *this ) ) {
				layout.nextPos( *this, shader->getTexture() );
				const auto [nWidth, nHeight] = getTextureWH( shader->getTexture() );
				m_nTotalHeight = std::max( m_nTotalHeight, abs( layout.current_y ) + TextureBrowser_fontHeight() + nHeight + 4 );
			}
		}
	}
}


Signal0 g_activeShadersChangedCallbacks;

void TextureBrowser_addActiveShadersChangedCallback( const SignalHandler& handler ){
	g_activeShadersChangedCallbacks.connectLast( handler );
}

class ShadersObserver : public ModuleObserver
{
	Signal0 m_realiseCallbacks;
public:
	void realise() override {
		m_realiseCallbacks();
	}
	void unrealise() override {
	}
	void insert( const SignalHandler& handler ){
		m_realiseCallbacks.connectLast( handler );
	}
};

namespace
{
ShadersObserver g_ShadersObserver;
}

void TextureBrowser_addShadersRealiseCallback( const SignalHandler& handler ){
	g_ShadersObserver.insert( handler );
}

void TextureBrowser_activeShadersChanged( TextureBrowser& textureBrowser ){
	textureBrowser.heightChanged();
	textureBrowser.m_originInvalid = true;

	g_activeShadersChangedCallbacks();
}

void TextureBrowser_importShowScrollbar( TextureBrowser& textureBrowser, bool value ){
	textureBrowser.m_showTextureScrollbar = value;
	textureBrowser.queueDraw();
}
typedef ReferenceCaller<TextureBrowser, void(bool), TextureBrowser_importShowScrollbar> TextureBrowserImportShowScrollbarCaller;


/*
   ==============
   TextureBrowser_ShowDirectory
   relies on texture_directory global for the directory to use
   1) Load the shaders for the given directory
   2) Scan the remaining texture, load them and assign them a default shader (the "noshader" shader)
   NOTE: when writing a texture plugin, or some texture extensions, this function may need to be overridden, and made
   available through the IShaders interface
   NOTE: for texture window layout:
   all shaders are stored with alphabetical order after load
   previously loaded and displayed stuff is hidden, only in-use and newly loaded is shown
   ( the GL textures are not flushed though)
   ==============
 */

inline bool texture_name_ignore( const char* name ){
	const auto temp = StringStream<64>( LowerCase( name ) );

	return
	    string_equal_suffix( temp, ".specular" ) ||
	    string_equal_suffix( temp, ".glow" ) ||
	    string_equal_suffix( temp, ".bump" ) ||
	    string_equal_suffix( temp, ".diffuse" ) ||
	    string_equal_suffix( temp, ".blend" ) ||
	    string_equal_suffix( temp, ".alpha" ) ||
	    string_equal_suffix( temp, "_norm" ) ||
	    string_equal_suffix( temp, "_bump" ) ||
	    string_equal_suffix( temp, "_glow" ) ||
	    string_equal_suffix( temp, "_gloss" ) ||
	    string_equal_suffix( temp, "_pants" ) ||
	    string_equal_suffix( temp, "_shirt" ) ||
	    string_equal_suffix( temp, "_reflect" ) ||
	    string_equal_suffix( temp, "_alpha" ) ||
	    0;
}

class LoadShaderVisitor : public Archive::Visitor
{
public:
	void visit( const char* name ) override {
		IShader* shader = QERApp_Shader_ForName( CopiedString( PathExtensionless( name ) ).c_str() );
		shader->DecRef();
	}
};

void TextureBrowser_SetHideUnused( TextureBrowser& textureBrowser, bool hideUnused );

Panel* g_page_textures;

void TextureBrowser_toggleShow(){
	GroupDialog_showPage( g_page_textures );
}

void TextureBrowser_show(){
	if ( g_page_textures != nullptr )
		GroupDialog_showPage( g_page_textures );
}

void TextureBrowser_updateTitle(){
	GroupDialog_updatePageTitle( g_page_textures );
}



void TextureBrowser_trackRecentFolders( const char *folder ){
	auto& fs = g_TexBro.m_recent_folders;
	for( auto i = fs.begin(); i != fs.end(); ++i ){
		if( string_equal( i->c_str(), folder ) ){
			auto f = std::move( *i ); // note correct move is important here to not deallocate m_recent_folders string, it may be passed as input
			fs.erase( i );
			fs.push_back( std::move( f ) );
			return;
		}
	}
	if( fs.size() >= 25 )
		fs.erase( fs.begin() );
	fs.push_back( folder );
}


class TextureCategoryLoadShader
{
	const char* m_directory;
	std::size_t& m_count;
public:
	using func = void(const char *);

	TextureCategoryLoadShader( const char* directory, std::size_t& count )
		: m_directory( directory ), m_count( count ){
		m_count = 0;
	}
	void operator()( const char* name ) const {
		if ( shader_equal_prefix( name, "textures/" )
		  && shader_equal_prefix( name + string_length( "textures/" ), m_directory ) ) {
			++m_count;
			// request the shader, this will load the texture if needed
			// this Shader_ForName call is a kind of hack
			IShader *pFoo = QERApp_Shader_ForName( name );
			pFoo->DecRef();
		}
	}
};

void TexturePath_loadTexture( const char* name ){
	if ( texture_name_ignore( name ) ) {
		return;
	}

	if ( !shader_valid( name ) ) {
		globalWarningStream() << "Skipping invalid texture name: [" << name << "]\n";
		return;
	}

	// if a texture is already in use to represent a shader, ignore it
	IShader* shader = QERApp_Shader_ForName( name );
	shader->DecRef();
}
void TextureDirectory_loadTexture( const char* directory, const char* texture ){
	TexturePath_loadTexture( StringStream<64>( directory, PathExtensionless( texture ) ) );
}
typedef ConstPointerCaller<char, void(const char*), TextureDirectory_loadTexture> TextureDirectoryLoadTextureCaller;

class LoadTexturesByTypeVisitor : public ImageModules::Visitor
{
	const char* m_dirstring;
public:
	LoadTexturesByTypeVisitor( const char* dirstring )
		: m_dirstring( dirstring ){
	}
	void visit( const char* minor, const _QERPlugImageTable& table ) const override {
		GlobalFileSystem().forEachFile( m_dirstring, minor, TextureDirectoryLoadTextureCaller( m_dirstring ) );
	}
};

void TextureBrowser_ShowDirectory( const char* directory ){
	g_TexBro.m_searchedTags = false;
	if ( TextureBrowser::wads ) {
		Archive* archive = GlobalFileSystem().getArchive( directory );
		//ASSERT_NOTNULL( archive );
		if( archive ){
			globalOutputStream() << "Loading " << Quoted( directory ) << " wad file.\n";
			LoadShaderVisitor visitor;
			archive->forEachFile( Archive::VisitorFunc( visitor, Archive::eFiles, 0 ), "textures/" );
		}
		else{
			globalErrorStream() << "Attempted to load " << Quoted( directory ) << " wad file.\n";
		}
	}
	else
	{
		g_TextureBrowser_currentDirectory = directory;

		std::size_t shaders_count;
		GlobalShaderSystem().foreachShaderName( makeCallback( TextureCategoryLoadShader( directory, shaders_count ) ) );
		globalOutputStream() << "Showing " << shaders_count << " shaders.\n";

		if ( g_pGameDescription->mGameType != "doom3" ) {
			// load remaining texture files
			Radiant_getImageModules().foreachModule( LoadTexturesByTypeVisitor( StringStream<64>( "textures/", directory ) ) );
		}
	}

	TextureBrowser_trackRecentFolders( directory );

	TextureBrowser_SetHideUnused( g_TexBro, false );
	g_TexBro.setOriginY( 0 );
	TextureBrowser_updateTitle();
}
/* loads directory, containing a shader + focuses on it */
void TextureBrowser_ShowDirectoryOfShader( TextureBrowser& texBro, const char* shader ){
	const StringRange range( strchr( shader, '/' ) + 1, strrchr( shader, '/' ) + 1 );
	if( !range.empty() ){
		const CopiedString dir = range;
		ScopeDisableScreenUpdates disableScreenUpdates( dir.c_str(), "Loading Textures" );
		TextureBrowser_ShowDirectory( dir.c_str() );
		TextureBrowser_Focus( texBro, shader );
		texBro.queueDraw();
	}
}


void TextureBrowser_SetHideUnused( TextureBrowser& textureBrowser, bool hideUnused ){
	textureBrowser.m_hideUnused = hideUnused;

	textureBrowser.m_hideunused_item.update();

	textureBrowser.heightChanged();
	textureBrowser.m_originInvalid = true;
}

void TextureBrowser_ShowStartupShaders(){
	if ( g_TexBro.m_startupShaders == STARTUPSHADERS_COMMON ) {
		TextureBrowser_ShowDirectory( TextureBrowser_getCommonShadersDir() );
	}
}


//++timo NOTE: this is a mix of Shader module stuff and texture explorer
// it might need to be split in parts or moved out .. dunno
// scroll origin so the specified texture is completely on screen
// if current texture is not displayed, nothing is changed
void TextureBrowser_Focus( TextureBrowser& textureBrowser, const char* name ){
	TextureLayout layout;
	// scroll origin so the texture is completely on screen

	for ( QERApp_ActiveShaders_IteratorBegin(); !QERApp_ActiveShaders_IteratorAtEnd(); QERApp_ActiveShaders_IteratorIncrement() )
	{
		IShader* shader = QERApp_ActiveShaders_IteratorCurrent();

		if ( !Texture_IsShown( shader, textureBrowser ) ) {
			continue;
		}

		const auto [ x, y ] = layout.nextPos( textureBrowser, shader->getTexture() );
		qtexture_t* q = shader->getTexture();
		if ( !q ) {
			break;
		}

		// we have found when texdef->name and the shader name match
		// NOTE: as everywhere else for our comparisons, we are not case sensitive
		if ( shader_equal( name, shader->getName() ) ) {
			//int textureHeight = (int)( q->height * ( (float)textureBrowser.m_textureScale / 100 ) ) + 2 * TextureBrowser_fontHeight();
			auto [textureWidth, textureHeight] = textureBrowser.getTextureWH( q );
			textureHeight += 2 * TextureBrowser_fontHeight();


			int originy = textureBrowser.getOriginY();
			if ( y > originy ) {
				originy = y + 4;
			}

			if ( y - textureHeight < originy - textureBrowser.m_height ) {
				originy = ( y - textureHeight ) + textureBrowser.m_height;
			}

			textureBrowser.setOriginY( originy );
			return;
		}
	}
}

IShader* Texture_At( TextureBrowser& textureBrowser, int mx, int my ){
	my = textureBrowser.getOriginY() - my - 1;

	TextureLayout layout;
	for ( QERApp_ActiveShaders_IteratorBegin(); !QERApp_ActiveShaders_IteratorAtEnd(); QERApp_ActiveShaders_IteratorIncrement() )
	{
		IShader* shader = QERApp_ActiveShaders_IteratorCurrent();

		if ( !Texture_IsShown( shader, textureBrowser ) ) {
			continue;
		}

		const auto [ x, y ] = layout.nextPos( textureBrowser, shader->getTexture() );
		qtexture_t  *q = shader->getTexture();
		if ( !q ) {
			break;
		}

		const auto [nWidth, nHeight] = textureBrowser.getTextureWH( q );
		if ( mx > x && mx - x < nWidth
		  && my < y && y - my < nHeight + TextureBrowser_fontHeight() ) {
			return shader;
		}
	}

	return 0;
}

/*
   ==============
   SelectTexture

   By mouse click
   ==============
 */
void SelectTexture( TextureBrowser& textureBrowser, int mx, int my, bool texturizeSelection ){
	IShader* shader = Texture_At( textureBrowser, mx, my );
	if ( shader != 0 ) {
		TextureBrowser_SetSelectedShader( textureBrowser, shader->getName() );
		TextureBrowser_textureSelected( shader->getName() );

		if ( !FindTextureDialog_isOpen() && !texturizeSelection ) {
			Select_SetShader_Undo( shader->getName() );
		}
	}
}

/*
   ============================================================================

   MOUSE ACTIONS

   ============================================================================
 */

void TextureBrowser_Tracking_MouseUp( TextureBrowser& textureBrowser ){
	if( textureBrowser.m_move_started ){
		textureBrowser.m_move_started = false;
		textureBrowser.m_freezePointer.unfreeze_pointer( false );
	}
}

void TextureBrowser_Tracking_MouseDown( TextureBrowser& textureBrowser ){
	TextureBrowser_Tracking_MouseUp( textureBrowser );
	textureBrowser.m_move_started = true;
	textureBrowser.m_move_amount = 0;
	textureBrowser.m_freezePointer.freeze_pointer( textureBrowser.viewWidget(),
		[&textureBrowser]( int x, int y, const MouseEvent& event ){
			if ( y != 0 ) {
				textureBrowser.m_move_amount += std::abs( y );
				const int scale = event.modifiers().testFlag( Modifiers::Shift )? 4 : 1;
				const int originy = textureBrowser.getOriginY() + y * scale;
				textureBrowser.setOriginY( originy );
			}
		},
		[&textureBrowser](){
			TextureBrowser_Tracking_MouseUp( textureBrowser );
		} );
}

void TextureBrowser_ViewShader( TextureBrowser& textureBrowser, Modifiers modifiers, int pointx, int pointy ){
	IShader* shader = Texture_At( textureBrowser, pointx, pointy );
	if ( shader != 0 ) {
		if ( shader->IsDefault() ) {
			globalWarningStream() << shader->getName() << " is not a shader, it's a texture.\n";
		}
		else{
			DoShaderView( shader->getShaderFileName(), shader->getName(), modifiers.testFlag( Modifiers::Control ) );
		}
	}
}

/*
   ============================================================================

   DRAWING

   ============================================================================
 */

/// \brief Cuts what would cover the name of the next texture. The end is kept, as names in a directory often begin alike.
static std::string text_shortened( const char* text, int width ){
	if ( GlobalDraw().textWidth( text ) <= width ) {
		return text;
	}
	std::string shortened;
	do {
		shortened = std::string( "..." ) + ++text;
	} while ( *text != '\0' && GlobalDraw().textWidth( shortened.c_str() ) > width );
	return shortened;
}

/*
   ============
   TTimo: relying on the shaders list to display the textures
   we must query all qtexture_t* to manage and display through the IShaders interface
   this allows a plugin to completely override the texture system
   ============
 */
void TextureBrowser::draw( gfx::DrawContext& context ){
	evaluateHeight();
	const int fontHeight = TextureBrowser_fontHeight();
	const int fontDescent = GlobalDraw().fontDescent();
	const int originy = getOriginY();

	const gfx::Colour background( m_color_textureback, 0 );
	context.clear( &background, false );

	context.ortho( 0, m_width, originy - m_height, originy, -100, 100 );
	context.modelview = g_matrix4_identity;
	context.state.blend = g_TextureBrowser_enableAlpha;

	TextureLayout layout;
	for ( QERApp_ActiveShaders_IteratorBegin(); !QERApp_ActiveShaders_IteratorAtEnd(); QERApp_ActiveShaders_IteratorIncrement() )
	{
		IShader* shader = QERApp_ActiveShaders_IteratorCurrent();

		if ( !Texture_IsShown( shader, *this ) ) {
			continue;
		}

		const auto [ x, y ] = layout.nextPos( *this, shader->getTexture() );
		qtexture_t *q = shader->getTexture();
		if ( !q ) {
			break;
		}

		const auto [nWidth, nHeight] = getTextureWH( q );

		// Is this texture visible?
		if ( ( y - nHeight - fontHeight < originy )
		  && ( y > originy - m_height ) ) {
			context.state.lineWidth = 1;
			context.state.texture = 0;
			const float xf = x;
			const float yf = y - fontHeight;
			float xfMax = xf + 1.5 + nWidth;
			float xfMin = xf - 1.5;
			float yfMax = yf + 1.5;
			float yfMin = yf - nHeight - 1.5;
			#define TEXBRO_RENDER_BORDER \
				context.begin( gfx::Primitive::LineLoop ); \
				context.vertex( xfMin, yfMax ); \
				context.vertex( xfMin, yfMin ); \
				context.vertex( xfMax, yfMin ); \
				context.vertex( xfMax, yfMax ); \
				context.end();

			//selected texture
			if ( shader_equal( m_shader.c_str(), shader->getName() ) ) {
				context.state.lineWidth = 2;
				context.colour = gfx::Colour( 1, 0, 0 );
				xfMax += .5;
				xfMin -= .5;
				yfMax += .5;
				yfMin -= .5;
				TEXBRO_RENDER_BORDER
			}
			// highlight in-use textures
			else if ( !m_hideUnused && shader->IsInUse() ) {
				context.colour = gfx::Colour( 0.5, 1, 0.5 );
				TEXBRO_RENDER_BORDER
			}
			// shader white border:
			else if ( !shader->IsDefault() ) {
				context.colour = gfx::Colour( 1, 1, 1 );
				TEXBRO_RENDER_BORDER
			}

			// shader stipple:
			if ( !shader->IsDefault() ) {
				context.state.lineStipple = 0xF000;
				context.colour = gfx::Colour( 0, 0, 0 );
				TEXBRO_RENDER_BORDER
				context.state.lineStipple = 0xFFFF;
			}

			// draw checkerboard for transparent textures
			if ( g_TextureBrowser_enableAlpha )
			{
				context.begin( gfx::Primitive::Quads );
				for ( int i = 0; i < nHeight; i += 8 )
					for ( int j = 0; j < nWidth; j += 8 )
					{
						const float color = ( ( i + j ) / 8 % 2 ? 0x66 : 0x99 ) / 255.f;
						context.setColour( gfx::Colour( color, color, color ) );
						const int left = j;
						const int right = std::min( j + 8, nWidth );
						const int top = i;
						const int bottom = std::min( i + 8, nHeight );
						context.vertex( x + right, y - nHeight - fontHeight + top );
						context.vertex( x + left,  y - nHeight - fontHeight + top );
						context.vertex( x + left,  y - nHeight - fontHeight + bottom );
						context.vertex( x + right, y - nHeight - fontHeight + bottom );
					}
				context.end();
			}

			// Draw the texture
			context.state.texture = q->texture_number;
			context.colour = gfx::Colour( 1, 1, 1 );
			context.begin( gfx::Primitive::Quads );
			context.setTexcoord( 0, 0 );
			context.vertex( x, y - fontHeight );
			context.setTexcoord( 1, 0 );
			context.vertex( x + nWidth, y - fontHeight );
			context.setTexcoord( 1, 1 );
			context.vertex( x + nWidth, y - fontHeight - nHeight );
			context.setTexcoord( 0, 1 );
			context.vertex( x, y - fontHeight - nHeight );
			context.end();

			// draw the texture name

			// don't draw the directory name
			context.drawText( Vector3( x, y - fontHeight - fontDescent + 3, 0 ), text_shortened( path_get_filename_start( shader->getName() ), TextureLayout::cellWidth( nWidth ) ).c_str() );
		}
	}
}


void TextureBrowser_setScale( TextureBrowser& textureBrowser, std::size_t scale ){
	textureBrowser.m_textureScale = scale;

	textureBrowser.m_heightChanged = true;
	textureBrowser.m_originInvalid = true;
	g_activeShadersChangedCallbacks();

	textureBrowser.queueDraw();
}

void TextureBrowser_setUniformSize( TextureBrowser& textureBrowser, std::size_t scale ){
	textureBrowser.m_uniformTextureSize = scale;

	textureBrowser.m_heightChanged = true;
	textureBrowser.m_originInvalid = true;
	g_activeShadersChangedCallbacks();

	textureBrowser.queueDraw();
}

void TextureBrowser_setUniformMinSize( TextureBrowser& textureBrowser, std::size_t scale ){
	textureBrowser.m_uniformTextureMinSize = scale;

	textureBrowser.m_heightChanged = true;
	textureBrowser.m_originInvalid = true;
	g_activeShadersChangedCallbacks();

	textureBrowser.queueDraw();
}

void TextureBrowser_ToggleHideUnused(){
	TextureBrowser_SetHideUnused( g_TexBro, !g_TexBro.m_hideUnused );
}

void TextureGroups_constructTreeModel( TextureGroups groups, std::vector<DirectoryTree::Node>& root ){
	TextureGroups::const_iterator i = groups.begin();
	while ( i != groups.end() )
	{
		const char* dirName = ( *i ).c_str();
		const char* firstUnderscore = strchr( dirName, '_' );
		StringRange dirRoot( dirName, ( firstUnderscore == 0 ) ? dirName : firstUnderscore + 1 );

		TextureGroups::const_iterator next = std::next( i );
		if ( firstUnderscore != 0
		  && next != groups.end()
		  && string_equal_start( ( *next ).c_str(), dirRoot ) ) {
			auto& subroot = root.emplace_back();
			subroot.text = std::string_view( dirName, firstUnderscore );

			// keep going...
			while ( i != groups.end() && string_equal_start( ( *i ).c_str(), dirRoot ) )
			{
				subroot.children.push_back( { ( *i ).c_str(), ( *i ).c_str() } );
				++i;
			}
		}
		else
		{
			root.push_back( { dirName, dirName } );
			++i;
		}
	}
}

void TextureGroups_constructTreeModel_childless( TextureGroups groups, std::vector<DirectoryTree::Node>& root ){
	TextureGroups::const_iterator i = groups.begin();
	while ( i != groups.end() )
	{
		const char* dirName = ( *i ).c_str();
		const char* pakName = strrchr( dirName, '/' );
		const char* pakNameEnd = strrchr( dirName, '.' );
		ASSERT_MESSAGE( pakName != 0 && pakNameEnd != 0 && pakNameEnd > pakName, "interesting wad path" );
		{
			root.push_back( { std::string( pakName + 1, pakNameEnd ), dirName } );
			++i;
		}
	}
}

void TextureGroups_constructTreeView( TextureGroups& groups ){
	if ( TextureBrowser::wads ) {
		GlobalFileSystem().forEachArchive( TextureGroupsAddWadCaller( groups ) );
	}
	else
	{
		// scan texture dirs and pak files only if not restricting to shaderlist
		if ( g_pGameDescription->mGameType != "doom3" && !g_TextureBrowser_shaderlistOnly ) {
			GlobalFileSystem().forEachDirectory( "textures/", TextureGroupsAddDirectoryCaller( groups ) );
		}

		GlobalShaderSystem().foreachShaderName( TextureGroupsAddShaderCaller( groups ) );
	}
}

void TextureBrowser_constructTreeStore(){
	TextureGroups groups;
	TextureGroups_constructTreeView( groups );

	std::vector<DirectoryTree::Node> model;

	// store display name in text and load path in path
	if( !TextureBrowser::wads )
		TextureGroups_constructTreeModel( groups, model );
	else
		TextureGroups_constructTreeModel_childless( groups, model );

	g_TexBro.m_treeView.set( std::move( model ) );
	shell::globalShell().ui().requestRedraw();
}

void TreeView_onRowActivated( std::string dirName ){
	g_TexBro.m_searchedTags = false;

	if ( !TextureBrowser::wads ) {
		dirName += '/';
	}

	ScopeDisableScreenUpdates disableScreenUpdates( dirName.c_str(), "Loading Textures" );
	TextureBrowser_ShowDirectory( dirName.c_str() );
	g_TexBro.queueDraw();
}

static std::unique_ptr<Menu> TextureBrowser_constructViewMenu(){
	auto view = std::make_unique<Menu>( "View" );
	view->tearOff = true;
	Menu* menu = view.get();

	create_check_menu_item_with_mnemonic( menu, "Hide Unused", "ShowInUse" );
	create_menu_item_with_mnemonic( menu, "Show All", "ShowAllTextures" );
	menu->addSeparator();


	// we always want to show shaders but don't want a "Show Shaders" menu for doom3 and .wad file games
	if ( g_pGameDescription->mGameType == "doom3" || TextureBrowser::wads ) {
		g_TexBro.m_showShaders = true;
	}
	else
	{
		create_check_menu_item_with_mnemonic( menu, "Show Shaders", "ToggleShowShaders" );
		create_check_menu_item_with_mnemonic( menu, "Show Textures", "ToggleShowTextures" );
		menu->addSeparator();
	}

	if ( g_pGameDescription->mGameType != "doom3" && !TextureBrowser::wads ) {
		create_check_menu_item_with_mnemonic( menu, "ShaderList Only", "ToggleShowShaderlistOnly" );
	}
	if ( !TextureBrowser::wads ) {
		create_check_menu_item_with_mnemonic( menu, "Hide Image Missing", "FilterNotex" );
		menu->addSeparator();
	}

	create_check_menu_item_with_mnemonic( menu, "Fixed Size", "FixedSize" );
	create_check_menu_item_with_mnemonic( menu, "Transparency", "EnableAlpha" );

	menu->addSeparator();
	create_check_menu_item_with_mnemonic( menu, "Tags GUI", "TagsToggleGui" );

	return view;
}


#include "xml/xmltextags.h"
XmlTagBuilder TagBuilder;
static bool g_tagsChanged; ///< since the tag file was loaded

/// \brief Tells whether somebody has written the tag file. ShaderPlug does that.
struct TagFileState
{
	std::filesystem::file_time_type time{};
	std::uintmax_t size{};
	bool operator==( const TagFileState& ) const = default;

	static TagFileState get(){
		const auto path = StringStream( LocalRcPath_get(), SHADERTAG_FILE );
		std::error_code error;
		TagFileState state;
		state.time = std::filesystem::last_write_time( path.c_str(), error );
		if ( error ) { // there is no file
			return {};
		}
		state.size = std::filesystem::file_size( path.c_str(), error );
		return state;
	}
};
static TagFileState g_tagFileLoaded;

static void TextureBrowser_saveTags(){
	if ( !g_tagsChanged ) {
		return;
	}
	if ( TagFileState::get() != g_tagFileLoaded ) {
		globalWarningStream() << "The tag file was changed by a plugin or another program. Changes of tags in this session are not saved.\n";
		return;
	}
	if ( !TagBuilder.SaveXmlDoc() ) {
		globalErrorStream() << "Failed to save the tag file.\n";
	}
}

static std::unique_ptr<Menu> TextureBrowser_constructTagsMenu(){
	auto tags = std::make_unique<Menu>( "Tags" );
	tags->tearOff = true;
	Menu* menu = tags.get();

	create_menu_item_with_mnemonic( menu, "Add tag", "TagAdd" );
	create_menu_item_with_mnemonic( menu, "Rename tag", "TagRename" );
	create_menu_item_with_mnemonic( menu, "Delete tag", "TagDelete" );
	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "Copy tags from selected", "TagCopy" );
	create_menu_item_with_mnemonic( menu, "Paste tags to selected", "TagPaste" );
	menu->addSeparator();
	create_menu_item_with_mnemonic( menu, "Search tag", "TagSearch" );
	create_menu_item_with_mnemonic( menu, "Search Untagged", "TagSearchUntagged" );

	return tags;
}

void TextureBrowser_tagsSetCheckboxesForShader( const char *shader ){
	std::vector<CopiedString> assigned_tags;
	TagBuilder.GetShaderTags( shader, assigned_tags );

	const auto contains = [&assigned_tags]( const char *tag )->bool {
		for( auto it = assigned_tags.cbegin(); it != assigned_tags.cend(); ++it )
			if( string_equal( tag, it->c_str() ) ){
				assigned_tags.erase( it ); // assuming / hoping that tag names are unique, thus can run faster
				return true;
			}
		return false;
	};

	for( TagItem& item : g_TexBro.m_tagsList )
		item.checked = contains( item.name.c_str() );
	shell::globalShell().ui().requestRedraw();
}

void TextureBrowser_tagAssignmentChanged( const char* tag, bool assigned ){
	g_tagsChanged = true;
	if( assigned ){
		if ( !TagBuilder.CheckShaderTag( g_TexBro.m_shader.c_str() ) ) {
			// create a custom shader/texture entry
			IShader* ishader = QERApp_Shader_ForName( g_TexBro.m_shader.c_str() );

			if ( ishader->IsDefault() ) {
				// it's a texture
				TagBuilder.AddShaderNode( g_TexBro.m_shader.c_str(), TextureType::CUSTOM, NodeShaderType::TEXTURE );
			}
			else {
				// it's a shader
				TagBuilder.AddShaderNode( g_TexBro.m_shader.c_str(), TextureType::CUSTOM, NodeShaderType::SHADER );
			}
			ishader->DecRef();
		}
		TagBuilder.AddShaderTag( g_TexBro.m_shader.c_str(), tag, NodeTagType::TAG );
	}
	else{
		TagBuilder.DeleteShaderTag( g_TexBro.m_shader.c_str(), tag );
	}
}

inline std::vector<std::string> TextureBrowser_selectedTags(){
	std::vector<std::string> selected;
	for( const TagItem& item : g_TexBro.m_tagsList )
		if( item.selected )
			selected.push_back( item.name );
	return selected;
}

void TextureBrowser_insertTag( const char* tag ){
	auto& tags = g_TexBro.m_tagsList;
	tags.insert( std::ranges::upper_bound( tags, tag, []( const std::string& a, const std::string& b ){ return a < b; }, &TagItem::name ), { tag } );
}

/* track user edit of tag name */
void TextureBrowser_tagNameChanged( const std::string& oldName, const std::string& newName ){
	if ( newName.empty() ){
		message_box( "New tag name is empty :0", ":o", EMessageBoxType::Error );
	}
	else if( oldName != newName ){ // is changed
		if( g_TexBro.m_all_tags.contains( newName.c_str() ) ){	// found in existing names
			message_box( "New tag name is already taken :0", newName.c_str(), EMessageBoxType::Error );
		}
		else{
			g_tagsChanged = true;
			TagBuilder.RenameShaderTag( oldName.c_str(), newName.c_str() );

			g_TexBro.m_all_tags.erase( oldName.c_str() );
			g_TexBro.m_all_tags.insert( newName.c_str() );

			for( TagItem& item : g_TexBro.m_tagsList )
				if( item.name == oldName )
					item.name = newName;
			std::ranges::sort( g_TexBro.m_tagsList, {}, &TagItem::name );
		}
	}
}

void TextureBrowser_searchTags();

/// \brief Tags with check boxes, which tell what the current shader has. Several can be selected, for searching and deleting.
class TagsList
{
	int m_current{ -1 }, m_anchor{ -1 };
	std::string m_editing, m_text; // tag being renamed, and its new name
	bool m_startEditing{};
	std::string m_clicked;
	shell::CallbackTimer m_editTimer{ [this]{ edit( m_clicked ); }, 400 }; // unless a second click follows
	TypeAhead m_typeAhead;

	static std::vector<TagItem>& tags(){
		return g_TexBro.m_tagsList;
	}
	void select( int first, int last ){
		if( first > last )
			std::swap( first, last );
		for( int i = 0; i < int( tags().size() ); ++i )
			tags()[i].selected = i >= first && i <= last;
	}
	void toggleChecked( ui::Ui& ui, TagItem& item ){
		item.checked = !item.checked;
		ui.post( [name = item.name, checked = item.checked]{ TextureBrowser_tagAssignmentChanged( name.c_str(), checked ); } );
	}
	void mouseClick( ui::Ui& ui, const ui::ListEvent& event ){
		TagItem& item = tags()[event.clicked];
		const uint8_t modifiers = ui.modifiers();
		const bool wasSelected = item.selected;
		m_editTimer.stop();
		if( event.button == ui::MouseRight ){
			if( !item.selected )
				select( event.clicked, event.clicked );
		}
		else if( modifiers & ui::ModShift ){
			select( std::clamp( m_anchor, 0, int( tags().size() ) - 1 ), event.clicked );
			return;
		}
		else if( modifiers & ui::ModCtrl ){
			item.selected = !item.selected;
		}
		else{
			select( event.clicked, event.clicked );
			if( event.x < ui.px( 20 ) ){
				if( event.button == ui::MouseLeft )
					toggleChecked( ui, item );
			}
			else if( event.clicks == 2 ){
				activate( ui );
			}
			else if( wasSelected && event.clicks == 1 && event.button == ui::MouseLeft ){
				m_clicked = item.name;
				m_editTimer.start();
			}
		}
		m_anchor = event.clicked;
	}
	void activate( ui::Ui& ui ){
		ui.post( TextureBrowser_searchTags );
		//deactivate, so SPACE and RETURN wont be broken for 2d
		mu_set_focus( &ui.mu(), 0 );
	}
	void keyboard( ui::Ui& ui ){
		ui.claimKeyboard( ui::Ui::Claim::Text ); // typing is not for shortcuts
		const int count = int( tags().size() );
		if( count == 0 )
			return;
		int target = m_current;
		for( const auto& [ key, step ] : { std::pair( ui::KeyUp, -1 ), std::pair( ui::KeyDown, 1 ) } )
			if( ui.keyPressed( { key, ui::ModShift } ) ){
				target = std::clamp( m_current + step, 0, count - 1 );
				select( std::clamp( m_anchor, 0, count - 1 ), target );
			}
		if( ui.keyPressed( { 'A', ui::ModCtrl } ) )
			select( 0, count - 1 );
		if( m_current >= 0 && ui.keyPressed( { ' ' } ) ){
			for( ui::Event& event : ui.events() )
				event.consumed |= event.type == ui::Event::Text && event.text == " ";
			toggleChecked( ui, tags()[m_current] );
		}
		if( m_current >= 0 && ui.keyPressed( { ui::KeyF1 + 1 } ) )
			edit( tags()[m_current].name );
		const int found = m_typeAhead.find( ui, count, target, []( int i ){ return std::string_view( tags()[i].name ); } );
		if( found != target ){
			target = m_anchor = found;
			select( target, target );
		}
		if( target != m_current ){
			m_current = target;
			ui::listScrollTo( ui, "!tags", target );
		}
	}
public:
	void edit( const std::string& name ){
		if( g_TexBro.m_tags && g_TexBro.m_tab == 1 ){
			m_editing = m_text = name;
			m_startEditing = true;
			shell::globalShell().ui().requestRedraw();
		}
	}
	void build( ui::Ui& ui, const ui::Rect& rect ){
		const int count = int( tags().size() );
		m_current = std::min( m_current, count - 1 );
		if( m_startEditing )
			for( int i = 0; i < count; ++i )
				if( tags()[i].name == m_editing )
					ui::listScrollTo( ui, "!tags", i );
		const FieldBackground background( ui );
		int width = 0;
		for( const TagItem& item : tags() )
			width = std::max( width, ui.font().width( item.name ) + ui.px( 24 ) );
		int edited = -1;
		const int before = m_current;
		const ui::ListEvent event = ui::list( ui, "!tags", rect, count, m_current, [&]( const ui::ListRow& row ){
			const TagItem& item = tags()[row.index];
			if( row.selected != item.selected ) // the list knows only one
				ui.drawRect( row.rect, item.selected ? ui.theme().selection : ui.theme().field );
			ui::Rect place = row.rect;
			const ui::Rect box = ui::cutLeft( place, ui.px( 20 ) );
			const int size = ui.px( 12 );
			const ui::Rect check{ box.x + ( box.w - size ) / 2, box.y + ( box.h - size ) / 2, size, size };
			ui.drawBox( check, ui.theme().text );
			if( item.checked )
				ui.drawIcon( check, ":check", size, ui.theme().accent );
			if( !m_editing.empty() && item.name == m_editing ){
				edited = row.index;
				const ui::Id id = ui.id( "!rename" );
				if( std::exchange( m_startEditing, false ) )
					mu_set_focus( &ui.mu(), id );
				if( ui::textFieldRaw( ui, id, place, m_text, {} ) & ui::Finished ){
					ui.post( [oldName = m_editing, newName = m_text]{ TextureBrowser_tagNameChanged( oldName, newName ); } );
					m_editing.clear();
				}
			}
			else{
				ui.drawText( place, item.name, ui.theme().text );
			}
		}, 0, width );

		mu_Context& mu = ui.mu();
		const bool onRow = event.clicked != -1;
		if( onRow && event.button != 0 ){
			if( event.clicked != edited )
				mouseClick( ui, event );
		}
		else if( onRow ){ // Return
			activate( ui );
		}
		else if( event.changed && m_current != before ){
			m_anchor = m_current;
			select( m_current, m_current );
		}
		else if( event.focused && mu.mouse_pressed != 0 && mu_mouse_over( &mu, rect ) && ( ui.modifiers() & ( ui::ModShift | ui::ModCtrl ) ) == 0 ){
			for( TagItem& item : tags() )
				item.selected = false;
		}
		if( mu.mouse_pressed == MU_MOUSE_RIGHT && mu_mouse_over( &mu, rect ) ){
			ui.post( []{ Menu_popup( *g_TexBro.m_tagsMenu ); } );
		}
		if( event.focused && m_editing.empty() && mu.focus != 0 )
			keyboard( ui );
	}
	void clear(){
		m_current = m_anchor = -1;
		m_editing.clear();
		m_startEditing = false;
	}
};
static TagsList g_tagsList;

void TextureBrowser_searchTags(){
	const auto selected = TextureBrowser_selectedTags();

	if ( !selected.empty() ) {
		auto buffer = StringStream( "/root/*/*[tag='" );
		auto tags_searched = StringStream( "[TAGS] " );

		for ( auto it = selected.begin(); it != selected.end(); ++it )
		{
			buffer << it->c_str();
			tags_searched << it->c_str();
			if ( it + 1 != selected.end() ) {
				buffer << "' and tag='";
				tags_searched << ", ";
			}
		}

		buffer << "']";

		g_TexBro.m_found_shaders.clear(); // delete old list
		TagBuilder.TagSearch( buffer, g_TexBro.m_found_shaders );

		if ( !g_TexBro.m_found_shaders.empty() ) { // found something
			globalOutputStream() << "Found " << g_TexBro.m_found_shaders.size() << " textures and shaders with " << tags_searched << '\n';
			ScopeDisableScreenUpdates disableScreenUpdates( "Searching...", "Loading Textures" );

			for ( const CopiedString& shader : g_TexBro.m_found_shaders )
			{
				TexturePath_loadTexture( shader.c_str() );
			}
		}
		TextureBrowser_SetHideUnused( g_TexBro, false );
		g_TexBro.m_searchedTags = true;
		g_TextureBrowser_currentDirectory = tags_searched;

		g_TexBro.heightChanged();
		g_TexBro.m_originInvalid = true;
		TextureBrowser_updateTitle();
	}
}

void TextureBrowser_showUntagged(){
	EMessageBoxReturn result = message_box(
		"WARNING! This function might need a lot of memory and time.\n"
		"It shows all textures & shaders indexed by ShaderPlug plugin, but having no tag.\n"
		"Are you sure you want to use it?",
		"Show Untagged", EMessageBoxType::Warning, eIDYES | eIDNO );

	if ( result == eIDYES ) {
		g_TexBro.m_found_shaders.clear();
		TagBuilder.GetUntagged( g_TexBro.m_found_shaders );

		ScopeDisableScreenUpdates disableScreenUpdates( "Searching untagged textures...", "Loading Textures" );

		for ( const CopiedString& shader : g_TexBro.m_found_shaders )
		{
			TexturePath_loadTexture( shader.c_str() );
		}

		TextureBrowser_SetHideUnused( g_TexBro, false );
		g_TexBro.m_searchedTags = true;
		g_TextureBrowser_currentDirectory = "Untagged";
		g_TexBro.heightChanged();
		g_TexBro.m_originInvalid = true;
		TextureBrowser_updateTitle();
	}
}

void TextureBrowser_checkTagFile(){
	const auto rc_filename = StringStream( LocalRcPath_get(), SHADERTAG_FILE );
	const auto default_filename = StringStream( g_pGameDescription->mGameToolsPath, SHADERTAG_FILE );
	g_tagsChanged = false;
	g_tagFileLoaded = TagFileState::get();

	if ( file_exists( rc_filename ) && TagBuilder.OpenXmlDoc( rc_filename ) )
	{
		globalOutputStream() << "Loaded tag file " << rc_filename << ".\n";
	}
	else if ( file_exists( default_filename ) && TagBuilder.OpenXmlDoc( default_filename, rc_filename ) ) // load default tagfile
	{
		globalOutputStream() << "Loaded default tag file " << default_filename << ".\n";
	}
	else
	{
		// globalWarningStream() << "Unable to find default tag file " << default_filename << ". No tag support. Plugins -> ShaderPlug -> Create tag file: to start using texture tags\n";
		const bool ok = TagBuilder.CreateXmlDocument( rc_filename );
		ASSERT_MESSAGE( ok, "empty tag document was not created" );
		globalOutputStream() << "Created empty tag file " << rc_filename << ". Plugins -> ShaderPlug -> Create tag file: to index all textures and shaders, if needed.\n";
	}
}

void TextureBrowser_addTag(){
	auto tag = StringStream<64>( "NewTag" );
	int index = 0;
	while( g_TexBro.m_all_tags.contains( tag.c_str() ) )
		tag( "NewTag", ++index );

	TextureBrowser_insertTag( tag.c_str() );
	g_TexBro.m_all_tags.insert( tag.c_str() );

	g_tagsList.edit( tag.c_str() );
}

void TextureBrowser_renameTag(){
	const auto selected = TextureBrowser_selectedTags();

	if ( !selected.empty() ) {
		g_tagsList.edit( selected.front() );
	}
}

void TextureBrowser_deleteTag(){
	const auto selected = TextureBrowser_selectedTags();
	if ( !selected.empty() ) {
		if ( eIDYES == message_box( "Are you sure you want to delete the selected tags?", "Delete Tag", EMessageBoxType::Question ) ) {
			for( const std::string& tag : selected ){
				std::erase_if( g_TexBro.m_tagsList, [&]( const TagItem& item ){ return item.name == tag; } );
				g_tagsChanged = true;
				TagBuilder.DeleteTag( tag.c_str() );
				g_TexBro.m_all_tags.erase( tag.c_str() );
			}
		}
	}
}

void TextureBrowser_copyTag(){
	g_TexBro.m_copied_tags.clear();
	TagBuilder.GetShaderTags( g_TexBro.m_shader.c_str(), g_TexBro.m_copied_tags );
}

void TextureBrowser_pasteTag(){
	const CopiedString shader = g_TexBro.m_shader;
	g_tagsChanged = true;

	if ( !TagBuilder.CheckShaderTag( shader.c_str() ) ) {
		IShader* ishader = QERApp_Shader_ForName( shader.c_str() );
		if ( ishader->IsDefault() ) {
			// it's a texture
			TagBuilder.AddShaderNode( shader.c_str(), TextureType::CUSTOM, NodeShaderType::TEXTURE );
		}
		else
		{
			// it's a shader
			TagBuilder.AddShaderNode( shader.c_str(), TextureType::CUSTOM, NodeShaderType::SHADER );
		}
		ishader->DecRef();

		for ( const CopiedString& tag : g_TexBro.m_copied_tags )
		{
			TagBuilder.AddShaderTag( shader.c_str(), tag.c_str(), NodeTagType::TAG );
		}
	}
	else
	{
		for ( const CopiedString& tag : g_TexBro.m_copied_tags )
		{
			if ( !TagBuilder.CheckShaderTag( shader.c_str(), tag.c_str() ) ) {
				// the tag doesn't exist - let's add it
				TagBuilder.AddShaderTag( shader.c_str(), tag.c_str(), NodeTagType::TAG );
			}
		}
	}

	TextureBrowser_tagsSetCheckboxesForShader( shader.c_str() );
}


void TextureBrowser_ContextMenu( TextureBrowser& texBro, int x, int y ){
	// get either clicked or active shader
	IShader* shader = Texture_At( texBro, x, y );
	if( shader != nullptr )
		shader->IncRef();
	else
		shader = QERApp_Shader_ForName( texBro.m_shader.c_str() );
	const std::string name = shader->getName();
	const bool isShader = !shader->IsDefault();
	const std::string fileName = isShader ? shader->getShaderFileName() : "";
	shader->DecRef();

	static std::unique_ptr<Menu> menu;
	menu = std::make_unique<Menu>();
	// copyable shader name
	Action* copy = menu->addAction( "", [name]{
		shell::globalShell().ui().clipboard.set( name );
	} );
	copy->text = name;
	copy->icon = "copy.png";

	menu->addSeparator();

	menu->addAction( "Open Shader", [name, fileName]{
		DoShaderView( fileName.c_str(), name.c_str(), false );
	} )->enabled = isShader;

	menu->addAction( "Open Shader Externally", [name, fileName]{
		DoShaderView( fileName.c_str(), name.c_str(), true );
	} )->enabled = isShader;

	menu->addAction( "Shader Info", [name, fileName]{
		DoShaderInfoDlg( name.c_str(), fileName.c_str(), "Shader Info" );
	} )->enabled = isShader;

	menu->addSeparator();

	menu->addAction( "Select Textured Objects", [name]{
		Scene_BrushPatchSelectByShader( name.c_str() );
	} );
	menu->addAction( "Select Textured Surfaces", [name]{
		Select_FacesAndPatchesByShader( name.c_str() );
	} );

	menu->addSeparator();

	const auto showDirectory = [&texBro]( const std::string& folder ){
		ScopeDisableScreenUpdates disableScreenUpdates( folder.c_str(), "Loading Textures" );
		TextureBrowser_ShowDirectory( folder.c_str() );
		texBro.queueDraw();
	};
	if( texBro.m_recent_folders.empty() ){
		menu->addAction( "-> Recent" )->enabled = false;
	}
	else{
		Menu* subMenu = menu->addMenu( "-> Recent" );
		for( const auto& folder : texBro.m_recent_folders )
			subMenu->addAction( "", [showDirectory, folder = std::string( folder.c_str() )]{ showDirectory( folder ); } )->text = folder.c_str();
	}

	menu->addAction( "-> Shader's Folder", [&texBro, name]{
		TextureBrowser_ShowDirectoryOfShader( texBro, name.c_str() );
	} )->enabled = !TextureBrowser::wads;
	// -> common/
	menu->addAction( "", [showDirectory]{
		showDirectory( TextureBrowser_getCommonShadersDir() );
	} )->text = std::string( "-> " ) + TextureBrowser_getCommonShadersDir();

	Menu_popup( *menu );
}


void TextureBrowser_SetNotex(){
	g_notex = StringStream( GlobalRadiant().getAppPath(), "bitmaps/notex.png" );
	g_shadernotex = StringStream( GlobalRadiant().getAppPath(), "bitmaps/shadernotex.png" );
}


class TexWndWidget final : public ViewWidget
{
	TextureBrowser& m_texBro;
	MousePresses m_mouse;
public:
	TexWndWidget( TextureBrowser& textureBrowser ) : ViewWidget( "!textures", false ), m_texBro( textureBrowser ){
	}
protected:
	void resized( int width, int height ) override {
		m_texBro.m_width = width;
		m_texBro.m_height = height;
		m_texBro.heightChanged();
		m_texBro.m_originInvalid = true;
	}
	void paint( gfx::DrawContext& context ) override {
		m_texBro.draw( context );
	}

	void mousePress( const MouseEvent& event ) override {
		const auto press = m_mouse.press( event );
		if( press == MousePresses::Left2x || press == MousePresses::Right2x ){
			mouseDoubleClick( press );
		}
		else if ( press == MousePresses::Right ) {
			TextureBrowser_Tracking_MouseDown( m_texBro );
		}
		else if ( press == MousePresses::Left || press == MousePresses::Middle ) {
			if ( !event.modifiers().testFlag( Modifiers::Shift ) )
				SelectTexture( m_texBro, event.x(), event.y(), press == MousePresses::Middle );
		}
	}
	void mouseDoubleClick( MousePresses::Result press ){
		/* load directory, containing active shader + focus on it */
		if ( press == MousePresses::Left2x && !TextureBrowser::wads ) {
			TextureBrowser_ShowDirectoryOfShader( m_texBro, std::string( m_texBro.m_shader.c_str() ).c_str() );
		}
	}
	void mouseRelease( const MouseEvent& event ) override {
		const auto release = m_mouse.release( event );
		if ( release == MousePresses::Right ) {
			const bool started = m_texBro.m_move_started; // not after losing the focus
			TextureBrowser_Tracking_MouseUp( m_texBro );
			if( started && m_texBro.m_move_amount < 16 )
				TextureBrowser_ContextMenu( m_texBro, event.x(), event.y() );
		}
		else if ( release == MousePresses::Left && event.modifiers().testFlag( Modifiers::Shift ) ) {
			TextureBrowser_ViewShader( m_texBro, event.modifiers(), event.x(), event.y() );
		}
	}
	void wheel( const WheelEvent& event ) override {
		// a whole step for each notch, less for the fractions that trackpads give
		m_texBro.setOriginY( m_texBro.getOriginY() + int( std::lround( m_texBro.m_mouseWheelScrollIncrement * event.delta() ) ) );
	}
};

void TextureBrowser::queueDraw() const {
	if ( m_gl_widget != nullptr )
		m_gl_widget->queueDraw();
}
const void* TextureBrowser::viewWidget() const {
	return static_cast<const ViewWidget*>( m_gl_widget.get() );
}


class TextureBrowserPanel final : public Panel
{
	bool m_built{};
	bool m_filterHovered{};

	void buildFilter( ui::Ui& ui, ui::Rect rect ){
		TextureBrowser& texBro = g_TexBro;
		mu_Context& mu = ui.mu();
		const ui::Id id = ui.id( "!filter" );
		const bool hovered = mu_mouse_over( &mu, rect ) && !ui.popupOpen();
		bool entered = false;
		if( mu.mouse_down == 0 && hovered != m_filterHovered ){ // has the keyboard while the mouse is over it
			m_filterHovered = entered = hovered;
			if( hovered )
				mu_set_focus( &mu, id );
			else if( mu.focus == id )
				mu_set_focus( &mu, 0 );
		}
		else if( hovered && mu.mouse_down == 0 && mu.focus == 0 ){ // again after a click on its buttons
			entered = true;
			mu_set_focus( &mu, id );
		}
		ui.drawRect( rect, ui.theme().field );
		mu_layout_set_next( &mu, ui::cutLeft( rect, rect.h ), 0 );
		if( ui::iconButton( ui, g_TextureBrowser_filter_searchFromStart ? "search_from_start.png" : "search.png", "toggle match mode ( start / any position )" ) )
			ui.post( []{ GlobalToggles_find( "SearchFromStart" ).m_command.m_callback(); } );
		bool changed = false;
		if( !texBro.m_filter_string.empty() ){
			mu_layout_set_next( &mu, ui::cutRight( rect, rect.h ), 0 );
			if( ui::iconButton( ui, ":close", "Clear" ) ){
				texBro.m_filter_string.clear();
				changed = true;
				if( ui.field.id == id ) // it would write its text back
					ui.field.id = 0;
			}
		}
		if( mu.focus == id && ui.keyPressed( { ui::KeyEscape } ) ){
			ui.claimKeyboard();
			changed |= !texBro.m_filter_string.empty();
			texBro.m_filter_string.clear();
		}
		changed |= ( ui::textFieldRaw( ui, id, rect, texBro.m_filter_string, {} ) & ui::Changed ) != 0;
		if( entered && ui.field.id == id )
			ui.field.edit.setCursor( texBro.m_filter_string.size() );
		if( changed ){
			texBro.heightChanged();
			texBro.m_originInvalid = true;
		}
	}

	void buildLeft( ui::Ui& ui, ui::Rect rect ){
		TextureBrowser& texBro = g_TexBro;
		if( texBro.m_toolbar->visible )
			ToolBar_build( ui, "!toolbar", *texBro.m_toolbar, ui::cutTop( rect, ToolBar_size( ui ) ) );
		buildFilter( ui, ui::cutTop( rect, ui.rowHeight() ) );
		if( texBro.m_tags ){
			mu_layout_set_next( &ui.mu(), ui::cutTop( rect, ui.rowHeight() ), 0 );
			constexpr const char* labels[] = { "Textures", "Tags" };
			const int before = texBro.m_tab;
			if( ui::tabs( ui, "!tabs", labels, texBro.m_tab ) != before && texBro.m_tab == 1 )
				ui.post( []{ TextureBrowser_tagsSetCheckboxesForShader( g_TexBro.m_shader.c_str() ); } );
		}
		if( texBro.m_tab == 1 ){
			g_tagsList.build( ui, rect );
		}
		else if( std::string directory = texBro.m_treeView.build( ui, "!directories", rect ); !directory.empty() ){
			ui.post( [directory]{ TreeView_onRowActivated( directory ); } );
		}
	}

	/// \brief For scripts: the thumbnails can be found by the name of their shader.
	static void reportShown( ui::Ui& ui, const ui::Rect& rect ){
		TextureLayout layout;
		const int originy = g_TexBro.getOriginY();
		for ( QERApp_ActiveShaders_IteratorBegin(); !QERApp_ActiveShaders_IteratorAtEnd(); QERApp_ActiveShaders_IteratorIncrement() )
		{
			IShader* shader = QERApp_ActiveShaders_IteratorCurrent();
			if ( !Texture_IsShown( shader, g_TexBro ) ) {
				continue;
			}
			const auto [ x, y ] = layout.nextPos( g_TexBro, shader->getTexture() );
			const auto [ width, height ] = g_TexBro.getTextureWH( shader->getTexture() );
			const int top = std::max( rect.y, rect.y + originy - y + TextureBrowser_fontHeight() );
			const int bottom = std::min( rect.y + rect.h, rect.y + originy - y + TextureBrowser_fontHeight() + height );
			if ( top < bottom ) {
				ui.onShown( shader->getName(), { rect.x + x, top, width, bottom - top } );
			}
		}
	}
public:
	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		TextureBrowser& texBro = g_TexBro;
		if( !std::exchange( m_built, true ) )
			ui.post( TextureBrowser_ShowStartupShaders );

		// the left side keeps its width when the panel is resized
		const float pixel = shell::globalShell().scale();
		const int size = std::max( 1, rect.w - ui.px( 5 ) );
		const float ratio = texBro.m_treeWidth * pixel / size;
		float newRatio = ratio;
		ui::Split split = ui::splitter( ui, "!split", rect, true, newRatio );
		if( newRatio != ratio )
			texBro.m_treeWidth = int( std::lround( newRatio * size / pixel ) );
		buildLeft( ui, split.first );

		if( texBro.m_showTextureScrollbar ){
			const ui::Rect bar = ui::cutRight( split.second, ScrollBar_size( ui ) );
			int value = -texBro.getOriginY();
			if( ScrollBar_build( ui, "!scrollbar", bar, value, texBro.totalHeight(), texBro.m_height ) )
				texBro.setOriginY( -value );
		}
		texBro.m_gl_widget->build( ui, split.second );
		if( texBro.m_gl_widget->hovered() && !texBro.m_move_started ){
			if( IShader* shader = Texture_At( texBro, texBro.m_gl_widget->mouseX(), texBro.m_gl_widget->mouseY() ) ){
				const qtexture_t* texture = shader->getTexture();
				ui.tooltip( StringStream<64>( shader->getName(), '\n', texture->width, " x ", texture->height ).c_str() );
			}
		}
		if( ui.onShown )
			reportShown( ui, split.second );
	}
};


Panel* TextureBrowser_constructWindow(){
	TextureBrowser_checkTagFile();
	TextureBrowser_SetNotex();

	GlobalShaderSystem().setActiveShadersChangedNotify( ReferenceCaller<TextureBrowser, void(), TextureBrowser_activeShadersChanged>( g_TexBro ) );

	{	// menu bar
		g_TexBro.m_viewMenu = TextureBrowser_constructViewMenu();

		g_TexBro.m_toolbar = std::make_unique<ToolBar>( "Texture Browser Toolbar" );
		ToolBar* toolbar = g_TexBro.m_toolbar.get();
		//view menu button
		toolbar->addAction( "texbro_view.png", "View", []{ Menu_popup( *g_TexBro.m_viewMenu ); } );

		toolbar_append_button( toolbar, "Find / Replace...", "texbro_find-replace.png", "FindReplaceTextures" );

		toolbar_append_button( toolbar, "Flush & Reload Shaders", "texbro_refresh.png", "RefreshShaders" );
	}
	// Texture TreeView
	TextureBrowser_constructTreeStore();

	g_TexBro.m_gl_widget = std::make_unique<TexWndWidget>( g_TexBro );

	{ // tag stuff
		TagBuilder.GetAllTags( g_TexBro.m_all_tags );
		g_TexBro.m_tagsList.clear();
		g_tagsList.clear();
		for ( const CopiedString& tag : g_TexBro.m_all_tags )
			TextureBrowser_insertTag( tag.c_str() );

		g_TexBro.m_tagsMenu = TextureBrowser_constructTagsMenu();
	}
	static TextureBrowserPanel panel;
	return &panel;
}

void TextureBrowser_destroyWindow(){
	GlobalShaderSystem().setActiveShadersChangedNotify( Callback<void()>() );
	g_TexBro.m_gl_widget.reset();
	g_TexBro.m_toolbar.reset();
}

const Vector3& TextureBrowser_getBackgroundColour(){
	return g_TexBro.m_color_textureback;
}

void TextureBrowser_setBackgroundColour( const Vector3& colour ){
	g_TexBro.m_color_textureback = colour;
	g_TexBro.queueDraw();
}

void RefreshShaders(){
	g_TextureBrowser_currentDirectory = "";
	g_TexBro.m_searchedTags = false;
	TextureBrowser_updateTitle();

	ScopeDisableScreenUpdates disableScreenUpdates( "Processing...", "Loading Shaders" );
	GlobalShaderSystem().refresh();
	TextureBrowser_constructTreeStore(); /* texturebrowser tree update on vfs restart */
	UpdateAllWindows();
}

void TextureBrowser_ToggleShowShaders(){
	g_TexBro.m_showShaders ^= 1;
	g_TexBro.m_showshaders_item.update();

	g_TexBro.m_heightChanged = true;
	g_TexBro.m_originInvalid = true;
	g_activeShadersChangedCallbacks();

	g_TexBro.queueDraw();
}

void TextureBrowser_ToggleShowTextures(){
	g_TexBro.m_showTextures ^= 1;
	g_TexBro.m_showtextures_item.update();

	g_TexBro.m_heightChanged = true;
	g_TexBro.m_originInvalid = true;
	g_activeShadersChangedCallbacks();

	g_TexBro.queueDraw();
}

void TextureBrowser_ToggleShowShaderListOnly(){
	g_TextureBrowser_shaderlistOnly ^= 1;
	g_TexBro.m_showshaderlistonly_item.update();

	TextureBrowser_constructTreeStore();
}

void TextureBrowser_showAll(){
	g_TextureBrowser_currentDirectory = "";
	g_TexBro.m_searchedTags = false;
//	TextureBrowser_SetHideUnused( g_TexBro, false );
	TextureBrowser_ToggleHideUnused(); //toggle to show all used on the first hit and all on the second
	TextureBrowser_updateTitle();
}

void TextureBrowser_FixedSize(){
	g_TextureBrowser_fixedSize ^= 1;
	g_TexBro.m_fixedsize_item.update();
	TextureBrowser_activeShadersChanged( g_TexBro );
}

void TextureBrowser_FilterNotex(){
	g_TextureBrowser_filterNotex ^= 1;
	g_TexBro.m_filternotex_item.update();
	TextureBrowser_activeShadersChanged( g_TexBro );
}

void TextureBrowser_EnableAlpha(){
	g_TextureBrowser_enableAlpha ^= 1;
	g_TexBro.m_enablealpha_item.update();
	TextureBrowser_activeShadersChanged( g_TexBro );
}

void TextureBrowser_tagsToggleGui(){
	g_TexBro.m_tags ^= 1;
	g_TexBro.m_tags_item.update();
	g_TexBro.m_tab = 0;
}

void TextureBrowser_filter_searchFromStart(){
	g_TextureBrowser_filter_searchFromStart ^= 1;
	g_TexBro.m_filter_searchFromStart_item.update();
	TextureBrowser_activeShadersChanged( g_TexBro );
}


void TextureBrowser_exportTitle( const StringImportCallback& importer ){
	const auto buffer = StringStream<64>( "Textures: ", !g_TextureBrowser_currentDirectory.empty()
	                                                    ? g_TextureBrowser_currentDirectory.c_str()
	                                                    : "all" );
	importer( buffer );
}


void TextureScaleImport( TextureBrowser& textureBrowser, int value ){
	switch ( value )
	{
	case 0:
		TextureBrowser_setScale( textureBrowser, 10 );
		break;
	case 1:
		TextureBrowser_setScale( textureBrowser, 25 );
		break;
	case 2:
		TextureBrowser_setScale( textureBrowser, 50 );
		break;
	case 3:
		TextureBrowser_setScale( textureBrowser, 100 );
		break;
	case 4:
		TextureBrowser_setScale( textureBrowser, 200 );
		break;
	}
}
typedef ReferenceCaller<TextureBrowser, void(int), TextureScaleImport> TextureScaleImportCaller;

void TextureScaleExport( TextureBrowser& textureBrowser, const IntImportCallback& importer ){
	switch ( textureBrowser.m_textureScale )
	{
	case 10:
		importer( 0 );
		break;
	case 25:
		importer( 1 );
		break;
	case 50:
		importer( 2 );
		break;
	case 100:
		importer( 3 );
		break;
	case 200:
		importer( 4 );
		break;
	}
}
typedef ReferenceCaller<TextureBrowser, void(const IntImportCallback&), TextureScaleExport> TextureScaleExportCaller;

void UniformTextureSizeImport( TextureBrowser& textureBrowser, int value ){
	if ( value >= 16 )
		TextureBrowser_setUniformSize( textureBrowser, value );
}
typedef ReferenceCaller<TextureBrowser, void(int), UniformTextureSizeImport> UniformTextureSizeImportCaller;

void UniformTextureMinSizeImport( TextureBrowser& textureBrowser, int value ){
	if ( value >= 16 )
		TextureBrowser_setUniformMinSize( textureBrowser, value );
}
typedef ReferenceCaller<TextureBrowser, void(int), UniformTextureMinSizeImport> UniformTextureMinSizeImportCaller;

void TextureBrowser_constructPreferences( PreferencesPage& page ){
	page.appendCheckBox(
	    "", "Texture scrollbar",
	    TextureBrowserImportShowScrollbarCaller( g_TexBro ),
	    BoolExportCaller( g_TexBro.m_showTextureScrollbar )
	);
	{
		const char* texture_scale[] = { "10%", "25%", "50%", "100%", "200%" };
		page.appendCombo(
		    "Texture Thumbnail Scale",
		    StringArrayRange( texture_scale ),
		    IntImportCallback( TextureScaleImportCaller( g_TexBro ) ),
		    IntExportCallback( TextureScaleExportCaller( g_TexBro ) )
		);
	}
	page.appendSpinner( "Thumbnails Max Size", g_TexBro.m_uniformTextureSize, 16, 8192 );
	page.appendSpinner( "Thumbnails Min Size", g_TexBro.m_uniformTextureMinSize, 16, 8192 );
	page.appendSpinner( "Mousewheel Increment", g_TexBro.m_mouseWheelScrollIncrement, 0, 8192 );
	{
		const char* startup_shaders[] = { "None", TextureBrowser_getCommonShadersName() };
		page.appendCombo( "Load Shaders at Startup", reinterpret_cast<int&>( g_TexBro.m_startupShaders ), StringArrayRange( startup_shaders ) );
	}
	{
		const auto str = StringStream<64>( "Hide nonShaders in ", TextureBrowser_getCommonShadersDir(), " folder" );
		page.appendCheckBox(
		    "", str,
		    g_TexBro.m_hideNonShadersInCommon
		);
	}
}
void TextureBrowser_constructPage( PreferenceGroup& group ){
	PreferencesPage page( group.createPage( "Texture Browser", "Texture Browser Preferences" ) );
	TextureBrowser_constructPreferences( page );
}
void TextureBrowser_registerPreferencesPage(){
	PreferencesDialog_addSettingsPage( makeCallbackF( TextureBrowser_constructPage ) );
}


#include "preferencesystem.h"
#include "stringio.h"

typedef ReferenceCaller<TextureBrowser, void(std::size_t), TextureBrowser_setScale> TextureBrowserSetScaleCaller;



void TextureClipboard_textureSelected( const char* shader );


void TextureBrowser_Construct(){
	GlobalCommands_insert( "TagSearchUntagged", makeCallbackF( TextureBrowser_showUntagged ) );
	GlobalCommands_insert( "TagSearch", makeCallbackF( TextureBrowser_searchTags ) );
	GlobalCommands_insert( "TagAdd", makeCallbackF( TextureBrowser_addTag ) );
	GlobalCommands_insert( "TagRename", makeCallbackF( TextureBrowser_renameTag ) );
	GlobalCommands_insert( "TagDelete", makeCallbackF( TextureBrowser_deleteTag ) );
	GlobalCommands_insert( "TagCopy", makeCallbackF( TextureBrowser_copyTag ) );
	GlobalCommands_insert( "TagPaste", makeCallbackF( TextureBrowser_pasteTag ) );
	GlobalCommands_insert( "RefreshShaders", makeCallbackF( RefreshShaders ) );
	GlobalToggles_insert( "ShowInUse", makeCallbackF( TextureBrowser_ToggleHideUnused ), ToggleItem::AddCallbackCaller( g_TexBro.m_hideunused_item ), Accelerator( "U" ) );
	GlobalCommands_insert( "ShowAllTextures", makeCallbackF( TextureBrowser_showAll ), Accelerator( "Ctrl+A" ) );
	GlobalCommands_insert( "ToggleTextures", makeCallbackF( TextureBrowser_toggleShow ), Accelerator( "T" ) );
	GlobalToggles_insert( "ToggleShowShaders", makeCallbackF( TextureBrowser_ToggleShowShaders ), ToggleItem::AddCallbackCaller( g_TexBro.m_showshaders_item ) );
	GlobalToggles_insert( "ToggleShowTextures", makeCallbackF( TextureBrowser_ToggleShowTextures ), ToggleItem::AddCallbackCaller( g_TexBro.m_showtextures_item ) );
	GlobalToggles_insert( "ToggleShowShaderlistOnly", makeCallbackF( TextureBrowser_ToggleShowShaderListOnly ), ToggleItem::AddCallbackCaller( g_TexBro.m_showshaderlistonly_item ) );
	GlobalToggles_insert( "FixedSize", makeCallbackF( TextureBrowser_FixedSize ), ToggleItem::AddCallbackCaller( g_TexBro.m_fixedsize_item ) );
	GlobalToggles_insert( "FilterNotex", makeCallbackF( TextureBrowser_FilterNotex ), ToggleItem::AddCallbackCaller( g_TexBro.m_filternotex_item ) );
	GlobalToggles_insert( "EnableAlpha", makeCallbackF( TextureBrowser_EnableAlpha ), ToggleItem::AddCallbackCaller( g_TexBro.m_enablealpha_item ) );
	GlobalToggles_insert( "TagsToggleGui", makeCallbackF( TextureBrowser_tagsToggleGui ), ToggleItem::AddCallbackCaller( g_TexBro.m_tags_item ) );
	GlobalToggles_insert( "SearchFromStart", makeCallbackF( TextureBrowser_filter_searchFromStart ), ToggleItem::AddCallbackCaller( g_TexBro.m_filter_searchFromStart_item ) );

	GlobalPreferenceSystem().registerPreference( "TextureScale",
	                                             makeSizeStringImportCallback( TextureBrowserSetScaleCaller( g_TexBro ) ),
	                                             SizeExportStringCaller( g_TexBro.m_textureScale )
	                                           );
	GlobalPreferenceSystem().registerPreference( "UniformTextureSize",
	                                             makeIntStringImportCallback( UniformTextureSizeImportCaller( g_TexBro ) ),
	                                             IntExportStringCaller( g_TexBro.m_uniformTextureSize ) );
	GlobalPreferenceSystem().registerPreference( "UniformTextureMinSize",
	                                             makeIntStringImportCallback( UniformTextureMinSizeImportCaller( g_TexBro ) ),
	                                             IntExportStringCaller( g_TexBro.m_uniformTextureMinSize ) );
	GlobalPreferenceSystem().registerPreference( "TextureScrollbar",
	                                             makeBoolStringImportCallback( TextureBrowserImportShowScrollbarCaller( g_TexBro ) ),
	                                             BoolExportStringCaller( g_TexBro.m_showTextureScrollbar )
	                                           );
	GlobalPreferenceSystem().registerPreference( "ShowShaders", BoolImportStringCaller( g_TexBro.m_showShaders ), BoolExportStringCaller( g_TexBro.m_showShaders ) );
	GlobalPreferenceSystem().registerPreference( "ShowTextures", BoolImportStringCaller( g_TexBro.m_showTextures ), BoolExportStringCaller( g_TexBro.m_showTextures ) );
	GlobalPreferenceSystem().registerPreference( "ShowShaderlistOnly", BoolImportStringCaller( g_TextureBrowser_shaderlistOnly ), BoolExportStringCaller( g_TextureBrowser_shaderlistOnly ) );
	GlobalPreferenceSystem().registerPreference( "FixedSize", BoolImportStringCaller( g_TextureBrowser_fixedSize ), BoolExportStringCaller( g_TextureBrowser_fixedSize ) );
	GlobalPreferenceSystem().registerPreference( "FilterNotex", BoolImportStringCaller( g_TextureBrowser_filterNotex ), BoolExportStringCaller( g_TextureBrowser_filterNotex ) );
	GlobalPreferenceSystem().registerPreference( "EnableAlpha", BoolImportStringCaller( g_TextureBrowser_enableAlpha ), BoolExportStringCaller( g_TextureBrowser_enableAlpha ) );
	GlobalPreferenceSystem().registerPreference( "TagsShowGui", BoolImportStringCaller( g_TexBro.m_tags ), BoolExportStringCaller( g_TexBro.m_tags ) );
	GlobalPreferenceSystem().registerPreference( "SearchFromStart", BoolImportStringCaller( g_TextureBrowser_filter_searchFromStart ), BoolExportStringCaller( g_TextureBrowser_filter_searchFromStart ) );
	GlobalPreferenceSystem().registerPreference( "LoadShaders", IntImportStringCaller( reinterpret_cast<int&>( g_TexBro.m_startupShaders ) ), IntExportStringCaller( reinterpret_cast<int&>( g_TexBro.m_startupShaders ) ) );
	GlobalPreferenceSystem().registerPreference( "WheelMouseInc", IntImportStringCaller( g_TexBro.m_mouseWheelScrollIncrement ), IntExportStringCaller( g_TexBro.m_mouseWheelScrollIncrement ) );
	GlobalPreferenceSystem().registerPreference( "ColorTexBroBackground", Vector3ImportStringCaller( g_TexBro.m_color_textureback ), Vector3ExportStringCaller( g_TexBro.m_color_textureback ) );
	GlobalPreferenceSystem().registerPreference( "TextureBrowserSplit", IntImportStringCaller( g_TexBro.m_treeWidth ), IntExportStringCaller( g_TexBro.m_treeWidth ) );
	GlobalPreferenceSystem().registerPreference( "HideNonShadersInCommon", BoolImportStringCaller( g_TexBro.m_hideNonShadersInCommon ), BoolExportStringCaller( g_TexBro.m_hideNonShadersInCommon ) );

	g_TexBro.m_shader = texdef_name_default();

	TextureBrowser::wads = !string_empty( g_pGameDescription->getKeyValue( "show_wads" ) );

	Textures_setModeChangedNotify( ConstMemberCaller<TextureBrowser, void(), &TextureBrowser::queueDraw>( g_TexBro ) );

	TextureBrowser_registerPreferencesPage();

	GlobalShaderSystem().attach( g_ShadersObserver );

	TextureBrowser_textureSelected = TextureClipboard_textureSelected;

}
void TextureBrowser_Destroy(){
	TextureBrowser_saveTags();

	GlobalShaderSystem().detach( g_ShadersObserver );

	Textures_setModeChangedNotify( Callback<void()>() );
}
