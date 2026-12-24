/// \file
/// \brief RI smoke test: renders a triangle offscreen, reads it back and checks pixels.
/// Usage: ri-smoke <directory of compiled shaders, with trailing slash>

#include "graphics/RITypes.h"
#include "graphics/RIRenderer.h"
#include "graphics/RIProgram.h"
#include "resources/FileSearcher.h"

#include "itextstream.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

namespace
{
class StdioOutputStream : public TextOutputStream
{
	FILE* m_file;
public:
	explicit StdioOutputStream( FILE* file ) : m_file( file ){
	}
	std::size_t write( const char* buffer, std::size_t length ) override {
		return fwrite( buffer, 1, length, m_file );
	}
};

void require( bool condition, const char* what ){
	if ( !condition ) {
		fprintf( stderr, "FAILED: %s\n", what );
		exit( 1 );
	}
}

struct Vertex
{
	float position[2];
	float colour[4];
};

struct PushConstants
{
	float offset[2];
	float scale[2];
};

constexpr uint32_t c_size = 64;
constexpr uint32_t c_bytesPerRow = c_size * 4;
static_assert( c_bytesPerRow % 256 == 0 );

struct Pixel
{
	uint8_t r, g, b, a;
	bool operator==( const Pixel& other ) const = default;
};
}

