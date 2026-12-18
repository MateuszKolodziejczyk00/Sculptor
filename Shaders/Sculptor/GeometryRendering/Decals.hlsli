#ifndef DECALS_HLSLI
#define DECALS_HLSLI

#include "Materials/MaterialSystem.hlsli"
#include "Utils/Packing.hlsli"
#include "GeometryRendering/Decals/DecalsClusters.hlsli"


[[shader_struct(GPUDecal)]]
[[shader_struct(GPUDecalsViewData)]]
[[shader_struct(MaterialDecalData)]]


// Fades decals on surfaces nearly parallel to the projection direction, where they stretch
#define DECAL_ANGLE_FADE_BEGIN 0.1f
#define DECAL_ANGLE_FADE_END   0.4f

// Fades decals near the front and back faces of the decal box
#define DECAL_DEPTH_FADE_RANGE 0.25f

// Disabled: per-pixel iteration was ~16% faster in DecalsStressTest Materials Pass
#define DECALS_SCALARIZATION 0


struct DecalMaterialOutput
{
	float3 baseColor;
	float  metallic;
	float3 emissive;
	float  colorAlpha;

	float3 shadingNormal;
	float  occlusion;
	float  normalsAlpha;

	float  roughness;
	float  roughnessAlpha;

	float  clearCoatWeight;
	float  clearCoatRoughness;
	float3 clearCoatTint;
	float  clearCoatAlpha;
};


DecalMaterialOutput EvaluateDecalMaterial(in DefaultMaterialSampler sampler, in MaterialEvaluationParameters evalParams, in MaterialDecalData data)
{
	float2 normalsColorAlpha = float2(data.normalsAlphaFactor, data.colorAlphaFactor);
	if (data.normalsColorAlphaTexture.IsValid() && any(normalsColorAlpha > 0.f))
	{
		normalsColorAlpha *= sampler.SPT_MATERIAL_SAMPLE(data.normalsColorAlphaTexture, BindlessSamplers::MaterialLinear(), evalParams.uv);
	}

	float2 roughnessClearCoatAlpha = float2(data.roughnessAlphaFactor, data.clearCoatAlphaFactor);
	if (data.roughnessClearCoatAlphaTexture.IsValid() && any(roughnessClearCoatAlpha > 0.f))
	{
		roughnessClearCoatAlpha *= sampler.SPT_MATERIAL_SAMPLE(data.roughnessClearCoatAlphaTexture, BindlessSamplers::MaterialLinear(), evalParams.uv);
	}

	DecalMaterialOutput output;
	output.baseColor          = data.baseColorFactor;
	output.metallic           = data.metallicFactor;
	output.emissive           = data.emissiveFactor;
	output.colorAlpha         = normalsColorAlpha.y;
	output.shadingNormal      = evalParams.normal;
	output.occlusion          = 1.f;
	output.normalsAlpha       = normalsColorAlpha.x;
	output.roughness          = data.roughnessFactor;
	output.roughnessAlpha     = roughnessClearCoatAlpha.x;
	output.clearCoatWeight    = data.clearCoatWeight;
	output.clearCoatRoughness = data.clearCoatRoughness;
	output.clearCoatTint      = data.clearCoatTint;
	output.clearCoatAlpha     = roughnessClearCoatAlpha.y;

	if (output.colorAlpha > 0.f)
	{
		if (data.baseColorTexture.IsValid())
		{
			output.baseColor *= sampler.SPT_MATERIAL_SAMPLE(data.baseColorTexture, SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL, evalParams.uv);
		}

		if (data.emissiveTexture.IsValid())
		{
			output.emissive *= sampler.SPT_MATERIAL_SAMPLE(data.emissiveTexture, SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL, evalParams.uv);
		}
	}

	// Metallic goes with color alpha, so one fetch serves both groups
	if ((output.colorAlpha > 0.f || output.roughnessAlpha > 0.f) && data.metallicRoughnessTexture.IsValid())
	{
		const float2 metallicRoughness = sampler.SPT_MATERIAL_SAMPLE(data.metallicRoughnessTexture, SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL, evalParams.uv);
		output.metallic  *= metallicRoughness.x;
		output.roughness *= metallicRoughness.y;
	}

	if (output.normalsAlpha > 0.f)
	{
		if (data.normalsTexture.IsValid())
		{
			const float2 textureNormal = sampler.SPT_MATERIAL_SAMPLE(data.normalsTexture, SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL, evalParams.uv);

			const float3 tangentNormal = UnpackTangentNormalFromXY(textureNormal);
			const float3x3 TBN = transpose(float3x3(evalParams.tangent, evalParams.bitangent, evalParams.normal));
			output.shadingNormal = normalize(mul(TBN, tangentNormal));
		}

		if (data.occlusionTexture.IsValid())
		{
			output.occlusion = sampler.SPT_MATERIAL_SAMPLE(data.occlusionTexture, SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL, evalParams.uv);
		}
	}

	return output;
}


struct DecalEvaluationParams
{
	float3 worldLocation;
	float3 dPdx;
	float3 dPdy;
	uint2  pixelCoord;
	float  linearDepth;
};


struct DecalCluster
{
	uint idx;
	uint fineIdx;
};


