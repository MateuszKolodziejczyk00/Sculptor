#ifndef MATERIAL_SYSTEM_HLSLI
#define MATERIAL_SYSTEM_HLSLI

#include "Materials/MaterialInterface.hlsli"
#include "SceneRendering/GPUMaterials.hlsli"


[[shader_struct(MaterialDataHandle)]]

#ifdef SPT_MATERIAL_SHADER_PATH
#include SPT_MATERIAL_SHADER_PATH

typealias PermutationMaterial = SPT_MATERIAL_CLASS;
#else

struct NullMaterial : IMaterial
{
	typealias Data = uint;

	static CustomOpacityOutput EvaluateOpacity<TSampler : IMaterialSampler>(TSampler sampler, MaterialEvaluationParameters evalParams, Data materialData)
	{
		CustomOpacityOutput output;
		output.shouldDiscard = false;
		return output;
	}

	static MaterialEvaluationOutput Evaluate<TSampler : IMaterialSampler>(TSampler sampler, MaterialEvaluationParameters evalParams, Data materialData)
	{
		MaterialEvaluationOutput output;
		return output;
	}
};

typealias PermutationMaterial = NullMaterial;
#endif // SPT_MATERIAL_SHADER_PATH

typealias PermutationMaterialData = PermutationMaterial::Data;

#define SPT_MATERIAL_DATA_ALIGNMENT 32


[[shader_struct(MaterialUnifiedData)]]


TMaterialData LoadMaterialData<TMaterialData>(in MaterialUnifiedData materialsData, in MaterialDataHandle materialDataHandle)
{
	const uint materialDataOffset = uint(materialDataHandle.id) * SPT_MATERIAL_DATA_ALIGNMENT;
	return materialsData.materialsData.Load<TMaterialData>(materialDataOffset);
}

TMaterialFeature LoadMaterialFeature<TMaterialFeature>(in MaterialUnifiedData materialsData, in MaterialDataHandle materialDataHandle, in uint16_t featureID)
{
	const uint materialFeatureOffset = uint(materialDataHandle.id) * SPT_MATERIAL_DATA_ALIGNMENT + uint(featureID);
	return materialsData.materialsData.Load<TMaterialFeature>(materialFeatureOffset);
}

CustomOpacityOutput EvaluateCustomOpacity(MaterialEvaluationParameters evalParams, PermutationMaterialData materialData)
{
	DefaultMaterialSampler sampler = DefaultMaterialSampler::Initialize(evalParams);
	return PermutationMaterial::EvaluateOpacity(sampler, evalParams, materialData);
}

MaterialEvaluationOutput EvaluateMaterial(MaterialEvaluationParameters evalParams, PermutationMaterialData materialData)
{
	DefaultMaterialSampler sampler = DefaultMaterialSampler::Initialize(evalParams);
	return PermutationMaterial::Evaluate(sampler, evalParams, materialData);
}

float3 ComputeClearCoatTransmittance(in float3 tint, in float weight)
{
	return lerp(1.f, tint, weight);
}


#ifdef PARAM_RenderSceneConstants

TMaterialData LoadMaterialDataInternal<TMaterialData>(in MaterialDataHandle materialDataHandle)
{
	return LoadMaterialData<TMaterialData>(GPUMaterials().data, materialDataHandle);
}

PermutationMaterialData LoadMaterialData(in MaterialDataHandle materialDataHandle)
{
	return LoadMaterialDataInternal<PermutationMaterialData>(materialDataHandle);
}

TMaterialFeature LoadMaterialFeature<TMaterialFeature>(in MaterialDataHandle materialDataHandle, in uint16_t featureID)
{
	return LoadMaterialFeature<TMaterialFeature>(GPUMaterials().data, materialDataHandle, featureID);
}

#endif // PARAM_RenderSceneConstants

#endif // MATERIAL_SYSTEM_HLSLI
