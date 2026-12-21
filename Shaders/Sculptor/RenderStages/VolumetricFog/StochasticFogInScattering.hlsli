#ifndef STOCHASTIC_FOG_IN_SCATTERING_HLSLI
#define STOCHASTIC_FOG_IN_SCATTERING_HLSLI

// Single scattering sample along a traced ray segment, scaled by the height fog in-scattering LUT
// Requires scene constants, DDGI scene and cloudscape probes params, and Lights/Lighting.hlsli included before (it has no include guard)

#include "RenderStages/VolumetricFog/VolumetricFog.hlsli"
#include "Atmosphere/VolumetricClouds/Cloudscape.hlsli"
#include "DDGI/DDGITypes.hlsli"


// Trilinear sample of probes average luminance from the finest volume containing the location
float3 SampleDDGIAverageLuminance(in float3 location, in float3 toRayOrigin, in float distToRayOrigin)
{
	const DDGIVolumeSampleInfo sampleInfo = GetDDGIVolumeSampleInfo(location);
	if (sampleInfo.volumeIndices[0] == IDX_NONE_32)
	{
		return 0.f;
	}

	const DDGIVolumeGPUParams volumeParams = PARAM_DDGIGPUScene->volumesDef.volumes[sampleInfo.volumeIndices[0]];

	// Bias by probes spacing of the selected volume towards the ray origin, but never beyond it
	const float biasDist = min(length(toRayOrigin * volumeParams.probesSpacing), distToRayOrigin);
	const float3 biasedLocation = location + toRayOrigin * biasDist;

	// Clamped to the volume, so filtering never crosses the wrap seam between first and last probe
	const float3 probeCoords = clamp((biasedLocation - volumeParams.probesOriginWorldLocation) * volumeParams.rcpProbesSpacing, 0.f, float3(volumeParams.probesVolumeResolution - 1u));

	// Texture is wrapped, so repeat addressing keeps neighbor probes adjacent
	const float3 uvw = (probeCoords + float3(volumeParams.probesWrapCoords) + 0.5f) / float3(volumeParams.probesVolumeResolution);

	// Invalidated probes store -1
	return max(volumeParams.averageLuminanceTexture.SampleLevel(BindlessSamplers::LinearRepeat(), uvw, 0.f), 0.f);
}


// In-scattered luminance divided by scattering coefficient
float3 ComputeFogInScatteringAtLocation(in float3 location, in float3 toRayOrigin, in float distToRayOrigin, in bool useLocalLights)
{
	float3 inScattering = 0.f;

	for (uint i = 0; i < SCENE->lights.directionalLightsNum; ++i)
	{
		const DirectionalLightGPUData directionalLight = SCENE->lights.directionalLights[i];

		float visibility = WSC().SampleShadows(location);
		if (i == 0u)
		{
			visibility *= SampleCloudsTransmittance(location);
		}

		if (visibility > 0.f)
		{
			const float3 fogTransmittance = EvaluateHeightFogSunTransmittance(SCENE->lights.heightFog, location, -directionalLight.direction);
			inScattering += visibility * fogTransmittance * PhaseFunction(toRayOrigin, directionalLight.direction, SCENE->lights.heightFog.phaseAnisotropy) * directionalLight.illuminance;
		}
	}

	if (useLocalLights)
	{
		LightsGridCellLights cellLights = LightsGrid().GetCellLights(LIGHTS_GRID_SET_SCATTERING, location);

		uint lightIdx;
		while (cellLights.Next(OUT lightIdx))
		{
			const LocalLightInterface localLight = SCENE->lights.localLights[lightIdx];

			const float3 toLight = localLight.location - location;
			const float dist2 = dot(toLight, toLight);

			if (dist2 < Pow2(localLight.range))
			{
				const float3 illuminance = GetLightIlluminanceAtLocation(localLight, location);

				if (any(illuminance > 0.f))
				{
					float visibility = 1.f;
					if (localLight.shadowMapFirstFaceIdx != IDX_NONE_32)
					{
						visibility = EvaluatePointLightShadowsAtLocation(location, localLight.location, localLight.range, localLight.shadowMapFirstFaceIdx);
					}

					inScattering += visibility * PhaseFunction(toRayOrigin, -toLight * rsqrt(dist2), SCENE->lights.heightFog.phaseAnisotropy) * illuminance;
				}
			}
		}
	}

	// Isotropic phase (1 / 4pi) integrated over the sphere (4pi)
	inScattering += SampleDDGIAverageLuminance(location, toRayOrigin, distToRayOrigin);

	return inScattering;
}


// Scattering distance should come from SampleFogScatteringDistance
float3 ComputeStochasticFogInScattering(in float3 rayOrigin, in float3 rayDirection, in float rayLength, in float scatteringDistance, in bool useLocalLights)
{
	const float3 inScattering = ComputeFogInScatteringAtLocation(rayOrigin + rayDirection * scatteringDistance, -rayDirection, scatteringDistance, useLocalLights);

	// LUT stores in-scattering for unit illuminance with isotropic phase function (1 / 4pi) baked in
	const float3 lutInScattering = SampleHeightFogInScatteringLUT(rayOrigin, rayDirection, rayLength) * (4.f * PI);

	return inScattering * lutInScattering;
}

#endif // STOCHASTIC_FOG_IN_SCATTERING_HLSLI
