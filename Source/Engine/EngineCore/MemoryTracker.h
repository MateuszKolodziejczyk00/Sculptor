#pragma once

#include "EngineCoreMacros.h"
#include "SculptorCoreTypes.h"


#if SPT_ENABLE_MEMORY_TRACKING

namespace spt::engn
{

struct MemoryArenasGroup
{
	const char* name          = nullptr;
	Uint32      arenasNum     = 0u;
	Uint64      usedBytes     = 0u;
	Uint64      commitedBytes = 0u;
	Uint64      reservedBytes = 0u;
};


struct MemoryUsage
{
	lib::Span<MemoryArenasGroup> arenas;
	Uint64                       usedBytes     = 0u;
	Uint64                       commitedBytes = 0u;
	Uint64                       reservedBytes = 0u;
};


// Memory arenas usage of all binaries in the process
class ENGINE_CORE_API MemoryTracker
{
public:

	static void RegisterModule(lib::MemoryArenasRegistry& registry);

	static MemoryUsage CollectUsage(lib::MemoryArena& arena);
};

} // spt::engn

#endif // SPT_ENABLE_MEMORY_TRACKING
