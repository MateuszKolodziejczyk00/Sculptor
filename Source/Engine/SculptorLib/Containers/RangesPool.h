#pragma once

#include "SculptorCoreTypes.h"

#include "Allocators/MemoryArena.h"
#include "Containers/Span.h"
#include "Containers/StaticArray.h"
#include "Math/MathUtils.h"
#include "Utility/Threading/Spinlock.h"
#include "Utility/Threading/ThreadUtils.h"

#include <bit>
#include <memory>
#include <numeric>


namespace spt::lib
{

template<typename TTag>
struct RangesPoolHandle
{
	Uint32 offset = idxNone<Uint32>;

	Bool IsValid() const
	{
		return offset != idxNone<Uint32>;
	}

	std::strong_ordering operator<=>(const RangesPoolHandle& other) const = default;
};


struct EmptyRangeHeader {};


// Thread safe pool of contiguous ranges of elements. Elements never move
template<typename TType, typename THeader = EmptyRangeHeader>
class RangesPool
{
	struct BlockHeader
	{
		Uint32 elementsNum = 0u;
		// MSVC ignores the standard [[no_unique_address]]
		[[msvc::no_unique_address]] THeader userHeader{};
	};

	struct FreeBlock
	{
		Uint32 nextFreeOffset = idxNone<Uint32>;
	};

	SPT_STATIC_CHECK(sizeof(FreeBlock) <= sizeof(BlockHeader));

	struct SPT_ALIGNAS_CACHE_LINE FreeList
	{
		lib::Spinlock lock;
		Uint32        firstFreeOffset = idxNone<Uint32>;
	};

	static constexpr Uint32 s_exactSizeClassesNum = 16u;
	static constexpr Uint32 s_maxRangeSize        = 1u << 31u;

	static constexpr Uint32 GetSizeClass(Uint32 elementsNum)
	{
		if (elementsNum <= s_exactSizeClassesNum)
		{
			return elementsNum - 1u;
		}

		constexpr Uint32 exactSizesBits = std::bit_width(s_exactSizeClassesNum);
		return s_exactSizeClassesNum + std::bit_width(elementsNum - 1u) - exactSizesBits;
	}

	static constexpr Uint32 GetSizeClassCapacity(Uint32 sizeClass)
	{
		if (sizeClass < s_exactSizeClassesNum)
		{
			return sizeClass + 1u;
		}

		return (2u * s_exactSizeClassesNum) << (sizeClass - s_exactSizeClassesNum);
	}

	static constexpr Uint32 s_sizeClassesNum = GetSizeClass(s_maxRangeSize) + 1u;

	SPT_STATIC_CHECK(GetSizeClassCapacity(s_sizeClassesNum - 1u) == s_maxRangeSize);

	static constexpr Uint64 s_headerElementsNum = math::Utils::DivideCeil<Uint64>(sizeof(BlockHeader), sizeof(TType));

	// Block header ends where the elements start, so this offset alignment also aligns the header
	static constexpr Uint64 s_offsetAlignment = alignof(BlockHeader) / std::gcd(sizeof(TType), alignof(BlockHeader));

public:

	using Handle = RangesPoolHandle<RangesPool>;

	RangesPool(const char* name, Uint64 committedBytes, Uint64 reservedBytes, Uint32 maxElementsNumInRange)
		: m_arena(name, committedBytes, reservedBytes)
		, m_maxElementsNumInRange(maxElementsNumInRange)
	{
		SPT_CHECK(committedBytes >= sizeof(TType));
		SPT_CHECK(reservedBytes / sizeof(TType) < idxNone<Uint32>);
		SPT_CHECK(maxElementsNumInRange > 0u);
		SPT_CHECK(maxElementsNumInRange <= s_maxRangeSize);

		m_elements = m_arena.AllocateSpanUninitialized<TType>(committedBytes / sizeof(TType)).data();
	}

	RangesPool(const RangesPool&) = delete;
	RangesPool& operator=(const RangesPool&) = delete;

