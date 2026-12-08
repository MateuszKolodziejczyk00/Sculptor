#include "StochasticDIRenderer.h"
#include "RenderGraphBuilder.h"
#include "RenderScene.h"
#include "RenderSceneTypes.h"
#include "ShaderStructs.h"
#include "Bindless/BindlessTypes.h"
#include "Pipelines/PSOsLibraryTypes.h"
#include "Material.h"
#include "MaterialsSubsystem.h"
#include "StaticMeshes/RenderMesh.h"
#include "Utils/ScreenSpaceTracer.h"
#include "Utils/TransfersUtils.h"
#include "Utils/SceneRenderingTypes.h"
#include "Utils/ViewRenderingSpec.h"
#include "ResourcesManager.h"


namespace spt::rsc::stochastic_di
{

BEGIN_SHADER_STRUCT(EmissiveElement)
	SHADER_STRUCT_FIELD(RenderEntityGPUPtr,      entityPtr)
	SHADER_STRUCT_FIELD(SubmeshGPUPtr,           submeshPtr)
	SHADER_STRUCT_FIELD(mat::MaterialDataHandle, materialDataHandle)
	SHADER_STRUCT_FIELD(Uint16,                  emissiveMatFeatureID)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(EmissivesSampler)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<EmissiveElement>, emissives)
	SHADER_STRUCT_FIELD(Uint32,                            emissivesNum)
	SHADER_STRUCT_FIELD(Uint32,                            emissivesNum2)
END_SHADER_STRUCT();


static EmissivesSampler CreateEmissivesSampler(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& scene)
{
	SPT_PROFILER_FUNCTION();

	EmissivesSampler sampler;

	lib::DynamicArenaArray<rdr::HLSLStorage<EmissiveElement>> emissiveElements(rendererInterface.GetSceneRendererFrameArena());

	const auto processMesh = [&](const RetainedDrawHandle handle, const RetainedDraw& draw)
	{
		const lib::Span<const SubmeshRenderingDefinition> submeshes = draw.mesh.GetSubmeshes();

		MaterialSlotsChunk* currentSlotsChunk = scene.materials.slots.Get(draw.materialSlots);
		Uint32 matSlotInChunkIdx = 0u;

		for (Uint32 idx = 0; idx < submeshes.size(); ++idx)
		{
			const ecs::EntityHandle material = currentSlotsChunk->slots[matSlotInChunkIdx++];
			const mat::MaterialProxyComponent& materialProxy = material.get<mat::MaterialProxyComponent>();

			if (materialProxy.params.emissive)
			{
				EmissiveElement elem;
				elem.entityPtr            = GetInstanceGPUDataPtr(draw.instance);
				elem.submeshPtr           = draw.mesh.GetSubmeshesGPUPtr() + idx;
				elem.materialDataHandle   = materialProxy.GetMaterialDataHandle();
				elem.emissiveMatFeatureID = materialProxy.params.features.emissiveDataID;

				emissiveElements.EmplaceBack(elem);
			}

			if (matSlotInChunkIdx >= currentSlotsChunk->slots.size())
			{
				currentSlotsChunk = scene.materials.slots.Get(currentSlotsChunk->next);
				matSlotInChunkIdx = 0u;
			}
		}
	};

	scene.draws.draws.ForEach(processMesh);

	if (!emissiveElements.empty())
	{
		rhi::BufferDefinition bufferDef;
		bufferDef.size = sizeof(EmissiveElement) * emissiveElements.size();
		bufferDef.usage = lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst);
		lib::SharedRef<rdr::Buffer> emissivesBuffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("Stochastic DI Emissives"), bufferDef, rhi::EMemoryUsage::GPUOnly);
		rdr::UploadDataToBuffer(emissivesBuffer, 0u, reinterpret_cast<const Byte*>(emissiveElements.data()), emissiveElements.size() * sizeof(rdr::HLSLStorage<EmissiveElement>));

		sampler.emissives    = graphBuilder.AcquireExternalBufferView(emissivesBuffer->GetFullView());
		sampler.emissivesNum = static_cast<Uint32>(emissiveElements.size());
	}
	else
	{
		sampler.emissivesNum = 0u;
	}

	return sampler;
}

//////////////////////////////////////////////////////////////////////////////////////////////////
// Presample Emissives ===========================================================================

static constexpr Uint32 presampledPoolSize          = 64u * 1024u;
static constexpr Uint32 presamplingTileSize         = 64u;
static constexpr Uint32 presampledReservoirsPerTile = 1024u;

SPT_STATIC_CHECK_MSG(presampledReservoirsPerTile % 64u == 0u, "Each thread group of tiles presampling produces 64 reservoirs of a tile");

static constexpr Uint32 visibleSamplesTileSize = 8u;
static constexpr Uint32 visibleSamplesPerTile  = visibleSamplesTileSize * visibleSamplesTileSize;
// Matches max of StochasticDISettings::visibleSamples
static constexpr Uint32 maxVisibleSamples      = 8u;

SPT_STATIC_CHECK_MSG((presamplingTileSize / 2u) % visibleSamplesTileSize == 0u, "Light sampling groups (visible samples tiles) can't cross presampling tile centers, so all reservoirs of a group mix the same 4 presampled tiles");


