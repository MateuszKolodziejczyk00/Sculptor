#include "Lights/LightsTiles.hlsli"
#include "Lights/LightingUtils.hlsli"
#include "Lights/Shadows.hlsli"
#include "Atmosphere/Atmosphere.hlsli"
#include "RenderStages/VolumetricFog/VolumetricFog.hlsli"
#include "RayTracing/RTScene.hlsli"
#include "SceneRendering/WSC.hlsli"
#include "Lights/LightsGrid.hlsli"

#ifdef PARAM_DDGIGPUScene
#include "DDGI/DDGITypes.hlsli"
#endif // PARAM_DDGIGPUScene

#ifdef PARAM_ViewShadingParams

#ifndef PARAM_RenderSceneConstants
#error "View shading requires scene constants (directional lights and height fog)"
#endif // PARAM_RenderSceneConstants

// Based on https://themaister.net/blog/2020/01/10/clustered-shading-evolution-in-granite/
uint ClusterMaskRange(uint mask, uint2 range, uint startIdx)
{
	range.x = clamp(range.x, startIdx, startIdx + 32u);
	range.y = clamp(range.y + 1u, range.x, startIdx + 32u);

	const uint numBits = range.y - range.x;
	const uint rangeMask = numBits == 32 ? 0xffffffffu : ((1u << numBits) - 1u) << (range.x - startIdx);
	return mask & uint(rangeMask);
}


struct ClusterInfo
{
	float2 uv;
	float  linearDepth;
};


void CalcReflectedLuminance<TLightingAccumulator : ILightingAccumulator>(in ShadedSurface surface, in SurfaceGeometry geometry, in ClusterInfo cluster, in float3 viewDir, inout TLightingAccumulator accumulator)
{
	// Directional Lights

	{
		for (uint i = 0; i < SCENE->lights.directionalLightsNum; ++i)
		{
			const DirectionalLightGPUData directionalLight = SCENE->lights.directionalLights[i];

			const float3 illuminance = directionalLight.illuminance;

			if (any(illuminance > 0.f) && dot(-directionalLight.direction, surface.normal) > 0.f)
			{
				float visibility = PARAM_ViewShadingParams->shadowMask.SampleLevel(BindlessSamplers::NearestClampEdge(), cluster.uv, 0).x;

				if(visibility > 0.f)
				{
					const float fogTransmittance = EvaluateHeightBasedTransmittanceForSegment(SCENE->lights.heightFog, geometry.location, geometry.location - directionalLight.direction * 1500.f);

					const DiskLightShape sunShape = { -directionalLight.direction, directionalLight.sunShadingDiskCos, directionalLight.sunShadingDiskSin };

					const float attenuation = fogTransmittance * visibility;
					const LightingContribution shadingRes = OpaqueClosure::EvaluateContribution<false, DiskLightShape>(surface, viewDir, sunShape, illuminance) * attenuation;
					accumulator.Accumulate(shadingRes);
				}
			}
		}
	}

	// Point lights
	const uint2 lightsTileCoords = GetLightsTile(cluster.uv, PARAM_ViewShadingParams->lightsData->tileSize);
	const uint tileLightsDataOffset = GetLightsTileDataOffset(lightsTileCoords, PARAM_ViewShadingParams->lightsData->tilesNum, PARAM_ViewShadingParams->lightsData->localLights32Num);
	
	const uint clusterIdx = cluster.linearDepth / PARAM_ViewShadingParams->lightsData->zClusterLength;
	const uint2 clusterRange = clusterIdx < PARAM_ViewShadingParams->lightsData->zClustersNum ? PARAM_ViewShadingParams->diClustersRanges[clusterIdx] : uint2(0u, 0u);
	
	{
		const float3 waveBoundsMin = WaveActiveMin(geometry.location);
		const float3 waveBoundsMax = WaveActiveMax(geometry.location);

		const uint activeLanesNum = WaveActiveCountBits(true);
		const uint laneRank = WavePrefixCountBits(true);

		const uint firstLights32Idx = WaveActiveMin(clusterRange.x) / 32u;
		const uint lastLights32Idx  = WaveActiveMax(clusterRange.y) / 32u;

		for(uint i = firstLights32Idx; i <= lastLights32Idx; ++i)
		{
			const uint candidatesMask = WaveActiveBitOr(ClusterMaskRange(PARAM_ViewShadingParams->diTilesLightsMask[tileLightsDataOffset + i], clusterRange, i << 5u));

			uint lightsMask = 0u;
			for (uint bitIdx = laneRank; WaveActiveAnyTrue(bitIdx < 32u); bitIdx += activeLanesNum)
			{
				bool isLightVisible = false;
				if (bitIdx < 32u && (candidatesMask & (1u << bitIdx)) != 0u)
				{
					const LocalLightInterface candidateLight = PARAM_ViewShadingParams->localLights[i * 32u + bitIdx];
					const float3 closestPoint = clamp(candidateLight.location, waveBoundsMin, waveBoundsMax);
					isLightVisible = Dist2(closestPoint, candidateLight.location) < Pow2(candidateLight.range);
				}
				lightsMask |= WaveActiveBitOr(isLightVisible ? (1u << bitIdx) : 0u);
			}

			while(lightsMask)
			{
				const uint maskBitIdx = firstbitlow(lightsMask);

				const uint lightIdx = i * 32 + maskBitIdx;
				const LocalLightInterface localLight = PARAM_ViewShadingParams->localLights[lightIdx];

				const float3 toLight = localLight.location - geometry.location;

				if (dot(toLight, surface.normal) > 0.f)
				{
					const float distToLight = length(toLight);

					if (distToLight < localLight.range)
					{
						const float3 lightDir = toLight / distToLight;
						const float3 illuminance = GetLightIlluminanceAtLocation(localLight, geometry.location);

						if(any(illuminance > 0.f))
						{
							float visibility = 1.f;
							if (localLight.shadowMapFirstFaceIdx != IDX_NONE_32)
							{
								visibility = EvaluatePointLightShadows(surface, geometry, localLight.location, localLight.range, localLight.shadowMapFirstFaceIdx);
							}
					
							if (visibility > 0.f)
							{
								const LightingContribution shadingRes = CalcLighting(surface, lightDir, viewDir, illuminance) * visibility;
								accumulator.Accumulate(shadingRes);
							}
						}
					}
				}

				lightsMask &= ~(1u << maskBitIdx);
			}
		}
	}
}


