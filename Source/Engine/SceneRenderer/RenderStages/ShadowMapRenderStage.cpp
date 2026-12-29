#include "ShadowMapRenderStage.h"
#include "SceneRenderSystems/Terrain/TerrainRenderSystem.h"
#include "Utils/Geometry/GeometryTypes.h"
#include "Utils/Geometry/GeometryDepthOnlyRenderer.h"
#include "SceneRenderSystems/StaticMeshes/StaticMeshesRenderSystem.h"
#include "Utils/ViewRenderingSpec.h"
#include "SceneRenderSystems/ShadowMaps/ShadowsRenderingTypes.h"
#include "RenderGraphBuilder.h"
#include "GPUApi.h"
#include "RenderScene.h"
#include "SceneRenderSystems/ShadowMaps/ShadowMapsRenderSystem.h"
#include "ResourcesManager.h"
#include "Common/ShaderCompilationInput.h"
#include "ShaderStructs/ShaderStructs.h"
#include "Utils/TextureMipsBuilder.h"
#include "Utils/hiZRenderer.h"


namespace spt::rsc
{

REGISTER_RENDER_STAGE(ERenderStage::ShadowMap, ShadowMapRenderStage);

namespace msm
{

BEGIN_SHADER_STRUCT(FilterMSMParams)
	SHADER_STRUCT_FIELD(Bool,                              linearizeDepth)
	SHADER_STRUCT_FIELD(Real32,                            nearPlane)
	SHADER_STRUCT_FIELD(Real32,                            farPlane)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector4f>, input)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector4f>, output)
END_SHADER_STRUCT();


static rdr::PipelineStateID CompileHorizontalMSMFilterPipeline()
{
	sc::ShaderCompilationSettings compilationSettings;
	compilationSettings.AddMacroDefinition(sc::MacroDefinition("IS_HORIZONTAL", "1"));
	const rdr::ShaderID shader = rdr::ResourcesManager::CreateShader("Sculptor/Lights/FilterMSMShadows.hlsl", sc::ShaderStageCompilationDef(rhi::EShaderStage::Compute, "FilterMSMShadowMapCS"), compilationSettings);
	
	return rdr::ResourcesManager::CreateComputePipeline(RENDERER_RESOURCE_NAME("FilterMSMShadowsPipeline"), shader);
}

static rdr::PipelineStateID CompileVerticalMSMFilterPipeline()
{
	sc::ShaderCompilationSettings compilationSettings;
	compilationSettings.AddMacroDefinition(sc::MacroDefinition("IS_HORIZONTAL", "0"));
	const rdr::ShaderID shader = rdr::ResourcesManager::CreateShader("Sculptor/Lights/FilterMSMShadows.hlsl", sc::ShaderStageCompilationDef(rhi::EShaderStage::Compute, "FilterMSMShadowMapCS"), compilationSettings);

	return rdr::ResourcesManager::CreateComputePipeline(RENDERER_RESOURCE_NAME("FilterMSMShadowsPipeline"), shader);
}

} // msm

namespace vsm
{

BEGIN_SHADER_STRUCT(FilterVSMParams)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,         depth)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector2f>, moments)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector2f>, output)
END_SHADER_STRUCT();


static rdr::PipelineStateID CompileVSMFilterPipeline(Bool depthFilter)
{
	sc::ShaderCompilationSettings compilationSettings;
	compilationSettings.AddMacroDefinition(sc::MacroDefinition("FILTER_DEPTH", depthFilter ? "1" : "0"));
	const rdr::ShaderID shader = rdr::ResourcesManager::CreateShader("Sculptor/Lights/FilterVSMShadows.hlsl", sc::ShaderStageCompilationDef(rhi::EShaderStage::Compute, "FilterVSMShadowMapCS"), compilationSettings);

	return rdr::ResourcesManager::CreateComputePipeline(RENDERER_RESOURCE_NAME("FilterVSMShadowsPipeline"), shader);
}

} // vsm

rhi::EFragmentFormat ShadowMapRenderStage::GetRenderedDepthFormat()
{
	return rhi::EFragmentFormat::D16_UN_Float;
}

ShadowMapRenderStage::ShadowMapRenderStage()
{ 
}

