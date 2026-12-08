#include "SculptorShader.hlsli"

#define RT_MATERIAL_TRACING
#define RT_MATERIAL_EMISSIVE_ONLY

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]

[[shader_params(StochasticDIInitialSamplingConstants, CONSTS)]]

#include "RayTracing/RayTracingHelpers.hlsli"
#include "Utils/GBuffer/GBuffer.hlsli"
#include "Utils/Random.hlsli"
#include "Lights/StochasticDI/StochasticDI.hlsli"
#include "Lights/StochasticDI/PresampledTiles.hlsli"
#include "SpecularReflections/RTGITracingUtils.hlsli"


// Area pdf of light candidates. Approximated with tile targets normalized by their integrals, which is enough for MIS weights. Mixes 4 tiles with the same bilinear weights as candidates selection
float ComputeLightsTileApproxPDF(in float2 pixelInTiles, in EmissiveSample sample)
{
	const float2 baseTile = floor(pixelInTiles - 0.5f);
	const float2 fraction = pixelInTiles - 0.5f - baseTile;

	const float luminance = Luminance(sample.luminance);

	float pdf = 0.f;
	for (uint i = 0u; i < 4u; ++i)
	{
		const uint2 offset   = uint2(i & 1u, i >> 1u);
		const float weight   = (offset.x ? fraction.x : 1.f - fraction.x) * (offset.y ? fraction.y : 1.f - fraction.y);
		const uint2 tileCoords = clamp(int2(baseTile) + int2(offset), 0, int2(CONSTS->presampledTilesRes) - 1);

		const PresampledTileData tile = CONSTS->presampledTilesData.Load(tileCoords.y * CONSTS->presampledTilesRes.x + tileCoords.x);
		if (tile.targetIntegral > 0.f)
		{
			pdf += weight * EvaluateTileTarget(tile, sample.location, sample.normal, luminance) / tile.targetIntegral;
		}
	}

	return pdf;
}


EmissiveSample UnpackVisibleSample(in DIVisibleSample visibleSample)
{
	EmissiveSample sample = (EmissiveSample)0;
	sample.location  = visibleSample.location;
	sample.normal    = OctahedronDecodeNormal(visibleSample.normal);
	sample.luminance = DecodeRGBFromLogLuv(visibleSample.packedLuminance);
	return sample;
}


// Tiles are in reservoirs grid and every reservoir writes its slot each frame, so visible reservoirs tiles don't keep stale samples also in quarter resolution
void StoreVisibleSample(in uint2 reservoirCoords, in DIVisibleSample visibleSample)
{
	const uint2 tileCoords      = reservoirCoords / VISIBLE_SAMPLES_TILE_SIZE;
	const uint2 reservoirInTile = reservoirCoords % VISIBLE_SAMPLES_TILE_SIZE;
	CONSTS->rwVisibleSamples.Store((tileCoords.y * CONSTS->visibleSamplesTilesRes.x + tileCoords.x) * VISIBLE_SAMPLES_PER_TILE + reservoirInTile.y * VISIBLE_SAMPLES_TILE_SIZE + reservoirInTile.x, visibleSample);
}


