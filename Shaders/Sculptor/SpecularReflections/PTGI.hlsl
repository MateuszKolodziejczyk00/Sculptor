#include "SculptorShader.hlsli"

#define RT_MATERIAL_TRACING

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]
[[shader_params(PTGIConstants, CONSTS)]]
[[shader_params(CloudscapeProbesParams, CLOUDSCAPE)]]
[[shader_params(SharcCacheParams, PARAMS_SHARC_CACHE)]]

#include "SpecularReflections/RTGITracingUtils.hlsli"
#include "SpecularReflections/SculptorSharcQuery.hlsli"

#include "Atmosphere/Atmosphere.hlsli"
#include "Atmosphere/VolumetricClouds/Cloudscape.hlsli"
#include "RenderStages/VolumetricFog/VolumetricFog.hlsli"

#include "Utils/SceneViewUtils.hlsli"
#include "Utils/ScreenSpaceTracer.hlsli"
#include "Utils/GBuffer/GBuffer.hlsli"
#include "Utils/Wave.hlsli"


static const float rayOriginOffset = 0.02f;
static const float missHitDistance = 2000.f;

// Fog samples further from the ray origin skip local lights
static const float fogLocalLightsMaxScatteringDistance = 25.f;


// Must match fog samples buffer size in SpecularReflectionsRenderStage.cpp
uint GetFogSamplesCapacity()
{
	const uint2 resolution = CONSTS->gpuGBuffer.GetResolution();
	return resolution.x * resolution.y;
}


float3 GTAOMultiBounce(in float visibility, float3 albedo)
{
	const float3 a =  2.0404f * albedo - 0.3324f;
	const float3 b = -4.7951f * albedo + 0.6417f;
	const float3 c =  2.7552f * albedo + 0.6903f;

	const float x = visibility;

	return max(x, ((x *	a + b) * x + c) * x);
}


void EnqueueFogSample(in uint2 pixel, in float3 rayOrigin, in float rayLength, in float random)
{
	const float scatteringDistance = SampleFogScatteringDistance(SCENE->lights.heightFog, rayOrigin, rayLength, random);

	const bool useLocalLights = scatteringDistance < fogLocalLightsMaxScatteringDistance;

	const uint2 localLightsBallot = WaveActiveBallot(useLocalLights).xy;
	const uint localLightsNum = countbits(localLightsBallot.x) + countbits(localLightsBallot.y);
	const uint noLocalLightsNum = WaveActiveCountBits(true) - localLightsNum;

	uint localLightsOffset   = 0u;
	uint noLocalLightsOffset = 0u;
	if (WaveIsFirstLane())
	{
		const uint samplesNum = localLightsNum + noLocalLightsNum;
		const uint samplesOffset = CONSTS->rwFogIndirectArgs.Cast<uint>().AtomicAdd(3u, samplesNum);
		CONSTS->rwFogIndirectArgs.Cast<uint>().AtomicMax(0u, (samplesOffset + samplesNum + 63u) / 64u);

		localLightsOffset   = CONSTS->rwFogIndirectArgs.Cast<uint>().AtomicAdd(4u, localLightsNum);
		noLocalLightsOffset = CONSTS->rwFogIndirectArgs.Cast<uint>().AtomicAdd(5u, noLocalLightsNum);
	}

	// Wave reads must stay outside of the select below, it's compiled to a branch
	localLightsOffset   = WaveReadLaneFirst(localLightsOffset);
	noLocalLightsOffset = WaveReadLaneFirst(noLocalLightsOffset);

	const uint compactedLocalLightsIdx = GetCompactedIndex(localLightsBallot, WaveGetLaneIndex());
	const uint compactedNoLocalLightsIdx = WavePrefixCountBits(true) - compactedLocalLightsIdx;

	const uint sampleIdx = useLocalLights
	                     ? localLightsOffset + compactedLocalLightsIdx
	                     : GetFogSamplesCapacity() - 1u - (noLocalLightsOffset + compactedNoLocalLightsIdx);

	CONSTS->rwFogSamples.Store(sampleIdx, uint2(pixel.x | (pixel.y << 16u), asuint(scatteringDistance)));
}


float3 ShadeMiss(in float3 location, in float3 rayDirection)
{
	const float3 locationInAtmoshpere = GetLocationInAtmosphere(*CONSTS->atmosphereParams, location);
	float3 luminance = GetLuminanceFromSkyViewLUT(*CONSTS->atmosphereParams, CONSTS->skyViewLUT, BindlessSamplers::LinearClampEdge(), locationInAtmoshpere, rayDirection);

	const CloudscapeSample cloudscapeSample = SampleHighResCloudscape(location, rayDirection);
	luminance = cloudscapeSample.inScattering + luminance * cloudscapeSample.transmittance;

	return luminance;
}


float3 ShadeHit(in float3 hitLocation, in float3 rayDirection, in RayHitResult hitResult, inout RngState rng)
{
	const float3 tangent   = abs(dot(hitResult.normal, UP_VECTOR)) > 0.9f ? cross(hitResult.normal, RIGHT_VECTOR) : cross(hitResult.normal, UP_VECTOR);
	const float3 bitangent = cross(hitResult.normal, tangent);

	const HashGridParameters gridParams = CreateHashGridParameters(VIEW->sceneView.viewLocation);
	const float voxelSize = HashGridGetVoxelSize(HashGridGetLevel(hitLocation, gridParams), gridParams);

	const float2 normalizedOffset = float2(rng.Next(), rng.Next()) * 2.f - 1.f;

	SharcQuery query;
	query.location = hitLocation + voxelSize * normalizedOffset.x * tangent + voxelSize * normalizedOffset.y * bitangent;
	query.normal   = hitResult.normal;
#if SHARC_MATERIAL_DEMODULATION
	const ShadedSurface surface = hitResult.AsShadedSurface();
	query.materialDemodulation = ComputeMaterialDemodulation(surface.albedo, surface.f0, dot(-rayDirection, hitResult.normal), surface.roughness);
#endif // SHARC_MATERIAL_DEMODULATION
	// Emissive is handled by stochastic DI
#if SHARC_SEPARATE_EMISSIVE
	query.emissive = 0.f;
#endif // SHARC_SEPARATE_EMISSIVE

	float3 luminance;
	if (!QueryCachedLuminance(VIEW->sceneView.viewLocation, VIEW->viewExposure->exposure, query, OUT luminance))
	{
		luminance = 0.f;
	}

	return luminance;
}