void ShadowMapRenderStage::OnRender(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext)
{
	SPT_PROFILER_FUNCTION();

	const RenderView& renderView = viewSpec.GetRenderView();

	const ShadowMapsRenderSystem& shadowMapRenderSystem = rendererInterface.GetRenderSystemChecked<ShadowMapsRenderSystem>();
	const EShadowMappingTechnique defaultTechnique = shadowMapRenderSystem.GetShadowMappingTechnique();

	const ShadowMapViewComponent& shadowMapViewData = renderView.GetBlackboard().Get<ShadowMapViewComponent>();
	
	const EShadowMappingTechnique technique = shadowMapViewData.techniqueOverride.value_or(defaultTechnique);

	const rg::RGTextureHandle shadowMap = graphBuilder.AcquireExternalTexture(shadowMapViewData.shadowMap);
	
	switch (technique)
	{
	case EShadowMappingTechnique::CSM:
		RenderCSM(graphBuilder, rendererInterface, renderScene, viewSpec, stageContext, shadowMap);
		break;

	case EShadowMappingTechnique::DPCF:
		RenderDPCF(graphBuilder, rendererInterface, renderScene, viewSpec, stageContext, shadowMap);
		break;
	
	case EShadowMappingTechnique::VSM:
		RenderVSM(graphBuilder, rendererInterface, renderScene, viewSpec, stageContext, shadowMap);
		break;

	default:

		SPT_CHECK_NO_ENTRY();
	}
}

void ShadowMapRenderStage::RenderDepth(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext, const rg::RGTextureViewHandle depthRenderTargetView)
{
	SPT_PROFILER_FUNCTION();

	const StaticMeshesRenderSystem& staticMeshesSystem = rendererInterface.GetRenderSystemChecked<StaticMeshesRenderSystem>();
	const GeometryPassDataCollection& cachedGeometryPassData = staticMeshesSystem.GetGeometryPassData(mat::EDrawList::OpaqueShadows);

	const rg::RGTextureViewHandle shadowMapView = graphBuilder.CreateTextureMipView(depthRenderTargetView, 0u);

	gp::GeometryPassParams geometryPassParams(viewSpec, cachedGeometryPassData, m_geometryFeedback);
	geometryPassParams.depth = shadowMapView;

	gp::GeometryPipelineExecutor* depthOnlyExecutor = depth_only::CreatePipelineExecutor(graphBuilder, geometryPassParams);

	gp::ExecuteFirstPass(graphBuilder, *depthOnlyExecutor);

	depth_only::FinishPipelineExecution(graphBuilder, depthOnlyExecutor);
}

void ShadowMapRenderStage::RenderCSM(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext, const rg::RGTextureHandle shadowMap)
{
	const math::Vector2u res = viewSpec.GetRenderingRes();
	const HiZ::HiZSizeInfo hiZSizeInfo = HiZ::ComputeHiZSizeInfo(res);
	if (!m_currentHiZ || m_currentHiZ->GetResolution2D() != hiZSizeInfo.resolution)
	{
		rhi::TextureDefinition hiZDef;
		hiZDef.resolution = hiZSizeInfo.resolution;
		hiZDef.usage      = lib::Flags(rhi::ETextureUsage::SampledTexture, rhi::ETextureUsage::StorageTexture, rhi::ETextureUsage::TransferDest);
		hiZDef.format     = rhi::EFragmentFormat::D16_UN_Float;
		hiZDef.mipLevels  = hiZSizeInfo.mipLevels;
		m_currentHiZ = rdr::ResourcesManager::CreateTextureView(RENDERER_RESOURCE_NAME("HiZ Texture"), hiZDef, rhi::EMemoryUsage::GPUOnly);
	}

	const rg::RGTextureViewHandle currentHiZ = graphBuilder.AcquireExternalTextureView(m_currentHiZ);
	const rg::RGTextureViewHandle historyHiZ = graphBuilder.TryAcquireExternalTextureView(m_historyHiZ);

	const StaticMeshesRenderSystem& staticMeshesSystem = rendererInterface.GetRenderSystemChecked<StaticMeshesRenderSystem>();
	const GeometryPassDataCollection& cachedGeometryPassData = staticMeshesSystem.GetGeometryPassData(mat::EDrawList::OpaqueShadows);

	const rg::RGTextureViewHandle shadowMapMipView = graphBuilder.CreateTextureMipView(shadowMap, 0u);

	const ShadowMapViewComponent& shadowMapViewData = viewSpec.GetRenderView().GetBlackboard().Get<ShadowMapViewComponent>();
	const Bool isTile = shadowMapViewData.shadowMapType == EShadowMapType::DirectionalLightCascade && shadowMap->GetResolution2D() != res;
	SPT_CHECK(isTile || shadowMapViewData.tileOffset.isZero());

	const rg::RGTextureViewHandle shadowMapView = isTile
	                                            ? graphBuilder.CreateTextureView(RG_DEBUG_NAME("Shadow Map Tile"), rg::TextureDef(res, shadowMap->GetFormat()))
	                                            : shadowMapMipView;

	gp::GeometryPassParams geometryPassParams(viewSpec, cachedGeometryPassData, m_geometryFeedback);
	geometryPassParams.historyHiZ = historyHiZ;
	geometryPassParams.depth      = shadowMapView;
	geometryPassParams.hiZ        = currentHiZ;

	gp::GeometryPipelineExecutor* depthOnlyExecutor = depth_only::CreatePipelineExecutor(graphBuilder, geometryPassParams);

	gp::ExecuteFirstPass(graphBuilder, *depthOnlyExecutor);

	HiZ::CreateHierarchicalZ(graphBuilder, shadowMapView, currentHiZ->GetTexture());

	if (TerrainRenderSystem* terrainRenderSystem = rendererInterface.GetRenderSystem<TerrainRenderSystem>())
	{
		if (terrainRenderSystem->IsEnabled())
		{
			const TerrainShadowMapRenderParams terrainShadowMapParams{ viewSpec, shadowMapView };
			terrainRenderSystem->RenderShadowMap(graphBuilder, terrainShadowMapParams);
		}
	}

	gp::ExecuteSecondPass(graphBuilder, *depthOnlyExecutor);

	HiZ::CreateHierarchicalZ(graphBuilder, shadowMapView, currentHiZ->GetTexture());

	depth_only::FinishPipelineExecution(graphBuilder, depthOnlyExecutor);

	if (isTile)
	{
		const math::Vector3i tileOffset(static_cast<Int32>(shadowMapViewData.tileOffset.x()), static_cast<Int32>(shadowMapViewData.tileOffset.y()), 0);
		graphBuilder.CopyTexture(RG_DEBUG_NAME("Copy Shadow Map Tile"), shadowMapView, math::Vector3i::Zero(), shadowMapMipView, tileOffset, math::Vector3u(res.x(), res.y(), 1u));
	}

	std::swap(m_currentHiZ, m_historyHiZ);
}

