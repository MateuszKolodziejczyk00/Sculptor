#pragma once

#include "RenderSceneMacros.h"
#include "SculptorCoreTypes.h"
#include "Material.h"
#include "Containers/RangesPool.h"
#include "Utils/PersistentGPUArray.h"


namespace spt::rsc
{

struct MaterialSetHeader
{
	std::atomic<Uint32> refsNum    = 1u;
	Bool                isUploaded = false;
};


using MaterialSetsPool = lib::RangesPool<mat::MaterialHandle, MaterialSetHeader>;


// Owns a reference to a material set. The set is freed with its last handle
class RENDER_SCENE_API MaterialSetHandle
{
public:

	MaterialSetHandle() = default;
	MaterialSetHandle(const MaterialSetHandle& other);
	MaterialSetHandle(MaterialSetHandle&& other) noexcept : m_range(std::exchange(other.m_range, {})) { }
	~MaterialSetHandle();

	MaterialSetHandle& operator=(MaterialSetHandle other) noexcept
	{
		std::swap(m_range, other.m_range);
		return *this;
	}

	Bool operator==(const MaterialSetHandle& other) const = default;

	Bool   IsValid() const { return m_range.IsValid(); }
	Uint32 GetOffset() const { return m_range.offset; }

private:

	friend class MaterialSets;

	// Takes over the reference that a new set starts with
	explicit MaterialSetHandle(MaterialSetsPool::Handle range) : m_range(range) { }

	MaterialSetsPool::Handle m_range;
};


// Ranges of materials, indexed with submesh index. Only a set with one handle can be written. Draws hold their own, so reading their sets takes no locks
class RENDER_SCENE_API MaterialSets
{
public:

	static MaterialSets& Get();

	MaterialSets();

	MaterialSetHandle Create(lib::Span<const mat::MaterialHandle> materials);

	Bool IsShared(const MaterialSetHandle& set) const { return m_sets.GetHeader(set.m_range).refsNum.load() > 1u; }

	void SetMaterial(const MaterialSetHandle& set, Uint32 slotIdx, mat::MaterialHandle material);

	lib::Span<const mat::MaterialHandle> GetMaterials(const MaterialSetHandle& set) const { return m_sets.Get(set.m_range); }

	// Called when a draw first uses the set, because until then a spawn can still write it
	void UploadToGPU(rg::RenderGraphBuilder& graphBuilder, const MaterialSetHandle& set);
	void FlushGPUData(rg::RenderGraphBuilder& graphBuilder);

	const lib::SharedPtr<rdr::Buffer>& GetGPUSets() const { return m_gpuSets.GetBuffer(); }

private:

	friend class MaterialSetHandle;

	void AddRef(MaterialSetsPool::Handle range);
	void Release(MaterialSetsPool::Handle range);

	MaterialSetsPool m_sets;

	// Same element offsets as in m_sets
	PersistentGPUArray<mat::MaterialDataHandle> m_gpuSets;
};

} // spt::rsc
