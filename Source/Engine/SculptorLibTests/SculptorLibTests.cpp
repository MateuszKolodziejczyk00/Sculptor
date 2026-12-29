#include "gtest/gtest.h"
#include "Allocators/MemoryArena.h"
#include "Containers/DynamicArray.h"
#include "Containers/HashSet.h"
#include "Containers/PagedGenerationalPool.h"
#include "PlatformMemory.h"

#include <latch>
#include <string_view>
#include <thread>


namespace spt::lib::tests
{

using TestPool   = lib::PagedGenerationalPool<Uint32, 8u>;
using TestHandle = TestPool::Handle;

constexpr Uint32 g_elementsPerRootWord = 262'144u;


template<typename TPool>
static lib::DynamicArray<TestHandle> AddElements(TPool& pool, Uint32 elementsNum)
{
	lib::DynamicArray<TestHandle> handles;
	handles.reserve(elementsNum);

	for (Uint32 value = 0u; value < elementsNum; ++value)
	{
		handles.emplace_back(pool.Add(value));
	}

	return handles;
}


template<typename TPool>
static lib::DynamicArray<Uint32> CollectValues(const TPool& pool)
{
	lib::DynamicArray<Uint32> values;
	pool.ForEach([&values](TestHandle handle, Uint32& value) { values.emplace_back(value); });
	return values;
}


template<typename TPool>
static lib::DynamicArray<Uint32> CollectDirtyValues(TPool& pool)
{
	lib::DynamicArray<Uint32> values;
	pool.ForEachDirty([&values](TestHandle handle, Uint32& value) { values.emplace_back(value); });
	return values;
}


template<typename TPool>
static void TestAddFromManyThreads(TPool& pool, Uint32 elementsPerThreadNum)
{
	constexpr Uint32 threadsNum = 8u;

	const Uint32 elementsNum = threadsNum * elementsPerThreadNum;

	lib::DynamicArray<TestHandle> handles(elementsNum);

	std::latch startLatch(threadsNum);

	lib::DynamicArray<std::thread> threads;
	for (Uint32 threadIdx = 0u; threadIdx < threadsNum; ++threadIdx)
	{
		threads.emplace_back([&, threadIdx]
							 {
								 startLatch.arrive_and_wait();

								 const Uint32 firstValue = threadIdx * elementsPerThreadNum;
								 for (Uint32 value = firstValue; value < firstValue + elementsPerThreadNum; ++value)
								 {
									 handles[value] = pool.Add(value);
								 }
							 });
	}

	for (std::thread& thread : threads)
	{
		thread.join();
	}

	const lib::HashSet<TestHandle> uniqueHandles(handles.begin(), handles.end());
	EXPECT_EQ(uniqueHandles.size(), elementsNum);

	EXPECT_EQ(pool.GetNum(), elementsNum);
	for (Uint32 value = 0u; value < elementsNum; ++value)
	{
		EXPECT_EQ(pool.GetRef(handles[value]), value);
	}

	pool.VerifyPoolState();
}


template<typename TPool>
class PagedGenerationalPoolTest : public testing::Test
{
};

using TestedPools = testing::Types<TestPool, lib::PagedGenerationalPool<Uint32>>;
TYPED_TEST_SUITE(PagedGenerationalPoolTest, TestedPools);


TYPED_TEST(PagedGenerationalPoolTest, AddAndGet)
{
	TypeParam pool("Test Pool");

	const TestHandle first  = pool.Add(10u);
	const TestHandle second = pool.Add(20u);

	EXPECT_TRUE(first.IsValid());
	EXPECT_TRUE(second.IsValid());
	EXPECT_TRUE(first != second);
	EXPECT_EQ(pool.GetNum(), 2u);

	ASSERT_NE(pool.Get(first), nullptr);
	ASSERT_NE(pool.Get(second), nullptr);
	EXPECT_EQ(*pool.Get(first), 10u);
	EXPECT_EQ(pool.GetRef(second), 20u);
	EXPECT_EQ(pool.Get(TestHandle{}), nullptr);

	EXPECT_TRUE(pool.GetHandle(pool.Get(first)) == first);
	EXPECT_TRUE(pool.GetHandle(pool.Get(second)) == second);

	pool.GetRef(first) = 30u;
	EXPECT_EQ(*pool.Get(first), 30u);

	pool.VerifyPoolState();
}


TYPED_TEST(PagedGenerationalPoolTest, StaleHandles)
{
	TypeParam pool("Test Pool");

	const TestHandle deleted = pool.Add(10u);
	const TestHandle kept    = pool.Add(20u);

	EXPECT_TRUE(pool.Delete(deleted));
	EXPECT_EQ(pool.Get(deleted), nullptr);
	EXPECT_EQ(pool.GetNum(), 1u);
	EXPECT_FALSE(pool.Delete(deleted));
	EXPECT_EQ(pool.GetNum(), 1u);

	pool.Flush();
	EXPECT_EQ(pool.Get(deleted), nullptr);
	EXPECT_FALSE(pool.Delete(deleted));

	const TestHandle reused = pool.Add(30u);
	EXPECT_EQ(reused.idx, deleted.idx);
	EXPECT_NE(reused.generation, deleted.generation);
	EXPECT_EQ(pool.Get(deleted), nullptr);
	EXPECT_FALSE(pool.Delete(deleted));

	EXPECT_EQ(pool.GetRef(reused), 30u);
	EXPECT_EQ(pool.GetRef(kept), 20u);

	pool.VerifyPoolState();
}


TYPED_TEST(PagedGenerationalPoolTest, FlushAndReuseLowestSlots)
{
	TypeParam pool("Test Pool");

	const lib::DynamicArray<TestHandle> handles = AddElements(pool, 200u);

	const lib::DynamicArray<Uint32> deletedSlots = { 3u, 63u, 64u, 130u, 199u };
	for (auto it = deletedSlots.rbegin(); it != deletedSlots.rend(); ++it)
	{
		EXPECT_TRUE(pool.Delete(handles[*it]));
	}

	lib::DynamicArray<Uint32> flushedValues;
	const auto onFlushed = [&](TestHandle handle, Uint32& value)
	{
		EXPECT_TRUE(handle == handles[value]);
		flushedValues.emplace_back(value);
	};

	pool.Flush(onFlushed);
	EXPECT_EQ(flushedValues, deletedSlots);

	pool.Flush(onFlushed);
	EXPECT_EQ(flushedValues.size(), deletedSlots.size());

	pool.VerifyPoolState();

	for (const Uint32 slot : deletedSlots)
	{
		EXPECT_EQ(pool.Add(0u).idx, slot);
	}
	EXPECT_EQ(pool.Add(0u).idx, 200u);

	pool.VerifyPoolState();
}


TYPED_TEST(PagedGenerationalPoolTest, ForEachAcrossNodes)
{
	constexpr Uint32 elementsNum = 10'000u;

	TypeParam pool("Test Pool");

	const lib::DynamicArray<TestHandle> handles = AddElements(pool, elementsNum);

	Uint32 visitedNum = 0u;
	pool.ForEach([&](TestHandle handle, Uint32& value)
				 {
					 ASSERT_LT(visitedNum, elementsNum);
					 EXPECT_EQ(handle.idx, visitedNum);
					 EXPECT_EQ(value, visitedNum);
					 EXPECT_TRUE(handle == handles[visitedNum]);
					 ++visitedNum;
				 });
	EXPECT_EQ(visitedNum, elementsNum);
	pool.VerifyPoolState();

	lib::DynamicArray<Uint32> remainingValues;
	for (Uint32 value = 0u; value < elementsNum; ++value)
	{
		if (value % 3u == 0u)
		{
			EXPECT_TRUE(pool.Delete(handles[value]));
		}
		else
		{
			remainingValues.emplace_back(value);
		}
	}

	EXPECT_EQ(CollectValues(pool), remainingValues);

	pool.Flush();

	EXPECT_EQ(CollectValues(pool), remainingValues);
	EXPECT_EQ(pool.GetNum(), static_cast<Uint32>(remainingValues.size()));
	pool.VerifyPoolState();
}


TYPED_TEST(PagedGenerationalPoolTest, ForEachDirty)
{
	constexpr Uint32 elementsNum = 5'000u;

	TypeParam pool("Test Pool");

	const lib::DynamicArray<TestHandle> handles = AddElements(pool, elementsNum);

	EXPECT_EQ(CollectDirtyValues(pool), CollectValues(pool));
	EXPECT_EQ(CollectDirtyValues(pool), CollectValues(pool));
	pool.VerifyPoolState();

	pool.Flush();
	EXPECT_TRUE(CollectDirtyValues(pool).empty());
	pool.VerifyPoolState();

	pool.MarkAsDirty(handles[4'500u]);
	pool.MarkAsDirty(handles[3u]);
	pool.MarkAsDirty(handles[70u]);
	EXPECT_EQ(CollectDirtyValues(pool), (lib::DynamicArray<Uint32>{ 3u, 70u, 4'500u }));
	pool.VerifyPoolState();

	pool.Flush();
	EXPECT_TRUE(CollectDirtyValues(pool).empty());
	pool.VerifyPoolState();
}


TYPED_TEST(PagedGenerationalPoolTest, ForEachDirtySkipsDeletedElements)
{
	TypeParam pool("Test Pool");

	const lib::DynamicArray<TestHandle> handles = AddElements(pool, 5'000u);
	pool.Flush();

	pool.MarkAsDirty(handles[3u]);
	pool.MarkAsDirty(handles[4u]);
	pool.MarkAsDirty(handles[4'500u]);
	pool.Delete(handles[3u]);
	pool.Delete(handles[4'500u]);
	EXPECT_EQ(CollectDirtyValues(pool), lib::DynamicArray<Uint32>{ 4u });

	pool.Flush();
	pool.VerifyPoolState();

	pool.MarkAsDirty(handles[3u]);
	EXPECT_TRUE(CollectDirtyValues(pool).empty());

	pool.Add(10u);
	EXPECT_EQ(CollectDirtyValues(pool), lib::DynamicArray<Uint32>{ 10u });
	pool.VerifyPoolState();
}


TYPED_TEST(PagedGenerationalPoolTest, ClearRemovesDirtyFlags)
{
	constexpr Uint32 elementsNum = 5'000u;

	TypeParam pool("Test Pool");

	AddElements(pool, elementsNum);

	pool.Clear();
	EXPECT_TRUE(CollectDirtyValues(pool).empty());
	pool.VerifyPoolState();

	pool.Add(elementsNum);
	EXPECT_EQ(CollectDirtyValues(pool), lib::DynamicArray<Uint32>{ elementsNum });
	pool.VerifyPoolState();
}


struct LifetimeCounters
{
	Uint32 constructed = 0u;
	Uint32 destroyed   = 0u;
};


struct CountedElement
{
	explicit CountedElement(LifetimeCounters& inCounters)
		: counters(inCounters)
	{
		++counters.constructed;
	}

	CountedElement(const CountedElement&) = delete;
	CountedElement& operator=(const CountedElement&) = delete;

	~CountedElement()
	{
		++counters.destroyed;
	}

	LifetimeCounters& counters;
};


TEST(PagedGenerationalPoolLifetimeTest, ElementsLifetime)
{
	constexpr Uint32 elementsNum = 5'000u;

	LifetimeCounters counters;

	{
		lib::PagedGenerationalPool<CountedElement> pool("Test Pool");

		lib::DynamicArray<lib::PagedGenerationalPool<CountedElement>::Handle> handles;
		for (Uint32 i = 0u; i < elementsNum; ++i)
		{
			handles.emplace_back(pool.Add(counters));
		}
		EXPECT_EQ(counters.constructed, elementsNum);
		EXPECT_EQ(counters.destroyed, 0u);

		for (Uint32 i = 0u; i < 100u; ++i)
		{
			pool.Delete(handles[i]);
		}
		EXPECT_EQ(counters.destroyed, 0u);

		pool.Flush();
		EXPECT_EQ(counters.destroyed, 100u);

		// Left pending, so the pool is destroyed with an unflushed element
		pool.Delete(handles[100u]);
	}

	EXPECT_EQ(counters.constructed, elementsNum);
	EXPECT_EQ(counters.destroyed, elementsNum);
}


TYPED_TEST(PagedGenerationalPoolTest, FillWholeReserve)
{
	constexpr Uint32 reservedNum = 8'192u;

	TypeParam pool("Test Pool", 128u, reservedNum);

	const lib::DynamicArray<TestHandle> handles = AddElements(pool, reservedNum);

	EXPECT_EQ(pool.GetNum(), reservedNum);
	for (Uint32 value = 0u; value < reservedNum; ++value)
	{
		EXPECT_EQ(handles[value].idx, value);
		EXPECT_EQ(pool.GetRef(handles[value]), value);
	}

	pool.VerifyPoolState();
}


TYPED_TEST(PagedGenerationalPoolTest, RefillWholeRootWord)
{
	constexpr Uint32 reservedNum = g_elementsPerRootWord;

	TypeParam pool("Test Pool", 128u, reservedNum);

	const lib::DynamicArray<TestHandle> handles = AddElements(pool, reservedNum);
	EXPECT_EQ(pool.GetNum(), reservedNum);
	pool.VerifyPoolState();

	for (const TestHandle handle : handles)
	{
		EXPECT_TRUE(pool.Delete(handle));
	}
	pool.Flush();
	EXPECT_EQ(pool.GetNum(), 0u);
	pool.VerifyPoolState();

	const lib::DynamicArray<TestHandle> newHandles = AddElements(pool, reservedNum);
	EXPECT_EQ(pool.GetNum(), reservedNum);
	for (Uint32 value = 0u; value < reservedNum; ++value)
	{
		EXPECT_EQ(newHandles[value].idx, value);
		EXPECT_EQ(pool.GetRef(newHandles[value]), value);
		EXPECT_EQ(pool.Get(handles[value]), nullptr);
	}
	pool.VerifyPoolState();
}


TYPED_TEST(PagedGenerationalPoolTest, AddFromManyThreads)
{
	TypeParam pool("Test Pool");

	TestAddFromManyThreads(pool, 5'000u);
}


TEST(PagedGenerationalPoolRootWordsTest, AddAndDeleteAcrossRootWords)
{
	constexpr Uint32 elementsNum = 500'000u;

	TestPool pool("Test Pool", 128u, 2u * g_elementsPerRootWord);

	const lib::DynamicArray<TestHandle> handles = AddElements(pool, elementsNum);

	Uint32 visitedNum = 0u;
	pool.ForEach([&](TestHandle handle, Uint32& value)
				 {
					 ASSERT_LT(visitedNum, elementsNum);
					 EXPECT_EQ(handle.idx, visitedNum);
					 EXPECT_EQ(value, visitedNum);
					 EXPECT_TRUE(handle == handles[visitedNum]);
					 ++visitedNum;
				 });
	EXPECT_EQ(visitedNum, elementsNum);
	pool.VerifyPoolState();

	const lib::DynamicArray<Uint32> deletedSlots = { g_elementsPerRootWord - 65u, g_elementsPerRootWord - 1u, g_elementsPerRootWord, g_elementsPerRootWord + 64u };
	for (auto it = deletedSlots.rbegin(); it != deletedSlots.rend(); ++it)
	{
		EXPECT_TRUE(pool.Delete(handles[*it]));
	}

	lib::DynamicArray<Uint32> flushedValues;
	pool.Flush([&flushedValues](TestHandle handle, Uint32& value) { flushedValues.emplace_back(value); });
	EXPECT_EQ(flushedValues, deletedSlots);
	EXPECT_EQ(pool.GetNum(), elementsNum - static_cast<Uint32>(deletedSlots.size()));
	pool.VerifyPoolState();

	for (const Uint32 slot : deletedSlots)
	{
		EXPECT_EQ(pool.Add(0u).idx, slot);
	}
	EXPECT_EQ(pool.Add(0u).idx, elementsNum);
	pool.VerifyPoolState();
}


TEST(PagedGenerationalPoolRootWordsTest, MarkAsDirtyInDifferentRootWords)
{
	TestPool pool("Test Pool", 128u, 2u * g_elementsPerRootWord);

	const lib::DynamicArray<TestHandle> handles = AddElements(pool, g_elementsPerRootWord + 10'000u);
	EXPECT_EQ(CollectDirtyValues(pool), CollectValues(pool));

	pool.Flush();
	EXPECT_TRUE(CollectDirtyValues(pool).empty());

	const lib::DynamicArray<Uint32> dirtySlots = { 3u, g_elementsPerRootWord - 1u, g_elementsPerRootWord, g_elementsPerRootWord + 5'000u };
	for (const Uint32 slot : dirtySlots)
	{
		pool.MarkAsDirty(handles[slot]);
	}
	EXPECT_EQ(CollectDirtyValues(pool), dirtySlots);
	pool.VerifyPoolState();

	pool.Flush();
	EXPECT_TRUE(CollectDirtyValues(pool).empty());
	pool.VerifyPoolState();
}


TEST(PagedGenerationalPoolRootWordsTest, RefillAllRootWordsAfterClear)
{
	constexpr Uint32 reservedNum = 8u * g_elementsPerRootWord;

	TestPool pool("Test Pool", 128u, reservedNum);

	for (Uint32 fillIdx = 0u; fillIdx < 2u; ++fillIdx)
	{
		const lib::DynamicArray<TestHandle> handles = AddElements(pool, reservedNum);

		EXPECT_EQ(pool.GetNum(), reservedNum);
		for (Uint32 value = 0u; value < reservedNum; ++value)
		{
			EXPECT_EQ(handles[value].idx, value);
			EXPECT_EQ(pool.GetRef(handles[value]), value);
		}
		pool.VerifyPoolState();

		pool.Clear();
		EXPECT_EQ(pool.GetNum(), 0u);
		EXPECT_TRUE(CollectValues(pool).empty());
		EXPECT_TRUE(CollectDirtyValues(pool).empty());
		pool.VerifyPoolState();
	}
}


TEST(PagedGenerationalPoolRootWordsTest, AddFromManyThreadsAcrossRootWords)
{
	TestPool pool("Test Pool", 128u, 2u * g_elementsPerRootWord);

	TestAddFromManyThreads(pool, 37'500u);
}


#if SPT_ENABLE_MEMORY_TRACKING
static MemoryArenaStats FindArenaStats(std::string_view name)
{
	lib::MemoryArena statsArena("Stats Arena", 0u, 1024u * 1024u);
	const lib::Span<MemoryArenaStats> stats = MemoryArenaBase::CollectStats(GetMemoryArenasRegistry(), statsArena);

	const auto found = std::find_if(stats.begin(), stats.end(), [name](const MemoryArenaStats& arena) { return arena.name == name; });
	return found != stats.end() ? *found : MemoryArenaStats{};
}


TEST(MemoryArenasRegistryTest, TracksOwningArenas)
{
	const Uint64 pageSize = mem::GetPageSize();

	{
		lib::MemoryArena           arena("Tracked Arena", pageSize + 1u, 8u * pageSize - 1u);
		lib::ThreadSafeMemoryArena threadSafeArena("Tracked Thread Safe Arena", 1u, 4u * pageSize);

		const MemoryArenaStats arenaStats = FindArenaStats("Tracked Arena");
		ASSERT_NE(arenaStats.name, nullptr);
		EXPECT_EQ(arenaStats.usedBytes, 0u);
		EXPECT_EQ(arenaStats.commitedBytes, 2u * pageSize);
		EXPECT_EQ(arenaStats.reservedBytes, 8u * pageSize);

		const MemoryArenaStats threadSafeStats = FindArenaStats("Tracked Thread Safe Arena");
		ASSERT_NE(threadSafeStats.name, nullptr);
		EXPECT_EQ(threadSafeStats.usedBytes, 0u);
		EXPECT_EQ(threadSafeStats.commitedBytes, pageSize);
		EXPECT_EQ(threadSafeStats.reservedBytes, 4u * pageSize);

		arena.Allocate(3u * pageSize);
		threadSafeArena.Allocate(2u * pageSize);

		const MemoryArenaStats grownStats = FindArenaStats("Tracked Arena");
		EXPECT_EQ(grownStats.usedBytes, 3u * pageSize);
		EXPECT_EQ(grownStats.commitedBytes, 3u * pageSize);

		const MemoryArenaStats grownThreadSafeStats = FindArenaStats("Tracked Thread Safe Arena");
		EXPECT_EQ(grownThreadSafeStats.usedBytes, 2u * pageSize);
		EXPECT_EQ(grownThreadSafeStats.commitedBytes, 2u * pageSize);

		const lib::MemoryArena subArena = arena.CreateSubArena("Tracked Sub Arena", pageSize);
		EXPECT_EQ(FindArenaStats("Tracked Sub Arena").name, nullptr);
	}

	EXPECT_EQ(FindArenaStats("Tracked Arena").name, nullptr);
	EXPECT_EQ(FindArenaStats("Tracked Thread Safe Arena").name, nullptr);
}
#endif // SPT_ENABLE_MEMORY_TRACKING

} // spt::lib::tests


int main(int argc, char** argv)
{
	testing::InitGoogleTest(&argc, argv);

	return RUN_ALL_TESTS();
}
