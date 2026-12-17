#include "DecalsRenderSystem.h"
#include "DecalsTypes.h"
#include "RenderScene.h"
#include "RenderGraphBuilder.h"
#include "ResourcesManager.h"
#include "View/RenderView.h"
#include "Utils/ViewRenderingSpec.h"
#include "RenderStages/Utils/NearestDepthMips.h"
#include "Pipelines/PSOsLibraryTypes.h"


namespace spt::rsc
{

SPT_REGISTER_SCENE_RENDER_SYSTEM(DecalsRenderSystem);


// Must match DECAL_FINE_CLUSTER_MASK_WORDS_NUM
static constexpr Uint32 decalFineClusterMaskWordsNum = decals_constants::maxDecalsPerCluster / 32u;

SPT_STATIC_CHECK(decals_constants::clusterTileSize <= nearest_depth::maxTileSize);


BEGIN_SHADER_STRUCT(AssignDecalsToClustersConstants)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<GPUDecal>,              decals)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<Real32>,               nearestDepthMips)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<Real32>,               hiZ)
	SHADER_STRUCT_FIELD(math::Vector2f,                             hiZRes)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<Uint32>,              rwClustersDecals)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<Uint32>,              rwClustersDecalsNum)
	SHADER_STRUCT_FIELD(math::Vector2u,                             clustersTilesNum)
	SHADER_STRUCT_FIELD(math::Vector2f,                             renderingRes)
	SHADER_STRUCT_FIELD(math::Vector2f,                             invRenderingRes)
	SHADER_STRUCT_FIELD(Uint32,                                     slotsNum)
	SHADER_STRUCT_FIELD(Uint32,                                     clusterSlicesNum)
	SHADER_STRUCT_FIELD(Real32,                                     maxDistance)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(AssignDecalsToClustersPSO, "Sculptor/GeometryRendering/Decals/AssignDecalsToClusters.hlsl", AssignDecalsToClustersCS);


BEGIN_SHADER_STRUCT(SortDecalClustersConstants)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<Uint32>, rwClustersDecals)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<Uint32>, rwClustersDecalsNum)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(SortDecalClustersPSO, "Sculptor/GeometryRendering/Decals/SortDecalClusters.hlsl", SortDecalClustersCS);


BEGIN_SHADER_STRUCT(BuildDecalFineClustersMasksConstants)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<GPUDecal>,   decals)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<Uint32>,     clustersDecals)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<Uint32>,     clustersDecalsNum)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<Real32>,    nearestDepthMips)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<Real32>,    hiZ)
	SHADER_STRUCT_FIELD(math::Vector2f,                  hiZRes)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<Uint32>,   rwFineClustersMasks)
	SHADER_STRUCT_FIELD(math::Vector2u,                  clustersTilesNum)
	SHADER_STRUCT_FIELD(math::Vector2u,                  fineClustersTilesNum)
	SHADER_STRUCT_FIELD(math::Vector2f,                  invRenderingRes)
	SHADER_STRUCT_FIELD(Uint32,                          clusterSlicesNum)
	SHADER_STRUCT_FIELD(Real32,                          maxDistance)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(BuildDecalFineClustersMasksPSO, "Sculptor/GeometryRendering/Decals/BuildDecalFineClustersMasks.hlsl", BuildDecalFineClustersMasksCS);



DecalsRenderSystem::DecalsRenderSystem(lib::MemoryArena& arena, RenderScene& owningScene)
	: Super(arena, owningScene)
{
	m_supportedStages = ERenderStage::VisibilityBuffer;
}

void DecalsRenderSystem::RenderPerFrame(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const lib::DynamicPushArray<ViewRenderingSpec*>& viewSpecs, const SceneRendererSettings& settings)
{
	SPT_PROFILER_FUNCTION();

	Super::RenderPerFrame(graphBuilder, rendererInterface, renderScene, viewSpecs, settings);

	SPT_RG_DIAGNOSTICS_SCOPE(graphBuilder, "Decals");

	RenderSceneDecals& sceneDecals = GetOwningScene().decals;

	sceneDecals.UpdateGPUData(graphBuilder);

	if (sceneDecals.decals.GetNum() == 0u)
	{
		return;
	}

	for (ViewRenderingSpec* viewSpec : viewSpecs)
	{
		SPT_CHECK(!!viewSpec);

		if (viewSpec->GetSettings().decals.enable)
		{
			// Clusters are bounded by depth ranges of tiles, so they are built after visibility buffer
			viewSpec->GetRenderViewEntry(ERenderViewEntry::PrepareMaterialsPass).AddRawMember(this, &DecalsRenderSystem::BuildViewDecalsClusters);
		}
	}
}

