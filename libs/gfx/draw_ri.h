#pragma once

/// \file
/// \brief Implements the drawing interface of draw.h with RI.

#include "device.h"
#include "draw.h"

#include <memory>
#include <string>

namespace gfx
{
class RIDrawDevice final : public DrawDevice
{
public:
	RIDrawDevice();
	~RIDrawDevice();
	RIDrawDevice( const RIDrawDevice& ) = delete;
	RIDrawDevice& operator=( const RIDrawDevice& ) = delete;

	/// \param shaderPath directory of the compiled shaders with trailing slash
	/// \param fontSize line height in pixels
	bool init( Device& device, const std::string& shaderPath, const std::string& fontPath, int fontSize );
	/// \brief Call after all views have been released, and before Device::shutdown().
	void shutdown();

	TextureId createTexture( const TextureDesc& desc ) override;
	void destroyTexture( TextureId texture ) override;
	void setFilter( TextureId texture, Filter filter, bool anisotropic ) override;
	uint32_t maxTextureSize() const override;
	bool supportsCompression( Compression compression ) const override;

	/// \param size line height in pixels. Must not be called while something is drawn
	void setFontSize( int size );
	int fontHeight() const override;
	int fontAscent() const override;
	int fontDescent() const override;
	int textWidth( const char* text ) const override;

	TextureId createLabel( const char* text, const Colour& colour, unsigned int& width, unsigned int& height ) override;

private:
	friend class View;
	friend class RIDrawContext;
	struct Impl;
	std::unique_ptr<Impl> m;
};

/// \brief Offscreen colour and depth target, whose content is kept.
/// Drawing can happen at any time before the pass that shows texture() in the same command buffer, but not inside of another pass.
class View
{
public:
	explicit View( RIDrawDevice& device );
	~View();
	View( const View& ) = delete;
	View& operator=( const View& ) = delete;

	/// \brief Creates the target. The content becomes black and the depth 1, unless nothing changed.
	/// \param samples 1, 2, 4 or 8; less are used if the device does not support that many
	/// \return true if the target was created again: texture() then has to be registered again
	bool resize( uint32_t width, uint32_t height, uint32_t samples = 1, bool depth = true );
	void release();

	/// \brief Draws in addition to the previous content and updates texture().
	void render( RICmd& cmd, const std::function<void( DrawContext& )>& draw );
	/// \brief Updates texture() from the content, and draws on top of it, without changing the content.
	/// There is neither depth nor multisampling.
	void overlay( RICmd& cmd, const std::function<void( DrawContext& )>& draw );

	/// \brief The resolved image, which is opaque and ready to be sampled after render() or overlay().
	RITextureView& textureView();
	RITexture& texture();

	uint32_t width() const;
	uint32_t height() const;
	uint32_t samples() const;

	struct Target; // internal

private:
	RIDrawDevice& m_device;
	std::unique_ptr<Target> m_target;
};
}
