#include "DecalsRenderSystem.h"
#include "DecalsTypes.h"
#include "RenderScene.h"
#include "RenderGraphBuilder.h"
#include "ResourcesManager.h"
#include "View/RenderView.h"
#include "Utils/TransfersUtils.h"
#include "ThreadContext.h"


namespace spt::rsc
{

SPT_REGISTER_SCENE_RENDER_SYSTEM(DecalsRenderSystem);


DecalsRenderSystem::DecalsRenderSystem(lib::MemoryArena& arena, RenderScene& owningScene)
	: Super(arena, owningScene)
{
	m_supportedStages = ERenderStage::VisibilityBuffer;
}

void DecalsRenderSystem::RenderPerFrame(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const lib::DynamicPushArray<ViewRenderingSpec*>& viewSpecs, const SceneRendererSettings& settings)
{
	SPT_PROFILER_FUNCTION();

	Super::RenderPerFrame(graphBuilder, rendererInterface, renderScene, viewSpecs, settings);

	if (renderScene.decals.decals.GetNum() == 0u)
	{
		return;
	}

	for (ViewRenderingSpec* viewSpec : viewSpecs)
	{
		SPT_CHECK(!!viewSpec);

		if (viewSpec->GetSettings().decals.enable)
		{
			CollectVisibleDecals(graphBuilder, renderScene, *viewSpec);
		}
	}
}

void DecalsRenderSystem::CollectVisibleDecals(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, ViewRenderingSpec& viewSpec)
{
	SPT_PROFILER_FUNCTION();

	TCX_SCRATCH_SCOPE();

	struct VisibleDecal
	{
		Int32            priority = 0;
		Uint32           decalIdx = 0u;
		const DecalData* decal    = nullptr;
	};

	const RenderView& renderView = viewSpec.GetRenderView();

	lib::DynamicArenaArray<VisibleDecal> visibleDecals(tcx::Scratch());

	renderScene.decals.decals.ForEach([&](DecalHandle handle, const DecalData& decal)
	{
		// Decal box is [-1, 1]^3 in local space, so norm of the linear part is radius of its bounding sphere
		if (renderView.IsSphereOverlappingFrustum(decal.transform.translation(), decal.transform.linear().norm()))
		{
			visibleDecals.EmplaceBack(VisibleDecal{ .priority = decal.priority, .decalIdx = handle.idx, .decal = &decal });
		}
	});

	if (visibleDecals.empty())
	{
		return;
	}

	// Stable order for equal priorities, so overlapping decals don't flicker
	std::sort(visibleDecals.begin(), visibleDecals.end(),
			  [](const VisibleDecal& lhs, const VisibleDecal& rhs)
			  {
				  return std::tie(lhs.priority, lhs.decalIdx) < std::tie(rhs.priority, rhs.decalIdx);
			  });

	const lib::HashedString decalMaterialDataStructName = MaterialPBRData::GetStructName();

	const lib::Span<rdr::HLSLStorage<GPUDecal>> gpuDecals = tcx::Scratch().AllocateSpanUninitialized<rdr::HLSLStorage<GPUDecal>>(visibleDecals.size());
	for (SizeType idx = 0u; idx < visibleDecals.size(); ++idx)
	{
		const DecalData& decal = *visibleDecals[idx].decal;

		const mat::MaterialProxyComponent& materialProxy = decal.material.get<const mat::MaterialProxyComponent>();
		SPT_CHECK_MSG(materialProxy.params.shader.materialDataStructName == decalMaterialDataStructName, "Decals support only DefaultPBR materials");

		GPUDecal gpuDecal;
		gpuDecal.worldToDecal       = decal.transform.inverse().matrix();
		gpuDecal.materialDataHandle = materialProxy.GetMaterialDataHandle();
		gpuDecal.opacity            = decal.opacity;

		gpuDecals[idx] = gpuDecal;
	}

	const Uint64 decalsDataSize = gpuDecals.size() * sizeof(rdr::HLSLStorage<GPUDecal>);

	const rhi::BufferDefinition decalsBufferDef(decalsDataSize, lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst));
	const lib::SharedRef<rdr::Buffer> decalsBuffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("View Decals"), decalsBufferDef, rhi::EMemoryUsage::GPUOnly);
	rdr::UploadDataToBuffer(decalsBuffer, 0u, reinterpret_cast<const Byte*>(gpuDecals.data()), decalsDataSize);

	ShadingViewContext& shadingContext = viewSpec.GetShadingViewContext();
	shadingContext.decals    = graphBuilder.AcquireExternalBufferView(decalsBuffer->GetFullView());
	shadingContext.decalsNum = static_cast<Uint32>(gpuDecals.size());
}

} // spt::rsc
