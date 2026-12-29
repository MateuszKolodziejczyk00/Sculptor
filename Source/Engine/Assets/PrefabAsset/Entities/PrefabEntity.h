#pragma once

#include "PrefabAssetMacros.h"
#include "SculptorCoreTypes.h"
#include "Serialization.h"
#include "PrefabParameters.h"
#include "Utility/Templates/Callable.h"


namespace spt::rsc
{
class RenderScene;
} // spt::rsc


namespace spt::as
{

class AssetsSystem;
class PrefabAsset;
struct PrefabCompiler;


struct PrefabSpawningContext
{
	AssetsSystem& assetsSystem;
	rsc::RenderScene& scene;
	math::Affine3f transform;
};


struct PrefabEntityInitParams
{
	AssetsSystem&         assetsSystem;
	lib::Span<const Byte> compiledData;
};


// Data of a prefab entity created when the prefab is loaded, read-only and shared by all its spawned instances
struct PrefabEntityRuntimeData
{
	PrefabEntityRuntimeData() = default;
	virtual ~PrefabEntityRuntimeData() = default;

	PrefabEntityRuntimeData(const PrefabEntityRuntimeData&) = delete;
	PrefabEntityRuntimeData& operator=(const PrefabEntityRuntimeData&) = delete;
};


template<typename TEntityType>
concept CPrefabEntityWithRuntimeData = std::derived_from<typename TEntityType::RuntimeData, PrefabEntityRuntimeData>;


using PrefabEntityRuntimeDataFactory = lib::RawCallable<lib::UniquePtr<const PrefabEntityRuntimeData>(const PrefabEntityInitParams& /* params */)>;


struct PrefabEntitySpawnParams
{
	void*                          context   = nullptr;
	Uint32                         idxInType = 0u;
	lib::Span<const Byte>          compiledData;
	const PrefabEntityRuntimeData* runtimeData = nullptr;
};


using PrefabEntitySpawner = lib::RawCallable<void(const PrefabEntitySpawnParams& /* params */)>;

using PrefabEntityParameterApplier = lib::RawCallable<void(const void* context, const CompiledPrefabBinding& /* binding */, const PrefabParameterPayload& /* payload */)>;


struct PrefabParameterResolveContext
{
	AssetsSystem& assetsSystem;
	PrefabAsset&  owningPrefab;
};


struct PrefabEntityDefinition
{
	virtual ~PrefabEntityDefinition() = default;

	lib::HashedString name;

	math::Vector3f location = math::Vector3f::Zero();
	math::Vector3f rotation = math::Vector3f::Zero();
	math::Vector3f scale    = math::Vector3f::Ones();

	virtual lib::RuntimeTypeInfo    GetType() const = 0;
	virtual lib::DynamicArray<Byte> Compile(PrefabCompiler& compiler) const = 0;

	virtual lib::TypeID GetParameterType(const PrefabParameterResolveContext& context, lib::HashedString::KeyType member, Uint32 elementIdx) const { return lib::TypeID{}; }

	template<typename TEntityType>
	static PrefabEntitySpawner RegisterSpawner() { return PrefabEntitySpawner{}; }

	template<typename TEntityType>
	static PrefabEntityParameterApplier RegisterParameterApplier() { return PrefabEntityParameterApplier{}; }

	template<typename TEntityType>
	static PrefabEntityRuntimeDataFactory RegisterRuntimeDataFactory()
	{
		if constexpr (CPrefabEntityWithRuntimeData<TEntityType>)
		{
			return PrefabEntityRuntimeDataFactory([](const PrefabEntityInitParams& params)
			{
				return lib::UniquePtr<const PrefabEntityRuntimeData>{ new typename TEntityType::RuntimeData(params) };
			});
		}
		else
		{
			return PrefabEntityRuntimeDataFactory{};
		}
	}

	virtual void Serialize(srl::Serializer& serializer)
	{
		serializer.Serialize("Name",     name);
		serializer.Serialize("Location", location);
		serializer.Serialize("Rotation", rotation);
		serializer.Serialize("scale",    scale);
	}
};


using PrefabEntityFactory = lib::RawCallable<lib::UniquePtr<PrefabEntityDefinition>()>;


struct PrefabEntityTypeMetaData
{
	PrefabEntityFactory factory;
	PrefabEntitySpawner spawner;
	PrefabEntityParameterApplier applier;
	PrefabEntityRuntimeDataFactory runtimeDataFactory;
};


void                            PREFAB_ASSET_API RegisterPrefabType(const lib::RuntimeTypeInfo& type, const PrefabEntityTypeMetaData& factory);
const PrefabEntityTypeMetaData* PREFAB_ASSET_API GetPrefabType(const lib::RuntimeTypeInfo& type);


template<typename TInstanceType>
struct PrefabEntityTypeRegistrator
{
	PrefabEntityTypeRegistrator()
	{
		const PrefabEntityTypeMetaData typeMetaData
		{
			.factory = []{ return lib::UniquePtr<PrefabEntityDefinition>{ new TInstanceType() }; },
			.spawner = TInstanceType::template RegisterSpawner<TInstanceType>(),
			.applier = TInstanceType::template RegisterParameterApplier<TInstanceType>(),
			.runtimeDataFactory = TInstanceType::template RegisterRuntimeDataFactory<TInstanceType>()
		};
		RegisterPrefabType(lib::TypeInfo<TInstanceType>(), typeMetaData);
	}
};
#define SPT_REGISTER_PREFAB_ENTITY_TYPE(type) \
static spt::as::PrefabEntityTypeRegistrator<type> SPT_IDENTIFIER_NAME(autoRegistrator);


} // spt::as