[shader("raygeneration")]
void PTGIRTG()
{
	const uint2 pixel = DispatchRaysIndex().xy;

	RngState rng = RngState::Create(pixel, CONSTS->seed);

	if (all(pixel == 0u))
	{
		CONSTS->rwFogIndirectArgs[0].dispatchGroups.yz = 1u;
	}

	const float selectionPdf = CONSTS->resolutionScale;
	const bool isTraced = rng.Next() < selectionPdf;

	const SurfaceInfo surface = CONSTS->gpuGBuffer.GetSurfaceInfo(pixel);

	const bool shouldTrace = isTraced && surface.depth > 0.f;
	ReorderThread(shouldTrace ? 1u : 0u, 1u);

	if (!shouldTrace)
	{
		CONSTS->rwSpecularHitDist[pixel] = 0.f;
		return;
	}

	const float3 toView = normalize(VIEW->sceneView.viewLocation - surface.location);
	const ShadedSurface shadedSurface = surface.GetShadingSurface();

	const ShadingSample sample = RTClosure::Sample(shadedSurface, toView, rng);

	const BRDFLobes lobes = RTClosure::RTEvaluate(shadedSurface, toView, sample.direction);

	float3 specularThroughput = lobes.specular;
	float3 diffuseThroughput = lobes.diffuse;

	if (sample.pdf < 0.f)
	{
		diffuseThroughput = 0.f;
	}
	else if (sample.pdf > 0.f)
	{
		const float rcpPdf = 1.f / sample.pdf;

		specularThroughput *= rcpPdf;
		diffuseThroughput  *= rcpPdf;
	}

	const float rcpSelectionPdf = 1.f / selectionPdf;
	specularThroughput *= rcpSelectionPdf;
	diffuseThroughput  *= rcpSelectionPdf;

	const float occlusion = CONSTS->occlusionTexture.Load(pixel);

	diffuseThroughput *= GTAOMultiBounce(occlusion, shadedSurface.albedo);

	const SSTraceResult ssResult = TraceScreenSpaceRay<false, 2u>(CONSTS->ssrTracer, VIEW->sceneView, surface.uv, surface.depth, sample.direction, CONSTS->ssrTraceLength, rng.Next());

	RayHitResult hitResult;

	if (ssResult.isHit)
	{
		const SurfaceInfo hitSurface = CONSTS->gpuGBuffer.GetSurfaceInfo(uint2(ssResult.hitUV * CONSTS->gpuGBuffer.GetResolution()));
		hitResult.normal             = hitSurface.normal;
		hitResult.roughness          = hitSurface.roughness;
		hitResult.clearCoatWeight    = hitSurface.clearCoatWeight;
		hitResult.clearCoatRoughness = hitSurface.clearCoatRoughness;
		hitResult.baseColor          = hitSurface.baseColorMetallic.rgb;
		hitResult.metallic           = hitSurface.baseColorMetallic.a;
		hitResult.emissive           = hitSurface.emissive;
		hitResult.hitType            = RTGBUFFER_HIT_TYPE_VALID_HIT;
		hitResult.hitDistance        = ssResult.hitDist;
	}

	[branch]
	if (!ssResult.isHit)
	{
		const float traceStartDist = max(ssResult.unoccludedDist * 0.99f, rayOriginOffset);
		hitResult = RTGITraceRay(surface.location + sample.direction * traceStartDist, sample.direction);
		hitResult.hitDistance += traceStartDist;
	}

	float3 incomingLuminance = 0.f;
	float hitDistance = 0.f;

	if (hitResult.hitType == RTGBUFFER_HIT_TYPE_VALID_HIT)
	{
		hitDistance = hitResult.hitDistance;

		incomingLuminance = ShadeHit(surface.location + sample.direction * hitDistance, sample.direction, hitResult, INOUT rng);

		// Stochastic DI skips these pixels, so emissive has to be included here
		if (surface.roughness < RTClosure::RoughnessNoResamplingThreshold)
		{
			incomingLuminance += hitResult.emissive;
		}
	}
	else if (hitResult.hitType == RTGBUFFER_HIT_TYPE_NO_HIT)
	{
		hitDistance = missHitDistance;

		incomingLuminance = ShadeMiss(surface.location, sample.direction);
	}

	if (hitDistance > 0.f)
	{
		incomingLuminance *= EvaluateHeightBasedTransmittanceForSegment(CONSTS->heightFog, surface.location, surface.location + sample.direction * hitDistance);

		RngState fogRng = RngState::Create(pixel, CONSTS->seed + 1u);
		EnqueueFogSample(pixel, surface.location, hitDistance, fogRng.Next());
	}

	const float3 throughput = specularThroughput + diffuseThroughput;

	CONSTS->rwLuminance[pixel]       = CONSTS->rwLuminance[pixel] + LuminanceToExposedLuminance(throughput * incomingLuminance);
	CONSTS->rwSpecularHitDist[pixel] = float4(0.f, 0.f, 0.f, hitDistance);
}