	~RangesPool()
	{
		SPT_CHECK_MSG(GetAllocatedBlocksNum() == 0u, "Pool destroyed with {} allocated blocks", GetAllocatedBlocksNum());
	}

	Handle Allocate(Uint32 elementsNum)
	{
		SPT_CHECK(elementsNum > 0u);
		SPT_CHECK(elementsNum <= m_maxElementsNumInRange);

		const Uint32 sizeClass = GetSizeClass(elementsNum);

		Handle handle = PopFreeBlock(sizeClass);
		if (!handle.IsValid())
		{
			handle = AllocateNewBlock(sizeClass);
		}

		new (GetBlockAddress(handle)) BlockHeader{ .elementsNum = elementsNum };
		std::uninitialized_value_construct_n(m_elements + handle.offset, elementsNum);

		m_allocatedBlocksNum.fetch_add(1u);

		return handle;
	}

	void Free(Handle handle)
	{
		BlockHeader& header = GetBlockHeader(handle);
		const Uint32 sizeClass = GetSizeClass(header.elementsNum);

		std::destroy_n(m_elements + handle.offset, header.elementsNum);
		std::destroy_at(&header);

		m_allocatedBlocksNum.fetch_sub(1u);

		FreeList& freeList = m_freeLists[sizeClass];

		const lib::LockGuard lock(freeList.lock);
		new (GetBlockAddress(handle)) FreeBlock{ .nextFreeOffset = freeList.firstFreeOffset };
		freeList.firstFreeOffset = handle.offset;
	}

	lib::Span<TType> Get(Handle handle) const
	{
		return lib::Span<TType>(m_elements + handle.offset, GetBlockHeader(handle).elementsNum);
	}

	THeader& GetHeader(Handle handle) const
	{
		return GetBlockHeader(handle).userHeader;
	}

	// End of the used memory, includes headers and free blocks
	Uint32 GetUsedElementsNum() const
	{
		return m_usedElementsNum.load();
	}

	Uint32 GetAllocatedBlocksNum() const
	{
		return m_allocatedBlocksNum.load();
	}

private:

	void* GetBlockAddress(Handle handle) const
	{
		SPT_CHECK(handle.IsValid());
		return reinterpret_cast<Byte*>(m_elements + handle.offset) - sizeof(BlockHeader);
	}

	BlockHeader& GetBlockHeader(Handle handle) const
	{
		return *static_cast<BlockHeader*>(GetBlockAddress(handle));
	}

	Handle PopFreeBlock(Uint32 sizeClass)
	{
		FreeList& freeList = m_freeLists[sizeClass];

		const lib::LockGuard lock(freeList.lock);

		const Handle handle{ .offset = freeList.firstFreeOffset };
		if (handle.IsValid())
		{
			freeList.firstFreeOffset = static_cast<const FreeBlock*>(GetBlockAddress(handle))->nextFreeOffset;
		}

		return handle;
	}

	Handle AllocateNewBlock(Uint32 sizeClass)
	{
		const lib::LockGuard lock(m_usedMemoryLock);

		const Uint64 offset = math::Utils::AlignUpPow2<Uint64>(m_usedElementsNum.load() + s_headerElementsNum, s_offsetAlignment);
		const Uint64 newUsedElementsNum = offset + GetSizeClassCapacity(sizeClass);
		SPT_CHECK(newUsedElementsNum < idxNone<Uint32>);

		m_arena.GrowTo(newUsedElementsNum * sizeof(TType));
		m_usedElementsNum.store(static_cast<Uint32>(newUsedElementsNum));

		return Handle{ .offset = static_cast<Uint32>(offset) };
	}

	lib::StaticArray<FreeList, s_sizeClassesNum> m_freeLists;

	lib::Spinlock       m_usedMemoryLock;
	lib::MemoryArena    m_arena;
	std::atomic<Uint32> m_usedElementsNum = 0u;

	std::atomic<Uint32> m_allocatedBlocksNum = 0u;

	TType* m_elements = nullptr;
	Uint32 m_maxElementsNumInRange = 0u;
};

} // spt::lib