BEGIN_SHADER_STRUCT(PackedEmissiveSample)
	SHADER_STRUCT_FIELD(math::Vector3f, location)
	SHADER_STRUCT_FIELD(Uint32,         packedLuminance)
	SHADER_STRUCT_FIELD(math::Vector2f, normal)
	SHADER_STRUCT_FIELD(Real32,         pdf_A)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(PresampledTileSample)
	SHADER_STRUCT_FIELD(math::Vector3f, location)
	SHADER_STRUCT_FIELD(Uint32,         packedLuminance)
	SHADER_STRUCT_FIELD(math::Vector2f, normal)
	SHADER_STRUCT_FIELD(Real32,         weight)
	SHADER_STRUCT_FIELD(Real32,         M)
	SHADER_STRUCT_FIELD(Real32,         targetIntegral)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(PresampledTileData)
	SHADER_STRUCT_FIELD(math::Vector3f, lineStart)
	SHADER_STRUCT_FIELD(Real32,         lineBegin)
	SHADER_STRUCT_FIELD(math::Vector3f, lineDirection)
	SHADER_STRUCT_FIELD(Real32,         lineEnd)
	SHADER_STRUCT_FIELD(Real32,         radiusPerDistance)
	SHADER_STRUCT_FIELD(Real32,         targetIntegral)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(PresampleEmissivesConstants)
	SHADER_STRUCT_FIELD(EmissivesSampler,                            emissivesSampler)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<PackedEmissiveSample>, rwPresampledEmissives)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(PresampleEmissivesPSO, "Sculptor/Lights/StochasticDI/PresampleEmissives.hlsl", PresampleEmissivesCS);


BEGIN_SHADER_STRUCT(PresampleTilesConstants)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<PackedEmissiveSample>,      presampledEmissives)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<PresampledTileSample>, rwTileReservoirs)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<PresampledTileSample>,      historyTileReservoirs)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<PresampledTileData>,   rwTilesData)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<Real32>,                nearestDepthMips)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,                   hiZTexture)
	SHADER_STRUCT_FIELD(math::Vector2f,                              hiZResolution)
	SHADER_STRUCT_FIELD(math::Vector2u,                              resolution)
	SHADER_STRUCT_FIELD(math::Vector2f,                              pixelSize)
	SHADER_STRUCT_FIELD(math::Vector2u,                              tilesRes)
	SHADER_STRUCT_FIELD(Uint32,                                      tileSizeInPixels)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(PresampleTilesPermutation)
	SHADER_STRUCT_FIELD_DEFAULT(Uint32, PRESAMPLED_POOL_SIZE,           presampledPoolSize)
	SHADER_STRUCT_FIELD_DEFAULT(Uint32, PRESAMPLING_TILE_SIZE,          presamplingTileSize)
	SHADER_STRUCT_FIELD_DEFAULT(Uint32, PRESAMPLED_RESERVOIRS_PER_TILE, presampledReservoirsPerTile)
END_SHADER_STRUCT();


COMPUTE_PSO(PresampleTilesPSO)
{
	COMPUTE_SHADER("Sculptor/Lights/StochasticDI/PresampleTiles.hlsl", PresampleTilesCS);

	PERMUTATION_DOMAIN(PresampleTilesPermutation);

	static void PrecachePSOs(rdr::PSOCompilerInterface& compiler, const rdr::PSOPrecacheParams& params)
	{
		CompilePermutation(compiler, PresampleTilesPermutation{});
	}
};


BEGIN_SHADER_STRUCT(FinalizePresampledTilesConstants)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<PresampledTileSample>, tileReservoirs)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<PresampledTileData>, rwTilesData)
END_SHADER_STRUCT();


COMPUTE_PSO(FinalizePresampledTilesPSO)
{
	COMPUTE_SHADER("Sculptor/Lights/StochasticDI/FinalizePresampledTiles.hlsl", FinalizePresampledTilesCS);

	PERMUTATION_DOMAIN(PresampleTilesPermutation);

	static void PrecachePSOs(rdr::PSOCompilerInterface& compiler, const rdr::PSOPrecacheParams& params)
	{
		CompilePermutation(compiler, PresampleTilesPermutation{});
	}
};

// TODO: this is temporary, reservoir should be "attached" to a sample, so it can detect sample that is not valid anymore. For now storing just location and normal is simpler because orded or emissive elements can change
BEGIN_SHADER_STRUCT(DIPackedReservoir)
	SHADER_STRUCT_FIELD(math::Vector3f, location)
	SHADER_STRUCT_FIELD(Uint32,         packedLuminance)
	SHADER_STRUCT_FIELD(math::Vector2f, hitNormal)
	SHADER_STRUCT_FIELD(Real32,         weight)
	SHADER_STRUCT_FIELD(Uint32,         MAndProps)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(DIVisibleSample)
	SHADER_STRUCT_FIELD(math::Vector3f, location)
	SHADER_STRUCT_FIELD(Uint32,         packedLuminance)
	SHADER_STRUCT_FIELD(math::Vector2f, normal)
	SHADER_STRUCT_FIELD(math::Vector2f, sourceNormal)
	SHADER_STRUCT_FIELD(math::Vector3f, sourceLocation)
	SHADER_STRUCT_FIELD(Real32,         targetIntegral)
END_SHADER_STRUCT();


//////////////////////////////////////////////////////////////////////////////////////////////////
// Initial Sampling ==============================================================================

