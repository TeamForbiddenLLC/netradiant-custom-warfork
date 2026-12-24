// The fixed function pipeline: triangles, lines and points.

#include "draw_fixed.slang"
#include "draw_point.slang"

struct Segment
{
	uint a, b; // vertices
	float distance; // pixels before the segment, for the stipple
	float offset; // added to the depth
};

[vk::binding(2, 0)]
StructuredBuffer<Segment> gSegments;
struct Varyings
{
	float4 position : SV_Position;
	float4 colour : COLOR0;
	nointerpolation float4 flatColour : COLOR1;
	float3 texcoord : TEXCOORD0; // z: eye z
};

// ---- triangles

[shader("vertex")]
Varyings vsTriangle( uint index : SV_VertexID )
{
	const Vertex v = loadVertex( index );
	Varyings output;
	output.position = clipPosition( v.record, v.position );
	output.colour = output.flatColour = v.colour;
	output.texcoord = float3( v.texcoord, eyeZ( v.record, v.position ) );
	return output;
}

float4 shadeTriangle( Varyings input )
{
	return shade( ( gPushConstants.flags & FLAG_FLAT ) != 0 ? input.flatColour : input.colour, input.texcoord.xy, input.texcoord.z );
}

[shader("fragment")]
float4 psTriangle( Varyings input ) : SV_Target
{
	return shadeTriangle( input );
}

// separate, as discarding costs early depth tests
[shader("fragment")]
float4 psTriangleDiscard( Varyings input ) : SV_Target
{
	const float4 colour = shadeTriangle( input );
	if ( !fragmentTest( input.position.xy, colour.a ) ) {
		discard;
	}
	return colour;
}

// ---- lines
// With multisampling lines are rectangles. Without it they are parallelograms, whose ends are parallel to the minor axis, and cover the
// pixels whose diamond is left by the line. Points on the border between two pixels belong to the left and lower one.
// Positions are calculated here in pixels, and emitted with w = 1, as the ends have to be exact. Varyings are divided by w explicitly.

struct LineVaryings
{
	float4 position : SV_Position;
	float4 colour : COLOR0;
	float4 texcoord : TEXCOORD0; // z: eye z, w: 1 / w
	float distance : TEXCOORD1;
};

static const float GUARD = 2048; // pixels around the viewport, which lines are clipped to

void clipLine( float a, float b, inout float2 range )
{
	if ( a < 0 && b < 0 ) {
		range = float2( 1, 0 );
	}
	else if ( a < 0 ) {
		range.x = max( range.x, a / ( a - b ) );
	}
	else if ( b < 0 ) {
		range.y = min( range.y, a / ( a - b ) );
	}
}

// The border of the pixel at \p p, where the pixels of a line begin or end. x is the major axis.
float lineEnd( float2 p, float slope, float direction )
{
	const float pixel = floor( p.x );
	const float relative = p.x - pixel - 0.5;
	const float v = frac( p.y - 1 / GRID - relative * slope ) - 0.5;
	const float m = slope * direction;
	const float exit = min( ( 0.5 - v ) / max( 1 + m, 1e-6 ), ( 0.5 + v ) / max( 1 - m, 1e-6 ) );
	return relative * direction < exit ? pixel + ( direction > 0 ? 0 : 1 ) : pixel + ( direction > 0 ? 1 : 0 );
}

