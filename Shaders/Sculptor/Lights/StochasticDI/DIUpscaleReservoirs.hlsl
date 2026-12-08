#include "SculptorShader.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]

[[shader_params(DIUpscaleReservoirsConstants, CONSTS)]]

#include "RayTracing/RayTracingHelpers.hlsli"
#include "Lights/StochasticDI/StochasticDI.hlsli"


static const float goldenAngle = 2.39996323f;


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


[numthreads(8, 8, 1)]
void DIUpscaleReservoirsCS(CS_INPUT input)
{
	const uint2 coords = input.globalID.xy;

	if (any(coords >= CONSTS->gBuffer.resolution))
	{
		return;
	}

	const GBufferInterface gBuffer = GBufferInterface(CONSTS->gBuffer);

	const SurfaceInfo surface = gBuffer.GetSurfaceInfo(coords);

	// Emissive lighting of these pixels is handled by RT GI
	if (surface.roughness < RTClosure::RoughnessNoResamplingThreshold)
	{
		CONSTS->rwSpecularHitDist.Store(coords, 0.f);
		if (!CONSTS->rwLuminance.IsValid())
		{
			CONSTS->rwDiffuse.Store(coords, 0.f);
			CONSTS->rwLightDirection.Store(coords, 0.f);
		}
		return;
	}

	const float3 toView          = VIEW->sceneView.viewLocation - surface.location;
	const float  surfaceDistance = length(toView);
	const float3 V               = toView / surfaceDistance;

	const uint frameIdx = SCENE->gpuScene.frameIdx;

	RngState rngState = RngState::Create(coords, frameIdx + 1931u);

	const bool decorrelate = rngState.Next() < VIEW->settings.stochasticDI.decorrelationProbability;

	const uint  samplesNum = VIEW->settings.stochasticDI.upscaleSamples;
	const float radius     = VIEW->settings.stochasticDI.upscaleRadius;

	const float rotation     = rngState.Next() * 2.f * PI;
	float radiusJitter = rngState.Next();

	const int2 maxReservoirCoords = int2(CONSTS->reservoirsGridRes) - 1;

	DIReservoir reservoir = DIReservoir::Create();

	for (uint i = 0u; i < samplesNum; ++i)
	{
		const float sampleAngle  = rotation + i * goldenAngle;
		const float sampleRadius = radiusJitter * 32.f;
		radiusJitter = rngState.Next();
		const float2 offset      = float2(cos(sampleAngle), sin(sampleAngle)) * sampleRadius;

		const uint2 candidateCoords = clamp(int2(GetDIReservoirCoords(uint2(max(float2(coords) + 0.5f + offset, 0.f)))), 0, maxReservoirCoords);
		const uint2 candidatePixel  = GetDIReservoirSourcePixel(candidateCoords, frameIdx, CONSTS->gBuffer.resolution);

		const float planeDistance = abs(dot(surface.normal, gBuffer.GetWorldLocation(candidatePixel) - surface.location));
		const float depthWeight   = exp(-planeDistance * 100.f / surfaceDistance);
		const float normalWeight  = Pow2(Pow2(Pow2(saturate(dot(surface.normal, gBuffer.GetWorldNormal(candidatePixel))))));

		if (depthWeight * normalWeight > 0.5f)
		{
			const uint candidateIdx = GetScreenReservoirIdx(candidateCoords, CONSTS->reservoirsResolution);
			reservoir = UnpackDIReservoir(decorrelate ? CONSTS->initialReservoirs.Load(candidateIdx) : CONSTS->inReservoirs.Load(candidateIdx));
			break;
		}
	}

	const StochasticDIShadingResult shadingResult = FinalDIShading(surface, V, reservoir.sample, reservoir.weightSum);

	const DIDemodulatedShading demodulated = DemodulateDIShading(surface, V, shadingResult);

	CONSTS->rwSpecularHitDist.Store(coords, demodulated.specularHitDist);

	// Without separate denoiser DI is resolved here
	if (CONSTS->rwLuminance.IsValid())
	{
		CONSTS->rwLuminance.Store(coords, CONSTS->rwLuminance.Load(coords) + LuminanceToExposedLuminance(shadingResult.diffuse + shadingResult.specular));
	}
	else
	{
		CONSTS->rwDiffuse.Store(coords, demodulated.diffuse);
		CONSTS->rwLightDirection.Store(coords, demodulated.lightDirection);
	}
}
