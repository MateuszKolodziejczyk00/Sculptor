#ifndef STOCHASTIC_DI_HLSLI
#define STOCHASTIC_DI_HLSLI

#include "Utils/MortonCode.hlsli"
#include "Utils/Packing.hlsli"
#include "Utils/GBuffer/GBuffer.hlsli"
#include "Utils/ScreenSpaceTracer.hlsli"
#include "Utils/Random.hlsli"
#include "Lights/StochasticDI/EmissiveSample.hlsli"


[[shader_struct(DIPackedReservoir)]]


struct DIReservoir
{
	EmissiveSample sample;
	uint16_t   M;
	uint16_t   age;
	float      weightSum;
	float      selected_p_hat;

	static DIReservoir Create()
	{
		DIReservoir reservoir;
		reservoir.sample.location  = 0.f;
		reservoir.sample.normal    = 0.f;
		reservoir.sample.luminance = 0.f;
		reservoir.sample.pdf_A     = 0.f;
		reservoir.M                = 0u;
		reservoir.age              = 0u;
		reservoir.weightSum        = 0.f;
		reservoir.selected_p_hat   = 0.f;

		return reservoir;
	}

	bool IsValid()
	{
		return selected_p_hat > 0.f;
	}

	[mutating] bool Update(in float rnd, in EmissiveSample newSample, in float p_hat)
	{
		return Update(rnd, newSample, p_hat, p_hat / newSample.pdf_A);
	}

	[mutating] bool Update(in float rnd, in EmissiveSample newSample, in float p_hat, in float w_i)
	{
		weightSum += w_i;
		M         += 1u;

		const bool updateReservoir = (rnd * weightSum < w_i);

		if(updateReservoir)
		{
			sample         = newSample;
			selected_p_hat = p_hat;
		}

		return updateReservoir;
	}

	[mutating] bool Update(in float rnd, in DIReservoir other, in float p_hat)
	{
		const float w_i = other.M * p_hat * other.weightSum;

		weightSum += w_i;
		M         += other.M;

		const bool updateReservoir = (rnd * weightSum < w_i);

		if(updateReservoir)
		{
			sample         = other.sample;
			selected_p_hat = p_hat;
		}

		return updateReservoir;
	}

	// Both reservoirs must be unnormalized and use the same target
	[mutating] bool Merge(in float rnd, in DIReservoir other)
	{
		weightSum += other.weightSum;
		M         += other.M;

		const bool updateReservoir = (rnd * weightSum < other.weightSum);

		if (updateReservoir)
		{
			sample         = other.sample;
			selected_p_hat = other.selected_p_hat;
		}

		return updateReservoir;
	}

	[mutating] void Normalize()
	{
		weightSum = selected_p_hat > 0.f ? (1.f / selected_p_hat) * weightSum * (1.f / M) : 0.f;
	}

	// Generalized RIS: MIS weights are already in w_i, so there is no 1/M
	[mutating] void NormalizeGeneralized()
	{
		weightSum = selected_p_hat > 0.f ? weightSum / selected_p_hat : 0.f;
	}
};


uint GetScreenReservoirIdx(in uint2 coords, in uint2 resolution)
{
	const uint2 tileSize = uint2(64u, 64u);
	const uint2 tilesRes = resolution >> 6;
	const uint2 tileCoords = coords >> 6;

	const uint tileIdx = tileCoords.y * tilesRes.x + tileCoords.x;

	const uint2 coordsInTile = coords & 63u;
	const uint reservoirIdxInTile = EncodeMorton2(coordsInTile);

	return tileIdx * Pow2(64u) + reservoirIdxInTile;
}


// In quarter resolution each reservoir belongs to one full resolution pixel of its 2x2 block, chosen randomly every frame to avoid fixed patterns that could correlate the upscaled signal
uint2 GetDIReservoirSourcePixel(in uint2 reservoirCoords, in uint frameIdx, in uint2 resolution)
{
	if (!VIEW->settings.stochasticDI.quarterResolution)
	{
		return reservoirCoords;
	}

	const uint hash = PCGHash(PCGHash(reservoirCoords.x ^ PCGHash(reservoirCoords.y)) ^ frameIdx);
	return min(reservoirCoords * 2u + uint2(hash & 1u, (hash >> 1u) & 1u), resolution - 1u);
}


uint2 GetDIReservoirCoords(in uint2 pixelCoords)
{
	return VIEW->settings.stochasticDI.quarterResolution ? pixelCoords / 2u : pixelCoords;
}