void ShadowMapRenderStage::RenderDPCF(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext, const rg::RGTextureHandle shadowMap)
{
	rhi::TextureViewDefinition shadowMapViewDef;
	shadowMapViewDef.subresourceRange = rhi::TextureSubresourceRange(rhi::ETextureAspect::Depth);
	const rg::RGTextureViewHandle shadowMapTextureView = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Shadow Map RT View"), shadowMap, shadowMapViewDef);

	RenderDepth(graphBuilder, rendererInterface, renderScene, viewSpec, stageContext, shadowMapTextureView);
}

void ShadowMapRenderStage::RenderMSM(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext, const rg::RGTextureHandle shadowMap)
{
	SPT_PROFILER_FUNCTION();

	const RenderView& renderView = viewSpec.GetRenderView();
	const math::Vector2u renderingRes = viewSpec.GetRenderingRes();

	const rg::RGTextureHandle depthRenderTarget = graphBuilder.CreateTexture(RG_DEBUG_NAME("MSM Depth RT"), rg::TextureDef(renderingRes, rhi::EFragmentFormat::D16_UN_Float));

	rhi::TextureViewDefinition shadowRTViewDef;
	shadowRTViewDef.subresourceRange = rhi::TextureSubresourceRange(rhi::ETextureAspect::Depth);
	const rg::RGTextureViewHandle shadowMapTextureView = graphBuilder.CreateTextureView(RG_DEBUG_NAME("MSM Depth RT View"), depthRenderTarget, shadowRTViewDef);

	RenderDepth(graphBuilder, rendererInterface, renderScene, viewSpec, stageContext, shadowMapTextureView);

	const rg::RGTextureViewHandle blurIntermediateTexture = graphBuilder.CreateTextureView(RG_DEBUG_NAME("MSM Blur Intermediate Texture"), rg::TextureDef(renderingRes, rhi::EFragmentFormat::RGBA16_UN_Float));

	const std::optional<Real32> farPlane = renderView.GetFarPlane();

	msm::FilterMSMParams horizontalFilterParams;
	horizontalFilterParams.linearizeDepth = true;
	horizontalFilterParams.nearPlane = renderView.GetNearPlane();
	horizontalFilterParams.farPlane = farPlane.value();
	horizontalFilterParams.input	= shadowMapTextureView;
	horizontalFilterParams.output = blurIntermediateTexture;

	static rdr::PipelineStateID horizontalBlurPipeline = msm::CompileHorizontalMSMFilterPipeline();

	const math::Vector3u horizontalBlurWorkCount = math::Utils::DivideCeil(viewSpec.GetRenderingRes3D(), math::Vector3u(256, 1, 1));
	graphBuilder.Dispatch(RG_DEBUG_NAME("MSM Horizontal Blur"),
						  horizontalBlurPipeline,
						  horizontalBlurWorkCount,
						  rg::ShaderParams(horizontalFilterParams));

	rhi::TextureViewDefinition shadowMapMip0ViewDef;
	shadowMapMip0ViewDef.subresourceRange = rhi::TextureSubresourceRange(rhi::ETextureAspect::Color, 0, 1);
	const rg::RGTextureViewHandle shadowMapMip0View = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Shadow Map View"), shadowMap, shadowMapMip0ViewDef);

	msm::FilterMSMParams verticalFilterParams;
	verticalFilterParams.linearizeDepth = false;
	verticalFilterParams.input	= blurIntermediateTexture;
	verticalFilterParams.output	= shadowMapMip0View;

	static rdr::PipelineStateID verticalBlurPipeline = msm::CompileVerticalMSMFilterPipeline();

	const math::Vector3u verticalBlurWorkCount = math::Utils::DivideCeil(viewSpec.GetRenderingRes3D(), math::Vector3u(1, 256, 1));
	graphBuilder.Dispatch(RG_DEBUG_NAME("MSM Vertical Blur"),
						  verticalBlurPipeline,
						  verticalBlurWorkCount,
						  rg::ShaderParams(verticalFilterParams));

	MipsBuilder::BuildTextureMips(graphBuilder, shadowMap, 0, shadowMap->GetTextureDefinition().mipLevels);
}

