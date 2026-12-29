#include "StaticMeshesRenderSystem.h"
#include "Lights/LightTypes.h"
#include "RenderScene.h"
#include "MaterialsSubsystem.h"
#include "MaterialsUnifiedData.h"
#include "RenderGraphBuilder.h"


namespace spt::rsc
{

SPT_REGISTER_SCENE_RENDER_SYSTEM(StaticMeshesRenderSystem);

//////////////////////////////////////////////////////////////////////////////////////////////////
// StaticMeshesRenderSystem ======================================================================

StaticMeshesRenderSystem::StaticMeshesRenderSystem(lib::MemoryArena& arena, RenderScene& owningScene)
	: Super(arena, owningScene)
{
	m_supportedStages = lib::Flags(ERenderStage::ForwardOpaque, ERenderStage::DepthPrepass, ERenderStage::ShadowMap);
}

void StaticMeshesRenderSystem::Update(const SceneUpdateContext& context)
{
	Super::Update(context);

	GetOwningScene().ReserveInstancesGPUBuffer();
}

void StaticMeshesRenderSystem::RenderPerFrame(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const lib::DynamicPushArray<ViewRenderingSpec*>& viewSpecs, const SceneRendererSettings& settings)
{
	Super::RenderPerFrame(graphBuilder, rendererInterface, renderScene, viewSpecs, settings);

	GetOwningScene().UpdateInstancesGPUData(graphBuilder);
	GetOwningScene().draws.UpdateGPUData(graphBuilder);

	UpdateGeometryPassData(graphBuilder);

	for (ViewRenderingSpec* viewSpec : viewSpecs)
	{
		SPT_CHECK(!!viewSpec);
		RenderPerView(graphBuilder, renderScene, *viewSpec);
	}
}

void StaticMeshesRenderSystem::RenderPerView(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, ViewRenderingSpec& viewSpec)
{
	SPT_PROFILER_FUNCTION();
	
	if (viewSpec.SupportsStage(ERenderStage::ShadowMap))
	{
		// TODO: As part of refactor, point light shadow maps is not supported for some time
	}
}

void StaticMeshesRenderSystem::UpdateGeometryPassData(rg::RenderGraphBuilder& graphBuilder)
{
	SPT_PROFILER_FUNCTION();

	const PersistentGPUArray<DrawGPUData>& gpuDraws           = GetOwningScene().draws.GetGPUDraws();
	const mat::MaterialsSubsystem&         materialsSubsystem = mat::MaterialsSubsystem::Get();

	GeometryPassDataCollection passData;

	// The buffers don't exist before the first draw
	if (gpuDraws.GetElementsNum() > 0u)
	{
		passData.draws         = graphBuilder.AcquireExternalBufferView(gpuDraws.GetBuffer()->GetFullView());
		passData.drawsNum      = gpuDraws.GetElementsNum();
		passData.materialSets  = graphBuilder.AcquireExternalBufferView(MaterialSets::Get().GetGPUSets()->GetFullView());
		passData.materialDraws = graphBuilder.AcquireExternalBufferView(mat::MaterialsUnifiedData::Get().GetMaterialDrawsBuffer()->GetFullView());

		// Taken after the draws update, so they have every batch it saw: a loading thread can add one at any time
		passData.geometryBatches = materialsSubsystem.GetGeometryBatches();
		passData.materialBatches = materialsSubsystem.GetMaterialBatches();
	}

	for (Uint32 drawListIdx = 0u; drawListIdx < mat::drawListsNum; ++drawListIdx)
	{
		m_geometryPassData[drawListIdx]          = passData;
		m_geometryPassData[drawListIdx].drawList = static_cast<mat::EDrawList>(BIT(drawListIdx));
	}
}

} // spt::rsc
