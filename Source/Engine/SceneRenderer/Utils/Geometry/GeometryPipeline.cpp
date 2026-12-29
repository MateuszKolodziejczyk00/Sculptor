#include "GeometryPipeline.h"
#include "ResourcesManager.h"
#include "RenderGraphBuilder.h"
#include "Utils/ViewRenderingSpec.h"
#include "SceneRenderer/RenderStages/Utils/hiZRenderer.h"
#include "JobSystem.h"


namespace spt::rsc::gp
{

struct GeometryPipelineContext
{
	explicit GeometryPipelineContext(GeometryRenderingPipeline& inPipeline)
		: pipeline(inPipeline)
	{ }

	GeometryRenderingPipeline& pipeline;
};

BEGIN_SHADER_STRUCT(DispatchOccludedBatchElementsCommand)
	SHADER_STRUCT_FIELD(Uint32, dispatchGroupsX)
	SHADER_STRUCT_FIELD(Uint32, dispatchGroupsY)
	SHADER_STRUCT_FIELD(Uint32, dispatchGroupsZ)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(OccludedBatchElement)
	SHADER_STRUCT_FIELD(Uint32, batchElemIdx)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(OccludedMeshletData)
	SHADER_STRUCT_FIELD(Uint32, batchElemIdx)
	SHADER_STRUCT_FIELD(Uint32, localMeshletIdx)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(GeometryTaskGroup)
	SHADER_STRUCT_FIELD(Uint32, batchElemIdx)
	SHADER_STRUCT_FIELD(Uint32, firstLocalMeshletIdx)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(GeometryCullingParams)
	SHADER_STRUCT_FIELD(math::Vector2f,            hiZResolution)
	SHADER_STRUCT_FIELD(math::Vector2f,            historyHiZResolution)
	SHADER_STRUCT_FIELD(Bool,                      hasHistoryHiZ)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>, hiZTexture) // valid only for 2nd pass
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>, historyHiZTexture)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(GeometryCullSubmeshes_VisibleGeometryPassParams)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<GeometryTaskGroup>,                    taskGroups)
	SHADER_STRUCT_FIELD(Uint32,                                                   taskGroupsCapacity)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<Uint32>,                               taskGroupsNums) /* Per geometry batch idx. Counts also task groups that didn't fit in the capacity */
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<DispatchOccludedBatchElementsCommand>, drawTaskGroupsCommand)

	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<OccludedBatchElement>,                 occludedBatchElements)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<Uint32>,                               occludedBatchElementsCount)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<DispatchOccludedBatchElementsCommand>, dispatchOccludedElementsCommand)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(GeometryCullSubmeshes_DisoccludedGeometryPassParams)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<GeometryTaskGroup>,                    taskGroups)
	SHADER_STRUCT_FIELD(Uint32,                                                   taskGroupsCapacity)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<Uint32>,                               taskGroupsNums)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<DispatchOccludedBatchElementsCommand>, drawTaskGroupsCommand)

	SHADER_STRUCT_FIELD(gfx::TypedBuffer<OccludedBatchElement>, occludedBatchElements)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<Uint32>,               occludedBatchElementsCount)
END_SHADER_STRUCT();


BEGIN_RG_NODE_PARAMETERS_STRUCT(IndirectGeometryBatchDrawParams)
	RG_BUFFER_VIEW(drawCommand, rg::ERGBufferAccess::Read, rhi::EPipelineStage::DrawIndirect)
END_RG_NODE_PARAMETERS_STRUCT();


static rdr::GPUPtr<GeometryCullingParams> CreateCullingParams(rg::RenderGraphBuilder& graphBuilder, rg::RGTextureViewHandle hiZ, rg::RGTextureViewHandle historyHiZ)
{
	const Bool hasHistoryHiZ = historyHiZ.IsValid();

	GeometryCullingParams visCullingParams;
	visCullingParams.hiZResolution        = hiZ ? hiZ->GetResolution2D().cast<Real32>() : math::Vector2f{};
	visCullingParams.historyHiZResolution = hasHistoryHiZ ? historyHiZ->GetResolution2D().cast<Real32>() : math::Vector2f{};
	visCullingParams.hasHistoryHiZ        = hasHistoryHiZ;
	visCullingParams.hiZTexture           = hiZ;
	visCullingParams.historyHiZTexture    = historyHiZ;

	return graphBuilder.CreateGPUData(visCullingParams);
}