BEGIN_SHADER_STRUCT(DIPackedLightReservoir)
	SHADER_STRUCT_FIELD(math::Vector3f, location)
	SHADER_STRUCT_FIELD(Uint32,         packedLuminance)
	SHADER_STRUCT_FIELD(math::Vector2f, normal)
	SHADER_STRUCT_FIELD(Real32,         weightSum)
	SHADER_STRUCT_FIELD(Real32,         selected_p_hat)
	SHADER_STRUCT_FIELD(Uint32,         M)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(DILightSamplingConstants)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<math::Vector2f>,          motion)
	SHADER_STRUCT_FIELD(GPUGBuffer,                                    gBuffer)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<PresampledTileSample>,        presampledTileReservoirs)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<PresampledTileData>,          presampledTilesData)
	SHADER_STRUCT_FIELD(math::Vector2u,                                presampledTilesRes)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<DIVisibleSample>,             historyVisibleSamples)
	SHADER_STRUCT_FIELD(math::Vector2u,                                visibleSamplesTilesRes)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<DIPackedLightReservoir>, rwLightReservoirs)
	SHADER_STRUCT_FIELD(math::Vector2u,                                reservoirsResolution)
	SHADER_STRUCT_FIELD(math::Vector2u,                                reservoirsGridRes)
	SHADER_STRUCT_FIELD(Uint32,                                        risSamplesNum)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(StochasticDIInitialSamplingConstants)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<math::Vector2f>,        motion)
	SHADER_STRUCT_FIELD(GPUGBuffer,                                  gBuffer)
	SHADER_STRUCT_FIELD(SSTracerData,                                ssTracer)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<DIPackedLightReservoir>, lightReservoirs)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<PresampledTileData>,        presampledTilesData)
	SHADER_STRUCT_FIELD(math::Vector2u,                              presampledTilesRes)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<DIPackedReservoir>,         historyReservoirs)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<DIPackedReservoir>,    outReservoirs)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<DIPackedReservoir>,    outInitialReservoirs)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,                   historyDepth)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector2f>,           historyNormal)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<DIVisibleSample>,         rwVisibleSamples)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<Real32>,                  rwContributions)
	SHADER_STRUCT_FIELD(math::Vector2u,                              visibleSamplesTilesRes)
	SHADER_STRUCT_FIELD(math::Vector2u,                              reservoirsResolution)
	SHADER_STRUCT_FIELD(Uint32,                                      risSamplesNum)
	SHADER_STRUCT_FIELD(Bool,                                        enableTemporalResampling)
	SHADER_STRUCT_FIELD(Real32,                                      ssrtRange)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(DIInitialSamplingPermutationDomain)
	SHADER_STRUCT_FIELD_DEFAULT(Uint32, PRESAMPLING_TILE_SIZE,          presamplingTileSize)
	SHADER_STRUCT_FIELD_DEFAULT(Uint32, PRESAMPLED_RESERVOIRS_PER_TILE, presampledReservoirsPerTile)
	SHADER_STRUCT_FIELD_DEFAULT(Uint32, VISIBLE_SAMPLES_TILE_SIZE,      visibleSamplesTileSize)
	SHADER_STRUCT_FIELD_DEFAULT(Uint32, VISIBLE_SAMPLES_PER_TILE,       visibleSamplesPerTile)
	SHADER_STRUCT_FIELD_DEFAULT(Uint32, MAX_VISIBLE_SAMPLES,            maxVisibleSamples)
END_SHADER_STRUCT();


RT_PSO(DIInitialSamplingPSO)
{
	RAY_GEN_SHADER("Sculptor/Lights/StochasticDI/InitialSampling.hlsl", InitialSamplingRTG);

	MISS_SHADERS(SHADER_ENTRY("Sculptor/Lights/StochasticDI/InitialSampling.hlsl", GenericRTM));

	PERMUTATION_DOMAIN(DIInitialSamplingPermutationDomain);

	HIT_GROUP
	{
		CLOSEST_HIT_SHADER("Sculptor/Lights/StochasticDI/InitialSampling.hlsl", GenericCHS);
		ANY_HIT_SHADER("Sculptor/Lights/StochasticDI/InitialSampling.hlsl", GenericAH);

		HIT_PERMUTATION_DOMAIN(mat::RTHitGroupPermutation);
	};

	static void PrecachePSOs(rdr::PSOCompilerInterface& compiler, const rdr::PSOPrecacheParams& params)
	{
		const rhi::RayTracingPipelineDefinition psoDefinition{ .maxRayRecursionDepth = 1u };

		const lib::DynamicArray<HitGroup> hitGroups = mat::MaterialsSubsystem::Get().GetRTHitGroups<HitGroup>();

		CompilePermutation(compiler, psoDefinition, hitGroups, DIInitialSamplingPermutationDomain{});
	}
};

COMPUTE_PSO(DILightSamplingPSO)
{
	COMPUTE_SHADER("Sculptor/Lights/StochasticDI/DILightSampling.hlsl", DILightSamplingCS);

	PERMUTATION_DOMAIN(DIInitialSamplingPermutationDomain);

	static void PrecachePSOs(rdr::PSOCompilerInterface& compiler, const rdr::PSOPrecacheParams& params)
	{
		CompilePermutation(compiler, DIInitialSamplingPermutationDomain{});
	}
};

//////////////////////////////////////////////////////////////////////////////////////////////////
// Boiling Filter ================================================================================

static constexpr Uint32 boilingFilterGroupSize = 16u;


BEGIN_SHADER_STRUCT(DIBoilingFilterConstants)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<DIPackedReservoir>, rwReservoirs)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<Real32>,              contributions)
	SHADER_STRUCT_FIELD(math::Vector2u,                           reservoirsResolution)
	SHADER_STRUCT_FIELD(math::Vector2u,                           reservoirsGridRes)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(DIBoilingFilterPermutation)
	SHADER_STRUCT_FIELD_DEFAULT(Uint32, BOILING_FILTER_GROUP_SIZE, boilingFilterGroupSize)
