#include "gtest/gtest.h"
#include "Containers/DynamicArray.h"
#include "Containers/RangesPool.h"

#include <latch>
#include <random>
#include <thread>


namespace spt::lib::tests
{

constexpr Uint64 g_committedBytes = 4u * 1024u;
constexpr Uint64 g_reservedBytes  = 64u * 1024u * 1024u;
constexpr Uint32 g_maxRangeSize   = 1'000u;


struct SeedHeader
{
	Uint32 seed = 0u;
};


struct alignas(16) OverAlignedHeader
{
	Uint32 seed = 0u;
};


struct Element12B
{
	Element12B() = default;
	explicit Element12B(Uint32 value) : values{ value, value + 1u, value + 2u } {}

	Bool operator==(const Element12B& other) const = default;

	Uint32 values[3] = {};
};


template<typename TPool>
static void WritePattern(TPool& pool, typename TPool::Handle handle, Uint32 seed)
{
	using ElementType = typename decltype(pool.Get(handle))::element_type;

	pool.GetHeader(handle).seed = seed;
	for (ElementType& element : pool.Get(handle))
	{
		element = ElementType(seed++);
	}
}


template<typename TPool>
static Bool IsPatternValid(const TPool& pool, typename TPool::Handle handle)
{
	using ElementType = typename decltype(pool.Get(handle))::element_type;

	Uint32 seed = pool.GetHeader(handle).seed;
	for (const ElementType& element : pool.Get(handle))
	{
		if (element != ElementType(seed++))
		{
			return false;
		}
	}

	return true;
}


template<typename TPool>
class RangesPoolLayoutTest : public testing::Test
{
};

using LayoutTestedPools = testing::Types<lib::RangesPool<Uint8, SeedHeader>,
										 lib::RangesPool<Uint16, SeedHeader>,
										 lib::RangesPool<Uint64, SeedHeader>,
										 lib::RangesPool<Element12B, SeedHeader>,
										 lib::RangesPool<Uint16, OverAlignedHeader>,
										 lib::RangesPool<Element12B, OverAlignedHeader>>;
TYPED_TEST_SUITE(RangesPoolLayoutTest, LayoutTestedPools);


TYPED_TEST(RangesPoolLayoutTest, PatternsInManySizes)
{
	TypeParam pool("Test Pool", g_committedBytes, g_reservedBytes, g_maxRangeSize);

	using HeaderType = std::remove_reference_t<decltype(pool.GetHeader({}))>;

	lib::DynamicArray<typename TypeParam::Handle> handles;
	for (Uint32 size = 1u; size <= g_maxRangeSize; ++size)
	{
		const typename TypeParam::Handle handle = handles.emplace_back(pool.Allocate(size));
		EXPECT_EQ(pool.Get(handle).size(), size);
		EXPECT_EQ(reinterpret_cast<Uint64>(&pool.GetHeader(handle)) % alignof(HeaderType), 0u);

		WritePattern(pool, handle, size * 7u);
	}
	EXPECT_EQ(pool.GetAllocatedBlocksNum(), g_maxRangeSize);

	for (Uint32 size = 1u; size <= g_maxRangeSize; ++size)
	{
		const typename TypeParam::Handle handle = handles[size - 1u];
		EXPECT_EQ(pool.Get(handle).size(), size);
		EXPECT_EQ(pool.GetHeader(handle).seed, size * 7u);
		EXPECT_TRUE(IsPatternValid(pool, handle));

		pool.Free(handle);
	}
	EXPECT_EQ(pool.GetAllocatedBlocksNum(), 0u);
}


TEST(RangesPoolTest, FreedBlockIsReusedOnlyByItsClass)
{
	using Pool = lib::RangesPool<Uint16>;
	Pool pool("Test Pool", g_committedBytes, g_reservedBytes, g_maxRangeSize);

	const auto testReuse = [&pool](Uint32 freedSize, Uint32 sameClassSize, std::initializer_list<Uint32> otherClassesSizes)
	{
		const Pool::Handle freedHandle = pool.Allocate(freedSize);
		pool.Free(freedHandle);

		for (Uint32 size : otherClassesSizes)
		{
			const Uint32 prevUsedElementsNum = pool.GetUsedElementsNum();
			const Pool::Handle handle = pool.Allocate(size);
			EXPECT_GE(handle.offset, prevUsedElementsNum);
			pool.Free(handle);
		}

		const Uint32 prevUsedElementsNum = pool.GetUsedElementsNum();
		const Pool::Handle handle = pool.Allocate(sameClassSize);
		EXPECT_EQ(handle, freedHandle);
		EXPECT_EQ(pool.Get(handle).size(), sameClassSize);
		EXPECT_EQ(pool.GetUsedElementsNum(), prevUsedElementsNum);
		pool.Free(handle);
	};

	testReuse(3u, 3u, { 2u, 4u });
	testReuse(20u, 32u, { 16u, 33u });
	testReuse(128u, 65u, { 129u });
}


TEST(RangesPoolTest, AllFreedBlocksAreReused)
{
	constexpr Uint32 blocksNum = 1'000u;

	lib::RangesPool<Uint16> pool("Test Pool", g_committedBytes, g_reservedBytes, g_maxRangeSize);

	lib::DynamicArray<lib::RangesPool<Uint16>::Handle> handles(blocksNum);

	Uint32 usedElementsNum = 0u;
	for (Uint32 iteration = 0u; iteration < 3u; ++iteration)
	{
		for (lib::RangesPool<Uint16>::Handle& handle : handles)
		{
			handle = pool.Allocate(5u);
		}

		if (iteration == 0u)
		{
			usedElementsNum = pool.GetUsedElementsNum();
		}
		EXPECT_EQ(pool.GetUsedElementsNum(), usedElementsNum);

		for (lib::RangesPool<Uint16>::Handle handle : handles)
		{
			// Must not leak to the next allocation, elements are value initialized
			EXPECT_EQ(pool.Get(handle)[4], 0u);
			pool.Get(handle)[4] = 1u;
			pool.Free(handle);
		}
	}
}


struct LifetimeTrackedElement
{
	LifetimeTrackedElement()  { ++s_constructed; }
	~LifetimeTrackedElement() { ++s_destroyed; }

