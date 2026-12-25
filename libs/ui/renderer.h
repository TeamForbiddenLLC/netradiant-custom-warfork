#pragma once

/// \file
/// \brief Draws the command list of a Ui with RI.

#include "gfx/device.h"
#include "microui/microui.h"
#include "graphics/RIProgram.h"

#include <map>
#include <span>
#include <string>

namespace ui
{
class Ui;
using Rect = mu_Rect;
typedef uint32_t TextureId; // 0 is none

class Renderer
{
public:
	/// \param shaderPath directory of compiled shaders, with trailing slash
	bool init( gfx::Device& device, const std::string& shaderPath );
	void shutdown();

	/// \brief Image that shows a part of the interface.
	struct Output
	{
		gfx::Target target; ///< nothing is drawn if its texture is null
		Rect area; ///< in the coordinates of the interface
	};
	/// \brief Must be called with the targets in render target state and outside of a render pass. Only once in a frame.
	void render( RICmd& cmd, std::span<const Output> outputs, Ui& ui );

	/// \brief Makes a texture usable in the UI. It has to stay alive until it is removed.
	TextureId addTexture( RITextureView& view );
	/// \brief Creates a texture from pixels, which is owned by the renderer.
	TextureId createTexture( uint32_t width, uint32_t height, const uint8_t* rgba );
	/// \brief The GPU may use the texture until gfx::Device::release() callbacks run.
	void removeTexture( TextureId id );

private:
	struct Vertex
	{
		float x, y, u, v;
		uint32_t colour;
	};
	struct Batch
	{
		TextureId texture;
		int x, y, w, h;
		uint32_t firstIndex, indexCount;
	};
	struct Texture
	{
		RIDescriptor descriptor;
		RITexture texture; // empty if not owned
		RITextureView view;
	};
	struct Stream
	{
		RIBuffer buffer;
		uint64_t capacity{};
	};
	struct Upload
	{
		RITexture* texture;
		std::vector<uint8_t> pixels; // rows are padded to c_rowAlignment
		uint32_t y, width, height;
		bool initialized;
	};

	void buildGeometry( Ui& ui, const Rect& area );
	void upload( RICmd& cmd );
	RIBuffer& write( Stream& stream, uint32_t usage, const void* data, uint64_t size );
	RITexture createImage( uint32_t width, uint32_t height );
	RITextureView createView( RITexture& texture );
	void queueUpload( RITexture& texture, uint32_t y, uint32_t width, uint32_t height, const uint8_t* rgba, bool initialized );

	gfx::Device* m_device{};
	RIProgram m_program;
	RISampler m_sampler;
	RITexture m_atlas;
	RITextureView m_atlasView;
	bool m_atlasInitialized{};
	RIDescriptor m_atlasDescriptor;
	std::map<TextureId, Texture> m_textures;
	TextureId m_nextTexture = 1;
	std::vector<Upload> m_uploads;
	std::vector<Vertex> m_vertices;
	std::vector<uint32_t> m_indices;
	std::vector<Batch> m_batches;
	Stream m_vertexStreams[gfx::c_framesInFlight], m_indexStreams[gfx::c_framesInFlight], m_uploadStreams[gfx::c_framesInFlight];
};
}
