#include "SculptorShader.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]

[[shader_params(DISpatialResamplingConstants , CONSTS)]]

#include "RayTracing/RayTracingHelpers.hlsli"
#include "Lights/StochasticDI/StochasticDI.hlsli"
#include "Utils/Random.hlsli"


// Make sure that seed is same for whole warp, this will increase cache coherence
// Idea from: https://github.com/EmbarkStudios/kajiya/blob/main/assets/shaders/rtdgi/restir_spatial.hlsl
#define WAVE_COHERENT_SPATIAL_RESAMPLING 0


[shader("raygeneration")]
void DISpatialResamplingRTG()
{
	const uint2 reservoirCoords = DispatchRaysIndex().xy;
	const uint2 coords          = GetDIReservoirSourcePixel(reservoirCoords, SCENE->gpuScene.frameIdx, CONSTS->gBuffer.resolution);

	const GBufferInterface gBuffer = GBufferInterface(CONSTS->gBuffer);

	const SurfaceInfo surface = gBuffer.GetSurfaceInfo(coords);

	const float3 V = normalize(VIEW->sceneView.viewLocation - surface.location);

	DIReservoir reservoir = DIReservoir::Create();

	const uint reservoirIdx = GetScreenReservoirIdx(reservoirCoords, CONSTS->reservoirsResolution);

	// Emissive lighting of these pixels is handled by RT GI
	if (surface.roughness < RTClosure::RoughnessNoResamplingThreshold)
	{
		CONSTS->outReservoirs.Store(reservoirIdx, PackDIReservoir(reservoir));
#if !QUARTER_RESOLUTION
		CONSTS->rwSpecularHitDist.Store(coords, 0.f);
		CONSTS->rwDiffuse.Store(coords, 0.f);
		CONSTS->rwLightDirection.Store(coords, 0.f);
#endif // !QUARTER_RESOLUTION
		return;
	}

	const DIReservoir initialReservoir = UnpackDIReservoir(CONSTS->inReservoirs.Load(reservoirIdx));

	if (initialReservoir.IsValid())
	{
		float p_hat = Luminance(UnshadowedPathContribution(surface, V, initialReservoir.sample));
		if (any(isnan(p_hat)))
		{
			p_hat = 0.f;
		}

		reservoir.Update(0.f, initialReservoir, p_hat);
		reservoir.age = initialReservoir.age;
	}
	else
	{
		reservoir.M = 1u;
	}

	RngState rngState = RngState::Create(coords, SCENE->gpuScene.frameIdx + 7u);

	const int range       = CONSTS->spatialResamplingRange;
	const uint samplesNum = CONSTS->spatialSamplesNum;

	const int2 reservoirsGridRes = DispatchRaysDimensions().xy;

	for (uint i = 0u; i < samplesNum; ++i)
	{
#if WAVE_COHERENT_SPATIAL_RESAMPLING
		const int2 offset = WaveReadLaneFirst((float2(rngState.Next(), rngState.Next()) * 2.f - 1.f) * range);
#else
		const int2 offset = (float2(rngState.Next(), rngState.Next()) * 2.f - 1.f) * range;
#endif

		int2 sampleCoords = abs(int2(reservoirCoords) + offset);
		if (sampleCoords.x >= reservoirsGridRes.x)
		{
			sampleCoords.x = 2 * (reservoirsGridRes.x - 1) - sampleCoords.x;
		}
		if (sampleCoords.y >= reservoirsGridRes.y)
		{
			sampleCoords.y = 2 * (reservoirsGridRes.y - 1) - sampleCoords.y;
		}

#if ENABLE_SURFACE_CHECK
		const uint2 samplePixel = GetDIReservoirSourcePixel(sampleCoords, SCENE->gpuScene.frameIdx, CONSTS->gBuffer.resolution);
		if (!CanResampleSurface(surface, gBuffer.GetWorldLocation(samplePixel), gBuffer.GetWorldNormal(samplePixel)))
		{
			continue;
		}
#endif

		const uint sampleReservoirIdx = GetScreenReservoirIdx(sampleCoords, CONSTS->reservoirsResolution);
		const DIReservoir sampleReservoir = UnpackDIReservoir(CONSTS->inReservoirs.Load(sampleReservoirIdx));

		// Empty reservoirs are candidates without a sample. Skipping them would renormalize over the remaining ones and spread their light into regions that have none
		if (!sampleReservoir.IsValid())
		{
			reservoir.M += 1u;
			continue;
		}

		const float p_hat = Luminance(UnshadowedPathContribution(surface, V, sampleReservoir.sample));

		reservoir.Update(rngState.Next(), sampleReservoir, p_hat);
	}

	reservoir.Normalize();

	if (reservoir.IsValid())
	{
		const float ssLenght = CONSTS->ssrtRange;
		if (!PerformDIVisibilityTest(CONSTS->ssTracer, VIEW->sceneView, surface, reservoir.sample, ssLenght, rngState.Next()))
		{
			reservoir.weightSum = 0.f;
		}
	}

	CONSTS->outReservoirs.Store(reservoirIdx, PackDIReservoir(reservoir));

#if !QUARTER_RESOLUTION
	// Decorrelation
	{
		RngState decorrelationRng = RngState::Create(coords, SCENE->gpuScene.frameIdx + 29278u);

		const float decorrelationProbability = VIEW->settings.stochasticDI.decorrelationProbability;
		if (decorrelationRng.Next() < decorrelationProbability)
		{
			reservoir = UnpackDIReservoir(CONSTS->initialReservoirs.Load(reservoirIdx));
		}
	}

	const DIDemodulatedShading shading = DemodulateDIShading(surface, V, FinalDIShading(surface, V, reservoir.sample, reservoir.weightSum));

	CONSTS->rwSpecularHitDist.Store(coords, shading.specularHitDist);
	CONSTS->rwDiffuse.Store(coords, shading.diffuse);
	CONSTS->rwLightDirection.Store(coords, shading.lightDirection);
#endif // !QUARTER_RESOLUTION
}
