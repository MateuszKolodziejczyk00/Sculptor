#pragma once

#include "Entities/PrefabEntity.h"
#include "GameFrameworkTypes.h"
#include "Containers/RangesPool.h"


namespace spt::gf
{

class World;
struct PrefabInstance;


// Handles of entities of one type, one range per prefab instance
template<typename THandle>
class EntityRanges
{
	using Pool = lib::RangesPool<THandle>;

public:

	using Range = typename Pool::Handle;

	explicit EntityRanges(const char* name)
		: m_pool(name, 64u * 1024u, 64u * 1024u * 1024u, 4u * 1024u * 1024u)
	{
	}

	Range Create(Uint32 entitiesNum)
	{
		return entitiesNum > 0u ? m_pool.Allocate(entitiesNum) : Range{};
	}

	void Destroy(Range range)
	{
		if (range.IsValid())
		{
			m_pool.Free(range);
		}
	}

	lib::Span<const THandle> Get(Range range) const
	{
		return range.IsValid() ? m_pool.Get(range) : lib::Span<THandle>{};
	}

	THandle& GetRef(Range range, Uint32 idxInType) const
	{
		const lib::Span<THandle> handles = m_pool.Get(range);
		SPT_CHECK(idxInType < handles.size());
		return handles[idxInType];
	}

private:

	Pool m_pool;
};


struct SpawnContext
{
	as::AssetsSystem& assetsSystem;
	World&            world;
	PrefabInstance&   prefabInstance;
};


struct EntitySpawnParams
{
	SpawnContext&         context;
	Uint32                idxInType = 0u;
	lib::Span<const Byte> compiledData;
};


template<typename TRuntimeData>
struct TypedEntitySpawnParams : public EntitySpawnParams
{
	const TRuntimeData& runtimeData;
};


struct SetParameterContext
{
	World&                world;
	const PrefabInstance& prefabInstance;
};


struct GamePrefabEntityDefinition : public as::PrefabEntityDefinition
{
	template<typename TEntityType>
	static as::PrefabEntitySpawner RegisterSpawner()
	{
		return as::PrefabEntitySpawner([](const as::PrefabEntitySpawnParams& params)
		{
			const EntitySpawnParams entityParams
			{
				.context      = *static_cast<SpawnContext*>(params.context),
				.idxInType    = params.idxInType,
				.compiledData = params.compiledData
			};

			if constexpr (as::CPrefabEntityWithRuntimeData<TEntityType>)
			{
				using RuntimeData = typename TEntityType::RuntimeData;

				SPT_CHECK(!!params.runtimeData);
				TEntityType::Spawn(TypedEntitySpawnParams<RuntimeData>{ entityParams, static_cast<const RuntimeData&>(*params.runtimeData) });
			}
			else
			{
				TEntityType::Spawn(entityParams);
			}
		});
	}

	template<typename TEntityType>
	static as::PrefabEntityParameterApplier RegisterParameterApplier()
	{
		return as::PrefabEntityParameterApplier([](const void* context, const as::CompiledPrefabBinding& binding, const as::PrefabParameterPayload& payload)
		{
			TEntityType::ApplyParameter(*static_cast<const SetParameterContext*>(context), binding, payload);
		});
	}

	static void Spawn(const EntitySpawnParams& params) {}

	static void ApplyParameter(const SetParameterContext& context, const as::CompiledPrefabBinding& binding, const as::PrefabParameterPayload& payload) {}
};

} // spt::gf w w
