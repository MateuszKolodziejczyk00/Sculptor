#pragma once

#include "SculptorCoreTypes.h"

#include "Allocators/MemoryArena.h"
#include "Containers/Span.h"
#include "Utility/Threading/Spinlock.h"
#include "Utility/Threading/ThreadUtils.h"
#include "Math/MathUtils.h"


namespace spt::lib
{

template<typename TTag>
struct PagedGenerationalPoolHandle
{
	Uint32 idx = 0xFFFFFFFFu;
	Uint16 generation  = 0u;

	Bool IsValid() const
	{
		return idx != 0xFFFFFFFFu;
	}

	std::strong_ordering operator<=>(const PagedGenerationalPoolHandle& other) const = default;
};


struct PoolStatistcs
{
	Uint32 numInstances      = 0u;
	Uint32 numPendingDeletes = 0u;
	Uint32 numFreeInstances  = 0u;
};


// Each root word adds 262 144 elements to the max capacity
template<typename TType, Uint32 rootWordsNum = 1u>
class PagedGenerationalPool
{
	SPT_STATIC_CHECK(rootWordsNum >= 1u);

	struct Page
	{
		std::atomic<Uint64>          isOccpuedied    = 0u;
		std::atomic<Uint64>          isPendingDelete = 0u;
		std::atomic<Uint64>          isDirty         = 0u;
		lib::StaticArray<Uint16, 64> generation      = { 0u };

		using InstancesArray = lib::StaticArray<lib::TypeStorage<TType>, 64>;

		SPT_ALIGNAS_CACHE_LINE InstancesArray instances;
	};

	struct HierarchyNode
	{
		Uint64 isAnyOccupied      = 0ull;
		Uint64 isAnyFree          = ~0ull;
		Uint64 isAnyDirty         = 0ull;
		Uint64 isAnyPendingDelete = 0ull;
		lib::Spinlock lock;
	};

	struct RootMask
	{
		void Set(Uint64 nodeIdx)
		{
			words[nodeIdx / 64u].fetch_or(1ull << (nodeIdx % 64u));
		}

		void Unset(Uint64 nodeIdx)
		{
			words[nodeIdx / 64u].fetch_and(~(1ull << (nodeIdx % 64u)));
		}

		Bool IsSet(Uint64 nodeIdx) const
		{
			return (words[nodeIdx / 64u].load() & (1ull << (nodeIdx % 64u))) != 0ull;
		}

		lib::StaticArray<std::atomic<Uint64>, rootWordsNum> words = {};
	};

	static constexpr Uint32 s_elementsPerNode = 64u * 64u;
	static constexpr Uint64 s_maxElementsNum  = static_cast<Uint64>(rootWordsNum) * 64u * s_elementsPerNode;

	SPT_STATIC_CHECK_MSG(s_maxElementsNum < 0xFFFFFFFFu, "Element indices must be lower than the invalid handle index");

public:

	using Handle = PagedGenerationalPoolHandle<TType>;

	PagedGenerationalPool(const char* memoryArenaName, Uint32 commitedNumElements = 128u, Uint32 reservedNumElements = 128u * 1024u)
		: m_pagesArena("Paged Arena", ComputeArenaSize(commitedNumElements, reservedNumElements), ComputeArenaSize(reservedNumElements, reservedNumElements))
	{
		SPT_CHECK(reservedNumElements > 0u);
		SPT_CHECK(reservedNumElements % s_elementsPerNode == 0u);
		SPT_CHECK(reservedNumElements <= s_maxElementsNum);
		SPT_CHECK(commitedNumElements <= reservedNumElements);

		// Nodes must be the first allocation, growth of the pages is computed from their address
		m_hierarchyNodes = m_pagesArena.AllocateSpan<HierarchyNode>(reservedNumElements / s_elementsPerNode);

		const Uint64 initialNumPages = math::Utils::DivideCeil(commitedNumElements, 64u);

		m_pages = m_pagesArena.AllocateSpan<Page>(initialNumPages).data();

		m_numPages            = initialNumPages;
		m_numInitializedPages = initialNumPages;

		MarkAllNodesAsFree();
	}

