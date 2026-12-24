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

#include "textures.h"

#include "debugging/debugging.h"

#include "itextures.h"
#include "idraw.h"
#include "preferencesystem.h"

#include "texturelib.h"
#include "container/hashfunc.h"
#include "container/cache.h"
#include "generic/callback.h"
#include "stream/stringstream.h"
#include "stringio.h"

#include "image.h"
#include "texmanip.h"
#include "preferences.h"



enum ETexturesMode
{
	eTextures_NEAREST = 0,
	eTextures_NEAREST_MIPMAP_NEAREST = 1,
	eTextures_NEAREST_MIPMAP_LINEAR = 2,
	eTextures_LINEAR = 3,
	eTextures_LINEAR_MIPMAP_NEAREST = 4,
	eTextures_LINEAR_MIPMAP_LINEAR = 5,
};

enum TextureCompressionFormat
{
	TEXTURECOMPRESSION_NONE = 0,
	TEXTURECOMPRESSION_RGBA = 1,
	TEXTURECOMPRESSION_RGBA_S3TC_DXT1 = 2,
	TEXTURECOMPRESSION_RGBA_S3TC_DXT3 = 3,
	TEXTURECOMPRESSION_RGBA_S3TC_DXT5 = 4,
};

struct texture_globals_t
{
	// RIANT
	// texture compression format
	TextureCompressionFormat m_nTextureCompressionFormat;

	float fGamma;

	bool bTextureCompressionSupported; // is texture compression supported by hardware?
	gfx::Compression compression;

	// temporary values that should be initialised only once at run-time
	bool m_bOpenGLCompressionSupported;
	bool m_bS3CompressionSupported;

	texture_globals_t() :
		m_nTextureCompressionFormat( TEXTURECOMPRESSION_NONE ),
		fGamma( 1 ),
		bTextureCompressionSupported( false ),
		compression( gfx::Compression::None ),
		m_bOpenGLCompressionSupported( false ),
		m_bS3CompressionSupported( false ){
	}
};

texture_globals_t g_texture_globals;

gfx::Filter filter_for_mode( ETexturesMode mode ){
	switch ( mode )
	{
	case eTextures_NEAREST:
		return gfx::Filter::Nearest;
	case eTextures_NEAREST_MIPMAP_NEAREST:
		return gfx::Filter::NearestMipmapNearest;
	case eTextures_NEAREST_MIPMAP_LINEAR:
		return gfx::Filter::NearestMipmapLinear;
	case eTextures_LINEAR:
		return gfx::Filter::Linear;
	case eTextures_LINEAR_MIPMAP_NEAREST:
		return gfx::Filter::LinearMipmapNearest;
	case eTextures_LINEAR_MIPMAP_LINEAR:
		return gfx::Filter::LinearMipmapLinear;
	}
	globalErrorStream() << "invalid texture mode\n";
	return gfx::Filter::LinearMipmapLinear;
}

ETexturesMode g_texture_mode = eTextures_LINEAR_MIPMAP_LINEAR;
bool g_TextureAnisotropy = true;




byte g_gammatable[256];
void ResampleGamma( float fGamma ){
	if ( fGamma == 1 ) {
		for ( int i = 0; i < 256; ++i )
			g_gammatable[i] = i;
	}
	else
	{
		for ( int i = 0; i < 256; ++i )
		{
			g_gammatable[i] = std::clamp( (int)( 255 * pow( ( i + 0.5 ) / 255.5, fGamma ) + 0.5 ), 0, 255 );
		}
	}
}

int g_Textures_mipLevel = 0;

