#include "ParticipatingMediaViewRenderSystem.h"
#include "RenderGraphBuilder.h"
#include "Utils/SceneRenderingTypes.h"
#include "Utils/ViewRenderingSpec.h"
#include "SceneRenderSystems/DDGI/DDGIRenderSystem.h"
#include "ShaderStructs/ShaderStructs.h"
#include "RenderScene.h"
#include "Pipelines/PSOsLibraryTypes.h"
#include "SceneRenderSystems/Lights/ViewShadingInput.h"
#include "EngineFrame.h"
#include "Sequences.h"
#include "SceneRenderSystems/Atmosphere/Clouds/VolumetricCloudsTypes.h"
#include "SceneRenderSystems/Atmosphere/AtmosphereRenderSystem.h"


namespace spt::rsc
{

SPT_REGISTER_VIEW_RENDER_SYSTEM(ParticipatingMediaViewRenderSystem)

BEGIN_SHADER_STRUCT(VolumetricFogConstants)
	SHADER_STRUCT_FIELD(math::Vector3u,                    fogGridRes)
	SHADER_STRUCT_FIELD(Real32,                            fogNearPlane)
	SHADER_STRUCT_FIELD(math::Vector3f,                    fogGridInvRes)
	SHADER_STRUCT_FIELD(Real32,                            fogFarPlane)
	SHADER_STRUCT_FIELD(Uint32,                            localLightsScatteringMaxDepth)
	SHADER_STRUCT_FIELD(Real32,                            localLightsScatteringWNormalization)
	SHADER_STRUCT_FIELD(Uint32,                            frameIdx)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,         depthTexture)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,         hiZTexture)
	SHADER_STRUCT_FIELD(math::Vector2f,                    hiZResolution)
END_SHADER_STRUCT();


struct VolumetricFogRenderingParams
{
	rdr::GPUPtr<VolumetricFogConstants> volumetricFogData;
};


namespace tile_min_depth
{

BEGIN_SHADER_STRUCT(TileMinDepthConstants)
	SHADER_STRUCT_FIELD(math::Vector2f,            depthInvRes)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>, depthTexture)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<Real32>, outMinDepthTexture)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(RenderTileMinDepthPSO, "Sculptor/RenderStages/VolumetricFog/RenderTileMinDepth.hlsl", TileMinDepthCS);


rg::RGTextureViewHandle RenderTileMinDepth(rg::RenderGraphBuilder& graphBuilder, rg::RGTextureViewHandle depthTexture, math::Vector2u tileSize)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(tileSize == math::Vector2u(8u, 8u)); // optimized only for 8x8 tiles

	const math::Vector2u tilesNum = math::Utils::DivideCeil(depthTexture->GetResolution2D(), tileSize);

	const rg::RGTextureViewHandle minDepthTexture = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Min Depth Texture"),
																				   rg::TextureDef(tilesNum, rhi::EFragmentFormat::R32_S_Float));

	TileMinDepthConstants shaderConstants;
	shaderConstants.depthInvRes        = depthTexture->GetResolution2D().cast<Real32>().cwiseInverse();
	shaderConstants.depthTexture       = depthTexture;
	shaderConstants.outMinDepthTexture = minDepthTexture;

	const math::Vector2u groupSize = math::Vector2u(16u, 8u); // 8x4 threads, each loads 2x2 quads

	graphBuilder.Dispatch(RG_DEBUG_NAME("Render Tile Min Depth"),
						  RenderTileMinDepthPSO::pso,
						  math::Utils::DivideCeil(depthTexture->GetResolution2D(), groupSize),
						  rg::ShaderParams(shaderConstants));

	return minDepthTexture;
}

} // tile_min_depth


namespace fog_volumes_clusters
{

// Must match FOG_VOLUMES_CLUSTER_TILE_SIZE (in froxels)
static constexpr Uint32 tileSize = 8u;
// Must match FOG_VOLUMES_CLUSTER_SLICES (in froxel slices)
static constexpr Uint32 slicesPerCluster = 4u;
// Must match MAX_FOG_VOLUMES_PER_CLUSTER
static constexpr Uint32 maxVolumesPerCluster = 32u;

// Groups of the participating media pass must lie in one cluster, so its loop over cluster volumes is uniform
SPT_STATIC_CHECK(tileSize % 4u == 0u && slicesPerCluster % 4u == 0u);


struct FogVolumesClusters
{
	rg::RGBufferViewHandle fogVolumes;
	rg::RGBufferViewHandle clustersVolumes;
	rg::RGBufferViewHandle clustersVolumesNum;
	math::Vector2u         clustersTilesNum;
};


BEGIN_SHADER_STRUCT(AssignFogVolumesToClustersConstants)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<GPUFogVolume>, fogVolumes)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<Uint32>,     rwClustersVolumes)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<Uint32>,     rwClustersVolumesNum)
	SHADER_STRUCT_FIELD(math::Vector2u,                    clustersTilesNum)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(AssignFogVolumesToClustersPSO, "Sculptor/RenderStages/VolumetricFog/AssignFogVolumesToClusters.hlsl", AssignFogVolumesToClustersCS);


