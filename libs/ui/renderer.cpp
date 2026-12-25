#include "renderer.h"

#include "ui.h"
#include "utf8.h"

#include "resources/FileSearcher.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace ui
{
constexpr uint32_t c_rowAlignment = 256;

bool Renderer::init( gfx::Device& device, const std::string& shaderPath ){
	m_device = &device;
	cFileSearcher searcher( shaderPath );
	const RIProgram::ShaderArtifact shader = RIProgram::loadShaderStage( &searcher, "ui.3d" );
	RIProgram::ModuleStage stages[] = {
		{ RIProgram::PROGRAM_STAGE_VERTEX, shader, "vsMain" },
		{ RIProgram::PROGRAM_STAGE_FRAGMENT, shader, "psMain" },
	};
	m_program.initialize( &device.ri(), stages, {}, "ui" );
	m_sampler = gfx::createSampler( device.ri(), true, false );
	m_atlas = createImage( Atlas::c_size, Atlas::c_size );
	m_atlasView = createView( m_atlas );
	m_atlasDescriptor = RIDescriptor::sampledImage( &device.ri(), &m_atlasView );
	return !m_atlas.isEmpty() && !m_sampler.isEmpty();
}

void Renderer::shutdown(){
	m_device->waitIdle();
	RIDevice& device = m_device->ri();
	for ( auto& [id, texture] : m_textures )
		if ( !texture.texture.isEmpty() ) {
			texture.view.dispose( &device );
			texture.texture.dispose( &device );
		}
	m_textures.clear();
	for ( auto* streams : { m_vertexStreams, m_indexStreams, m_uploadStreams } )
		for ( uint32_t i = 0; i < gfx::c_framesInFlight; ++i )
			if ( streams[i].capacity != 0 ) {
				streams[i].buffer.dispose( &device );
				streams[i].capacity = 0;
			}
	m_atlasView.dispose( &device );
	m_atlas.dispose( &device );
	m_sampler.dispose( &device );
	m_program.dispose( &device );
}

RITexture Renderer::createImage( uint32_t width, uint32_t height ){
	RITextureDesc desc{};
	desc.type = RI_TEXTURE_2D;
	desc.format = RI_FORMAT_RGBA8_UNORM;
	desc.width = width;
	desc.height = height;
	desc.usage = RI_USAGE_SHADER_RESOURCE | RI_USAGE_TRANSFER_DST;
	return RITexture::create( &m_device->ri(), desc );
}

RITextureView Renderer::createView( RITexture& texture ){
	RITextureViewDesc desc{};
	desc.viewType = RI_VIEWTYPE_SHADER_RESOURCE_2D;
	desc.format = texture.format;
	desc.mipNum = desc.layerNum = 1;
	return RITextureView::create( &m_device->ri(), &texture, desc );
}

TextureId Renderer::addTexture( RITextureView& view ){
	Texture& texture = m_textures[m_nextTexture];
	texture.descriptor = RIDescriptor::sampledImage( &m_device->ri(), &view );
	return m_nextTexture++;
}

TextureId Renderer::createTexture( uint32_t width, uint32_t height, const uint8_t* rgba ){
	Texture& texture = m_textures[m_nextTexture];
	texture.texture = createImage( width, height );
	texture.view = createView( texture.texture );
	texture.descriptor = RIDescriptor::sampledImage( &m_device->ri(), &texture.view );
	queueUpload( texture.texture, 0, width, height, rgba, false );
	return m_nextTexture++;
}

void Renderer::removeTexture( TextureId id ){
	const auto found = m_textures.find( id );
	if ( found == m_textures.end() ) {
		return;
	}
	std::erase_if( m_uploads, [&]( const Upload& upload ){ return upload.texture == &found->second.texture; } );
	if ( !found->second.texture.isEmpty() ) {
		m_device->release( [device = &m_device->ri(), texture = found->second.texture, view = found->second.view]() mutable {
			view.dispose( device );
			texture.dispose( device );
		} );
	}
	m_textures.erase( found );
}

void Renderer::queueUpload( RITexture& texture, uint32_t y, uint32_t width, uint32_t height, const uint8_t* rgba, bool initialized ){
	const size_t source = size_t( width ) * 4;
	const size_t pitch = ( source + c_rowAlignment - 1 ) & ~size_t( c_rowAlignment - 1 );
	Upload upload{ &texture, std::vector<uint8_t>( pitch * height ), y, width, height, initialized };
	for ( uint32_t row = 0; row < height; ++row )
		memcpy( &upload.pixels[row * pitch], rgba + row * source, source );
	m_uploads.push_back( std::move( upload ) );
}

RIBuffer& Renderer::write( Stream& stream, uint32_t usage, const void* data, uint64_t size ){
	RIDevice& device = m_device->ri();
	if ( stream.capacity < size ) {
		if ( stream.capacity != 0 ) { // the GPU is done with the buffers of this frame slot
			stream.buffer.dispose( &device );
		}
		stream.capacity = std::max<uint64_t>( size * 2, 65536 );
		stream.buffer = RIBuffer::create( &device, { stream.capacity, usage, RI_MEMORY_HOST_UPLOAD, 0 } );
	}
	memcpy( stream.buffer.mappedAddress, data, size );
	stream.buffer.flushMappedRange( &device, 0, size );
	return stream.buffer;
}

void Renderer::upload( RICmd& cmd ){
	if ( m_uploads.empty() ) {
		return;
	}
	std::vector<uint8_t> staging;
	std::vector<uint64_t> offsets;
	for ( const Upload& upload : m_uploads )
	{
		staging.resize( ( staging.size() + 511 ) & ~size_t( 511 ) );
		offsets.push_back( staging.size() );
		staging.insert( staging.end(), upload.pixels.begin(), upload.pixels.end() );
	}
	RIBuffer& buffer = write( m_uploadStreams[m_device->frameSlot()], RI_BUFFER_USAGE_TRANSFER_SRC, staging.data(), staging.size() );
	for ( size_t i = 0; i < m_uploads.size(); ++i )
	{
		const Upload& upload = m_uploads[i];
		cmd.vk_d3d12_textureBarrier( { upload.texture, uint32_t( upload.initialized ? RI_RESOURCE_STATE_SHADER_RESOURCE : RI_RESOURCE_STATE_UNDEFINED ), RI_RESOURCE_STATE_COPY_DST } );
		RIBufferTextureCopyDesc copy{};
		copy.bufferOffset = offsets[i];
		copy.bytesPerRow = uint32_t( upload.pixels.size() / upload.height );
		copy.bytesPerImage = uint32_t( upload.pixels.size() );
		copy.bufferRowLength = copy.bytesPerRow / 4;
		copy.bufferImageHeight = upload.height;
		copy.y = upload.y;
		copy.width = upload.width;
		copy.height = upload.height;
		copy.depth = 1;
		cmd.copyBufferToTexture( &m_device->ri(), &buffer, upload.texture, copy );
		cmd.vk_d3d12_textureBarrier( { upload.texture, RI_RESOURCE_STATE_COPY_DST, RI_RESOURCE_STATE_SHADER_RESOURCE } );
	}
	m_uploads.clear();
}

static uint32_t pack( Color colour ){
	uint32_t packed;
	static_assert( sizeof( colour ) == sizeof( packed ) );
	memcpy( &packed, &colour, sizeof( packed ) );
	return packed;
}

/// \brief Appends what is visible in \p area, relative to its corner.
void Renderer::buildGeometry( Ui& ui, const Rect& area ){
	const Rect full{ 0, 0, area.w, area.h };
	const size_t firstBatch = m_batches.size(); // of this area
	bool whole = true; // the clip rectangle is unlimited
	Rect clip = full;

	const auto quad = [&]( TextureId texture, float x, float y, float w, float h, float u0, float v0, float u1, float v1, const Color ( &colours )[4] ){
		x -= area.x;
		y -= area.y;
		if ( clip.w <= 0 || clip.h <= 0 || x >= area.w || y >= area.h || x + w <= 0 || y + h <= 0 ) {
			return;
		}
		if ( m_batches.size() == firstBatch || m_batches.back().texture != texture || m_batches.back().x != clip.x || m_batches.back().y != clip.y || m_batches.back().w != clip.w || m_batches.back().h != clip.h ) {
			m_batches.push_back( { texture, clip.x, clip.y, clip.w, clip.h, uint32_t( m_indices.size() ), 0 } );
		}
		const uint32_t base = uint32_t( m_vertices.size() );
		m_vertices.push_back( { x, y, u0, v0, pack( colours[0] ) } );
		m_vertices.push_back( { x + w, y, u1, v0, pack( colours[1] ) } );
		m_vertices.push_back( { x + w, y + h, u1, v1, pack( colours[2] ) } );
		m_vertices.push_back( { x, y + h, u0, v1, pack( colours[3] ) } );
		for ( uint32_t index : { 0, 1, 2, 0, 2, 3 } )
			m_indices.push_back( base + index );
		m_batches.back().indexCount += 6;
	};
	constexpr float texel = 1.f / Atlas::c_size;
	const auto atlasQuad = [&]( const AtlasRegion& region, float x, float y, float w, float h, Color colour ){
		if ( region ) {
			quad( 0, x, y, w, h, region.x * texel, region.y * texel, ( region.x + region.w ) * texel, ( region.y + region.h ) * texel, { colour, colour, colour, colour } );
		}
	};

	mu_Command* command = nullptr;
	while ( mu_next_command( &ui.mu(), &command ) )
	{
		switch ( command->type )
		{
		case MU_COMMAND_CLIP: {
			const Rect r = command->clip.rect;
			const int x = r.x - area.x, y = r.y - area.y;
			const int x0 = std::clamp( x, 0, full.w ), y0 = std::clamp( y, 0, full.h );
			clip = { x0, y0, std::clamp( x + r.w, x0, full.w ) - x0, std::clamp( y + r.h, y0, full.h ) - y0 };
			whole = r.w >= 0x1000000;
			break;
		}
		case MU_COMMAND_RECT: {
			const Rect r = command->rect.rect;
			atlasQuad( ui.atlas().white(), r.x, r.y, r.w, r.h, command->rect.color );
			break;
		}
		case MU_COMMAND_TEXT: {
			if ( clip.w <= 0 || clip.h <= 0 || ( whole && !contains( area, command->text.pos.x, command->text.pos.y ) ) ) { // in another window
				break;
			}
			Font& font = *static_cast<Font*>( command->text.font );
			const std::string_view text = command->text.str;
			float x = command->text.pos.x;
			for ( size_t at = 0; at < text.size(); )
			{
				const Font::Glyph& glyph = font.glyph( utf8::next( text, at ) );
				atlasQuad( glyph.region, std::round( x ) + glyph.left, command->text.pos.y + glyph.top, glyph.region.w, glyph.region.h, command->text.color );
				x += glyph.advance;
			}
			break;
		}
		case c_commandImage: {
			const ImageCommand& image = *reinterpret_cast<ImageCommand*>( command );
			if ( image.texture == 0 ) {
				atlasQuad( image.region, image.rect.x, image.rect.y, image.rect.w, image.rect.h, image.colour );
			}
			else{
				quad( image.texture, image.rect.x, image.rect.y, image.rect.w, image.rect.h, image.uv[0], image.uv[1], image.uv[2], image.uv[3], { image.colour, image.colour, image.colour, image.colour } );
			}
			break;
		}
		case c_commandGradient: {
			const GradientCommand& gradient = *reinterpret_cast<GradientCommand*>( command );
			const AtlasRegion white = ui.atlas().white();
			const float u = ( white.x + 1 ) * texel, v = ( white.y + 1 ) * texel;
			quad( 0, gradient.rect.x, gradient.rect.y, gradient.rect.w, gradient.rect.h, u, v, u, v, gradient.colours );
			break;
		}
		}
	}
}

void Renderer::render( RICmd& cmd, std::span<const Output> outputs, Ui& ui ){
	RIDevice& device = m_device->ri();
	m_vertices.clear();
	m_indices.clear();
	m_batches.clear();
	std::vector<size_t> ends; // of the batches of each output
	for ( const Output& output : outputs )
	{
		if ( output.target.texture != nullptr ) {
			buildGeometry( ui, output.area ); // adds missing glyphs to the atlas
		}
		ends.push_back( m_batches.size() );
	}
	int begin, end;
	if ( ui.atlas().takeDirtyRows( begin, end ) ) {
		queueUpload( m_atlas, begin, Atlas::c_size, end - begin, ui.atlas().row( begin ), m_atlasInitialized );
		m_atlasInitialized = true;
	}
	upload( cmd );

	const uint32_t slot = m_device->frameSlot();
	RIBuffer* vertexBuffer{};
	RIBuffer* indexBuffer{};
	if ( !m_batches.empty() ) {
		vertexBuffer = &write( m_vertexStreams[slot], RI_BUFFER_USAGE_VERTEX_BUFFER, m_vertices.data(), m_vertices.size() * sizeof( Vertex ) );
		indexBuffer = &write( m_indexStreams[slot], RI_BUFFER_USAGE_INDEX_BUFFER, m_indices.data(), m_indices.size() * sizeof( uint32_t ) );
	}

	RIGraphicsPipelineDesc pipeline{};
	pipeline.vertexInput.bindingCount = 1;
	pipeline.vertexInput.bindings[0] = { 0, sizeof( Vertex ), RI_VERTEX_INPUT_RATE_VERTEX };
	pipeline.vertexInput.attributeCount = 3;
	pipeline.vertexInput.attributes[0] = { 0, 0, RI_FORMAT_RG32_SFLOAT, offsetof( Vertex, x ) };
	pipeline.vertexInput.attributes[1] = { 1, 0, RI_FORMAT_RG32_SFLOAT, offsetof( Vertex, u ) };
	pipeline.vertexInput.attributes[2] = { 2, 0, RI_FORMAT_RGBA8_UNORM, offsetof( Vertex, colour ) };
	pipeline.blendCount = 1;
	pipeline.blend[0].blendEnable = true;
	pipeline.blend[0].srcColor = RI_BLEND_SRC_ALPHA;
	pipeline.blend[0].dstColor = RI_BLEND_ONE_MINUS_SRC_ALPHA;
	pipeline.blend[0].srcAlpha = RI_BLEND_ONE;
	pipeline.blend[0].dstAlpha = RI_BLEND_ONE_MINUS_SRC_ALPHA;
	pipeline.renderTarget.colorCount = 1;

	for ( size_t i = 0; i < outputs.size(); ++i )
	{
		const gfx::Target& target = outputs[i].target;
		const std::span<const Batch> batches( m_batches.begin() + ( i == 0 ? 0 : ends[i - 1] ), m_batches.begin() + ends[i] );
		if ( target.texture == nullptr ) {
			continue;
		}
		pipeline.renderTarget.colorFormats[0] = target.format;
		gfx::renderPass( device, cmd, target, { 0, 0, 0, 1 }, [&]{
			if ( batches.empty() ) {
				return;
			}
			m_program.bindPipeline( &device, &cmd, HASH_INITIAL_VALUE, "ui", pipeline );
			const float scale[2] = { 2.f / outputs[i].area.w, 2.f / outputs[i].area.h };
			cmd.vk_d3d12_setPushConstants( &device, m_program, 0, sizeof( scale ), scale );
			cmd.bindVertexBuffers<1>( 0, 1, &vertexBuffer );
			cmd.bindIndexBuffer( &device, indexBuffer, 0, RI_INDEX_TYPE_32 );
			TextureId bound = ~0u;
			for ( const Batch& batch : batches )
			{
				if ( batch.texture != bound ) {
					const auto found = m_textures.find( batch.texture );
					if ( batch.texture != 0 && found == m_textures.end() ) {
						continue;
					}
					RIProgram::DescriptorBinding bindings[] = {
						RIProgram::DescriptorBinding( "colourSampler", RIDescriptor::sampler( &device, &m_sampler ) ),
						RIProgram::DescriptorBinding( "colourMap", batch.texture == 0 ? m_atlasDescriptor : found->second.descriptor ),
					};
					m_program.bindDescriptors( &device, &cmd, m_device->frameIndex(), bindings, std::size( bindings ) );
					bound = batch.texture;
				}
				RIRect scissor;
				scissor.x = batch.x;
				scissor.y = batch.y;
				scissor.width = batch.w;
				scissor.height = batch.h;
				cmd.setScissor( &device, scissor );
				cmd.drawIndexed( &device, batch.indexCount, 1, batch.firstIndex, 0, 0 );
			}
		} );
	}
}
}