END_SHADER_STRUCT();


COMPUTE_PSO(DIBoilingFilterPSO)
{
	COMPUTE_SHADER("Sculptor/Lights/StochasticDI/DIBoilingFilter.hlsl", DIBoilingFilterCS);

	PERMUTATION_DOMAIN(DIBoilingFilterPermutation);

	static void PrecachePSOs(rdr::PSOCompilerInterface& compiler, const rdr::PSOPrecacheParams& params)
	{
		CompilePermutation(compiler, DIBoilingFilterPermutation{});
	}
};

//////////////////////////////////////////////////////////////////////////////////////////////////
// Spatial Resampling ============================================================================

BEGIN_SHADER_STRUCT(DISpatialResamplingPermutationDomain)
	SHADER_STRUCT_FIELD(Bool, ENABLE_SURFACE_CHECK)
	SHADER_STRUCT_FIELD(Bool, QUARTER_RESOLUTION)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(DISpatialResamplingConstants)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector4f>,        rwSpecularHitDist)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector3f>,        rwDiffuse)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector2f>,        rwLightDirection)
	SHADER_STRUCT_FIELD(GPUGBuffer,                               gBuffer)
	SHADER_STRUCT_FIELD(SSTracerData,                             ssTracer)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<DIPackedReservoir>,   inReservoirs)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<DIPackedReservoir>,   initialReservoirs)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<DIPackedReservoir>, outReservoirs)
	SHADER_STRUCT_FIELD(math::Vector2u,                           reservoirsResolution)
	SHADER_STRUCT_FIELD(Uint32,                                   spatialSamplesNum)
	SHADER_STRUCT_FIELD(Uint32,                                   spatialResamplingRange)
	SHADER_STRUCT_FIELD(Real32,                                   ssrtRange)
END_SHADER_STRUCT();


RT_PSO(DISpatialResamplingPSO)
{
	RAY_GEN_SHADER("Sculptor/Lights/StochasticDI/DISpatialResampling.hlsl", DISpatialResamplingRTG);
	MISS_SHADERS(SHADER_ENTRY("Sculptor/Lights/StochasticDI/DISpatialResampling.hlsl", GenericRTM));

	PERMUTATION_DOMAIN(DISpatialResamplingPermutationDomain);

	HIT_GROUP
	{
		ANY_HIT_SHADER("Sculptor/Lights/StochasticDI/DISpatialResampling.hlsl", GenericAH);

		HIT_PERMUTATION_DOMAIN(mat::RTHitGroupPermutation);
	};

	static void PrecachePSOs(rdr::PSOCompilerInterface& compiler, const rdr::PSOPrecacheParams& params)
	{
		const rhi::RayTracingPipelineDefinition psoDefinition{ .maxRayRecursionDepth = 1u };

		const lib::DynamicArray<HitGroup> hitGroups = mat::MaterialsSubsystem::Get().GetRTHitGroups<HitGroup>();

		CompilePermutation(compiler, psoDefinition, hitGroups, DISpatialResamplingPermutationDomain{ .ENABLE_SURFACE_CHECK = false, .QUARTER_RESOLUTION = false });
		CompilePermutation(compiler, psoDefinition, hitGroups, DISpatialResamplingPermutationDomain{ .ENABLE_SURFACE_CHECK = true,  .QUARTER_RESOLUTION = false });
		CompilePermutation(compiler, psoDefinition, hitGroups, DISpatialResamplingPermutationDomain{ .ENABLE_SURFACE_CHECK = false, .QUARTER_RESOLUTION = true });
		CompilePermutation(compiler, psoDefinition, hitGroups, DISpatialResamplingPermutationDomain{ .ENABLE_SURFACE_CHECK = true,  .QUARTER_RESOLUTION = true });
	}
};

//////////////////////////////////////////////////////////////////////////////////////////////////
// Upscale Reservoirs ============================================================================

BEGIN_SHADER_STRUCT(DIUpscaleReservoirsConstants)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2DRef<math::Vector4f>,   rwSpecularHitDist)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector3f>,      rwDiffuse)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector2f>,      rwLightDirection)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector3f>,      rwLuminance)
	SHADER_STRUCT_FIELD(GPUGBuffer,                             gBuffer)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<DIPackedReservoir>, inReservoirs)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<DIPackedReservoir>, initialReservoirs)
	SHADER_STRUCT_FIELD(math::Vector2u,                         reservoirsResolution)
	SHADER_STRUCT_FIELD(math::Vector2u,                         reservoirsGridRes)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(DIUpscaleReservoirsPSO, "Sculptor/Lights/StochasticDI/DIUpscaleReservoirs.hlsl", DIUpscaleReservoirsCS);

//////////////////////////////////////////////////////////////////////////////////////////////////
// Resolve DI ====================================================================================

SIMPLE_COMPUTE_PSO(ResolveStochasticDIPSO, "Sculptor/Lights/StochasticDI/ResolveStochasticDI.hlsl", ResolveStochasticDICS);


BEGIN_SHADER_STRUCT(ResolveStochasticDIConstants)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<math::Vector3f>, specular)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<math::Vector3f>, diffuse)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<math::Vector2f>, lightDirection)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2DRef<math::Vector3f>, rwLuminance)
	SHADER_STRUCT_FIELD(GPUGBuffer,                           gBuffer)