BEGIN_SHADER_STRUCT(SortFogVolumesClustersConstants)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<Uint32>, rwClustersVolumes)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<Uint32>, rwClustersVolumesNum)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(SortFogVolumesClustersPSO, "Sculptor/RenderStages/VolumetricFog/SortFogVolumesClusters.hlsl", SortFogVolumesClustersCS);


static FogVolumesClusters Build(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, const VolumetricFogParams& fogParams, const VolumetricFogRenderingParams& fogRenderingParams)
{
	SPT_PROFILER_FUNCTION();

	const RenderSceneFogVolumes& sceneFogVolumes = renderScene.fogVolumes;
	// Assign pass dispatches a group per slot, and 65535 is the minimum maxComputeWorkGroupCount guaranteed by Vulkan
	SPT_CHECK(sceneFogVolumes.GetSlotsNum() > 0u && sceneFogVolumes.GetSlotsNum() <= 65535u);
	SPT_CHECK(fogParams.volumetricFogResolution.z() % slicesPerCluster == 0u);

	SPT_RG_DIAGNOSTICS_SCOPE(graphBuilder, "Fog Volumes Clusters");

	const math::Vector2u fogGridResXY     = fogParams.volumetricFogResolution.head<2>();
	const math::Vector2u clustersTilesNum = math::Utils::DivideCeil(fogGridResXY, math::Vector2u(tileSize, tileSize));
	const Uint32 clustersNum              = clustersTilesNum.x() * clustersTilesNum.y() * (fogParams.volumetricFogResolution.z() / slicesPerCluster);

	FogVolumesClusters clusters;
	clusters.fogVolumes         = graphBuilder.AcquireExternalBufferView(sceneFogVolumes.GetGPUVolumes()->GetFullView());
	clusters.clustersVolumes    = graphBuilder.CreateBufferView(RG_DEBUG_NAME("Fog Volumes Clusters Volumes"), rhi::BufferDefinition(clustersNum * maxVolumesPerCluster * sizeof(Uint32), rhi::EBufferUsage::Storage), rhi::EMemoryUsage::GPUOnly);
	clusters.clustersVolumesNum = graphBuilder.CreateBufferView(RG_DEBUG_NAME("Fog Volumes Clusters Volumes Num"), rhi::BufferDefinition(clustersNum * sizeof(Uint32), lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst)), rhi::EMemoryUsage::GPUOnly);
	clusters.clustersTilesNum   = clustersTilesNum;

	// Volumes are appended with atomics and entries after volumes num are never written
	clusters.clustersVolumes->SetNonDeterministic();

	graphBuilder.FillBuffer(RG_DEBUG_NAME("Clear Fog Volumes Clusters"), clusters.clustersVolumesNum, 0u, clustersNum * sizeof(Uint32), 0u);

	AssignFogVolumesToClustersConstants assignConstants;
	assignConstants.fogVolumes           = clusters.fogVolumes;
	assignConstants.rwClustersVolumes    = clusters.clustersVolumes;
	assignConstants.rwClustersVolumesNum = clusters.clustersVolumesNum;
	assignConstants.clustersTilesNum     = clustersTilesNum;

	graphBuilder.Dispatch(RG_DEBUG_NAME("Assign Fog Volumes To Clusters"),
						  AssignFogVolumesToClustersPSO::pso,
						  math::Vector3u(sceneFogVolumes.GetSlotsNum(), 1u, 1u),
						  rg::ShaderParams(assignConstants, fogRenderingParams.volumetricFogData));

	SortFogVolumesClustersConstants sortConstants;
	sortConstants.rwClustersVolumes    = clusters.clustersVolumes;
	sortConstants.rwClustersVolumesNum = clusters.clustersVolumesNum;

	graphBuilder.Dispatch(RG_DEBUG_NAME("Sort Fog Volumes Clusters"),
						  SortFogVolumesClustersPSO::pso,
						  math::Vector3u(clustersNum, 1u, 1u),
						  rg::ShaderParams(sortConstants));

	return clusters;
}

} // fog_volumes_clusters


namespace participating_media
{

BEGIN_SHADER_STRUCT(RenderParticipatingMediaParams)
	SHADER_STRUCT_FIELD(math::Vector3f,                    constantFogAlbedo)
	SHADER_STRUCT_FIELD(Real32,                            constantFogDensity)
	SHADER_STRUCT_FIELD(Real32,                            constantFogExtinction)
	SHADER_STRUCT_FIELD(Real32,                            fogHeightFalloff)
	SHADER_STRUCT_FIELD(math::Vector3f,                    extinctionTint)
	SHADER_STRUCT_FIELD(gfx::UAVTexture3D<Uint32>,         extinctionTexture)
	SHADER_STRUCT_FIELD(gfx::UAVTexture3D<math::Vector4f>, albedoTexture)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<GPUFogVolume>,    fogVolumes)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<Uint32>,          clustersVolumes)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<Uint32>,          clustersVolumesNum)
	SHADER_STRUCT_FIELD(math::Vector2u,                    clustersTilesNum)
	SHADER_STRUCT_FIELD(Bool,                              hasFogVolumes)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(RenderParticipatingMediaPSO, "Sculptor/RenderStages/VolumetricFog/RenderParticipatingMedia.hlsl", ParticipatingMediaCS);