[shader("vertex")]
LineVaryings vsLine( uint index : SV_VertexID )
{
	const uint flags = gPushConstants.flags;
	const Segment segment = gSegments[gPushConstants.first + index / 4];
	const bool atB = ( index & 1 ) != 0;
	const float side = ( index & 2 ) != 0 ? 0.5 : -0.5;

	LineVaryings output;
	output.position = float4( 0, 0, -1, 1 );
	output.colour = 0;
	output.texcoord = 0;
	output.distance = 0;

	const Vertex a = loadVertex( segment.a ), b = loadVertex( segment.b );
	float4 pa = clipPosition( a.record, a.position ), pb = clipPosition( b.record, b.position );
	float2 range = float2( 0, 1 );
	clipLine( pa.z, pb.z, range );
	clipLine( pa.w - pa.z, pb.w - pb.z, range );
	clipLine( pa.w - 1e-6, pb.w - 1e-6, range );
	// the stipple of a clipped line begins at the edge of the view
	const float2 guard = ( flags & FLAG_LINE_STIPPLE ) != 0 ? float2( 1 ) : 1 + GUARD * 2 / gPushConstants.viewport;
	clipLine( pa.w * guard.x + pa.x, pb.w * guard.x + pb.x, range );
	clipLine( pa.w * guard.x - pa.x, pb.w * guard.x - pb.x, range );
	clipLine( pa.w * guard.y + pa.y, pb.w * guard.y + pb.y, range );
	clipLine( pa.w * guard.y - pa.y, pb.w * guard.y - pb.y, range );
	if ( range.x >= range.y ) {
		return output;
	}
	const float4 ca = range.x > 0 ? lerp( pa, pb, range.x ) : pa;
	const float4 cb = range.y < 1 ? lerp( pa, pb, range.y ) : pb;

	float2 wa = windowPosition( ca ), wb = windowPosition( cb );
	const bool steep = abs( wb.y - wa.y ) > abs( wb.x - wa.x );
	if ( steep ) {
		wa = wa.yx;
		wb = wb.yx;
	}
	const float major = wb.x - wa.x;
	if ( major == 0 ) {
		return output;
	}
	const float slope = ( wb.y - wa.y ) / major;
	const float2 end = atB ? wb : wa;
	float2 p;
	float t;
	if ( ( flags & FLAG_MULTISAMPLE ) != 0 ) {
		const float2 direction = normalize( wb - wa );
		p = end + float2( -direction.y, direction.x ) * side * max( gPushConstants.lineWidth, 1 );
		t = atB ? 1 : 0;
		output.distance = segment.distance + ( atB ? distance( wa, wb ) : 0 );
	}
	else{
		const float direction = major > 0 ? 1 : -1;
		const float xa = lineEnd( wa, slope, direction ), xb = lineEnd( wb, slope, direction );
		if ( ( xb - xa ) * direction <= 0 ) {
			return output;
		}
		p.x = atB ? xb : xa;
		p.y = ( floor( ( end.y + ( p.x - end.x ) * slope ) * GRID + 0.5 ) - 1 ) / GRID + side * max( floor( gPushConstants.lineWidth + 0.5 ), 1 );
		t = saturate( ( p.x - wa.x ) / major );
		output.distance = segment.distance + ( atB ? abs( xb - xa ) : 0 );
	}
	const float depth = saturate( lerp( ca.z / ca.w, cb.z / cb.w, t ) + segment.offset );
	output.position = ndcPosition( steep ? p.yx : p, depth );

	// t is linear on the screen
	const float qa = 1 / ca.w, qb = 1 / cb.w;
	const float q = lerp( qa, qb, t );
	const float s = lerp( range.x, range.y, t * qb / q );
	const float4 colour = ( flags & FLAG_FLAT ) != 0 ? b.colour : lerp( a.colour, b.colour, s );
	output.colour = colour * q;
	output.texcoord = float4( lerp( a.texcoord, b.texcoord, s ), lerp( eyeZ( a.record, a.position ), eyeZ( b.record, b.position ), s ), 1 ) * q;
	return output;
}

float4 shadeLine( LineVaryings input )
{
	const float w = 1 / input.texcoord.w;
	return shade( input.colour * w, input.texcoord.xy * w, input.texcoord.z * w );
}

[shader("fragment")]
float4 psLine( LineVaryings input ) : SV_Target
{
	return shadeLine( input );
}

[shader("fragment")]
float4 psLineDiscard( LineVaryings input ) : SV_Target
{
	const uint flags = gPushConstants.flags;
	const float4 colour = shadeLine( input );
	if ( ( flags & FLAG_LINE_STIPPLE ) != 0 ) {
		const uint stipple = gPushConstants.lineStipple;
		const uint bit = uint( max( input.distance + 1e-3, 0 ) ) / ( stipple >> 16 ) & 15;
		if ( ( stipple >> bit & 1 ) == 0 ) {
			discard;
		}
	}
	if ( !fragmentTest( input.position.xy, colour.a ) ) {
		discard;
	}
	return colour;
}

// ---- points

[shader("vertex")]
PointVaryings vsPoint( uint index : SV_VertexID )
{
	return pointCorner( index );
}