DIPackedReservoir PackDIReservoir(in DIReservoir reservoir)
{
	DIPackedReservoir packed;
	packed.location          = reservoir.sample.location;
	packed.packedLuminance   = EncodeRGBToLogLuv(reservoir.sample.luminance);
	packed.hitNormal         = OctahedronEncodeNormal(reservoir.sample.normal);
	packed.weight            = reservoir.weightSum;
	packed.MAndProps         = (min(reservoir.M, 30u) & 0xFFu) | (reservoir.age << 8u);

	return packed;
}


DIReservoir UnpackDIReservoir(in DIPackedReservoir packedReservoir)
{
	DIReservoir reservoir;
	reservoir.sample.location  = packedReservoir.location;
	reservoir.sample.luminance = DecodeRGBFromLogLuv(packedReservoir.packedLuminance);
	reservoir.sample.normal    = OctahedronDecodeNormal(packedReservoir.hitNormal);
	reservoir.weightSum        = packedReservoir.weight;
	reservoir.M                = uint16_t(packedReservoir.MAndProps & 0xFFu);
	reservoir.age              = uint16_t((packedReservoir.MAndProps >> 8u) & 0xFFu);
	reservoir.selected_p_hat   = reservoir.weightSum > 0.f ? reservoir.weightSum / reservoir.M : 0.f;

	return reservoir;
}


/*
 * Samples are generated uniformly on the area of the emissive geometry.
 * This means that pdf is in area measure. When we evaluate sample contribution, this needs to be converted to solid angle measure
 * Based on https://pbr-book.org/4ed/Monte_Carlo_Integration/Transforming_between_Distributions, in order to do this conversion, we need to multiply area pdf by inverse of dw/dA
 * dw/dA = cos(theta) / r^2 (as described in https://pbr-book.org/4ed/Radiometry,_Spectra,_and_Color/Working_with_Radiometric_Integrals)
 * therefore:
 *
 * pdf_w = pdf_A * (dw/dA)^(-1) = pdf_A * r^2 / cos(theta)
 *
 * With such sample distribution Light Transport Equation requires additional Geometric term which is defined in PBRT in https://pbr-book.org/4ed/Light_Transport_I_Surface_Reflection/The_Light_Transport_Equation as jacobian,
 * that relates solid angle to area measure therefore it's based on dw/dA
 *
 * G = dw/dA = cos(theta) / r^2
 *
 * In case of PBRT, Geometry term additionally include visiblity term V which is necessary when samples are generated on the area of the light source,
 * but in our case, it's skipped to be able to compute unshadowed path contribution. Additionally, we also don't include NoL in the geometric term
 * So essentially, GeometricTerm should be the same as the one used in Bitterli paper: https://research.nvidia.com/sites/default/files/pubs/2020-07_Spatiotemporal-reservoir-resampling/ReSTIR.pdf
 */
float AreaToSolidAnglePDF(float pdf_A, float3 sampleNormal, float3 toSample)
{
	const float cosTheta = dot(sampleNormal, normalize(-toSample));
	const float r2 = dot(toSample, toSample);
	return cosTheta > 0.f ? pdf_A * r2 / cosTheta : 0.f;
}


float GeometricTermNoVisibility(float3 sampleNormal, float3 L, float r2)
{
	const float cosTheta = dot(sampleNormal, -L);
	return max(cosTheta / r2, 0.f);
}


float3 UnshadowedPathContribution(in SurfaceInfo surface, in float3 V, in EmissiveSample sample)
{
	float3 Li = 0.f;

	const float3 toSample = sample.location - surface.location;
	const float r2 = dot(toSample, toSample);
	const float3 L = toSample / sqrt(r2);

	const float G = GeometricTermNoVisibility(sample.normal, L, r2);

	if (G < 1e-6f)
	{
		return Li;
	}

	const float NdotL = max(dot(surface.normal, L), 0.f);

	const BRDFLobes lobes = RTClosure::RTEvaluate(surface.GetShadingSurface(), V, L);
	Li = sample.luminance * (lobes.diffuse + lobes.specular) * G;

	return Li;
}


float ComputeBRDFPDF(in ShadedSurface shadedSurface, in float3 location, in float3 V, in EmissiveSample sample)
{
	const float3 toSample = sample.location - location;
	const float  r2       = dot(toSample, toSample);
	const float3 L        = toSample * rsqrt(r2);
	const float  cosLight = dot(sample.normal, -L);
	// Convert pdf from solid angle measure to area measure
	return cosLight > 0.f ? RTClosure::PDF(shadedSurface, V, L) * cosLight / r2 : 0.f;
}


