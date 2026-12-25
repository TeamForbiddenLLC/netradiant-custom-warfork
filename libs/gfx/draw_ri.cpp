#include "draw_ri.h"

#include "compress.h"
#include "graphics/RIFormat.h"
#include "graphics/RIProgram.h"
#include "resources/FileSearcher.h"

#include "itextstream.h"
#include "stream/textstream.h"
#include "ui/atlas.h"
#include "ui/utf8.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace gfx
{
class RIDrawContext;

namespace
{
constexpr uint32_t c_quadSlice = 65536; // lines and points of one GPU draw call
constexpr uint32_t c_maxChunk = 1u << 27; // the storage buffer range that all Vulkan devices support
constexpr RI_Format_e c_colourFormat = RI_FORMAT_RGBA8_UNORM;
constexpr RI_Format_e c_depthFormat = RI_FORMAT_D32_SFLOAT;
constexpr float c_depthUnit = 1.f / ( 1 << 24 ); // of polygon offsets

// ---- see shaders/draw_common.slang

enum : uint32_t
{
	FlagColour = 1,
	FlagTexcoord = 2,
	FlagNormal = 4,
	FlagTangent = 8,
	FlagFlat = 0x10,
	FlagLighting = 0x20,
	FlagNormalize = 0x40,
	FlagTexture = 0x80,
	FlagPolygonStipple = 0x100,
	FlagLineStipple = 0x200,
	FlagMultisample = 0x400,
	ShiftFog = 12,
	ShiftAlphaTest = 16,
	ShiftSamples = 24,
};

struct PushConstants
{
	float viewport[2]{};
	float lineWidth{};
	float pointSize{};
	uint32_t flags{};
	uint32_t lineStipple{};
	float alphaReference{};
	uint32_t first{};
	uint32_t layout[4]{};
	float fogColour[4]{};
	float fogParameters[4]{};
	float lightDirection[4]{};
	float lightAmbient[4]{};
	float lightDiffuse[4]{};

	bool operator==( const PushConstants& ) const = default;
};
static_assert( sizeof( PushConstants ) == 128 ); // more is not guaranteed by Vulkan

struct Record
{
	float clip[4][4];
	float eyeZ[4];
	float normal[3][4];
	float colour[4];
	float extra[4]; // colour of occluded points, or viewer
	// Program::Bump only
	float lightOrigin[4];
	float lightColour[4];
	float lightMatrix[4][4];
};
constexpr uint32_t c_recordSize = offsetof( Record, lightOrigin );

struct Segment
{
	uint32_t a, b;
	float distance;
	float offset;
};

// ---- memory for one frame

struct Chunk
{
	RIBuffer buffer;
	RIDescriptor descriptor;
	uint32_t capacity{};
	uint32_t used{};
	uint32_t flushed{};
};

struct Range
{
	Chunk* chunk{};
	uint32_t offset{};
	void* data{};
};

/// \brief Buffers that the CPU writes while a frame is recorded. Several of them are only used while they grow.
class Arena
{
	std::vector<std::unique_ptr<Chunk>> m_chunks[c_framesInFlight];
	uint32_t m_slot{};
	size_t m_current{};
	const uint32_t m_usage;
public:
	explicit Arena( uint32_t usage ) : m_usage( usage ){
	}
	void reset( uint32_t slot ){
		m_slot = slot;
		m_current = 0;
		for ( auto& chunk : m_chunks[slot] )
			chunk->used = chunk->flushed = 0;
	}
	Range allocate( RIDevice& device, uint64_t size, uint32_t alignment ){
		auto& chunks = m_chunks[m_slot];
		for (; m_current < chunks.size(); ++m_current )
		{
			Chunk& chunk = *chunks[m_current];
			const uint64_t offset = ( uint64_t( chunk.used ) + alignment - 1 ) / alignment * alignment;
			if ( offset + size <= chunk.capacity ) {
				chunk.used = uint32_t( offset + size );
				return { &chunk, uint32_t( offset ), static_cast<uint8_t*>( chunk.buffer.mappedAddress ) + offset };
			}
		}
		const uint64_t next = chunks.empty() ? 1u << 20 : std::min<uint64_t>( uint64_t( chunks.back()->capacity ) * 2, c_maxChunk );
		auto chunk = std::make_unique<Chunk>();
		chunk->capacity = uint32_t( ( std::max( next, size ) + 255 ) & ~uint64_t( 255 ) );
		chunk->buffer = RIBuffer::create( &device, { chunk->capacity, m_usage, RI_MEMORY_HOST_UPLOAD, 0 } );
		if ( m_usage & RI_BUFFER_USAGE_SHADER_RESOURCE_STORAGE ) {
			chunk->descriptor = RIDescriptor::storageBuffer( &device, &chunk->buffer, 0, chunk->capacity, 4, false, true );
		}
		chunk->used = uint32_t( size );
		chunks.push_back( std::move( chunk ) );
		return { chunks.back().get(), 0, chunks.back()->buffer.mappedAddress };
	}
	/// \brief Gives back the end of the last allocation.
	static void shrink( const Range& range, uint32_t size ){
		range.chunk->used = range.offset + size;
	}
	void flush( RIDevice& device ){
		for ( auto& chunk : m_chunks[m_slot] )
			if ( chunk->used > chunk->flushed ) {
				chunk->buffer.flushMappedRange( &device, chunk->flushed, chunk->used - chunk->flushed );
				chunk->flushed = chunk->used;
			}
	}
	void dispose( RIDevice& device ){
		for ( auto& chunks : m_chunks )
		{
			for ( auto& chunk : chunks )
				chunk->buffer.dispose( &device );
			chunks.clear();
		}
	}
};

// ---- textures

struct Sampler
{
	RISampler sampler;
	RIDescriptor descriptor;
};

struct Texture
{
	RITexture texture;
	RITextureView view;
	RIDescriptor descriptor;
	const Sampler* sampler{};
	bool cube{};
	bool clamp{};
	bool initialized{};

	void dispose( RIDevice& device ){
		view.dispose( &device );
		texture.dispose( &device );
	}
};

struct Upload
{
	Texture* texture;
	RIBuffer buffer;
	std::vector<RIBufferTextureCopyDesc> copies;
};

// ---- what is drawn

enum Shader
{
	ShaderTriangle,
	ShaderTriangleDiscard,
	ShaderLine,
	ShaderLineDiscard,
	ShaderPoint,
	ShaderOcclusionPoint,
	ShaderOcclusionPointMS,
	ShaderDepthFill,
	ShaderBump,
	ShaderSkybox,
	ShaderCopy,
	ShaderResolve,
	ShaderCount,
};

enum class Kind : uint8_t
{
	Triangles,
	Lines,
	Points,
	OcclusionPoints,
};

struct PipelineKey
{
	Shader shader{};
	bool blend{}, depthTest{}, depthWrite{}, colourWrite{}, alphaWrite{}, cull{}, frontClockwise{};
	Blend blendSrc{}, blendDst{};
	Compare depthCompare{};
	float offsetFactor{}, offsetUnits{};

	bool operator==( const PipelineKey& ) const = default;
};

constexpr int c_programTextures = 5;

struct BatchState
{
	Kind kind{};
	PipelineKey pipeline;
	PushConstants push;
	const Texture* textures[c_programTextures]{};
	const Sampler* samplers[c_programTextures]{};

	bool operator==( const BatchState& ) const = default;
};

struct Batch
{
	enum Type : uint8_t { Draw, Clear };
	Type type = Draw;
	bool clearColour{}, clearDepth{};
	float colour[4]{};

	uint32_t state{};
	const Chunk* vertices{};
	const Chunk* records{};
	const Chunk* indices{}; // or segments
	uint32_t first{}, count{}; // indices, segments or points
};

struct Layout
{
	uint32_t words = 4;
	uint32_t colour{}, texcoord{}, normal{}, tangent{};
};

RIBlendFactor_e blendFactor( Blend blend, bool alpha ){
	switch ( blend )
	{
	case Blend::Zero: return RI_BLEND_ZERO;
	case Blend::One: return RI_BLEND_ONE;
	case Blend::SrcColour: return alpha ? RI_BLEND_SRC_ALPHA : RI_BLEND_SRC_COLOR;
	case Blend::OneMinusSrcColour: return alpha ? RI_BLEND_ONE_MINUS_SRC_ALPHA : RI_BLEND_ONE_MINUS_SRC_COLOR;
	case Blend::SrcAlpha: return RI_BLEND_SRC_ALPHA;
	case Blend::OneMinusSrcAlpha: return RI_BLEND_ONE_MINUS_SRC_ALPHA;
	case Blend::DstColour: return alpha ? RI_BLEND_DST_ALPHA : RI_BLEND_DST_COLOR;
	case Blend::OneMinusDstColour: return alpha ? RI_BLEND_ONE_MINUS_DST_ALPHA : RI_BLEND_ONE_MINUS_DST_COLOR;
	case Blend::DstAlpha: return RI_BLEND_DST_ALPHA;
	case Blend::OneMinusDstAlpha: return RI_BLEND_ONE_MINUS_DST_ALPHA;
	case Blend::SrcAlphaSaturate: return alpha ? RI_BLEND_ONE : RI_BLEND_SRC_ALPHA_SATURATE;
	}
	return RI_BLEND_ONE;
}

RICompareFunc_e compareFunction( Compare compare ){
	switch ( compare )
	{
	case Compare::Never: return RI_COMPARE_NEVER;
	case Compare::Less: return RI_COMPARE_LESS;
	case Compare::Equal: return RI_COMPARE_EQUAL;
	case Compare::LessEqual: return RI_COMPARE_LESS_EQUAL;
	case Compare::Greater: return RI_COMPARE_GREATER;
	case Compare::NotEqual: return RI_COMPARE_NOT_EQUAL;
	case Compare::GreaterEqual: return RI_COMPARE_GREATER_EQUAL;
	case Compare::Always: return RI_COMPARE_ALWAYS;
	}
	return RI_COMPARE_ALWAYS;
}

// Bindings are found by the hash of their names, which are calculated once.
typedef std::vector<RIProgram::DescriptorBinding> Bindings;

Bindings makeBindings( std::initializer_list<const char*> names ){
	Bindings bindings;
	for ( const char* name : names )
		bindings.push_back( RIProgram::DescriptorBinding( name, RIDescriptor(), 0, true ) );
	return bindings;
}

/// \return determinant
double invert( const Matrix4& matrix, double ( &inverse )[16] ){
	double m[16];
	for ( int i = 0; i < 16; ++i )
		m[i] = matrix[i];
	const double s0 = m[0] * m[5] - m[4] * m[1], s1 = m[0] * m[6] - m[4] * m[2], s2 = m[0] * m[7] - m[4] * m[3];
	const double s3 = m[1] * m[6] - m[5] * m[2], s4 = m[1] * m[7] - m[5] * m[3], s5 = m[2] * m[7] - m[6] * m[3];
	const double c0 = m[8] * m[13] - m[12] * m[9], c1 = m[8] * m[14] - m[12] * m[10], c2 = m[8] * m[15] - m[12] * m[11];
	const double c3 = m[9] * m[14] - m[13] * m[10], c4 = m[9] * m[15] - m[13] * m[11], c5 = m[10] * m[15] - m[14] * m[11];
	const double determinant = s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0;
	const double d = determinant != 0 ? 1 / determinant : 0;
	const double result[16] = {
		( m[5] * c5 - m[6] * c4 + m[7] * c3 ) * d, ( -m[1] * c5 + m[2] * c4 - m[3] * c3 ) * d,
		( m[13] * s5 - m[14] * s4 + m[15] * s3 ) * d, ( -m[9] * s5 + m[10] * s4 - m[11] * s3 ) * d,
		( -m[4] * c5 + m[6] * c2 - m[7] * c1 ) * d, ( m[0] * c5 - m[2] * c2 + m[3] * c1 ) * d,
		( -m[12] * s5 + m[14] * s2 - m[15] * s1 ) * d, ( m[8] * s5 - m[10] * s2 + m[11] * s1 ) * d,
		( m[4] * c4 - m[5] * c2 + m[7] * c0 ) * d, ( -m[0] * c4 + m[1] * c2 - m[3] * c0 ) * d,
		( m[12] * s4 - m[13] * s2 + m[15] * s0 ) * d, ( -m[8] * s4 + m[9] * s2 - m[11] * s0 ) * d,
		( -m[4] * c3 + m[5] * c1 - m[6] * c0 ) * d, ( m[0] * c3 - m[1] * c1 + m[2] * c0 ) * d,
		( -m[12] * s3 + m[13] * s1 - m[14] * s0 ) * d, ( m[8] * s3 - m[9] * s1 + m[10] * s0 ) * d,
	};
	std::copy_n( result, 16, inverse );
	return determinant;
}

// ---- reading vertices

void readPosition( const Attribute& attribute, size_t index, float* out ){
	const uint8_t* data = static_cast<const uint8_t*>( attribute.data ) + index * attribute.stride;
	switch ( attribute.type )
	{
	case Attribute::Float2:
		memcpy( out, data, 8 );
		out[2] = 0;
		break;
	case Attribute::Float3:
		memcpy( out, data, 12 );
		break;
	case Attribute::Double3: {
		double values[3];
		memcpy( values, data, sizeof( values ) );
		for ( int i = 0; i < 3; ++i )
			out[i] = float( values[i] );
		break;
	}
	default:
		out[0] = out[1] = out[2] = 0;
	}
}

/// \brief Copies \p words words per vertex. \p source gives the index of a vertex in the attribute.
template<int words, class Source>
void copyAttribute( const Attribute& attribute, uint32_t* out, uint32_t stride, uint32_t count, const Source& source ){
	const uint8_t* data = static_cast<const uint8_t*>( attribute.data );
	const size_t step = attribute.stride;
	for ( uint32_t i = 0; i < count; ++i, out += stride )
		memcpy( out, data + size_t( source( i ) ) * step, words * 4 );
}

template<class Source, class AttributeSource>
void writeVertices( const Arrays& arrays, const Layout& layout, uint32_t record, uint32_t* out, uint32_t count, const Source& source, const AttributeSource& attributeSource ){
	const uint32_t stride = layout.words;
	if ( arrays.position.type == Attribute::Float3 ) {
		const uint8_t* data = static_cast<const uint8_t*>( arrays.position.data );
		const size_t step = arrays.position.stride;
		uint32_t* vertex = out;
		for ( uint32_t i = 0; i < count; ++i, vertex += stride )
		{
			memcpy( vertex, data + size_t( source( i ) ) * step, 12 );
			vertex[3] = record;
		}
	}
	else{
		uint32_t* vertex = out;
		for ( uint32_t i = 0; i < count; ++i, vertex += stride )
		{
			float position[3];
			readPosition( arrays.position, source( i ), position );
			memcpy( vertex, position, 12 );
			vertex[3] = record;
		}
	}
	if ( layout.colour != 0 ) {
		copyAttribute<1>( arrays.colour, out + layout.colour, stride, count, attributeSource );
	}
	if ( layout.texcoord != 0 ) {
		copyAttribute<2>( arrays.texcoord, out + layout.texcoord, stride, count, source );
	}
	if ( layout.normal != 0 ) {
		copyAttribute<3>( arrays.normal, out + layout.normal, stride, count, attributeSource );
	}
	if ( layout.tangent != 0 ) {
		copyAttribute<3>( arrays.tangent, out + layout.tangent, stride, count, source );
		copyAttribute<3>( arrays.bitangent, out + layout.tangent + 3, stride, count, source );
	}
}

// ---- primitives

bool isLines( Primitive primitive ){
	return primitive == Primitive::Lines || primitive == Primitive::LineLoop || primitive == Primitive::LineStrip;
}

/// \brief Calls \p polygon( corner count, function from corner to vertex, provoking vertex ) for each polygon.
template<class Function>
void forEachPolygon( Primitive primitive, uint32_t count, const Function& polygon ){
	switch ( primitive )
	{
	case Primitive::Triangles:
		for ( uint32_t i = 0; i + 3 <= count; i += 3 )
			polygon( 3, [i]( uint32_t corner ){ return i + corner; }, i + 2 );
		break;
	case Primitive::TriangleStrip:
		for ( uint32_t i = 0; i + 3 <= count; ++i )
			polygon( 3, [i]( uint32_t corner ){ return i + ( corner == 2 ? 2 : corner ^ ( i & 1 ) ); }, i + 2 );
		break;
	case Primitive::TriangleFan:
		for ( uint32_t i = 0; i + 3 <= count; ++i )
			polygon( 3, [i]( uint32_t corner ){ return corner == 0 ? 0 : i + corner; }, i + 2 );
		break;
	case Primitive::Quads:
		for ( uint32_t i = 0; i + 4 <= count; i += 4 )
			polygon( 4, [i]( uint32_t corner ){ return i + corner; }, i + 3 );
		break;
	case Primitive::QuadStrip:
		for ( uint32_t i = 0; i + 4 <= count; i += 2 )
			polygon( 4, [i]( uint32_t corner ){ return i + ( corner < 2 ? corner : corner ^ 1 ); }, i + 3 );
		break;
	case Primitive::Polygon:
		if ( count >= 3 ) {
			polygon( count, []( uint32_t corner ){ return corner; }, 0 );
		}
		break;
	default:
		break;
	}
}

uint32_t triangleIndexCount( Primitive primitive, uint32_t count ){
	switch ( primitive )
	{
	case Primitive::Triangles: return count / 3 * 3;
	case Primitive::Quads: return count / 4 * 6;
	case Primitive::QuadStrip: return count < 4 ? 0 : ( count - 2 ) / 2 * 6;
	default: return count < 3 ? 0 : ( count - 2 ) * 3;
	}
}

/// \brief The first vertex of each triangle is the provoking one, which flat shading takes the colour from in RI.
template<class Index>
void writeTriangles( Primitive primitive, uint32_t count, uint32_t* out, const Index& index ){
	const auto triangle = [&]( uint32_t a, uint32_t b, uint32_t c ){
		out[0] = index( a );
		out[1] = index( b );
		out[2] = index( c );
		out += 3;
	};
	switch ( primitive )
	{
	case Primitive::Triangles:
		for ( uint32_t i = 0; i + 3 <= count; i += 3 )
			triangle( i + 2, i, i + 1 );
		break;
	case Primitive::TriangleStrip:
		for ( uint32_t i = 0; i + 3 <= count; ++i )
			triangle( i + 2, i + ( i & 1 ), i + 1 - ( i & 1 ) );
		break;
	case Primitive::TriangleFan:
		for ( uint32_t i = 0; i + 3 <= count; ++i )
			triangle( i + 2, 0, i + 1 );
		break;
	case Primitive::Quads:
		for ( uint32_t i = 0; i + 4 <= count; i += 4 )
		{
			triangle( i + 3, i, i + 1 );
			triangle( i + 3, i + 1, i + 2 );
		}
		break;
	case Primitive::QuadStrip:
		for ( uint32_t i = 0; i + 4 <= count; i += 2 )
		{
			triangle( i + 3, i + 2, i );
			triangle( i + 3, i, i + 1 );
		}
		break;
	case Primitive::Polygon:
		for ( uint32_t i = 1; i + 2 <= count; ++i )
			triangle( 0, i, i + 1 );
		break;
	default:
		break;
	}
}

void transition( RICmd& cmd, RITexture& texture, uint32_t& state, uint32_t to, RIBarrierAspect_e aspect = RI_BARRIER_ASPECT_COLOR ){
	if ( state != to ) {
		cmd.vk_d3d12_textureBarrier( { &texture, state, to, 0, 0, aspect } );
		state = to;
	}
}

/// \brief Text with a black shadow to the right and below. The label is 2 pixels larger than \p coverage.
void renderLabel( uint32_t width, uint32_t height, const std::vector<uint8_t>& coverage, const uint8_t ( &colour )[3], uint8_t* out, size_t pitch ){
	const auto covered = [&]( uint32_t x, uint32_t y ) -> uint32_t { // with a border of one pixel
		return x >= 1 && y >= 1 && x < width - 1 && y < height - 1 ? coverage[size_t( y - 1 ) * ( width - 2 ) + x - 1] : 0;
	};
	for ( uint32_t y = 0; y < height; ++y )
		for ( uint32_t x = 0; x < width; ++x )
		{
			uint8_t* pixel = out + y * pitch + x * 4;
			const uint32_t shadow = x >= 1 && y >= 1 ? covered( x - 1, y - 1 ) : 0, text = covered( x, y );
			if ( shadow == 0 ) {
				std::copy_n( colour, 3, pixel );
				pixel[3] = uint8_t( text );
			}
			else{
				const float opacity = text / 255.f;
				for ( int i = 0; i < 3; ++i )
					pixel[i] = uint8_t( colour[i] * opacity );
				pixel[3] = uint8_t( ( opacity + ( 1 - opacity ) * ( shadow / 255.f ) ) * 255.f );
			}
		}
}
}

// ---- device

struct RIDrawDevice::Impl
{
	Device* device{};
	RIProgram programs[ShaderCount];
	Bindings fixedBindings = makeBindings( { "gVertices", "gRecords", "colourSampler", "colourMap", "gSegments", "depthMap" } );
	Bindings programBindings = makeBindings( { "gVertices", "gRecords", "sampler0", "sampler1", "sampler2", "sampler3", "sampler4",
	                                           "texture0", "texture1", "texture2", "texture3", "texture4", "cubeMap" } );
	Bindings resolveBindings = makeBindings( { "colourMap" } );

	uint32_t frame = ~0u;
	Arena vertices{ RI_BUFFER_USAGE_SHADER_RESOURCE_STORAGE };
	Arena records{ RI_BUFFER_USAGE_SHADER_RESOURCE_STORAGE };
	Arena segments{ RI_BUFFER_USAGE_SHADER_RESOURCE_STORAGE };
	Arena indices{ RI_BUFFER_USAGE_INDEX_BUFFER };
	RIBuffer quadIndices;

	// Identifiers are not used again.
	std::vector<std::unique_ptr<Texture>> textures{ 1 };
	std::map<uint32_t, std::unique_ptr<Sampler>> samplers;
	std::vector<Upload> uploads;
	TextureId white{}, black{}, blackCube{}, atlasTexture{};

	std::unique_ptr<ui::Atlas> atlas;
	std::unique_ptr<ui::Font> font;

	std::unique_ptr<RIDrawContext> context;

	RIDevice& ri(){
		return device->ri();
	}
	Texture* find( TextureId id ){
		return id < textures.size() ? textures[id].get() : nullptr;
	}
	const Sampler& sampler( Filter filter, bool anisotropic, bool clamp );
	RI_Format_e textureFormat( const TextureDesc& desc );
	TextureId createTexture( const TextureDesc& desc );
	void queueUpload( Texture& texture, uint32_t y, uint32_t width, uint32_t height, const uint8_t* const* layers, uint32_t layerCount, uint32_t mips );
	void upload( RICmd& cmd );
	void beginFrame();
	void run( RICmd& cmd, View::Target& target, bool overlay );
};

// ---- targets

struct View::Target
{
	struct Attachment
	{
		RITexture texture;
		RITextureView view, readView;
		RIDescriptor descriptor;
		uint32_t state = RI_RESOURCE_STATE_UNDEFINED;
	};
	uint32_t width{}, height{}, samples{};
	bool hasDepth{};
	bool fresh = true; // has no content yet
	Attachment colour, depth, output;
};

// ---- context

class RIDrawContext final : public DrawContext
{
public:
	explicit RIDrawContext( RIDrawDevice::Impl& device ) : m_device( device ){
	}

	int width() const override {
		return int( m_target->width );
	}
	int height() const override {
		return int( m_target->height );
	}
	void clear( const Colour* colour, bool depth ) override;
	void draw( Primitive primitive, const Arrays& arrays, std::size_t first, std::size_t count ) override;
	void drawIndexed( Primitive primitive, const Arrays& arrays, const uint32_t* indices, std::size_t count ) override;
	void drawOcclusionPoints( const Attribute& position, std::size_t count, const Colour& visible, const Colour& occluded ) override;
	void setLight( const Vector3& direction, const Colour& ambient, const Colour& diffuse ) override;
	void setProgramParameters( const ProgramParameters& parameters ) override;
	void drawText( const Vector3& position, const char* text ) override;

	/// \brief Prepares for recording with default state.
	void start( View::Target& target, bool overlay );

	std::vector<Batch> batches;
	std::vector<BatchState> states;

private:
	enum : uint8_t { HasColour = 1, HasTexcoord = 2, HasNormal = 4, HasTangent = 8 };

	void prepare( Kind kind, const Arrays& arrays );
	BatchState makeState( Kind kind, uint8_t attributes );
	void writeRecord();
	void updateInverse();
	template<class Source>
	void drawArrays( Primitive primitive, const Arrays& arrays, uint32_t vertexCount, uint32_t first, uint32_t count, const Source& source, const uint32_t* indices );
	void append( const Chunk* vertices, const Chunk* indices, uint32_t first, uint32_t count );
	uint32_t* allocateVertices( uint32_t count, Range& range, uint32_t& base );
	float linePixels( const float* a, const float* b ) const;
	template<class Corner>
	bool examinePolygon( const Attribute& position, uint32_t count, const Corner& corner, float& offset );

	RIDrawDevice::Impl& m_device;
	View::Target* m_target{};
	bool m_overlay{};
	uint32_t m_samples = 1;

	// the last draw call
	bool m_stateValid{};
	alignas( State ) uint8_t m_state[sizeof( State )];
	Kind m_kind{};
	uint8_t m_attributes{};
	Layout m_layout;

	bool m_recordValid{};
	Matrix4 m_projection, m_modelview;
	Colour m_colour;
	Record m_record{};
	uint32_t m_recordSize{};
	Range m_recordRange;
	bool m_occlusionRecord{}; // it has the colour of occluded points
	float m_recordOccluded[4]{}, m_occluded[4]{};
	Matrix4 m_transform; // projection * modelview
	bool m_inverseValid{};
	double m_inverse[16];
	double m_determinant{};

	float m_lightDirection[4]{}, m_lightAmbient[4]{}, m_lightDiffuse[4]{};
	ProgramParameters m_parameters;
};

RIDrawDevice::RIDrawDevice() : m( std::make_unique<Impl>() ){
}
RIDrawDevice::~RIDrawDevice() = default;

bool RIDrawDevice::init( Device& device, const std::string& shaderPath, const std::string& fontPath, int fontSize ){
	m->device = &device;
	cFileSearcher searcher( shaderPath );
	struct
	{
		Shader shader;
		const char* file;
		const char* vertex;
		const char* fragment;
	} const shaders[] = {
		{ ShaderTriangle, "draw.3d", "vsTriangle", "psTriangle" },
		{ ShaderTriangleDiscard, "draw.3d", "vsTriangle", "psTriangleDiscard" },
		{ ShaderLine, "draw.3d", "vsLine", "psLine" },
		{ ShaderLineDiscard, "draw.3d", "vsLine", "psLineDiscard" },
		{ ShaderPoint, "draw.3d", "vsPoint", "psPoint" },
		{ ShaderOcclusionPoint, "draw_occlusion.3d", "vsOcclusionPoint", "psPoint" },
		{ ShaderOcclusionPointMS, "draw_occlusion_ms.3d", "vsOcclusionPoint", "psPoint" },
		{ ShaderDepthFill, "draw_program.3d", "vsDepthFill", "psDepthFill" },
		{ ShaderBump, "draw_program.3d", "vsBump", "psBump" },
		{ ShaderSkybox, "draw_program.3d", "vsSkybox", "psSkybox" },
		{ ShaderCopy, "draw_copy.3d", "vsMain", "psMain" },
		{ ShaderResolve, "draw_copy_ms.3d", "vsMain", "psMain" },
	};
	for ( const auto& shader : shaders )
	{
		const RIProgram::ShaderArtifact artifact = RIProgram::loadShaderStage( &searcher, shader.file );
		if ( artifact.empty() ) {
			globalErrorStream() << "gfx: failed to load shader " << shader.file << " from " << shaderPath.c_str() << '\n';
			return false;
		}
		RIProgram::ModuleStage stages[] = {
			{ RIProgram::PROGRAM_STAGE_VERTEX, artifact, shader.vertex },
			{ RIProgram::PROGRAM_STAGE_FRAGMENT, artifact, shader.fragment },
		};
		m->programs[shader.shader].initialize( &device.ri(), stages, {}, shader.fragment );
	}

	m->quadIndices = RIBuffer::create( &device.ri(), { c_quadSlice * 6 * sizeof( uint32_t ), RI_BUFFER_USAGE_INDEX_BUFFER, RI_MEMORY_HOST_UPLOAD, 0 } );
	uint32_t* index = static_cast<uint32_t*>( m->quadIndices.mappedAddress );
	for ( uint32_t i = 0; i < c_quadSlice * 4; i += 4 )
		for ( const uint32_t corner : { 0, 1, 2, 2, 1, 3 } )
			*index++ = i + corner;
	m->quadIndices.flushMappedRange( &device.ri(), 0, c_quadSlice * 6 * sizeof( uint32_t ) );

	const uint8_t white[4] = { 255, 255, 255, 255 }, black[4] = { 0, 0, 0, 255 };
	TextureDesc desc;
	desc.width = desc.height = 1;
	desc.filter = Filter::Nearest;
	desc.pixels = white;
	m->white = m->createTexture( desc );
	desc.pixels = black;
	m->black = m->createTexture( desc );
	desc.pixels = nullptr;
	std::fill_n( desc.faces, 6, black );
	m->blackCube = m->createTexture( desc );

	m->atlas = std::make_unique<ui::Atlas>();
	m->font = std::make_unique<ui::Font>( *m->atlas );
	if ( !m->font->load( fontPath ) ) {
		return false;
	}
	m->font->setSize( fontSize );
	desc = TextureDesc();
	desc.width = desc.height = ui::Atlas::c_size;
	desc.pixels = m->atlas->row( 0 );
	desc.filter = Filter::Nearest;
	desc.clamp = true;
	m->atlasTexture = m->createTexture( desc );
	int begin, end;
	m->atlas->takeDirtyRows( begin, end );

	m->context = std::make_unique<RIDrawContext>( *m );
	return m->white != 0 && m->atlasTexture != 0;
}

void RIDrawDevice::shutdown(){
	m->device->waitIdle();
	RIDevice& device = m->ri();
	for ( Upload& upload : m->uploads )
		upload.buffer.dispose( &device );
	m->uploads.clear();
	for ( auto& texture : m->textures )
		if ( texture ) {
			texture->dispose( device );
		}
	m->textures.resize( 1 );
	for ( auto& [key, sampler] : m->samplers )
		sampler->sampler.dispose( &device );
	m->samplers.clear();
	for ( Arena* arena : { &m->vertices, &m->records, &m->segments, &m->indices } )
		arena->dispose( device );
	m->quadIndices.dispose( &device );
	for ( RIProgram& program : m->programs )
		program.dispose( &device );
	m->context.reset();
	m->font.reset();
	m->atlas.reset();
}

const Sampler& RIDrawDevice::Impl::sampler( Filter filter, bool anisotropic, bool clamp ){
	auto& sampler = samplers[uint32_t( filter ) | uint32_t( anisotropic ) << 8 | uint32_t( clamp ) << 9];
	if ( !sampler ) {
		SamplerDesc desc;
		desc.linear = filter == Filter::Linear || filter == Filter::LinearMipmapNearest || filter == Filter::LinearMipmapLinear;
		desc.mipmaps = filter == Filter::Nearest || filter == Filter::Linear ? SamplerDesc::NoMipmaps
		             : filter == Filter::NearestMipmapNearest || filter == Filter::LinearMipmapNearest ? SamplerDesc::NearestMipmap : SamplerDesc::LinearMipmaps;
		desc.repeat = !clamp;
		desc.anisotropic = anisotropic;
		sampler = std::make_unique<Sampler>();
		sampler->sampler = createSampler( ri(), desc );
		sampler->descriptor = RIDescriptor::sampler( &ri(), &sampler->sampler );
	}
	return *sampler;
}

static BlockFormat blockFormat( uint32_t format ){
	return format == RI_FORMAT_BC1_RGBA_UNORM ? BlockFormat::BC1 : format == RI_FORMAT_BC2_RGBA_UNORM ? BlockFormat::BC2 : BlockFormat::BC3;
}

RI_Format_e RIDrawDevice::Impl::textureFormat( const TextureDesc& desc ){
	if ( !ri().physicalAdapter.isTextureCompressionBCSupported ) {
		return c_colourFormat;
	}
	switch ( desc.compression )
	{
	case Compression::None:
		break;
	case Compression::Generic: { // the smallest format that keeps the alpha channel
		const size_t size = size_t( desc.width ) * desc.height * 4;
		for ( const uint8_t* pixels : { desc.faces[0] != nullptr ? nullptr : desc.pixels, desc.faces[0], desc.faces[1], desc.faces[2], desc.faces[3], desc.faces[4], desc.faces[5] } )
			for ( size_t i = 3; pixels != nullptr && i < size; i += 4 )
				if ( pixels[i] != 255 ) {
					return RI_FORMAT_BC3_RGBA_UNORM;
				}
		return RI_FORMAT_BC1_RGBA_UNORM;
	}
	case Compression::DXT1:
		return RI_FORMAT_BC1_RGBA_UNORM;
	case Compression::DXT3:
		return RI_FORMAT_BC2_RGBA_UNORM;
	case Compression::DXT5:
		return RI_FORMAT_BC3_RGBA_UNORM;
	}
	return c_colourFormat;
}

TextureId RIDrawDevice::Impl::createTexture( const TextureDesc& desc ){
	const bool cube = desc.faces[0] != nullptr;
	const uint32_t limit = ri().physicalAdapter.texture2DMaxDim;
	if ( desc.width == 0 || desc.height == 0 || desc.width > limit || desc.height > limit || ( !cube && desc.pixels == nullptr ) || ( cube && desc.width != desc.height ) ) {
		return 0;
	}
	uint32_t mips = 1;
	if ( desc.mipmaps ) {
		while ( ( std::max( desc.width, desc.height ) >> mips ) != 0 )
			++mips;
	}
	RITextureDesc info{};
	info.type = RI_TEXTURE_2D;
	info.format = textureFormat( desc );
	info.width = desc.width;
	info.height = desc.height;
	info.mipNum = mips;
	info.layerNum = cube ? 6 : 1;
	info.usage = RI_USAGE_SHADER_RESOURCE | RI_USAGE_TRANSFER_DST;
	info.flags = cube ? RI_TEXTURE_FLAG_CUBE_COMPATIBLE : RI_TEXTURE_FLAG_NONE;
	auto texture = std::make_unique<Texture>();
	texture->texture = RITexture::create( &ri(), info );
	if ( texture->texture.isEmpty() && info.format != c_colourFormat ) { // compression is only a hint
		info.format = c_colourFormat;
		texture->texture = RITexture::create( &ri(), info );
	}
	if ( texture->texture.isEmpty() ) {
		return 0;
	}
	RITextureViewDesc view{};
	view.viewType = cube ? RI_VIEWTYPE_SHADER_RESOURCE_CUBE : RI_VIEWTYPE_SHADER_RESOURCE_2D;
	view.format = info.format;
	view.baseMip = uint32_t( std::clamp( desc.firstMip, 0, int( mips ) - 1 ) );
	view.mipNum = mips - view.baseMip;
	view.layerNum = info.layerNum;
	texture->view = RITextureView::create( &ri(), &texture->texture, view );
	texture->descriptor = RIDescriptor::sampledImage( &ri(), &texture->view );
	texture->cube = cube;
	texture->clamp = desc.clamp || cube;
	texture->sampler = &sampler( desc.filter, desc.anisotropic, texture->clamp );
	queueUpload( *texture, 0, desc.width, desc.height, cube ? desc.faces : &desc.pixels, info.layerNum, mips );
	textures.push_back( std::move( texture ) );
	return TextureId( textures.size() - 1 );
}

static void halveImage( const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out ){
	const uint32_t w = std::max( width / 2, 1u ), h = std::max( height / 2, 1u );
	for ( uint32_t y = 0; y < h; ++y )
	{
		const uint8_t* row0 = in + size_t( y * 2 ) * width * 4;
		const uint8_t* row1 = in + size_t( std::min( y * 2 + 1, height - 1 ) ) * width * 4;
		for ( uint32_t x = 0; x < w; ++x )
		{
			const size_t left = size_t( x ) * 8, right = size_t( std::min( x * 2 + 1, width - 1 ) ) * 4;
			for ( int i = 0; i < 4; ++i )
				*out++ = uint8_t( ( row0[left + i] + row0[right + i] + row1[left + i] + row1[right + i] + 2 ) / 4 );
		}
	}
}

/// \param y first row, for textures without mipmaps
void RIDrawDevice::Impl::queueUpload( Texture& texture, uint32_t y, uint32_t width, uint32_t height, const uint8_t* const* layers, uint32_t layerCount, uint32_t mips ){
	Upload upload{ &texture, {}, {} };
	const RIFormatProps& format = *GetRIFormatProps( texture.texture.format );
	uint64_t size = 0;
	for ( uint32_t layer = 0; layer < layerCount; ++layer )
		for ( uint32_t mip = 0; mip < mips; ++mip )
		{
			RIBufferTextureCopyDesc copy{};
			copy.width = std::max( width >> mip, 1u );
			copy.height = std::max( height >> mip, 1u );
			copy.depth = 1;
			copy.y = y;
			copy.mipLevel = mip;
			copy.arrayLayer = layer;
			const uint32_t rows = RIFormatBlockCount( copy.height, format.blockHeight );
			copy.bytesPerRow = ( RIFormatBlockCount( copy.width, format.blockWidth ) * format.stride + 255 ) & ~255u;
			copy.bufferRowLength = copy.bytesPerRow / format.stride * format.blockWidth;
			copy.bufferImageHeight = rows * format.blockHeight;
			copy.bytesPerImage = copy.bytesPerRow * rows;
			copy.bufferOffset = size;
			size += ( uint64_t( copy.bytesPerImage ) + 511 ) & ~uint64_t( 511 );
			upload.copies.push_back( copy );
		}
	upload.buffer = RIBuffer::create( &ri(), { size, RI_BUFFER_USAGE_TRANSFER_SRC, RI_MEMORY_HOST_UPLOAD, 0 } );
	std::vector<uint8_t> image, half;
	const uint8_t* pixels = nullptr;
	for ( const RIBufferTextureCopyDesc& copy : upload.copies )
	{
		if ( copy.mipLevel == 0 ) {
			pixels = layers[copy.arrayLayer];
		}
		else{
			half.resize( size_t( copy.width ) * copy.height * 4 );
			halveImage( pixels, std::max( width >> ( copy.mipLevel - 1 ), 1u ), std::max( height >> ( copy.mipLevel - 1 ), 1u ), half.data() );
			image.swap( half );
			pixels = image.data();
		}
		uint8_t* out = static_cast<uint8_t*>( upload.buffer.mappedAddress ) + copy.bufferOffset;
		if ( format.isCompressed ) {
			compressImage( blockFormat( texture.texture.format ), pixels, copy.width, copy.height, out, copy.bytesPerRow );
		}
		else{
			for ( uint32_t row = 0; row < copy.height; ++row )
				memcpy( out + size_t( row ) * copy.bytesPerRow, pixels + size_t( row ) * copy.width * 4, size_t( copy.width ) * 4 );
		}
	}
	upload.buffer.flushMappedRange( &ri(), 0, size );
	uploads.push_back( std::move( upload ) );
}

void RIDrawDevice::Impl::upload( RICmd& cmd ){
	int begin, end;
	if ( atlas->takeDirtyRows( begin, end ) ) {
		const uint8_t* pixels = atlas->row( begin );
		queueUpload( *find( atlasTexture ), begin, ui::Atlas::c_size, end - begin, &pixels, 1, 1 );
	}
	for ( Upload& upload : uploads )
	{
		Texture& texture = *upload.texture;
		cmd.vk_d3d12_textureBarrier( { &texture.texture, uint32_t( texture.initialized ? RI_RESOURCE_STATE_SHADER_RESOURCE : RI_RESOURCE_STATE_UNDEFINED ), RI_RESOURCE_STATE_COPY_DST } );
		for ( const RIBufferTextureCopyDesc& copy : upload.copies )
			cmd.copyBufferToTexture( &ri(), &upload.buffer, &texture.texture, copy );
		cmd.vk_d3d12_textureBarrier( { &texture.texture, RI_RESOURCE_STATE_COPY_DST, RI_RESOURCE_STATE_SHADER_RESOURCE } );
		texture.initialized = true;
		device->release( [device = &ri(), buffer = upload.buffer]() mutable {
			buffer.dispose( device );
		} );
	}
	uploads.clear();
}

TextureId RIDrawDevice::createTexture( const TextureDesc& desc ){
	return m->createTexture( desc );
}

void RIDrawDevice::destroyTexture( TextureId id ){
	if ( m->find( id ) == nullptr ) {
		return;
	}
	Texture* texture = m->textures[id].release(); // may still be in a batch
	std::erase_if( m->uploads, [&]( Upload& upload ){
		if ( upload.texture != texture || !m->context->batches.empty() ) {
			return false;
		}
		upload.buffer.dispose( &m->ri() );
		return true;
	} );
	m->device->release( [device = &m->ri(), texture](){
		texture->dispose( *device );
		delete texture;
	} );
}

void RIDrawDevice::setFilter( TextureId id, Filter filter, bool anisotropic ){
	if ( Texture* texture = m->find( id ) ) {
		texture->sampler = &m->sampler( filter, anisotropic, texture->clamp );
	}
}

uint32_t RIDrawDevice::maxTextureSize() const {
	return m->ri().physicalAdapter.texture2DMaxDim;
}

bool RIDrawDevice::supportsCompression( Compression compression ) const {
	return compression == Compression::None || m->ri().physicalAdapter.isTextureCompressionBCSupported;
}

void RIDrawDevice::setFontSize( int size ){
	m->font->setSize( size );
}
int RIDrawDevice::fontHeight() const {
	return m->font->height();
}
int RIDrawDevice::fontAscent() const {
	return m->font->ascent();
}
int RIDrawDevice::fontDescent() const {
	return m->font->height() - m->font->ascent();
}
int RIDrawDevice::textWidth( const char* text ) const {
	return m->font->width( text );
}

TextureId RIDrawDevice::createLabel( const char* text, const Colour& colour, unsigned int& width, unsigned int& height ){
	const std::string_view string = text;
	const int textWidth = m->font->width( string ), textHeight = m->font->height();
	if ( textWidth <= 0 || textHeight <= 0 ) {
		width = height = 0;
		return 0;
	}
	std::vector<uint8_t> coverage( size_t( textWidth ) * textHeight );
	float pen = 0;
	for ( size_t at = 0; at < string.size(); )
	{
		const ui::Font::Glyph& glyph = m->font->glyph( ui::utf8::next( string, at ) );
		const int left = int( std::lround( pen ) ) + glyph.left;
		for ( int y = 0; y < glyph.region.h; ++y )
			for ( int x = 0; x < glyph.region.w; ++x )
				if ( left + x >= 0 && left + x < textWidth && glyph.top + y >= 0 && glyph.top + y < textHeight ) {
					uint8_t& pixel = coverage[size_t( glyph.top + y ) * textWidth + left + x];
					pixel = std::max( pixel, m->atlas->row( glyph.region.y + y )[( glyph.region.x + x ) * 4 + 3] );
				}
		pen += glyph.advance;
	}
	width = textWidth + 2;
	height = textHeight + 2;
	const size_t pitch = size_t( width ) * 3 * 4;
	std::vector<uint8_t> pixels( pitch * height );
	const auto byte = []( float value ){
		return uint8_t( std::clamp( value, 0.f, 1.f ) * 255 + .5f );
	};
	renderLabel( width, height, coverage, { byte( colour.r ), byte( colour.g ), byte( colour.b ) }, pixels.data(), pitch );
	renderLabel( width, height, coverage, { 255, 255, 0 }, pixels.data() + size_t( width ) * 4, pitch );
	renderLabel( width, height, coverage, { 255, 128, 0 }, pixels.data() + size_t( width ) * 8, pitch );
	TextureDesc desc;
	desc.width = width * 3;
	desc.height = height;
	desc.pixels = pixels.data();
	desc.filter = Filter::Nearest;
	desc.clamp = true;
	return m->createTexture( desc );
}

/// \brief Memory of the frame slot is used from the start by the first view of a frame.
void RIDrawDevice::Impl::beginFrame(){
	if ( frame == device->frameIndex() ) {
		return;
	}
	frame = device->frameIndex();
	for ( Arena* arena : { &vertices, &records, &segments, &indices } )
		arena->reset( device->frameSlot() );
	if ( atlas->resetIfFull() ) {
		font->forgetGlyphs();
	}
}

// ---- recording

void RIDrawContext::start( View::Target& target, bool overlay ){
	m_target = &target;
	m_overlay = overlay;
	m_samples = overlay ? 1 : target.samples;
	m_stateValid = m_recordValid = false;
	batches.clear();
	states.clear();
	state = State();
	projection = modelview = g_matrix4_identity;
	colour = Colour();
	m_parameters = ProgramParameters();
	// the defaults of GL_LIGHT0
	setLight( Vector3( 0, 0, 1 ), Colour( 0, 0, 0 ), Colour( 1, 1, 1 ) );
}

void RIDrawContext::clear( const Colour* colour, bool depth ){
	if ( batches.empty() || batches.back().type != Batch::Clear ) {
		batches.push_back( { Batch::Clear } );
	}
	Batch& batch = batches.back();
	if ( colour != nullptr ) {
		batch.clearColour = true;
		batch.colour[0] = colour->r;
		batch.colour[1] = colour->g;
		batch.colour[2] = colour->b;
		batch.colour[3] = m_overlay ? 1 : colour->a;
	}
	batch.clearDepth |= depth;
}

void RIDrawContext::setLight( const Vector3& direction, const Colour& ambient, const Colour& diffuse ){
	constexpr float c_globalAmbient = 0.2f; // default of GL_LIGHT_MODEL_AMBIENT
	float length = 0;
	for ( int i = 0; i < 3; ++i )
	{
		m_lightDirection[i] = modelview[i] * direction[0] + modelview[4 + i] * direction[1] + modelview[8 + i] * direction[2];
		length += m_lightDirection[i] * m_lightDirection[i];
	}
	if ( length > 0 ) {
		for ( int i = 0; i < 3; ++i )
			m_lightDirection[i] /= std::sqrt( length );
	}
	const float ambients[3] = { ambient.r, ambient.g, ambient.b }, diffuses[3] = { diffuse.r, diffuse.g, diffuse.b };
	for ( int i = 0; i < 3; ++i )
	{
		m_lightAmbient[i] = ambients[i] + c_globalAmbient;
		m_lightDiffuse[i] = diffuses[i];
	}
	m_stateValid = false;
}

void RIDrawContext::setProgramParameters( const ProgramParameters& parameters ){
	m_parameters = parameters;
	m_recordValid = false;
}

BatchState RIDrawContext::makeState( Kind kind, uint8_t attributes ){
	const bool fixed = state.program == Program::Fixed;
	BatchState batch;
	batch.kind = kind;
	PushConstants& push = batch.push;
	push.viewport[0] = float( m_target->width );
	push.viewport[1] = float( m_target->height );
	uint32_t flags = m_samples << ShiftSamples | ( m_samples > 1 ? FlagMultisample : 0 );

	m_layout = Layout();
	const auto add = [&]( uint8_t attribute, uint32_t flag, uint32_t words ) -> uint32_t {
		if ( !( attributes & attribute ) ) {
			return 0;
		}
		flags |= flag;
		m_layout.words += words;
		return m_layout.words - words;
	};
	m_layout.colour = add( HasColour, FlagColour, 1 );
	m_layout.texcoord = add( HasTexcoord, FlagTexcoord, 2 );
	m_layout.normal = add( HasNormal, FlagNormal, 3 );
	m_layout.tangent = add( HasTangent, FlagTangent, 6 );
	push.layout[0] = m_layout.words;
	push.layout[1] = m_layout.colour;
	push.layout[2] = m_layout.texcoord;
	push.layout[3] = m_layout.normal;

	bool discards = false;
	if ( state.alphaTest && state.alphaCompare != Compare::Always ) {
		flags |= ( 1 + uint32_t( state.alphaCompare ) ) << ShiftAlphaTest;
		push.alphaReference = state.alphaReference;
		discards = true;
	}
	if ( kind == Kind::Triangles && state.polygonStipple ) {
		flags |= FlagPolygonStipple;
		discards = true;
	}
	if ( kind == Kind::Lines ) {
		push.lineWidth = state.lineWidth;
		if ( state.lineStipple != 0xFFFF ) {
			flags |= FlagLineStipple;
			push.lineStipple = state.lineStipple | uint32_t( std::clamp( state.lineStippleFactor, 1, 256 ) ) << 16;
			discards = true;
		}
	}
	else if ( kind != Kind::Triangles ) {
		push.pointSize = state.pointSize;
	}

	const auto setTexture = [&]( int index, TextureId id, bool cube, TextureId fallback ){
		const Texture* texture = m_device.find( id );
		const bool valid = texture != nullptr && texture->cube == cube;
		if ( !valid ) {
			texture = m_device.find( fallback );
		}
		batch.textures[index] = texture;
		batch.samplers[index] = texture->sampler;
		return valid;
	};
	if ( fixed ) {
		if ( setTexture( 0, state.texture, false, m_device.white ) ) {
			flags |= FlagTexture;
		}
		if ( state.lighting ) {
			flags |= FlagLighting | ( state.normalize ? FlagNormalize : 0 );
			std::copy_n( m_lightDirection, 4, push.lightDirection );
			std::copy_n( m_lightAmbient, 4, push.lightAmbient );
			std::copy_n( m_lightDiffuse, 4, push.lightDiffuse );
		}
		if ( !state.smooth && ( attributes & HasColour || state.lighting ) ) {
			flags |= FlagFlat;
		}
		if ( state.fog ) {
			const Fog& fog = state.fogParameters;
			flags |= ( 1 + uint32_t( fog.mode ) ) << ShiftFog;
			for ( int i = 0; i < 4; ++i )
				push.fogColour[i] = fog.colour[i];
			push.fogParameters[0] = fog.density;
			push.fogParameters[1] = fog.start;
			push.fogParameters[2] = fog.end;
		}
	}
	else if ( state.program == Program::Skybox ) {
		setTexture( 0, state.textures[0], true, m_device.blackCube );
	}
	else{
		setTexture( 0, state.program == Program::DepthFill && state.texture != 0 ? state.texture : state.textures[0], false, m_device.black );
	}
	if ( !fixed ) {
		for ( int i = 1; i < c_programTextures; ++i )
			setTexture( i, state.program == Program::Bump ? state.textures[i] : 0, false, m_device.black );
	}
	push.flags = flags;

	PipelineKey& pipeline = batch.pipeline;
	switch ( kind )
	{
	case Kind::Triangles:
		pipeline.shader = !fixed ? state.program == Program::Bump ? ShaderBump : state.program == Program::Skybox ? ShaderSkybox : ShaderDepthFill
		                  : discards ? ShaderTriangleDiscard : ShaderTriangle;
		if ( state.cull ) {
			pipeline.cull = true;
			pipeline.frontClockwise = state.frontClockwise;
		}
		if ( state.offsetFill ) {
			pipeline.offsetFactor = state.offsetFactor;
			pipeline.offsetUnits = state.offsetUnits;
		}
		break;
	case Kind::Lines:
		pipeline.shader = discards ? ShaderLineDiscard : ShaderLine;
		break;
	case Kind::Points:
		pipeline.shader = ShaderPoint;
		break;
	case Kind::OcclusionPoints:
		pipeline.shader = !m_target->hasDepth || m_overlay ? ShaderPoint : m_samples > 1 ? ShaderOcclusionPointMS : ShaderOcclusionPoint;
		break;
	}
	pipeline.colourWrite = state.colourWrite;
	pipeline.alphaWrite = !m_overlay;
	if ( state.blend ) {
		pipeline.blend = true;
		pipeline.blendSrc = state.blendSrc;
		pipeline.blendDst = state.blendDst;
	}
	if ( state.depthTest && m_target->hasDepth && !m_overlay && kind != Kind::OcclusionPoints ) {
		pipeline.depthTest = true;
		pipeline.depthWrite = state.depthWrite;
		pipeline.depthCompare = state.depthCompare;
	}
	return batch;
}

static bool differ( const void* a, const void* b, size_t size ){
	return memcmp( a, b, size ) != 0;
}

/// \brief Finds or creates the state and record for the next vertices.
void RIDrawContext::prepare( Kind kind, const Arrays& arrays ){
	const bool fixed = state.program == Program::Fixed;
	const uint8_t attributes = ( state.colourArray && arrays.colour && fixed ? HasColour : 0 )
	                         | ( arrays.texcoord && ( state.texture != 0 || !fixed ) ? HasTexcoord : 0 )
	                         | ( arrays.normal && ( state.lighting || state.program == Program::Bump ) ? HasNormal : 0 )
	                         | ( arrays.normal && arrays.tangent && arrays.bitangent && state.program == Program::Bump ? HasTangent : 0 );
	if ( !m_stateValid || kind != m_kind || attributes != m_attributes || differ( m_state, &state, sizeof( State ) ) ) {
		memcpy( m_state, &state, sizeof( State ) );
		m_kind = kind;
		m_attributes = attributes;
		m_stateValid = true;
		const BatchState next = makeState( kind, attributes );
		if ( states.empty() || !( next == states.back() ) ) {
			states.push_back( next );
		}
	}
	const uint32_t recordSize = state.program == Program::Bump ? sizeof( Record ) : c_recordSize;
	const bool occlusion = kind == Kind::OcclusionPoints;
	const bool matrices = !m_recordValid || differ( &m_modelview, &modelview, sizeof( Matrix4 ) ) || differ( &m_projection, &projection, sizeof( Matrix4 ) );
	if ( matrices || recordSize > m_recordSize || differ( &m_colour, &colour, sizeof( Colour ) )
	  || occlusion != m_occlusionRecord || ( occlusion && differ( m_recordOccluded, m_occluded, sizeof( m_occluded ) ) ) ) {
		if ( matrices ) {
			writeRecord();
		}
		m_colour = colour;
		m_record.colour[0] = colour.r;
		m_record.colour[1] = colour.g;
		m_record.colour[2] = colour.b;
		m_record.colour[3] = colour.a;
		m_recordSize = recordSize;
		m_recordRange = m_device.records.allocate( m_device.ri(), recordSize, 16 );
		memcpy( m_recordRange.data, &m_record, recordSize );
		m_occlusionRecord = occlusion;
		if ( occlusion ) {
			std::copy_n( m_occluded, 4, m_recordOccluded );
			memcpy( static_cast<Record*>( m_recordRange.data )->extra, m_occluded, sizeof( m_occluded ) );
		}
	}
}

/// \brief Everything of m_record that depends on matrices and program parameters.
void RIDrawContext::writeRecord(){
	m_modelview = modelview;
	m_projection = projection;
	m_recordValid = true;
	m_inverseValid = false;
	m_transform = matrix4_multiplied_by_matrix4( projection, modelview );
	for ( int column = 0; column < 4; ++column )
	{
		const float* c = &m_transform[column * 4];
		m_record.clip[0][column] = c[0];
		m_record.clip[1][column] = c[1];
		m_record.clip[2][column] = ( c[2] + c[3] ) * .5f; // depth 0..1
		m_record.clip[3][column] = c[3];
		m_record.eyeZ[column] = modelview[column * 4 + 2];
	}

	// inverse transpose; GL_RESCALE_NORMAL was always enabled
	const Vector3 x( modelview[0], modelview[1], modelview[2] ), y( modelview[4], modelview[5], modelview[6] ), z( modelview[8], modelview[9], modelview[10] );
	const Vector3 yz = vector3_cross( y, z ), zx = vector3_cross( z, x ), xy = vector3_cross( x, y );
	const float determinant = vector3_dot( x, yz );
	const float length = vector3_length( xy );
	const float scale = length > 0 ? ( determinant < 0 ? -1 : 1 ) / length : 0;
	for ( int row = 0; row < 3; ++row )
	{
		m_record.normal[row][0] = yz[row] * scale;
		m_record.normal[row][1] = zx[row] * scale;
		m_record.normal[row][2] = xy[row] * scale;
	}

	Matrix4 worldToLocal( m_parameters.localToWorld );
	matrix4_affine_invert( worldToLocal );
	Vector3 viewer( m_parameters.viewer ), light( m_parameters.lightOrigin );
	if ( state.program == Program::Bump ) {
		matrix4_transform_point( worldToLocal, viewer );
		matrix4_transform_point( worldToLocal, light );
		const Matrix4 localToLight = matrix4_multiplied_by_matrix4( m_parameters.worldToLight, m_parameters.localToWorld );
		for ( int row = 0; row < 4; ++row )
			for ( int column = 0; column < 4; ++column )
				m_record.lightMatrix[row][column] = localToLight[column * 4 + row];
	}
	for ( int i = 0; i < 3; ++i )
	{
		m_record.extra[i] = viewer[i];
		m_record.lightOrigin[i] = light[i];
		m_record.lightColour[i] = m_parameters.lightColour[i];
	}
}

void RIDrawContext::updateInverse(){
	if ( !m_inverseValid ) {
		m_determinant = invert( m_transform, m_inverse );
		m_inverseValid = true;
	}
}

void RIDrawContext::append( const Chunk* vertices, const Chunk* indices, uint32_t first, uint32_t count ){
	const uint32_t current = uint32_t( states.size() - 1 );
	if ( !batches.empty() ) {
		Batch& last = batches.back();
		if ( last.type == Batch::Draw && last.state == current && last.vertices == vertices && last.records == m_recordRange.chunk
		  && last.indices == indices && last.first + last.count == first ) {
			last.count += count;
			return;
		}
	}
	Batch batch;
	batch.state = current;
	batch.vertices = vertices;
	batch.records = m_recordRange.chunk;
	batch.indices = indices;
	batch.first = first;
	batch.count = count;
	batches.push_back( batch );
}

uint32_t* RIDrawContext::allocateVertices( uint32_t count, Range& range, uint32_t& base ){
	const uint32_t stride = m_layout.words * 4;
	range = m_device.vertices.allocate( m_device.ri(), uint64_t( count ) * stride, stride );
	base = range.offset / stride;
	return static_cast<uint32_t*>( range.data );
}

/// \brief Pixels of a line that the stipple counts. The same as in vsLine() in draw.3d.slang.
float RIDrawContext::linePixels( const float* a, const float* b ) const {
	float clip[2][4];
	for ( int i = 0; i < 4; ++i )
	{
		const float* row = m_record.clip[i];
		clip[0][i] = row[0] * a[0] + row[1] * a[1] + row[2] * a[2] + row[3];
		clip[1][i] = row[0] * b[0] + row[1] * b[1] + row[2] * b[2] + row[3];
	}
	float begin = 0, end = 1;
	const auto clipLine = [&]( float a, float b ){
		if ( a < 0 && b < 0 ) {
			begin = 1;
			end = 0;
		}
		else if ( a < 0 ) {
			begin = std::max( begin, a / ( a - b ) );
		}
		else if ( b < 0 ) {
			end = std::min( end, a / ( a - b ) );
		}
	};
	const auto& p = clip[0];
	const auto& q = clip[1];
	clipLine( p[2], q[2] );
	clipLine( p[3] - p[2], q[3] - q[2] );
	clipLine( p[3] - 1e-6f, q[3] - 1e-6f );
	clipLine( p[3] + p[0], q[3] + q[0] );
	clipLine( p[3] - p[0], q[3] - q[0] );
	clipLine( p[3] + p[1], q[3] + q[1] );
	clipLine( p[3] - p[1], q[3] - q[1] );
	if ( begin >= end ) {
		return 0;
	}
	const float size[2] = { float( m_target->width ), float( m_target->height ) };
	float w[2][2];
	for ( int e = 0; e < 2; ++e )
	{
		const float t = e == 0 ? begin : end;
		const float scale = 1 / ( p[3] + ( q[3] - p[3] ) * t );
		for ( int i = 0; i < 2; ++i )
			w[e][i] = ( ( p[i] + ( q[i] - p[i] ) * t ) * scale * .5f + .5f ) * size[i];
	}
	const float dx = w[1][0] - w[0][0], dy = w[1][1] - w[0][1];
	if ( m_samples > 1 ) {
		return std::max( std::fabs( dx ), std::fabs( dy ) );
	}
	const int x = std::fabs( dy ) > std::fabs( dx ) ? 1 : 0;
	const float major = x == 0 ? dx : dy, minor = x == 0 ? dy : dx;
	if ( major == 0 ) {
		return 0;
	}
	const float slope = minor / major, direction = major > 0 ? 1 : -1;
	const auto lineEnd = [&]( const float* point ){
		const float pixel = std::floor( point[x] ), relative = point[x] - pixel - .5f;
		const float across = point[1 - x] - 1 / 256.f - relative * slope;
		const float v = across - std::floor( across ) - .5f, m = slope * direction;
		const float exit = std::min( ( .5f - v ) / std::max( 1 + m, 1e-6f ), ( .5f + v ) / std::max( 1 - m, 1e-6f ) );
		return ( relative * direction < exit ) == ( direction > 0 ) ? pixel : pixel + 1;
	};
	return std::max( ( lineEnd( w[1] ) - lineEnd( w[0] ) ) * direction, 0.f );
}

/// \brief Culls the outline of a polygon and calculates its depth offset, both from its plane.
/// \return false if it is not visible
template<class Corner>
bool RIDrawContext::examinePolygon( const Attribute& position, uint32_t count, const Corner& corner, float& offset ){
	if ( !state.cull && !state.offsetLine ) {
		return true;
	}
	updateInverse();
	float origin[3], a[3], b[3];
	double normal[3]{};
	readPosition( position, corner( 0 ), origin );
	readPosition( position, corner( 1 ), a );
	for ( uint32_t i = 2; i < count; ++i )
	{
		readPosition( position, corner( i ), b );
		const double u[3] = { double( a[0] ) - origin[0], double( a[1] ) - origin[1], double( a[2] ) - origin[2] };
		const double v[3] = { double( b[0] ) - origin[0], double( b[1] ) - origin[1], double( b[2] ) - origin[2] };
		normal[0] += u[1] * v[2] - u[2] * v[1];
		normal[1] += u[2] * v[0] - u[0] * v[2];
		normal[2] += u[0] * v[1] - u[1] * v[0];
		std::copy_n( b, 3, a );
	}
	const double distance = -( normal[0] * origin[0] + normal[1] * origin[1] + normal[2] * origin[2] );
	// the plane in clip space
	const auto plane = [&]( int column ){
		const double* c = &m_inverse[column * 4];
		return normal[0] * c[0] + normal[1] * c[1] + normal[2] * c[2] + distance * c[3];
	};
	const double z = plane( 2 );
	if ( state.cull && ( z * m_determinant < 0 ) != state.frontClockwise ) {
		return false;
	}
	offset = 0;
	if ( state.offsetLine ) {
		const double slope = z != 0 ? std::max( std::fabs( plane( 0 ) / z ) / m_target->width, std::fabs( plane( 1 ) / z ) / m_target->height ) : 0;
		offset = float( std::clamp( state.offsetFactor * slope + state.offsetUnits * c_depthUnit, -1., 1. ) );
	}
	return true;
}

/// \param source index in the arrays of each of \p vertexCount vertices to copy
/// \param first,indices the primitives use the vertices \p indices[i] - \p first, or i if there are no indices
template<class Source>
void RIDrawContext::drawArrays( Primitive primitive, const Arrays& arrays, uint32_t vertexCount, uint32_t first, uint32_t count, const Source& source, const uint32_t* indices ){
	const Kind kind = primitive == Primitive::Points ? Kind::Points : isLines( primitive ) || !state.fill ? Kind::Lines : Kind::Triangles;
	if ( kind != Kind::Triangles && state.program != Program::Fixed ) { // programs only draw surfaces
		const State saved = state;
		state.program = Program::Fixed;
		drawArrays( primitive, arrays, vertexCount, first, count, source, indices );
		state = saved;
		return;
	}
	prepare( kind, arrays );
	const uint32_t record = m_recordRange.offset / 16;
	RIDevice& device = m_device.ri();
	Range vertices;
	uint32_t base;

	if ( kind == Kind::Points ) {
		uint32_t* out = allocateVertices( count, vertices, base );
		writeVertices( arrays, m_layout, record, out, count, source, source );
		append( vertices.chunk, nullptr, base, count );
		return;
	}

	const auto vertex = [&]( uint32_t i ){ return indices == nullptr ? i : indices[i] - first; };

	if ( kind == Kind::Triangles ) {
		const uint32_t indexCount = triangleIndexCount( primitive, count );
		if ( indexCount == 0 ) {
			return;
		}
		uint32_t* out = allocateVertices( vertexCount, vertices, base );
		writeVertices( arrays, m_layout, record, out, vertexCount, source, source );
		const Range range = m_device.indices.allocate( device, uint64_t( indexCount ) * 4, 4 );
		if ( indices == nullptr ) {
			writeTriangles( primitive, count, static_cast<uint32_t*>( range.data ), [base]( uint32_t i ){ return base + i; } );
		}
		else{
			writeTriangles( primitive, count, static_cast<uint32_t*>( range.data ), [offset = base - first, indices]( uint32_t i ){ return offset + indices[i]; } );
		}
		append( vertices.chunk, range.chunk, range.offset / 4, indexCount );
		return;
	}

	const bool stipple = state.lineStipple != 0xFFFF;
	const auto length = [&]( uint32_t a, uint32_t b ){
		float p[3], q[3];
		readPosition( arrays.position, source( vertex( a ) ), p );
		readPosition( arrays.position, source( vertex( b ) ), q );
		return linePixels( p, q );
	};

	if ( isLines( primitive ) ) {
		const uint32_t segmentCount = primitive == Primitive::Lines ? count / 2 : count < 2 ? 0 : primitive == Primitive::LineLoop ? count : count - 1;
		if ( segmentCount == 0 ) {
			return;
		}
		uint32_t* out = allocateVertices( vertexCount, vertices, base );
		writeVertices( arrays, m_layout, record, out, vertexCount, source, source );
		const Range range = m_device.segments.allocate( device, uint64_t( segmentCount ) * sizeof( Segment ), sizeof( Segment ) );
		Segment* segment = static_cast<Segment*>( range.data );
		if ( primitive == Primitive::Lines ) {
			for ( uint32_t i = 0; i < segmentCount; ++i )
				segment[i] = { base + vertex( i * 2 ), base + vertex( i * 2 + 1 ), 0, 0 };
		}
		else{
			float distance = 0;
			for ( uint32_t i = 0; i < segmentCount; ++i )
			{
				const uint32_t next = i + 1 == count ? 0 : i + 1;
				segment[i] = { base + vertex( i ), base + vertex( next ), distance, 0 };
				if ( stipple ) {
					distance += length( i, next );
				}
			}
		}
		append( vertices.chunk, range.chunk, range.offset / sizeof( Segment ), segmentCount );
		return;
	}

	// outlines of polygons
	uint32_t edgeCount = 0;
	forEachPolygon( primitive, count, [&]( uint32_t corners, const auto&, uint32_t ){ edgeCount += corners; } );
	if ( edgeCount == 0 ) {
		return;
	}
	const bool edgeFlags = arrays.edges != nullptr && ( primitive == Primitive::Triangles || primitive == Primitive::Quads || primitive == Primitive::Polygon );
	const bool flat = ( states.back().push.flags & FlagFlat ) != 0;
	const Range range = m_device.segments.allocate( device, uint64_t( edgeCount ) * sizeof( Segment ), sizeof( Segment ) );
	Segment* segment = static_cast<Segment*>( range.data );
	if ( !flat ) {
		uint32_t* out = allocateVertices( vertexCount, vertices, base );
		writeVertices( arrays, m_layout, record, out, vertexCount, source, source );
	}
	else{ // all edges have the colour of one vertex, so polygons can't share vertices
		std::vector<uint32_t> positions, colours;
		positions.reserve( edgeCount );
		colours.reserve( edgeCount );
		forEachPolygon( primitive, count, [&]( uint32_t corners, const auto& corner, uint32_t provoking ){
			positions.insert( positions.end(), corners, 0 );
			for ( uint32_t i = 0; i < corners; ++i )
				positions[positions.size() - corners + i] = source( vertex( corner( i ) ) );
			colours.insert( colours.end(), corners, source( vertex( provoking ) ) );
		} );
		uint32_t* out = allocateVertices( edgeCount, vertices, base );
		writeVertices( arrays, m_layout, record, out, edgeCount, [&]( uint32_t i ){ return positions[i]; }, [&]( uint32_t i ){ return colours[i]; } );
	}
	uint32_t segmentCount = 0, copied = 0;
	forEachPolygon( primitive, count, [&]( uint32_t corners, const auto& corner, uint32_t ){
		const auto cornerSource = [&]( uint32_t i ){ return source( vertex( corner( i ) ) ); };
		const auto cornerVertex = [&]( uint32_t i ){ return base + ( flat ? copied + i : vertex( corner( i ) ) ); };
		float offset = 0;
		if ( examinePolygon( arrays.position, corners, cornerSource, offset ) ) {
			float distance = 0;
			for ( uint32_t i = 0; i < corners; ++i )
			{
				const uint32_t next = i + 1 == corners ? 0 : i + 1;
				if ( edgeFlags && arrays.edges[cornerSource( i )] == 0 ) {
					continue;
				}
				segment[segmentCount++] = { cornerVertex( i ), cornerVertex( next ), distance, offset };
				if ( stipple ) {
					distance += length( corner( i ), corner( next ) );
				}
			}
		}
		copied += corners;
	} );
	Arena::shrink( range, segmentCount * sizeof( Segment ) );
	if ( segmentCount != 0 ) {
		append( vertices.chunk, range.chunk, range.offset / sizeof( Segment ), segmentCount );
	}
}

void RIDrawContext::draw( Primitive primitive, const Arrays& arrays, std::size_t first, std::size_t count ){
	if ( count != 0 && arrays.position ) {
		const uint32_t offset = uint32_t( first );
		drawArrays( primitive, arrays, uint32_t( count ), 0, uint32_t( count ), [offset]( uint32_t i ){ return offset + i; }, nullptr );
	}
}

void RIDrawContext::drawIndexed( Primitive primitive, const Arrays& arrays, const uint32_t* indices, std::size_t count ){
	if ( count == 0 || !arrays.position ) {
		return;
	}
	const auto [least, greatest] = std::minmax_element( indices, indices + count );
	const uint32_t first = *least;
	const size_t range = size_t( *greatest ) - first + 1;
	if ( primitive != Primitive::Points && range <= count * 2 ) {
		drawArrays( primitive, arrays, uint32_t( range ), first, uint32_t( count ), [first]( uint32_t i ){ return first + i; }, indices );
	}
	else{ // only a small part of the vertices is used
		drawArrays( primitive, arrays, uint32_t( count ), 0, uint32_t( count ), [indices]( uint32_t i ){ return indices[i]; }, nullptr );
	}
}

void RIDrawContext::drawOcclusionPoints( const Attribute& position, std::size_t count, const Colour& visible, const Colour& occluded ){
	if ( count == 0 || !position ) {
		return;
	}
	const State savedState = state;
	const Colour savedColour = colour;
	state.program = Program::Fixed;
	state.texture = 0;
	state.colourArray = state.lighting = false;
	colour = visible;
	Arrays arrays;
	arrays.position = position;
	m_occluded[0] = occluded.r;
	m_occluded[1] = occluded.g;
	m_occluded[2] = occluded.b;
	m_occluded[3] = occluded.a;
	prepare( Kind::OcclusionPoints, arrays );
	Range vertices;
	uint32_t base;
	uint32_t* out = allocateVertices( uint32_t( count ), vertices, base );
	const auto source = []( uint32_t i ){ return i; };
	writeVertices( arrays, m_layout, m_recordRange.offset / 16, out, uint32_t( count ), source, source );
	append( vertices.chunk, nullptr, base, uint32_t( count ) );
	state = savedState;
	colour = savedColour;
}

void RIDrawContext::drawText( const Vector3& position, const char* text ){
	const Matrix4 transform = matrix4_multiplied_by_matrix4( projection, modelview );
	float clip[4];
	for ( int i = 0; i < 4; ++i )
		clip[i] = transform[i] * position[0] + transform[4 + i] * position[1] + transform[8 + i] * position[2] + transform[12 + i];
	const float limit = clip[3] * 1.00001f; // positions at the border are visible
	if ( clip[3] <= 0 || std::fabs( clip[0] ) > limit || std::fabs( clip[1] ) > limit || std::fabs( clip[2] ) > limit ) {
		return;
	}
	const auto pixel = [&]( int axis, uint32_t size ){ // the first one whose centre is not before the position
		return std::ceil( ( clip[axis] / clip[3] * .5f + .5f ) * size - .501f );
	};
	// The callers expect the bottom of the line, not the baseline, at the position, like with the display lists of GLFont.
	float pen = pixel( 0, m_target->width );
	const float top = pixel( 1, m_target->height ) + m_device.font->height();

	const MatrixScope matrices( *this );
	const State savedState = state;
	pixelMatrices();
	state = State();
	state.blend = true;
	state.texture = m_device.atlasTexture;

	struct Corner
	{
		float x, y, u, v;
	};
	std::vector<Corner> corners;
	const std::string_view string = text;
	for ( size_t at = 0; at < string.size(); )
	{
		const ui::Font::Glyph& glyph = m_device.font->glyph( ui::utf8::next( string, at ) );
		if ( glyph.region ) {
			constexpr float texel = 1.f / ui::Atlas::c_size;
			const float x0 = std::round( pen ) + glyph.left, y0 = top - glyph.top, x1 = x0 + glyph.region.w, y1 = y0 - glyph.region.h;
			const float u0 = glyph.region.x * texel, v0 = glyph.region.y * texel;
			const float u1 = u0 + glyph.region.w * texel, v1 = v0 + glyph.region.h * texel;
			corners.insert( corners.end(), { { x0, y0, u0, v0 }, { x1, y0, u1, v0 }, { x1, y1, u1, v1 }, { x0, y1, u0, v1 } } );
		}
		pen += glyph.advance;
	}
	if ( !corners.empty() ) {
		Arrays arrays;
		arrays.position = { &corners[0].x, sizeof( Corner ), Attribute::Float2 };
		arrays.texcoord = { &corners[0].u, sizeof( Corner ), Attribute::Float2 };
		draw( Primitive::Quads, arrays, 0, corners.size() );
	}
	state = savedState;
}

// ---- execution

static RIGraphicsPipelineDesc pipelineDesc( const PipelineKey& key, uint32_t samples, bool depth ){
	RIGraphicsPipelineDesc desc{};
	desc.sampleCount = samples;
	desc.raster.cullMode = key.cull ? RI_CULL_MODE_BACK : RI_CULL_MODE_NONE;
	desc.raster.frontFace = key.frontClockwise ? RI_FRONT_FACE_CLOCKWISE : RI_FRONT_FACE_COUNTER_CLOCKWISE;
	desc.raster.depthBiasEnable = key.offsetFactor != 0 || key.offsetUnits != 0;
	desc.raster.depthBiasConstant = key.offsetUnits;
	desc.raster.depthBiasSlope = key.offsetFactor;
	desc.depthStencil.depthTest = key.depthTest;
	desc.depthStencil.depthWrite = key.depthWrite;
	desc.depthStencil.depthCompare = compareFunction( key.depthCompare );
	desc.blendCount = 1;
	RIBlendAttachmentDesc& blend = desc.blend[0];
	blend.blendEnable = key.blend;
	blend.srcColor = blendFactor( key.blendSrc, false );
	blend.dstColor = blendFactor( key.blendDst, false );
	blend.srcAlpha = blendFactor( key.blendSrc, true );
	blend.dstAlpha = blendFactor( key.blendDst, true );
	blend.writeMask = !key.colourWrite ? RI_COLOR_WRITE_NONE : key.alphaWrite ? RI_COLOR_WRITE_RGBA : RI_COLOR_WRITE_RGB;
	desc.renderTarget.colorCount = 1;
	desc.renderTarget.colorFormats[0] = c_colourFormat;
	desc.renderTarget.depthFormat = depth ? c_depthFormat : RI_FORMAT_UNKNOWN;
	return desc;
}

void RIDrawDevice::Impl::run( RICmd& cmd, View::Target& target, bool overlay ){
	RIDevice& device = ri();
	upload( cmd );
	for ( Arena* arena : { &vertices, &records, &segments, &indices } )
		arena->flush( device );

	enum { None, Main, Occlusion } pass = None;
	bool passDepth = false;
	bool clearColour = target.fresh && !overlay, clearDepth = clearColour && target.hasDepth;
	float clearValue[4] = { 0, 0, 0, 1 };
	const uint32_t samples = overlay ? 1 : target.samples;

	// what is bound in the open pass
	const RIProgram* boundProgram{};
	PipelineKey boundPipeline;
	uint32_t boundState = ~0u;
	const Batch* boundBatch{};
	const Texture* boundTextures[c_programTextures]{};
	const Sampler* boundSamplers[c_programTextures]{};

	const auto end = [&]{
		if ( pass != None ) {
			cmd.mtl_endRecording( &device );
			cmd.vk_d3d12_endRendering( &device );
			pass = None;
		}
	};
	const auto beginRendering = [&]( RITextureView& view, bool depth, bool discard ){
		RIRenderingAttachment colourAttachment{}, depthAttachment{};
		colourAttachment.view = view;
		colourAttachment.loadOp = clearColour ? RI_ATTACHMENT_LOAD_OP_CLEAR : discard ? RI_ATTACHMENT_LOAD_OP_DONT_CARE : RI_ATTACHMENT_LOAD_OP_LOAD;
		colourAttachment.storeOp = RI_ATTACHMENT_STORE_OP_STORE;
		std::copy_n( clearValue, 4, colourAttachment.clearValue.color );
		clearColour = false;
		RIBeginRenderingDesc desc{};
		desc.renderArea.width = target.width;
		desc.renderArea.height = target.height;
		desc.colorCount = 1;
		desc.colors = &colourAttachment;
		if ( depth ) {
			depthAttachment.view = target.depth.view;
			depthAttachment.loadOp = clearDepth ? RI_ATTACHMENT_LOAD_OP_CLEAR : RI_ATTACHMENT_LOAD_OP_LOAD;
			depthAttachment.storeOp = RI_ATTACHMENT_STORE_OP_STORE;
			depthAttachment.clearValue.depth = 1;
			clearDepth = false;
			desc.depthStencil = &depthAttachment;
		}
		cmd.vk_d3d12_beginRendering( &device, desc );
		cmd.mtl_beginRecording( &device, desc );
		RIViewport viewport{};
		viewport.y = float( target.height );
		viewport.width = float( target.width );
		viewport.height = -float( target.height );
		viewport.depthMax = 1;
		cmd.setViewport( &device, viewport );
		cmd.setScissor( &device, desc.renderArea );
		passDepth = depth;
		boundProgram = nullptr;
		boundState = ~0u;
		boundBatch = nullptr;
	};
	const auto beginMain = [&]{
		if ( pass == Main ) {
			return;
		}
		end();
		if ( overlay ) {
			beginRendering( target.output.view, false, false );
		}
		else{
			transition( cmd, target.colour.texture, target.colour.state, RI_RESOURCE_STATE_RENDER_TARGET );
			if ( target.hasDepth ) {
				transition( cmd, target.depth.texture, target.depth.state, RI_RESOURCE_STATE_DEPTH_WRITE, RI_BARRIER_ASPECT_DEPTH );
			}
			beginRendering( target.colour.view, target.hasDepth, false );
		}
		pass = Main;
	};
	const auto beginOcclusion = [&]{
		if ( pass == Occlusion ) {
			return;
		}
		if ( clearColour || clearDepth ) {
			beginMain();
		}
		end();
		transition( cmd, target.colour.texture, target.colour.state, RI_RESOURCE_STATE_RENDER_TARGET );
		transition( cmd, target.depth.texture, target.depth.state, RI_RESOURCE_STATE_SHADER_RESOURCE, RI_BARRIER_ASPECT_DEPTH );
		beginRendering( target.colour.view, false, false );
		pass = Occlusion;
	};
	const auto resolve = [&]{ // leaves the pass open
		end();
		transition( cmd, target.colour.texture, target.colour.state, RI_RESOURCE_STATE_SHADER_RESOURCE );
		transition( cmd, target.output.texture, target.output.state, RI_RESOURCE_STATE_RENDER_TARGET );
		beginRendering( target.output.view, false, true );
		PipelineKey key;
		key.shader = target.samples > 1 ? ShaderResolve : ShaderCopy;
		key.colourWrite = key.alphaWrite = true;
		RIProgram& program = programs[key.shader];
		program.bindPipeline( &device, &cmd, HASH_INITIAL_VALUE, "resolve", pipelineDesc( key, 1, false ) );
		if ( target.samples > 1 ) {
			cmd.vk_d3d12_setPushConstants( &device, program, 0, sizeof( target.samples ), &target.samples );
		}
		resolveBindings[0].descriptor = target.colour.descriptor;
		program.bindDescriptors( &device, &cmd, frame, resolveBindings.data(), resolveBindings.size() );
		cmd.draw( &device, 3, 1, 0, 0 );
		pass = Main;
	};

	if ( overlay ) {
		if ( target.fresh ) { // nothing to copy
			transition( cmd, target.output.texture, target.output.state, RI_RESOURCE_STATE_RENDER_TARGET );
			clearColour = true;
			beginMain();
		}
		else{
			resolve();
		}
	}

	std::vector<BatchState>& states = context->states;
	for ( const Batch& batch : context->batches )
	{
		if ( batch.type == Batch::Clear ) {
			end();
			if ( batch.clearColour ) {
				clearColour = true;
				std::copy_n( batch.colour, 4, clearValue );
			}
			clearDepth |= batch.clearDepth && target.hasDepth && !overlay;
			continue;
		}
		BatchState& state = states[batch.state];
		if ( state.pipeline.shader == ShaderOcclusionPoint || state.pipeline.shader == ShaderOcclusionPointMS ) {
			beginOcclusion();
		}
		else if ( pass != Occlusion || state.pipeline.depthTest ) { // passes are expensive, so stay in it while the depth is not needed
			beginMain();
		}

		RIProgram& program = programs[state.pipeline.shader];
		const bool otherProgram = boundProgram != &program;
		if ( otherProgram || !( boundPipeline == state.pipeline ) ) {
			program.bindPipeline( &device, &cmd, HASH_INITIAL_VALUE, "draw", pipelineDesc( state.pipeline, samples, passDepth ) );
			boundProgram = &program;
			boundPipeline = state.pipeline;
		}
		if ( otherProgram || boundBatch == nullptr || boundBatch->vertices != batch.vertices || boundBatch->records != batch.records || boundBatch->indices != batch.indices
		  || !std::equal( boundTextures, boundTextures + c_programTextures, state.textures ) || !std::equal( boundSamplers, boundSamplers + c_programTextures, state.samplers ) ) {
			const bool fixed = state.pipeline.shader < ShaderDepthFill;
			Bindings& bindings = fixed ? fixedBindings : programBindings;
			bindings[0].descriptor = batch.vertices->descriptor;
			bindings[1].descriptor = batch.records->descriptor;
			// all resources of a shader file have to be bound, also if they are not used
			if ( fixed ) {
				bindings[2].descriptor = state.samplers[0]->descriptor;
				bindings[3].descriptor = state.textures[0]->descriptor;
				bindings[4].descriptor = state.kind == Kind::Lines ? batch.indices->descriptor : batch.vertices->descriptor;
				bindings[5].descriptor = pass == Occlusion ? target.depth.descriptor : RIDescriptor();
			}
			else{
				const bool cube = state.pipeline.shader == ShaderSkybox;
				for ( int i = 0; i < c_programTextures; ++i )
				{
					bindings[2 + i].descriptor = state.samplers[i]->descriptor;
					bindings[2 + c_programTextures + i].descriptor = ( cube ? find( black ) : state.textures[i] )->descriptor;
				}
				bindings[2 + c_programTextures * 2].descriptor = ( cube ? state.textures[0] : find( blackCube ) )->descriptor;
			}
			program.bindDescriptors( &device, &cmd, frame, bindings.data(), bindings.size() );
			if ( state.kind == Kind::Triangles ) {
				cmd.bindIndexBuffer( &device, const_cast<RIBuffer*>( &batch.indices->buffer ), 0, RI_INDEX_TYPE_32 );
			}
			else{
				cmd.bindIndexBuffer( &device, &quadIndices, 0, RI_INDEX_TYPE_32 );
			}
			std::copy_n( state.textures, c_programTextures, boundTextures );
			std::copy_n( state.samplers, c_programTextures, boundSamplers );
			boundBatch = &batch;
		}
		if ( state.kind == Kind::Triangles ) {
			if ( otherProgram || boundState != batch.state ) {
				cmd.vk_d3d12_setPushConstants( &device, program, 0, sizeof( state.push ), &state.push );
			}
			cmd.drawIndexed( &device, batch.count, 1, batch.first, 0, 0 );
		}
		else{
			for ( uint32_t done = 0; done < batch.count; done += c_quadSlice )
			{
				state.push.first = batch.first + done;
				cmd.vk_d3d12_setPushConstants( &device, program, 0, sizeof( state.push ), &state.push );
				cmd.drawIndexed( &device, std::min( batch.count - done, c_quadSlice ) * 6, 1, 0, 0, 0 );
			}
		}
		boundState = batch.state;
	}
	if ( clearColour || clearDepth ) {
		beginMain();
	}
	if ( !overlay ) {
		resolve();
		target.fresh = false;
	}
	end();
	transition( cmd, target.output.texture, target.output.state, RI_RESOURCE_STATE_SHADER_RESOURCE );
	context->batches.clear();
}

// ---- view

View::View( RIDrawDevice& device ) : m_device( device ){
}

View::~View(){
	release();
}

void View::release(){
	if ( m_target ) {
		m_device.m->device->release( [device = &m_device.m->ri(), target = std::shared_ptr<Target>( std::move( m_target ) )]{
			for ( Target::Attachment* attachment : { &target->colour, &target->depth, &target->output } )
				if ( !attachment->texture.isEmpty() ) {
					attachment->view.dispose( device );
					attachment->readView.dispose( device );
					attachment->texture.dispose( device );
				}
		} );
	}
}

bool View::resize( uint32_t width, uint32_t height, uint32_t samples, bool depth ){
	RIDevice& device = m_device.m->ri();
	const RIPhysicalAdapter& adapter = device.physicalAdapter;
	width = std::clamp<uint32_t>( width, 1, adapter.texture2DMaxDim );
	height = std::clamp<uint32_t>( height, 1, adapter.texture2DMaxDim );
	uint32_t supported = 1;
	const uint32_t most = std::min<uint32_t>( { samples, 8, adapter.colorSampleMaxNum, adapter.depthSampleMaxNum } );
	while ( supported * 2 <= most )
		supported *= 2;
	if ( m_target && m_target->width == width && m_target->height == height && m_target->samples == supported && m_target->hasDepth == depth ) {
		return false;
	}
	release();
	m_target = std::make_unique<Target>();
	m_target->width = width;
	m_target->height = height;
	m_target->samples = supported;
	m_target->hasDepth = depth;

	const auto createView = [&]( RITexture& texture, RITextureViewType_e type ){
		RITextureViewDesc desc{};
		desc.viewType = type;
		desc.format = texture.format;
		desc.mipNum = desc.layerNum = 1;
		return RITextureView::create( &device, &texture, desc );
	};
	const auto create = [&]( Target::Attachment& attachment, RI_Format_e format, uint32_t count, uint32_t usage, RITextureViewType_e type ){
		RITextureDesc desc{};
		desc.type = RI_TEXTURE_2D;
		desc.format = format;
		desc.width = width;
		desc.height = height;
		desc.sampleCount = count;
		desc.usage = usage | RI_USAGE_SHADER_RESOURCE;
		attachment.texture = RITexture::create( &device, desc );
		attachment.view = createView( attachment.texture, type );
		attachment.readView = createView( attachment.texture, RI_VIEWTYPE_SHADER_RESOURCE_2D );
		attachment.descriptor = RIDescriptor::sampledImage( &device, &attachment.readView );
	};
	create( m_target->colour, c_colourFormat, supported, RI_USAGE_COLOR_ATTACHMENT, RI_VIEWTYPE_COLOR_ATTACHMENT );
	if ( depth ) {
		create( m_target->depth, c_depthFormat, supported, RI_USAGE_DEPTH_STENCIL_ATTACHMENT, RI_VIEWTYPE_DEPTH_STENCIL_ATTACHMENT );
	}
	create( m_target->output, c_colourFormat, 1, RI_USAGE_COLOR_ATTACHMENT | RI_USAGE_TRANSFER_SRC, RI_VIEWTYPE_COLOR_ATTACHMENT );
	return true;
}

void View::render( RICmd& cmd, const std::function<void( DrawContext& )>& draw ){
	RIDrawDevice::Impl& device = *m_device.m;
	device.beginFrame();
	device.context->start( *m_target, false );
	draw( *device.context );
	device.run( cmd, *m_target, false );
}

void View::overlay( RICmd& cmd, const std::function<void( DrawContext& )>& draw ){
	RIDrawDevice::Impl& device = *m_device.m;
	device.beginFrame();
	device.context->start( *m_target, true );
	draw( *device.context );
	device.run( cmd, *m_target, true );
}

RITextureView& View::textureView(){
	return m_target->output.readView;
}
RITexture& View::texture(){
	return m_target->output.texture;
}
uint32_t View::width() const {
	return m_target ? m_target->width : 0;
}
uint32_t View::height() const {
	return m_target ? m_target->height : 0;
}
uint32_t View::samples() const {
	return m_target ? m_target->samples : 0;
}
}
