// Textured, coloured triangles in pixel coordinates.

struct PushConstants
{
	float2 scale; // 2 / target size
};

[vk::push_constant]
PushConstants gPushConstants;

[vk::binding(0, 0)]
SamplerState colourSampler;
[vk::binding(1, 0)]
Texture2D<float4> colourMap;

struct VSIn
{
	[vk::location(0)] float2 position : POSITION;
	[vk::location(1)] float2 uv : TEXCOORD0;
	[vk::location(2)] float4 colour : COLOR0;
};

struct VSOut
{
	float4 position : SV_POSITION;
	[vk::location(0)] float2 uv : TEXCOORD0;
	[vk::location(1)] float4 colour : COLOR0;
};

[shader("vertex")]
VSOut vsMain( VSIn input )
{
	VSOut output;
	output.position = float4( input.position.x * gPushConstants.scale.x - 1, 1 - input.position.y * gPushConstants.scale.y, 0, 1 );
	output.uv = input.uv;
	output.colour = input.colour;
	return output;
}

[shader("fragment")]
float4 psMain( VSOut input ) : SV_Target
{
	return colourMap.Sample( colourSampler, input.uv ) * input.colour;
}