static void Render(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, const HeightFogParams& heightFogParams, const VolumetricFogParams& fogParams, const VolumetricFogRenderingParams& fogRenderingParams)
{
	SPT_PROFILER_FUNCTION();

	RenderParticipatingMediaParams pariticipatingMediaParams;
	pariticipatingMediaParams.constantFogAlbedo     = heightFogParams.albedo;
	pariticipatingMediaParams.constantFogDensity    = heightFogParams.density;
	pariticipatingMediaParams.constantFogExtinction = heightFogParams.extinction;
	pariticipatingMediaParams.fogHeightFalloff      = heightFogParams.heightFalloff;
	pariticipatingMediaParams.extinctionTint        = heightFogParams.extinctionTint;
	pariticipatingMediaParams.extinctionTexture     = fogParams.extinctionTextureView;
	pariticipatingMediaParams.albedoTexture         = fogParams.albedoTextureView;
	pariticipatingMediaParams.hasFogVolumes         = renderScene.fogVolumes.volumes.GetNum() > 0u;
	if (pariticipatingMediaParams.hasFogVolumes)
	{
		const fog_volumes_clusters::FogVolumesClusters clusters = fog_volumes_clusters::Build(graphBuilder, renderScene, fogParams, fogRenderingParams);

		pariticipatingMediaParams.fogVolumes         = clusters.fogVolumes;
		pariticipatingMediaParams.clustersVolumes    = clusters.clustersVolumes;
		pariticipatingMediaParams.clustersVolumesNum = clusters.clustersVolumesNum;
		pariticipatingMediaParams.clustersTilesNum   = clusters.clustersTilesNum;
	}

	const math::Vector3u dispatchSize = math::Utils::DivideCeil(fogParams.volumetricFogResolution, math::Vector3u(4u, 4u, 4u));

	graphBuilder.Dispatch(RG_DEBUG_NAME("Render Participating Media"),
						  RenderParticipatingMediaPSO::pso,
						  dispatchSize,
						  rg::ShaderParams(pariticipatingMediaParams, fogRenderingParams.volumetricFogData));
}

} // participating_media

namespace shadow_term
{

BEGIN_SHADER_STRUCT(VolumetricFogShadowTermConstants)
	SHADER_STRUCT_FIELD(math::Matrix4f,            cloudsTransmittanceMapViewProj)
	SHADER_STRUCT_FIELD(Bool,                      hasCloudsTransmittanceMap)
	SHADER_STRUCT_FIELD(Bool,                      hasValidHistory)
	SHADER_STRUCT_FIELD(Real32,                    accumulationCurrentFrameWeight)
	SHADER_STRUCT_FIELD(gfx::UAVTexture3D<Real32>, rwDirLightShadowTerm)
	SHADER_STRUCT_FIELD(gfx::SRVTexture3D<Real32>, historyDirLightShadowTerm)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>, cloudsTransmittanceMap)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(DirectionalLightShadowTermPSO, "Sculptor/RenderStages/VolumetricFog/ComputeDirectionalLightShadowTerm.hlsl", ComputeDirectionalLightShadowTermCS);


static void Render(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const ViewRenderingSpec& viewSpec, const VolumetricFogParams& fogParams, const VolumetricFogRenderingParams& fogRenderingParams)
{
	SPT_PROFILER_FUNCTION();

	const AtmosphereRenderSystem& atmosphereRenderSystem = rendererInterface.GetRenderSystemChecked<AtmosphereRenderSystem>();

	const clouds::CloudsTransmittanceMap* transmittanceMap = atmosphereRenderSystem.AreVolumetricCloudsEnabled() ? &atmosphereRenderSystem.GetCloudsTransmittanceMap() : nullptr;

	VolumetricFogShadowTermConstants shadowTermConstants;
	shadowTermConstants.hasValidHistory                = fogParams.historyDirectionalLightShadowTerm.IsValid();
	shadowTermConstants.accumulationCurrentFrameWeight = 0.2f;

	if (transmittanceMap)
	{
		shadowTermConstants.cloudsTransmittanceMapViewProj = transmittanceMap->viewProjectionMatrix;
		shadowTermConstants.hasCloudsTransmittanceMap      = true;
	}

	shadowTermConstants.rwDirLightShadowTerm      = fogParams.directionalLightShadowTerm;
	shadowTermConstants.historyDirLightShadowTerm = fogParams.historyDirectionalLightShadowTerm;

	if (transmittanceMap)
	{
		shadowTermConstants.cloudsTransmittanceMap = transmittanceMap->cloudsTransmittanceTexture;
	}

	const math::Vector3u dispatchSize = math::Utils::DivideCeil(fogParams.volumetricFogResolution, math::Vector3u(4u, 4u, 4u));

	graphBuilder.Dispatch(RG_DEBUG_NAME("Compute Directional Light Shadow Term"),
						  DirectionalLightShadowTermPSO::pso,
						  dispatchSize,
						  rg::ShaderParams(shadowTermConstants, fogRenderingParams.volumetricFogData));
}

} // shadow_term