#if SPT_META_PARAM_DEBUG_FEATURES
void TiledShadingDebug(in uint2 pixelCoords, in ShadedSurface surface, in SurfaceGeometry geometry, in ClusterInfo cluster)
{
	const uint2 lightsTileCoords = GetLightsTile(cluster.uv, PARAM_ViewShadingParams->lightsData->tileSize);
	const uint tileLightsDataOffset = GetLightsTileDataOffset(lightsTileCoords, PARAM_ViewShadingParams->lightsData->tilesNum, PARAM_ViewShadingParams->lightsData->localLights32Num);
	
	const uint clusterIdx = cluster.linearDepth / PARAM_ViewShadingParams->lightsData->zClusterLength;
	const uint2 clusterRange = clusterIdx < PARAM_ViewShadingParams->lightsData->zClustersNum ? PARAM_ViewShadingParams->diClustersRanges[clusterIdx] : uint2(0u, 0u);

	uint lightsNum = 0u;

	for(uint i = clusterRange.x / 32u; i <= clusterRange.y / 32u; ++i)
	{
		uint lightsMask = PARAM_ViewShadingParams->diTilesLightsMask[tileLightsDataOffset + i];
		lightsMask = ClusterMaskRange(lightsMask, clusterRange, i << 5u);

		while(lightsMask != 0u)
		{
			const uint maskBitIdx = firstbitlow(lightsMask);

			const uint lightIdx = i * 32 + maskBitIdx;
			const LocalLightInterface localLight = PARAM_ViewShadingParams->localLights[lightIdx];

			++lightsNum;

			lightsMask &= ~(1u << maskBitIdx);
		}
	}

	if(lightsNum > 0u)
	{
		debug::WriteDebugPixelOnScreen(pixelCoords, float4(lerp(float3(0.f, 1.f, 1.f), float3(1.f, 0.f, 0.f), saturate(lightsNum / 32u)), 0.5f));
	}
}
#endif // SPT_META_PARAM_DEBUG_FEATURES


