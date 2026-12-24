#pragma once


// RIDescriptor stores these values as plain integers: the order matters
enum eTextureWrap
{
	eTextureWrap_Repeat,
	eTextureWrap_Clamp,
	eTextureWrap_ClampToEdge,
	eTextureWrap_ClampToBorder,
	eTextureWrap_LastEnum
};

enum eTextureFilter
{
	eTextureFilter_Nearest,
	eTextureFilter_Bilinear,
	eTextureFilter_Trilinear,
	eTextureFilter_LastEnum
};

