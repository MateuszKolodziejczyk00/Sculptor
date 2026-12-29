#include "MaterialSets.h"
#include "MaterialsSubsystem.h"
#include "GPUApi.h"
#include "Engine.h"


namespace spt::rsc
{

MaterialSetHandle::MaterialSetHandle(const MaterialSetHandle& other)
	: m_range(other.m_range)
{
	if (IsValid())
	{
		MaterialSets::Get().AddRef(m_range);
	}
}

MaterialSetHandle::~MaterialSetHandle()
{
	if (IsValid())
	{
		MaterialSets::Get().Release(m_range);
	}
}


MaterialSets& MaterialSets::Get()
{
	static engn::TEngineSingleton<MaterialSets> instance;
	return instance.Get();
}

MaterialSets::MaterialSets()
	: m_sets("MaterialSetsPool", 1024u * 1024u, 256u * 1024u * 1024u, 16u * 1024u)
	, m_gpuSets(RENDERER_RESOURCE_NAME("Material Sets"))
{
	// Engine singletons are never destroyed, so the pool can't detect leaks in its destructor
	rdr::GPUApi::GetOnRendererCleanupDelegate().AddLambda([this]
														  {
															  SPT_CHECK_MSG(m_sets.GetAllocatedBlocksNum() == 0u, "{} material sets were not released", m_sets.GetAllocatedBlocksNum());
															  m_gpuSets.ReleaseBuffers();
														  });
}

MaterialSetHandle MaterialSets::Create(lib::Span<const mat::MaterialHandle> materials)
{
	const MaterialSetsPool::Handle range = m_sets.Allocate(static_cast<Uint32>(materials.size()));
	std::ranges::copy(materials, m_sets.Get(range).begin());
	return MaterialSetHandle(range);
}

void MaterialSets::SetMaterial(const MaterialSetHandle& set, Uint32 slotIdx, mat::MaterialHandle material)
{
	SPT_CHECK(!IsShared(set));
	SPT_CHECK_MSG(!m_sets.GetHeader(set.m_range).isUploaded, "GPU copy of a set is written only once");

	const lib::Span<mat::MaterialHandle> materials = m_sets.Get(set.m_range);
	SPT_CHECK(slotIdx < materials.size());

	materials[slotIdx] = material;
}

void MaterialSets::UploadToGPU(rg::RenderGraphBuilder& graphBuilder, const MaterialSetHandle& set)
{
	MaterialSetHeader& header = m_sets.GetHeader(set.m_range);

	if (header.isUploaded)
	{
		return;
	}

	const mat::MaterialsSubsystem& materialsSubsystem = mat::MaterialsSubsystem::Get();

	const lib::Span<const mat::MaterialHandle> materials = GetMaterials(set);
	for (Uint32 idx = 0u; idx < materials.size(); ++idx)
	{
		const mat::MaterialDataHandle materialDataHandle = materialsSubsystem.GetMaterialProxy(materials[idx]).GetMaterialDataHandle();
		m_gpuSets.Write(graphBuilder, set.GetOffset() + idx, materialDataHandle);
	}

	header.isUploaded = true;
}

void MaterialSets::FlushGPUData(rg::RenderGraphBuilder& graphBuilder)
{
	m_gpuSets.Flush(graphBuilder);
}

void MaterialSets::AddRef(MaterialSetsPool::Handle range)
{
	SPT_MAYBE_UNUSED
	const Uint32 prevRefsNum = m_sets.GetHeader(range).refsNum.fetch_add(1u);
	SPT_CHECK(prevRefsNum > 0u);
}

void MaterialSets::Release(MaterialSetsPool::Handle range)
{
	const Uint32 prevRefsNum = m_sets.GetHeader(range).refsNum.fetch_sub(1u);
	SPT_CHECK(prevRefsNum > 0u);

	if (prevRefsNum == 1u)
	{
		m_sets.Free(range);
	}
}

} // spt::rsc