void ApplyDecal(in GPUDecal decal, in DecalEvaluationParams params, inout MaterialEvaluationOutput material)
{
	const float3 locationDS = mul(decal.worldToDecal, float4(params.worldLocation, 1.f)).xyz;

	const float3 decalForward = normalize(decal.worldToDecal[0].xyz);
	const float angleFade = smoothstep(DECAL_ANGLE_FADE_BEGIN, DECAL_ANGLE_FADE_END, dot(material.geometryNormal, decalForward));

	if (any(abs(locationDS) > 1.f) || angleFade <= 0.f)
	{
		return;
	}

	const float3 dLocationDS_dx = mul((float3x3)decal.worldToDecal, params.dPdx);
	const float3 dLocationDS_dy = mul((float3x3)decal.worldToDecal, params.dPdy);

	TextureCoord decalUV;
	// +X is the surface normal, so viewer looks along -X and sees -Y as right. Texture V grows downward, so it goes along -Z
	decalUV.uv     = 0.5f - 0.5f * locationDS.yz;
	decalUV.duv_dx = -0.5f * dLocationDS_dx.yz;
	decalUV.duv_dy = -0.5f * dLocationDS_dy.yz;

	// Decal normal map perturbs current shading normal
	const float3 decalTangent = -normalize(decal.worldToDecal[1].xyz);

	MaterialEvaluationParameters decalEvalParams;
	decalEvalParams.normal        = material.shadingNormal;
	decalEvalParams.tangent       = normalize(decalTangent - material.shadingNormal * dot(decalTangent, material.shadingNormal));
	decalEvalParams.bitangent     = cross(material.shadingNormal, decalEvalParams.tangent);
	decalEvalParams.hasTangent    = true;
	decalEvalParams.uv            = decalUV;
	decalEvalParams.worldLocation = params.worldLocation;

	const MaterialDecalData decalData = LoadMaterialDataInternal<MaterialDecalData>(decal.materialDataHandle);

	DefaultMaterialSampler sampler = DefaultMaterialSampler::Initialize(decalEvalParams);

	const DecalMaterialOutput decalMaterial = EvaluateDecalMaterial(sampler, decalEvalParams, decalData);

	const float commonFade     = decal.opacity * angleFade * saturate((1.f - abs(locationDS.x)) / DECAL_DEPTH_FADE_RANGE);
	const float colorAlpha     = commonFade * decalMaterial.colorAlpha;
	const float normalsAlpha   = commonFade * decalMaterial.normalsAlpha;
	const float roughnessAlpha = commonFade * decalMaterial.roughnessAlpha;
	const float clearCoatAlpha = commonFade * decalMaterial.clearCoatAlpha;

	material.baseColor          = lerp(material.baseColor, decalMaterial.baseColor, colorAlpha);
	material.metallic           = lerp(material.metallic, decalMaterial.metallic, colorAlpha);
	material.emissiveColor      = lerp(material.emissiveColor, decalMaterial.emissive, colorAlpha);
	material.shadingNormal      = normalize(lerp(material.shadingNormal, decalMaterial.shadingNormal, normalsAlpha));
	material.roughness          = lerp(material.roughness, decalMaterial.roughness, roughnessAlpha);
	material.clearCoatWeight    = lerp(material.clearCoatWeight, decalMaterial.clearCoatWeight, clearCoatAlpha);
	material.clearCoatRoughness = lerp(material.clearCoatRoughness, decalMaterial.clearCoatRoughness, clearCoatAlpha);
	// Decals can only darken occlusion
	material.occlusion         *= lerp(1.f, decalMaterial.occlusion, normalsAlpha);

	// Decal coat lies on top of the surface, whose own coat absorption is already in the base color
	material.baseColor         *= ComputeClearCoatTransmittance(decalMaterial.clearCoatTint, clearCoatAlpha * decalMaterial.clearCoatWeight);
}


void ApplyClusterDecals(in GPUDecalsViewData decalsData, in DecalCluster cluster, in DecalEvaluationParams params, inout MaterialEvaluationOutput material)
{
	const uint decalsNum     = decalsData.clustersDecalsNum.Load(cluster.idx);
	const uint clusterOffset = cluster.idx * MAX_DECALS_PER_CLUSTER;
	const uint masksOffset   = cluster.fineIdx * DECAL_FINE_CLUSTER_MASK_WORDS_NUM;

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
			ApplyDecal(decalsData.decals.Load(decalIdx), params, INOUT material);
		}
	}
}


// Applies decals of pixel's cluster in priority order
void ApplyDecals(in GPUDecalsViewData decalsData, in DecalEvaluationParams params, inout MaterialEvaluationOutput material)
{
	if (params.linearDepth >= decalsData.maxDistance)
	{
		return;
	}

	const uint2 tile     = params.pixelCoord / DECAL_CLUSTERS_TILE_SIZE;
	const uint2 fineTile = params.pixelCoord / DECAL_CLUSTERS_FINE_TILE_SIZE;
	const uint  sliceIdx = GetDecalClusterSliceIdx(params.linearDepth, decalsData.clusterSlicesNum, decalsData.maxDistance);

	DecalCluster cluster;
	cluster.idx     = GetDecalClusterIdx(tile, sliceIdx, decalsData.clustersTilesNum);
	cluster.fineIdx = GetDecalClusterIdx(fineTile, sliceIdx, decalsData.fineClustersTilesNum);

#if DECALS_SCALARIZATION
	while (true)
	{
		const uint waveClusterIdx = WaveReadLaneFirst(cluster.idx);
		if (waveClusterIdx == cluster.idx)
		{
			// Wave-uniform value lets the compiler scalarize cluster loads
			cluster.idx = waveClusterIdx;
			ApplyClusterDecals(decalsData, cluster, params, INOUT material);
			break;
		}
	}
#else
	ApplyClusterDecals(decalsData, cluster, params, INOUT material);
#endif // DECALS_SCALARIZATION
}

#endif // DECALS_HLSLI