	~PagedGenerationalPool()
	{
		Clear();
	}

	Uint32 GetNum() const
	{
		return m_numOccupied.load();
	}

	Uint64 GetNumPages() const
	{
		return m_numPages.load();
	}

	// Indices of all handles are lower
	Uint32 GetNumSlots() const
	{
		return static_cast<Uint32>(m_numPages.load() * 64u);
	}

	template<typename... TArgs>
	Handle Add(TArgs&&... args)
	{
		while (true)
		{
			// Must start from the first word: a node can be used only after pages of all previous nodes are constructed
			Uint64 rootWordIdx   = 0u;
			Uint64 rootIsAnyFree = m_rootIsAnyFree.words[rootWordIdx].load();
			while (rootIsAnyFree == 0ull)
			{
				++rootWordIdx;
				SPT_CHECK_MSG(rootWordIdx < GetUsedRootWordsNum(), "Pool is full, capacity: {} elements", m_hierarchyNodes.size() * s_elementsPerNode);

				rootIsAnyFree = m_rootIsAnyFree.words[rootWordIdx].load();
			}

			const Uint64 firstFreeNodeIdx = (rootWordIdx * 64u) + math::Utils::LowestSetBitIdx(rootIsAnyFree);

			HierarchyNode& node = m_hierarchyNodes[firstFreeNodeIdx];

			{
				lib::LockGuard lock(node.lock);

				const Uint64 nodeIsAnyFree = node.isAnyFree;
				if (nodeIsAnyFree == 0ull)
				{
					continue;
				}

				const Uint64 firstFreePageIdxInNode = math::Utils::LowestSetBitIdx(nodeIsAnyFree);
				const Uint64 pageIdx = (firstFreeNodeIdx * 64u) + firstFreePageIdxInNode;
				if (pageIdx >= m_numPages)
				{
					const Uint64 pagesOffset = reinterpret_cast<Uint64>(m_pages) - reinterpret_cast<Uint64>(m_hierarchyNodes.data());
					m_pagesArena.GrowTo(pagesOffset + (pageIdx + 1u) * sizeof(Page));

					Uint64 prevNumPages = m_numPages.load();
					while (prevNumPages < (pageIdx + 1u))
					{
						m_numPages.compare_exchange_weak(prevNumPages, pageIdx + 1u);
					}

					// This doesn't have race condition because of node lock above. only threads that allocate 2 different nodes can get here, and then correct initialization will be ensured by m_numInitializedPages atomic variable.
					Uint64 prevNumInitializedPages = m_numInitializedPages.load();
					while (prevNumInitializedPages < (pageIdx + 1u))
					{
						if (m_numInitializedPages.compare_exchange_weak(prevNumInitializedPages, pageIdx + 1u))
						{
							for (Uint64 i = prevNumInitializedPages; i < (pageIdx + 1u); ++i)
							{
								new (&m_pages[i]) Page();
							}
						}
					}
				}

				Page& page = m_pages[pageIdx];

				Uint64 pagePrevIsOccupied = page.isOccpuedied.load();

				const Uint64 firstFreeInstanceIdx = math::Utils::LowestSetBitIdx(~pagePrevIsOccupied);
				const Uint64 pageNewIsOccupied = pagePrevIsOccupied | (1ull << firstFreeInstanceIdx);

				page.instances[firstFreeInstanceIdx].Construct(std::forward<TArgs>(args)...);

				page.isDirty.fetch_or(1ull << firstFreeInstanceIdx);

				SPT_MAYBE_UNUSED
				const Uint64 preOrIsOccupied = page.isOccpuedied.fetch_or(1ull << firstFreeInstanceIdx);
				SPT_CHECK((preOrIsOccupied & (1ull << firstFreeInstanceIdx)) == 0ull);

				const Uint16 generation = ++page.generation[firstFreeInstanceIdx];

				const Bool pageHasAnyFree = (pageNewIsOccupied != ~0ull);

				if (!pageHasAnyFree)
				{
					node.isAnyFree = (node.isAnyFree & ~(1ull << firstFreePageIdxInNode));
					if (node.isAnyFree == 0ull)
					{
						m_rootIsAnyFree.Unset(firstFreeNodeIdx);
					}
				}

				m_numOccupied.fetch_add(1u);

				node.isAnyOccupied |= (1ull << firstFreePageIdxInNode);
				node.isAnyDirty |= (1ull << firstFreePageIdxInNode);

				m_rootIsAnyOccupied.Set(firstFreeNodeIdx);
				m_rootIsAnyDirty.Set(firstFreeNodeIdx);

				return Handle{ .idx = static_cast<Uint32>((pageIdx * 64u) + firstFreeInstanceIdx), .generation = generation };
			}
		}
	}

