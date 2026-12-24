// Shared by the shaders of gfx::RIDrawDevice, see libs/gfx/draw_ri.cpp, which has the same structures.
//
// Vertices are fetched from a buffer of words. One vertex is, in this order:
// position (3), record of its draw call in gRecords (1), colour (1), texture coordinates (2), normal (3), tangent (3), bitangent (3).
// Only the first two are always there, gPushConstants.layout and the flags tell what follows.

static const uint FLAG_COLOUR = 1; // vertices have colours
static const uint FLAG_TEXCOORD = 2;
static const uint FLAG_NORMAL = 4;
static const uint FLAG_TANGENT = 8;
static const uint FLAG_FLAT = 0x10;
static const uint FLAG_LIGHTING = 0x20;
static const uint FLAG_NORMALIZE = 0x40;
static const uint FLAG_TEXTURE = 0x80;
static const uint FLAG_POLYGON_STIPPLE = 0x100;
static const uint FLAG_LINE_STIPPLE = 0x200;
static const uint FLAG_MULTISAMPLE = 0x400;
static const uint SHIFT_FOG = 12; // 2 bits: 0 none, 1 linear, 2 exp, 3 exp2
static const uint SHIFT_ALPHA_TEST = 16; // 4 bits: 0 none, 1 + gfx::Compare
static const uint SHIFT_SAMPLES = 24; // of the target

struct PushConstants
{
	float2 viewport; // pixels
	float lineWidth;
	float pointSize;
	uint flags;
	uint lineStipple; // pattern, factor << 16
	float alphaReference;
	uint first; // first segment or point
	uint4 layout; // words of a vertex; words before colour, texture coordinates and normal
	float4 fogColour;
	float4 fogParameters; // density, start, end
	float4 lightDirection; // eye coordinates, normalized
	float4 lightAmbient; // includes the global ambient light
	float4 lightDiffuse;
};

[vk::push_constant]
PushConstants gPushConstants;

[vk::binding(0, 0)]
StructuredBuffer<uint> gVertices;
[vk::binding(1, 0)]
StructuredBuffer<float4> gRecords;

// One draw call. Positions in gRecords are in units of float4.
static const uint RECORD_CLIP = 0; // rows of projection * modelview with depth 0..1
static const uint RECORD_EYE_Z = 4; // row of modelview
static const uint RECORD_NORMAL = 5; // rows of the normal matrix
static const uint RECORD_COLOUR = 8;
static const uint RECORD_EXTRA = 9; // occluded colour of points; program parameters

struct Vertex
{
	float3 position;
	uint record;
	float4 colour;
	float2 texcoord;
};

float3 loadFloat3( uint word )
{
	return asfloat( uint3( gVertices[word], gVertices[word + 1], gVertices[word + 2] ) );
}

float4 clipPosition( uint record, float3 position )
{
	const float4 p = float4( position, 1 );
	return float4( dot( gRecords[record], p ), dot( gRecords[record + 1], p ), dot( gRecords[record + 2], p ), dot( gRecords[record + 3], p ) );
}

float eyeZ( uint record, float3 position )
{
	return dot( gRecords[record + RECORD_EYE_Z], float4( position, 1 ) );
}

float4 unpackColour( uint c )
{
	return float4( c & 255, ( c >> 8 ) & 255, ( c >> 16 ) & 255, c >> 24 ) / 255;
}

Vertex loadVertex( uint index )
{
	const uint flags = gPushConstants.flags;
	const uint word = index * gPushConstants.layout.x;
	Vertex v;
	v.position = loadFloat3( word );
	v.record = gVertices[word + 3];
	v.colour = ( flags & FLAG_COLOUR ) != 0 ? unpackColour( gVertices[word + gPushConstants.layout.y] ) : gRecords[v.record + RECORD_COLOUR];
	v.texcoord = 0;
	if ( ( flags & FLAG_TEXCOORD ) != 0 ) {
		const uint at = word + gPushConstants.layout.z;
		v.texcoord = asfloat( uint2( gVertices[at], gVertices[at + 1] ) );
	}
	if ( ( flags & FLAG_LIGHTING ) != 0 ) {
		float3 normal = float3( 0, 0, 1 );
		if ( ( flags & FLAG_NORMAL ) != 0 ) {
			normal = loadFloat3( word + gPushConstants.layout.w );
		}
		const uint rows = v.record + RECORD_NORMAL;
		normal = float3( dot( gRecords[rows].xyz, normal ), dot( gRecords[rows + 1].xyz, normal ), dot( gRecords[rows + 2].xyz, normal ) );
		if ( ( flags & FLAG_NORMALIZE ) != 0 ) {
			normal *= rsqrt( max( dot( normal, normal ), 1e-30 ) );
		}
		const float3 light = gPushConstants.lightAmbient.rgb + gPushConstants.lightDiffuse.rgb * max( dot( normal, gPushConstants.lightDirection.xyz ), 0 );
		v.colour.rgb *= light;
	}
	v.colour = saturate( v.colour );
	return v;
}

bool compare( uint function, float a, float b )
{
	switch ( function )
	{
	case 0: return false;
	case 1: return a < b;
	case 2: return a == b;
	case 3: return a <= b;
	case 4: return a > b;
	case 5: return a != b;
	case 6: return a >= b;
	default: return true;
	}
}

// Alpha test and polygon stipple, false: discard. Position is SV_Position.
bool fragmentTest( float2 position, float alpha )
{
	const uint flags = gPushConstants.flags;
	const uint function = ( flags >> SHIFT_ALPHA_TEST ) & 15;
	if ( function != 0 ) {
		// values that come from 8 bit textures compare as if exact
		const bool equal = abs( alpha - gPushConstants.alphaReference ) < 1e-4;
		if ( !compare( function - 1, equal ? gPushConstants.alphaReference : alpha, gPushConstants.alphaReference ) ) {
			return false;
		}
	}
	if ( ( flags & FLAG_POLYGON_STIPPLE ) != 0 ) {
		const uint2 pixel = uint2( float2( position.x, gPushConstants.viewport.y - position.y ) );
		return ( ( pixel.x + pixel.y ) & 1 ) == 0;
	}
	return true;
}