BEGIN_SHADER_STRUCT(GeometryDrawMeshes_VisibleGeometryPassParams)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<GeometryTaskGroup>, taskGroups)

	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<OccludedMeshletData>,                  occludedMeshlets)
	SHADER_STRUCT_FIELD(Uint32,                                                   occludedMeshletsCapacity)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<Uint32>,                               occludedMeshletsNums) /* Per geometry batch idx. Counts also meshlets that didn't fit in the capacity */
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<DispatchOccludedBatchElementsCommand>, occludedMeshletsDispatchCommand)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(GeometryDrawMeshes_DisoccludedGeometryPassParams)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<GeometryTaskGroup>, taskGroups)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(GeometryDrawMeshes_DisoccludedMeshletsPassParams)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<OccludedMeshletData>, occludedMeshlets)
	SHADER_STRUCT_FIELD(Uint32,                                  occludedMeshletsCapacity)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<Uint32>,              occludedMeshletsNums)
END_SHADER_STRUCT();


template<EGeometryPass passIdx>
struct GeometryPassTraits
{
};

template<>
struct GeometryPassTraits<EGeometryPass::VisibleGeometryPass>
{
	using DrawMeshesParamsType = GeometryDrawMeshes_VisibleGeometryPassParams;

	static constexpr const char* GetPassName() { return "Visible Geometry Pass"; }
};

template<>
struct GeometryPassTraits<EGeometryPass::DisoccludedGeometryPass>
{
	using DrawMeshesParamsType = GeometryDrawMeshes_DisoccludedGeometryPassParams;

	static constexpr const char* GetPassName() { return "Disoccluded Geometry Pass"; }
};

template<>
struct GeometryPassTraits<EGeometryPass::DisoccludedMeshletsPass>
{
	using DrawMeshesParamsType = GeometryDrawMeshes_DisoccludedMeshletsPassParams;

	static constexpr const char* GetPassName() { return "Disoccluded Meshlets Pass"; }
};


static constexpr Uint32 minElementsCapacity         = 4096u;
static constexpr Uint32 minTaskGroupsCapacity       = 4096u;
static constexpr Uint32 minOccludedMeshletsCapacity = 16u * 1024u;


// Feedback is a few frames old, so it gets a margin. What still doesn't fit is not drawn until the next feedback
static Uint32 ComputeBatchCapacity(Uint32 requiredNum, Uint32 minCapacity)
{
	return std::max(requiredNum + requiredNum / 2u, minCapacity);
}


struct BatchGPUData
{
	mat::GeometryBatchPermutation permutation;

	GeometryGPUBatchData batchData;

	rg::RGBufferViewHandle                       taskGroups;
	Uint32                                       taskGroupsCapacity = 0u;
	lib::StaticArray<rg::RGBufferViewHandle, 2u> drawTaskGroupsCommands; // Visible and disoccluded geometry pass

	rg::RGBufferViewHandle occludedBatchElements;
	rg::RGBufferViewHandle occludedBatchElementsCount;
	rg::RGBufferViewHandle dispatchOccludedBatchElementsCommand;

	rg::RGBufferViewHandle occludedMeshlets;
	Uint32                 occludedMeshletsCapacity = 0u;
	rg::RGBufferViewHandle dispatchOccludedMeshletsCommand;
};