	void VerifyPoolState()
	{
#if DO_CHECKS
		Uint32 instancesCounter = 0u;

		for (Uint64 pageIdx = 0; pageIdx < m_numPages; ++pageIdx)
		{
			const Page& page = m_pages[pageIdx];

			const Uint64 nodeIdx = pageIdx / 64u;

			const HierarchyNode& node = m_hierarchyNodes[nodeIdx];
			const Uint64 pageIdxInNode = pageIdx % 64u;

			const Bool rootIsAnyOccupied      = m_rootIsAnyOccupied.IsSet(nodeIdx);
			const Bool rootIsAnyFree          = m_rootIsAnyFree.IsSet(nodeIdx);
			const Bool rootIsAnyDirty         = m_rootIsAnyDirty.IsSet(nodeIdx);
			const Bool rootIsAnyPendingDelete = m_rootIsAnyPendingDelete.IsSet(nodeIdx);

			const Bool nodeIsAnyOccupied      = (node.isAnyOccupied != 0ull);
			const Bool nodeIsAnyFree          = (node.isAnyFree != 0ull);
			const Bool nodeIsAnyDirty         = (node.isAnyDirty != 0ull);
			const Bool nodeIsAnyPendingDelete = (node.isAnyPendingDelete != 0ull);

			// If node has any occupied/free/dirty/pending delete pages, then root must have it too.
			SPT_CHECK(!nodeIsAnyOccupied || rootIsAnyOccupied);
			SPT_CHECK(!nodeIsAnyFree || rootIsAnyFree);
			SPT_CHECK(!nodeIsAnyDirty || rootIsAnyDirty);
			SPT_CHECK(!nodeIsAnyPendingDelete || rootIsAnyPendingDelete);

			const Bool pageIsAnyOccupied      = (node.isAnyOccupied & (1ull << pageIdxInNode)) != 0ull;
			const Bool pageIsAnyFree          = (node.isAnyFree & (1ull << pageIdxInNode)) != 0ull;
			const Bool pageIsAnyDirty         = (node.isAnyDirty & (1ull << pageIdxInNode)) != 0ull;
			const Bool pageIsAnyPendingDelete = (node.isAnyPendingDelete & (1ull << pageIdxInNode)) != 0ull;

			const Uint64 pageIsOccupied      = page.isOccpuedied.load();
			const Uint64 pageIsPendingDelete = page.isPendingDelete.load();
			const Uint64 pageIsDirty         = page.isDirty.load();
			const Uint64 pageIsFree          = ~pageIsOccupied;

			SPT_CHECK(pageIsAnyOccupied == (pageIsOccupied != 0ull));
			SPT_CHECK(pageIsAnyFree == (pageIsFree != 0ull));
			SPT_CHECK(pageIsAnyDirty == (pageIsDirty != 0ull));
			SPT_CHECK(pageIsAnyPendingDelete == (pageIsPendingDelete != 0ull));

			instancesCounter += static_cast<Uint32>(math::Utils::CountSetBits(pageIsOccupied));
		}

		SPT_CHECK(instancesCounter == GetNum());
#endif
	}

