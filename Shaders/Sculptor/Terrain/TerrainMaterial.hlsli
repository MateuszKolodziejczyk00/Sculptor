#ifndef TERRAIN_MATERIAL_HLSLI
#define TERRAIN_MATERIAL_HLSLI

#include "Materials/MaterialSystem.hlsli"
#include "Materials/DefaultPBR.hlsli"
#include "Terrain/TerrainTypes.hlsli"


struct TerrainMaterialEvaluationOutput
{
	MaterialEvaluationOutput material;
	float                    pomDepth;
	float                    displacement;
};


TerrainMaterialEvaluationOutput EvaluateTerrainMaterial(in MaterialUnifiedData materialsData, in MaterialEvaluationParameters evalParams, in TerrainMaterialData terrainMaterials, in TerrainMaterialsFactors materialsFactors)
{
	TerrainMaterialEvaluationOutput output = (TerrainMaterialEvaluationOutput)0.f;
	float totalWeight = 0.f;

	const float2 uv = evalParams.uv;

	for (int i = 0; i < 4; ++i)
	{
		const uint materialID = materialsFactors.materialIDs[i];
		const float weight = materialsFactors.materialWeights[i];

		if (weight > 0.f)
		{
			const TerrainMaterialEntry materialEntry = terrainMaterials.matEntries.Load(materialID);

			const DefaultPBRMaterial::Data materialData = LoadMaterialData<DefaultPBRMaterial::Data>(materialsData, materialEntry.dataHandle);

			evalParams.uv = uv * materialEntry.uvScale;

			TerrainDetilingSampler sampler = TerrainDetilingSampler::Initialize(evalParams.uv);

			const MaterialEvaluationOutput materialEvalOutput = DefaultPBRMaterial::Evaluate(sampler, evalParams, materialData);

			output.material.baseColor      += materialEvalOutput.baseColor * weight;
			output.material.roughness      += materialEvalOutput.roughness * weight;
			output.material.metallic       += materialEvalOutput.metallic * weight;
			output.material.occlusion      += materialEvalOutput.occlusion * weight;
			output.material.shadingNormal  += materialEvalOutput.shadingNormal * weight;
			output.material.geometryNormal += materialEvalOutput.geometryNormal * weight;

			MaterialDepthData materialDepthData = materialData.depthData;
			if (materialDepthData.depthTexture.IsValid())
			{
				const float depth = sampler.Sample(materialDepthData.depthTexture, BindlessSamplers::LinearRepeat(), evalParams.uv);
				output.pomDepth += depth * materialDepthData.maxDepthMeters * (100.f / POM_MAX_DEPTH_OFFSET_CM) * weight;
			}

			MaterialDisplacementData materialDisplacementData = materialData.displacementData;
			if (materialDisplacementData.displacementTexture.IsValid())
			{
				output.displacement += sampler.Sample(materialDisplacementData.displacementTexture, BindlessSamplers::LinearRepeat(), evalParams.uv) * weight;
			}

			totalWeight += weight;
		}
	}

	const float rcpTotalWeight = 1.f / totalWeight;

	if (totalWeight > 0.f)
	{
		output.material.baseColor      *= rcpTotalWeight;
		output.material.roughness      *= rcpTotalWeight;
		output.material.metallic       *= rcpTotalWeight;
		output.material.occlusion      *= rcpTotalWeight;
		output.material.shadingNormal  = normalize(output.material.shadingNormal * rcpTotalWeight);
		output.material.geometryNormal = normalize(output.material.geometryNormal * rcpTotalWeight);

		output.pomDepth *= rcpTotalWeight;
		output.displacement *= rcpTotalWeight;
	}

	return output;
}


#ifdef PARAM_RenderSceneConstants
TerrainMaterialEvaluationOutput EvaluateTerrainMaterial(in MaterialEvaluationParameters evalParams, in TerrainMaterialData terrainMaterials, in TerrainMaterialsFactors materialsFactors)
{
	return EvaluateTerrainMaterial(GPUMaterials().data, evalParams, terrainMaterials, materialsFactors);
}
#endif // PARAM_RenderSceneConstants

#endif // TERRAIN_MATERIAL_HLSLI