/// \brief This function does the actual processing of raw RGBA data into a texture.
/// It will also generate the mipmaps and adjust gamma.
/// \param clamp to edge instead of repeating
void LoadTextureRGBA( qtexture_t* q, unsigned char* pPixels, int nWidth, int nHeight, bool clamp ){
	static float fGamma = -1;
	float total[3];
	int nCount = nWidth * nHeight;

	if ( fGamma != g_texture_globals.fGamma ) {
		fGamma = g_texture_globals.fGamma;
		ResampleGamma( fGamma );
	}

	q->width = nWidth;
	q->height = nHeight;

	total[0] = total[1] = total[2] = 0;

	// resample texture gamma according to user settings
	for ( int i = 0; i < ( nCount * 4 ); i += 4 )
	{
		for ( int j = 0; j < 3; ++j )
		{
			total[j] += ( pPixels + i )[j];
			byte b = ( pPixels + i )[j];
			( pPixels + i )[j] = g_gammatable[b];
		}
	}

	q->color[0] = total[0] / ( nCount * 255 );
	q->color[1] = total[1] / ( nCount * 255 );
	q->color[2] = total[2] / ( nCount * 255 );

	gfx::TextureDesc desc;
	desc.width = nWidth;
	desc.height = nHeight;
	desc.pixels = pPixels;
	desc.mipmaps = true;
	desc.firstMip = std::min( g_Textures_mipLevel, static_cast<int>( log2( static_cast<float>( std::max( nWidth, nHeight ) ) ) ) );
	desc.filter = filter_for_mode( g_texture_mode );
	desc.anisotropic = g_TextureAnisotropy;
	desc.clamp = clamp;
	desc.compression = g_texture_globals.compression;
	q->texture_number = GlobalDraw().createTexture( desc );
}

#if 0
/*
   ==============
   Texture_InitPalette
   ==============
 */
void Texture_InitPalette( byte *pal ){
	int r, g, b;
	int i;
	int inf;
	byte gammatable[256];
	float gamma;

	gamma = g_texture_globals.fGamma;

	if ( gamma == 1 ) {
		for ( i = 0; i < 256; ++i )
			gammatable[i] = i;
	}
	else
	{
		for ( i = 0; i < 256; ++i )
		{
			inf = (int)( 255 * pow( ( i + 0.5 ) / 255.5, gamma ) + 0.5 );
			if ( inf < 0 ) {
				inf = 0;
			}
			if ( inf > 255 ) {
				inf = 255;
			}
			gammatable[i] = inf;
		}
	}

	for ( i = 0; i < 256; ++i )
	{
		r = gammatable[pal[0]];
		g = gammatable[pal[1]];
		b = gammatable[pal[2]];
		pal += 3;

		//v = ( r << 24 ) + ( g << 16 ) + ( b << 8 ) + 255;
		//v = BigLong( v );

		//tex_palette[i] = v;
		tex_palette[i * 3 + 0] = r;
		tex_palette[i * 3 + 1] = g;
		tex_palette[i * 3 + 2] = b;
	}
}
#endif

#if 0
class TestHashtable
{
public:
	TestHashtable(){
		HashTable<CopiedString, CopiedString, HashStringNoCase, StringEqualNoCase> strings;
		strings["Monkey"] = "bleh";
		strings["MonkeY"] = "blah";
	}
};

const TestHashtable g_testhashtable;

#endif

typedef std::pair<LoadImageCallback, CopiedString> TextureKey;

