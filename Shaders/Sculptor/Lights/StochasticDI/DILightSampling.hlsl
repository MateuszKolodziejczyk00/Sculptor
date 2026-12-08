#include "SculptorShader.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]

[[shader_params(DILightSamplingConstants, CONSTS)]]

#include "SceneRendering/GPUScene.hlsli"
#include "RayTracing/RTScene.hlsli"
#include "Utils/GBuffer/GBuffer.hlsli"
#include "Utils/Random.hlsli"
#include "Lights/StochasticDI/StochasticDI.hlsli"
#include "Lights/StochasticDI/PresampledTiles.hlsli"


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
	uint3 groupID  : SV_GroupID;
	uint3 localID  : SV_GroupThreadID;
	uint  localIdx : SV_GroupIndex;
};


struct VisibleReservoirsTileSlot
{
	float3 location;
	float  targetIntegral;
	float3 normal;
	float3 luminance;
	float3 sourceLocation;
	float3 sourceNormal;
};


static const uint maxWavesNum = 2u;

groupshared PresampledTileData        gs_lightTiles[4];
groupshared VisibleReservoirsTileSlot gs_visibleReservoirsTile[VISIBLE_SAMPLES_PER_TILE];
groupshared float                     gs_waveTargetIntegralSums[maxWavesNum];
groupshared uint                      gs_waveSourcesNum[maxWavesNum];


// Area pdf of light candidates. Approximated with tile targets normalized by their integrals, which is enough for MIS weights. Mixes 4 tiles of the group with the same bilinear weights as candidates selection
float ComputeLightsTileApproxPDF(in float2 tilesFraction, in EmissiveSample sample)
{
	const float luminance = Luminance(sample.luminance);

	float pdf = 0.f;
	[unroll]
	for (uint i = 0u; i < 4u; ++i)
	{
		const uint2 offset = uint2(i & 1u, i >> 1u);
		const float weight = (offset.x ? tilesFraction.x : 1.f - tilesFraction.x) * (offset.y ? tilesFraction.y : 1.f - tilesFraction.y);
		const PresampledTileData tile = gs_lightTiles[i];
		if (tile.targetIntegral > 0.f)
		{
			pdf += weight * EvaluateTileTarget(tile, sample.location, sample.normal, luminance) / tile.targetIntegral;
		}
	}

	return pdf;
}


/*
 * Visible samples picked from the visible reservoirs tile, each is a separate technique generating one sample.
 * Its density (used only in MIS weights) is approximated with the source target normalized by the mean target integral of the visible reservoirs tile.
 * MIS weights must not depend on the outcome of the source resampling: normalizing by the integral estimated by the source itself
 * or skipping sources whose reservoir came out empty both overweight visible reservoirs tile samples. Only slots without source surface (targetIntegral < 0) never generate samples
 */
struct VisibleReservoirsTile
{
	uint  slots[MAX_VISIBLE_SAMPLES];
	uint  num;
	float targetIntegral;

	float EvaluateApproxPDF(in EmissiveSample sample)
	{
		float pdf = 0.f;
		[unroll]
		for (uint i = 0u; i < MAX_VISIBLE_SAMPLES; ++i)
		{
			if (i < num)
			{
				const VisibleReservoirsTileSlot slot = gs_visibleReservoirsTile[slots[i]];
				if (slot.targetIntegral >= 0.f)
				{
					pdf += EvaluateVisibleSampleSourceTarget(slot.sourceLocation, slot.sourceNormal, sample);
				}
			}
		}
		return num > 0u ? pdf / targetIntegral : 0.f;
	}
};


