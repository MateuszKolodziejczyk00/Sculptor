#include "ChildPrefab.h"
#include "PrefabAsset.h"
#include "AssetsSystem.h"
#include "World.h"


SPT_DEFINE_LOG_CATEGORY(PrefabChildEntity, true);

namespace spt::gf
{

struct CompiledChildEntity
{
	Transform transform;

	as::ResourcePathID prefab = as::InvalidResourcePathID;

	Uint32 overridesNum = 0u;
};


lib::DynamicArray<Byte> PrefabChildEntityDefinition::Compile(as::PrefabCompiler& compiler) const
{
	const Uint32 overridesNum = static_cast<Uint32>(overrides.size());

	CompiledChildEntity compiledEntity;
	compiledEntity.transform.location = location;
	compiledEntity.transform.rotation = rotation;
	compiledEntity.transform.scale    = scale;

	compiledEntity.prefab = as::prefab_compiler_api::CreateAssetDependency(compiler, prefab);

	compiledEntity.overridesNum = overridesNum;

	lib::DynamicArray<Byte> compiledData(sizeof(CompiledChildEntity) + overridesNum * sizeof(as::CompiledPrefabOverride));
	std::memcpy(compiledData.data(), &compiledEntity, sizeof(CompiledChildEntity));

	for (Uint32 overrideIdx = 0u; overrideIdx < overridesNum; ++overrideIdx)
	{
		const as::PrefabParameterOverride& paramOverride = overrides[overrideIdx];

		const lib::DynamicArray<Byte> compiledValue = paramOverride.value->Compile(compiler);

		const as::CompiledPrefabOverride compiledOverride
		{
			.paramKey   = lib::HashedString::HashString(paramOverride.param),
			.valueType  = paramOverride.value->GetType().id,
			.dataOffset = static_cast<Uint32>(compiledData.size()),
			.dataSize   = static_cast<Uint32>(compiledValue.size())
		};

		std::memcpy(compiledData.data() + sizeof(CompiledChildEntity) + overrideIdx * sizeof(as::CompiledPrefabOverride), &compiledOverride, sizeof(as::CompiledPrefabOverride));

		compiledData.insert(compiledData.end(), compiledValue.cbegin(), compiledValue.cend());
	}

	return compiledData;
}

lib::TypeID PrefabChildEntityDefinition::GetParameterType(const as::PrefabParameterResolveContext& context, lib::HashedString::KeyType member, Uint32 elementIdx) const
{
	const as::PrefabAssetHandle childPrefab = context.assetsSystem.GetLoadedAsset<as::PrefabAsset>(context.owningPrefab.ResolveAssetRelativePath(prefab));
	if (!childPrefab.IsValid())
	{
		SPT_LOG_ERROR(PrefabChildEntity, "Failed to get parameter type for PrefabChildEntity - prefab asset ({}) is invalid", prefab.string());
		return lib::TypeID{};
	}

	const lib::TypeID paramType = childPrefab->GetParameterType(member);
	if (paramType == 0u)
	{
		SPT_LOG_ERROR(PrefabChildEntity, "Failed to get parameter type for PrefabChildEntity - prefab asset ({}) has no parameter with name {}", childPrefab->GetName().GetData(), member);
		return lib::TypeID{};
	}

	return paramType;
}

void PrefabChildEntityDefinition::Spawn(const EntitySpawnParams& params)
{
	SpawnContext& context = params.context;

	const CompiledChildEntity& compiledChild = *reinterpret_cast<const CompiledChildEntity*>(params.compiledData.data());

	const as::PrefabAssetHandle prefabAsset = context.assetsSystem.GetLoadedAsset<as::PrefabAsset>(compiledChild.prefab);
	if (!prefabAsset.IsValid())
	{
		SPT_LOG_ERROR(PrefabChildEntity, "Failed to spawn PrefabChildEntity - prefab asset ({}) is invalid", compiledChild.prefab);
		return;
	}

	const PrefabInstanceHandle parentHandle = context.world.prefabs.instances.GetHandle(&context.prefabInstance);

	const PrefabInstanceHandle childHandle = context.world.SpawnChildPrefab(parentHandle, params.idxInType, prefabAsset, compiledChild.transform);

	const SetParameterContext childContext
	{
		.world          = context.world,
		.prefabInstance = context.world.prefabs.instances.GetRef(childHandle)
	};

	const lib::Span<const as::CompiledPrefabOverride> overrides(reinterpret_cast<const as::CompiledPrefabOverride*>(params.compiledData.data() + sizeof(CompiledChildEntity)), compiledChild.overridesNum);
	for (const as::CompiledPrefabOverride& paramOverride : overrides)
	{
		const as::PrefabParameterTypeMetaData* typeMetaData = as::GetPrefabParameterType(paramOverride.valueType);
		SPT_CHECK(!!typeMetaData);

		const lib::Span<const Byte> paramData = params.compiledData.subspan(paramOverride.dataOffset, paramOverride.dataSize);
		typeMetaData->applier(context.assetsSystem, *prefabAsset, &childContext, paramOverride.paramKey, paramData);
	}
}

void PrefabChildEntityDefinition::ApplyParameter(const SetParameterContext& context, const as::CompiledPrefabBinding& binding, const as::PrefabParameterPayload& payload)
{
	const Uint32 idxInType = context.prefabInstance.prefab->GetIdxInType(binding.entityIdx);
	const PrefabInstanceHandle childHandle = context.world.prefabs.ranges.GetRef(context.prefabInstance.children, idxInType);
	SPT_CHECK(childHandle.IsValid());

	const PrefabInstance& childInstance = context.world.prefabs.instances.GetRef(childHandle);

	const as::PrefabAssetHandle childPrefab = childInstance.prefab;
	SPT_CHECK(childPrefab.IsValid());

	const SetParameterContext childContext
	{
		.world          = context.world,
		.prefabInstance = childInstance
	};

	childPrefab->SetParameter(&childContext, binding.memberKey, payload);
}

} // spt::gf