void qtexture_realise( qtexture_t& texture, const TextureKey& key ){
	texture.texture_number = 0;
	if ( !key.second.empty() ) {
		if( !key.first.m_skybox ){
			Image* image = key.first.loadImage( key.second.c_str() );
			if ( image != 0 ) {
				LoadTextureRGBA( &texture, image->getRGBAPixels(), image->getWidth(), image->getHeight(), false );
				texture.surfaceFlags = image->getSurfaceFlags();
				texture.contentFlags = image->getContentFlags();
				texture.value = image->getValue();
				image->release();
				globalOutputStream() << "Loaded Texture: " << Quoted( key.second ) << '\n';
			}
			else
			{
				globalErrorStream() << "Texture load failed: " << Quoted( key.second ) << '\n';
			}
		}
		else {
			Image *images[6]{};
			/* load in order, so that Q3 cubemap is seamless in openGL, but rotated & flipped; fix misorientation in shader later */
			const char *suffixes[] = { "_ft", "_bk", "_up", "_dn", "_rt", "_lf" };
			for( int i = 0; i < 6; ++i ){
				images[i] = key.first.loadImage( StringStream<64>( key.second, suffixes[i] ) );
			}
			if( std::ranges::all_of( images, std::identity{} ) ){
				// fix non quadratic, varying sizes; cube maps require this
				unsigned int size = 0;
				for( const auto *img : images )
					size = std::max( { size, img->getWidth(), img->getHeight() } );
				gfx::TextureDesc desc;
				desc.width = desc.height = size;
				desc.clamp = true;
				desc.compression = g_texture_globals.compression;
				for( int i = 0; i < 6; ++i ){
					const Image& img = *images[i];
					byte *pix = img.getRGBAPixels();
					if( img.getWidth() != size || img.getHeight() != size ){
						pix = static_cast<byte*>( malloc( size * size * 4 ) );
						R_ResampleTexture( img.getRGBAPixels(), img.getWidth(), img.getHeight(), pix, size, size, 4 );
					}
					desc.faces[i] = pix;
				}
				texture.texture_number = GlobalDraw().createTexture( desc );
				for( int i = 0; i < 6; ++i ){
					if( desc.faces[i] != images[i]->getRGBAPixels() )
						free( const_cast<byte*>( desc.faces[i] ) );
				}

				globalOutputStream() << "Loaded Skybox: " << Quoted( key.second ) << '\n';
			}
			else
			{
				globalErrorStream() << "Skybox load failed: " << Quoted( key.second ) << '\n';
			}

			std::for_each_n( images, std::size( images ), []( Image *img ){ if( img != nullptr ) img->release(); } );
		}
	}
}

void qtexture_unrealise( qtexture_t& texture ){
	if ( texture.texture_number != 0 ) {
		GlobalDraw().destroyTexture( texture.texture_number );
	}
}

class TextureKeyEqualNoCase
{
public:
	bool operator()( const TextureKey& key, const TextureKey& other ) const {
		return key.first == other.first && string_equal_nocase( key.second.c_str(), other.second.c_str() );
	}
};

class TextureKeyHashNoCase
{
public:
	typedef hash_t hash_type;
	hash_t operator()( const TextureKey& key ) const {
		return hash_combine( string_hash_nocase( key.second.c_str() ), pod_hash( key.first ) );
	}
};

#define DEBUG_TEXTURES 0

class TexturesMap final : public TexturesCache
{
	class TextureConstructor
	{
		TexturesMap* m_cache;
	public:
		explicit TextureConstructor( TexturesMap* cache )
			: m_cache( cache ){
		}
		qtexture_t* construct( const TextureKey& key ){
			auto *texture = new qtexture_t( key.first, key.second.c_str() );
			if ( m_cache->realised() ) {
				qtexture_realise( *texture, key );
			}
			return texture;
		}
		void destroy( qtexture_t* texture ){
			if ( m_cache->realised() ) {
				qtexture_unrealise( *texture );
			}
			delete texture;
		}
	};

	typedef HashedCache<TextureKey, qtexture_t, TextureKeyHashNoCase, TextureKeyEqualNoCase, TextureConstructor> qtextures_t;
	qtextures_t m_qtextures;
	TexturesCacheObserver* m_observer;
	std::size_t m_unrealised;

public:
	TexturesMap() : m_qtextures( TextureConstructor( this ) ), m_observer( 0 ), m_unrealised( 1 ){
	}
	typedef qtextures_t::iterator iterator;

	iterator begin(){
		return m_qtextures.begin();
	}
	iterator end(){
		return m_qtextures.end();
	}

