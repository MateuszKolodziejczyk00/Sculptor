#ifndef VOLUMETRIC_FOG_HLSLI
#define VOLUMETRIC_FOG_HLSLI

#include "Utils/SceneViewUtils.hlsli"
#include "Utils/Culling.hlsli"

[[shader_struct(HeightFogParams)]]


static const float HEIGHT_FOG_MAX_HEIGHT                = 1330.f; // Maximum height for height-based fog, in meters
static const float HEIGHT_FOG_IN_SCATTERING_LUT_MAX_DST = 2000.f;
static const float HEIGHT_FOG_SUN_PATH_LENGTH           = 30000.f;
// Must match depth of the LUT created in VolumetricCloudsRenderer.cpp
static const uint  HEIGHT_FOG_IN_SCATTERING_LUT_SLICES  = 32u;


float4 ComputeScatteringAndExtinction(in float3 fogAlbedo, in float fogExtinction, in float fogDensity)
{
	return float4(fogAlbedo * fogExtinction, fogExtinction) * fogDensity.xxxx;
}


// based on https://advances.realtimerendering.com/s2006/Chapter6-Real-time%20Atmospheric%20Effects%20in%20Games.pdf
float EvaluateHeightBasedDensityAtLocation(float globalDensity, float3 location, float heightFalloff)
{
	if(location.z < HEIGHT_FOG_MAX_HEIGHT)
	{
		return globalDensity * exp(-heightFalloff * location.z);
	}

	return 0.f;
}

float EvaluateHeightFogDensityAtLocation(in HeightFogParams fogParams, in float3 location)
{
	return EvaluateHeightBasedDensityAtLocation(fogParams.density, location, fogParams.heightFalloff);
}


float3 ClipVolumetricFogSegmentEndLocation(in float3 start, inout float3 end, inout float3 segment, inout float segmentLength)
{
	if(end.z > HEIGHT_FOG_MAX_HEIGHT)
	{
		const float t = (HEIGHT_FOG_MAX_HEIGHT - start.z) / segment.z;

		end           = start + segment * t;
		segmentLength = segmentLength * t;
		segment       = end - start;
	}

	return end;
}


float SampleFogScatteringDistance(in HeightFogParams fogParams, in float3 rayOrigin, in float rayLength, in float random)
{
	const float extinction = max(fogParams.extinction * EvaluateHeightFogDensityAtLocation(fogParams, rayOrigin), 1e-5f);
	const float maxCDF = 1.f - exp(-extinction * rayLength);
	return min(-log(1.f - random * maxCDF) / extinction, rayLength);
}


float EvaluateHeightFogOpticalDepthForSegment(in HeightFogParams fogParams, in float3 start, in float3 end)
{
	float3 segment = end - start;
	float segmentLenth = length(segment);

	if(start.z > end.z)
	{
		Swap(start, end);
		segment = -segment;
	}

	if(start.z > HEIGHT_FOG_MAX_HEIGHT)
	{
		return 0.f; // no fog if both points are above the maximum height
	}

	ClipVolumetricFogSegmentEndLocation(start, end, segment, segmentLenth);

	const float z0 = start.z;
	const float z1 = end.z;
	const float dz = z1 - z0;
	
	const float extinction = fogParams.extinction;
	const float density    = fogParams.density;
	const float falloff    = fogParams.heightFalloff;

	float opticalDepth;

	if(dz > 1e-5f)
	{
		// Integral of expt(-falloff * z) is:
		// -1 / falloff * exp(-falloff * z) + C

		// Definite integral of exp(-falloff * z) from z0 to z1
		// = (-1 / falloff) * exp(-falloff * z1) - (-1 / falloff) * exp(-falloff * z0)
		// = (1 / falloff) * (exp(-falloff * z0) - exp(-falloff * z1))

		// We also divide by dz to get the average density over along vertical segment
		// which will be then multiplied by the segment length to get final optical depth

		const float integral = (exp(-falloff * z0) - exp(-falloff * z1)) * rcp(falloff * dz);

		opticalDepth = integral * density * extinction * segmentLenth;

	}
	else
	{
		opticalDepth = exp(-falloff * z0) * density * extinction * segmentLenth;
	}

	return max(fogParams.absorptionPercentage * opticalDepth, 1e-6f);
}


float3 EvaluateHeightBasedTransmittanceForSegment(in HeightFogParams fogParams, in float3 start, in float3 end)
{
	return exp(-EvaluateHeightFogOpticalDepthForSegment(fogParams, start, end) * fogParams.extinctionTint);
}


float3 EvaluateHeightFogSunTransmittance(in HeightFogParams fogParams, in float3 location, in float3 toSun)
{
	// A path going deep below the ground overflows the fog density integral
	const float3 toSunAboveHorizon = float3(toSun.xy, max(toSun.z, 0.f));
	return EvaluateHeightBasedTransmittanceForSegment(fogParams, location, location + toSunAboveHorizon * HEIGHT_FOG_SUN_PATH_LENGTH);
}


