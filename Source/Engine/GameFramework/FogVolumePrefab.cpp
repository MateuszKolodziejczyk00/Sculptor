#include "FogVolumePrefab.h"
#include "World.h"


namespace spt::gf
{

using CompiledFogVolumeEntity = FogVolumeEntity::Def;

lib::DynamicArray<Byte> PrefabFogVolumeEntityDefinition::Compile(as::PrefabCompiler& compiler) const
{
	SPT_CHECK(density >= 0.f);
	SPT_CHECK(edgeFade >= 0.f);
	SPT_CHECK((extinction.array() >= 0.f).all());
	SPT_CHECK((albedo.array() >= 0.f).all() && (albedo.array() <= 1.f).all());
	SPT_CHECK_MSG(overrideDensity || overrideExtinction || overrideAlbedo, "Fog volume \"{}\" overrides nothing", name.GetData());
	SPT_CHECK_MSG(priority >= 0 && priority < rsc::RenderSceneFogVolumes::s_maxPriority, "Fog volume \"{}\" priority {} out of range", name.GetData(), priority);

	const CompiledFogVolumeEntity compiledEntity
	{
		.transform          = Transform{ .location = location, .rotation = rotation, .scale = scale },
		.albedo             = albedo,
		.extinction         = extinction,
		.density            = density,
		.edgeFade           = edgeFade,
		.priority           = priority,
		.overrideDensity    = overrideDensity,
		.overrideExtinction = overrideExtinction,
		.overrideAlbedo     = overrideAlbedo
	};

	lib::DynamicArray<Byte> compiledData(sizeof(CompiledFogVolumeEntity));
	std::memcpy(compiledData.data(), &compiledEntity, sizeof(CompiledFogVolumeEntity));

	return compiledData;
}

void PrefabFogVolumeEntityDefinition::Spawn(const EntitySpawnParams& params)
{
	SpawnContext& context = params.context;

	SPT_CHECK(params.compiledData.size() == sizeof(CompiledFogVolumeEntity));

	const CompiledFogVolumeEntity& compiledVolume = *reinterpret_cast<const CompiledFogVolumeEntity*>(params.compiledData.data());

	const FogVolumeEntityHandle volumeHandle = context.world.fogVolumes.entities.Add(FogVolumeEntity
		{
			.def          = compiledVolume,
			.owningPrefab = &context.prefabInstance
		});

	context.world.fogVolumes.ranges.GetRef(context.prefabInstance.fogVolumes, params.idxInType) = volumeHandle;
}

} // spt::gf
