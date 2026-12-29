#pragma once

#include "Entities/PrefabEntity.h"
#include "GamePrefab.h"
#include "FogVolumes/RenderSceneFogVolumes.h"


namespace spt::gf
{

struct PrefabFogVolumeEntityDefinition : public GamePrefabEntityDefinition
{
	math::Vector3f albedo     = math::Vector3f::Ones();
	math::Vector3f extinction = math::Vector3f::Zero();

	Real32 density  = 1.f;
	Real32 edgeFade = 0.f;
	Int32  priority = 0;

	Bool overrideDensity    = false;
	Bool overrideExtinction = false;
	Bool overrideAlbedo     = false;

	virtual lib::RuntimeTypeInfo    GetType() const override { return lib::TypeInfo<PrefabFogVolumeEntityDefinition>(); }
	virtual lib::DynamicArray<Byte> Compile(as::PrefabCompiler& compiler) const override;

	static void Spawn(const EntitySpawnParams& params);

	virtual void Serialize(srl::Serializer& serializer) override
	{
		PrefabEntityDefinition::Serialize(serializer);

		serializer.Serialize("Albedo",             albedo);
		serializer.Serialize("Extinction",         extinction);
		serializer.Serialize("Density",            density);
		serializer.Serialize("EdgeFade",           edgeFade);
		serializer.Serialize("Priority",           priority);
		serializer.Serialize("OverrideDensity",    overrideDensity);
		serializer.Serialize("OverrideExtinction", overrideExtinction);
		serializer.Serialize("OverrideAlbedo",     overrideAlbedo);
	}
};
SPT_REGISTER_PREFAB_ENTITY_TYPE(PrefabFogVolumeEntityDefinition);


using FogVolumeEntityHandle = lib::PagedGenerationalPoolHandle<struct FogVolumeEntity>;


struct FogVolumeEntity
{
	struct Def
	{
		Transform      transform;
		math::Vector3f albedo             = math::Vector3f::Ones();
		math::Vector3f extinction         = math::Vector3f::Zero();
		Real32         density            = 1.f;
		Real32         edgeFade           = 0.f;
		Int32          priority           = 0;
		Bool           overrideDensity    = false;
		Bool           overrideExtinction = false;
		Bool           overrideAlbedo     = false;
	} def;

	PrefabInstance* owningPrefab = nullptr;

	struct
	{
		rsc::FogVolumeHandle volume;
	} render;
};


struct WorldFogVolumes
{
	WorldFogVolumes()
		: entities("World_FogVolumeEntitiesPool")
		, ranges("World_FogVolumeEntityRangesPool")
	{
	}

	lib::PagedGenerationalPool<FogVolumeEntity> entities;
	EntityRanges<FogVolumeEntityHandle> ranges;
};

} // spt::gf