static BatchGPUData CreateGPUBatch(rg::RenderGraphBuilder& graphBuilder, Uint32 elementsCapacity, Uint32 taskGroupsCapacity, Uint32 occludedMeshletsCapacity)
{
	SPT_PROFILER_FUNCTION();

	BatchGPUData batchGPUData;
	batchGPUData.taskGroups                           = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("Task Groups"), sizeof(GeometryTaskGroup) * taskGroupsCapacity);
	batchGPUData.taskGroupsCapacity                   = taskGroupsCapacity;
	batchGPUData.occludedBatchElements                = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("Occluded Batch Elements"), sizeof(OccludedBatchElement) * elementsCapacity);
	batchGPUData.occludedBatchElementsCount           = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("Occluded Batch Elements Count"), sizeof(Uint32));
	batchGPUData.dispatchOccludedBatchElementsCommand = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("Dispatch Occluded Batch Elements Command"), sizeof(DispatchOccludedBatchElementsCommand));
	batchGPUData.occludedMeshlets                     = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("Occluded Meshlets"), sizeof(OccludedMeshletData) * occludedMeshletsCapacity);
	batchGPUData.occludedMeshletsCapacity             = occludedMeshletsCapacity;
	batchGPUData.dispatchOccludedMeshletsCommand      = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("Dispatch Occluded Meshlets Command"), sizeof(DispatchOccludedBatchElementsCommand));

	for (rg::RGBufferViewHandle& drawTaskGroupsCommand : batchGPUData.drawTaskGroupsCommands)
	{
		drawTaskGroupsCommand = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("Draw Task Groups Command"), sizeof(DispatchOccludedBatchElementsCommand));
		graphBuilder.MemZeroBuffer(drawTaskGroupsCommand);
		graphBuilder.FillBuffer(RG_DEBUG_NAME("Initialize Draw Task Groups Command YZ"), drawTaskGroupsCommand, sizeof(Uint32), 2u * sizeof(Uint32), 1u);
	}

	graphBuilder.MemZeroBuffer(batchGPUData.occludedBatchElementsCount);
	graphBuilder.MemZeroBuffer(batchGPUData.dispatchOccludedBatchElementsCommand);
	graphBuilder.FillBuffer(RG_DEBUG_NAME("Initialize Dispatch Occluded Batch Elements Command YZ"), batchGPUData.dispatchOccludedBatchElementsCommand, sizeof(Uint32), 2u * sizeof(Uint32), 1u);
	graphBuilder.MemZeroBuffer(batchGPUData.dispatchOccludedMeshletsCommand);
	graphBuilder.FillBuffer(RG_DEBUG_NAME("Initialize Dispatch Occluded Meshlets Command YZ"), batchGPUData.dispatchOccludedMeshletsCommand, sizeof(Uint32), 2u * sizeof(Uint32), 1u);

	// Non-deterministic because of atomics
	batchGPUData.taskGroups->SetNonDeterministic();
	batchGPUData.occludedBatchElements->SetNonDeterministic();
	batchGPUData.occludedMeshlets->SetNonDeterministic();

	return batchGPUData;
}


// Buffers of a view shared by its batches
struct ViewGPUData
{
	rg::RGBufferViewHandle elements;
	rg::RGBufferViewHandle elementsNums;
	rg::RGBufferViewHandle occludedMeshletsNums;
	lib::StaticArray<rg::RGBufferViewHandle, 2u> taskGroupsNums; // Visible and disoccluded geometry pass
};


static ViewGPUData CreateViewGPUData(rg::RenderGraphBuilder& graphBuilder)
{
	const Uint64 batchesNumsSize = sizeof(Uint32) * mat::maxDrawBatchesNum;

	ViewGPUData viewGPUData;
	viewGPUData.elementsNums         = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("Batch Elements Nums"), batchesNumsSize);
	viewGPUData.occludedMeshletsNums = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("Occluded Meshlets Nums"), batchesNumsSize);

	graphBuilder.MemZeroBuffer(viewGPUData.elementsNums);
	graphBuilder.MemZeroBuffer(viewGPUData.occludedMeshletsNums);

	for (rg::RGBufferViewHandle& taskGroupsNums : viewGPUData.taskGroupsNums)
	{
		taskGroupsNums = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("Task Groups Nums"), batchesNumsSize);
		graphBuilder.MemZeroBuffer(taskGroupsNums);
	}

	return viewGPUData;
}