	LoadImageCallback defaultLoader() const override {
		return LoadImageCallback( 0, QERApp_LoadImage );
	}
	Image* loadImage( const char* name ) override {
		return defaultLoader().loadImage( name );
	}
	qtexture_t* capture( const char* name ) override {
		return capture( defaultLoader(), name );
	}
	qtexture_t* capture( const LoadImageCallback& loader, const char* name ) override {
#if DEBUG_TEXTURES
		globalOutputStream() << "textures capture: " << Quoted( name ) << '\n';
#endif
		return m_qtextures.capture( TextureKey( loader, name ) ).get();
	}
	void release( qtexture_t* texture ) override {
#if DEBUG_TEXTURES
		globalOutputStream() << "textures release: " << Quoted( texture->name ) << '\n';
#endif
		m_qtextures.release( TextureKey( texture->load, texture->name ) );
	}
	void attach( TexturesCacheObserver& observer ) override {
		ASSERT_MESSAGE( m_observer == 0, "TexturesMap::attach: cannot attach observer" );
		m_observer = &observer;
	}
	void detach( TexturesCacheObserver& observer ) override {
		ASSERT_MESSAGE( m_observer == &observer, "TexturesMap::detach: cannot detach observer" );
		m_observer = 0;
	}
	void realise(){
		if ( --m_unrealised == 0 ) {
			g_texture_globals.bTextureCompressionSupported = false;

			if ( GlobalDraw().supportsCompression( gfx::Compression::Generic ) ) {
				g_texture_globals.bTextureCompressionSupported = true;
				g_texture_globals.m_bOpenGLCompressionSupported = true;
			}

			if ( GlobalDraw().supportsCompression( gfx::Compression::DXT1 ) ) {
				g_texture_globals.bTextureCompressionSupported = true;
				g_texture_globals.m_bS3CompressionSupported = true;
			}

			switch ( g_texture_globals.compression )
			{
			case gfx::Compression::None:
				break;
			case gfx::Compression::Generic:
				if ( !g_texture_globals.m_bOpenGLCompressionSupported ) {
					globalOutputStream() << "OpenGL extension GL_ARB_texture_compression not supported by current graphics drivers\n";
					g_texture_globals.m_nTextureCompressionFormat = TEXTURECOMPRESSION_NONE;
					g_texture_globals.compression = gfx::Compression::None;
				}
				break;
			case gfx::Compression::DXT1:
			case gfx::Compression::DXT3:
			case gfx::Compression::DXT5:
				if ( !g_texture_globals.m_bS3CompressionSupported ) {
					globalOutputStream() << "OpenGL extension GL_EXT_texture_compression_s3tc not supported by current graphics drivers\n";
					if ( g_texture_globals.m_bOpenGLCompressionSupported ) {
						g_texture_globals.m_nTextureCompressionFormat = TEXTURECOMPRESSION_RGBA;
						g_texture_globals.compression = gfx::Compression::Generic;
					}
					else
					{
						g_texture_globals.m_nTextureCompressionFormat = TEXTURECOMPRESSION_NONE;
						g_texture_globals.compression = gfx::Compression::None;
					}
				}
				break;
			}


			for ( auto& tex : m_qtextures )
			{
				if ( !tex.value.empty() ) {
					qtexture_realise( *tex.value, tex.key );
				}
			}
			if ( m_observer != 0 ) {
				m_observer->realise();
			}
		}
	}
	void unrealise(){
		if ( ++m_unrealised == 1 ) {
			if ( m_observer != 0 ) {
				m_observer->unrealise();
			}
			for ( auto& tex : m_qtextures )
			{
				if ( !tex.value.empty() ) {
					qtexture_unrealise( *tex.value );
				}
			}
		}
	}
	bool realised(){
		return m_unrealised == 0;
	}
};

TexturesMap* g_texturesmap;

TexturesCache& GetTexturesCache(){
	return *g_texturesmap;
}


void Textures_Realise(){
	g_texturesmap->realise();
}

void Textures_Unrealise(){
	g_texturesmap->unrealise();
}


Callback<void()> g_texturesModeChangedNotify;

