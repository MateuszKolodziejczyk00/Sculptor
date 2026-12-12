#include "SculptorShader.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]
[[shader_params(PTGIConstants, CONSTS)]]
[[shader_params(CloudscapeProbesParams, CLOUDSCAPE)]]
[[shader_params(DDGIGPUScene, PARAMS_DDGI_SCENE)]]

#include "Shading/Shading.hlsli"
#include "Utils/Random.hlsli"

#include "Lights/Lighting.hlsli"
#include "RenderStages/VolumetricFog/StochasticFogInScattering.hlsli"

#include "Utils/SceneViewUtils.hlsli"
#include "Utils/GBuffer/GBuffer.hlsli"


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


[numthreads(64, 1, 1)]
void PTGIFogInScatteringCS(CS_INPUT input)
{
	const uint threadIdx = input.globalID.x;

	const uint2 resolution = CONSTS->gpuGBuffer.GetResolution();

	const PTGIFogIndirectArgs fogArgs = CONSTS->rwFogIndirectArgs[0];
	if (threadIdx >= fogArgs.samplesNum)
	{
		return;
	}

	// Samples with local lights are at the beginning of the buffer, samples without them at the end
	const bool useLocalLights = threadIdx < fogArgs.localLightsSamplesNum;

	const uint sampleIdx = useLocalLights ? threadIdx : resolution.x * resolution.y - 1u - (threadIdx - fogArgs.localLightsSamplesNum);

	const uint2 fogSample = CONSTS->rwFogSamples.Load(sampleIdx);
	const uint2 pixel = uint2(fogSample.x & 0xFFFFu, fogSample.x >> 16u);
	const float scatteringDistance = asfloat(fogSample.y);

	const float hitDistance = CONSTS->rwSpecularHitDist[pixel].w;
	SPT_CHECK(hitDistance > 0.f);

	// Replays sample generation from PTGIRTG (PTGI.hlsl), must match it
	RngState ptgiRng = RngState::Create(pixel, CONSTS->seed);
	ptgiRng.Next();

	const SurfaceInfo surface = CONSTS->gpuGBuffer.GetSurfaceInfo(pixel);

	const float3 toView = normalize(VIEW->sceneView.viewLocation - surface.location);
	const ShadedSurface shadedSurface = surface.GetShadingSurface();

	const ShadingSample sample = RTClosure::Sample(shadedSurface, toView, ptgiRng);

	const BRDFLobes lobes = RTClosure::RTEvaluate(shadedSurface, toView, sample.direction);

	float3 throughput = 0.f;
	if (sample.pdf < 0.f)
	{
		throughput = lobes.specular;
	}
	else if (sample.pdf > 0.f)
	{
		throughput = (lobes.diffuse + lobes.specular) / sample.pdf;
	}

	throughput /= CONSTS->resolutionScale;

	const float3 inScattering = ComputeStochasticFogInScattering(surface.location, sample.direction, hitDistance, scatteringDistance, useLocalLights);

	CONSTS->rwLuminance[pixel] = CONSTS->rwLuminance[pixel] + LuminanceToExposedLuminance(throughput * inScattering);
}
