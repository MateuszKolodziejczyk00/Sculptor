#pragma once

#include "SculptorCoreTypes.h"
#include "GeometryPipeline.h"


namespace spt::rsc
{

struct SceneRendererInterface;
struct VisibleMeshletsOverflowState;


struct VisPassParams 
{
	gp::GeometryPassParams geometryPassParams;

	rg::RGTextureViewHandle visibilityTexture;
};


struct VisPassResult
{
	rg::RGBufferViewHandle visibleMeshlets;
};


class VisPassRenderer
{
public:

	VisPassRenderer();

	gp::GeometryPipelineExecutor* CreatePipelineExecutor(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const VisPassParams& visPassParams);
	VisPassResult                 FinishPipelineExecution(rg::RenderGraphBuilder& graphBuilder, const VisPassParams& visPassParams, gp::GeometryPipelineExecutor* executor) const;

private:

	void ResizeOverflowingBuffer();

	void ReadBackMeshletsCount(rg::RenderGraphBuilder& graphBuilder) const;

	void CreateVisibleMeshletsBuffer(Uint32 capacity);

	lib::SharedPtr<rdr::Buffer> m_visibleMeshlets;
	lib::SharedPtr<rdr::Buffer> m_visibleMeshletsCount;

	lib::SharedPtr<VisibleMeshletsOverflowState> m_overflowState;
};

} // spt::rsc