[shader("raygeneration")]
void InitialSamplingRTG()
{
	const uint2 reservoirCoords = DispatchRaysIndex().xy;
	const uint2 coords          = GetDIReservoirSourcePixel(reservoirCoords, SCENE->gpuScene.frameIdx, CONSTS->gBuffer.resolution);

	const GBufferInterface gBuffer = GBufferInterface(CONSTS->gBuffer);

	const SurfaceInfo surface = gBuffer.GetSurfaceInfo(coords);

	const uint reservoirIdx = GetScreenReservoirIdx(reservoirCoords, CONSTS->reservoirsResolution);

	// Emissive lighting of these pixels is handled by RT GI
	if (surface.roughness < RTClosure::RoughnessNoResamplingThreshold)
	{
		const DIPackedReservoir emptyReservoir = PackDIReservoir(DIReservoir::Create());
		CONSTS->outInitialReservoirs.Store(reservoirIdx, emptyReservoir);
		CONSTS->outReservoirs.Store(reservoirIdx, emptyReservoir);
		if (CONSTS->rwContributions.IsValid())
		{
			CONSTS->rwContributions.Store(reservoirIdx, 0.f);
		}
		if (CONSTS->rwVisibleSamples.IsValid())
		{
			DIVisibleSample noSourceSample = (DIVisibleSample)0;
			noSourceSample.targetIntegral = -1.f;
			StoreVisibleSample(reservoirCoords, noSourceSample);
		}
		return;
	}

	const float3 V = normalize(VIEW->sceneView.viewLocation - surface.location);

	RngState rngState = RngState::Create(coords, SCENE->gpuScene.frameIdx + 5309u);

	// Light and BRDF candidates are resampled into separate reservoirs (light reservoir by light sampling), so that visibility can be included in the target when they are merged.
	// BRDF candidates are visible by construction, so only the light reservoir needs a visibility test
	DIReservoir brdfReservoir = DIReservoir::Create();

	const float2 pixelInTiles = (float2(reservoirCoords) + 0.5f) / PRESAMPLING_TILE_SIZE;

	const ShadedSurface shadedSurface = surface.GetShadingSurface();

	// See light sampling for MIS weights
	const uint  lightSamplesNum      = CONSTS->risSamplesNum;
	const uint  brdfSamplesNum       = VIEW->settings.stochasticDI.brdfSamples;
	const float brdfConfidenceFactor = VIEW->settings.stochasticDI.brdfConfidenceFactor;

	for (uint brdfSampleIdx = 0u; brdfSampleIdx < brdfSamplesNum; ++brdfSampleIdx)
	{
		const ShadingSample brdfSample = RTClosure::Sample(shadedSurface, V, rngState);

		EmissiveSample sample = (EmissiveSample)0;
		float p_hat = 0.f;
		float w_i   = 0.f;

		if (brdfSample.pdf > 0.f)
		{
			const float rayOriginOffset = 0.02f;
			const RayHitResult hitResult = RTGITraceRay(surface.location + brdfSample.direction * rayOriginOffset, brdfSample.direction);

			if (hitResult.hitType == RTGBUFFER_HIT_TYPE_VALID_HIT && any(hitResult.emissive > 0.f))
			{
				sample.location  = surface.location + brdfSample.direction * (hitResult.hitDistance + rayOriginOffset);
				sample.normal    = hitResult.normal;
				sample.luminance = hitResult.emissive;
				sample.pdf_A     = ComputeBRDFPDF(shadedSurface, surface.location, V, sample);

				if (sample.pdf_A > 0.f)
				{
					p_hat = Luminance(UnshadowedPathContribution(surface, V, sample));

					const float brdfMISWeight = brdfConfidenceFactor * brdfSamplesNum * sample.pdf_A / (lightSamplesNum * ComputeLightsTileApproxPDF(pixelInTiles, sample) + brdfConfidenceFactor * brdfSamplesNum * sample.pdf_A);
					const float m_i           = brdfMISWeight / brdfSamplesNum;

					w_i = m_i * p_hat / sample.pdf_A;
				}
			}
		}

		brdfReservoir.Update(rngState.Next(), sample, p_hat, w_i);
	}

	const DIPackedLightReservoir packedLightReservoir = CONSTS->lightReservoirs.Load(reservoirIdx);

	DIReservoir lightReservoir = DIReservoir::Create();
	lightReservoir.sample.location  = packedLightReservoir.location;
	lightReservoir.sample.normal    = OctahedronDecodeNormal(packedLightReservoir.normal);
	lightReservoir.sample.luminance = DecodeRGBFromLogLuv(packedLightReservoir.packedLuminance);
	lightReservoir.weightSum        = packedLightReservoir.weightSum;
	lightReservoir.selected_p_hat   = packedLightReservoir.selected_p_hat;
	lightReservoir.M                = uint16_t(packedLightReservoir.M);

	if (lightReservoir.IsValid())
	{
		const float ssLenght = CONSTS->ssrtRange;
		if (!PerformDIVisibilityTest(CONSTS->ssTracer, VIEW->sceneView, surface, lightReservoir.sample, ssLenght, rngState.Next()))
		{
			lightReservoir.weightSum = 0.f;
		}
	}

	DIReservoir initialReservoir = brdfReservoir;
	initialReservoir.Merge(rngState.Next(), lightReservoir);
	initialReservoir.NormalizeGeneralized();

	// Initial reservoir enters temporal resampling as one input with confidence of its candidates num
	DIReservoir reservoir = DIReservoir::Create();
	reservoir.Update(0.f, initialReservoir, initialReservoir.selected_p_hat);

	{
		initialReservoir.M = 1u;
		CONSTS->outInitialReservoirs.Store(reservoirIdx, PackDIReservoir(initialReservoir));

		// Merged sample is visible: occluded light candidates have zero weight and BRDF candidates are visible by construction
		if (CONSTS->rwVisibleSamples.IsValid())
		{
			DIVisibleSample visibleSample = (DIVisibleSample)0;
			visibleSample.sourceLocation = surface.location;
			visibleSample.sourceNormal   = OctahedronEncodeNormal(surface.normal);
			if (initialReservoir.weightSum > 0.f)
			{
				visibleSample.location        = initialReservoir.sample.location;
				visibleSample.packedLuminance = EncodeRGBToLogLuv(initialReservoir.sample.luminance);
				visibleSample.normal          = OctahedronEncodeNormal(initialReservoir.sample.normal);
				visibleSample.targetIntegral  = EvaluateVisibleSampleSourceTarget(surface.location, surface.normal, UnpackVisibleSample(visibleSample)) * initialReservoir.weightSum;
			}
			StoreVisibleSample(reservoirCoords, visibleSample);
		}
	}

	if (CONSTS->historyReservoirs.IsValid() && CONSTS->enableTemporalResampling)
	{
		const float2 uv = (float2(coords) + 0.5f) * CONSTS->gBuffer.pixelSize;

		const float2 motion = CONSTS->motion.Load(uint3(coords, 0u));
		float2 reprojectedUV = uv - motion;
		if (all(saturate(reprojectedUV) == reprojectedUV))
		{
			const uint2 historyReservoirCoords = GetDIReservoirCoords(min(uint2(reprojectedUV * CONSTS->gBuffer.resolution), CONSTS->gBuffer.resolution - 1u));
			const uint2 historyCoords          = GetDIReservoirSourcePixel(historyReservoirCoords, SCENE->gpuScene.frameIdx - 1u, CONSTS->gBuffer.resolution);
			const float2 historyUV             = (float2(historyCoords) + 0.5f) * CONSTS->gBuffer.pixelSize;

			const float historyDepth = CONSTS->historyDepth.Load(historyCoords);
			const float3 historyLocation = NDCToWorldSpace(float3(historyUV * 2.f - 1.f, historyDepth), VIEW->prevFrameSceneView);
			const float3 historyNormal   = OctahedronDecodeNormal(CONSTS->historyNormal.Load(historyCoords));

			if (CanResampleSurface(surface, historyLocation, historyNormal))
			{
				const uint historyReservoirIdx = GetScreenReservoirIdx(historyReservoirCoords, CONSTS->reservoirsResolution);

				DIReservoir historyReservoir = UnpackDIReservoir(CONSTS->historyReservoirs.Load(historyReservoirIdx));

				if (historyReservoir.IsValid() && historyReservoir.age < 16u)
				{
					float p_hat = Luminance(UnshadowedPathContribution(surface, V, historyReservoir.sample));
					if (any(isnan(p_hat)))
					{
						p_hat = 0.f;
					}

					reservoir.Update(rngState.Next(), historyReservoir, p_hat);
					reservoir.age = historyReservoir.age;
				}
			}
		}
	}

	reservoir.Normalize();
	reservoir.age += 1u;
	reservoir.M = 1u;

	CONSTS->outReservoirs.Store(reservoirIdx, PackDIReservoir(reservoir));

	// Target of the selected sample is evaluated for this surface also when it comes from light sampling or history
	if (CONSTS->rwContributions.IsValid())
	{
		const float contribution = reservoir.selected_p_hat * reservoir.weightSum;
		CONSTS->rwContributions.Store(reservoirIdx, isnan(contribution) ? 0.f : contribution);
	}
}
