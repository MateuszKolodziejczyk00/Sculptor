#ifndef DECALS_HLSLI
#define DECALS_HLSLI

#include "Materials/DefaultPBR.hlsli"
#include "GeometryRendering/Decals/DecalsClusters.hlsli"


[[shader_struct(GPUDecal)]]
[[shader_struct(GPUDecalsViewData)]]


typealias DecalMaterial     = DefaultPBRMaterial;
typealias DecalMaterialData = DecalMaterial::Data;


// Fades decals on surfaces nearly parallel to the projection direction, where they stretch
#define DECAL_ANGLE_FADE_BEGIN 0.1f
#define DECAL_ANGLE_FADE_END   0.4f

// Fades decals near the front and back faces of the decal box
#define DECAL_DEPTH_FADE_RANGE 0.25f

// Disabled: per-pixel iteration was ~16% faster in DecalsStressTest Materials Pass
#define DECALS_SCALARIZATION 0


void ApplyDecal(in GPUDecal decal, in MaterialEvaluationParameters evalParams, in float3 dPdx, in float3 dPdy, inout MaterialEvaluationOutput material)
{
	const float3 locationDS = mul(decal.worldToDecal, float4(evalParams.worldLocation, 1.f)).xyz;

	const float3 decalForward = normalize(decal.worldToDecal[0].xyz);
	const float angleFade = smoothstep(DECAL_ANGLE_FADE_BEGIN, DECAL_ANGLE_FADE_END, dot(material.geometryNormal, decalForward));

	if (any(abs(locationDS) > 1.f) || angleFade <= 0.f)
	{
		return;
	}

	const float3 dLocationDS_dx = mul((float3x3)decal.worldToDecal, dPdx);
	const float3 dLocationDS_dy = mul((float3x3)decal.worldToDecal, dPdy);

	TextureCoord decalUV;
	// +X is the surface normal, so viewer looks along -X and sees -Y as right. Texture V grows downward, so it goes along -Z
	decalUV.uv     = 0.5f - 0.5f * locationDS.yz;
	decalUV.duv_dx = -0.5f * dLocationDS_dx.yz;
	decalUV.duv_dy = -0.5f * dLocationDS_dy.yz;

	// Decal normal map perturbs current shading normal
	const float3 decalTangent = -normalize(decal.worldToDecal[1].xyz);

	MaterialEvaluationParameters decalEvalParams = evalParams;
	decalEvalParams.normal     = material.shadingNormal;
	decalEvalParams.tangent    = normalize(decalTangent - material.shadingNormal * dot(decalTangent, material.shadingNormal));
	decalEvalParams.bitangent  = cross(decalEvalParams.tangent, material.shadingNormal);
	decalEvalParams.hasTangent = true;
	decalEvalParams.uv         = decalUV;

	const DecalMaterialData decalData = LoadMaterialDataInternal<DecalMaterialData>(decal.materialDataHandle);

	DefaultMaterialSampler sampler = DefaultMaterialSampler::Initialize(decalEvalParams);

	float alpha = decal.opacity * angleFade * saturate((1.f - abs(locationDS.x)) / DECAL_DEPTH_FADE_RANGE);
	if (decalData.alphaTexture.IsValid())
	{
		alpha *= sampler.SPT_MATERIAL_SAMPLE(decalData.alphaTexture, BindlessSamplers::MaterialLinear(), decalUV);
	}

	const MaterialEvaluationOutput decalMaterial = DecalMaterial::Evaluate(sampler, decalEvalParams, decalData);

	material.baseColor          = lerp(material.baseColor, decalMaterial.baseColor, alpha);
	material.metallic           = lerp(material.metallic, decalMaterial.metallic, alpha);
	material.roughness          = lerp(material.roughness, decalMaterial.roughness, alpha);
	material.clearCoatWeight    = lerp(material.clearCoatWeight, decalMaterial.clearCoatWeight, alpha);
	material.clearCoatRoughness = lerp(material.clearCoatRoughness, decalMaterial.clearCoatRoughness, alpha);
	material.shadingNormal      = normalize(lerp(material.shadingNormal, decalMaterial.shadingNormal, alpha));
	material.emissiveColor      = lerp(material.emissiveColor, decalMaterial.emissiveColor, alpha);
	// Decals can only darken occlusion
	material.occlusion         *= lerp(1.f, decalMaterial.occlusion, alpha);
}


void ApplyClusterDecals(in GPUDecalsViewData decalsData, in uint clusterIdx, in uint fineClusterIdx, in MaterialEvaluationParameters evalParams, in float3 dPdx, in float3 dPdy, inout MaterialEvaluationOutput material)
{
	const uint decalsNum     = decalsData.clustersDecalsNum.Load(clusterIdx);
	const uint clusterOffset = clusterIdx * MAX_DECALS_PER_CLUSTER;
	const uint masksOffset   = fineClusterIdx * DECAL_FINE_CLUSTER_MASK_WORDS_NUM;

	for (uint wordIdx = 0u; wordIdx * 32u < decalsNum; ++wordIdx)
	{
		uint mask = decalsData.fineClustersMasks.Load(masksOffset + wordIdx);
#if DECALS_SCALARIZATION
		// Union of masks of fine clusters of the wave keeps iteration uniform
		mask = WaveActiveBitOr(mask);
#endif // DECALS_SCALARIZATION

		while (mask != 0u)
		{
			const uint bitIdx = firstbitlow(mask);
			mask &= mask - 1u;

			const uint decalIdx = decalsData.clustersDecals.Load(clusterOffset + wordIdx * 32u + bitIdx);
			ApplyDecal(decalsData.decals.Load(decalIdx), evalParams, dPdx, dPdy, INOUT material);
		}
	}
}


// Applies decals of pixel's cluster in priority order
void ApplyDecals(in GPUDecalsViewData decalsData, in uint2 pixelCoord, in float linearDepth, in MaterialEvaluationParameters evalParams, in float3 dPdx, in float3 dPdy, inout MaterialEvaluationOutput material)
{
	if (linearDepth >= decalsData.maxDistance)
	{
		return;
	}

	const uint2 tile           = pixelCoord / DECAL_CLUSTERS_TILE_SIZE;
	const uint2 fineTile       = pixelCoord / DECAL_CLUSTERS_FINE_TILE_SIZE;
	const uint  sliceIdx       = GetDecalClusterSliceIdx(linearDepth, decalsData.clusterSlicesNum, decalsData.maxDistance);
	const uint  clusterIdx     = GetDecalClusterIdx(tile, sliceIdx, decalsData.clustersTilesNum);
	const uint  fineClusterIdx = GetDecalClusterIdx(fineTile, sliceIdx, decalsData.fineClustersTilesNum);

#if DECALS_SCALARIZATION
	while (true)
	{
		const uint waveClusterIdx = WaveReadLaneFirst(clusterIdx);
		if (waveClusterIdx == clusterIdx)
		{
			ApplyClusterDecals(decalsData, waveClusterIdx, fineClusterIdx, evalParams, dPdx, dPdy, INOUT material);
			break;
		}
	}
#else
	ApplyClusterDecals(decalsData, clusterIdx, fineClusterIdx, evalParams, dPdx, dPdy, INOUT material);
#endif // DECALS_SCALARIZATION
}

#endif // DECALS_HLSLI
