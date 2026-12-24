// Shaders of the RI smoke test: coloured triangle with an offset taken from push constants.

struct PushConstants
{
	float2 offset;
	float2 scale;
};

[vk::push_constant]
PushConstants gPushConstants;

struct VSIn
{
	[vk::location(0)] float2 position : POSITION;
	[vk::location(1)] float4 colour : COLOR0;
};

struct VSOut
{
	float4 position : SV_POSITION;
	[vk::location(0)] float4 colour : COLOR0;
};

[shader("vertex")]
VSOut vsMain( VSIn input )
{
	VSOut output;
	output.position = float4( input.position * gPushConstants.scale + gPushConstants.offset, 0, 1 );
	output.colour = input.colour;
	return output;
}

[shader("fragment")]
float4 psMain( VSOut input ) : SV_Target
{
	return input.colour;
}