void Textures_setModeChangedNotify( const Callback<void()>& notify ){
	g_texturesModeChangedNotify = notify;
}

void Textures_ModeChanged(){
	if ( g_texturesmap->realised() ) {
		for ( const auto& tex : *g_texturesmap )
		{
			if ( tex.value->texture_number != 0 && !tex.key.first.m_skybox ) {
				GlobalDraw().setFilter( tex.value->texture_number, filter_for_mode( g_texture_mode ), g_TextureAnisotropy );
			}
		}
	}
	g_texturesModeChangedNotify();
}

void Textures_SetMode( ETexturesMode mode ){
	if ( g_texture_mode != mode ) {
		g_texture_mode = mode;

		Textures_ModeChanged();
	}
}

void Textures_SetAnisotropy( bool anisotropy ){
	if ( g_TextureAnisotropy != anisotropy ) {
		g_TextureAnisotropy = anisotropy;

		Textures_ModeChanged();
	}
}

void Textures_setTextureComponents( gfx::Compression compression ){
	if ( g_texture_globals.compression != compression ) {
		Textures_Unrealise();
		g_texture_globals.compression = compression;
		Textures_Realise();
	}
}

void Textures_UpdateTextureCompressionFormat(){
	gfx::Compression compression = gfx::Compression::None;

	switch ( g_texture_globals.m_nTextureCompressionFormat )
	{
	case ( TEXTURECOMPRESSION_NONE ):
		compression = gfx::Compression::None;
		break;
	case ( TEXTURECOMPRESSION_RGBA ):
		compression = gfx::Compression::Generic;
		break;
	case ( TEXTURECOMPRESSION_RGBA_S3TC_DXT1 ):
		compression = gfx::Compression::DXT1;
		break;
	case ( TEXTURECOMPRESSION_RGBA_S3TC_DXT3 ):
		compression = gfx::Compression::DXT3;
		break;
	case ( TEXTURECOMPRESSION_RGBA_S3TC_DXT5 ):
		compression = gfx::Compression::DXT5;
		break;
	}

	Textures_setTextureComponents( compression );
}

void TextureCompressionImport( TextureCompressionFormat& self, int value ){
	if ( !g_texture_globals.m_bOpenGLCompressionSupported
	   && g_texture_globals.m_bS3CompressionSupported
	   && value >= 1 ) {
		++value;
	}
	switch ( value )
	{
	case 0:
		self = TEXTURECOMPRESSION_NONE;
		break;
	case 1:
		self = TEXTURECOMPRESSION_RGBA;
		break;
	case 2:
		self = TEXTURECOMPRESSION_RGBA_S3TC_DXT1;
		break;
	case 3:
		self = TEXTURECOMPRESSION_RGBA_S3TC_DXT3;
		break;
	case 4:
		self = TEXTURECOMPRESSION_RGBA_S3TC_DXT5;
		break;
	}
	Textures_UpdateTextureCompressionFormat();
}
typedef ReferenceCaller<TextureCompressionFormat, void(int), TextureCompressionImport> TextureCompressionImportCaller;

void TextureMiplevelImport( int& self, int value ){
	if ( self != value ) {
		Textures_Unrealise();
		self = value;
		Textures_Realise();
	}
}
typedef ReferenceCaller<int, void(int), TextureMiplevelImport> TextureMiplevelImportCaller;

void TextureGammaImport( float& self, float value ){
	if ( self != value ) {
		Textures_Unrealise();
		self = value;
		Textures_Realise();
	}
}
typedef ReferenceCaller<float, void(float), TextureGammaImport> TextureGammaImportCaller;