namespace in_scattering
{

namespace indirect
{

BEGIN_SHADER_STRUCT(IndirectInScatteringConstants)
	SHADER_STRUCT_FIELD(math::Vector3f,                    indirectGridRes)
	SHADER_STRUCT_FIELD(gfx::UAVTexture3D<math::Vector3f>, inScatteringTexture)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(IndirectInScatteringPSO, "Sculptor/RenderStages/VolumetricFog/ComputeIndirectInScattering.hlsl", ComputeIndirectInScatteringCS);


static Bool Render(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const ViewRenderingSpec& viewSpec, const VolumetricFogParams& fogParams, const VolumetricFogRenderingParams& fogRenderingParams)
{
	SPT_PROFILER_FUNCTION();

	const ddgi::DDGIRenderSystem* ddgiRenderSystem = rendererInterface.GetRenderSystem<ddgi::DDGIRenderSystem>();
	const rdr::GPUPtr<ddgi::DDGIGPUScene>& ddgiGPUScene = ddgiRenderSystem && ddgiRenderSystem->IsDDGIEnabled() ? ddgiRenderSystem->GetDDGIGPUScene() : nullptr;

	if (!ddgiGPUScene.IsValid())
	{
		graphBuilder.ClearTexture(RG_DEBUG_NAME("Clear Indirect In-Scattering Texture"), fogParams.indirectInScatteringTextureView, rhi::ClearColor(0.f, 0.f, 0.f, 0.f));
		return false;
	}

	const math::Vector3u indirectInScatteringRes = fogParams.indirectInScatteringTextureView->GetResolution();

	IndirectInScatteringConstants indirectInScatteringConstants;
	indirectInScatteringConstants.indirectGridRes     = indirectInScatteringRes.cast<Real32>();
	indirectInScatteringConstants.inScatteringTexture = fogParams.indirectInScatteringTextureView;

	const math::Vector3u dispatchSize = math::Utils::DivideCeil(indirectInScatteringRes, math::Vector3u(4u, 4u, 4u));

	graphBuilder.Dispatch(RG_DEBUG_NAME("Compute Indirect In-Scattering"),
						  IndirectInScatteringPSO::pso,
						  dispatchSize,
						  rg::ShaderParams(indirectInScatteringConstants,
												 fogRenderingParams.volumetricFogData,
												 ddgiGPUScene));

	return true;
}

} // indirect

BEGIN_SHADER_STRUCT(VolumetricFogInScatteringParams)
	SHADER_STRUCT_FIELD(Real32,                            enableDirectionalLightsInScattering)
	SHADER_STRUCT_FIELD(Bool,                              enableIndirectInScattering)
	SHADER_STRUCT_FIELD(Bool,                              hasValidHistory)
	SHADER_STRUCT_FIELD(gfx::SRVTexture3D<Uint32>,         extinctionTexture)
	SHADER_STRUCT_FIELD(gfx::SRVTexture3D<math::Vector4f>, albedoTexture)
	SHADER_STRUCT_FIELD(gfx::SRVTexture3D<Real32>,         directionalLightShadowTerm)
	SHADER_STRUCT_FIELD(gfx::UAVTexture3D<math::Vector4f>, inScatteringTexture)
	SHADER_STRUCT_FIELD(gfx::SRVTexture3D<math::Vector3f>, indirectInScatteringTexture)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(InScatteringPSO, "Sculptor/RenderStages/VolumetricFog/ComputeInScattering.hlsl", ComputeInScatteringCS);


static void Render(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const ViewRenderingSpec& viewSpec, const VolumetricFogParams& fogParams, const VolumetricFogRenderingParams& fogRenderingParams)
{
	SPT_PROFILER_FUNCTION();

	const ViewSpecShadingParameters& shadingParams = viewSpec.GetBlackboard().Get<ViewSpecShadingParameters>();

	const Bool hasValidIndirectInScattering = indirect::Render(graphBuilder, rendererInterface, renderScene, viewSpec, fogParams, fogRenderingParams);

	VolumetricFogInScatteringParams inScatteringParams;
	inScatteringParams.enableDirectionalLightsInScattering   = viewSpec.GetSettings().volumetricFog.enableDirLightsInScattering;
	inScatteringParams.enableIndirectInScattering            = hasValidIndirectInScattering;
	inScatteringParams.hasValidHistory                       = fogParams.historyLocalLightsInScattering.IsValid();
	inScatteringParams.extinctionTexture                     = fogParams.extinctionTextureView;
	inScatteringParams.albedoTexture                         = fogParams.albedoTextureView;
	inScatteringParams.directionalLightShadowTerm            = fogParams.directionalLightShadowTerm;
	inScatteringParams.inScatteringTexture                   = fogParams.inScatteringTextureView;
	inScatteringParams.indirectInScatteringTexture           = fogParams.indirectInScatteringTextureView;

	const math::Vector3u dispatchSize = math::Utils::DivideCeil(fogParams.volumetricFogResolution, math::Vector3u(4u, 4u, 4u));

	graphBuilder.Dispatch(RG_DEBUG_NAME("Compute In-Scattering"),
						  InScatteringPSO::pso,
						  dispatchSize,
						  rg::ShaderParams(inScatteringParams, fogRenderingParams.volumetricFogData, shadingParams.viewShadingParams));
}

} // in_scattering

