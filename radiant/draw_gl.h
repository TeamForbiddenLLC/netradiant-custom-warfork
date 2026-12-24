#pragma once

/// \file
/// \brief The drawing interface on OpenGL 2.

#include "gfx/draw.h"

/// \brief Draws to the framebuffer that is bound in the current OpenGL context. Create one per paint event:
/// it sets all of the OpenGL state it depends on, but expects nobody else to change that during its lifetime.
class GLDrawContext final : public gfx::DrawContext
{
public:
	GLDrawContext( int width, int height );
	GLDrawContext( const GLDrawContext& ) = delete;
	GLDrawContext& operator=( const GLDrawContext& ) = delete;

	int width() const override {
		return m_width;
	}
	int height() const override {
		return m_height;
	}
	void clear( const gfx::Colour* colour, bool depth ) override;
	void draw( gfx::Primitive primitive, const gfx::Arrays& arrays, std::size_t first, std::size_t count ) override;
	void drawIndexed( gfx::Primitive primitive, const gfx::Arrays& arrays, const uint32_t* indices, std::size_t count ) override;
	void drawOcclusionPoints( const gfx::Attribute& position, std::size_t count, const gfx::Colour& visible, const gfx::Colour& occluded ) override;
	void setLight( const Vector3& direction, const gfx::Colour& ambient, const gfx::Colour& diffuse ) override;
	void setProgramParameters( const gfx::ProgramParameters& parameters ) override;
	void drawText( const Vector3& position, const char* text ) override;

private:
	void applyMatrices( bool force = false );
	void applyState( bool force = false );
	void applyTextures( bool force );
	void applyProgram( bool force );
	void applyArrays( const gfx::Arrays& arrays );
	void apply( const gfx::Arrays& arrays );

	const int m_width, m_height;

	// what OpenGL is set to
	gfx::State m_appliedState;
	Matrix4 m_appliedProjection;
	Matrix4 m_appliedModelview;
	gfx::Colour m_appliedColour;
	bool m_colourKnown = false; // drawing with a colour array leaves the current colour undefined
	unsigned int m_textureBindings = 0;
	bool m_colourArray = false, m_texcoordArray = false, m_normalArray = false;

	gfx::ProgramParameters m_parameters;
	bool m_parametersChanged = true;
};

/// \brief Call these with the shared context being current.
void DrawGL_sharedContextCreated();
void DrawGL_sharedContextDestroyed();
void DrawGL_setFont( const char* family, int size );

struct DrawGLInfo
{
	const char* vendor;
	const char* renderer;
	const char* version;
	const char* extensions;
};
DrawGLInfo DrawGL_getInfo();