void TextureModeImport( ETexturesMode& self, int value ){
	switch ( value )
	{
	case 0:
		Textures_SetMode( eTextures_NEAREST );
		break;
	case 1:
		Textures_SetMode( eTextures_NEAREST_MIPMAP_NEAREST );
		break;
	case 2:
		Textures_SetMode( eTextures_LINEAR );
		break;
	case 3:
		Textures_SetMode( eTextures_NEAREST_MIPMAP_LINEAR );
		break;
	case 4:
		Textures_SetMode( eTextures_LINEAR_MIPMAP_NEAREST );
		break;
	case 5:
		Textures_SetMode( eTextures_LINEAR_MIPMAP_LINEAR );
	}
}
typedef ReferenceCaller<ETexturesMode, void(int), TextureModeImport> TextureModeImportCaller;

void TextureModeExport( ETexturesMode& self, const IntImportCallback& importer ){
	switch ( self )
	{
	case eTextures_NEAREST:
		importer( 0 );
		break;
	case eTextures_NEAREST_MIPMAP_NEAREST:
		importer( 1 );
		break;
	case eTextures_LINEAR:
		importer( 2 );
		break;
	case eTextures_NEAREST_MIPMAP_LINEAR:
		importer( 3 );
		break;
	case eTextures_LINEAR_MIPMAP_NEAREST:
		importer( 4 );
		break;
	case eTextures_LINEAR_MIPMAP_LINEAR:
		importer( 5 );
		break;
	default:
		importer( 4 );
	}
}
typedef ReferenceCaller<ETexturesMode, void(const IntImportCallback&), TextureModeExport> TextureModeExportCaller;

#include <QComboBox>
#include <QEvent>

void Textures_constructPreferences( PreferencesPage& page ){
	{
		const char* percentages[] = { "100%", "50%", "25%", "12.5%", };
		page.appendRadio(
		    "Texture Quality",
		    StringArrayRange( percentages ),
		    TextureMiplevelImportCaller( g_Textures_mipLevel ),
		    IntExportCaller( g_Textures_mipLevel )
		);
	}
	page.appendSpinner(
	    "Texture Gamma",
	    0.0,
	    5.0,
	    FloatImportCallback( TextureGammaImportCaller( g_texture_globals.fGamma ) ),
	    FloatExportCallback( FloatExportCaller( g_texture_globals.fGamma ) )
	);
	{
		const char* texture_mode[] = { "Nearest", "Nearest Mipmap", "Linear", "Bilinear", "Bilinear Mipmap", "Trilinear" };
		page.appendCombo(
		    "Texture Render Mode",
		    StringArrayRange( texture_mode ),
		    IntImportCallback( TextureModeImportCaller( g_texture_mode ) ),
		    IntExportCallback( TextureModeExportCaller( g_texture_mode ) )
		);
	}
	{
		//. note workaround: openGL is initialised after prefs dlg is constructed
		//. solution for now is to defer dependent preference construction
		class Filter : public QObject
		{
			using QObject::QObject;
		protected:
			bool eventFilter( QObject *obj, QEvent *event ) override {
				if( event->type() == QEvent::Polish ) {
					const char* compression_none[] = { "None" };
					const char* compression_opengl[] = { "None", "OpenGL ARB" };
					const char* compression_s3tc[] = { "None", "S3TC DXT1", "S3TC DXT3", "S3TC DXT5" };
					const char* compression_opengl_s3tc[] = { "None", "OpenGL ARB", "S3TC DXT1", "S3TC DXT3", "S3TC DXT5" };
					const StringArrayRange compression(
					    ( g_texture_globals.m_bOpenGLCompressionSupported )
					    ? ( g_texture_globals.m_bS3CompressionSupported )
					      ? StringArrayRange( compression_opengl_s3tc )
					      : StringArrayRange( compression_opengl )
					    : ( g_texture_globals.m_bS3CompressionSupported )
					      ? StringArrayRange( compression_s3tc )
					      : StringArrayRange( compression_none )
					);
					QComboBox *combo = static_cast<QComboBox *>( obj );
					for( const char *c : compression )
						combo->addItem( c );
					obj->removeEventFilter( this );
				}
				return QObject::eventFilter( obj, event ); // standard event processing
			}
		};

		QComboBox *combo = page.appendCombo(
		    "Hardware Texture Compression",
		    StringArrayRange(),
		    TextureCompressionImportCaller( g_texture_globals.m_nTextureCompressionFormat ),
		    IntExportCaller( reinterpret_cast<int&>( g_texture_globals.m_nTextureCompressionFormat ) )
		);
		combo->installEventFilter( new Filter( combo ) );
	}
	page.appendCheckBox( "", "Anisotropy",
	                     FreeCaller<void(bool), Textures_SetAnisotropy>(),
	                     BoolExportCaller( g_TextureAnisotropy ) );
}
void Textures_constructPage( PreferenceGroup& group ){
	PreferencesPage page( group.createPage( "Textures", "Texture Settings" ) );
	Textures_constructPreferences( page );
}
void Textures_registerPreferencesPage(){
	PreferencesDialog_addDisplayPage( makeCallbackF( Textures_constructPage ) );
}