static lib::DynamicArray<BatchGPUData> BuildGPUBatches(rg::RenderGraphBuilder& graphBuilder, const GeometryPassParams& geometryPassParams, INOUT ViewGPUData& viewGPUData)
{
	SPT_PROFILER_FUNCTION();

	const GeometryPassDataCollection& passData = geometryPassParams.geometryPassData;

	const ViewFeedback& feedback = *geometryPassParams.feedback;

	lib::DynamicArray<BatchGPUData> batchesGPUData;
	batchesGPUData.reserve(passData.geometryBatches.size());

	Uint32 viewElementsCapacity = 0u;

	for (Uint32 batchIdx = 0u; batchIdx < passData.geometryBatches.size(); ++batchIdx)
	{
		const Uint32 elementsCapacity         = ComputeBatchCapacity(feedback.elementsNums[batchIdx], minElementsCapacity);
		const Uint32 taskGroupsCapacity       = ComputeBatchCapacity(feedback.taskGroupsNums[batchIdx], minTaskGroupsCapacity);
		const Uint32 occludedMeshletsCapacity = ComputeBatchCapacity(feedback.occludedMeshletsNums[batchIdx], minOccludedMeshletsCapacity);

		BatchGPUData& batchGPUData = batchesGPUData.emplace_back(CreateGPUBatch(graphBuilder, elementsCapacity, taskGroupsCapacity, occludedMeshletsCapacity));
		batchGPUData.permutation                = passData.geometryBatches[batchIdx];
		batchGPUData.batchData.elementsOffset   = viewElementsCapacity;
		batchGPUData.batchData.elementsCapacity = elementsCapacity;
		batchGPUData.batchData.elementsNums     = viewGPUData.elementsNums;
		batchGPUData.batchData.batchIdx         = batchIdx;

		viewElementsCapacity += elementsCapacity;
	}

	if (!batchesGPUData.empty())
	{
		viewGPUData.elements = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("Batch Elements"), sizeof(rdr::HLSLStorage<GeometryBatchElement>) * viewElementsCapacity);
		viewGPUData.elements->SetNonDeterministic(); // atomics

		for (BatchGPUData& batchGPUData : batchesGPUData)
		{
			batchGPUData.batchData.batchElements = viewGPUData.elements;
		}
	}

	return batchesGPUData;
}


BEGIN_SHADER_STRUCT(BatchElementsRange)
	SHADER_STRUCT_FIELD(Uint32, offset)
	SHADER_STRUCT_FIELD(Uint32, capacity)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(ExpandDrawsConstants)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<DrawGPUData>,              draws)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<mat::MaterialDataHandle>,  materialSets)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<mat::MaterialDrawGPUData>, materialDraws)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<GeometryBatchElement>,   rwElements)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<Uint32>,                 rwElementsNums)
	SHADER_STRUCT_FIELD(Uint32,                                        drawsNum)
	SHADER_STRUCT_FIELD(Uint32,                                        drawList)
	SHADER_STRUCT_FIELD(SPT_SINGLE_ARG(lib::StaticArray<BatchElementsRange, mat::maxDrawBatchesNum>), elementsRanges) /* Per geometry batch idx */
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(ExpandDrawsPSO, "Sculptor/GeometryRendering/Geometry_ExpandDraws.hlsl", ExpandDrawsCS);


static void ExpandDraws(rg::RenderGraphBuilder& graphBuilder, const GeometryPassParams& geometryPassParams, const ViewGPUData& viewGPUData, lib::Span<const BatchGPUData> gpuBatches)
{
	SPT_PROFILER_FUNCTION();

	if (gpuBatches.empty())
	{
		return;
	}

	const GeometryPassDataCollection& passData = geometryPassParams.geometryPassData;

	ExpandDrawsConstants shaderConstants;
	shaderConstants.draws          = passData.draws;
	shaderConstants.materialSets   = passData.materialSets;
	shaderConstants.materialDraws  = passData.materialDraws;
	shaderConstants.rwElements     = viewGPUData.elements;
	shaderConstants.rwElementsNums = viewGPUData.elementsNums;
	shaderConstants.drawsNum       = passData.drawsNum;
	shaderConstants.drawList       = static_cast<Uint32>(passData.drawList);

	for (const BatchGPUData& batchGPUData : gpuBatches)
	{
		BatchElementsRange& elementsRange = shaderConstants.elementsRanges[batchGPUData.batchData.batchIdx];
		elementsRange.offset   = batchGPUData.batchData.elementsOffset;
		elementsRange.capacity = batchGPUData.batchData.elementsCapacity;
	}

	graphBuilder.Dispatch(RG_DEBUG_NAME("Expand Draws"),
						  ExpandDrawsPSO::pso,
						  math::Vector3u(math::Utils::DivideCeil(passData.drawsNum, 64u), 1u, 1u),
						  rg::ShaderParams(shaderConstants));
}


