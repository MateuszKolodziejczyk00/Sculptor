#include "SculptorShader.hlsli"

[[shader_params(GPURenderView, VIEW)]]
[[shader_params(SharcCacheParams, PARAMS_SHARC_CACHE)]]

[[shader_params(SharcDebugViewConstants, CONSTS)]]


#include "SpecularReflections/SculptorSharcQuery.hlsli"
#include "Utils/GBuffer/GBuffer.hlsli"


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


static const float3 missColor = float3(1.f, 0.f, 1.f);


struct CachedSurface
{
	__init(uint2 renderingPixel)
	{
		const GBufferInterface gbuffer = GBufferInterface(CONSTS->gpuGBuffer);
		const SurfaceInfo surface      = gbuffer.GetSurfaceInfo(renderingPixel);

		isSky     = surface.depth == 0.f;
		hasEntry  = false;
		luminance = 0.f;

		if (isSky)
		{
			return;
		}

		SharcQuery query;
		query.location = surface.location;
		query.normal = surface.normal;
#if SHARC_MATERIAL_DEMODULATION
		query.materialDemodulation = 1.f;
#endif // SHARC_MATERIAL_DEMODULATION
#if SHARC_SEPARATE_EMISSIVE
		query.emissive = 0.f;
#endif // SHARC_SEPARATE_EMISSIVE

		// Luminance isn't set for a miss
		float3 cachedLuminance;
		hasEntry = QueryCachedLuminance(VIEW->sceneView.viewLocation, VIEW->viewExposure->exposure, query, OUT cachedLuminance);

		if (hasEntry)
		{
			luminance = cachedLuminance;
		}
	}

	bool   isSky;
	bool   hasEntry;
	float3 luminance;
};


void DrawPanel(inout ContextGather ui)
{
	if (!debug::BeginBottomLeftPanel(INOUT ui, 2u))
	{
		return;
	}

	s2h_printBox(INOUT ui, float4(missColor, 1.f));
	ui.PrintLine(T" no cache entry");

	if (!debug::HasValidCursorPos())
	{
		ui.PrintLine(T"no pixel selected");
		return;
	}

	const CachedSurface hovered = CachedSurface(debug::GetHoveredPixel(VIEW->renderingResolution));

	if (hovered.isSky)
	{
		ui.PrintLine(T"sky");
	}
	else if (hovered.hasEntry)
	{
		ui.PrintLine(T"luminance ", hovered.luminance);
	}
	else
	{
		ui.PrintLine(T"selected pixel has no cache entry");
	}
}


[numthreads(16, 16, 1)]
void SharcDebugViewCS(CS_INPUT input)
{
	const uint2 pixel = input.globalID.xy;
	const float2 uv   = (pixel + 0.5f) * CONSTS->invOutputRes;

	if (any(uv >= 1.f))
	{
		return;
	}

	const CachedSurface surface = CachedSurface(uint2(uv * VIEW->renderingResolution));

	float3 color = surface.luminance * VIEW->viewExposure->exposure;

	if (!surface.isSky && !surface.hasEntry)
	{
		color = missColor;
	}

	ContextGather ui;
	s2h_init(OUT ui, pixel + 0.5f);
	ui.dstColor = float4(saturate(color), 1.f);

	DrawPanel(INOUT ui);

	debug::BlendUnderOverlay(pixel, ui.dstColor);
}