namespace integrate_in_scattering
{

BEGIN_SHADER_STRUCT(IntegrateInScatteringConstants)
	SHADER_STRUCT_FIELD(gfx::SRVTexture3D<math::Vector4f>, inScatteringTexture)
	SHADER_STRUCT_FIELD(gfx::SRVTexture3D<Uint32>,         extinctionTexture)
	SHADER_STRUCT_FIELD(gfx::UAVTexture3D<math::Vector4f>, integratedInScatteringTexture)
	SHADER_STRUCT_FIELD(gfx::UAVTexture3D<math::Vector3f>, integratedOpticalDepthTexture)
	SHADER_STRUCT_FIELD(Uint32,                            filterKernelSize)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(IntegrateInScatteringPSO, "Sculptor/RenderStages/VolumetricFog/IntegrateInScattering.hlsl", IntegrateInScatteringCS);


static void Render(rg::RenderGraphBuilder& graphBuilder, const VolumetricFogParams& fogParams, const VolumetricFogRenderingParams& fogRenderingParams, Uint32 filterKernelSize)
{
	SPT_PROFILER_FUNCTION();

	IntegrateInScatteringConstants integrateInScatteringParams;
	integrateInScatteringParams.inScatteringTexture           = fogParams.inScatteringTextureView;
	integrateInScatteringParams.extinctionTexture             = fogParams.extinctionTextureView;
	integrateInScatteringParams.integratedInScatteringTexture = fogParams.integratedInScatteringTextureView;
	integrateInScatteringParams.integratedOpticalDepthTexture = fogParams.integratedOpticalDepthTextureView;
	integrateInScatteringParams.filterKernelSize              = filterKernelSize;

	const math::Vector3u dispatchElements = math::Vector3u(fogParams.volumetricFogResolution.x(), fogParams.volumetricFogResolution.y(), 1u);
	const math::Vector3u dispatchSize = math::Utils::DivideCeil(dispatchElements, math::Vector3u(8u, 8u, 1u));

	graphBuilder.Dispatch(RG_DEBUG_NAME("Integrate In-Scattering"),
						  IntegrateInScatteringPSO::pso,
						  dispatchSize,
						  rg::ShaderParams(integrateInScatteringParams, fogRenderingParams.volumetricFogData));
}

} // integrate_in_scattering

namespace filter_in_scattering
{

static constexpr Uint32 maxKernelSize  = 10u; // Max of VolumetricFogSettings::blurKernelSize
static constexpr Uint32 slicesPerGroup = 2u;


BEGIN_SHADER_STRUCT(FilterInScatteringConstants)
	SHADER_STRUCT_FIELD(SPT_SINGLE_ARG(lib::StaticArray<Real32, maxKernelSize + 1u>), weights)
	SHADER_STRUCT_FIELD(gfx::SRVTexture3D<math::Vector4f>,                            inScatteringTexture)
	SHADER_STRUCT_FIELD(gfx::SRVTexture3D<math::Vector3f>,                            opticalDepthTexture)
	SHADER_STRUCT_FIELD(gfx::UAVTexture3D<math::Vector4f>,                            rwInScatteringTexture)
	SHADER_STRUCT_FIELD(gfx::UAVTexture3D<math::Vector3f>,                            rwOpticalDepthTexture)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(FilterInScatteringPermutation)
	SHADER_STRUCT_FIELD(Uint32,         KERNEL_SIZE)
	SHADER_STRUCT_FIELD(Bool,           TONEMAPPED)
	SHADER_STRUCT_FIELD_DEFAULT(Uint32, SLICES_PER_GROUP, slicesPerGroup)
END_SHADER_STRUCT();


COMPUTE_PSO(FilterInScatteringPSO)
{
	COMPUTE_SHADER("Sculptor/RenderStages/VolumetricFog/FilterIntegratedInScattering.hlsl", FilterIntegratedInScatteringCS);

	PERMUTATION_DOMAIN(FilterInScatteringPermutation);

	static void PrecachePSOs(rdr::PSOCompilerInterface& compiler, const rdr::PSOPrecacheParams& params)
	{
		const VolumetricFogSettings defaultSettings;
		CompilePermutation(compiler, FilterInScatteringPermutation{ .KERNEL_SIZE = defaultSettings.blurKernelSize, .TONEMAPPED = defaultSettings.blurTonemapped });
	}
};

static void Render(rg::RenderGraphBuilder& graphBuilder, const VolumetricFogSettings& fogSettings, VolumetricFogParams& fogParams, const VolumetricFogRenderingParams& fogRenderingParams)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(fogSettings.blurKernelSize <= maxKernelSize);
	SPT_CHECK(fogParams.volumetricFogResolution.z() % slicesPerGroup == 0u);

