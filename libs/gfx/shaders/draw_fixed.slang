// What the shaders of the fixed function pipeline have in common.

#include "draw_common.slang"

[vk::binding(3, 0)]
SamplerState colourSampler;
[vk::binding(4, 0)]
Texture2D<float4> colourMap;

static const float GRID = 256; // of the rasterizer

float2 windowPosition( float4 clip )
{
	return ( clip.xy / clip.w * 0.5 + 0.5 ) * gPushConstants.viewport;
}

float4 ndcPosition( float2 window, float depth )
{
	return float4( window / gPushConstants.viewport * 2 - 1, depth, 1 );
}

float4 shade( float4 colour, float2 texcoord, float eyeZ )
{
	const uint flags = gPushConstants.flags;
	if ( ( flags & FLAG_TEXTURE ) != 0 ) {
		colour *= colourMap.Sample( colourSampler, texcoord );
	}
	const uint fog = ( flags >> SHIFT_FOG ) & 3;
	if ( fog != 0 ) {
		const float3 p = gPushConstants.fogParameters.xyz;
		const float c = abs( eyeZ );
		const float f = fog == 1 ? ( p.z - c ) / ( p.z - p.y ) : fog == 2 ? exp( -p.x * c ) : exp( -p.x * c * p.x * c );
		colour.rgb = lerp( gPushConstants.fogColour.rgb, colour.rgb, saturate( f ) );
	}
	return colour;
}