static void StoreFeedback(lib::Span<std::atomic<Uint32>> feedbackNums, rdr::Buffer& requiredNumsReadback)
{
	const rhi::RHIMappedBuffer<Uint32> requiredNums = requiredNumsReadback.Map<Uint32>();

	for (SizeType batchIdx = 0u; batchIdx < feedbackNums.size(); ++batchIdx)
	{
		// Falls slowly, so a view that looks away for a moment or renders a frame without occlusion culling keeps its capacity
		const Uint32 prevNum = feedbackNums[batchIdx];
		feedbackNums[batchIdx] = std::max<Uint32>(requiredNums[batchIdx], prevNum - prevNum / 16u);
	}
}


static void ReadBackFeedback(rg::RenderGraphBuilder& graphBuilder, const GeometryPassParams& geometryPassParams, const ViewGPUData& viewGPUData)
{
	SPT_PROFILER_FUNCTION();

	const Uint64 batchesNumsSize = sizeof(Uint32) * mat::maxDrawBatchesNum;

	const lib::SharedRef<rdr::Buffer> elementsNums         = graphBuilder.DownloadBuffer(RG_DEBUG_NAME("Read Back Batch Elements Nums"), viewGPUData.elementsNums, 0u, batchesNumsSize);
	const lib::SharedRef<rdr::Buffer> taskGroupsNums       = graphBuilder.DownloadBuffer(RG_DEBUG_NAME("Read Back Task Groups Nums"), viewGPUData.taskGroupsNums[0], 0u, batchesNumsSize);
	const lib::SharedRef<rdr::Buffer> occludedMeshletsNums = graphBuilder.DownloadBuffer(RG_DEBUG_NAME("Read Back Occluded Meshlets Nums"), viewGPUData.occludedMeshletsNums, 0u, batchesNumsSize);

	js::Launch(SPT_GENERIC_JOB_NAME,
			   [feedback = geometryPassParams.feedback, elementsNums, taskGroupsNums, occludedMeshletsNums]
			   {
				   StoreFeedback(feedback->elementsNums, *elementsNums);
				   StoreFeedback(feedback->taskGroupsNums, *taskGroupsNums);
				   StoreFeedback(feedback->occludedMeshletsNums, *occludedMeshletsNums);
			   },
			   js::Prerequisites(graphBuilder.GetGPUFinishedEvent()));
}


BEGIN_SHADER_STRUCT(CullBatchElementsPermutation)
	SHADER_STRUCT_FIELD(Int32, GEOMETRY_PASS_IDX)
END_SHADER_STRUCT();


COMPUTE_PSO(CullBatchElementsPSO)
{
	COMPUTE_SHADER("Sculptor/GeometryRendering/Geometry_CullSubmeshes.hlsl", CullSubmeshesCS);

	PERMUTATION_DOMAIN(CullBatchElementsPermutation);

	PRESET(passes)[2];

	static void PrecachePSOs(rdr::PSOCompilerInterface& compiler, const rdr::PSOPrecacheParams& params)
	{
		for (Int32 passIdx = 0; passIdx < 2; ++passIdx)
		{
			CullBatchElementsPermutation permutation;
			permutation.GEOMETRY_PASS_IDX = passIdx;
			passes[passIdx] = CompilePermutation(compiler, permutation);
		}
	}
};


