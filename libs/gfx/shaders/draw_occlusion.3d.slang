// Points in another colour if nothing of them is visible.

#include "draw_fixed.slang"
#include "draw_point.slang"

[vk::binding(2, 0)]
#ifdef MULTISAMPLED
Texture2DMS<float> depthMap;
#else
Texture2D<float> depthMap;
#endif

bool pointVisible( float2 centre, float radius, float depth )
{
	const int2 size = int2( gPushConstants.viewport );
	const int2 begin = max( int2( ceil( centre - radius - 0.5 ) ), 0 );
	const int2 end = min( int2( ceil( centre + radius - 0.5 ) ), size );
#ifdef MULTISAMPLED
	const uint samples = gPushConstants.flags >> SHIFT_SAMPLES;
#else
	const uint samples = 1;
#endif
	for ( int y = begin.y; y < end.y; ++y )
	{
		for ( int x = begin.x; x < end.x; ++x )
		{
			const float2 d = float2( x, y ) + 0.5 - centre;
			if ( samples > 1 && dot( d, d ) >= ( radius + 0.5 ) * ( radius + 0.5 ) ) {
				continue;
			}
			for ( uint s = 0; s < samples; ++s )
			{
#ifdef MULTISAMPLED
				const float occluder = depthMap.Load( int2( x, y ), s );
#else
				const float occluder = depthMap.Load( int3( x, y, 0 ) );
#endif
				if ( depth <= occluder ) {
					return true;
				}
			}
		}
	}
	return false;
}

[shader("vertex")]
PointVaryings vsOcclusionPoint( uint index : SV_VertexID )
{
	PointVaryings output = pointCorner( index );
	const uint record = loadVertex( gPushConstants.first + index / 4 ).record;
	if ( !pointVisible( output.centre, pointRadius(), output.position.z ) ) {
		output.colour = gRecords[record + RECORD_EXTRA];
	}
	return output;
}
