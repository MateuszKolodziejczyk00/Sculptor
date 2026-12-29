#include "MemoryArena.h"
#include "Assertions/Assertions.h"
#include "MathUtils.h"
#include "PlatformMemory.h"


namespace spt::lib
{

#if SPT_ENABLE_MEMORY_TRACKING
MemoryArenasRegistry& GetMemoryArenasRegistry()
{
	static MemoryArenasRegistry registry;
	return registry;
}
#endif // SPT_ENABLE_MEMORY_TRACKING


MemoryArenaBase::MemoryArenaBase(const char* arenaName, Uint64 commitedSize, Uint64 reservedSize)
	: m_arenaName(arenaName)
{
	commitedSize = math::Utils::AlignUpPow2(commitedSize, mem::GetPageSize());
	reservedSize = math::Utils::AlignUpPow2(reservedSize, mem::GetPageSize());
	SPT_CHECK(commitedSize <= reservedSize);

	m_baseAddress = (Uint64)mem::ReserveVirtualMemory(reservedSize);
	SPT_CHECK_MSG(m_baseAddress != 0u, "MemoryArena: Failed to reserve virtual memory");

	m_currentAddress = m_baseAddress;

	if (commitedSize > 0u)
	{
		mem::CommitVirtualMemory((Byte*)m_baseAddress, commitedSize);
	}

	m_commitedEnd = m_baseAddress + commitedSize;
	m_reservedEnd = m_baseAddress + reservedSize;

#if SPT_ENABLE_MEMORY_TRACKING
	m_registry = &GetMemoryArenasRegistry();

	const lib::LockGuard lock{ m_registry->lock };

	m_nextTracked = m_registry->head;
	if (m_nextTracked)
	{
		m_nextTracked->m_prevTracked = this;
	}
	m_registry->head = this;
#endif // SPT_ENABLE_MEMORY_TRACKING
}

MemoryArenaBase::~MemoryArenaBase()
{
#if SPT_ENABLE_MEMORY_TRACKING
	if (m_registry)
	{
		// After a hot reload this can run in a different binary than the constructor, so GetMemoryArenasRegistry() could be wrong here
		const lib::LockGuard lock{ m_registry->lock };

		(m_prevTracked ? m_prevTracked->m_nextTracked : m_registry->head) = m_nextTracked;
		if (m_nextTracked)
		{
			m_nextTracked->m_prevTracked = m_prevTracked;
		}
	}
#endif // SPT_ENABLE_MEMORY_TRACKING

	if (m_baseAddress && !m_isSubArena)
	{
		mem::ReleaseVirtualMemory((Byte*)m_baseAddress, m_reservedEnd - m_baseAddress);
	}
}

#if SPT_ENABLE_MEMORY_TRACKING
lib::Span<MemoryArenaStats> MemoryArenaBase::CollectStats(MemoryArenasRegistry& registry, MemoryArena& statsArena)
{
	const lib::LockGuard lock{ registry.lock };

	Uint32 arenasNum = 0u;
	for (const MemoryArenaBase* arena = registry.head; arena; arena = arena->m_nextTracked)
	{
		++arenasNum;
	}

	const lib::Span<MemoryArenaStats> stats = statsArena.AllocateSpanUninitialized<MemoryArenaStats>(arenasNum);

	Uint32 statsIdx = 0u;
	for (const MemoryArenaBase* arena = registry.head; arena; arena = arena->m_nextTracked)
	{
		stats[statsIdx++] = MemoryArenaStats
		{
			.name          = arena->m_arenaName,
			.usedBytes     = arena->m_currentAddress - arena->m_baseAddress,
			.commitedBytes = arena->m_commitedEnd - arena->m_baseAddress,
			.reservedBytes = arena->m_reservedEnd - arena->m_baseAddress
		};
	}

	return stats;
}
#endif // SPT_ENABLE_MEMORY_TRACKING


Byte* MemoryArenaBase::AllocateImpl(priv::ThreadSafeExtension& extension, Uint64 size, Uint64 alignment)
{
	SPT_CHECK(size > 0);

	const Uint64 alignMask = alignment - 1;
	SPT_CHECK((alignment & alignMask) == 0);

	std::atomic_ref<Uint64> currentAddressRef{ m_currentAddress };
	std::atomic_ref<Uint64> commitedEndRef{ m_commitedEnd };

	Uint64 expected = currentAddressRef.load();
	Uint64 allocPtr = 0u;
	Uint64 allocEnd = 0u;

	do
	{
		allocPtr = math::Utils::AlignUpPow2(expected, alignment);
		allocEnd = allocPtr + size;
	}
	while (!currentAddressRef.compare_exchange_weak(expected, allocEnd));

	if (allocEnd > commitedEndRef.load(std::memory_order_acquire))
	{
		lib::LockGuard lock{ extension.m_lock };

		const Uint64 committedEnd = commitedEndRef.load();
		if (allocEnd > committedEnd)
		{
			const Uint64 targetEnd = std::max(allocEnd, currentAddressRef.load());
			const Uint64 newCommitedEnd = math::Utils::AlignUpPow2(targetEnd, mem::GetPageSize());
			SPT_CHECK(newCommitedEnd <= m_reservedEnd);

			mem::CommitVirtualMemory(reinterpret_cast<Byte*>(committedEnd), newCommitedEnd - committedEnd);
			commitedEndRef.store(newCommitedEnd);
		}
	}

	return reinterpret_cast<Byte*>(allocPtr);
}

Byte* MemoryArenaBase::AllocateImpl(priv::NonThreadSafeExtension& extension, Uint64 size, Uint64 alignment)
{
	if (size == 0u)
	{
		return nullptr;
	}

	const Uint64 alignMask = alignment - 1;
	SPT_CHECK((alignment & alignMask) == 0);

	m_currentAddress = math::Utils::AlignUpPow2(m_currentAddress, alignment);

	Uint64 allocPtr = m_currentAddress;
	m_currentAddress += size;

	if (m_currentAddress > m_commitedEnd)
	{
		const Uint64 newCommitedEnd = math::Utils::AlignUpPow2(m_currentAddress, mem::GetPageSize());
		SPT_CHECK(newCommitedEnd <= m_reservedEnd);

		mem::CommitVirtualMemory((Byte*)m_commitedEnd, newCommitedEnd - m_commitedEnd);
		m_commitedEnd = newCommitedEnd;
	}

	return (Byte*)allocPtr;
}

void MemoryArenaBase::GrowToImpl(priv::ThreadSafeExtension& extension, Uint64 newSize)
{
	const Uint64 requestedEnd = m_baseAddress + newSize;

	if (requestedEnd > m_commitedEnd)
	{
		lib::LockGuard lock{ extension.m_lock };

		if (requestedEnd > m_commitedEnd) // another thread might have already committed required memory
		{
			const Uint64 newCommitedEnd = math::Utils::AlignUpPow2(requestedEnd, mem::GetPageSize());
			SPT_CHECK(newCommitedEnd <= m_reservedEnd);

			mem::CommitVirtualMemory((Byte*)m_commitedEnd, newCommitedEnd - m_commitedEnd);
			m_commitedEnd = newCommitedEnd;
		}
	}
}

void MemoryArenaBase::GrowToImpl(priv::NonThreadSafeExtension& extension, Uint64 newSize)
{
	const Uint64 requestedEnd = m_baseAddress + newSize;

	if (requestedEnd > m_commitedEnd)
	{
		const Uint64 newCommitedEnd = math::Utils::AlignUpPow2(requestedEnd, mem::GetPageSize());
		SPT_CHECK(newCommitedEnd <= m_reservedEnd);

		mem::CommitVirtualMemory((Byte*)m_commitedEnd, newCommitedEnd - m_commitedEnd);
		m_commitedEnd = newCommitedEnd;
	}
}

Bool MemoryArenaBase::IsLastAllocationImpl(const void* allocation, Uint64 size) const
{
	if (!allocation)
	{
		return false;
	}

	const Uint64 allocationAddress = reinterpret_cast<Uint64>(allocation);
	return allocationAddress >= m_baseAddress && allocationAddress + size == m_currentAddress;
}

void MemoryArenaBase::GrowLastAllocationImpl(priv::NonThreadSafeExtension& extension, const void* allocation, Uint64 currentSize, Uint64 newSize)
{
	SPT_CHECK(allocation);
	SPT_CHECK(newSize >= currentSize);
	SPT_CHECK(IsLastAllocationImpl(allocation, currentSize));

	const Uint64 allocationAddress = reinterpret_cast<Uint64>(allocation);
	m_currentAddress = allocationAddress + newSize;

	GrowToImpl(extension, m_currentAddress - m_baseAddress);
}

} // spt::lib