	const rg::RGTextureViewHandle filteredInScattering = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Filtered Integrated In-Scattering Texture"),
																						rg::TextureDef(fogParams.volumetricFogResolution, fogParams.integratedInScatteringTextureView->GetFormat()));
	const rg::RGTextureViewHandle filteredOpticalDepth = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Filtered Integrated Optical Depth Texture"),
																						rg::TextureDef(fogParams.volumetricFogResolution, fogParams.integratedOpticalDepthTextureView->GetFormat()));

	FilterInScatteringConstants shaderConstants;
	shaderConstants.inScatteringTexture   = fogParams.integratedInScatteringTextureView;
	shaderConstants.opticalDepthTexture   = fogParams.integratedOpticalDepthTextureView;
	shaderConstants.rwInScatteringTexture = filteredInScattering;
	shaderConstants.rwOpticalDepthTexture = filteredOpticalDepth;

	Real32 weightsSum = 0.f;
	for (Uint32 offset = 0u; offset <= fogSettings.blurKernelSize; ++offset)
	{
		shaderConstants.weights[offset] = std::exp(-0.5f * static_cast<Real32>(offset * offset) / (fogSettings.blurSigma * fogSettings.blurSigma));
		weightsSum += offset == 0u ? shaderConstants.weights[offset] : 2.f * shaderConstants.weights[offset];
	}
	for (Uint32 offset = 0u; offset <= fogSettings.blurKernelSize; ++offset)
	{
		shaderConstants.weights[offset] /= weightsSum;
	}

	graphBuilder.Dispatch(RG_DEBUG_NAME("Filter Integrated In-Scattering"),
						  FilterInScatteringPSO::GetPermutation(FilterInScatteringPermutation{ .KERNEL_SIZE = fogSettings.blurKernelSize, .TONEMAPPED = fogSettings.blurTonemapped }),
						  math::Utils::DivideCeil(fogParams.volumetricFogResolution, math::Vector3u(8u, 8u, slicesPerGroup)),
						  rg::ShaderParams(shaderConstants, fogRenderingParams.volumetricFogData));

	fogParams.integratedInScatteringTextureView = filteredInScattering;
	fogParams.integratedOpticalDepthTextureView = filteredOpticalDepth;
}

} // filter_in_scattering

ParticipatingMediaViewRenderSystem::ParticipatingMediaViewRenderSystem(RenderView& inRenderView)
	: Super(inRenderView)
	, m_directionalLightShadowTerm(RENDERER_RESOURCE_NAME("Directional Light Shadow Term"))
{
	rhi::TextureDefinition shadowTermDef;
	shadowTermDef.format = rhi::EFragmentFormat::R16_UN_Float;
	shadowTermDef.usage = lib::Flags(rhi::ETextureUsage::SampledTexture, rhi::ETextureUsage::StorageTexture);
	m_directionalLightShadowTerm.SetDefinition(shadowTermDef);
}

void ParticipatingMediaViewRenderSystem::BeginFrame(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, ViewRenderingSpec& viewSpec)
{
	SPT_PROFILER_FUNCTION();

	Super::BeginFrame(graphBuilder, renderScene, viewSpec);

	m_sceneFogSettings = &renderScene.settings.fog;
	m_sunDirection     = renderScene.lighting.GetDirectionalLight().direction;

	viewSpec.GetRenderViewEntry(ERenderViewEntry::RenderParticipatingMedia).AddRawMember(this, &ParticipatingMediaViewRenderSystem::RenderParticipatingMedia);
}

const VolumetricFogParams& ParticipatingMediaViewRenderSystem::GetVolumetricFogParams() const
{
	return m_volumetricFogParams;
}

HeightFogParams ParticipatingMediaViewRenderSystem::GetHeightFogParams() const
{
	return CreateHeightFogParams(*m_sceneFogSettings, m_sunDirection);
}

