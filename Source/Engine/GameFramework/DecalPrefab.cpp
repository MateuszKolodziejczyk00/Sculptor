#include "DecalPrefab.h"
#include "AssetsSystem.h"
#include "World.h"


namespace spt::gf
{

struct CompiledDecalEntity
{
	Transform          transform;
	as::ResourcePathID material = as::InvalidResourcePathID;
	Real32             opacity  = 1.f;
	Int32              priority = 0;
};

lib::DynamicArray<Byte> PrefabDecalEntityDefinition::Compile(as::PrefabCompiler& compiler) const
{
	SPT_CHECK(!material.empty());

	const CompiledDecalEntity compiledEntity
	{
		.transform = Transform{ .location = location, .rotation = rotation, .scale = scale },
		.material  = as::prefab_compiler_api::CreateAssetDependency(compiler, material),
		.opacity   = opacity,
		.priority  = priority
	};

	lib::DynamicArray<Byte> compiledData(sizeof(CompiledDecalEntity));
	std::memcpy(compiledData.data(), &compiledEntity, sizeof(CompiledDecalEntity));

	return compiledData;
}

void PrefabDecalEntityDefinition::Spawn(SpawnContext& context, Uint32 entityIdx, lib::Span<const Byte> compiledData)
{
	SPT_CHECK(compiledData.size() == sizeof(CompiledDecalEntity));

	const CompiledDecalEntity& compiledDecal = *reinterpret_cast<const CompiledDecalEntity*>(compiledData.data());

	const DecalEntityHandle decalHandle = context.world.decals.entities.Add(DecalEntity
		{
			.def =
			{
				.transform = compiledDecal.transform,
				.material  = context.assetsSystem.GetLoadedAsset<as::MaterialAsset>(compiledDecal.material),
				.opacity   = compiledDecal.opacity,
				.priority  = compiledDecal.priority
			},
			.owningPrefab = &context.prefabInstance,
			.next         = context.prefabInstance.decals
		});
	context.prefabInstance.decals = decalHandle;

	context.world.entities.SetTypedEntity(context.prefabInstance.entities, entityIdx, decalHandle);
}

} // spt::gf