	Bool Delete(Handle handle)
	{
		const Uint32 pageIdx = handle.idx / 64u;
		if (pageIdx >= m_numPages)
		{
			SPT_CHECK_NO_ENTRY();
			return false;
		}

		const Uint32 instanceIdxInPage = handle.idx % 64u;

		Page& page = m_pages[pageIdx];
		if (handle.generation != page.generation[instanceIdxInPage] || (page.isOccpuedied.load() & (1ull << instanceIdxInPage)) == 0ull)
		{
			return false;
		}

		const Uint32 nodeIdx = pageIdx / 64u;
		HierarchyNode& node = m_hierarchyNodes[nodeIdx];

		Bool instanceDeleted = false;
		{
			lib::LockGuard lock(node.lock);
			const Uint64 prevPendingDelete = page.isPendingDelete.fetch_or(1ull << instanceIdxInPage);
			node.isAnyPendingDelete |= (1ull << (pageIdx % 64u));

			instanceDeleted = (prevPendingDelete & (1ull << instanceIdxInPage)) == 0ull;
		}

		if (instanceDeleted)
		{
			m_rootIsAnyPendingDelete.Set(nodeIdx);

			SPT_MAYBE_UNUSED
			const Uint32 prevOccupied = m_numOccupied.fetch_sub(1u);

			SPT_CHECK(prevOccupied > 0u);
		}

		return instanceDeleted;
	}

	void MarkAsDirty(Handle handle)
	{
		const Uint32 pageIdx = handle.idx / 64u;
		if (pageIdx >= m_numPages)
		{
			return;
		}

		const Uint32 instanceIdxInPage = handle.idx % 64u;

		Page& page = m_pages[pageIdx];
		if (handle.generation != page.generation[instanceIdxInPage] || (page.isOccpuedied.load() & (1ull << instanceIdxInPage)) == 0ull)
		{
			return;
		}

		page.isDirty.fetch_or(1ull << instanceIdxInPage);
		const Uint32 nodeIdx = pageIdx / 64u;
		m_rootIsAnyDirty.Set(nodeIdx);

		const Uint32 pageIdxInNode = pageIdx % 64u;
		m_hierarchyNodes[nodeIdx].isAnyDirty |= (1ull << pageIdxInNode);
	}