[numthreads(VISIBLE_SAMPLES_TILE_SIZE, VISIBLE_SAMPLES_TILE_SIZE, 1)]
void DILightSamplingCS(CS_INPUT input)
{
	const uint2 reservoirCoords = input.globalID.xy;
	const bool  isInside        = all(reservoirCoords < CONSTS->reservoirsGridRes);
	const uint2 coords          = GetDIReservoirSourcePixel(min(reservoirCoords, CONSTS->reservoirsGridRes - 1u), SCENE->gpuScene.frameIdx, CONSTS->gBuffer.resolution);

	RngState rngState = RngState::Create(coords, SCENE->gpuScene.frameIdx);

	// Tiles are in reservoirs grid. Groups don't cross presampling tile centers, so all reservoirs of the group mix the same 4 tiles
	const float2 pixelInTiles  = (float2(reservoirCoords) + 0.5f) / PRESAMPLING_TILE_SIZE;
	const int2   baseLightTile = int2(floor((float2(input.groupID.xy * VISIBLE_SAMPLES_TILE_SIZE) + 0.5f) / PRESAMPLING_TILE_SIZE - 0.5f));
	const float2 tilesFraction = pixelInTiles - 0.5f - float2(baseLightTile);
	if (input.localIdx < 4u)
	{
		const uint2 tileCoords = clamp(baseLightTile + int2(input.localIdx & 1u, input.localIdx >> 1u), 0, int2(CONSTS->presampledTilesRes) - 1);
		gs_lightTiles[input.localIdx] = CONSTS->presampledTilesData.Load(tileCoords.y * CONSTS->presampledTilesRes.x + tileCoords.x);
	}

	/*
	 * Visible reservoirs tile of the group is gathered from initial samples of last frame (visible from their source pixels). Each reservoir reprojects the group's tile center with its own motion,
	 * picks one of 4 nearest history tiles with bilinear probabilities and takes the slot with its own position in the tile. Without motion the visible reservoirs tile is exactly the history tile
	 */
	VisibleReservoirsTileSlot slot = (VisibleReservoirsTileSlot)0;
	slot.targetIntegral = -1.f;
	if (CONSTS->historyVisibleSamples.IsValid())
	{
		const float2 tileCenterUV    = (float2(input.groupID.xy) + 0.5f) * VISIBLE_SAMPLES_TILE_SIZE / float2(CONSTS->reservoirsGridRes);
		const float2 historyCenterUV = tileCenterUV - CONSTS->motion.Load(uint3(coords, 0u));
		if (all(historyCenterUV >= 0.f) && all(historyCenterUV < 1.f))
		{
			const float2 historyTilePos = historyCenterUV * float2(CONSTS->reservoirsGridRes) / VISIBLE_SAMPLES_TILE_SIZE;
			const uint2  historyTile    = clamp(int2(floor(historyTilePos - 0.5f + float2(rngState.Next(), rngState.Next()))), 0, int2(CONSTS->visibleSamplesTilesRes) - 1);
			const uint   slotIdx        = (historyTile.y * CONSTS->visibleSamplesTilesRes.x + historyTile.x) * VISIBLE_SAMPLES_PER_TILE + input.localID.y * VISIBLE_SAMPLES_TILE_SIZE + input.localID.x;

			const DIVisibleSample visibleSample = CONSTS->historyVisibleSamples.Load(slotIdx);
			slot.location       = visibleSample.location;
			slot.targetIntegral = visibleSample.targetIntegral;
			slot.normal         = OctahedronDecodeNormal(visibleSample.normal);
			slot.luminance      = DecodeRGBFromLogLuv(visibleSample.packedLuminance);
			slot.sourceLocation = visibleSample.sourceLocation;
			slot.sourceNormal   = OctahedronDecodeNormal(visibleSample.sourceNormal);
		}
	}
	gs_visibleReservoirsTile[input.localIdx] = slot;

	// Sources without visible sample (zero target integral) are part of the mean, so it doesn't depend on which of them got a visible sample
	const bool hasSource = slot.targetIntegral >= 0.f;
	const uint wavesNum  = VISIBLE_SAMPLES_PER_TILE / WaveGetLaneCount();
	SPT_CHECK_MSG(wavesNum <= maxWavesNum, L"DILightSamplingCS: Unsupported wave size {}", WaveGetLaneCount());
	const float waveTargetIntegralSum = WaveActiveSum(hasSource ? slot.targetIntegral : 0.f);
	const uint  waveSourcesNum        = WaveActiveCountBits(hasSource);
	if (WaveIsFirstLane())
	{
		gs_waveTargetIntegralSums[input.localIdx / WaveGetLaneCount()] = waveTargetIntegralSum;
		gs_waveSourcesNum[input.localIdx / WaveGetLaneCount()]         = waveSourcesNum;
	}

	GroupMemoryBarrierWithGroupSync();

	float targetIntegralSum = 0.f;
	uint  sourcesNum        = 0u;
	for (uint waveIdx = 0u; waveIdx < wavesNum; ++waveIdx)
	{
		targetIntegralSum += gs_waveTargetIntegralSums[waveIdx];
		sourcesNum        += gs_waveSourcesNum[waveIdx];
	}

	VisibleReservoirsTile visibleReservoirsTile;
	visibleReservoirsTile.targetIntegral = sourcesNum > 0u ? targetIntegralSum / sourcesNum : 0.f;
	visibleReservoirsTile.num            = visibleReservoirsTile.targetIntegral > 0.f ? VIEW->settings.stochasticDI.visibleSamples : 0u;
	[unroll]
	for (uint tileSlotIdx = 0u; tileSlotIdx < MAX_VISIBLE_SAMPLES; ++tileSlotIdx)
	{
		visibleReservoirsTile.slots[tileSlotIdx] = min(uint(rngState.Next() * VISIBLE_SAMPLES_PER_TILE), VISIBLE_SAMPLES_PER_TILE - 1u);
	}

	if (!isInside)
	{
		return;
	}

	const GBufferInterface gBuffer = GBufferInterface(CONSTS->gBuffer);

	const SurfaceInfo surface = gBuffer.GetSurfaceInfo(coords);

	// Initial sampling doesn't use light reservoirs of these pixels, their emissive lighting is handled by RT GI
	if (surface.roughness < RTClosure::RoughnessNoResamplingThreshold)
	{
		return;
	}

	const float3 V = normalize(VIEW->sceneView.viewLocation - surface.location);

	const ShadedSurface shadedSurface = surface.GetShadingSurface();

	/*
	 * Two level balance heuristic:
	 * 1. Light vs BRDF: lightSamplingMISWeight = L_num * p_L / (L_num * p_L + brdfConfidenceFactor * B_num * p_B)
	 *                   brdfMISWeight          = brdfConfidenceFactor * B_num * p_B / (L_num * p_L + brdfConfidenceFactor * B_num * p_B)
	 * 2. Light sampling MIS weight split to tile vs visible:
	 *    tile:    lightSamplingMISWeight * L_num * p_L / (L_num * p_L + visibleConfidenceFactor * p_V), divided between L_num tile candidates
	 *    visible: lightSamplingMISWeight * visibleConfidenceFactor * p_V / (L_num * p_L + visibleConfidenceFactor * p_V), divided between visible slots by p_slot / p_V
	 * BRDF candidates are resampled by initial sampling, which doesn't know p_V, so it can only use level 1
	 */
	const uint  lightSamplesNum         = CONSTS->risSamplesNum;
	const uint  brdfSamplesNum          = VIEW->settings.stochasticDI.brdfSamples;
	const float brdfConfidenceFactor    = VIEW->settings.stochasticDI.brdfConfidenceFactor;
	const float visibleConfidenceFactor = VIEW->settings.stochasticDI.visibleSamplesConfidenceFactor;

	DIReservoir lightReservoir = DIReservoir::Create();

	for (uint i = 0u; i < lightSamplesNum; ++i)
	{
		const uint2 tileOffset = uint2(saturate(floor(tilesFraction + float2(rngState.Next(), rngState.Next()))));
		const uint2 tileCoords = clamp(baseLightTile + int2(tileOffset), 0, int2(CONSTS->presampledTilesRes) - 1);
		const uint  tileIdx    = tileCoords.y * CONSTS->presampledTilesRes.x + tileCoords.x;
		const uint  sampleIdx  = tileIdx * PRESAMPLED_RESERVOIRS_PER_TILE + min(uint(rngState.Next() * PRESAMPLED_RESERVOIRS_PER_TILE), PRESAMPLED_RESERVOIRS_PER_TILE - 1u);

		const PresampledTileSample tileSample = CONSTS->presampledTileReservoirs.Load(sampleIdx);

		EmissiveSample sample = (EmissiveSample)0;
		sample.location  = tileSample.location;
		sample.normal    = OctahedronDecodeNormal(tileSample.normal);
		sample.luminance = DecodeRGBFromLogLuv(tileSample.packedLuminance);

		const float p_hat               = Luminance(UnshadowedPathContribution(surface, V, sample));
		const float lightsTileApproxPdf = ComputeLightsTileApproxPDF(tilesFraction, sample);
		const float brdfPdf             = ComputeBRDFPDF(shadedSurface, surface.location, V, sample);
		const float visibleApproxPdf    = visibleReservoirsTile.EvaluateApproxPDF(sample);

		const float lightSamplingMISWeight = lightSamplesNum * lightsTileApproxPdf / (lightSamplesNum * lightsTileApproxPdf + brdfConfidenceFactor * brdfSamplesNum * brdfPdf);
		const float m_i                    = lightsTileApproxPdf > 0.f ? lightSamplingMISWeight * lightsTileApproxPdf / (lightSamplesNum * lightsTileApproxPdf + visibleConfidenceFactor * visibleApproxPdf) : 0.f;

		const float w_i = m_i * p_hat * tileSample.weight;

		lightReservoir.Update(rngState.Next(), sample, p_hat, w_i);
	}

	/*
	 * Visible reservoirs tile samples are resampled with their contribution weights: W = targetIntegral / source target.
	 * Pdf of the sample's own technique is source target normalized by the visible reservoirs tile target integral.
	 * They join light reservoir before its visibility test, because they were visible only from their source pixels
	 */
	[unroll]
	for (uint visibleSampleIdx = 0u; visibleSampleIdx < MAX_VISIBLE_SAMPLES; ++visibleSampleIdx)
	{
		if (visibleSampleIdx < visibleReservoirsTile.num)
		{
			const VisibleReservoirsTileSlot tileSlot = gs_visibleReservoirsTile[visibleReservoirsTile.slots[visibleSampleIdx]];

			if (tileSlot.targetIntegral > 0.f)
			{
				EmissiveSample sample = (EmissiveSample)0;
				sample.location  = tileSlot.location;
				sample.normal    = tileSlot.normal;
				sample.luminance = tileSlot.luminance;

				const float p_hat = Luminance(UnshadowedPathContribution(surface, V, sample));

				const float lightsTileApproxPdf = ComputeLightsTileApproxPDF(tilesFraction, sample);
				const float brdfPdf             = ComputeBRDFPDF(shadedSurface, surface.location, V, sample);
				const float sourceTarget        = EvaluateVisibleSampleSourceTarget(tileSlot.sourceLocation, tileSlot.sourceNormal, sample);
				const float slotApproxPdf       = sourceTarget / visibleReservoirsTile.targetIntegral;
				const float visibleApproxPdf    = visibleReservoirsTile.EvaluateApproxPDF(sample);

				const float lightSamplingMISWeight   = lightSamplesNum * lightsTileApproxPdf / (lightSamplesNum * lightsTileApproxPdf + brdfConfidenceFactor * brdfSamplesNum * brdfPdf);
				const float visibleSamplingMISWeight = visibleConfidenceFactor * visibleApproxPdf / (lightSamplesNum * lightsTileApproxPdf + visibleConfidenceFactor * visibleApproxPdf);

				// Additional step of balance heuristic between drawn slots (each slot source is a separate technique with its own pdf)
				const float slotMISWeight            = slotApproxPdf / visibleApproxPdf;

				const float m_i                      = lightsTileApproxPdf > 0.f ? lightSamplingMISWeight * visibleSamplingMISWeight * slotMISWeight : 0.f;

				const float w_i = m_i * p_hat * (tileSlot.targetIntegral / sourceTarget);

				lightReservoir.Update(rngState.Next(), sample, p_hat, w_i);
			}
			else
			{
				// Slot without sample is still a candidate
				lightReservoir.M += 1u;
			}
		}
	}

	DIPackedLightReservoir packedReservoir;
	packedReservoir.location        = lightReservoir.sample.location;
	packedReservoir.packedLuminance = EncodeRGBToLogLuv(lightReservoir.sample.luminance);
	packedReservoir.normal          = OctahedronEncodeNormal(lightReservoir.sample.normal);
	packedReservoir.weightSum       = lightReservoir.weightSum;
	packedReservoir.selected_p_hat  = lightReservoir.selected_p_hat;
	packedReservoir.M               = lightReservoir.M;
	CONSTS->rwLightReservoirs.Store(GetScreenReservoirIdx(reservoirCoords, CONSTS->reservoirsResolution), packedReservoir);
}