struct InScatteringParams
{
	float2 uv;
	float linearDepth;
	
	float3 worldLocation;

	float3 toViewNormal;

	float phaseFunctionAnisotrophy;

	float3 inScatteringColor;

	float froxelDepthRange;

	float directionalLightShadowTerm;
};


float3 ComputeDirectionalLightsInScattering(in InScatteringParams params)
{
	float3 inScattering = 0.f;

	for (uint i = 0; i < SCENE->lights.directionalLightsNum; ++i)
	{
		const DirectionalLightGPUData directionalLight = SCENE->lights.directionalLights[i];

		const float3 illuminance = directionalLight.illuminance;

		if(params.directionalLightShadowTerm > 0.f)
		{
			inScattering += params.directionalLightShadowTerm * PhaseFunction(params.toViewNormal, directionalLight.direction, params.phaseFunctionAnisotrophy) * illuminance;
		}
	}

	return inScattering * params.inScatteringColor;
}


float3 ComputeLocalLightsInScattering(in InScatteringParams params)
{
	float3 inScattering = 0.f;
	
	const uint2 lightsTileCoords = GetLightsTile(params.uv, PARAM_ViewShadingParams->lightsData->tileSize);
	const uint tileLightsDataOffset = GetLightsTileDataOffset(lightsTileCoords, PARAM_ViewShadingParams->lightsData->tilesNum, PARAM_ViewShadingParams->lightsData->localLights32Num);
	
	const uint clusterIdx = params.linearDepth / PARAM_ViewShadingParams->lightsData->zClusterLength;
	const uint2 clusterRange = clusterIdx < PARAM_ViewShadingParams->lightsData->zClustersNum ? PARAM_ViewShadingParams->scatteringClustersRanges[clusterIdx] : uint2(0u, 0u);
	
	// Lights are culled once per wave against the bounds of all lanes' locations, so that the shading loop below is wave-uniform
	const float3 waveBoundsMin = WaveActiveMin(params.worldLocation);
	const float3 waveBoundsMax = WaveActiveMax(params.worldLocation);

	const uint activeLanesNum = WaveActiveCountBits(true);
	const uint laneRank = WavePrefixCountBits(true);

	const uint firstLights32Idx = WaveActiveMin(clusterRange.x) / 32u;
	const uint lastLights32Idx  = WaveActiveMax(clusterRange.y) / 32u;

	for(uint i = firstLights32Idx; i <= lastLights32Idx; ++i)
	{
		const uint candidatesMask = WaveActiveBitOr(ClusterMaskRange(PARAM_ViewShadingParams->scatteringTilesLightsMask[tileLightsDataOffset + i], clusterRange, i << 5u));

		uint lightsMask = 0u;
		for (uint bitIdx = laneRank; WaveActiveAnyTrue(bitIdx < 32u); bitIdx += activeLanesNum)
		{
			bool isLightVisible = false;
			if (bitIdx < 32u && (candidatesMask & (1u << bitIdx)) != 0u)
			{
				const LocalLightInterface candidateLight = PARAM_ViewShadingParams->localLights[i * 32u + bitIdx];
				const float3 closestPoint = clamp(candidateLight.location, waveBoundsMin, waveBoundsMax);
				isLightVisible = Dist2(closestPoint, candidateLight.location) < Pow2(candidateLight.range);
			}
			lightsMask |= WaveActiveBitOr(isLightVisible ? (1u << bitIdx) : 0u);
		}

		while(lightsMask)
		{
			const uint maskBitIdx = firstbitlow(lightsMask);
			lightsMask &= ~(1u << maskBitIdx);

			const LocalLightInterface localLight = PARAM_ViewShadingParams->localLights[i * 32u + maskBitIdx];

			const float3 toLight = localLight.location - params.worldLocation;
			const float dist2 = dot(toLight, toLight);

			if(dist2 < Pow2(localLight.range))
			{
				const float3 lightDir = toLight / sqrt(dist2);
				const float3 illuminance = GetLightIlluminanceAtLocation(localLight, params.worldLocation);

				if (any(illuminance > 0.f))
				{
					float visibility = 1.f;
					if (localLight.shadowMapFirstFaceIdx != IDX_NONE_32)
					{
						visibility = EvaluatePointLightShadowsAtLocation(params.worldLocation, localLight.location, localLight.range, localLight.shadowMapFirstFaceIdx);
					}
			
					if (visibility > 0.f)
					{
						inScattering += visibility * PhaseFunction(params.toViewNormal, -lightDir, params.phaseFunctionAnisotrophy) * illuminance ;
					}
				}
			}
		}
	}

	inScattering *= params.inScatteringColor;
	
	return inScattering;
}

