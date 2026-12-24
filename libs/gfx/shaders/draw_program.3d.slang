// gfx::Program other than Fixed: ports of the shaders that were in setup/data/tools/gl.
// The bump shader is by Robert Beckebans, LGPL 2.1 or later.

#include "draw_common.slang"

[vk::binding(2, 0)]
SamplerState sampler0;
[vk::binding(3, 0)]
SamplerState sampler1;
[vk::binding(4, 0)]
SamplerState sampler2;
[vk::binding(5, 0)]
SamplerState sampler3;
[vk::binding(6, 0)]
SamplerState sampler4;
[vk::binding(7, 0)]
Texture2D<float4> texture0;
[vk::binding(8, 0)]
Texture2D<float4> texture1;
[vk::binding(9, 0)]
Texture2D<float4> texture2;
[vk::binding(10, 0)]
Texture2D<float4> texture3;
[vk::binding(11, 0)]
Texture2D<float4> texture4;
[vk::binding(12, 0)]
TextureCube<float4> cubeMap;

static const uint RECORD_VIEWER = RECORD_EXTRA; // in object coordinates, like the light
static const uint RECORD_LIGHT_ORIGIN = RECORD_EXTRA + 1;
static const uint RECORD_LIGHT_COLOUR = RECORD_EXTRA + 2;
static const uint RECORD_LIGHT_MATRIX = RECORD_EXTRA + 3; // rows

// ---- depth fill

struct DepthFillVaryings
{
	float4 position : SV_Position;
	float2 texcoord : TEXCOORD0;
};

[shader("vertex")]
DepthFillVaryings vsDepthFill( uint index : SV_VertexID )
{
	const Vertex v = loadVertex( index );
	DepthFillVaryings output;
	output.position = clipPosition( v.record, v.position );
	output.texcoord = v.texcoord;
	return output;
}

[shader("fragment")]
float4 psDepthFill( DepthFillVaryings input ) : SV_Target
{
	const float4 colour = float4( 0, 0, 0, texture0.Sample( sampler0, input.texcoord ).a );
	if ( !fragmentTest( input.position.xy, colour.a ) ) {
		discard;
	}
	return colour;
}

// ---- skybox

struct SkyboxVaryings
{
	float4 position : SV_Position;
	float3 direction : TEXCOORD0;
};

[shader("vertex")]
SkyboxVaryings vsSkybox( uint index : SV_VertexID )
{
	const Vertex v = loadVertex( index );
	SkyboxVaryings output;
	output.position = clipPosition( v.record, v.position );
	output.direction = v.position - gRecords[v.record + RECORD_VIEWER].xyz;
	return output;
}

[shader("fragment")]
float4 psSkybox( SkyboxVaryings input ) : SV_Target
{
	// doing rotation/flip to fix skybox orientation
	const float4 colour = cubeMap.Sample( sampler0, float3( -input.direction.y, input.direction.z, input.direction.x ) );
	if ( !fragmentTest( input.position.xy, colour.a ) ) {
		discard;
	}
	return colour;
}

// ---- bump mapping with a point light

struct BumpVaryings
{
	float4 position : SV_Position;
	float3 vertex : TEXCOORD0;
	float2 texcoord : TEXCOORD1;
	float4 attenuation : TEXCOORD2;
	float3 tangent : TEXCOORD3; // rows of the object to tangent space matrix
	float3 bitangent : TEXCOORD4;
	float3 normal : TEXCOORD5;
	nointerpolation uint record : TEXCOORD6;
};

[shader("vertex")]
BumpVaryings vsBump( uint index : SV_VertexID )
{
	const uint flags = gPushConstants.flags;
	const Vertex v = loadVertex( index );
	const uint normal = index * gPushConstants.layout.x + gPushConstants.layout.w;
	const float4 p = float4( v.position, 1 );
	const uint rows = v.record + RECORD_LIGHT_MATRIX;
	BumpVaryings output;
	output.position = clipPosition( v.record, v.position );
	output.vertex = v.position;
	output.texcoord = v.texcoord;
	output.attenuation = float4( dot( gRecords[rows], p ), dot( gRecords[rows + 1], p ), dot( gRecords[rows + 2], p ), dot( gRecords[rows + 3], p ) );
	output.normal = float3( 0, 0, 1 );
	output.tangent = float3( 1, 0, 0 );
	output.bitangent = float3( 0, 1, 0 );
	if ( ( flags & FLAG_NORMAL ) != 0 ) {
		output.normal = loadFloat3( normal );
	}
	if ( ( flags & FLAG_TANGENT ) != 0 ) {
		output.tangent = loadFloat3( normal + 3 );
		output.bitangent = loadFloat3( normal + 6 );
	}
	output.record = v.record;
	return output;
}

// Weight of a texture which is clamped to a black border, sampled with a sampler that clamps to the edge.
float border( float coordinate, float size )
{
	const float texel = coordinate * size;
	return saturate( min( texel, size - texel ) + 0.5 );
}

[shader("fragment")]
float4 psBump( BumpVaryings input ) : SV_Target
{
	const float3 viewer = gRecords[input.record + RECORD_VIEWER].xyz;
	const float3 lightOrigin = gRecords[input.record + RECORD_LIGHT_ORIGIN].xyz;
	const float3 lightColour = gRecords[input.record + RECORD_LIGHT_COLOUR].xyz;
	const float bumpScale = 1;
	const float specularExponent = 32;

	const float3 toViewer = viewer - input.vertex;
	const float3 V = normalize( float3( dot( input.tangent, toViewer ), dot( input.bitangent, toViewer ), dot( input.normal, toViewer ) ) );
	const float3 toLight = lightOrigin - input.vertex;
	const float3 L = normalize( float3( dot( input.tangent, toLight ), dot( input.bitangent, toLight ), dot( input.normal, toLight ) ) );
	const float3 H = normalize( L + V );
	float3 N = 2 * ( texture1.Sample( sampler1, input.texcoord ).xyz - 0.5 );
	N.z *= bumpScale;
	N = normalize( N );

	float4 colour = texture0.Sample( sampler0, input.texcoord );
	colour.rgb *= lightColour * saturate( dot( N, L ) );
	colour.rgb += texture2.Sample( sampler2, input.texcoord ).rgb * lightColour * pow( saturate( dot( N, H ) ), specularExponent );

	float2 size;
	const float2 xy = input.attenuation.xy / input.attenuation.w;
	texture3.GetDimensions( size.x, size.y );
	colour.rgb *= texture3.Sample( sampler3, xy ).rgb * border( xy.x, size.x ) * border( xy.y, size.y );
	const float z = input.attenuation.z;
	texture4.GetDimensions( size.x, size.y );
	colour.rgb *= texture4.Sample( sampler4, float2( z, 0 ) ).rgb * border( z, size.x );

	if ( !fragmentTest( input.position.xy, colour.a ) ) {
		discard;
	}
	return colour;
}
