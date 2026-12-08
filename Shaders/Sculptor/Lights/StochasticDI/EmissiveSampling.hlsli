#ifndef EMISSIVE_SAMPLING_HLSLI
#define EMISSIVE_SAMPLING_HLSLI

[[shader_struct(EmissiveMaterialData)]]
[[shader_struct(PackedEmissiveSample)]]

#include "SceneRendering/GPUScene.hlsli"
#include "SceneRendering/UGB.hlsli"
#include "Materials/MaterialSystem.hlsli"
#include "Utils/Random.hlsli"
#include "Utils/Packing.hlsli"
#include "Lights/StochasticDI/EmissiveSample.hlsli"


EmissiveSample GenerateEmissiveSampleOnTriangle(inout RngState rngState, in EmissivesSampler sampler, in uint elementIdx, in uint triangleIdx)
{
	const EmissiveElement emissiveElem = sampler.emissives.Load(elementIdx);
	const SubmeshGPUData submeshData = emissiveElem.submeshPtr.Load();
	const float4x4 transform = emissiveElem.entityPtr.Load().transform;

	const uint index0 = UGB().LoadVertexIndex(submeshData.indicesOffset, triangleIdx * 3u + 0u);
	const uint index1 = UGB().LoadVertexIndex(submeshData.indicesOffset, triangleIdx * 3u + 1u);
	const uint index2 = UGB().LoadVertexIndex(submeshData.indicesOffset, triangleIdx * 3u + 2u);

	const float3 v0 = mul(transform, float4(UGB().LoadLocation(submeshData.locationsOffset, index0), 1.f)).xyz;
	const float3 v1 = mul(transform, float4(UGB().LoadLocation(submeshData.locationsOffset, index1), 1.f)).xyz;
	const float3 v2 = mul(transform, float4(UGB().LoadLocation(submeshData.locationsOffset, index2), 1.f)).xyz;

	const float2 barycentricCoords = float2(rngState.Next(), rngState.Next());

	const float u = 1.f - sqrt(barycentricCoords.x);
	const float v = barycentricCoords.y * sqrt(barycentricCoords.x);
	const float w = 1.f - u - v;

	const float3 localNormal = u * UGB().LoadNormal(submeshData.normalsOffset, index0)
	                         + v * UGB().LoadNormal(submeshData.normalsOffset, index1)
	                         + w * UGB().LoadNormal(submeshData.normalsOffset, index2);

	const EmissiveMaterialData materialData = LoadMaterialFeature<EmissiveMaterialData>(emissiveElem.materialDataHandle, emissiveElem.emissiveMatFeatureID);

	float3 luminance = materialData.emissiveFactor;
	if (materialData.emissiveTexture.IsValid())
	{
		const float2 uv = submeshData.uvsMin + (u * UGB().LoadNormalizedUV(submeshData.uvsOffset, index0)
		                                     + v * UGB().LoadNormalizedUV(submeshData.uvsOffset, index1)
		                                     + w * UGB().LoadNormalizedUV(submeshData.uvsOffset, index2)) * submeshData.uvsRange;
		luminance *= materialData.emissiveTexture.SampleLevel(BindlessSamplers::LinearRepeat(), uv, 0.f).rgb;
	}

	EmissiveSample sample;
	sample.location  = u * v0 + v * v1 + w * v2;
	sample.normal    = normalize(mul((float3x3)transform, localNormal));
	sample.luminance = luminance;
	sample.pdf_A     = 2.f / length(cross(v1 - v0, v2 - v0));

	return sample;
}


#endif // EMISSIVE_SAMPLING_HLSLI