template<EGeometryPass passIdx>
void CullBatchElements(rg::RenderGraphBuilder& graphBuilder, const ViewGPUData& viewGPUData, lib::Span<const BatchGPUData> gpuBatches)
{
	SPT_PROFILER_FUNCTION();

	SPT_RG_DIAGNOSTICS_SCOPE(graphBuilder, "Geometry Culling");

	static_assert(passIdx == EGeometryPass::VisibleGeometryPass || passIdx == EGeometryPass::DisoccludedGeometryPass);

	using CullSubmeshesParams = std::conditional_t<passIdx == EGeometryPass::VisibleGeometryPass, GeometryCullSubmeshes_VisibleGeometryPassParams, GeometryCullSubmeshes_DisoccludedGeometryPassParams>;

	for (const BatchGPUData& batchGPUData : gpuBatches)
	{
		CullSubmeshesParams cullSubmeshesParams;
		cullSubmeshesParams.taskGroups                 = batchGPUData.taskGroups;
		cullSubmeshesParams.taskGroupsCapacity         = batchGPUData.taskGroupsCapacity;
		cullSubmeshesParams.taskGroupsNums             = viewGPUData.taskGroupsNums[static_cast<SizeType>(passIdx)];
		cullSubmeshesParams.drawTaskGroupsCommand      = batchGPUData.drawTaskGroupsCommands[static_cast<SizeType>(passIdx)];
		cullSubmeshesParams.occludedBatchElements      = batchGPUData.occludedBatchElements;
		cullSubmeshesParams.occludedBatchElementsCount = batchGPUData.occludedBatchElementsCount;
		if constexpr (passIdx == EGeometryPass::VisibleGeometryPass)
		{
			cullSubmeshesParams.dispatchOccludedElementsCommand = batchGPUData.dispatchOccludedBatchElementsCommand;
		}

		if constexpr (passIdx == EGeometryPass::VisibleGeometryPass)
		{
			// The number of elements is known only on the GPU. Threads over it do nothing
			const Uint32 groupSize = 64u;
			const Uint32 dispatchGroups = math::Utils::DivideCeil(batchGPUData.batchData.elementsCapacity, groupSize);

			graphBuilder.Dispatch(RG_DEBUG_NAME_FORMATTED("Cull Submeshes ({})", GeometryPassTraits<passIdx>::GetPassName()),
								  CullBatchElementsPSO::passes[static_cast<Int32>(passIdx)],
								  dispatchGroups,
								  rg::ShaderParams(batchGPUData.batchData, cullSubmeshesParams));
		}
		else if constexpr (passIdx == EGeometryPass::DisoccludedGeometryPass)
		{
			graphBuilder.DispatchIndirect(RG_DEBUG_NAME_FORMATTED("Cull Submeshes ({})", GeometryPassTraits<passIdx>::GetPassName()),
										  CullBatchElementsPSO::passes[static_cast<Int32>(passIdx)],
										  batchGPUData.dispatchOccludedBatchElementsCommand,
										  0u,
										  rg::ShaderParams(batchGPUData.batchData, cullSubmeshesParams));
		}
	}
}


template<EGeometryPass passIdx>
static void CreateRenderPass(rg::RenderGraphBuilder& graphBuilder, const GeometryPassParams& geometryPassParams, const GeometryPipelineContext& pipelineContext)
{
	SPT_PROFILER_FUNCTION();

	const RenderPassDefinition renderPassDef = pipelineContext.pipeline.CreateRenderPassDefinition(graphBuilder, geometryPassParams, passIdx);
	
	graphBuilder.RenderPass(RG_DEBUG_NAME_FORMATTED("Geometry Pass ({})", GeometryPassTraits<passIdx>::GetPassName()),
							renderPassDef,
							rg::ShaderParams(renderPassDef.perPassParams),
							[resolution = renderPassDef.resolution](const lib::SharedRef<rdr::RenderContext>& renderContext, rdr::CommandRecorder& recorder)
							{
								recorder.SetViewport(math::AlignedBox2f(math::Vector2f(0.f, 0.f), resolution.cast<Real32>()), 0.f, 1.f);
								recorder.SetScissor(math::AlignedBox2u(math::Vector2u(0, 0), resolution));
							});
}


