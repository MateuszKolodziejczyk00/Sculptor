#include "StaticMeshes/RetainedDraws.h"
#include "MaterialsSubsystem.h"


namespace spt::rsc
{

RetainedDraws::RetainedDraws()
	: draws("RetainedDraws_DrawsPool", 128u, 2048u * 1024u)
	, m_emissives("RetainedDraws_EmissivesPool", 128u, 256u * 1024u)
	, m_gpuDraws(RENDERER_RESOURCE_NAME("Scene Draws"))
	, m_gpuEmissives(RENDERER_RESOURCE_NAME("Scene Emissives"))
{
}

void RetainedDraws::UpdateGPUData(rg::RenderGraphBuilder& graphBuilder)
{
	SPT_PROFILER_FUNCTION();

	MaterialSets& materialSets = MaterialSets::Get();

	// Loaded before materials are read: a change during the walk is then handled in the next frame
	const Uint32 emissiveParamsVersion = mat::MaterialsSubsystem::Get().GetEmissiveParamsVersion();
	if (m_emissiveParamsVersion != emissiveParamsVersion)
	{
		draws.ForEach([this](RetainedDrawHandle handle, RetainedDraw& draw)
		{
			UpdateEmissives(draw);
		});

		m_emissiveParamsVersion = emissiveParamsVersion;
	}

	draws.ForEachDirty([&](RetainedDrawHandle handle, RetainedDraw& draw)
	{
		materialSets.UploadToGPU(graphBuilder, draw.materialSet);

		DrawGPUData gpuDraw;
		gpuDraw.entityPtr   = GetInstanceGPUDataPtr(draw.instance);
		gpuDraw.meshPtr     = draw.mesh->GetMeshGPUPtr();
		gpuDraw.materialSet = draw.materialSet.GetOffset();
		SPT_CHECK(gpuDraw.entityPtr.IsValid());
		SPT_CHECK(gpuDraw.meshPtr.IsValid());

		m_gpuDraws.Write(graphBuilder, handle.idx, gpuDraw);

		UpdateEmissives(draw);
	});

	draws.Flush([&](RetainedDrawHandle handle, RetainedDraw& draw)
	{
		if (handle.idx < m_gpuDraws.GetElementsNum())
		{
			m_gpuDraws.Write(graphBuilder, handle.idx, DrawGPUData{});
		}

		DeleteEmissives(draw);
	});

	m_emissives.ForEachDirty([&](EmissiveSubmeshHandle handle, const EmissiveSubmesh& emissive)
	{
		m_gpuEmissives.Write(graphBuilder, handle.idx, emissive.gpuData);
	});

	m_emissives.Flush([&](EmissiveSubmeshHandle handle, const EmissiveSubmesh& emissive)
	{
		if (handle.idx < m_gpuEmissives.GetElementsNum())
		{
			m_gpuEmissives.Write(graphBuilder, handle.idx, EmissiveElement{});
		}
	});

	materialSets.FlushGPUData(graphBuilder);
	m_gpuDraws.Flush(graphBuilder);
	m_gpuEmissives.Flush(graphBuilder);
}

void RetainedDraws::UpdateEmissives(RetainedDraw& draw)
{
	DeleteEmissives(draw);

	const mat::MaterialsSubsystem& materialsSubsystem = mat::MaterialsSubsystem::Get();

	const lib::Span<const mat::MaterialHandle> materials = MaterialSets::Get().GetMaterials(draw.materialSet);

	const Uint32 submeshesNum = static_cast<Uint32>(draw.mesh->GetSubmeshes().size());
	for (Uint32 submeshIdx = 0u; submeshIdx < submeshesNum; ++submeshIdx)
	{
		const mat::MaterialProxyComponent& materialProxy = materialsSubsystem.GetMaterialProxy(materials[submeshIdx]);

		if (!materialProxy.params.emissive)
		{
			continue;
		}

		EmissiveSubmesh emissive;
		emissive.gpuData.entityPtr            = GetInstanceGPUDataPtr(draw.instance);
		emissive.gpuData.submeshPtr           = draw.mesh->GetSubmeshesGPUPtr() + submeshIdx;
		emissive.gpuData.materialDataHandle   = materialProxy.GetMaterialDataHandle();
		emissive.gpuData.emissiveMatFeatureID = materialProxy.params.features.emissiveDataID;
		emissive.nextInDraw                   = draw.firstEmissive;

		draw.firstEmissive = m_emissives.Add(emissive);
	}
}

void RetainedDraws::DeleteEmissives(RetainedDraw& draw)
{
	while (draw.firstEmissive.IsValid())
	{
		const EmissiveSubmeshHandle emissive = draw.firstEmissive;
		draw.firstEmissive = m_emissives.GetRef(emissive).nextInDraw;
		m_emissives.Delete(emissive);
	}
}

} // spt::rsc
