#include "DecalMaterialInstance.h"
#include "MaterialAsset.h"
#include "MaterialInstance/DecalMaterialCompiler.h"
#include "MaterialInstance/CompiledMaterial.h"
#include "MaterialsSubsystem.h"
#include "RendererUtils.h"


namespace spt::as
{

//////////////////////////////////////////////////////////////////////////////////////////////////
// DecalMaterialInitializer ======================================================================

void DecalMaterialInitializer::InitializeNewAsset(AssetInstance& asset)
{
	asset.GetBlackboard().Create<DecalMaterialDefinition>(m_definition);

	MaterialTypeInfo materialTypeInfo;
	materialTypeInfo.materialType = lib::TypeInfo<DecalMaterialInstance>();
	asset.GetBlackboard().Create<MaterialTypeInfo>(std::move(materialTypeInfo));
}

//////////////////////////////////////////////////////////////////////////////////////////////////
// DecalMaterialInstance =========================================================================

lib::DynamicArray<Byte> DecalMaterialInstance::Compile(const AssetInstance& asset)
{
	SPT_PROFILER_FUNCTION();

	return material_compiler::CompileDecalMaterial(asset, asset.GetBlackboard().Get<DecalMaterialDefinition>());
}

void DecalMaterialInstance::Load(const AssetInstance& asset, lib::MTHandle<DDCLoadedBin> loadedBlob)
{
	SPT_PROFILER_FUNCTION();

	const DecalMaterialDataHeader& materialDataHeader = reinterpret_cast<const DecalMaterialDataHeader&>(*loadedBlob->bin.data());

	m_materialData = {};
	m_materialData.baseColorFactor                = materialDataHeader.baseColorFactor;
	m_materialData.baseColorTexture               = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "BaseColor"), materialDataHeader.baseColorTexture, loadedBlob);
	m_materialData.emissiveFactor                 = materialDataHeader.emissionFactor;
	m_materialData.emissiveTexture                = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "Emissive"), materialDataHeader.emissiveTexture, loadedBlob);
	m_materialData.metallicFactor                 = materialDataHeader.metallicFactor;
	m_materialData.roughnessFactor                = materialDataHeader.roughnessFactor;
	m_materialData.metallicRoughnessTexture       = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "MetallicRoughness"), materialDataHeader.metallicRoughnessTexture, loadedBlob);
	m_materialData.normalsTexture                 = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "Normals"), materialDataHeader.normalsTexture, loadedBlob);
	m_materialData.occlusionTexture               = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "Occlusion"), materialDataHeader.occlusionTexture, loadedBlob);
	m_materialData.normalsColorAlphaTexture       = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "NormalsColorAlpha"), materialDataHeader.normalsColorAlphaTexture, loadedBlob);
	m_materialData.roughnessClearCoatAlphaTexture = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "RoughnessClearCoatAlpha"), materialDataHeader.roughnessClearCoatAlphaTexture, loadedBlob);
	m_materialData.colorAlphaFactor               = materialDataHeader.colorAlphaFactor;
	m_materialData.normalsAlphaFactor             = materialDataHeader.normalsAlphaFactor;
	m_materialData.roughnessAlphaFactor           = materialDataHeader.roughnessAlphaFactor;
	m_materialData.clearCoatAlphaFactor           = materialDataHeader.clearCoatAlphaFactor;
	m_materialData.clearCoatWeight                = materialDataHeader.clearCoatWeight;
	m_materialData.clearCoatRoughness             = materialDataHeader.clearCoatRoughness;
	m_materialData.clearCoatTint                  = materialDataHeader.clearCoatTint;
	m_materialData.blendMode                      = materialDataHeader.blendMode;

	math::Vector2u maxResolution = math::Vector2u::Zero();
	for (const MaterialTextureDefinition* textureDef : { &materialDataHeader.baseColorTexture, &materialDataHeader.emissiveTexture, &materialDataHeader.metallicRoughnessTexture, &materialDataHeader.normalsTexture, &materialDataHeader.occlusionTexture })
	{
		maxResolution = maxResolution.cwiseMax(textureDef->resolution);
	}
	m_materialData.texelsPerUV = static_cast<Real32>(maxResolution.maxCoeff());

	mat::MaterialDefinition materialDefinition;
	materialDefinition.name = asset.GetName();

	if (!m_materialEntity.valid())
	{
		m_materialEntity = mat::MaterialsSubsystem::Get().CreateMaterial(materialDefinition, m_materialData, ecs::EntityHandle{});
	}
	else
	{
		mat::MaterialsSubsystem::Get().UpdateMaterialDefinition(m_materialEntity, materialDefinition);
		mat::MaterialsSubsystem::Get().UpdateMaterialData(m_materialEntity, m_materialData);
	}

	SPT_CHECK(m_materialEntity.get<const mat::MaterialProxyComponent>().params.IsDataOnly());
}

} // spt::as
