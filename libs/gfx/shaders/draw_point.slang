// Squares, which cover the pixels whose centre is inside. With multisampling OpenGL draws circles. Their shape is that of Apple's
// implementation, where they consist of whole pixels.

struct PointVaryings
{
	float4 position : SV_Position;
	nointerpolation float4 colour : COLOR0;
	nointerpolation float2 centre : TEXCOORD0; // like SV_Position
	nointerpolation float2 texcoord : TEXCOORD1;
	nointerpolation float eyeZ : TEXCOORD2;
};

float pointRadius()
{
	const float size = max( gPushConstants.pointSize, 1 );
	return ( gPushConstants.flags & FLAG_MULTISAMPLE ) != 0 ? size * 0.5 : floor( size + 0.5 ) * 0.5;
}

PointVaryings pointCorner( uint index )
{
	const uint flags = gPushConstants.flags;
	PointVaryings output;
	output.position = float4( 0, 0, -1, 1 );
	output.colour = 0;
	output.centre = output.texcoord = 0;
	output.eyeZ = 0;

	const Vertex v = loadVertex( gPushConstants.first + index / 4 );
	const float4 clip = clipPosition( v.record, v.position );
	// only depth clips points, so that they don't disappear while their centre is outside of the view
	if ( clip.w <= 0 || clip.z < 0 || clip.z > clip.w ) {
		return output;
	}
	float2 window = windowPosition( clip );
	const float radius = pointRadius();
	float extent = radius;
	if ( ( flags & FLAG_MULTISAMPLE ) != 0 ) {
		const float size = radius * 2;
		extent = size < 1.5 ? 1.5 : ( uint( size + 0.5 ) & 1 ) == 0 ? radius + 0.5 : radius;
	}
	else{
		window = ( floor( window * GRID + 0.5 ) - 1 ) / GRID;
	}
	const float depth = clip.z / clip.w;
	const float2 corner = float2( ( index & 1 ) != 0 ? 1 : -1, ( index & 2 ) != 0 ? 1 : -1 );
	output.position = ndcPosition( window + corner * extent, depth );
	output.centre = float2( window.x, gPushConstants.viewport.y - window.y );
	output.colour = v.colour;
	output.texcoord = v.texcoord;
	output.eyeZ = eyeZ( v.record, v.position );
	return output;
}

[shader("fragment")]
float4 psPoint( PointVaryings input ) : SV_Target
{
	const float4 colour = shade( input.colour, input.texcoord, input.eyeZ );
	if ( ( gPushConstants.flags & FLAG_MULTISAMPLE ) != 0 ) {
		const float2 d = input.position.xy - input.centre;
		const float radius = pointRadius() + 0.5;
		if ( dot( d, d ) >= radius * radius ) {
			discard;
		}
	}
	if ( !fragmentTest( input.position.xy, colour.a ) ) {
		discard;
	}
	return colour;
}