	template<typename TFunc>
	void Flush(TFunc&& callback)
	{
		for (Uint64 rootWordIdx = 0u; rootWordIdx < GetUsedRootWordsNum(); ++rootWordIdx)
		{
			Uint64 rootMask = m_rootIsAnyPendingDelete.words[rootWordIdx].exchange(0ull);
			while (rootMask != 0ull)
			{
				const Uint64 nodeIdxInWord = math::Utils::LowestSetBitIdx(rootMask);
				rootMask &= ~(1ull << nodeIdxInWord);

				const Uint64 nodeIdx = (rootWordIdx * 64u) + nodeIdxInWord;
				HierarchyNode& node = m_hierarchyNodes[nodeIdx];

				{
					lib::LockGuard lock(node.lock);

					Uint64 nodeMask = node.isAnyPendingDelete;
					while (nodeMask != 0ull)
					{
						const Uint64 pageIdxInNode = math::Utils::LowestSetBitIdx(nodeMask);
						nodeMask &= ~(1ull << pageIdxInNode);

						const Uint64 pageIdx = (nodeIdx * 64u) + pageIdxInNode;
						Page& page = m_pages[pageIdx];

						const Uint64 pagePendingDeletes = page.isPendingDelete.fetch_and(0ull);

						if (pagePendingDeletes != 0ull)
						{
							{
								Uint64 pageMask = pagePendingDeletes;
								while (pageMask != 0ull)
								{
									const Uint64 instanceIdxInPage = math::Utils::LowestSetBitIdx(pageMask);
									pageMask &= ~(1ull << instanceIdxInPage);

									Handle handle{ .idx = static_cast<Uint32>((pageIdx * 64u) + instanceIdxInPage), .generation = page.generation[instanceIdxInPage] };
									callback(handle, page.instances[instanceIdxInPage].Get());
									page.instances[instanceIdxInPage].Destroy();
								}
							}

							const Uint64 prevPageIsOccupied = page.isOccpuedied.fetch_and(~pagePendingDeletes);
							const Uint64 newPageIsOccupied = prevPageIsOccupied & ~pagePendingDeletes;

							const Bool pageHasAnyOccupied = (newPageIsOccupied != 0ull);

							if (!pageHasAnyOccupied)
							{
								node.isAnyOccupied &= ~(1ull << pageIdxInNode);

								if (node.isAnyOccupied == 0ull)
								{
									m_rootIsAnyOccupied.Unset(nodeIdx);
								}
							}

							if (prevPageIsOccupied == ~0ull)
							{
								node.isAnyFree |= (1ull << pageIdxInNode);
								m_rootIsAnyFree.Set(nodeIdx);
							}

							page.isPendingDelete.fetch_and(0ull);
						}
					}

					node.isAnyPendingDelete = 0ull;
				}
			}
		}

		for (Uint64 rootWordIdx = 0u; rootWordIdx < GetUsedRootWordsNum(); ++rootWordIdx)
		{
			Uint64 rootDirtyMask = m_rootIsAnyDirty.words[rootWordIdx].exchange(0ull);
			while (rootDirtyMask != 0ull)
			{
				const Uint64 nodeIdxInWord = math::Utils::LowestSetBitIdx(rootDirtyMask);
				rootDirtyMask &= ~(1ull << nodeIdxInWord);

				const Uint64 nodeIdx = (rootWordIdx * 64u) + nodeIdxInWord;
				HierarchyNode& node = m_hierarchyNodes[nodeIdx];

				Uint64 nodeMask = node.isAnyDirty;
				while (nodeMask != 0ull)
				{
					const Uint64 pageIdxInNode = math::Utils::LowestSetBitIdx(nodeMask);
					nodeMask &= ~(1ull << pageIdxInNode);

					m_pages[(nodeIdx * 64u) + pageIdxInNode].isDirty.store(0ull);
				}

				node.isAnyDirty = 0ull;
			}
		}
	}

	void Flush()
	{
		Flush([](Handle, TType&) {});
	}

	template<typename TFunc>
	void ForEachDirty(TFunc func)
	{
		for (Uint64 rootWordIdx = 0u; rootWordIdx < GetUsedRootWordsNum(); ++rootWordIdx)
		{
			Uint64 rootMask = m_rootIsAnyDirty.words[rootWordIdx].load();
			while (rootMask != 0ull)
			{
				const Uint64 nodeIdxInWord = math::Utils::LowestSetBitIdx(rootMask);
				rootMask &= ~(1ull << nodeIdxInWord);

				const Uint64 nodeIdx = (rootWordIdx * 64u) + nodeIdxInWord;
				HierarchyNode& node = m_hierarchyNodes[nodeIdx];

				{
					lib::LockGuard lock(node.lock);

					Uint64 nodeMask = node.isAnyDirty;
					while (nodeMask != 0ull)
					{
						const Uint64 pageIdxInNode = math::Utils::LowestSetBitIdx(nodeMask);
						nodeMask &= ~(1ull << pageIdxInNode);

						const Uint64 pageIdx = (nodeIdx * 64u) + pageIdxInNode;
						Page& page = m_pages[pageIdx];

						Uint64 pageMask = page.isDirty.load() & ~page.isPendingDelete.load();
						while (pageMask != 0ull)
						{
							const Uint64 instanceIdxInPage = math::Utils::LowestSetBitIdx(pageMask);
							pageMask &= ~(1ull << instanceIdxInPage);

							const Handle handle{ .idx = static_cast<Uint32>((pageIdx * 64u) + instanceIdxInPage), .generation = page.generation[instanceIdxInPage] };

							func(handle, page.instances[instanceIdxInPage].Get());
						}
					}
				}
			}
		}
	}

