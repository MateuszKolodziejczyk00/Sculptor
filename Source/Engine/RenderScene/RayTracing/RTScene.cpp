#include "RayTracing/RTScene.h"


namespace spt::rsc
{

RTScene::RTScene()
	: m_instances("RTScene_InstancesPool", 1024u, 2048u * 1024u)
	, m_gpuInstances(RENDERER_RESOURCE_NAME("Scene RT Instances"))
{
}

RTInstanceHandle RTScene::AddInstance(const RTInstance& instance)
{
	m_geometriesNum.fetch_add(instance.geometriesNum);

	return m_instances.Add(instance);
}

void RTScene::SetInstanceMaterialSet(RTInstanceHandle instanceHandle, const MaterialSetHandle& materialSet)
{
	m_instances.GetRef(instanceHandle).materialSet = materialSet;
	m_instances.MarkAsDirty(instanceHandle);
}

void RTScene::DeleteInstance(RTInstanceHandle instanceHandle)
{
	m_geometriesNum.fetch_sub(m_instances.GetRef(instanceHandle).geometriesNum);

	m_instances.Delete(instanceHandle);
}

void RTScene::UpdateGPUData(rg::RenderGraphBuilder& graphBuilder)
{
	SPT_PROFILER_FUNCTION();

	MaterialSets& materialSets = MaterialSets::Get();

	m_instances.ForEachDirty([&](RTInstanceHandle handle, const RTInstance& instance)
	{
		SPT_CHECK(instance.firstGeometryIdx != idxNone<Uint32>);
		SPT_CHECK(instance.geometriesNum <= materialSets.GetMaterials(instance.materialSet).size());

		materialSets.UploadToGPU(graphBuilder, instance.materialSet);

		RTInstanceGPUData gpuInstance;
		if (instance.instance.IsValid())
		{
			gpuInstance.entityPtr = GetInstanceGPUDataPtr(instance.instance);
		}
		gpuInstance.firstGeometryIdx     = instance.firstGeometryIdx;
		gpuInstance.geometriesNum        = instance.geometriesNum;
		gpuInstance.materialSet          = instance.materialSet.GetOffset();
		gpuInstance.instanceType         = static_cast<Uint32>(instance.type);
		gpuInstance.boundingSphereCenter = instance.boundingSphereCenter;
		gpuInstance.boundingSphereRadius = instance.boundingSphereRadius;

		m_gpuInstances.Write(graphBuilder, handle.idx, gpuInstance);
	});

	m_instances.Flush([&](RTInstanceHandle handle, const RTInstance& instance)
	{
		if (handle.idx < m_gpuInstances.GetElementsNum())
		{
			m_gpuInstances.Write(graphBuilder, handle.idx, RTInstanceGPUData{});
		}
	});

	materialSets.FlushGPUData(graphBuilder);
	m_gpuInstances.Flush(graphBuilder);
}

} // spt::rsc
