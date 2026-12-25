#pragma once

/// \file
/// \brief RI device, window swapchain and frame recording.

#include "graphics/RITypes.h"
#include "graphics/RIRenderer.h"
#include "graphics/RITimeline.h"
#include "graphics/RISwapchain.h"

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace gfx
{
constexpr uint32_t c_framesInFlight = 2;

/// \brief Where a frame is drawn to.
struct Target
{
	RITexture* texture{};
	RITextureView* view{};
	uint32_t width{};
	uint32_t height{};
	RI_Format_e format{};
};

/// \brief System window that frames are presented to.
class Surface
{
	friend class Device;
	RISwapchain m_swapchain;
public:
	bool isEmpty() const {
		return m_swapchain.isEmpty();
	}
};

class Device
{
public:
	/// \return false if there is no usable GPU
	bool init( const char* applicationName );
	void shutdown();

	/// \brief Creates the swapchain of \p surface. It has to be destroyed before the window and the device.
	bool createSurface( Surface& surface, const RIWindowHandle& window, uint32_t width, uint32_t height );
	bool resize( Surface& surface, uint32_t width, uint32_t height );
	void destroySurface( Surface& surface );

	/// \brief Records one frame into the next images of all \p surfaces and presents them.
	/// \param record gets a target for each surface; its texture is null if no image was available
	/// \return false if an image was not available: try again later.
	bool present( std::span<Surface* const> surfaces, const std::function<void( RICmd&, std::span<const Target> )>& record );
	/// \brief Records \p record into an offscreen image and returns its pixels as RGBA8.
	std::vector<uint8_t> capture( uint32_t width, uint32_t height, const std::function<void( RICmd&, const Target& )>& record );
	/// \brief Runs \p record, which returns an RGBA8 texture that is ready to be sampled, and returns the pixels of the texture.
	/// \param gpuMilliseconds receives the time the GPU took, or 0 if it is not known
	std::vector<uint8_t> read( uint32_t width, uint32_t height, const std::function<RITexture&( RICmd& )>& record, double* gpuMilliseconds = nullptr );

	/// \brief Runs \p release when the GPU has finished all frames so far, including one that is being recorded.
	void release( std::function<void()> release );
	void waitIdle();

	RIDevice& ri(){
		return m_device;
	}
	uint32_t frameIndex() const {
		return m_frameIndex;
	}
	/// \brief Index of per-frame resources, which the GPU does not use any more while the frame is recorded.
	uint32_t frameSlot() const {
		return m_frameIndex % c_framesInFlight;
	}

private:
	struct Frame
	{
		RIPool pool;
		RICmd cmd;
		uint64_t value{};
	};
	struct Release
	{
		uint64_t value;
		std::function<void()> release;
	};

	RICmd& beginFrame();
	void endFrame();
	void runReleases( bool all );
	RIBuffer copyToBuffer( RICmd& cmd, RITexture& texture, uint32_t width, uint32_t height );
	std::vector<uint8_t> takePixels( RIBuffer& buffer, uint32_t width, uint32_t height );

	RIDevice m_device;
	RITimeline m_timeline;
	Frame m_frames[c_framesInFlight];
	std::vector<Release> m_releases;
	uint32_t m_frameIndex{};
	bool m_recording{};
};

/// \brief Clears \p target and draws to it in \p draw.
void renderPass( RIDevice& device, RICmd& cmd, const Target& target, const float ( &clearColour )[4], const std::function<void()>& draw );

struct SamplerDesc
{
	bool linear = true;
	enum : uint8_t { NoMipmaps, NearestMipmap, LinearMipmaps } mipmaps = NoMipmaps;
	bool repeat = false; // false: clamp to edge
	bool anisotropic = false;
};
RISampler createSampler( RIDevice& device, const SamplerDesc& desc );
RISampler createSampler( RIDevice& device, bool linear, bool repeat );
}