void DecalsRenderSystem::BuildViewDecalsClusters(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderViewEntryContext& context) const
{
	SPT_PROFILER_FUNCTION();

	const RenderSceneDecals& sceneDecals = renderScene.decals;
	SPT_CHECK(sceneDecals.GetSlotsNum() > 0u);

	SPT_RG_DIAGNOSTICS_SCOPE(graphBuilder, "Decals Clusters");

	const RenderViewEntryDelegates::PrepareMaterialsPassData& prepareMaterialsData = context.Get<RenderViewEntryDelegates::PrepareMaterialsPassData>();

	const math::Vector2u renderingRes     = viewSpec.GetRenderingRes();
	const math::Vector2u clustersTilesNum = math::Utils::DivideCeil(renderingRes, math::Vector2u(decals_constants::clusterTileSize, decals_constants::clusterTileSize));
	const Uint32 clustersNum              = clustersTilesNum.x() * clustersTilesNum.y() * decals_constants::clusterSlicesNum;

	const math::Vector2u fineClustersTilesNum = math::Utils::DivideCeil(renderingRes, math::Vector2u(decals_constants::clusterFineTileSize, decals_constants::clusterFineTileSize));
	const Uint32 fineClustersNum              = fineClustersTilesNum.x() * fineClustersTilesNum.y() * decals_constants::clusterSlicesNum;

	const rg::RGBufferViewHandle decals = graphBuilder.AcquireExternalBufferView(sceneDecals.GetGPUDecals()->GetFullView());

	const rg::RGBufferViewHandle fineClustersMasks = graphBuilder.CreateBufferView(RG_DEBUG_NAME("Decal Fine Clusters Masks"), rhi::BufferDefinition(fineClustersNum * decalFineClusterMaskWordsNum * sizeof(Uint32), rhi::EBufferUsage::Storage), rhi::EMemoryUsage::GPUOnly);
	const rg::RGBufferViewHandle clustersDecals    = graphBuilder.CreateBufferView(RG_DEBUG_NAME("Decal Clusters Decals"), rhi::BufferDefinition(clustersNum * decals_constants::maxDecalsPerCluster * sizeof(Uint32), rhi::EBufferUsage::Storage), rhi::EMemoryUsage::GPUOnly);
	const rg::RGBufferViewHandle clustersDecalsNum = graphBuilder.CreateBufferView(RG_DEBUG_NAME("Decal Clusters Decals Num"), rhi::BufferDefinition(clustersNum * sizeof(Uint32), lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst)), rhi::EMemoryUsage::GPUOnly);

	// Decals are appended with atomics and entries after decals num are never written
	clustersDecals->SetNonDeterministic();
	// Only masks of fine clusters with surfaces and words with decals are written
	fineClustersMasks->SetNonDeterministic();

	graphBuilder.FillBuffer(RG_DEBUG_NAME("Clear Decal Clusters"), clustersDecalsNum, 0u, clustersNum * sizeof(Uint32), 0u);

	const math::Vector2f hiZRes          = prepareMaterialsData.hiZ->GetResolution2D().cast<Real32>();
	const math::Vector2f invRenderingRes = renderingRes.cast<Real32>().cwiseInverse();

	AssignDecalsToClustersConstants assignConstants;
	assignConstants.decals              = decals;
	assignConstants.nearestDepthMips    = prepareMaterialsData.nearestDepthMips;
	assignConstants.hiZ                 = prepareMaterialsData.hiZ;
	assignConstants.hiZRes              = hiZRes;
	assignConstants.rwClustersDecals    = clustersDecals;
	assignConstants.rwClustersDecalsNum = clustersDecalsNum;
	assignConstants.clustersTilesNum    = clustersTilesNum;
	assignConstants.renderingRes        = renderingRes.cast<Real32>();
	assignConstants.invRenderingRes     = invRenderingRes;
	assignConstants.slotsNum            = sceneDecals.GetSlotsNum();
	assignConstants.clusterSlicesNum    = decals_constants::clusterSlicesNum;
	assignConstants.maxDistance         = decals_constants::maxDistance;

	graphBuilder.Dispatch(RG_DEBUG_NAME("Assign Decals To Clusters"),
						  AssignDecalsToClustersPSO::pso,
						  math::Vector3u(math::Utils::DivideCeil(sceneDecals.GetSlotsNum(), 64u), 1u, 1u),
						  rg::ShaderParams(assignConstants));

	SortDecalClustersConstants sortConstants;
	sortConstants.rwClustersDecals    = clustersDecals;
	sortConstants.rwClustersDecalsNum = clustersDecalsNum;

	graphBuilder.Dispatch(RG_DEBUG_NAME("Sort Decal Clusters"),
						  SortDecalClustersPSO::pso,
						  math::Vector3u(clustersNum, 1u, 1u),
						  rg::ShaderParams(sortConstants));

	BuildDecalFineClustersMasksConstants masksConstants;
	masksConstants.decals               = decals;
	masksConstants.clustersDecals       = clustersDecals;
	masksConstants.clustersDecalsNum    = clustersDecalsNum;
	masksConstants.nearestDepthMips     = prepareMaterialsData.nearestDepthMips;
	masksConstants.hiZ                  = prepareMaterialsData.hiZ;
	masksConstants.hiZRes               = hiZRes;
	masksConstants.rwFineClustersMasks  = fineClustersMasks;
	masksConstants.clustersTilesNum     = clustersTilesNum;
	masksConstants.fineClustersTilesNum = fineClustersTilesNum;
	masksConstants.invRenderingRes      = invRenderingRes;
	masksConstants.clusterSlicesNum     = decals_constants::clusterSlicesNum;
	masksConstants.maxDistance          = decals_constants::maxDistance;

	graphBuilder.Dispatch(RG_DEBUG_NAME("Build Decal Fine Clusters Masks"),
						  BuildDecalFineClustersMasksPSO::pso,
						  math::Vector3u(clustersNum, 1u, 1u),
						  rg::ShaderParams(masksConstants));

	GPUDecalsViewData viewData;
	viewData.decals               = decals;
	viewData.clustersDecals       = clustersDecals;
	viewData.clustersDecalsNum    = clustersDecalsNum;
	viewData.fineClustersMasks    = fineClustersMasks;
	viewData.clustersTilesNum     = clustersTilesNum;
	viewData.fineClustersTilesNum = fineClustersTilesNum;
	viewData.clusterSlicesNum     = decals_constants::clusterSlicesNum;
	viewData.maxDistance          = decals_constants::maxDistance;

	viewSpec.GetShadingViewContext().decals = graphBuilder.CreateGPUData(viewData);
}

} // spt::rsc
