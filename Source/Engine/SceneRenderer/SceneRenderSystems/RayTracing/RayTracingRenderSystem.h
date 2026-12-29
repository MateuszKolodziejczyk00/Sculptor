#pragma once

#include "RenderSceneMacros.h"
#include "SceneRenderSystems/SceneRenderSystem.h"


namespace spt::rdr
{
class TopLevelAS;
class Buffer;
} // spt::rsc


namespace spt::rsc
{

class RayTracingRenderSystem : public SceneRenderSystem
{
protected:

	using Super = SceneRenderSystem;

public:

	static constexpr ESceneRenderSystem systemType = ESceneRenderSystem::RayTracingSystem;

	explicit RayTracingRenderSystem(lib::MemoryArena& arena, RenderScene& owningScene);

	// Begin RenderSceneSubsystem overrides
	void Update(const SceneUpdateContext& context);
	void UpdateGPUSceneData(const SceneUpdateContext& context, RenderSceneConstants& sceneData);
	void RenderPerFrame(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const lib::DynamicPushArray<ViewRenderingSpec*>& viewSpecs, const SceneRendererSettings& settings);
	// End RenderSceneSubsystem overrides

	const lib::SharedPtr<rdr::TopLevelAS>& GetSceneTLAS() const { return m_tlas; }

private:

	void OnBuildTLAS(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& scene, ViewRenderingSpec& viewSpec, const RenderViewEntryContext& context);

	rg::RGBufferViewHandle AcquireTLASBuildInstancesBuffer(rg::RenderGraphBuilder& graphBuilder);

	lib::SharedPtr<rdr::TopLevelAS> m_tlas;
	Uint32                          m_tlasCapacity = 0u;

	lib::SharedPtr<rdr::Buffer> m_rtInstancesDataBuffer;

	lib::SharedPtr<rdr::Buffer> m_tlasBuildInstancesBuffer;
	lib::SharedPtr<rdr::Buffer> m_prevTLASInstancesNumBuffer;
	Uint32                      m_prevMaxTLASInstancesNum = 0u;
};

} // spt::rsc
