#ifndef DEFAULT_PBR_HLSLI
#define DEFAULT_PBR_HLSLI

#include "SceneRendering/GPUScene.hlsli"
#include "Utils/Packing.hlsli"
#include "Materials/MaterialInterface.hlsli"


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
			const float2 textureNormal = sampler.SPT_MATERIAL_SAMPLE(materialData.normalsTexture, SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL, evalParams.uv);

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
