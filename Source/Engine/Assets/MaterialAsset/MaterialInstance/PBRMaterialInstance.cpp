#include "PBRMaterialInstance.h"
#include "Assertions/Assertions.h"
#include "MaterialAsset.h"
#include "AssetsSystem.h"
#include "MaterialInstance/PBRMaterialCompiler.h"
#include "MaterialInstance/CompiledMaterial.h"
#include "MaterialsSubsystem.h"
#include "Materials/MaterialsRenderingCommon.h"
#include "RHICore/RHITextureTypes.h"
#include "RendererUtils.h"


namespace spt::as
{

//////////////////////////////////////////////////////////////////////////////////////////////////
// PBRMaterialInitializer ========================================================================

void PBRMaterialInitializer::InitializeNewAsset(AssetInstance& asset)
{
	asset.GetBlackboard().Create<PBRMaterialDefinition>(m_definition);

	MaterialTypeInfo materialTypeInfo;
	materialTypeInfo.materialType = lib::TypeInfo<PBRMaterialInstance>();
	asset.GetBlackboard().Create<MaterialTypeInfo>(std::move(materialTypeInfo));
}

//////////////////////////////////////////////////////////////////////////////////////////////////
// PBRGLTFMaterialInitializer ========================================================================

void PBRGLTFMaterialInitializer::InitializeNewAsset(AssetInstance& asset)
{
	asset.GetBlackboard().Create<PBRGLTFMaterialDefinition>(m_definition);

	MaterialTypeInfo materialTypeInfo;
	materialTypeInfo.materialType = lib::TypeInfo<PBRMaterialInstance>();
	asset.GetBlackboard().Create<MaterialTypeInfo>(std::move(materialTypeInfo));
}

//////////////////////////////////////////////////////////////////////////////////////////////////
// PBRMaterialInstance ===========================================================================

lib::DynamicArray<Byte> PBRMaterialInstance::Compile(const AssetInstance& asset)
{
	SPT_PROFILER_FUNCTION();
	
	if(const PBRMaterialDefinition* materialDefinition = asset.GetBlackboard().Find<PBRMaterialDefinition>())
	{
		return material_compiler::CompilePBRMaterial(asset, *materialDefinition);
	}
	else if (const PBRGLTFMaterialDefinition* gltfDefinition = asset.GetBlackboard().Find<PBRGLTFMaterialDefinition>())
	{
		return material_compiler::CompilePBRMaterial(asset, *gltfDefinition);
	}
	else
	{
		SPT_CHECK_NO_ENTRY();
		return {};
	}
}

void PBRMaterialInstance::Load(const AssetInstance& asset, lib::MTHandle<DDCLoadedBin> loadedBlob)
{
	SPT_PROFILER_FUNCTION();

	const PBRMaterialDataHeader& materialDataHeader = reinterpret_cast<const PBRMaterialDataHeader&>(*loadedBlob->bin.data());

	m_materialData = {};
	m_materialData.baseColorFactor          = materialDataHeader.baseColorFactor;
	m_materialData.metallicFactor           = materialDataHeader.metallicFactor;
	m_materialData.roughnessFactor          = materialDataHeader.roughnessFactor;
	m_materialData.baseColorTexture         = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "BaseColor"), materialDataHeader.baseColorTexture, loadedBlob);
	m_materialData.metallicRoughnessTexture = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "MetallicRoughness"), materialDataHeader.metallicRoughnessTexture, loadedBlob);
	m_materialData.normalsTexture           = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "Normals"), materialDataHeader.normalsTexture, loadedBlob);
	m_materialData.alphaTexture             = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "Alpha"), materialDataHeader.alphaTexture, loadedBlob);
	m_materialData.occlusionTexture         = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "Occlusion"), materialDataHeader.occlusionTexture, loadedBlob);

	m_materialData.displacementData.displacementTexture = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "Displacement"), materialDataHeader.displacementTexture, loadedBlob);

	m_materialData.emissiveData.emissiveFactor  = materialDataHeader.emissionFactor;
	m_materialData.emissiveData.emissiveTexture = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "Emissive"), materialDataHeader.emissiveTexture, loadedBlob);

	m_materialData.depthData.maxDepthMeters = materialDataHeader.maxDepthCm * 0.01f;
	m_materialData.depthData.depthTexture   = CreateMaterialTexture(RENDERER_RESOURCE_NAME_FORMATTED("{} ({})", asset.GetName().GetData(), "Depth"), materialDataHeader.depthTexture, loadedBlob);

	m_materialData.clearCoatWeight    = materialDataHeader.clearCoatWeight;
	m_materialData.clearCoatRoughness = materialDataHeader.clearCoatRoughness;
	m_materialData.clearCoatTint      = materialDataHeader.clearCoatTint;

	m_materialData.detailUVScale  = materialDataHeader.detailUVScale;
	m_materialData.detailUVOffset = materialDataHeader.detailUVOffset;

	m_detailMaterial = {};
	if (materialDataHeader.detailMaterialPathID != InvalidResourcePathID)
	{
		m_detailMaterial = asset.GetOwningSystem().LoadAssetChecked<MaterialAsset>(materialDataHeader.detailMaterialPathID);
		m_detailMaterial->AwaitInitialization();
		m_materialData.detailMaterial = m_detailMaterial->GetMaterialEntity().get<mat::MaterialProxyComponent>().GetMaterialDataHandle();
	}
	else
	{
		m_materialData.detailMaterial.id = mat::constants::invalidMaterialDataID;
	}

	const Bool isEmissive = materialDataHeader.emissionFactor.x() > 0.f || materialDataHeader.emissionFactor.y() > 0.f || materialDataHeader.emissionFactor.z() > 0.f;

	mat::MaterialDefinition materialDefinition;
	materialDefinition.name          = asset.GetName();
	materialDefinition.customOpacity = materialDataHeader.customOpacity != 0u;
	materialDefinition.transparent   = materialDataHeader.transparent != 0u;
	materialDefinition.doubleSided   = materialDataHeader.doubleSided != 0u;
	materialDefinition.emissive      = isEmissive && materialDataHeader.contributeToDI;

	if (!m_materialEntity.valid())
	{
		m_materialEntity = mat::MaterialsSubsystem::Get().CreateMaterial(materialDefinition, m_materialData);
	}
	else
	{
		mat::MaterialsSubsystem::Get().UpdateMaterialDefinition(m_materialEntity, materialDefinition);
		mat::MaterialsSubsystem::Get().UpdateMaterialData(m_materialEntity, m_materialData);
	}
}

} // spt::as
