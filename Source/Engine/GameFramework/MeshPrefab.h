#pragma once

#include "Entities/PrefabEntity.h"
#include "GamePrefab.h"
#include "MeshAsset.h"
#include "RenderSceneTypes.h"
#include "StaticMeshes/RetainedDraws.h"
#include "RayTracing/RTScene.h"


namespace spt::gf
{

struct PrefabMeshRuntimeData : public as::PrefabEntityRuntimeData
{
	explicit PrefabMeshRuntimeData(const as::PrefabEntityInitParams& params);

	// Invalid if any material is missing, such an entity can't be spawned
	rsc::MaterialSetHandle defaultMaterialSet;
};


struct PrefabMeshEntityDefinition : public GamePrefabEntityDefinition
{
	using RuntimeData = PrefabMeshRuntimeData;

	lib::Path                    mesh;
	lib::DynamicArray<lib::Path> materials;

	virtual lib::RuntimeTypeInfo    GetType() const override { return lib::TypeInfo<PrefabMeshEntityDefinition>(); }
	virtual lib::DynamicArray<Byte> Compile(as::PrefabCompiler& compiler) const override;
	virtual lib::TypeID             GetParameterType(const as::PrefabParameterResolveContext& context, lib::HashedString::KeyType member, Uint32 elementIdx) const override;

	static void Spawn(const TypedEntitySpawnParams<RuntimeData>& params);
	static void ApplyParameter(const SetParameterContext& context, const as::CompiledPrefabBinding& binding, const as::PrefabParameterPayload& payload);

	virtual void Serialize(srl::Serializer& serializer) override
	{
		PrefabEntityDefinition::Serialize(serializer);

		serializer.Serialize("Mesh",      mesh);
		serializer.Serialize("Materials", materials);
	}
};
SPT_REGISTER_PREFAB_ENTITY_TYPE(PrefabMeshEntityDefinition);


using MeshEntityHandle = lib::PagedGenerationalPoolHandle<struct MeshEntity>;


struct MeshEntity
{
	struct
	{
		as::MeshAssetHandle mesh;
		Transform           transform;
		PrefabInstance*     owningPrefab = nullptr;
	} def;

	struct
	{
		rsc::RenderInstanceHandle instance;
		rsc::MaterialSetHandle    materialSet;
		rsc::RetainedDrawHandle   draw;
		rsc::RTInstanceHandle     rtInstance;
	} render;
};


struct WorldMeshes
{
	WorldMeshes()
		: entities("World_MeshEntitiesPool", 128u, 2048u * 1024u)
		, ranges("World_MeshEntityRangesPool")
	{
	}

	lib::PagedGenerationalPool<MeshEntity, 8u> entities;
	EntityRanges<MeshEntityHandle> ranges;
};


} // spt::gf
