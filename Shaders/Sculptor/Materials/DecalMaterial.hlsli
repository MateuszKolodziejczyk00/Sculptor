#ifndef DECAL_MATERIAL_HLSLI
#define DECAL_MATERIAL_HLSLI

#include "Utils/Packing.hlsli"
#include "Materials/MaterialInterface.hlsli"


[[shader_struct(MaterialDecalData)]]


// Must match EDecalBlendMode
#define DECAL_BLEND_MODE_REPLACE 0
#define DECAL_BLEND_MODE_DETAIL  1

#define DETAIL_FADE_BEGIN_MIP 2.f
#define DETAIL_FADE_END_MIP   4.f


float ComputeDetailFade(in float2 duv_dx, in float2 duv_dy, in float texelsPerUV)
{
	const float footprintTexels = max(length(duv_dx), length(duv_dy)) * texelsPerUV;
	return saturate((DETAIL_FADE_END_MIP - log2(footprintTexels)) / (DETAIL_FADE_END_MIP - DETAIL_FADE_BEGIN_MIP));
}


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


DecalMaterialOutput EvaluateDecalMaterial<TSampler : IMaterialSampler>(in TSampler sampler, in MaterialEvaluationParameters evalParams, in MaterialDecalData data)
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


void BlendDecalMaterial(in uint blendMode, in DecalMaterialOutput decal, in float fade, inout MaterialEvaluationOutput material)
{
	const float colorAlpha     = fade * decal.colorAlpha;
	const float normalsAlpha   = fade * decal.normalsAlpha;
	const float roughnessAlpha = fade * decal.roughnessAlpha;

	material.shadingNormal = normalize(lerp(material.shadingNormal, decal.shadingNormal, normalsAlpha));
	// Decals can only darken occlusion
	material.occlusion    *= lerp(1.f, decal.occlusion, normalsAlpha);

	if (blendMode == DECAL_BLEND_MODE_DETAIL)
	{
		material.baseColor = saturate(material.baseColor * lerp(1.f, 2.f * decal.baseColor, colorAlpha));
		material.roughness = saturate(material.roughness + (decal.roughness - 0.5f) * roughnessAlpha);
		return;
	}

	const float clearCoatAlpha = fade * decal.clearCoatAlpha;

	material.baseColor          = lerp(material.baseColor, decal.baseColor, colorAlpha);
	material.metallic           = lerp(material.metallic, decal.metallic, colorAlpha);
	material.emissiveColor      = lerp(material.emissiveColor, decal.emissive, colorAlpha);
	material.roughness          = lerp(material.roughness, decal.roughness, roughnessAlpha);
	material.clearCoatWeight    = lerp(material.clearCoatWeight, decal.clearCoatWeight, clearCoatAlpha);
	material.clearCoatRoughness = lerp(material.clearCoatRoughness, decal.clearCoatRoughness, clearCoatAlpha);

	// Decal coat lies on top of the surface, whose own coat absorption is already in the base color
	material.baseColor         *= ComputeClearCoatTransmittance(decal.clearCoatTint, clearCoatAlpha * decal.clearCoatWeight);
}

#endif // DECAL_MATERIAL_HLSLI
