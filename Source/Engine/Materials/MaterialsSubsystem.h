#pragma once

#include "MaterialsMacros.h"
#include "SculptorCoreTypes.h"
#include "ECSRegistry.h"
#include "Material.h"
#include "MaterialDrawTypes.h"
#include "Containers/InlineDynamicArray.h"
#include "MaterialFactory.h"
#include "Shaders/ShaderTypes.h"
#include "Common/ShaderCompilerTypes.h"
#include "ShaderStructs/ShaderStructs.h"
#include "Serialization.h"
#include "MaterialFeatures.h"

#include <variant>


namespace spt::mat
{

struct MaterialDefaultShader
{
	lib::HashedString materialShaderPath;
	lib::HashedString materialClass;
	lib::DynamicArray<lib::HashedString> macroDefinitions;

	void Serialize(srl::Serializer& serializer)
	{
		serializer.Serialize("MaterialShaderPath", materialShaderPath);
		serializer.Serialize("MaterialClass", materialClass);
		serializer.Serialize("MacroDefinitions", macroDefinitions);
	}
};


struct MaterialDefaultShadersConfig
{
	lib::HashMap<lib::HashedString, MaterialDefaultShader> materialDefaultShaders;

	void Serialize(srl::Serializer& serializer)
	{
		serializer.Serialize("MaterialDefaultShaders", materialDefaultShaders);
	}
};


template<typename TMaterialData>
MaterialFeatures ExtractMaterialFeaturesFromStruct()
{
	MaterialFeatures features;
	features.emissiveDataID     = GetMaterialFeatureID<TMaterialData, mat::EmissiveMaterialData>();
	features.displacementDataID = GetMaterialFeatureID<TMaterialData, mat::MaterialDisplacementData>();
	return features;
}


class MATERIALS_API MaterialsSubsystem
{
public:

	MaterialsSubsystem();

	static MaterialsSubsystem& Get();

	template<typename TMaterialData>
	ecs::EntityHandle CreateMaterial(const MaterialDefinition& materialDef, const TMaterialData& materialData, ecs::EntityHandle shaderEntity);

	template<typename TMaterialData>
	ecs::EntityHandle CreateMaterial(const MaterialDefinition& materialDef, const TMaterialData& materialData);

	void UpdateMaterialDefinition(ecs::EntityHandle material, const MaterialDefinition& materialDef);

	template<typename TMaterialData>
	void UpdateMaterialData(ecs::EntityHandle material, const TMaterialData& materialData);

	const MaterialProxyComponent& GetMaterialProxy(MaterialHandle material) const { return material.get<const MaterialProxyComponent>(); }

	const lib::DynamicArray<MaterialShader>&        GetMaterialShaders() const;
	const lib::DynamicArray<RTHitGroupPermutation>& GetRTHitGroups() const;
	Uint32 GetRTHitGroupIdx(const RTHitGroupPermutation& hitGroupPermutation) const;

	template<typename THitGroup>
	lib::DynamicArray<THitGroup> GetRTHitGroups() const;

	// Raised when a definition update changes the emissive parameter of an existing material
	Uint32 GetEmissiveParamsVersion() const { return m_emissiveParamsVersion.load(); }

	lib::Span<const GeometryBatchPermutation> GetGeometryBatches() const { return m_geometryBatches; }
	lib::Span<const MaterialBatchPermutation> GetMaterialBatches() const { return m_materialBatches; }

	const lib::DynamicArray<lib::HashedString>& GetMaterialDataStructNames() const;

private:

	ecs::EntityHandle CreateMaterial(const MaterialDefinition& materialDef, ecs::EntityHandle shaderEntity, const Byte* materialData, Uint64 dataSize, lib::HashedString dataStructName, const MaterialFeatures& features);

	ecs::EntityHandle GetOrCreateShaderEntity(lib::HashedString materialDataStruct);

	void UpdateMaterialDraw(ecs::EntityHandle material);

	void UpdateMaterialData(ecs::EntityHandle material, const Byte* materialData, Uint64 dataSize);

	mutable lib::Lock m_lock;

	lib::HashMap<lib::HashedString, ecs::EntityHandle> m_shaderSourceEntities;

	lib::UniquePtr<IMaterialFactory> m_materialFactory;

	lib::DynamicArray<MaterialShader>         m_materialShaders;
	lib::DynamicArray<RTHitGroupPermutation > m_hitGroups;
	lib::HashMap<RTHitGroupPermutation, Uint32, rdr::ShaderStructHasher<RTHitGroupPermutation>> m_hitGroupToIdx;

	// Batches of existing materials. A batch is added when the first material needs it and keeps its index.
	// Fixed capacity, so the renderer can read them while a loading thread adds one
	lib::InlineDynamicArray<GeometryBatchPermutation, maxDrawBatchesNum> m_geometryBatches;
	lib::InlineDynamicArray<MaterialBatchPermutation, maxDrawBatchesNum> m_materialBatches;

	std::atomic<Uint32> m_emissiveParamsVersion = 0u;

	MaterialDefaultShadersConfig m_defaultShadersConfig;
	lib::HashMap<lib::HashedString, ecs::EntityHandle> m_defaultShadersEntities;

	lib::DynamicArray<lib::HashedString> m_materialDataStructNames;
};


template<typename TMaterialData>
inline ecs::EntityHandle MaterialsSubsystem::CreateMaterial(const MaterialDefinition& materialDef, const TMaterialData& materialData, ecs::EntityHandle shaderEntity)
{
	const rdr::HLSLStorage<TMaterialData> shaderMaterialData = materialData;
	return CreateMaterial(materialDef, shaderEntity, reinterpret_cast<const Byte*>(&shaderMaterialData), sizeof(rdr::HLSLStorage<TMaterialData>), TMaterialData::GetStructName(), ExtractMaterialFeaturesFromStruct<TMaterialData>());
}


template<typename TMaterialData>
inline ecs::EntityHandle MaterialsSubsystem::CreateMaterial(const MaterialDefinition& materialDef, const TMaterialData& materialData)
{
	const lib::HashedString dataStructName = TMaterialData::GetStructName();
	const ecs::EntityHandle shaderEntity = m_defaultShadersEntities.at(dataStructName);
	const rdr::HLSLStorage<TMaterialData> shaderMaterialData = materialData;
	return CreateMaterial(materialDef, shaderEntity, reinterpret_cast<const Byte*>(&shaderMaterialData), sizeof(rdr::HLSLStorage<TMaterialData>), dataStructName, ExtractMaterialFeaturesFromStruct<TMaterialData>());
}

template<typename TMaterialData>
inline void MaterialsSubsystem::UpdateMaterialData(ecs::EntityHandle material, const TMaterialData& materialData)
{
	const rdr::HLSLStorage<TMaterialData> shaderMaterialData = materialData;
	UpdateMaterialData(material, reinterpret_cast<const Byte*>(&shaderMaterialData), sizeof(rdr::HLSLStorage<TMaterialData>));
}

template<typename THitGroup>
inline lib::DynamicArray<THitGroup> MaterialsSubsystem::GetRTHitGroups() const
{
	const lib::DynamicArray<RTHitGroupPermutation>& permutations = GetRTHitGroups();

	lib::DynamicArray<THitGroup> hitGroups;
	hitGroups.reserve(permutations.size());

	for (const RTHitGroupPermutation& permutation : permutations)
	{
		hitGroups.emplace_back(THitGroup{ .permutation = permutation });
	}

	return hitGroups;
}

} // spt::mat