void ShadowMapRenderStage::RenderVSM(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext, const rg::RGTextureHandle shadowMap)
{
	SPT_PROFILER_FUNCTION();

	const math::Vector2u renderingRes = viewSpec.GetRenderingRes();

	const rg::RGTextureViewHandle depthRenderTarget = graphBuilder.CreateTextureView(RG_DEBUG_NAME("VSM Depth RT"), rg::TextureDef(renderingRes, rhi::EFragmentFormat::D16_UN_Float));

	RenderDepth(graphBuilder, rendererInterface, renderScene, viewSpec, stageContext, depthRenderTarget);

	const rg::RGTextureViewHandle tempTexture = graphBuilder.CreateTextureView(RG_DEBUG_NAME("VSM Temp Texture"), rg::TextureDef(renderingRes, shadowMap->GetFormat()));
	{
		// Horizontal pass

		vsm::FilterVSMParams horizontalFilterParams;
		horizontalFilterParams.depth = depthRenderTarget;
		horizontalFilterParams.output = tempTexture;

		static rdr::PipelineStateID horizontalBlurPipeline = vsm::CompileVSMFilterPipeline(true);

		graphBuilder.Dispatch(RG_DEBUG_NAME("VSM Horizontal Blur"),
							  horizontalBlurPipeline,
							  math::Utils::DivideCeil(renderingRes, math::Vector2u(128u, 1u)),
							  rg::ShaderParams(horizontalFilterParams));
	}

	 
	{
		// Vertical pass

		rhi::TextureViewDefinition shadowMapMip0ViewDef;
		shadowMapMip0ViewDef.subresourceRange = rhi::TextureSubresourceRange(rhi::ETextureAspect::Color, 0, 1);
		const rg::RGTextureViewHandle shadowMapMip0View = graphBuilder.CreateTextureView(RG_DEBUG_NAME("VSM Shadow Map View"), shadowMap, shadowMapMip0ViewDef);

		vsm::FilterVSMParams verticalFilterParams;
		verticalFilterParams.moments = tempTexture;
		verticalFilterParams.output = shadowMapMip0View;

		static rdr::PipelineStateID verticalBlurPipeline = vsm::CompileVSMFilterPipeline(false);

		graphBuilder.Dispatch(RG_DEBUG_NAME("VSM Vertical Blur"),
							  verticalBlurPipeline,
							  math::Utils::DivideCeil(renderingRes, math::Vector2u(1u, 128u)),
							  rg::ShaderParams(verticalFilterParams));
	}

	MipsBuilder::BuildTextureMips(graphBuilder, shadowMap, 0, shadowMap->GetTextureDefinition().mipLevels);
}

} // spt::rsc
