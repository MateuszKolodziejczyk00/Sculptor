#include "GeometryVisPassRenderer.h"
#include "ResourcesManager.h"
#include "Utils/ViewRenderingSpec.h"
#include "JobSystem.h"
#include "MathUtils.h"


SPT_DEFINE_LOG_CATEGORY(VisPassRenderer, true);


namespace spt::rsc
{

namespace vis_pass
{

BEGIN_SHADER_STRUCT(VisBufferRenderingParams)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<GPUVisibleMeshlet>, visibleMeshlets)
	SHADER_STRUCT_FIELD(Uint64,                                hackVisibleMeshletsAddress)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<Uint32>,            visibleMeshletsCount)
	SHADER_STRUCT_FIELD(Uint32,                                visibleMeshletsCapacity)
END_SHADER_STRUCT();


GRAPHICS_PSO(GeometryVisBufferPSO)
{
	GEOMETRY_PIPELINE_SHADERS;

	PERMUTATION_DOMAIN(gp::GeometryPipelinePermutation)
};


class VisibilityBufferRenderingPipeline : public gp::GeometryRenderingPipeline
{
public:

	VisibilityBufferRenderingPipeline(rg::RGTextureViewHandle visibilityTexture, rg::RGBufferViewHandle visibleMeshlets, rg::RGBufferViewHandle visibleMeshletsCount)
		: m_visibilityTexture(visibilityTexture)
		, m_visibleMeshlets(visibleMeshlets)
		, m_visibleMeshletsCount(visibleMeshletsCount)
	{ }

	// Begin GeometryRenderingPipeline overrides
	virtual void                     Prologue(rg::RenderGraphBuilder& graphBuilder, const gp::GeometryPassParams& geometryPassParams) const override;
	virtual gp::RenderPassDefinition CreateRenderPassDefinition(rg::RenderGraphBuilder& graphBuilder, const gp::GeometryPassParams& geometryPassParams, gp::EGeometryPass pass) const override;
	virtual rdr::PipelineStateID     CreatePipelineForBatch(const gp::GeometryPassParams& geometryPassParams, const mat::GeometryBatchPermutation& batch, gp::EGeometryPass pass) const override;
	// End GeometryRenderingPipeline overrides

private:

	rg::RGTextureViewHandle m_visibilityTexture;
	rg::RGBufferViewHandle m_visibleMeshlets;
	rg::RGBufferViewHandle m_visibleMeshletsCount;
};

void VisibilityBufferRenderingPipeline::Prologue(rg::RenderGraphBuilder& graphBuilder, const gp::GeometryPassParams& geometryPassParams) const
{
	graphBuilder.MemZeroBuffer(m_visibleMeshletsCount);
}

gp::RenderPassDefinition VisibilityBufferRenderingPipeline::CreateRenderPassDefinition(rg::RenderGraphBuilder& graphBuilder, const gp::GeometryPassParams& geometryPassParams, gp::EGeometryPass pass) const
{
	const math::Vector2u resolution = geometryPassParams.viewSpec.GetRenderingRes();

	gp::RenderPassDefinition passDef(resolution);

	const rhi::ERTLoadOperation renderTargetLoadOp = pass == gp::EGeometryPass::VisibleGeometryPass ? rhi::ERTLoadOperation::Clear : rhi::ERTLoadOperation::Load;

	rg::RGRenderTargetDef depthRTDef;
	depthRTDef.textureView    = geometryPassParams.depth;
	depthRTDef.loadOperation  = renderTargetLoadOp;
	depthRTDef.storeOperation = rhi::ERTStoreOperation::Store;
	depthRTDef.clearColor     = rhi::ClearColor(0.f);
	passDef.SetDepthRenderTarget(depthRTDef);

	if (m_visibilityTexture.IsValid())
	{
		rg::RGRenderTargetDef visibilityRTDef;
		visibilityRTDef.textureView = m_visibilityTexture;
		visibilityRTDef.loadOperation = renderTargetLoadOp;
		visibilityRTDef.storeOperation = rhi::ERTStoreOperation::Store;
		visibilityRTDef.clearColor = rhi::ClearColor(idxNone<Uint32>, 0u, 0u, 0u);
		passDef.AddColorRenderTarget(visibilityRTDef);
	}

	VisBufferRenderingParams passParams;
	passParams.visibleMeshlets            = m_visibleMeshlets;
	passParams.visibleMeshletsCount       = m_visibleMeshletsCount;
	passParams.visibleMeshletsCapacity    = static_cast<Uint32>(m_visibleMeshlets->GetSize() / sizeof(rdr::HLSLStorage<GPUVisibleMeshlet>));
	passParams.hackVisibleMeshletsAddress = m_visibleMeshlets->GetResource()->GetBuffer()->GetRHI().GetDeviceAddress();

	passDef.perPassParams = graphBuilder.CreateGPUData(passParams);

	return passDef;
}