float ComputeFogFroxelLinearDepth(in float depth, in float fogNearPlane, in float fogFarPlane)
{
	return fogNearPlane * pow(fogFarPlane / fogNearPlane, depth);
}


float3 FogFroxelToNDC(in float2 fogFroxelUV, in float fogFroxelLinearDepth, in float projectionNear)
{
	return float3(fogFroxelUV * 2.f - 1.f, projectionNear / fogFroxelLinearDepth);
}


float3 ComputeFogFroxelUVW(in float2 uv, in float linearDepth, in float fogNearPlane, in float fogFarPlane)
{
	const float w = log(linearDepth / fogNearPlane) / log(fogFarPlane / fogNearPlane);
	return float3(uv, w);
}

#ifdef PARAM_VolumetricFogConstants

float2 ComputeFogFroxelDepthBounds(in VolumetricFogConstants fogConstants, in uint froxelZ, float3 rcpResolution)
{
	const float depthBegin = ComputeFogFroxelLinearDepth(froxelZ * rcpResolution.z, fogConstants.fogNearPlane, fogConstants.fogFarPlane);
	const float depthEnd = ComputeFogFroxelLinearDepth((froxelZ + 1) * rcpResolution.z, fogConstants.fogNearPlane, fogConstants.fogFarPlane);
	return float2(depthBegin, depthEnd);
}

float ComputeFogDepthJitter(in VolumetricFogConstants fogConstants, in uint2 pixel)
{
	const float blueNoise = GLOBALS->blueNoise256.Load(uint3(pixel & 255u, 0));
	const float goldenRationSequence = (fogConstants.frameIdx & 7u) * SPT_GOLDEN_RATIO;
	return (frac(blueNoise + goldenRationSequence) - 0.5f);
}

float3 ComputeFogGridSampleUVW(in VolumetricFogConstants fogConstants, in SceneViewData sceneView, in uint3 froxel, in uint3 resolution, in SRVTexture2D<float> depthTexture, in SamplerState depthSampler, float bias = 0.05f)
{
	const float3 rcpResolution = 1.f / float3(resolution);
	const float2 froxelLinearDepthBounds = ComputeFogFroxelDepthBounds(fogConstants, froxel.z, rcpResolution);

	const float depthJitter = ComputeFogDepthJitter(fogConstants, froxel.xy);

	// jitter 2d is premultiplied by inv resolution
	const float3 jitter = float3(0.f, 0.f, depthJitter * rcpResolution.z);

	float3 fogFroxelUVW = (float3(froxel) + 0.5f) * rcpResolution + jitter;

	const float geometryDepth = depthTexture.SampleLevel(depthSampler, fogFroxelUVW.xy, 0).r;
	const float geometryLinearDepth = geometryDepth > 0.0f ? ComputeLinearDepth(geometryDepth, sceneView) : -1.f;
	bias = min(bias, geometryLinearDepth * 0.2f);

	if(geometryLinearDepth + bias > froxelLinearDepthBounds.x && geometryLinearDepth < froxelLinearDepthBounds.y)
	{
		fogFroxelUVW.z -= rcpResolution.z;
	}

	return fogFroxelUVW;
}

// SampleTricubic in CompositeLighting reads up to 2 froxels away from the sampled location (in froxel units, converted to screen UV before sampling HiZ)
#define FOG_COMPOSITE_FOOTPRINT_RADIUS 2


uint ComputeCompositeMaxFroxelZ(in VolumetricFogConstants fogConstants, in SceneViewData sceneView, in int2 froxelsBegin, in int2 froxelsEnd)
{
	const float4 footprintUV = float4(froxelsBegin - FOG_COMPOSITE_FOOTPRINT_RADIUS, froxelsEnd + FOG_COMPOSITE_FOOTPRINT_RADIUS) * fogConstants.fogGridInvRes.xyxy;
	const float furthestDepth = SampleHiZFurthestDepth(fogConstants.hiZTexture, BindlessSamplers::LinearMinClampEdge(), fogConstants.hiZResolution, footprintUV);

	const uint maxZ = fogConstants.fogGridRes.z - 1u;

	if (furthestDepth == 0.f)
	{
		return maxZ;
	}

	const float w = ComputeFogFroxelUVW(0.f, ComputeLinearDepth(furthestDepth, sceneView), fogConstants.fogNearPlane, fogConstants.fogFarPlane).z;

	return min(uint(max(w * fogConstants.fogGridRes.z - 0.5f, 0.f)) + 1u, maxZ);
}

#endif // PARAM_VolumetricFogConstants

#endif // VOLUMETRIC_FOG_HLSLI
