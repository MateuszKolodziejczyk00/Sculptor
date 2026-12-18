#pragma once

#include "MaterialInstance.h"
#include "AssetTypes.h"
#include "Serialization.h"
#include "Materials/MaterialsRenderingCommon.h"


namespace spt::as
{

enum class EDecalAlphaChannel : Uint32
{
	R,
	G,
	B,
	A
};


// Must match DECAL_BLEND_MODE_* in DecalMaterial.hlsli
enum class EDecalBlendMode : Uint32
{
	Replace,
	Detail
};


struct DecalAlphaSource
{
	lib::Path          texPath;
	EDecalAlphaChannel channel = EDecalAlphaChannel::A;
	Real32             factor  = 1.f;

	void Serialize(srl::Serializer& serializer)
	{
		serializer.Serialize("TexPath", texPath);
		serializer.Serialize("Channel", channel);
		serializer.Serialize("Factor",  factor);
	}
};


struct DecalMaterialDefinition
{
	EDecalBlendMode blendMode = EDecalBlendMode::Replace;

	lib::Path baseColorTexPath;
	lib::Path emissiveTexPath;
	lib::Path metallicRoughnessTexPath;
	lib::Path roughnessTexPath;
	lib::Path normalsTexPath;

	math::Vector3f baseColorFactor = math::Vector3f::Ones();
	math::Vector3f emissionFactor  = math::Vector3f::Zero();
	Real32 metallicFactor          = 0.f;
	Real32 roughnessFactor         = 1.f;

	Real32 maxDepthCm = 0.04f;

	Real32 clearCoatWeight       = 0.f;
	Real32 clearCoatRoughness    = 0.f;
	math::Vector3f clearCoatTint = math::Vector3f::Ones();

	DecalAlphaSource colorAlpha;
	DecalAlphaSource normalsAlpha;
	DecalAlphaSource roughnessAlpha;
	DecalAlphaSource clearCoatAlpha;

	void Serialize(srl::Serializer& serializer)
	{
		serializer.Serialize("BlendMode", blendMode);

		serializer.Serialize("BaseColorTexPath",         baseColorTexPath);
		serializer.Serialize("EmissiveTexPath",          emissiveTexPath);
		serializer.Serialize("MetallicRoughnessTexPath", metallicRoughnessTexPath);
		serializer.Serialize("RoughnessTexPath",         roughnessTexPath);
		serializer.Serialize("NormalsTexPath",           normalsTexPath);

		serializer.Serialize("BaseColorFactor", baseColorFactor);
		serializer.Serialize("EmissionFactor",  emissionFactor);
		serializer.Serialize("MetallicFactor",  metallicFactor);
		serializer.Serialize("RoughnessFactor", roughnessFactor);
		serializer.Serialize("MaxDepthCm",      maxDepthCm);

		serializer.Serialize("ClearCoatWeight",    clearCoatWeight);
		serializer.Serialize("ClearCoatRoughness", clearCoatRoughness);
		serializer.Serialize("ClearCoatTint",      clearCoatTint);

		serializer.Serialize("ColorAlpha",     colorAlpha);
		serializer.Serialize("NormalsAlpha",   normalsAlpha);
		serializer.Serialize("RoughnessAlpha", roughnessAlpha);
		serializer.Serialize("ClearCoatAlpha", clearCoatAlpha);
	}
};
SPT_REGISTER_ASSET_DATA_TYPE(DecalMaterialDefinition);


class MATERIAL_ASSET_API DecalMaterialInitializer : public AssetDataInitializer
{
public:

	explicit DecalMaterialInitializer(const DecalMaterialDefinition& materialDef)
		: m_definition(materialDef)
	{ }

	virtual void InitializeNewAsset(AssetInstance& asset) override;

private:

	DecalMaterialDefinition m_definition;
};


class MATERIAL_ASSET_API DecalMaterialInstance : public MaterialInstance
{
public:

	DecalMaterialInstance() = default;
	virtual ~DecalMaterialInstance() override = default;

	virtual lib::DynamicArray<Byte> Compile(const AssetInstance& asset) override;
	virtual void Load(const AssetInstance& asset, lib::MTHandle<DDCLoadedBin> loadedBlob) override;

private:

	rsc::MaterialDecalData m_materialData{};
};

SPT_REGISTER_MATERIAL_INSTANCE_TYPE(DecalMaterialInstance);

} // spt::as
