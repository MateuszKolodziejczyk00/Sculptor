#ifndef DEFAULT_PBR_HLSLI
#define DEFAULT_PBR_HLSLI

#include "SceneRendering/GPUScene.hlsli"
#include "Utils/Packing.hlsli"
#include "Materials/MaterialInterface.hlsli"
#include "Materials/DecalMaterial.hlsli"


[[shader_struct(MaterialPBRData)]]


struct DefaultPBRMaterial : IMaterial
{
	typealias Data = MaterialPBRData;

	static CustomOpacityOutput EvaluateOpacity<TSampler : IMaterialSampler>(TSampler sampler, MaterialEvaluationParameters evalParams, Data materialData)
	{
		CustomOpacityOutput output;

		if(materialData.alphaTexture.IsValid())
		{
			float opacity = 1.f;
			opacity = sampler.SPT_MATERIAL_SAMPLE(materialData.alphaTexture, BindlessSamplers::MaterialLinear(), evalParams.uv);
			output.shouldDiscard = opacity < 0.8f;
		}
		else
		{
			output.shouldDiscard = false;
		}

		return output;
	}

	static MaterialEvaluationOutput Evaluate<TSampler : IMaterialSampler>(TSampler sampler, MaterialEvaluationParameters evalParams, Data materialData)
	{
		float3 baseColor = 1.f;

		if (materialData.baseColorTexture.IsValid())
		{
			baseColor = sampler.SPT_MATERIAL_SAMPLE(materialData.baseColorTexture, SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL, evalParams.uv).rgb;
		}

		baseColor *= materialData.baseColorFactor;

		float metallic = materialData.metallicFactor;
		float roughness = materialData.roughnessFactor;

		if(materialData.metallicRoughnessTexture.IsValid())
		{
			const float2 metallicRoughness = sampler.SPT_MATERIAL_SAMPLE(materialData.metallicRoughnessTexture, SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL, evalParams.uv);
			metallic *= metallicRoughness.x;
			roughness *= metallicRoughness.y;
		}

		float3 shadingNormal;
		const float3 geometryNormal = normalize(evalParams.normal);
		if(evalParams.hasTangent && materialData.normalsTexture.IsValid())
		{
			const float2 textureNormal = sampler.SPT_MATERIAL_SAMPLE_NORMAL(materialData.normalsTexture, SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL, evalParams.uv);

			const float3 tangentNormal = UnpackTangentNormalFromXY(textureNormal);
			const float3x3 TBN = transpose(float3x3(normalize(evalParams.tangent), normalize(evalParams.bitangent), geometryNormal));
			shadingNormal = normalize(mul(TBN, tangentNormal));
		}
		else
		{
			shadingNormal = geometryNormal;
		}

		float3 emissiveColor = materialData.emissiveData.emissiveFactor;
		if (materialData.emissiveData.emissiveTexture.IsValid())
		{
			emissiveColor *= sampler.SPT_MATERIAL_SAMPLE(materialData.emissiveData.emissiveTexture, SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL, evalParams.uv);
		}

		float occlusion = 1.f;
		if (materialData.occlusionTexture.IsValid())
		{
			occlusion = sampler.SPT_MATERIAL_SAMPLE(materialData.occlusionTexture, SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL, evalParams.uv);
		}

		MaterialEvaluationOutput output;

		output.shadingNormal      = shadingNormal;
		output.geometryNormal     = geometryNormal;
		output.roughness          = roughness;
		output.clearCoatWeight    = materialData.clearCoatWeight;
		output.clearCoatRoughness = materialData.clearCoatRoughness;
		output.clearCoatTint      = materialData.clearCoatTint;
		output.baseColor          = baseColor;
		output.metallic           = metallic;
		output.emissiveColor      = emissiveColor;
		output.occlusion          = occlusion;

#if SPT_MATERIAL_ENABLE_DETAIL
		if (materialData.detailMaterial.id != SPT_INVALID_MATERIAL_DATA_ID && evalParams.hasTangent)
		{
			const MaterialDecalData detailData = LoadMaterialDataInternal<MaterialDecalData>(materialData.detailMaterial);

			const float2 detailDUVdx = evalParams.uv.duv_dx * materialData.detailUVScale;
			const float2 detailDUVdy = evalParams.uv.duv_dy * materialData.detailUVScale;

			const float fade = ComputeDetailFade(detailDUVdx, detailDUVdy, detailData.texelsPerUV);

			if (fade > 0.f)
			{
				const float3 detailTangent = normalize(evalParams.tangent - shadingNormal * dot(evalParams.tangent, shadingNormal));
				// Mesh bitangent carries tangent handedness and back-face flip, which cross(N, T) alone would lose on mirrored UVs
				const float handedness = sign(dot(cross(evalParams.normal, evalParams.tangent), evalParams.bitangent));

				MaterialEvaluationParameters detailEvalParams = evalParams;
				detailEvalParams.normal    = shadingNormal;
				detailEvalParams.tangent   = detailTangent;
				detailEvalParams.bitangent = cross(shadingNormal, detailTangent) * handedness;
				detailEvalParams.uv.uv     = evalParams.uv.uv * materialData.detailUVScale + materialData.detailUVOffset;
				detailEvalParams.uv.duv_dx = detailDUVdx;
				detailEvalParams.uv.duv_dy = detailDUVdy;

				const DecalMaterialOutput detail = EvaluateDecalMaterial(sampler, detailEvalParams, detailData);

				BlendDecalMaterial(DECAL_BLEND_MODE_DETAIL, detail, fade, INOUT output);
			}
		}
#endif // SPT_MATERIAL_ENABLE_DETAIL

		return output;
	}

	override static bool TryGetDepthData(Data materialData, out MaterialDepthData depthData)
	{
		depthData = materialData.depthData;
		return true;
	}

	override static bool TryGetDisplacementData(Data materialData, out MaterialDisplacementData displacementData)
	{
		displacementData = materialData.displacementData;
		return true;
	}
};


#endif // DEFAULT_PBR_HLSLI