	TType* Get(Handle handle) const
	{
		const Uint32 pageIdx = handle.idx / 64u;
		if (pageIdx >= m_numPages)
		{
			return nullptr;
		}

		const Uint32 instanceIdxInPage = handle.idx % 64u;

		Page& page = m_pages[pageIdx];
		const Uint64 pageMask = page.isOccpuedied.load() & ~page.isPendingDelete.load();
		if (handle.generation != page.generation[instanceIdxInPage] || (pageMask & (1ull << instanceIdxInPage)) == 0ull)
		{
			return nullptr;
		}

		return page.instances[instanceIdxInPage].GetAddress();
	}

	TType& GetRef(Handle handle) const
	{
		TType* instancePtr = Get(handle);
		SPT_CHECK(instancePtr != nullptr);
		return *instancePtr;
	}

	Handle GetHandle(TType* instancePtr)
	{
		const Uint64 instanceAddr = reinterpret_cast<Uint64>(instancePtr);
		const Uint64 baseAddr     = reinterpret_cast<Uint64>(m_pages);

		const Uint64 pageIdx = (instanceAddr - baseAddr) / sizeof(Page);

		SPT_CHECK(pageIdx < m_numPages.load());

		const Page& page = m_pages[pageIdx];

		const Uint64 instanceIdxInPage = (instanceAddr - reinterpret_cast<Uint64>(page.instances.data())) / sizeof(lib::TypeStorage<TType>);

		const Uint32 instanceIdx = static_cast<Uint32>((pageIdx * 64u) + instanceIdxInPage);

		return Handle{ .idx = instanceIdx, .generation = page.generation[instanceIdxInPage] };
	}

	// Not thread safe
	template<typename TFunc>
	void ForEach(TFunc func) const
	{
		for (Uint64 rootWordIdx = 0u; rootWordIdx < GetUsedRootWordsNum(); ++rootWordIdx)
		{
			Uint64 rootMask = m_rootIsAnyOccupied.words[rootWordIdx].load();
			while (rootMask != 0ull)
			{
				const Uint64 nodeIdxInWord = math::Utils::LowestSetBitIdx(rootMask);
				rootMask &= ~(1ull << nodeIdxInWord);

				const Uint64 nodeIdx = (rootWordIdx * 64u) + nodeIdxInWord;
				const HierarchyNode& node = m_hierarchyNodes[nodeIdx];
				Uint64 nodeMask = node.isAnyOccupied;

				while (nodeMask != 0ull)
				{
					const Uint64 pageIdxInNode = math::Utils::LowestSetBitIdx(nodeMask);
					nodeMask &= ~(1ull << pageIdxInNode);

					const Uint64 pageIdx = (nodeIdx * 64u) + pageIdxInNode;
					Page& page = m_pages[pageIdx];

					Uint64 pageMask = page.isOccpuedied.load() & ~page.isPendingDelete.load();
					if (pageMask == ~0ull) // Full page fast path
					{
						for (Uint64 instanceIdxInPage = 0; instanceIdxInPage < 64u; ++instanceIdxInPage)
						{
							const Handle handle{ .idx = static_cast<Uint32>((pageIdx * 64u) + instanceIdxInPage), .generation = page.generation[instanceIdxInPage] };

							func(handle, page.instances[instanceIdxInPage].Get());
						}

						pageMask = 0ull;
					}
					else
					{
						while (pageMask != 0ull)
						{
							const Uint64 instanceIdxInPage = math::Utils::LowestSetBitIdx(pageMask);
							pageMask &= ~(1ull << instanceIdxInPage);

							const Handle handle{ .idx = static_cast<Uint32>((pageIdx * 64u) + instanceIdxInPage), .generation = page.generation[instanceIdxInPage] };

							func(handle, page.instances[instanceIdxInPage].Get());
						}
					}
				}
			}
		}
	}