rdr::PipelineStateID VisibilityBufferRenderingPipeline::CreatePipelineForBatch(const gp::GeometryPassParams& geometryPassParams, const mat::GeometryBatchPermutation& batch, gp::EGeometryPass pass) const
{
	SPT_PROFILER_FUNCTION();

	const rhi::GraphicsPipelineDefinition pipelineDef
	{
		.primitiveTopology = rhi::EPrimitiveTopology::TriangleList,
		.rasterizationDefinition =
		{
			.cullMode = batch.DOUBLE_SIDED ? rhi::ECullMode::None : rhi::ECullMode::Back,
		},
		.renderTargetsDefinition =
		{
			.colorRTsDefinition =
			{
				rhi::ColorRenderTargetDefinition
				{
					.format         = m_visibilityTexture->GetFormat(),
					.colorBlendType = rhi::ERenderTargetBlendType::Disabled,
					.alphaBlendType = rhi::ERenderTargetBlendType::Disabled,
				}
			},
			.depthRTDefinition = rhi::DepthRenderTargetDefinition
			{
				.format = geometryPassParams.depth->GetFormat(),
				.depthCompareOp = rhi::ECompareOp::Greater,
			}
		}
	};

	gp::GeometryPipelinePermutation permutation;
	permutation.BATCH                    = batch;
	permutation.GEOMETRY_PASS_IDX        = static_cast<Int32>(pass);
	permutation.GEOMETRY_PIPELINE_SHADER = "\"GeometryRendering/GeometryVisibilityBuffer.hlsli\"";

	return GeometryVisBufferPSO::GetPermutation(pipelineDef, permutation);
}

} // vis_pass


// Must match MAX_VISIBLE_MESHLETS in GeometryCommon.hlsli
static constexpr Uint32 maxVisibleMeshletsNum = 1u << 24u;

static constexpr Uint32 defaultVisibleMeshletsNum = 1u << 19u;
SPT_STATIC_CHECK(defaultVisibleMeshletsNum <= maxVisibleMeshletsNum);

// More than one, because a frame after an overflow has incomplete history HiZ and asks for too many meshlets
static constexpr Uint32 overflowFramesToResize = 3u;


// Shared with the readback jobs, which can outlive the renderer
struct VisibleMeshletsOverflowState
{
	lib::Lock lock;

	Uint32 capacity          = 0u;
	Uint32 overflowFramesNum = 0u;
	Uint32 minRequiredNum    = maxValue<Uint32>;

	lib::InlineDynamicArray<lib::SharedPtr<rdr::Buffer>, 4u> freeCountReadbacks;
};


VisPassRenderer::VisPassRenderer()
	: m_overflowState(lib::MakeShared<VisibleMeshletsOverflowState>())
{
	rhi::BufferDefinition countBufferDef;
	countBufferDef.size  = sizeof(Uint32);
	countBufferDef.usage = lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferSrc, rhi::EBufferUsage::TransferDst);
	m_visibleMeshletsCount = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("Visible Meshlets Count"), countBufferDef, rhi::EMemoryUsage::GPUOnly);

	CreateVisibleMeshletsBuffer(defaultVisibleMeshletsNum);
}

gp::GeometryPipelineExecutor* VisPassRenderer::CreatePipelineExecutor(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const VisPassParams& visPassParams)
{
	SPT_PROFILER_FUNCTION();

	SPT_RG_DIAGNOSTICS_SCOPE(graphBuilder, "Visibliity Buffer");

	SPT_CHECK(visPassParams.geometryPassParams.depth.IsValid());
	SPT_CHECK(visPassParams.geometryPassParams.hiZ.IsValid());
	SPT_CHECK(visPassParams.visibilityTexture.IsValid());

	ResizeOverflowingBuffer();

	const rg::RGBufferViewHandle visibleMeshlets      = graphBuilder.AcquireExternalBufferView(m_visibleMeshlets->GetFullView());
	const rg::RGBufferViewHandle visibleMeshletsCount = graphBuilder.AcquireExternalBufferView(m_visibleMeshletsCount->GetFullView());

	visibleMeshlets->SetNonDeterministic(); // atomics

	vis_pass::VisibilityBufferRenderingPipeline* pipeline = graphBuilder.GetMemoryArena().Allocate<vis_pass::VisibilityBufferRenderingPipeline>(visPassParams.visibilityTexture, visibleMeshlets, visibleMeshletsCount);

	return gp::CreateExecutor(graphBuilder, visPassParams.geometryPassParams, *pipeline);
}

