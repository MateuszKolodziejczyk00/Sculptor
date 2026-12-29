#ifndef DEBUG_COMMON_HLSLI
#define DEBUG_COMMON_HLSLI

namespace debug
{

struct Literal
{
	uint2 val;
};

Literal CreateLiteral(uint2 val)
{
	Literal result;
	result.val = val;
	return result;
}

} // debug

#if SPT_META_PARAM_DEBUG_FEATURES


#define SPT_LITERAL_INTERNAL(literal) L##literal
#define SPT_LITERAL(literal) SPT_LITERAL_INTERNAL(literal)

#define SPT_FILE SPT_LITERAL(__FILE__)

#define SPT_LINE __LINE__


[[shader_params(ShaderDebugCommandBufferParams, PARAMS_SHADER_DEBUG_COMMAND_BUFFER)]]


namespace debug
{

bool HasValidCursorPos()
{
	const float2 mouseUV = PARAMS_SHADER_DEBUG_COMMAND_BUFFER->mouseUV;
	return all(mouseUV > 0.f) && all(mouseUV < 1.f);
}

// Requires HasValidCursorPos
uint2 GetHoveredPixel(uint2 resolution)
{
	return uint2(PARAMS_SHADER_DEBUG_COMMAND_BUFFER->mouseUV * resolution);
}

bool IsPixelHovered(uint2 coords, uint2 resolution)
{
	if (!HasValidCursorPos())
	{
		return false;
	}

	return all(GetHoveredPixel(resolution) == coords);
}

// pixel is in output resolution, color has straight alpha
void WriteOverlayPixel(int2 pixel, float4 color)
{
	const int2 resolution = PARAMS_SHADER_DEBUG_COMMAND_BUFFER->overlayTexture.GetResolution();

	if (any(pixel < 0) || any(pixel >= resolution))
	{
		return;
	}

	PARAMS_SHADER_DEBUG_COMMAND_BUFFER->overlayTexture[pixel] = float4(color.rgb * color.a, color.a);
}

} // debug

#endif // SPT_META_PARAM_DEBUG_FEATURES

#endif // DEBUG_COMMON_HLSLI
