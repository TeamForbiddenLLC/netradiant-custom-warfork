// Copies the colours of a gfx::View to the texture that is shown.

#ifdef MULTISAMPLED
struct PushConstants
{
	uint samples;
};

[vk::push_constant]
PushConstants gPushConstants;
#endif

[vk::binding(0, 0)]
#ifdef MULTISAMPLED
Texture2DMS<float4> colourMap;
#else
Texture2D<float4> colourMap;
#endif

[shader("vertex")]
float4 vsMain( uint index : SV_VertexID ) : SV_Position
{
	return float4( index == 1 ? 3 : -1, index == 2 ? 3 : -1, 0, 1 );
}

[shader("fragment")]
float4 psMain( float4 position : SV_Position ) : SV_Target
{
#ifdef MULTISAMPLED
	const uint samples = gPushConstants.samples;
	float3 colour = 0;
	for ( uint i = 0; i < samples; ++i )
		colour += colourMap.Load( int2( position.xy ), i ).rgb;
	return float4( colour / samples, 1 );
#else
	return float4( colourMap.Load( int3( int2( position.xy ), 0 ) ).rgb, 1 );
#endif
}