void TextureCompression_importString( const char* string ){
	g_texture_globals.m_nTextureCompressionFormat = static_cast<TextureCompressionFormat>( atoi( string ) );
	Textures_UpdateTextureCompressionFormat();
}
typedef FreeCaller<void(const char*), TextureCompression_importString> TextureCompressionImportStringCaller;


void Textures_Construct(){
	g_texturesmap = new TexturesMap;

	GlobalPreferenceSystem().registerPreference( "TextureCompressionFormat", TextureCompressionImportStringCaller(), IntExportStringCaller( reinterpret_cast<int&>( g_texture_globals.m_nTextureCompressionFormat ) ) );
	GlobalPreferenceSystem().registerPreference( "TextureFiltering", IntImportStringCaller( reinterpret_cast<int&>( g_texture_mode ) ), IntExportStringCaller( reinterpret_cast<int&>( g_texture_mode ) ) );
	GlobalPreferenceSystem().registerPreference( "TextureAnisotropy", BoolImportStringCaller( g_TextureAnisotropy ), BoolExportStringCaller( g_TextureAnisotropy ) );
	GlobalPreferenceSystem().registerPreference( "TextureMipLevel", IntImportStringCaller( g_Textures_mipLevel ), IntExportStringCaller( g_Textures_mipLevel ) );
	GlobalPreferenceSystem().registerPreference( "SI_Gamma", FloatImportStringCaller( g_texture_globals.fGamma ), FloatExportStringCaller( g_texture_globals.fGamma ) );

	Textures_registerPreferencesPage();

	Textures_ModeChanged();
}
void Textures_Destroy(){
	delete g_texturesmap;
}


#include "modulesystem/modulesmap.h"
#include "modulesystem/singletonmodule.h"
#include "modulesystem/moduleregistry.h"
#include "qerplugin.h"

class TexturesDependencies :
	public GlobalRadiantModuleRef,
	public GlobalDrawModuleRef,
	public GlobalPreferenceSystemModuleRef
{
	ImageModulesRef m_image_modules;
public:
	TexturesDependencies() :
		m_image_modules( GlobalRadiant().getRequiredGameDescriptionKeyValue( "texturetypes" ) ){
	}
	ImageModules& getImageModules(){
		return m_image_modules.get();
	}
};

class TexturesAPI
{
	TexturesCache* m_textures;
public:
	typedef TexturesCache Type;
	STRING_CONSTANT( Name, "*" );

	TexturesAPI(){
		Textures_Construct();

		m_textures = &GetTexturesCache();
	}
	~TexturesAPI(){
		Textures_Destroy();
	}
	TexturesCache* getTable(){
		return m_textures;
	}
};

typedef SingletonModule<TexturesAPI, TexturesDependencies> TexturesModule;
typedef Static<TexturesModule> StaticTexturesModule;
StaticRegisterModule staticRegisterTextures( StaticTexturesModule::instance() );

ImageModules& Textures_getImageModules(){
	return StaticTexturesModule::instance().getDependencies().getImageModules();
}