int main( int argc, char* argv[] ){
	require( argc == 2, "expected the shader directory as the only argument" );

	StdioOutputStream out( stdout ), err( stderr );
	GlobalOutputStream::instance().setOutputStream( out );
	GlobalWarningStream::instance().setOutputStream( err );
	GlobalErrorStream::instance().setOutputStream( err );

	// device
	RIBackendInit backend{};
	backend.applicationName = "ri-smoke";
#if ( DEVICE_IMPL_MTL )
	backend.api = RI_DEVICE_API_MTL;
#else
	backend.api = RI_DEVICE_API_VK;
	backend.vk.enableValidationLayer = 1;
#endif
	require( InitRIRenderer( &backend ) == RI_SUCCESS, "InitRIRenderer" );

	uint32_t adapterCount = 0;
	require( EnumerateRIAdapters( nullptr, &adapterCount ) == RI_SUCCESS && adapterCount != 0, "adapter enumeration" );
	std::vector<RIPhysicalAdapter> adapters( adapterCount );
	require( EnumerateRIAdapters( adapters.data(), &adapterCount ) == RI_SUCCESS, "adapter enumeration" );
	printf( "adapter: %s\n", adapters[0].name );

	RIDeviceDesc deviceDesc{};
	deviceDesc.physicalAdapter = &adapters[0];
	RIDevice device;
	require( device.init( &deviceDesc ) == RI_SUCCESS && RIDeviceIsValid( &device ), "device creation" );

	// resources
	RITextureDesc targetDesc{};
	targetDesc.type = RI_TEXTURE_2D;
	targetDesc.format = RI_FORMAT_RGBA8_UNORM;
	targetDesc.width = targetDesc.height = c_size;
	targetDesc.usage = RI_USAGE_COLOR_ATTACHMENT | RI_USAGE_TRANSFER_SRC;
	RITexture target = RITexture::create( &device, targetDesc );
	require( !target.isEmpty(), "render target creation" );

	RITextureViewDesc viewDesc{};
	viewDesc.viewType = RI_VIEWTYPE_COLOR_ATTACHMENT;
	viewDesc.format = RI_FORMAT_RGBA8_UNORM;
	viewDesc.mipNum = viewDesc.layerNum = 1;
	RITextureView targetView = RITextureView::create( &device, &target, viewDesc );
	require( !targetView.isEmpty(), "render target view creation" );

	// covers the upper left half after the push constant transform
	const Vertex vertices[] = {
		{ { 0, 0 }, { 1, 0, 0, 1 } },
		{ { 1, 1 }, { 1, 0, 0, 1 } },
		{ { 0, 1 }, { 1, 0, 0, 1 } },
	};
	RIBuffer vertexBuffer = RIBuffer::create( &device, { sizeof( vertices ), RI_BUFFER_USAGE_VERTEX_BUFFER, RI_MEMORY_HOST_UPLOAD, 0 } );
	require( vertexBuffer.mappedAddress != nullptr, "vertex buffer creation" );
	memcpy( vertexBuffer.mappedAddress, vertices, sizeof( vertices ) );
	vertexBuffer.flushMappedRange( &device, 0, sizeof( vertices ) );

	RIBuffer readback = RIBuffer::create( &device, { c_bytesPerRow * c_size, RI_BUFFER_USAGE_TRANSFER_DST, RI_MEMORY_HOST_READBACK, 0 } );
	require( readback.mappedAddress != nullptr, "readback buffer creation" );

	// program
	cFileSearcher searcher( argv[1] );
	const RIProgram::ShaderArtifact shader = RIProgram::loadShaderStage( &searcher, "smoke.3d" );
	RIProgram::ModuleStage stages[] = {
		{ RIProgram::PROGRAM_STAGE_VERTEX, shader, "vsMain" },
		{ RIProgram::PROGRAM_STAGE_FRAGMENT, shader, "psMain" },
	};
	RIProgram program;
	program.initialize( &device, stages, {}, "smoke" );

	RIGraphicsPipelineDesc pipeline{};
	pipeline.vertexInput.bindingCount = 1;
	pipeline.vertexInput.bindings[0] = { 0, sizeof( Vertex ), RI_VERTEX_INPUT_RATE_VERTEX };
	pipeline.vertexInput.attributeCount = 2;
	pipeline.vertexInput.attributes[0] = { 0, 0, RI_FORMAT_RG32_SFLOAT, offsetof( Vertex, position ) };
	pipeline.vertexInput.attributes[1] = { 1, 0, RI_FORMAT_RGBA32_SFLOAT, offsetof( Vertex, colour ) };
	pipeline.blendCount = 1;
	pipeline.renderTarget.colorCount = 1;
	pipeline.renderTarget.colorFormats[0] = RI_FORMAT_RGBA8_UNORM;

	// record
	RIQueue& queue = device.queues[RI_QUEUE_GRAPHICS];
	RIPool pool;
	pool.init( &device, &queue );
	RICmd cmd;
	cmd.init( &device, &pool );
	cmd.begin( &device );

	cmd.vk_d3d12_textureBarrier( { &target, RI_RESOURCE_STATE_UNDEFINED, RI_RESOURCE_STATE_RENDER_TARGET } );

	RIRenderingAttachment colour{};
	colour.view = targetView;
	colour.loadOp = RI_ATTACHMENT_LOAD_OP_CLEAR;
	colour.storeOp = RI_ATTACHMENT_STORE_OP_STORE;
	colour.clearValue.color[2] = 1;
	colour.clearValue.color[3] = 1;
	RIBeginRenderingDesc rendering{};
	rendering.renderArea.width = rendering.renderArea.height = c_size;
	rendering.colorCount = 1;
	rendering.colors = &colour;
	cmd.vk_d3d12_beginRendering( &device, rendering );
	cmd.mtl_beginRecording( &device, rendering );

	RIViewport viewport{};
	viewport.y = c_size;
	viewport.width = c_size;
	viewport.height = -float( c_size );
	viewport.depthMax = 1;
	cmd.setViewport( &device, viewport );
	cmd.setScissor( &device, rendering.renderArea );

	program.bindPipeline( &device, &cmd, HASH_INITIAL_VALUE, "smoke", pipeline );
	const PushConstants push = { { -1, -1 }, { 2, 2 } };
	cmd.vk_d3d12_setPushConstants( &device, program, 0, sizeof( push ), &push );
	RIBuffer* const vertexBuffers[] = { &vertexBuffer };
	cmd.bindVertexBuffers<1>( 0, 1, vertexBuffers );
	cmd.draw( &device, 3, 1, 0, 0 );

	cmd.mtl_endRecording( &device );
	cmd.vk_d3d12_endRendering( &device );

	cmd.vk_d3d12_textureBarrier( { &target, RI_RESOURCE_STATE_RENDER_TARGET, RI_RESOURCE_STATE_COPY_SRC } );
	RIBufferTextureCopyDesc copy{};
	copy.bufferRowLength = copy.bufferImageHeight = c_size;
	copy.bytesPerRow = c_bytesPerRow;
	copy.bytesPerImage = c_bytesPerRow * c_size;
	copy.width = copy.height = c_size;
	copy.depth = 1;
	cmd.copyTextureToBuffer( &device, &target, &readback, copy );
	cmd.end( &device );

	RICmd* const cmds[] = { &cmd };
	RISubmitDesc submit{};
	submit.cmds = cmds;
	submit.cmdCount = 1;
	require( queue.submit( &device, submit ) == RI_SUCCESS, "submit" );
	queue.waitIdle( &device );
	readback.invalidateMappedRange( &device, 0, 0 );

	// check: row 0 is the top of the image
	const Pixel* pixels = static_cast<const Pixel*>( readback.mappedAddress );
	const auto at = [pixels]( uint32_t x, uint32_t y ){ return pixels[y * c_size + x]; };
	const Pixel red{ 255, 0, 0, 255 }, blue{ 0, 0, 255, 255 };
	require( at( 8, 8 ) == red, "top left is the triangle" );
	require( at( 24, 8 ) == red, "top middle is the triangle" );
	require( at( 56, 56 ) == blue, "bottom right is the clear colour" );
	require( at( 40, 56 ) == blue, "bottom middle is the clear colour" );

	program.dispose( &device );
	cmd.dispose( &device );
	pool.dispose( &device );
	readback.dispose( &device );
	vertexBuffer.dispose( &device );
	targetView.dispose( &device );
	target.dispose( &device );
	device.dispose();
	ShutdownRIRenderer();

	puts( "ri-smoke passed" );
	return 0;
}