END_SHADER_STRUCT();


math::Vector2u ComputeReservoirsResolution(math::Vector2u resolution)
{
	return math::Vector2u(math::Utils::RoundUp(resolution.x(), 64u), math::Utils::RoundUp(resolution.y(), 64u));
}

rg::RGBufferViewHandle CreateDIReservoirs(rg::RenderGraphBuilder& graphBuilder, math::Vector2u resolution)
{
	const math::Vector2u reservoirsResolution = ComputeReservoirsResolution(resolution);

	rhi::BufferDefinition bufferDef;
	bufferDef.size  = reservoirsResolution.x() * reservoirsResolution.y() * sizeof(DIPackedReservoir);
	bufferDef.usage = lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst);
	return graphBuilder.CreateBufferView(RG_DEBUG_NAME("DI Reservoirs Buffer"), bufferDef, rhi::EMemoryUsage::GPUOnly);
}


Renderer::Renderer()
	: m_denoiser(RG_DEBUG_NAME("Stochastic DI Denoiser"))
{
}

void Renderer::BeginFrame(ViewRenderingSpec& viewSpec)
{
	ShadingViewResourcesUsageInfo& resourcesUsageInfo = viewSpec.GetBlackboard().Get<ShadingViewResourcesUsageInfo>();
	resourcesUsageInfo.useOctahedronNormalsWithHistory = true;
	resourcesUsageInfo.useRoughnessHistory             = true;
	resourcesUsageInfo.useLinearDepth                  = true;
}

