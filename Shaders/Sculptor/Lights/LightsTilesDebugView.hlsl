#include "SculptorShader.hlsli"

[[meta(debug_features)]]

[[shader_params(GPURenderView, VIEW)]]
[[shader_params(ViewShadingParams, VIEW_SHADING)]]

[[shader_params(LightsTilesDebugViewConstants, CONSTS)]]

#include "Utils/SceneViewUtils.hlsli"
#include "Lights/LightsTiles.hlsli"


static const uint maxLightsInLegend = 32u;

static const uint maxPrintedLights    = 40u;
static const uint printedLightsPerRow = 10u;


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


struct LightsCluster
{
	__init(uint2 renderingPixel, float depth)
	{
		const float2 uv         = (renderingPixel + 0.5f) * CONSTS->invRenderingRes;
		const uint2 tile        = GetLightsTile(uv, VIEW_SHADING->lightsData->tileSize);
		const float linearDepth = ComputeLinearDepth(depth, VIEW->sceneView);

		tileDataOffset = GetLightsTileDataOffset(tile, VIEW_SHADING->lightsData->tilesNum, VIEW_SHADING->lightsData->localLights32Num);
		zCluster       = uint(linearDepth / VIEW_SHADING->lightsData->zClusterLength);
		lightsRange    = zCluster < VIEW_SHADING->lightsData->zClustersNum ? VIEW_SHADING->diClustersRanges[zCluster] : uint2(IDX_NONE_32, 0u);
	}

	uint GetLightsMask(uint lights32Idx)
	{
		const uint tileMask = VIEW_SHADING->diTilesLightsMask[tileDataOffset + lights32Idx];
		return ClusterMaskRange(tileMask, lightsRange, lights32Idx * 32u);
	}

	uint CountLights()
	{
		uint lightsNum = 0u;

		for (uint lights32Idx = lightsRange.x / 32u; lights32Idx <= lightsRange.y / 32u; ++lights32Idx)
		{
			lightsNum += countbits(GetLightsMask(lights32Idx));
		}

		return lightsNum;
	}

	uint  tileDataOffset;
	uint  zCluster;
	uint2 lightsRange;
};


float3 GetLightsNumColor(float lightsNum)
{
	return lerp(float3(0.f, 1.f, 1.f), float3(1.f, 0.f, 0.f), saturate(lightsNum / maxLightsInLegend));
}


void PrintLegend(inout ContextGather ui)
{
	const float2 rampSize = float2(16.f, 1.f) * s2h_fontSize() * ui.scale;

	T"lights 0 ".PrintSelf(INOUT ui);

	const float rampLightsNum = (ui.pxPos.x - ui.pxCursor.x) / rampSize.x * maxLightsInLegend;
	s2h_drawRectangle(INOUT ui, ui.pxCursor, ui.pxCursor + rampSize, float4(GetLightsNumColor(rampLightsNum), 1.f));
	ui.pxCursor.x += rampSize.x;

	ui.PrintLine(T" ", maxLightsInLegend, T"+");
}


void PrintLightsIndices(inout ContextGather ui, in LightsCluster cluster)
{
	uint printedNum = 0u;

	for (uint lights32Idx = cluster.lightsRange.x / 32u; lights32Idx <= cluster.lightsRange.y / 32u; ++lights32Idx)
	{
		uint lightsMask = cluster.GetLightsMask(lights32Idx);

		while (lightsMask != 0u)
		{
			if (printedNum == maxPrintedLights)
			{
				T"...".PrintSelf(INOUT ui);
				return;
			}

			if (printedNum > 0u && printedNum % printedLightsPerRow == 0u)
			{
				ui.PrintLineEnd();
			}

			ui.PrintUnsigned(lights32Idx * 32u + firstbitlow(lightsMask));
			ui.PrintCharacter(' ');

			lightsMask &= lightsMask - 1u;
			++printedNum;
		}
	}
}


void DrawPanel(inout ContextGather ui)
{
	const uint2 hoveredPixel = debug::GetHoveredPixel(VIEW->renderingResolution);
	const float hoveredDepth = debug::HasValidCursorPos() ? CONSTS->depth.Load(hoveredPixel) : 0.f;

	if (hoveredDepth == 0.f)
	{
		if (debug::BeginBottomLeftPanel(INOUT ui, 2u))
		{
			PrintLegend(INOUT ui);
			ui.PrintLine(T"no surface selected");
		}

		return;
	}

	const LightsCluster cluster = LightsCluster(hoveredPixel, hoveredDepth);
	const uint lightsNum        = cluster.CountLights();
	const uint indicesRowsNum   = (min(lightsNum, maxPrintedLights) + printedLightsPerRow - 1u) / printedLightsPerRow;

	if (debug::BeginBottomLeftPanel(INOUT ui, 2u + indicesRowsNum))
	{
		PrintLegend(INOUT ui);

		if (cluster.zCluster < VIEW_SHADING->lightsData->zClustersNum)
		{
			ui.PrintLine(T"selected pixel: ", lightsNum, T" lights, z-cluster ", cluster.zCluster);
		}
		else
		{
			ui.PrintLine(T"selected pixel: outside of z-clusters");
		}

		PrintLightsIndices(INOUT ui, cluster);
	}
}


[numthreads(8, 8, 1)]
void LightsTilesDebugViewCS(CS_INPUT input)
{
	const uint2 pixel = input.globalID.xy;
	const float2 uv   = (pixel + 0.5f) * CONSTS->invOutputRes;

	if (any(uv >= 1.f))
	{
		return;
	}

	ContextGather ui;
	s2h_init(OUT ui, pixel + 0.5f);

	const uint2 renderingPixel = uint2(uv * VIEW->renderingResolution);
	const float depth          = CONSTS->depth.Load(renderingPixel);

	if (depth > 0.f)
	{
		const uint lightsNum = LightsCluster(renderingPixel, depth).CountLights();

		if (lightsNum > 0u)
		{
			ui.dstColor = float4(GetLightsNumColor(lightsNum) * 0.5f, 0.5f);
		}
	}

	DrawPanel(INOUT ui);

	debug::BlendUnderOverlay(pixel, ui.dstColor);
}
