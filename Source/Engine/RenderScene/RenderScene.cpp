#include "RenderScene.h"
#include "RenderGraphBuilder.h"
#include "EngineFrame.h"


namespace spt::rsc
{

//////////////////////////////////////////////////////////////////////////////////////////////////
// RenderScene ===================================================================================

RenderScene::RenderScene()
	: m_instances("RenderSceneInstancesPool", 128u, 2048u * 1024u)
	, m_gpuRenderEntities(RENDERER_RESOURCE_NAME("RenderEntitiesGPUDataBuffer"))
{
}

void RenderScene::PostFrameDataUpdate(const engn::FrameContext& frame)
{
	SPT_PROFILER_FUNCTION();

	lighting.pointLights.Flush();
	lighting.spotLights.Flush();
}

void RenderScene::BeginFrame(const engn::FrameContext& frame)
{
	SPT_CHECK(!m_currentFrame);
	m_currentFrame = frame.shared_from_this();
}

void RenderScene::EndFrame()
{
	SPT_CHECK(!!m_currentFrame);
	m_currentFrame.reset();

	lighting.EndFrame();
}

const engn::FrameContext& RenderScene::GetCurrentFrameRef() const
{
	SPT_CHECK_MSG(m_currentFrame, "No current frame!");
	return *m_currentFrame;
}

RenderInstanceHandle RenderScene::CreateInstance(const RenderInstanceDef& def)
{
	SPT_PROFILER_FUNCTION();

	return m_instances.Add(RenderInstance{ .transform = def.transform });
}

void RenderScene::SetInstanceTransform(RenderInstanceHandle instanceHandle, const math::Affine3f& transform)
{
	m_instances.GetRef(instanceHandle).transform = transform;
	m_instances.MarkAsDirty(instanceHandle);
}

void RenderScene::DeleteInstance(RenderInstanceHandle instanceHandle)
{
	m_instances.Delete(instanceHandle);
}

void RenderScene::ReserveInstancesGPUBuffer()
{
	constexpr Uint32 minCapacity = 64u * 1024u;

	m_gpuRenderEntities.Reserve(std::max(m_instances.GetNumSlots(), minCapacity));
}

void RenderScene::UpdateInstancesGPUData(rg::RenderGraphBuilder& graphBuilder)
{
	SPT_PROFILER_FUNCTION();

	// GetInstanceGPUDataPtr computes offsets from the C++ size
	SPT_STATIC_CHECK(sizeof(rdr::HLSLStorage<RenderEntityGPUData>) == sizeof(RenderEntityGPUData));

	m_instances.ForEachDirty([&](RenderInstanceHandle handle, const RenderInstance& instance)
	{
		const math::Matrix4f& transformMatrix = instance.transform.matrix();

		const Real32 maxScaleSq = transformMatrix.topLeftCorner<3, 3>().colwise().squaredNorm().maxCoeff();

		RenderEntityGPUData entityGPUData;
		entityGPUData.transform    = transformMatrix;
		entityGPUData.uniformScale = std::sqrt(maxScaleSq);

		m_gpuRenderEntities.Write(graphBuilder, handle.idx, entityGPUData);
	});

	m_instances.Flush();

	m_gpuRenderEntities.Flush(graphBuilder);
}

const lib::SharedPtr<rdr::Buffer>& RenderScene::GetRenderEntitiesBuffer() const
{
	return m_gpuRenderEntities.GetBuffer();
}

void RenderScene::SetTerrainDefinition(const TerrainDefinition& definition)
{
	m_terrainDefinition = definition;
}

const TerrainDefinition& RenderScene::GetTerrainDefinition() const
{
	return m_terrainDefinition;
}

void RenderScene::SetCloudscapeDefinition(const CloudscapeDefinition& definition)
{
	m_cloudscapeDefinition = definition;
}

const CloudscapeDefinition& RenderScene::GetCloudscapeDefinition() const
{
	return m_cloudscapeDefinition;
}

} // spt::rsc
