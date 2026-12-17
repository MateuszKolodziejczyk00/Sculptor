#pragma once

#include "Entities/PrefabEntity.h"
#include "GamePrefab.h"
#include "MaterialAsset.h"
#include "Decals/RenderSceneDecals.h"


namespace spt::gf
{

struct PrefabDecalEntityDefinition : public GamePrefabEntityDefinition
{
	lib::Path material;

	Real32 opacity  = 1.f;
	Int32  priority = 0;

	virtual lib::RuntimeTypeInfo    GetType() const override { return lib::TypeInfo<PrefabDecalEntityDefinition>(); }
	virtual lib::DynamicArray<Byte> Compile(as::PrefabCompiler& compiler) const override;

	static void Spawn(SpawnContext& context, Uint32 entityIdx, lib::Span<const Byte> compiledData);

	virtual void Serialize(srl::Serializer& serializer) override
	{
		PrefabEntityDefinition::Serialize(serializer);

		serializer.Serialize("Material", material);
		serializer.Serialize("Opacity",  opacity);
		serializer.Serialize("Priority", priority);
	}
};
SPT_REGISTER_PREFAB_ENTITY_TYPE(PrefabDecalEntityDefinition);


using DecalEntityHandle = lib::PagedGenerationalPoolHandle<struct DecalEntity>;


struct DecalEntity
{
	struct Def
	{
		Transform               transform;
		as::MaterialAssetHandle material;
		Real32                  opacity  = 1.f;
		Int32                   priority = 0;
	} def;

	PrefabInstance* owningPrefab = nullptr;

	struct
	{
		rsc::DecalHandle decal;
	} render;

	DecalEntityHandle next;
};


struct WorldDecals
{
	WorldDecals()
		: entities("World_DecalEntitiesPool")
	{
	}

	lib::PagedGenerationalPool<DecalEntity> entities;
};

} // spt::gf