VisPassResult VisPassRenderer::FinishPipelineExecution(rg::RenderGraphBuilder& graphBuilder, const VisPassParams& visPassParams, gp::GeometryPipelineExecutor* executor) const
{
	const rg::RGBufferViewHandle visibleMeshlets = graphBuilder.AcquireExternalBufferView(m_visibleMeshlets->GetFullView());

	gp::DestroyExecutor(executor);

	if (visPassParams.geometryPassParams.historyHiZ.IsValid())
	{
		ReadBackMeshletsCount(graphBuilder);
	}

	VisPassResult result;
	result.visibleMeshlets = visibleMeshlets;

	return result;
}

void VisPassRenderer::ResizeOverflowingBuffer()
{
	SPT_PROFILER_FUNCTION();

	const Uint32 oldCapacity = m_overflowState->capacity; // no lock: jobs never write the capacity

	if (oldCapacity == maxVisibleMeshletsNum)
	{
		return;
	}

	Uint32 requiredNum = 0u;
	{
		const lib::LockGuard lock(m_overflowState->lock);

		if (m_overflowState->overflowFramesNum < overflowFramesToResize)
		{
			return;
		}

		requiredNum = m_overflowState->minRequiredNum;
	}

	const Uint32 paddedNum   = math::Utils::RoundUpToPowerOf2(requiredNum + requiredNum / 4u);
	const Uint32 newCapacity = std::min(paddedNum, maxVisibleMeshletsNum);
	SPT_CHECK(newCapacity > oldCapacity);

	CreateVisibleMeshletsBuffer(newCapacity);

	SPT_LOG_TRACE(VisPassRenderer, "Visible meshlets buffer resized from {} to {}, {} meshlets required", oldCapacity, newCapacity, requiredNum);
}

void VisPassRenderer::ReadBackMeshletsCount(rg::RenderGraphBuilder& graphBuilder) const
{
	SPT_PROFILER_FUNCTION();

	lib::SharedPtr<rdr::Buffer> countReadback;
	{
		const lib::LockGuard lock(m_overflowState->lock);

		if (!m_overflowState->freeCountReadbacks.IsEmpty())
		{
			countReadback = std::move(m_overflowState->freeCountReadbacks.Back());
			m_overflowState->freeCountReadbacks.PopBack();
		}
	}

	if (!countReadback)
	{
		const rhi::BufferDefinition readbackDef(sizeof(Uint32), rhi::EBufferUsage::TransferDst);
		countReadback = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("Visible Meshlets Count Readback"), readbackDef, rhi::EMemoryUsage::GPUToCpu);
	}

	const rg::RGBufferViewHandle visibleMeshletsCount = graphBuilder.AcquireExternalBufferView(m_visibleMeshletsCount->GetFullView());
	const rg::RGBufferViewHandle countReadbackView    = graphBuilder.AcquireExternalBufferView(countReadback->GetFullView());

	graphBuilder.CopyFullBuffer(RG_DEBUG_NAME("Read Back Visible Meshlets Count"), visibleMeshletsCount, countReadbackView);

	js::Launch(SPT_GENERIC_JOB_NAME,
			   [overflowState = m_overflowState,
				countReadback,
				frameCapacity = m_overflowState->capacity] // no lock: jobs never write the capacity
			   {
				   const Uint32 requiredNum = countReadback->Map<Uint32>()[0];

				   const lib::LockGuard lock(overflowState->lock);

				   // Jobs can lag behind the GPU, so more buffers than fit here can be in use
				   if (!overflowState->freeCountReadbacks.IsFull())
				   {
					   overflowState->freeCountReadbacks.EmplaceBack(countReadback);
				   }

				   if (frameCapacity != overflowState->capacity)
				   {
					   return;
				   }

				   if (requiredNum > frameCapacity)
				   {
					   ++overflowState->overflowFramesNum;
					   overflowState->minRequiredNum = std::min(overflowState->minRequiredNum, requiredNum);
				   }
				   else
				   {
					   overflowState->overflowFramesNum = 0u;
					   overflowState->minRequiredNum    = maxValue<Uint32>;
				   }
			   },
			   js::Prerequisites(graphBuilder.GetGPUFinishedEvent()));
}

void VisPassRenderer::CreateVisibleMeshletsBuffer(Uint32 capacity)
{
	SPT_CHECK(capacity <= maxVisibleMeshletsNum);

	rhi::BufferDefinition meshletsBufferDef;
	meshletsBufferDef.size  = sizeof(rdr::HLSLStorage<GPUVisibleMeshlet>) * static_cast<Uint64>(capacity);
	meshletsBufferDef.usage = lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst);
	m_visibleMeshlets = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("Visible Meshlets"), meshletsBufferDef, rhi::EMemoryUsage::GPUOnly);

	const lib::LockGuard lock(m_overflowState->lock);
	m_overflowState->capacity          = capacity;
	m_overflowState->overflowFramesNum = 0u;
	m_overflowState->minRequiredNum    = maxValue<Uint32>;
}

} // spt::rsc