void Renderer::Render(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const StochasticDIParams& diParams)
{
	SPT_RG_DIAGNOSTICS_SCOPE(graphBuilder, "Stochastic DI");

	const math::Vector2u resolution = diParams.outputLuminance->GetResolution2D();

	const StochasticDISettings& settings = viewSpec.GetSettings().stochasticDI;

	const math::Vector2u reservoirsGridRes = settings.quarterResolution ? math::Utils::DivideCeil(resolution, math::Vector2u(2u, 2u)) : resolution;

	Bool canReuseHistory = true;

	if (resolution != m_historyResolution || settings.quarterResolution != m_historyQuarterResolution || !m_historyReservoirs)
	{
		const math::Vector2u reservoirsResolution = ComputeReservoirsResolution(reservoirsGridRes);

		rhi::BufferDefinition bufferDef;
		bufferDef.size  = reservoirsResolution.x() * reservoirsResolution.y() * sizeof(DIPackedReservoir);
		bufferDef.usage = lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst);
		m_historyReservoirs = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("Stochastic DI History Reservoirs"), bufferDef, rhi::EMemoryUsage::GPUOnly);

		m_historyResolution        = resolution;
		m_historyQuarterResolution = settings.quarterResolution;
		canReuseHistory = false;
	}

	rg::RGBufferViewHandle historyReservoirs = graphBuilder.AcquireExternalBufferView(m_historyReservoirs->GetFullView());

	SPT_CHECK(diParams.outputLuminance.IsValid());

	const ShadingViewContext& viewContext = viewSpec.GetShadingViewContext();

	const math::Vector2u reservoirsResolution = ComputeReservoirsResolution(reservoirsGridRes);

	rg::RGBufferViewHandle reservoirsBuffer        = CreateDIReservoirs(graphBuilder, reservoirsResolution);
	rg::RGBufferViewHandle initialReservoirsBuffer = CreateDIReservoirs(graphBuilder, reservoirsResolution);

	const SSTracerData ssTracer = CreateScreenSpaceTracerData(viewContext.linearDepth, settings.ssrtSteps);

	const EmissivesSampler emissivesSampler = CreateEmissivesSampler(graphBuilder, rendererInterface, renderScene);

	const math::Vector2u presampledTilesRes = math::Utils::DivideCeil(reservoirsGridRes, math::Vector2u(presamplingTileSize, presamplingTileSize));

	rhi::BufferDefinition presampledEmissivesDef;
	presampledEmissivesDef.size  = presampledPoolSize * sizeof(rdr::HLSLStorage<PackedEmissiveSample>);
	presampledEmissivesDef.usage = rhi::EBufferUsage::Storage;
	const rg::RGBufferViewHandle presampledEmissives = graphBuilder.CreateBufferView(RG_DEBUG_NAME("DI Presampled Emissives"), presampledEmissivesDef, rhi::EMemoryUsage::GPUOnly);

	{
		PresampleEmissivesConstants shaderConstants;
		shaderConstants.emissivesSampler      = emissivesSampler;
		shaderConstants.rwPresampledEmissives = presampledEmissives;

		graphBuilder.Dispatch(RG_DEBUG_NAME("DI Presample Emissives"),
							  PresampleEmissivesPSO::pso,
							  math::Vector3u(presampledPoolSize / 64u, 1u, 1u),
							  shaderConstants);
	}

	const Uint64 tileReservoirsSize = presampledTilesRes.x() * presampledTilesRes.y() * presampledReservoirsPerTile * sizeof(rdr::HLSLStorage<PresampledTileSample>);

	const Bool canReuseTileReservoirs = m_tileReservoirs && m_tileReservoirs->GetSize() == tileReservoirsSize;

	if (!m_tileReservoirs || m_tileReservoirs->GetSize() != tileReservoirsSize)
	{
		rhi::BufferDefinition tileReservoirsDef;
		tileReservoirsDef.size  = tileReservoirsSize;
		tileReservoirsDef.usage = rhi::EBufferUsage::Storage;
		m_tileReservoirs        = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("DI Presampled Tile Reservoirs"), tileReservoirsDef, rhi::EMemoryUsage::GPUOnly);
		m_historyTileReservoirs = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("DI Presampled Tile Reservoirs History"), tileReservoirsDef, rhi::EMemoryUsage::GPUOnly);
	}

	std::swap(m_tileReservoirs, m_historyTileReservoirs);

	const rg::RGBufferViewHandle presampledTileReservoirs = graphBuilder.AcquireExternalBufferView(m_tileReservoirs->GetFullView());

	rhi::BufferDefinition tilesDataDef;
	tilesDataDef.size  = presampledTilesRes.x() * presampledTilesRes.y() * sizeof(rdr::HLSLStorage<PresampledTileData>);
	tilesDataDef.usage = rhi::EBufferUsage::Storage;
	const rg::RGBufferViewHandle presampledTilesData = graphBuilder.CreateBufferView(RG_DEBUG_NAME("DI Presampled Tiles Data"), tilesDataDef, rhi::EMemoryUsage::GPUOnly);

	{
		PresampleTilesConstants shaderConstants;
		shaderConstants.presampledEmissives = presampledEmissives;
		shaderConstants.rwTileReservoirs    = presampledTileReservoirs;
		shaderConstants.rwTilesData         = presampledTilesData;
		if (canReuseTileReservoirs && settings.enablePresamplingTemporalReuse)
		{
			shaderConstants.historyTileReservoirs = graphBuilder.AcquireExternalBufferView(m_historyTileReservoirs->GetFullView());
		}
		shaderConstants.nearestDepthMips    = viewContext.nearestDepthMips;
		shaderConstants.hiZTexture          = viewContext.hiZ;
		shaderConstants.hiZResolution       = viewContext.hiZ->GetResolution2D().cast<Real32>();
		shaderConstants.resolution          = resolution;
		shaderConstants.pixelSize           = resolution.cast<Real32>().cwiseInverse();
		shaderConstants.tilesRes            = presampledTilesRes;
		shaderConstants.tileSizeInPixels    = settings.quarterResolution ? presamplingTileSize * 2u : presamplingTileSize;

		graphBuilder.Dispatch(RG_DEBUG_NAME("DI Presample Tiles"),
							  PresampleTilesPSO::GetPermutation(PresampleTilesPermutation{}),
							  math::Vector3u(presampledTilesRes.x(), presampledTilesRes.y(), presampledReservoirsPerTile / 64u),
							  shaderConstants);
	}

	{
		FinalizePresampledTilesConstants shaderConstants;
		shaderConstants.tileReservoirs = presampledTileReservoirs;
		shaderConstants.rwTilesData    = presampledTilesData;

		graphBuilder.Dispatch(RG_DEBUG_NAME("DI Finalize Presampled Tiles"),
							  FinalizePresampledTilesPSO::GetPermutation(PresampleTilesPermutation{}),
							  math::Vector3u(presampledTilesRes.x() * presampledTilesRes.y(), 1u, 1u),
							  shaderConstants);
	}

	const math::Vector2u visibleSamplesTilesRes = math::Utils::DivideCeil(reservoirsGridRes, math::Vector2u(visibleSamplesTileSize, visibleSamplesTileSize));

	rg::RGBufferViewHandle visibleSamples;
	rg::RGBufferViewHandle historyVisibleSamples;

	SPT_CHECK(settings.visibleSamples <= maxVisibleSamples);

	if (settings.visibleSamples > 0u)
	{
		const Uint64 visibleSamplesSize = visibleSamplesTilesRes.x() * visibleSamplesTilesRes.y() * visibleSamplesPerTile * sizeof(rdr::HLSLStorage<DIVisibleSample>);

		const Bool resetVisibleReservoirsTiles = !m_visibleSamples || m_visibleSamples->GetSize() != visibleSamplesSize;

		if (resetVisibleReservoirsTiles)
		{
			rhi::BufferDefinition visibleSamplesDef;
			visibleSamplesDef.size  = visibleSamplesSize;
			visibleSamplesDef.usage = lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst);
			m_visibleSamples        = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("DI Visible Samples"), visibleSamplesDef, rhi::EMemoryUsage::GPUOnly);
			m_historyVisibleSamples = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("DI Visible Samples History"), visibleSamplesDef, rhi::EMemoryUsage::GPUOnly);
		}

		std::swap(m_visibleSamples, m_historyVisibleSamples);

		visibleSamples        = graphBuilder.AcquireExternalBufferView(m_visibleSamples->GetFullView());
		historyVisibleSamples = graphBuilder.AcquireExternalBufferView(m_historyVisibleSamples->GetFullView());

		// Every word is -1.f, and negative target integral marks slots without source surface. Slots of reservoirs outside of the grid (partial tiles) are never written
		if (resetVisibleReservoirsTiles)
		{
			const Uint32 noSourceSlot = std::bit_cast<Uint32>(-1.f);
			graphBuilder.FillBuffer(RG_DEBUG_NAME("Reset DI Visible Samples"), visibleSamples, 0u, visibleSamplesSize, noSourceSlot);
			graphBuilder.FillBuffer(RG_DEBUG_NAME("Reset DI Visible Samples History"), historyVisibleSamples, 0u, visibleSamplesSize, noSourceSlot);
		}
	}
	else
	{
		m_visibleSamples.reset();
		m_historyVisibleSamples.reset();
	}

	rhi::BufferDefinition lightReservoirsDef;
	lightReservoirsDef.size  = reservoirsResolution.x() * reservoirsResolution.y() * sizeof(rdr::HLSLStorage<DIPackedLightReservoir>);
	lightReservoirsDef.usage = rhi::EBufferUsage::Storage;
	const rg::RGBufferViewHandle lightReservoirs = graphBuilder.CreateBufferView(RG_DEBUG_NAME("DI Light Reservoirs"), lightReservoirsDef, rhi::EMemoryUsage::GPUOnly);

	{
		DILightSamplingConstants shaderConstants;
		shaderConstants.motion                   = viewContext.motion;
		shaderConstants.gBuffer                  = viewContext.gBuffer.GetGPUGBuffer(viewContext.depth);
		shaderConstants.presampledTileReservoirs = presampledTileReservoirs;
		shaderConstants.presampledTilesData      = presampledTilesData;
		shaderConstants.presampledTilesRes       = presampledTilesRes;
		shaderConstants.historyVisibleSamples    = historyVisibleSamples;
		shaderConstants.visibleSamplesTilesRes   = visibleSamplesTilesRes;
		shaderConstants.rwLightReservoirs        = lightReservoirs;
		shaderConstants.reservoirsResolution     = reservoirsResolution;
		shaderConstants.reservoirsGridRes        = reservoirsGridRes;
		shaderConstants.risSamplesNum            = settings.risSamples;

		graphBuilder.Dispatch(RG_DEBUG_NAME("DI Light Sampling"),
							  DILightSamplingPSO::GetPermutation(DIInitialSamplingPermutationDomain{}),
							  visibleSamplesTilesRes,
							  rg::ShaderParams(shaderConstants));
	}

	rg::RGBufferViewHandle contributions;
	if (settings.enableBoilingFilter)
	{
		rhi::BufferDefinition contributionsDef;
		contributionsDef.size  = reservoirsResolution.x() * reservoirsResolution.y() * sizeof(Real32);
		contributionsDef.usage = rhi::EBufferUsage::Storage;
		contributions = graphBuilder.CreateBufferView(RG_DEBUG_NAME("DI Reservoir Contributions"), contributionsDef, rhi::EMemoryUsage::GPUOnly);
	}

	{
		StochasticDIInitialSamplingConstants shaderConstants;
		shaderConstants.motion                   = viewContext.motion;
		shaderConstants.gBuffer                  = viewContext.gBuffer.GetGPUGBuffer(viewContext.depth);
		shaderConstants.ssTracer                 = ssTracer;
		shaderConstants.lightReservoirs          = lightReservoirs;
		shaderConstants.presampledTilesData      = presampledTilesData;
		shaderConstants.presampledTilesRes       = presampledTilesRes;
		shaderConstants.rwVisibleSamples         = visibleSamples;
		shaderConstants.rwContributions          = contributions;
		shaderConstants.visibleSamplesTilesRes   = visibleSamplesTilesRes;
		shaderConstants.outReservoirs            = reservoirsBuffer;
		shaderConstants.outInitialReservoirs     = initialReservoirsBuffer;
		shaderConstants.reservoirsResolution     = reservoirsResolution;
		shaderConstants.risSamplesNum            = settings.risSamples;
		shaderConstants.enableTemporalResampling = settings.enableTemporalResampling;
		shaderConstants.ssrtRange                = settings.ssrtRange;

		if (canReuseHistory)
		{
			shaderConstants.historyReservoirs = historyReservoirs;
			shaderConstants.historyDepth      = viewContext.historyDepth;
			shaderConstants.historyNormal     = viewContext.historyOctahedronNormals;
		}

		graphBuilder.TraceRays(RG_DEBUG_NAME("DI Initial Sampling"),
							   DIInitialSamplingPSO::GetPermutation(DIInitialSamplingPermutationDomain{}),
							   reservoirsGridRes,
							   rg::ShaderParams(shaderConstants));
	}

	if (settings.enableBoilingFilter)
	{
		DIBoilingFilterConstants shaderConstants;
		shaderConstants.rwReservoirs         = reservoirsBuffer;
		shaderConstants.contributions        = contributions;
		shaderConstants.reservoirsResolution = reservoirsResolution;
		shaderConstants.reservoirsGridRes    = reservoirsGridRes;

		graphBuilder.Dispatch(RG_DEBUG_NAME("DI Boiling Filter"),
							  DIBoilingFilterPSO::GetPermutation(DIBoilingFilterPermutation{}),
							  math::Utils::DivideCeil(reservoirsGridRes, math::Vector2u(boilingFilterGroupSize, boilingFilterGroupSize)),
							  shaderConstants);
	}

	const ShadingViewRenderingSystemsInfo& viewSystemsInfo = viewSpec.GetBlackboard().Get<ShadingViewRenderingSystemsInfo>();

	// Demodulated diffuse and light direction are needed only by the DI denoiser. Without it, upscaling resolves DI into luminance
	const Bool resolveInUpscale = settings.quarterResolution && viewSystemsInfo.useUnifiedDenoising;

	const rg::RGTextureViewHandle specularHitDist = graphBuilder.CreateTextureView(RG_DEBUG_NAME("DI Specular Hit Dist"), rg::TextureDef(resolution, rhi::EFragmentFormat::RGBA16_S_Float));

	rg::RGTextureViewHandle diffuse;
	rg::RGTextureViewHandle lightDirection;
	if (!resolveInUpscale)
	{
		diffuse        = graphBuilder.CreateTextureView(RG_DEBUG_NAME("DI Diffuse"), rg::TextureDef(resolution, rhi::EFragmentFormat::RGBA16_S_Float));
		lightDirection = graphBuilder.CreateTextureView(RG_DEBUG_NAME("DI Light Direction"), rg::TextureDef(resolution, rhi::EFragmentFormat::RG16_UN_Float));
	}

	{
		DISpatialResamplingConstants shaderConstants;
		if (!settings.quarterResolution)
		{
			shaderConstants.rwSpecularHitDist = specularHitDist;
			shaderConstants.rwDiffuse         = diffuse;
			shaderConstants.rwLightDirection  = lightDirection;
		}
		shaderConstants.gBuffer                = viewContext.gBuffer.GetGPUGBuffer(viewContext.depth);
		shaderConstants.ssTracer               = ssTracer;
		shaderConstants.inReservoirs           = reservoirsBuffer;
		shaderConstants.initialReservoirs      = initialReservoirsBuffer;
		shaderConstants.outReservoirs          = historyReservoirs;
		shaderConstants.reservoirsResolution   = reservoirsResolution;
		shaderConstants.spatialSamplesNum      = settings.spatialSamples;
		shaderConstants.spatialResamplingRange = settings.quarterResolution ? math::Utils::DivideCeil(settings.spatialResamplingRange, 2u) : settings.spatialResamplingRange;
		shaderConstants.ssrtRange              = settings.ssrtRange;

		DISpatialResamplingPermutationDomain permutation;
		permutation.ENABLE_SURFACE_CHECK = settings.spatialResamplingSurfaceCheck;
		permutation.QUARTER_RESOLUTION   = settings.quarterResolution;

		graphBuilder.TraceRays(RG_DEBUG_NAME("DI Spatial Resampling"),
							   DISpatialResamplingPSO::GetPermutation(permutation),
							   reservoirsGridRes,
							   rg::ShaderParams(shaderConstants));
	}

	if (settings.quarterResolution)
	{
		DIUpscaleReservoirsConstants shaderConstants;
		shaderConstants.rwSpecularHitDist    = specularHitDist;
		shaderConstants.rwDiffuse            = diffuse;
		shaderConstants.rwLightDirection     = lightDirection;
		if (resolveInUpscale)
		{
			shaderConstants.rwLuminance = diParams.outputLuminance;
		}
		shaderConstants.gBuffer              = viewContext.gBuffer.GetGPUGBuffer(viewContext.depth);
		shaderConstants.inReservoirs         = historyReservoirs;
		shaderConstants.initialReservoirs    = initialReservoirsBuffer;
		shaderConstants.reservoirsResolution = reservoirsResolution;
		shaderConstants.reservoirsGridRes    = reservoirsGridRes;

		graphBuilder.Dispatch(RG_DEBUG_NAME("DI Upscale Reservoirs"),
							  DIUpscaleReservoirsPSO::pso,
							  math::Utils::DivideCeil(resolution, math::Vector2u(8u, 8u)),
							  shaderConstants);
	}

	rg::RGTextureViewHandle diffusePostDenoise  = diffuse;
	rg::RGTextureViewHandle specularPostDenoise = specularHitDist;

	if (!viewSystemsInfo.useUnifiedDenoising)
	{
		sr_denoiser::Denoiser::Params denoiserParams(viewSpec);
		denoiserParams.currentDepthTexture      = viewContext.depth;
		denoiserParams.historyDepthTexture      = viewContext.historyDepth;
		denoiserParams.linearDepthTexture       = viewContext.linearDepth;
		denoiserParams.motionTexture            = viewContext.motion;
		denoiserParams.normalsTexture           = viewContext.octahedronNormals;
		denoiserParams.historyNormalsTexture    = viewContext.historyOctahedronNormals;
		denoiserParams.roughnessTexture         = viewContext.gBuffer[GBuffer::Texture::Roughness];
		denoiserParams.historyRoughnessTexture  = viewContext.historyRoughness;
		denoiserParams.specularTexture          = specularHitDist;
		denoiserParams.diffuseTexture           = diffuse;
		denoiserParams.baseColorMetallicTexture = viewContext.gBuffer[GBuffer::Texture::BaseColorMetallic];
		denoiserParams.lightDirection           = lightDirection;
		denoiserParams.resetAccumulation        = false;
		denoiserParams.blurVarianceEstimate     = false;
		const sr_denoiser::Denoiser::Result denoiserResult = m_denoiser.Denoise(graphBuilder, denoiserParams);

		diffusePostDenoise  = denoiserResult.denoisedDiffuse;
		specularPostDenoise = denoiserResult.denoisedSpecular;
	}
	else
	{
		viewSpec.GetShadingViewContext().specularHitDistance = specularHitDist;
	}

	if (!resolveInUpscale)
	{
		ResolveStochasticDIConstants shaderConstants;
		shaderConstants.specular       = specularPostDenoise;
		shaderConstants.diffuse        = diffusePostDenoise;
		shaderConstants.lightDirection = lightDirection;
		shaderConstants.rwLuminance    = diParams.outputLuminance;
		shaderConstants.gBuffer        = viewContext.gBuffer.GetGPUGBuffer(viewContext.depth);

		graphBuilder.Dispatch(RG_DEBUG_NAME("Resolve Stochastic DI"),
							  ResolveStochasticDIPSO::pso,
							  math::Utils::DivideCeil(resolution, math::Vector2u(8u, 8u)),
							  shaderConstants);
	}
}

} // spt::rsc::stochastic_di