// Only for MIS weights, so it doesn't have to match the real target
float EvaluateVisibleSampleSourceTarget(in float3 sourceLocation, in float3 sourceNormal, in EmissiveSample sample)
{
	const float3 toSample = sample.location - sourceLocation;
	const float  r2       = dot(toSample, toSample);
	const float3 L        = toSample * rsqrt(r2);
	return Luminance(sample.luminance) * GeometricTermNoVisibility(sample.normal, L, r2) * max(dot(sourceNormal, L), 0.f);
}


struct StochasticDIShadingResult
{
	float3 specular;
	float3 diffuse;
	float3 lightDirection;
	float hitDistance;
};


StochasticDIShadingResult FinalDIShading(in SurfaceInfo surface, in float3 V, in EmissiveSample sample, in float weight)
{
	StochasticDIShadingResult result;
	result.specular = 0.f;
	result.diffuse  = 0.f;

	const float3 toSample   = sample.location - surface.location;
	const float r2          = dot(toSample, toSample);
	const float hitDistance = sqrt(r2);
	const float3 L          = toSample / hitDistance;

	result.lightDirection = L;
	result.hitDistance    = hitDistance;

	const float G = GeometricTermNoVisibility(sample.normal, L, r2);

	if (G < 1e-6f)
	{
		return result;
	}

	const float NdotL = max(dot(surface.normal, L), 0.f);

	if (NdotL > 0.f)
	{
		const BRDFLobes lobes = RTClosure::RTEvaluate(surface.GetShadingSurface(), V, L);

		const float3 Li = sample.luminance * G * weight;
		
		result.diffuse  = lobes.diffuse  * Li;
		result.specular = lobes.specular * Li;
	}

	return result;
}


struct DIDemodulatedShading
{
	float4 specularHitDist;
	float3 diffuse;
	float2 lightDirection;
};


DIDemodulatedShading DemodulateDIShading(in SurfaceInfo surface, in float3 V, in StochasticDIShadingResult shadingResult)
{
	float3 diffuseLo = shadingResult.diffuse;
	diffuseLo = LuminanceToExposedLuminance(diffuseLo);
	diffuseLo /= max(surface.diffuseColor, SMALL_NUMBER);

	const float NdotV = saturate(dot(surface.normal, V));
	const float2 integratedBRDF = GLOBALS->brdfIntegrationLUT.SampleLevel(BindlessSamplers::LinearClampEdge(), float2(NdotV, surface.roughness), 0);

	float3 specularLo = shadingResult.specular;
	specularLo = LuminanceToExposedLuminance(specularLo);
	specularLo /= max((surface.specularColor * integratedBRDF.x + integratedBRDF.y), 0.01f);

	DIDemodulatedShading result;
	result.specularHitDist = float4(specularLo, shadingResult.hitDistance);
	result.diffuse         = diffuseLo;
	result.lightDirection  = OctahedronEncodeNormal(shadingResult.lightDirection);

	return result;
}


bool CanResampleSurface(in SurfaceInfo toSurface, in float3 fromLocation, in float3 fromNormal)
{
	const Plane dstSurfacePlane = Plane::Create(toSurface.normal, toSurface.location);
	const float planeDistanceThreshold = 0.1f;

	const float distance = abs(dstSurfacePlane.Distance(fromLocation));

	if (distance > planeDistanceThreshold)
	{
		return false;
	}

	const float normalThreshold = 0.5f;
	if (dot(toSurface.normal, fromNormal) < normalThreshold)
	{
		return false;
	}

	return true;
}


bool PerformDIVisibilityTest(in SSTracerData tracer, in SceneViewData sceneView, in SurfaceInfo surf, in EmissiveSample sample, in float ssRayLength, in float jitter)
{
	const float3 toSample = sample.location - surf.location;
	const float  d = length(toSample);
	const float3 L = toSample / d;

	const SSTraceResult traceResult = TraceScreenSpaceRay<true>(tracer, sceneView, surf.uv, surf.depth, L, min(d, ssRayLength), jitter);
	if (traceResult.isHit)
	{
		return false;
	}

	if (d < ssRayLength)
	{
		 return true;
	}

	RayDesc rayDesc;
	rayDesc.TMin      = traceResult.unoccludedDist;
	rayDesc.TMax      = d - 0.02f;
	rayDesc.Origin    = surf.location;
	rayDesc.Direction = L;
	return RTScene().VisibilityTest(rayDesc);
}

#endif // STOCHASTIC_DI_HLSLI
