#include "FogVolumesRenderSystem.h"
#include "RenderScene.h"


namespace spt::rsc
{

SPT_REGISTER_SCENE_RENDER_SYSTEM(FogVolumesRenderSystem);


FogVolumesRenderSystem::FogVolumesRenderSystem(lib::MemoryArena& arena, RenderScene& owningScene)
	: Super(arena, owningScene)
{
}

void FogVolumesRenderSystem::RenderPerFrame(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const lib::DynamicPushArray<ViewRenderingSpec*>& viewSpecs, const SceneRendererSettings& settings)
{
	SPT_PROFILER_FUNCTION();

	Super::RenderPerFrame(graphBuilder, rendererInterface, renderScene, viewSpecs, settings);

	GetOwningScene().fogVolumes.UpdateGPUData(graphBuilder);
}

} // spt::rsc