template<EGeometryPass passIdx>
static void DrawBatchElements(rg::RenderGraphBuilder& graphBuilder, const GeometryPassParams& geometryPassParams, const GeometryPipelineContext& pipelineContext, const ViewGPUData& viewGPUData, lib::Span<const BatchGPUData> gpuBatches)
{
	SPT_PROFILER_FUNCTION();

	static_assert(passIdx == EGeometryPass::VisibleGeometryPass || passIdx == EGeometryPass::DisoccludedGeometryPass);

	using GeometryDrawMeshesParams = typename GeometryPassTraits<passIdx>::DrawMeshesParamsType;

	CreateRenderPass<passIdx>(graphBuilder, geometryPassParams, pipelineContext);

	for (const BatchGPUData& batchGPUData : gpuBatches)
	{
		GeometryDrawMeshesParams drawMeshesParams;
		drawMeshesParams.taskGroups = batchGPUData.taskGroups;

		if constexpr (passIdx == EGeometryPass::VisibleGeometryPass)
		{
			drawMeshesParams.occludedMeshlets                = batchGPUData.occludedMeshlets;
			drawMeshesParams.occludedMeshletsCapacity        = batchGPUData.occludedMeshletsCapacity;
			drawMeshesParams.occludedMeshletsNums            = viewGPUData.occludedMeshletsNums;
			drawMeshesParams.occludedMeshletsDispatchCommand = batchGPUData.dispatchOccludedMeshletsCommand;
		}

		const rdr::PipelineStateID pipeline = pipelineContext.pipeline.CreatePipelineForBatch(geometryPassParams, batchGPUData.permutation, passIdx);

		IndirectGeometryBatchDrawParams indirectDrawParams;
		indirectDrawParams.drawCommand = batchGPUData.drawTaskGroupsCommands[static_cast<SizeType>(passIdx)];

		graphBuilder.AddSubpass(RG_DEBUG_NAME_FORMATTED("Batch Subpass ({})", GeometryPassTraits<passIdx>::GetPassName()),
								rg::ShaderParams(drawMeshesParams, batchGPUData.batchData),
								std::tie(indirectDrawParams),
								[indirectDrawParams, pipeline]
								(const lib::SharedRef<rdr::RenderContext>& renderContext, rdr::CommandRecorder& recorder)
								{
									recorder.BindGraphicsPipeline(pipeline);

									const rdr::BufferView& drawCommandView = indirectDrawParams.drawCommand->GetResourceRef();

									recorder.DrawMeshTasksIndirect(drawCommandView.GetBuffer(),
																   drawCommandView.GetOffset(),
																   sizeof(DispatchOccludedBatchElementsCommand),
																   1u);
								});
	}
}


static void DrawDisoccludedMeshlets(rg::RenderGraphBuilder& graphBuilder, const GeometryPassParams& geometryPassParams, const GeometryPipelineContext& pipelineContext, const ViewGPUData& viewGPUData, lib::Span<const BatchGPUData> gpuBatches)
{
	SPT_PROFILER_FUNCTION();

	constexpr EGeometryPass passIdx = EGeometryPass::DisoccludedMeshletsPass;

	CreateRenderPass<passIdx>(graphBuilder, geometryPassParams, pipelineContext);

	for (const BatchGPUData& batchGPUData : gpuBatches)
	{
		GeometryDrawMeshes_DisoccludedMeshletsPassParams drawMeshesParams;
		drawMeshesParams.occludedMeshlets         = batchGPUData.occludedMeshlets;
		drawMeshesParams.occludedMeshletsCapacity = batchGPUData.occludedMeshletsCapacity;
		drawMeshesParams.occludedMeshletsNums     = viewGPUData.occludedMeshletsNums;

		const rdr::PipelineStateID pipeline = pipelineContext.pipeline.CreatePipelineForBatch(geometryPassParams, batchGPUData.permutation, passIdx);

		IndirectGeometryBatchDrawParams indirectDrawParams;
		indirectDrawParams.drawCommand = batchGPUData.dispatchOccludedMeshletsCommand;

		graphBuilder.AddSubpass(RG_DEBUG_NAME("Batch Subpass"),
								rg::ShaderParams(drawMeshesParams, batchGPUData.batchData),
								std::tie(indirectDrawParams),
								[indirectDrawParams, pipeline]
								(const lib::SharedRef<rdr::RenderContext>& renderContext, rdr::CommandRecorder& recorder)
								{
									recorder.BindGraphicsPipeline(pipeline);

									const rdr::BufferView& dispatchCommandView = indirectDrawParams.drawCommand->GetResourceRef();

									recorder.DrawMeshTasksIndirect(dispatchCommandView.GetBuffer(),
																   dispatchCommandView.GetOffset(),
																   sizeof(DispatchOccludedBatchElementsCommand),
																   1u);
								});
	}
}


static void DrawGeometryVisibleLastFrame(rg::RenderGraphBuilder& graphBuilder, const GeometryPassParams& geometryPassParams, const GeometryPipelineContext& pipelineContext, const ViewGPUData& viewGPUData, lib::Span<const BatchGPUData> gpuBatches)
{
	SPT_PROFILER_FUNCTION();

	ExpandDraws(graphBuilder, geometryPassParams, viewGPUData, gpuBatches);
	CullBatchElements<EGeometryPass::VisibleGeometryPass>(graphBuilder, viewGPUData, gpuBatches);
	DrawBatchElements<EGeometryPass::VisibleGeometryPass>(graphBuilder, geometryPassParams, pipelineContext, viewGPUData, gpuBatches);
	ReadBackFeedback(graphBuilder, geometryPassParams, viewGPUData);
}