HeightFogParams ParticipatingMediaViewRenderSystem::CreateHeightFogParams(const HeightFogSettings& fogSettings, const math::Vector3f& sunDirection)
{
	const Real32 sunElevation = math::Utils::RadiansToDegrees(std::asin(std::clamp(-sunDirection.normalized().z(), -1.f, 1.f)));

	// Key ranges don't overlap, so keys stay in order also while their elevations are edited
	const HeightFogKey* keys[]          = { &fogSettings.horizon, &fogSettings.lowSun, &fogSettings.highSun };
	const Real32        keyElevations[] = { std::clamp(fogSettings.horizon.sunElevation, -10.f, 10.f),
											std::clamp(fogSettings.lowSun.sunElevation,   10.f, 30.f),
											std::clamp(fogSettings.highSun.sunElevation,  30.f, 90.f) };

	// Below the first and above the last key, that key is used as is. Between two keys only their blend factor is in (0, 1)
	HeightFogKey key = *keys[0];
	for (Uint32 keyIdx = 1u; keyIdx < std::size(keys); ++keyIdx)
	{
		const HeightFogKey& next = *keys[keyIdx];
		const Real32 x = std::clamp((sunElevation - keyElevations[keyIdx - 1u]) / std::max(keyElevations[keyIdx] - keyElevations[keyIdx - 1u], 0.001f), 0.f, 1.f);
		const Real32 t = x * x * (3.f - 2.f * x);
		key.densityScale     += (next.densityScale - key.densityScale) * t;
		key.extinction       += (next.extinction - key.extinction) * t;
		key.albedo           += (next.albedo - key.albedo) * t;
		key.heightAbsorption += (next.heightAbsorption - key.heightAbsorption) * t;
		key.phaseAnisotropy  += (next.phaseAnisotropy - key.phaseAnisotropy) * t;
	}

	const math::Vector3f extinction = key.extinction.cwiseMax(0.001f);
	const Real32 greyExtinction = static_cast<Real32>(extinction.cast<Real64>().mean());

	HeightFogParams heightFogParams;
	heightFogParams.density              = fogSettings.globalDensity * key.densityScale;
	heightFogParams.extinction           = greyExtinction;
	heightFogParams.extinctionTint       = extinction / greyExtinction;
	heightFogParams.albedo               = key.albedo;
	heightFogParams.heightFalloff        = fogSettings.heightFalloff;
	heightFogParams.absorptionPercentage = key.heightAbsorption;
	heightFogParams.phaseAnisotropy      = key.phaseAnisotropy;
	return heightFogParams;
}