	// Not thread safe
	void Clear()
	{
		for (Uint64 rootWordIdx = 0u; rootWordIdx < GetUsedRootWordsNum(); ++rootWordIdx)
		{
			Uint64 rootMask = m_rootIsAnyOccupied.words[rootWordIdx].load();
			while (rootMask != 0ull)
			{
				const Uint64 nodeIdxInWord = math::Utils::LowestSetBitIdx(rootMask);
				rootMask &= ~(1ull << nodeIdxInWord);

				const Uint64 nodeIdx = (rootWordIdx * 64u) + nodeIdxInWord;
				HierarchyNode& node = m_hierarchyNodes[nodeIdx];

				Uint64 nodeMask = node.isAnyOccupied;
				while (nodeMask != 0ull)
				{
					const Uint64 pageIdxInNode = math::Utils::LowestSetBitIdx(nodeMask);
					nodeMask &= ~(1ull << pageIdxInNode);

					const Uint64 pageIdx = (nodeIdx * 64u) + pageIdxInNode;
					Page& page = m_pages[pageIdx];

					Uint64 pageMask = page.isOccpuedied.load();
					while (pageMask != 0ull)
					{
						const Uint64 instanceIdxInPage = math::Utils::LowestSetBitIdx(pageMask);
						pageMask &= ~(1ull << instanceIdxInPage);

						page.instances[instanceIdxInPage].Destroy();
					}
					page.isOccpuedied.store(0ull);
					page.isPendingDelete.store(0ull);
					page.isDirty.store(0ull);
				}

				node.isAnyOccupied      = 0ull;
				node.isAnyFree          = ~0ull;
				node.isAnyDirty         = 0ull;
				node.isAnyPendingDelete = 0ull;
			}
		}

		for (Uint64 rootWordIdx = 0u; rootWordIdx < GetUsedRootWordsNum(); ++rootWordIdx)
		{
			m_rootIsAnyOccupied.words[rootWordIdx].store(0ull);
			m_rootIsAnyDirty.words[rootWordIdx].store(0ull);
		}

		MarkAllNodesAsFree();

		m_numOccupied.store(0u);
	}

private:

	static Uint64 ComputeArenaSize(Uint32 elementsNum, Uint32 reservedNumElements)
	{
		const Uint64 nodesSize = (reservedNumElements / s_elementsPerNode) * sizeof(HierarchyNode);
		const Uint64 pagesSize = math::Utils::DivideCeil<Uint32>(elementsNum, 64u) * sizeof(Page);
		return math::Utils::AlignUpPow2<Uint64>(nodesSize, alignof(Page)) + pagesSize;
	}

	Uint64 GetUsedRootWordsNum() const
	{
		return math::Utils::DivideCeil<Uint64>(m_hierarchyNodes.size(), 64u);
	}

	void MarkAllNodesAsFree()
	{
		for (Uint64 nodeIdx = 0u; nodeIdx < m_hierarchyNodes.size(); ++nodeIdx)
		{
			m_rootIsAnyFree.Set(nodeIdx);
		}
	}

	RootMask m_rootIsAnyOccupied;
	RootMask m_rootIsAnyFree;
	RootMask m_rootIsAnyDirty;
	RootMask m_rootIsAnyPendingDelete;

	lib::Span<HierarchyNode> m_hierarchyNodes;

	lib::ThreadSafeMemoryArena m_pagesArena;

	std::atomic<Uint32> m_numOccupied = 0u;

	Page* m_pages = nullptr;
	std::atomic<Uint64> m_numPages = 0;
	std::atomic<Uint64> m_numInitializedPages = 0;
};

} // spt::lib


namespace std
{
template<typename T>
struct hash<spt::lib::PagedGenerationalPoolHandle<T>>
{
	size_t operator()(const spt::lib::PagedGenerationalPoolHandle<T>& handle) const
	{
		const spt::Uint64 idxHash = handle.idx | (static_cast<spt::Uint64>(handle.generation) << 32u);
		return std::hash<spt::Uint64>{}(idxHash);
	}
};
} // std
