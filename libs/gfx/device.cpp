#include "device.h"

#include "stream/textstream.h"
#include "itextstream.h"

#include <algorithm>
#include <cstring>

namespace gfx
{
bool Device::init( const char* applicationName ){
	RIBackendInit backend{};
	backend.applicationName = applicationName;
#if ( DEVICE_IMPL_MTL )
	backend.api = RI_DEVICE_API_MTL;
#else
	backend.api = RI_DEVICE_API_VK;
#endif
	if ( InitRIRenderer( &backend ) != RI_SUCCESS ) {
		return false;
	}
	uint32_t count = 0;
	if ( EnumerateRIAdapters( nullptr, &count ) != RI_SUCCESS || count == 0 ) {
		return false;
	}
	std::vector<RIPhysicalAdapter> adapters( count );
	if ( EnumerateRIAdapters( adapters.data(), &count ) != RI_SUCCESS ) {
		return false;
	}
	const auto best = std::max_element( adapters.begin(), adapters.end(), []( const RIPhysicalAdapter& a, const RIPhysicalAdapter& b ){
		return a.type < b.type;
	} );
	RIDeviceDesc desc{};
	desc.physicalAdapter = &*best;
	if ( m_device.init( &desc ) != RI_SUCCESS ) {
		return false;
	}
	m_timeline.init( &m_device );
	for ( Frame& frame : m_frames )
	{
		frame.pool.init( &m_device, &m_device.queues[RI_QUEUE_GRAPHICS] );
		frame.cmd.init( &m_device, &frame.pool );
	}
	return true;
}

void Device::shutdown(){
	waitIdle();
	runReleases( true );
	for ( Frame& frame : m_frames )
	{
		frame.cmd.dispose( &m_device );
		frame.pool.dispose( &m_device );
	}
	m_timeline.dispose( &m_device );
	m_device.dispose();
	ShutdownRIRenderer();
}

void Device::waitIdle(){
	m_device.queues[RI_QUEUE_GRAPHICS].waitIdle( &m_device );
}

static RISwapchainDesc swapchainDesc( RIDevice& device, uint32_t width, uint32_t height ){
	RISwapchainDesc desc{};
	desc.format = RI_SWAPCHAIN_BT709_G22_8BIT;
	desc.requestImageCount = 3;
	desc.queue = &device.queues[RI_QUEUE_GRAPHICS];
	desc.width = width;
	desc.height = height;
	desc.vsync = true;
	return desc;
}

bool Device::createSurface( Surface& surface, const RIWindowHandle& window, uint32_t width, uint32_t height ){
	RISwapchainDesc desc = swapchainDesc( m_device, width, height );
	desc.source = window;
	surface.m_swapchain = RISwapchain::create( &m_device, desc );
	return surface.m_swapchain.IsValid();
}

void Device::destroySurface( Surface& surface ){
	if ( !surface.m_swapchain.isEmpty() ) {
		waitIdle();
		surface.m_swapchain.dispose( &m_device );
		surface.m_swapchain = {};
	}
}

bool Device::resize( Surface& surface, uint32_t width, uint32_t height ){
	RISwapchain& m_swapchain = surface.m_swapchain;
	if ( width == 0 || height == 0 || m_swapchain.isEmpty() ) {
		return false;
	}
	if ( m_swapchain.width == width && m_swapchain.height == height ) {
		return true;
	}
	waitIdle();
	RISwapchain old = m_swapchain;
	RISwapchainDesc desc = swapchainDesc( m_device, width, height );
	desc.source = &old;
	m_swapchain = RISwapchain::create( &m_device, desc );
	old.dispose( &m_device );
	return m_swapchain.IsValid();
}

void Device::release( std::function<void()> release ){
	m_releases.push_back( { m_timeline.pending() + ( m_recording ? 1 : 0 ), std::move( release ) } );
}

void Device::runReleases( bool all ){
	const uint64_t completed = all ? UINT64_MAX : m_timeline.completed( &m_device );
	std::vector<Release> ready;
	std::erase_if( m_releases, [&]( Release& item ){
		if ( item.value > completed ) {
			return false;
		}
		ready.push_back( std::move( item ) );
		return true;
	} );
	for ( Release& item : ready )
		item.release();
}

RICmd& Device::beginFrame(){
	++m_frameIndex;
	Frame& frame = m_frames[frameSlot()];
	if ( frame.value != 0 ) {
		m_timeline.wait( &m_device, frame.value );
	}
	runReleases( false );
	frame.pool.reset( &m_device );
	frame.cmd.begin( &m_device );
	m_recording = true;
	return frame.cmd;
}

void Device::endFrame(){
	Frame& frame = m_frames[frameSlot()];
	frame.cmd.end( &m_device );
	m_recording = false;
	frame.value = m_timeline.next();
	RICmd* const cmds[] = { &frame.cmd };
	const RITimelineOp signal{ &m_timeline, frame.value, 0 };
	RISubmitDesc submit{};
	submit.cmds = cmds;
	submit.cmdCount = 1;
	submit.signals = &signal;
	submit.signalCount = 1;
	if ( m_device.queues[RI_QUEUE_GRAPHICS].submit( &m_device, submit ) != RI_SUCCESS ) {
		globalErrorStream() << "gfx: frame submission failed\n";
	}
}

bool Device::present( std::span<Surface* const> surfaces, const std::function<void( RICmd&, std::span<const Target> )>& record ){
	std::vector<Target> targets;
	bool any = false, all = true;
	for ( Surface* surface : surfaces )
	{
		RISwapchain& swapchain = surface->m_swapchain;
		uint32_t index = 0;
		const RISwapchainStatus_e status = RISwapchainAcquireNextTexture( &m_device, &swapchain, &index );
		if ( status == RI_SWAPCHAIN_STATUS_OK || status == RI_SWAPCHAIN_STATUS_SUBOPTIMAL ) {
			targets.push_back( { &swapchain.textures[index], swapchain.textureView( index ), swapchain.width, swapchain.height, RI_Format_e( swapchain.format ) } );
			any = true;
		}
		else{
			targets.push_back( {} );
			all = false;
		}
	}
	if ( !any ) {
		return false;
	}
	RICmd& cmd = beginFrame();
	for ( const Target& target : targets )
		if ( target.texture != nullptr ) {
			cmd.vk_d3d12_textureBarrier( { target.texture, RI_RESOURCE_STATE_UNDEFINED, RI_RESOURCE_STATE_RENDER_TARGET } );
		}
	record( cmd, targets );
	for ( const Target& target : targets )
		if ( target.texture != nullptr ) {
			cmd.vk_d3d12_textureBarrier( { target.texture, RI_RESOURCE_STATE_RENDER_TARGET, RI_RESOURCE_STATE_PRESENT } );
		}
	endFrame();
	for ( size_t i = 0; i < targets.size(); ++i )
		if ( targets[i].texture != nullptr && RISwapchainPresent( &m_device, &surfaces[i]->m_swapchain ) == RI_SWAPCHAIN_STATUS_OUT_OF_DATE ) {
			all = false;
		}
	return all;
}

RIBuffer Device::copyToBuffer( RICmd& cmd, RITexture& texture, uint32_t width, uint32_t height ){
	const uint32_t rowTexels = ( width + 63 ) & ~63u;
	RIBuffer buffer = RIBuffer::create( &m_device, { uint64_t( rowTexels ) * 4 * height, RI_BUFFER_USAGE_TRANSFER_DST, RI_MEMORY_HOST_READBACK, 0 } );
	RIBufferTextureCopyDesc copy{};
	copy.bufferRowLength = rowTexels;
	copy.bufferImageHeight = height;
	copy.bytesPerRow = rowTexels * 4;
	copy.bytesPerImage = copy.bytesPerRow * height;
	copy.width = width;
	copy.height = height;
	copy.depth = 1;
	cmd.copyTextureToBuffer( &m_device, &texture, &buffer, copy );
	return buffer;
}

std::vector<uint8_t> Device::takePixels( RIBuffer& buffer, uint32_t width, uint32_t height ){
	buffer.invalidateMappedRange( &m_device, 0, 0 );
	std::vector<uint8_t> pixels( size_t( width ) * height * 4 );
	const size_t pitch = size_t( ( width + 63 ) & ~63u ) * 4;
	for ( uint32_t y = 0; y < height; ++y )
		memcpy( &pixels[size_t( y ) * width * 4], static_cast<const uint8_t*>( buffer.mappedAddress ) + y * pitch, size_t( width ) * 4 );
	buffer.dispose( &m_device );
	return pixels;
}

std::vector<uint8_t> Device::capture( uint32_t width, uint32_t height, const std::function<void( RICmd&, const Target& )>& record ){
	RITextureDesc textureDesc{};
	textureDesc.type = RI_TEXTURE_2D;
	textureDesc.format = RI_FORMAT_RGBA8_UNORM;
	textureDesc.width = width;
	textureDesc.height = height;
	textureDesc.usage = RI_USAGE_COLOR_ATTACHMENT | RI_USAGE_TRANSFER_SRC;
	RITexture texture = RITexture::create( &m_device, textureDesc );
	RITextureViewDesc viewDesc{};
	viewDesc.viewType = RI_VIEWTYPE_COLOR_ATTACHMENT;
	viewDesc.format = textureDesc.format;
	viewDesc.mipNum = viewDesc.layerNum = 1;
	RITextureView view = RITextureView::create( &m_device, &texture, viewDesc );

	RICmd& cmd = beginFrame();
	cmd.vk_d3d12_textureBarrier( { &texture, RI_RESOURCE_STATE_UNDEFINED, RI_RESOURCE_STATE_RENDER_TARGET } );
	record( cmd, { &texture, &view, width, height, RI_FORMAT_RGBA8_UNORM } );
	cmd.vk_d3d12_textureBarrier( { &texture, RI_RESOURCE_STATE_RENDER_TARGET, RI_RESOURCE_STATE_COPY_SRC } );
	RIBuffer buffer = copyToBuffer( cmd, texture, width, height );
	endFrame();
	waitIdle();

	std::vector<uint8_t> pixels = takePixels( buffer, width, height );
	view.dispose( &m_device );
	texture.dispose( &m_device );
	return pixels;
}

std::vector<uint8_t> Device::read( uint32_t width, uint32_t height, const std::function<RITexture&( RICmd& )>& record, double* gpuMilliseconds ){
	RICmd& cmd = beginFrame();
	RITexture& texture = record( cmd );
	cmd.vk_d3d12_textureBarrier( { &texture, RI_RESOURCE_STATE_SHADER_RESOURCE, RI_RESOURCE_STATE_COPY_SRC } );
	RIBuffer buffer = copyToBuffer( cmd, texture, width, height );
	cmd.vk_d3d12_textureBarrier( { &texture, RI_RESOURCE_STATE_COPY_SRC, RI_RESOURCE_STATE_SHADER_RESOURCE } );
	if ( gpuMilliseconds != nullptr ) {
		*gpuMilliseconds = 0;
	}
#if ( DEVICE_IMPL_MTL )
	const bool timed = gpuMilliseconds != nullptr && RIIsTargetSelected( RI_DEVICE_API_MTL );
	const mtlc_command_buffer commands = cmd.mtl.cmdBuffer;
	if ( timed ) {
		mtlc_command_buffer_retain( commands );
	}
#endif
	endFrame();
	waitIdle();
#if ( DEVICE_IMPL_MTL )
	if ( timed ) {
		*gpuMilliseconds = ( mtlc_command_buffer_gpu_end_time( commands ) - mtlc_command_buffer_gpu_start_time( commands ) ) * 1000;
		mtlc_command_buffer_release( commands );
	}
#endif
	return takePixels( buffer, width, height );
}

void renderPass( RIDevice& device, RICmd& cmd, const Target& target, const float ( &clearColour )[4], const std::function<void()>& draw ){
	RIRenderingAttachment colour{};
	colour.view = *target.view;
	colour.loadOp = RI_ATTACHMENT_LOAD_OP_CLEAR;
	colour.storeOp = RI_ATTACHMENT_STORE_OP_STORE;
	std::copy_n( clearColour, 4, colour.clearValue.color );
	RIBeginRenderingDesc desc{};
	desc.renderArea.width = target.width;
	desc.renderArea.height = target.height;
	desc.colorCount = 1;
	desc.colors = &colour;
	cmd.vk_d3d12_beginRendering( &device, desc );
	cmd.mtl_beginRecording( &device, desc );
	RIViewport viewport{};
	viewport.y = float( target.height );
	viewport.width = float( target.width );
	viewport.height = -float( target.height );
	viewport.depthMax = 1;
	cmd.setViewport( &device, viewport );
	cmd.setScissor( &device, desc.renderArea );
	draw();
	cmd.mtl_endRecording( &device );
	cmd.vk_d3d12_endRendering( &device );
}

RISampler createSampler( RIDevice& device, const SamplerDesc& desc ){
	RISampler sampler;
	sampler.cookie = hash_random();
	constexpr uint32_t c_anisotropy = 16;
#if ( DEVICE_IMPL_MTL )
	if ( RIIsTargetSelected( RI_DEVICE_API_MTL ) ) {
		const auto address = desc.repeat ? MTLC_SAMPLER_ADDRESS_MODE_REPEAT : MTLC_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		const auto filter = desc.linear ? MTLC_SAMPLER_MIN_MAG_FILTER_LINEAR : MTLC_SAMPLER_MIN_MAG_FILTER_NEAREST;
		mtlc_sampler_descriptor info = mtlc_sampler_descriptor_init();
		mtlc_sampler_descriptor_set_address_mode_s( info, address );
		mtlc_sampler_descriptor_set_address_mode_t( info, address );
		mtlc_sampler_descriptor_set_address_mode_r( info, address );
		mtlc_sampler_descriptor_set_min_filter( info, filter );
		mtlc_sampler_descriptor_set_mag_filter( info, filter );
		mtlc_sampler_descriptor_set_mip_filter( info, desc.mipmaps == SamplerDesc::NoMipmaps ? MTLC_SAMPLER_MIP_FILTER_NOT_MIPMAPPED
		                                              : desc.mipmaps == SamplerDesc::NearestMipmap ? MTLC_SAMPLER_MIP_FILTER_NEAREST : MTLC_SAMPLER_MIP_FILTER_LINEAR );
		mtlc_sampler_descriptor_set_max_anisotropy( info, desc.anisotropic ? c_anisotropy : 1 );
		sampler.mtl.sampler = mtlc_device_new_sampler_state( device.mtl.device, info );
		mtlc_sampler_descriptor_release( info );
	}
#endif
#if ( DEVICE_IMPL_VULKAN )
	if ( RIIsTargetSelected( RI_DEVICE_API_VK ) ) {
		VkSamplerCreateInfo info = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
		info.magFilter = info.minFilter = desc.linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
		info.mipmapMode = desc.mipmaps == SamplerDesc::LinearMipmaps ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
		info.maxLod = desc.mipmaps == SamplerDesc::NoMipmaps ? 0 : VK_LOD_CLAMP_NONE;
		info.anisotropyEnable = desc.anisotropic && device.physicalAdapter.samplerAnisotropyMax > 1;
		info.maxAnisotropy = std::min( float( c_anisotropy ), device.physicalAdapter.samplerAnisotropyMax );
		info.addressModeU = info.addressModeV = info.addressModeW = desc.repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		vkCreateSampler( device.vk.device, &info, nullptr, &sampler.vk.sampler );
	}
#endif
	return sampler;
}

RISampler createSampler( RIDevice& device, bool linear, bool repeat ){
	SamplerDesc desc;
	desc.linear = linear;
	desc.repeat = repeat;
	return createSampler( device, desc );
}
}