void ParticipatingMediaViewRenderSystem::RenderParticipatingMedia(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderViewEntryContext& context)
{
	SPT_PROFILER_FUNCTION();

	SPT_RG_DIAGNOSTICS_SCOPE(graphBuilder, "Participating Media");

	const rsc::RenderView& renderView = viewSpec.GetRenderView();
	const math::Vector2u renderingRes = viewSpec.GetRenderingRes();

	const VolumetricFogSettings& fogSettings = viewSpec.GetSettings().volumetricFog;

	const Uint32 volumetricTileSize = 8u;

	const math::Vector2u volumetricTileRes(volumetricTileSize, volumetricTileSize);
	const math::Vector2u volumetricTilesNum = math::Utils::DivideCeil(renderingRes, volumetricTileRes);

	const Uint32 volumetricFogZRes = 128u;
	const Uint32 volumetricFogLocalLightsZRes = 80u;

	const math::Vector3u volumetricFogRes(volumetricTilesNum.x(), volumetricTilesNum.y(), volumetricFogZRes);
	const math::Vector3u localInScatteringRes(volumetricTilesNum.x(), volumetricTilesNum.y(), volumetricFogLocalLightsZRes);

	m_directionalLightShadowTerm.Update(volumetricFogRes);

	const rg::RGTextureViewHandle extinctionTextureView = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Participating Media Extinction Texture"), rg::TextureDef(volumetricFogRes, rhi::EFragmentFormat::R32_U_Int));
	const rg::RGTextureViewHandle albedoTextureView     = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Participating Media Albedo Texture"), rg::TextureDef(volumetricFogRes, rhi::EFragmentFormat::RGBA8_UN_Float));

	const rg::RGTextureViewHandle integratedInScatteringTextureView = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Integrated In-Scattering Texture"), rg::TextureDef(volumetricFogRes, rhi::EFragmentFormat::RGBA16_S_Float));
	const rg::RGTextureViewHandle integratedOpticalDepthTextureView = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Integrated Optical Depth Texture"), rg::TextureDef(volumetricFogRes, rhi::EFragmentFormat::B10G11R11_U_Float));

	const rg::RGTextureViewHandle inScatteringTextureView = graphBuilder.CreateTextureView(RG_DEBUG_NAME("In-Scattering Texture"), rg::TextureDef(volumetricFogRes, rhi::EFragmentFormat::RGBA16_S_Float));

	const rg::RGTextureViewHandle depthTexture = viewSpec.GetShadingViewContext().depth;

	const math::Vector3u indirectInScatteringRes = math::Utils::DivideCeil(volumetricFogRes, math::Vector3u(2u, 2u, 1u));

	rg::RGTextureViewHandle indirectInScatteringTexture = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Indirect In Scattering Texture"),
																						 rg::TextureDef(indirectInScatteringRes, rhi::EFragmentFormat::B10G11R11_U_Float));

	const Uint32 frameIdx = viewSpec.GetFrameIdx();
	const Uint32 jitterSequenceIdx = (frameIdx & 7u);

	const math::Vector2f jitterSequence = math::Vector2f(math::Sequences::Halton<Real32>(jitterSequenceIdx, 2),
														 math::Sequences::Halton<Real32>(jitterSequenceIdx, 3));

	const math::Vector2f jitterValue = (jitterSequence - math::Vector2f::Constant(0.5f)).cwiseProduct(math::Vector2f::Constant(0.5f));
	const math::Vector2f jitter = jitterValue.cwiseProduct(volumetricFogRes.head<2>().cast<Real32>().cwiseInverse());

	VolumetricFogConstants fogConstants;
	fogConstants.fogNearPlane                        = renderView.GetNearPlane();
	fogConstants.fogFarPlane                         = fogSettings.farPlane;
	fogConstants.frameIdx                            = frameIdx;
	fogConstants.fogGridRes                          = volumetricFogRes;
	fogConstants.fogGridInvRes                       = volumetricFogRes.cast<Real32>().cwiseInverse();
	fogConstants.localLightsScatteringMaxDepth       = volumetricFogLocalLightsZRes;
	fogConstants.localLightsScatteringWNormalization = volumetricFogZRes / static_cast<Real32>(volumetricFogLocalLightsZRes);
	fogConstants.depthTexture                        = tile_min_depth::RenderTileMinDepth(graphBuilder, depthTexture, volumetricTileRes);
	fogConstants.hiZTexture                          = viewSpec.GetShadingViewContext().hiZ;
	fogConstants.hiZResolution                       = viewSpec.GetShadingViewContext().hiZ->GetResolution2D().cast<Real32>();

	const rg::RGTextureViewHandle dirLightShadowTerm = graphBuilder.AcquireExternalTextureView(m_directionalLightShadowTerm.GetCurrent());

	VolumetricFogRenderingParams fogRenderingParams;
	fogRenderingParams.volumetricFogData = graphBuilder.CreateGPUData(fogConstants);

	m_volumetricFogParams = VolumetricFogParams{};
	m_volumetricFogParams.extinctionTextureView             = extinctionTextureView;
	m_volumetricFogParams.albedoTextureView                 = albedoTextureView;
	m_volumetricFogParams.inScatteringTextureView           = inScatteringTextureView;
	m_volumetricFogParams.indirectInScatteringTextureView   = indirectInScatteringTexture;
	m_volumetricFogParams.integratedInScatteringTextureView = integratedInScatteringTextureView;
	m_volumetricFogParams.integratedOpticalDepthTextureView = integratedOpticalDepthTextureView;
	m_volumetricFogParams.volumetricFogResolution           = volumetricFogRes;
	m_volumetricFogParams.directionalLightShadowTerm        = dirLightShadowTerm;
	m_volumetricFogParams.historyDirectionalLightShadowTerm = graphBuilder.TryAcquireExternalTextureView(m_directionalLightShadowTerm.GetHistory());
	m_volumetricFogParams.nearPlane                         = renderView.GetNearPlane();
	m_volumetricFogParams.farPlane                          = fogSettings.farPlane;

	const HeightFogParams heightFogParams = GetHeightFogParams();

	participating_media::Render(graphBuilder, renderScene, heightFogParams, m_volumetricFogParams, fogRenderingParams);

	shadow_term::Render(graphBuilder, rendererInterface, renderScene, viewSpec, m_volumetricFogParams, fogRenderingParams);

	in_scattering::Render(graphBuilder, rendererInterface, renderScene, viewSpec, m_volumetricFogParams, fogRenderingParams);

	integrate_in_scattering::Render(graphBuilder, m_volumetricFogParams, fogRenderingParams, fogSettings.enableBlur ? fogSettings.blurKernelSize : 0u);

	{
		RenderViewEntryDelegates::RenderAerialPerspectiveData apData;
		apData.fogParams = &m_volumetricFogParams;

		RenderViewEntryContext apContext;
		apContext.Bind(apData);
		viewSpec.GetRenderViewEntry(ERenderViewEntry::RenderAerialPerspective).Broadcast(graphBuilder, rendererInterface, renderScene, viewSpec, apContext);
	}

	if (fogSettings.enableBlur)
	{
		filter_in_scattering::Render(graphBuilder, fogSettings, INOUT m_volumetricFogParams, fogRenderingParams);
	}
}

} // spt::rsc
