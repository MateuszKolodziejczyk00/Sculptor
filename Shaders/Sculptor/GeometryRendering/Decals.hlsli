#ifndef DECALS_HLSLI
#define DECALS_HLSLI

#include "Materials/MaterialSystem.hlsli"
#include "Materials/DecalMaterial.hlsli"
#include "GeometryRendering/Decals/DecalsClusters.hlsli"


[[shader_struct(GPUDecal)]]
[[shader_struct(GPUDecalsViewData)]]


// Fades decals on surfaces nearly parallel to the projection direction, where they stretch
#define DECAL_ANGLE_FADE_BEGIN 0.1f
#define DECAL_ANGLE_FADE_END   0.4f

// Fades decals near the front and back faces of the decal box
#define DECAL_DEPTH_FADE_RANGE 0.25f

// Disabled: per-pixel iteration was ~16% faster in DecalsStressTest Materials Pass
#define DECALS_SCALARIZATION 0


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

	const MaterialDecalData decalData = LoadMaterialDataInternal<MaterialDecalData>(decal.materialDataHandle);

	float fade = decal.opacity * angleFade * saturate((1.f - abs(locationDS.x)) / DECAL_DEPTH_FADE_RANGE);
	if (decalData.blendMode == DECAL_BLEND_MODE_DETAIL)
	{
		fade *= ComputeDetailFade(decalUV.duv_dx, decalUV.duv_dy, decalData.texelsPerUV);
	}

	if (fade <= 0.f)
	{
		return;
	}

	// Decal normal map perturbs current shading normal
	const float3 decalTangent = -normalize(decal.worldToDecal[1].xyz);

	MaterialEvaluationParameters decalEvalParams;
	decalEvalParams.normal        = material.shadingNormal;
	decalEvalParams.tangent       = normalize(decalTangent - material.shadingNormal * dot(decalTangent, material.shadingNormal));
	decalEvalParams.bitangent     = cross(material.shadingNormal, decalEvalParams.tangent);
	decalEvalParams.hasTangent    = true;
	decalEvalParams.uv            = decalUV;
	decalEvalParams.worldLocation = params.worldLocation;

	DefaultMaterialSampler sampler = DefaultMaterialSampler::Initialize(decalEvalParams);

	const DecalMaterialOutput decalMaterial = EvaluateDecalMaterial(sampler, decalEvalParams, decalData);

	BlendDecalMaterial(decalData.blendMode, decalMaterial, fade, INOUT material);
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