static void DrawDisoccludedGeometry(rg::RenderGraphBuilder& graphBuilder, const GeometryPassParams& geometryPassParams, const GeometryPipelineContext& pipelineContext, const ViewGPUData& viewGPUData, lib::Span<const BatchGPUData> gpuBatches)
{
	SPT_PROFILER_FUNCTION();

	CullBatchElements<EGeometryPass::DisoccludedGeometryPass>(graphBuilder, viewGPUData, gpuBatches);
	DrawBatchElements<EGeometryPass::DisoccludedGeometryPass>(graphBuilder, geometryPassParams, pipelineContext, viewGPUData, gpuBatches);
	DrawDisoccludedMeshlets(graphBuilder, geometryPassParams, pipelineContext, viewGPUData, gpuBatches);
}


struct GeometryPipelineExecutor
{
	GeometryPipelineExecutor(rg::RenderGraphBuilder& graphBuilder, const GeometryPassParams& inGeometryPassParams, GeometryRenderingPipeline& inPipeline)
		 : geometryPassParams(inGeometryPassParams)
		 , pipelineContext(inPipeline)
	{
		cullingParams = CreateCullingParams(graphBuilder, geometryPassParams.hiZ, geometryPassParams.historyHiZ);

		viewGPUData = CreateViewGPUData(graphBuilder);
		gpuBatches  = BuildGPUBatches(graphBuilder, geometryPassParams, INOUT viewGPUData);
	}

	const GeometryPassParams& geometryPassParams;
	GeometryPipelineContext pipelineContext;

	rdr::GPUPtr<GeometryCullingParams> cullingParams;

	ViewGPUData                     viewGPUData;
	lib::DynamicArray<BatchGPUData> gpuBatches;
};


GeometryPipelineExecutor* CreateExecutor(rg::RenderGraphBuilder& graphBuilder, const GeometryPassParams& inGeometryPassParams, GeometryRenderingPipeline& inPipeline)
{
	return graphBuilder.GetMemoryArena().Allocate<GeometryPipelineExecutor>(graphBuilder, inGeometryPassParams, inPipeline);
}


void DestroyExecutor(GeometryPipelineExecutor* executor)
{
	executor->~GeometryPipelineExecutor();
}


void ExecuteFirstPass(rg::RenderGraphBuilder& graphBuilder, const GeometryPipelineExecutor& executor)
{
	SPT_PROFILER_FUNCTION();

	const rg::BindShaderParamsScope geometryCullingParamsScope(graphBuilder, rg::ShaderParams(executor.cullingParams));

	executor.pipelineContext.pipeline.Prologue(graphBuilder, executor.geometryPassParams);

	DrawGeometryVisibleLastFrame(graphBuilder, executor.geometryPassParams, executor.pipelineContext, executor.viewGPUData, executor.gpuBatches);
}


void ExecuteSecondPass(rg::RenderGraphBuilder& graphBuilder, const GeometryPipelineExecutor& executor)
{
	SPT_PROFILER_FUNCTION();

	const rg::BindShaderParamsScope geometryCullingParamsScope(graphBuilder, rg::ShaderParams(executor.cullingParams));

	DrawDisoccludedGeometry(graphBuilder, executor.geometryPassParams, executor.pipelineContext, executor.viewGPUData, executor.gpuBatches);
}


void ExecutePipeline(rg::RenderGraphBuilder& graphBuilder, const GeometryPassParams& geometryPassParams, GeometryRenderingPipeline& pipeline)
{
	SPT_PROFILER_FUNCTION();

	GeometryPipelineExecutor executor(graphBuilder, geometryPassParams, pipeline);

	ExecuteFirstPass(graphBuilder, executor);

	HiZ::CreateHierarchicalZ(graphBuilder, geometryPassParams.depth, geometryPassParams.hiZ->GetTexture());

	ExecuteSecondPass(graphBuilder, executor);

	HiZ::CreateHierarchicalZ(graphBuilder, geometryPassParams.depth, geometryPassParams.hiZ->GetTexture());
}

} // spt::rsc::gp
