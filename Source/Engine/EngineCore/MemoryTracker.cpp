#include "MemoryTracker.h"
#include "Engine.h"


#if SPT_ENABLE_MEMORY_TRACKING

namespace spt::engn
{

struct MemoryTrackerData
{
	lib::Lock                                     lock;
	lib::DynamicArray<lib::MemoryArenasRegistry*> registries;
};


static MemoryTrackerData& GetMemoryTrackerData()
{
	static TEngineSingleton<MemoryTrackerData> instance;
	return instance.Get();
}


void MemoryTracker::RegisterModule(lib::MemoryArenasRegistry& registry)
{
	MemoryTrackerData& data = GetMemoryTrackerData();

	const lib::LockGuard lock{ data.lock };

	SPT_CHECK(!lib::Contains(data.registries, &registry));
	data.registries.emplace_back(&registry);
}

MemoryUsage MemoryTracker::CollectUsage(lib::MemoryArena& arena)
{
	SPT_PROFILER_FUNCTION();

	MemoryTrackerData& data = GetMemoryTrackerData();

	const lib::LockGuard lock{ data.lock };

	MemoryUsage usage;

	lib::DynamicArenaArray<MemoryArenasGroup> groups(arena);
	for (lib::MemoryArenasRegistry* registry : data.registries)
	{
		const lib::Span<lib::MemoryArenaStats> stats = lib::MemoryArenaBase::CollectStats(*registry, arena);

		for (const lib::MemoryArenaStats& arenaStats : stats)
		{
			// The same literal has a different address in each binary, so pointers can't be compared
			const auto isSameName = [&arenaStats](const MemoryArenasGroup& group) { return std::strcmp(group.name, arenaStats.name) == 0; };

			const auto foundGroup = std::find_if(groups.begin(), groups.end(), isSameName);
			MemoryArenasGroup& group = foundGroup != groups.end() ? *foundGroup : groups.EmplaceBack(MemoryArenasGroup{ .name = arenaStats.name });

			++group.arenasNum;
			group.usedBytes     += arenaStats.usedBytes;
			group.commitedBytes += arenaStats.commitedBytes;
			group.reservedBytes += arenaStats.reservedBytes;

			usage.usedBytes     += arenaStats.usedBytes;
			usage.commitedBytes += arenaStats.commitedBytes;
			usage.reservedBytes += arenaStats.reservedBytes;
		}
	}

	std::sort(groups.begin(), groups.end(), [](const MemoryArenasGroup& lhs, const MemoryArenasGroup& rhs) { return lhs.commitedBytes > rhs.commitedBytes; });

	usage.arenas = lib::Span<MemoryArenasGroup>(groups.GetData(), groups.GetSize());
	return usage;
}

} // spt::engn

#endif // SPT_ENABLE_MEMORY_TRACKING