#elif defined(PARAM_RenderSceneConstants)

struct ShadowRayPayload
{
	bool isShadowed;
};


// Clouds transmittance map is rendered only for the first directional light
float SampleCloudsTransmittance(in float3 location)
{
	if (SCENE->lights.hasValidCloudsTransmittanceMap)
	{
		const float4 ctmCS = mul(SCENE->lights.cloudsTransmittanceViewProj, float4(location, 1.f));
		if (all(ctmCS.xy <= ctmCS.w) && all(ctmCS.xy >= -ctmCS.w))
		{
			const float2 ctmUV = (ctmCS.xy / ctmCS.w) * 0.5f + 0.5f;
			return SCENE->lights.cloudsTransmittanceMap.SampleLevel(BindlessSamplers::LinearClampEdge(), ctmUV, 0.f);
		}
	}

	return 1.f;
}


float3 CalcReflectedLuminance_Direct(in ShadedSurface surface, in SurfaceGeometry geometry, in float3 viewDir)
{
	float3 luminance = 0.f;

	// Directional Lights

	{
		for (uint i = 0; i < SCENE->lights.directionalLightsNum; ++i)
		{
			const DirectionalLightGPUData directionalLight = SCENE->lights.directionalLights[i];

			float3 lightIlluminance = directionalLight.illuminance;

			if (i == 0u)
			{
				lightIlluminance *= SampleCloudsTransmittance(geometry.location);
			}

			const float fogTransmittance = EvaluateHeightBasedTransmittanceForSegment(SCENE->lights.heightFog, geometry.location, geometry.location - directionalLight.direction * 1500.f);
			lightIlluminance *= fogTransmittance;

			if (any(lightIlluminance > 0.f) && dot(-directionalLight.direction, surface.normal) > 0.f)
			{
				RayDesc rayDesc;
				rayDesc.TMin        = 0.00f;
				rayDesc.TMax        = 50.f;
				rayDesc.Origin      = geometry.location + geometry.geoNormal * 0.03f;
				rayDesc.Direction   = -directionalLight.direction;

				const float visibility = WSC().SampleShadows(geometry.location, geometry.geoNormal);
				if (visibility > 0.f)
				{
					const DiskLightShape sunShape = { -directionalLight.direction, directionalLight.sunShadingDiskCos, directionalLight.sunShadingDiskSin };
					const LightingContribution shadingRes = OpaqueClosure::EvaluateContribution<false, DiskLightShape>(surface, viewDir, sunShape, lightIlluminance) * visibility;
					luminance += shadingRes.sceneLuminance;
				}
			}
		}
	}

	// Local Lights

	{
		LightsGridCellLights cellLights = LightsGrid().GetCellLights(LIGHTS_GRID_SET_DI, geometry.location);

		uint lightIdx;
		while (cellLights.Next(OUT lightIdx))
		{
			const LocalLightInterface localLight = SCENE->lights.localLights[lightIdx];

			const float3 toLight = localLight.location - geometry.location;

			if (dot(toLight, surface.normal) > 0.f)
			{
				const float distToLight = length(toLight);

				if (distToLight < localLight.range)
				{
					const float3 lightDir = toLight / distToLight;
					const float3 illuminance = GetLightIlluminanceAtLocation(localLight, geometry.location);

					if(any(illuminance > 0.f))
					{
						float visibility = 1.f;
						if (localLight.shadowMapFirstFaceIdx != IDX_NONE_32)
						{
							const float3 biasedLocation  = geometry.location + surface.normal * 0.02f;
							visibility = EvaluatePointLightShadowsAtLocation(geometry.location, biasedLocation, localLight.range, localLight.shadowMapFirstFaceIdx);
						}
				
						if (visibility > 0.f)
						{
							luminance += CalcLighting(surface, lightDir, viewDir, illuminance).sceneLuminance * visibility;
						}
					}
				}
			}
		}
	}

	return luminance;
}

