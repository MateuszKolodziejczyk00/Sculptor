#include "SculptorShader.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]

[[shader_params(PresampleTilesConstants, CONSTS)]]

#include "SceneRendering/GPUScene.hlsli"
#include "Utils/Culling.hlsli"
#include "Utils/Random.hlsli"
#include "Utils/Packing.hlsli"
#include "Utils/NearestDepth.hlsli"
#include "Lights/StochasticDI/PresampledTiles.hlsli"


struct CS_INPUT
{
	uint3 groupID       : SV_GroupID;
	uint3 groupThreadID : SV_GroupThreadID;
};


[numthreads(64, 1, 1)]
void PresampleTilesCS(CS_INPUT input)
{
	const uint2 tileCoords   = input.groupID.xy;
	const uint  reservoirIdx = input.groupID.z * 64u + input.groupThreadID.x;

	const SceneViewData sceneView = VIEW->sceneView;

	// Tiles are PRESAMPLING_TILE_SIZE reservoirs wide, so in quarter resolution they cover twice as many pixels
	const uint tileSizeInPixels = CONSTS->tileSizeInPixels;

	const float4 tileUVRect   = saturate(float4(tileCoords, tileCoords + 1u) * tileSizeInPixels * CONSTS->pixelSize.xyxy);
	const float2 tileCenterUV = (tileUVRect.xy + tileUVRect.zw) * 0.5f;

	const float furthestDepth = SampleHiZFurthestDepth(CONSTS->hiZTexture, BindlessSamplers::LinearMinClampEdge(), CONSTS->hiZResolution, tileUVRect);

	const float nearestDepth = LoadTileNearestDepth(CONSTS->nearestDepthMips, tileCoords, tileSizeInPixels);

	const float3 nearCenter = NDCToWorldSpace(float3(tileCenterUV * 2.f - 1.f, 1.f), sceneView);
	const float3 nearCorner = NDCToWorldSpace(float3(tileUVRect.xy * 2.f - 1.f, 1.f), sceneView);

	const float maxDistance = VIEW->settings.stochasticDI.presamplingMaxDistance;

	PresampledTileData tile;
	tile.lineStart         = sceneView.viewLocation;
	tile.lineDirection     = normalize(nearCenter - tile.lineStart);
	tile.radiusPerDistance = length(nearCorner - nearCenter) / length(nearCenter - tile.lineStart);
	tile.lineEnd           = furthestDepth > 0.f ? min(length(NDCToWorldSpace(float3(tileCenterUV * 2.f - 1.f, furthestDepth), sceneView) - tile.lineStart), maxDistance) : maxDistance;
	tile.lineBegin         = nearestDepth > 0.f ? min(length(NDCToWorldSpace(float3(tileCenterUV * 2.f - 1.f, nearestDepth), sceneView) - tile.lineStart), tile.lineEnd) : 0.f;
	tile.targetIntegral    = 0.f;

	const uint tileIdx = tileCoords.y * CONSTS->tilesRes.x + tileCoords.x;

	// Target integral is accumulated from all reservoirs of the tile by FinalizePresampledTiles
	if (reservoirIdx == 0u)
	{
		CONSTS->rwTilesData.Store(tileIdx, tile);
	}

	RngState rngState = RngState::Create(uint2(tileIdx, reservoirIdx), SCENE->gpuScene.frameIdx + 7121u);

	PresampledTileSample selected = (PresampledTileSample)0;
	float selectedTarget = 0.f;
	float weightSum      = 0.f;

	const uint candidatesNum = VIEW->settings.stochasticDI.presamplingCandidates;

	for (uint i = 0u; i < candidatesNum; ++i)
	{
		const uint poolIdx = min(uint(rngState.Next() * PRESAMPLED_POOL_SIZE), PRESAMPLED_POOL_SIZE - 1u);
		const PackedEmissiveSample candidate = CONSTS->presampledEmissives.Load(poolIdx);

		const float target = EvaluateTileTarget(tile, candidate.location, OctahedronDecodeNormal(candidate.normal), Luminance(DecodeRGBFromLogLuv(candidate.packedLuminance)));

		const float w = target / candidate.pdf_A;
		weightSum += w;

		if (rngState.Next() * weightSum < w)
		{
			selected.location        = candidate.location;
			selected.packedLuminance = candidate.packedLuminance;
			selected.normal          = candidate.normal;
			selectedTarget           = target;
		}
	}

	float M = candidatesNum;

	if (CONSTS->historyTileReservoirs.IsValid() && nearestDepth > 0.f)
	{
		const float3 reprojectedLocation = NDCToWorldSpace(float3(tileCenterUV * 2.f - 1.f, nearestDepth), sceneView);
		const float2 historyUV           = WorldSpaceToNDC(reprojectedLocation, VIEW->prevFrameSceneView).xy * 0.5f + 0.5f;

		if (all(historyUV >= 0.f) && all(historyUV < 1.f))
		{
			// Quantized, so a static tile reprojects exactly onto itself despite reprojection precision
			const float2 tileMotion        = round((historyUV - tileCenterUV) * CONSTS->resolution / tileSizeInPixels * 256.f) / 256.f;
			// Stochastic bilinear: tile motion is shared, but each reservoir picks one of 4 nearest history tiles with bilinear probabilities
			const uint2  historyTileCoords = clamp(int2(floor(float2(tileCoords) + tileMotion + float2(rngState.Next(), rngState.Next()))), 0, int2(CONSTS->tilesRes) - 1);
			const uint   historyTileIdx    = historyTileCoords.y * CONSTS->tilesRes.x + historyTileCoords.x;

			const PresampledTileSample history = CONSTS->historyTileReservoirs.Load(historyTileIdx * PRESAMPLED_RESERVOIRS_PER_TILE + reservoirIdx);

			const float historyM = min(history.M, float(VIEW->settings.stochasticDI.presamplingHistoryLength * candidatesNum));
			const float target   = EvaluateTileTarget(tile, history.location, OctahedronDecodeNormal(history.normal), Luminance(DecodeRGBFromLogLuv(history.packedLuminance)));

			const float w = target * history.weight * historyM;
			weightSum += w;
			M         += historyM;

			if (rngState.Next() * weightSum < w)
			{
				selected       = history;
				selectedTarget = target;
			}
		}
	}

	selected.weight         = selectedTarget > 0.f ? weightSum / (selectedTarget * M) : 0.f;
	selected.M              = M;
	selected.targetIntegral = weightSum / M;

	CONSTS->rwTileReservoirs.Store(tileIdx * PRESAMPLED_RESERVOIRS_PER_TILE + reservoirIdx, selected);
}
