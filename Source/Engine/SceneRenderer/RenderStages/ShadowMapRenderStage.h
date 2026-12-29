#pragma once

#include "SculptorCoreTypes.h"
#include "RenderStage.h"
#include "RHICore/RHITextureTypes.h"
#include "RGResources/RGResourceHandles.h"
#include "Utils/Geometry/GeometryPipeline.h"


namespace spt::rsc
{

class ShadowMapRenderStage : public RenderStage<ShadowMapRenderStage, ERenderStage::ShadowMap>
{
public:

	static rhi::EFragmentFormat GetRenderedDepthFormat();

	ShadowMapRenderStage();

	void OnRender(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext);

private:

	void RenderDepth(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext, const rg::RGTextureViewHandle depthRenderTargetView);

	void RenderCSM(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext, const rg::RGTextureHandle shadowMap);
	void RenderDPCF(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext, const rg::RGTextureHandle shadowMap);
	void RenderMSM(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext, const rg::RGTextureHandle shadowMap);
	void RenderVSM(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext, const rg::RGTextureHandle shadowMap);

private:

	lib::SharedPtr<rdr::TextureView> m_currentHiZ;
	lib::SharedPtr<rdr::TextureView> m_historyHiZ;

	lib::SharedRef<gp::ViewFeedback> m_geometryFeedback = lib::MakeShared<gp::ViewFeedback>();
};

} // spt::rsc