#ifdef PARAM_DDGIGPUScene
float3 CalcReflectedLuminance_Indirect<TDDGISampleContext : IDDGISampleContext>(in ShadedSurface surface, in SurfaceGeometry geometry, in float3 viewDir, in TDDGISampleContext ddgiSampleContext, in float indirectMultiplier)
#else
float3 CalcReflectedLuminance_Indirect(in ShadedSurface surface, in SurfaceGeometry geometry, in float3 viewDir)
#endif // PARAM_DDGIGPUScene
{
	float3 luminance = 0.f;

#if defined(PARAM_DDGIGPUScene)
	const float3 specularDominantDirection = GetSpecularDominantDirection(geometry.geoNormal, reflect(-viewDir, geometry.geoNormal), surface.roughness);
	const float specularWeight = Luminance(surface.f0) / Luminance(surface.f0 + surface.albedo);
	const float3 sampleDirection = normalize(lerp(surface.normal, specularDominantDirection, specularWeight));

	DDGISampleParams diffuseSampleParams = CreateDDGISampleParams(geometry.location, geometry.geoNormal, viewDir);
	diffuseSampleParams.sampleDirection = surface.normal;
	diffuseSampleParams.sampleLocationBiasMultiplier = 1.0f;

	const float3 indirectLuminance = DDGISampleLuminance(diffuseSampleParams, ddgiSampleContext);
	const float3 indirectIlluminance = indirectLuminance * PI;

	const float NdotL = dot(surface.normal, specularDominantDirection);
	const float NdotV = saturate(dot(surface.normal, viewDir));
	const float2 integratedBRDF = GLOBALS->brdfIntegrationLUT.SampleLevel(BindlessSamplers::LinearClampEdge(), float2(NdotV, surface.roughness), 0);
	luminance += indirectLuminance * (surface.f0 * integratedBRDF.x + integratedBRDF.y) * indirectMultiplier * NdotL;

	luminance += brdf_utils::lambert::Evaluate(indirectIlluminance) * surface.albedo * indirectMultiplier * (1.f - integratedBRDF.x);
#endif // defined(PARAM_DDGIGPUScene)

	return luminance;
}

#ifdef PARAM_DDGIGPUScene
float3 CalcReflectedLuminance<TDDGISampleContext : IDDGISampleContext>(in ShadedSurface surface, in SurfaceGeometry geometry, in float3 viewDir, in TDDGISampleContext ddgiSampleContext, in float indirectMultiplier)
#else
float3 CalcReflectedLuminance(in ShadedSurface surface, in SurfaceGeometry geometry, in float3 viewDir)
#endif // PARAM_DDGIGPUScene
{
	return CalcReflectedLuminance_Direct(surface, geometry, viewDir) +
		   CalcReflectedLuminance_Indirect(surface, geometry, viewDir
#ifdef PARAM_DDGIGPUScene
			, ddgiSampleContext, indirectMultiplier
#endif // PARAM_DDGIGPUScene
			);
}

#endif // PARAM_ViewShadingParams / PARAM_RenderSceneConstants