	LifetimeTrackedElement(const LifetimeTrackedElement&) = delete;
	LifetimeTrackedElement& operator=(const LifetimeTrackedElement&) = delete;

	static inline Uint32 s_constructed = 0u;
	static inline Uint32 s_destroyed   = 0u;
};


struct LifetimeTrackedHeader : LifetimeTrackedElement
{
	std::atomic<Uint32> refCount = 1u;
};


TEST(RangesPoolTest, HeaderAndElementsLifetime)
{
	lib::RangesPool<LifetimeTrackedElement, LifetimeTrackedHeader> pool("Test Pool", g_committedBytes, g_reservedBytes, g_maxRangeSize);

	const auto handleA = pool.Allocate(3u);
	const auto handleB = pool.Allocate(20u);
	EXPECT_EQ(LifetimeTrackedElement::s_constructed, 25u);
	EXPECT_EQ(LifetimeTrackedElement::s_destroyed, 0u);

	pool.GetHeader(handleA).refCount += 4u;
	EXPECT_EQ(pool.GetHeader(handleB).refCount, 1u);

	pool.Free(handleB);
	EXPECT_EQ(LifetimeTrackedElement::s_destroyed, 21u);
	EXPECT_EQ(pool.GetHeader(handleA).refCount, 5u);

	pool.Free(handleA);
	EXPECT_EQ(LifetimeTrackedElement::s_destroyed, 25u);

	const auto reusedHandle = pool.Allocate(3u);
	EXPECT_EQ(reusedHandle, handleA);
	EXPECT_EQ(pool.GetHeader(reusedHandle).refCount, 1u);

	pool.Free(reusedHandle);
	EXPECT_EQ(LifetimeTrackedElement::s_constructed, 29u);
	EXPECT_EQ(LifetimeTrackedElement::s_destroyed, 29u);
}


TEST(RangesPoolTest, GrowthPastCommittedSize)
{
	constexpr Uint32 blocksNum = 100'000u;

	using Pool = lib::RangesPool<Uint32, SeedHeader>;
	Pool pool("Test Pool", g_committedBytes, g_reservedBytes, g_maxRangeSize);

	lib::DynamicArray<Pool::Handle> handles;

	const Pool::Handle firstHandle = handles.emplace_back(pool.Allocate(8u));
	const Uint32* firstElements = pool.Get(firstHandle).data();
	WritePattern(pool, firstHandle, 0u);

	for (Uint32 blockIdx = 1u; blockIdx < blocksNum; ++blockIdx)
	{
		const Pool::Handle handle = handles.emplace_back(pool.Allocate(8u));
		WritePattern(pool, handle, blockIdx);
	}

	EXPECT_GT(pool.GetUsedElementsNum() * sizeof(Uint32), g_committedBytes);
	EXPECT_EQ(pool.Get(firstHandle).data(), firstElements);

	for (Pool::Handle handle : handles)
	{
		EXPECT_TRUE(IsPatternValid(pool, handle));
		pool.Free(handle);
	}
}


TEST(RangesPoolTest, AllocateAndFreeFromManyThreads)
{
	constexpr Uint32 threadsNum           = 8u;
	constexpr Uint32 allocationsPerThread = 200'000u;
	constexpr Uint32 sharedSlotsNum       = 512u;

	using Pool = lib::RangesPool<Uint16, SeedHeader>;
	Pool pool("Test Pool", g_committedBytes, g_reservedBytes, g_maxRangeSize);

	// Blocks are exchanged through the slots, so most of them are freed by a different thread
	lib::DynamicArray<std::atomic<Pool::Handle>> sharedSlots(sharedSlotsNum);

	std::atomic<Uint32> corruptedBlocksNum = 0u;

	const auto verifyAndFree = [&](Pool::Handle handle)
	{
		if (!IsPatternValid(pool, handle))
		{
			++corruptedBlocksNum;
		}
		pool.Free(handle);
	};

	std::latch startLatch(threadsNum);

	lib::DynamicArray<std::thread> threads;
	for (Uint32 threadIdx = 0u; threadIdx < threadsNum; ++threadIdx)
	{
		threads.emplace_back([&, threadIdx]
							 {
								 std::mt19937 random(threadIdx);
								 startLatch.arrive_and_wait();

								 for (Uint32 i = 0u; i < allocationsPerThread; ++i)
								 {
									 const Uint32 size = 1u + (random() % 40u);
									 const Pool::Handle handle = pool.Allocate(size);
									 WritePattern(pool, handle, random());

									 const Pool::Handle prevHandle = sharedSlots[random() % sharedSlotsNum].exchange(handle);
									 if (prevHandle.IsValid())
									 {
										 verifyAndFree(prevHandle);
									 }
								 }
							 });
	}

	for (std::thread& thread : threads)
	{
		thread.join();
	}

	for (const std::atomic<Pool::Handle>& slot : sharedSlots)
	{
		const Pool::Handle handle = slot.load();
		if (handle.IsValid())
		{
			verifyAndFree(handle);
		}
	}

	EXPECT_EQ(corruptedBlocksNum, 0u);
	EXPECT_EQ(pool.GetAllocatedBlocksNum(), 0u);
}

} // spt::lib::tests
