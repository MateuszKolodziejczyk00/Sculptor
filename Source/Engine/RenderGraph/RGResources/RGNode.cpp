#include "RGResources/RGNode.h"
#include "CommandsRecorder/CommandRecorder.h"
#include "RHIBridge/RHIDependencyImpl.h"
#include "RenderGraphResourcesPool.h"
#include "GPUDiagnose/Diagnose.h"
#include "ResourcesManager.h"
#include "RGResources.h"
#include "GPUDiagnose/Profiler/GPUStatisticsCollector.h"
#include "RenderGraphBuilder.h"


namespace spt::rg
{

namespace helpers
{

rdr::EQueryFlags GetQueryFlags(ERenderGraphNodeType nodeType)
{
	switch (nodeType)
	{
	case rg::ERenderGraphNodeType::RenderPass:	return rdr::EQueryFlags::Rasterization;
	case rg::ERenderGraphNodeType::Dispatch:	return rdr::EQueryFlags::Compute;

	default:

		return rdr::EQueryFlags::None;
	}
}

} // helpers

//////////////////////////////////////////////////////////////////////////////////////////////////
// RGNode ========================================================================================

RGNode::RGNode(RenderGraphBuilder& owningGraphBuilder, const RenderGraphDebugName& name, RGNodeID id, ERenderGraphNodeType type)
	: m_owningGraphBuilder(owningGraphBuilder)
	, m_name(name)
	, m_id(id)
	, m_type(type)
	, m_texturesToAcquire(owningGraphBuilder.GetMemoryArena())
	, m_texturesToRelease(owningGraphBuilder.GetMemoryArena())
	, m_buffersToAcquire(owningGraphBuilder.GetMemoryArena())
	, m_buffersToRelease(owningGraphBuilder.GetMemoryArena())
	, m_textureViewsToAcquire(owningGraphBuilder.GetMemoryArena())
	, m_boundShaderParams(owningGraphBuilder.GetMemoryArena())
	, m_executed(false)
{ }

RenderGraphBuilder& RGNode::GetOwningGraphBuilder() const
{
	return m_owningGraphBuilder;
}

RGNodeID RGNode::GetID() const
{
	return m_id;
}

const lib::HashedString& RGNode::GetName() const
{
#if DEBUG_RENDER_GRAPH
	return m_name.Get();
#else
	static lib::HashedString dummyName("Unknown");
	return dummyName;
#endif // DEBUG_RENDER_GRAPH
}

ERenderGraphNodeType RGNode::GetType() const
{
	return m_type;
}

#if DEBUG_RENDER_GRAPH
void RGNode::SetDebugMetaData(RGNodeDebugMetaData metaData)
{
	m_debugMetaData = std::move(metaData);
}

const RGNodeDebugMetaData& RGNode::GetDebugMetaData() const
{
	return m_debugMetaData;
}
#endif // DEBUG_RENDER_GRAPH

#if RG_ENABLE_DIAGNOSTICS
void RGNode::SetDiagnosticsRecord(RGDiagnosticsRecord record)
{
	m_diagnosticsRecord = std::move(record);
}

const RGDiagnosticsRecord& RGNode::GetDiagnosticsRecord() const
{
	return m_diagnosticsRecord;
}
#endif // RG_ENABLE_DIAGNOSTICS

void RGNode::AddTextureToAcquire(RGTexture& texture)
{
	SPT_CHECK(!texture.GetAcquireNode().IsValid());

	texture.SetAcquireNode(this);
	m_texturesToAcquire.EmplaceBack(&texture);
}

void RGNode::AddTextureToRelease(RGTexture& texture)
{
	SPT_CHECK(!texture.GetReleaseNode().IsValid());

	texture.SetReleaseNode(this);
	m_texturesToRelease.EmplaceBack(&texture);
}

void RGNode::AddTextureViewToAcquire(RGTextureView& textureView)
{
	SPT_CHECK(!textureView.GetAcquireNode().IsValid());

	textureView.SetAcquireNode(this);
	m_textureViewsToAcquire.EmplaceBack(&textureView);
}

void RGNode::AddBufferToAcquire(RGBuffer& buffer)
{
	SPT_CHECK(!buffer.GetAcquireNode().IsValid());

	buffer.SetAcquireNode(this);
	m_buffersToAcquire.EmplaceBack(&buffer);
}

void RGNode::AddBufferToRelease(RGBuffer& buffer)
{
	SPT_CHECK(!buffer.GetReleaseNode().IsValid());

	buffer.SetReleaseNode(this);
	m_buffersToRelease.EmplaceBack(&buffer);
}

void RGNode::AddPreExecutionBarrier(rhi::EPipelineStage sourceStage, rhi::EAccessType sourceAccess, rhi::EPipelineStage destStage, rhi::EAccessType destAccess)
{
	m_preExecuteDependency.StageBarrier(sourceStage, sourceAccess, destStage, destAccess);
}

void RGNode::AddShaderParam(lib::HashedString type, rhi::DeviceAddress deviceAddress)
{
	SPT_CHECK(deviceAddress != 0u);
	SPT_CHECK(type.IsValid());

	m_boundShaderParams.EmplaceBack(RGBoundShaderParam{ type, deviceAddress });
}

void RGNode::Execute(const lib::SharedRef<rdr::RenderContext>& renderContext, rdr::CommandRecorder& recorder, const RGExecutionContext& context)
{
	SPT_PROFILER_SCOPE(GetName().GetData());
	SPT_GPU_DEBUG_REGION(recorder, GetName().GetData(), lib::Color(static_cast<Uint32>(GetName().GetKey())));
	SPT_GPU_STATISTICS_SCOPE_FLAGS(recorder, context.statisticsCollector, GetName().GetData(), helpers::GetQueryFlags(GetType()));

#if SPT_ENABLE_GPU_CRASH_DUMPS
	recorder.SetDebugCheckpoint(GetName());
#endif // SPT_ENABLE_GPU_CRASH_DUMPS

#if DEBUG_RENDER_GRAPH
	if (context.statisticsCollector)
	{
		if (GetType() == ERenderGraphNodeType::Dispatch)
		{
			const RGNodeComputeDebugMetaData& computeMetaData = std::get<RGNodeComputeDebugMetaData>(GetDebugMetaData());
			context.statisticsCollector->SetScopeStatisticsPSO(computeMetaData.pipelineStateID);
		}
	}
#endif // DEBUG_RENDER_GRAPH

	SPT_CHECK(!m_executed);

	AcquireResources(context);

#if DEBUG_RENDER_GRAPH
	if (context.statisticsCollector)
	{
		const RenderGraphBuilder& graphBuilder = GetOwningGraphBuilder();
		RenderGraphResourcesPool& resourcesPool = graphBuilder.GetResourcesPool();
		context.statisticsCollector->SetScopeTransientMemoryUsage(resourcesPool.GetCurrentMemoryUsage());
	}
#endif // DEBUG_RENDER_GRAPH

	PreExecuteBarrier(recorder);

	BindShaderParams(recorder);
	OnExecute(renderContext, recorder, context);
	UnbindShaderParams(recorder);

	ReleaseResources(context);

	m_executed = true;
}

void RGNode::AcquireResources(const RGExecutionContext& context)
{
	AcquireTextures(context);
	AcquireTextureViews(context);
	AcquireBuffers(context);
}

void RGNode::PreExecuteBarrier(rdr::CommandRecorder& recorder)
{
	// Textures are placed in memory that previous work could still be using, so layout transition has to wait for all previous work
	// It also has to finish before any first access of the texture, including render target and ray tracing accesses
	constexpr rhi::BarrierTextureTransitionDefinition aliasedMemory   = rhi::BarrierTextureTransitionDefinition(lib::Flags(rhi::EAccessType::Read, rhi::EAccessType::Write), rhi::ETextureLayout::Undefined, rhi::EPipelineStage::ALL_COMMANDS);
	constexpr rhi::BarrierTextureTransitionDefinition acquiredTexture = rhi::BarrierTextureTransitionDefinition(lib::Flags(rhi::EAccessType::Read, rhi::EAccessType::Write), rhi::ETextureLayout::General, rhi::EPipelineStage::ALL_COMMANDS);

	for (RGTextureHandle textureToAcquire : m_texturesToAcquire)
	{
		const lib::SharedPtr<rdr::Texture>& textureInstance = textureToAcquire->GetResource();
		const SizeType depIdx = m_preExecuteDependency.AddTextureDependency(textureInstance->GetRHI(), rhi::TextureSubresourceRange{});
		m_preExecuteDependency.SetLayoutTransition(depIdx, aliasedMemory, acquiredTexture);
	}

	recorder.ExecuteBarrier(m_preExecuteDependency);
}

void RGNode::ReleaseResources(const RGExecutionContext& context)
{
	ReleaseTextures(context);
	ReleaseBuffers(context);
}

void RGNode::BindShaderParams(rdr::CommandRecorder& recorder)
{
	for (const RGBoundShaderParam& param : m_boundShaderParams)
	{
		recorder.BindShaderParams(param.type, param.deviceAddress);
	}
}

void RGNode::UnbindShaderParams(rdr::CommandRecorder& recorder)
{
	for (const RGBoundShaderParam& param : m_boundShaderParams)
	{
		recorder.UnbindShaderParams(param.type);
	}
}

void RGNode::AcquireTextures(const RGExecutionContext& context)
{
	const RenderGraphBuilder& graphBuilder = GetOwningGraphBuilder();
	RenderGraphResourcesPool& resourcesPool = graphBuilder.GetResourcesPool();

	for (RGTextureHandle textureToAcquire : m_texturesToAcquire)
	{
		rhi::TextureDefinition textureRHIDef = textureToAcquire->GetTextureRHIDefinition();
		lib::AddFlag(textureRHIDef.flags, rhi::ETextureFlags::SkipAutoGPUInit);

		lib::SharedPtr<rdr::Texture> acquiredTexture = resourcesPool.AcquireTexture(context, RG_DEBUG_NAME(textureToAcquire->GetName()), textureRHIDef, textureToAcquire->GetAllocationInfo());
		SPT_CHECK(!!acquiredTexture);

		textureToAcquire->AcquireResource(std::move(acquiredTexture));
	}
}

void RGNode::ReleaseTextures(const RGExecutionContext& context)
{
	const RenderGraphBuilder& graphBuilder = GetOwningGraphBuilder();
	RenderGraphResourcesPool& resourcesPool = graphBuilder.GetResourcesPool();

	for (RGTextureHandle textureToRelease : m_texturesToRelease)
	{
		resourcesPool.ReleaseTexture(context, textureToRelease->ReleaseResource());
	}
}

void RGNode::AcquireTextureViews(const RGExecutionContext& context)
{
	for (RGTextureViewHandle textureViewToAcquire : m_textureViewsToAcquire)
	{
		textureViewToAcquire->AcquireResource();
	}
}

void RGNode::AcquireBuffers(const RGExecutionContext& context)
{
	const RenderGraphBuilder& graphBuilder = GetOwningGraphBuilder();
	RenderGraphResourcesPool& resourcesPool = graphBuilder.GetResourcesPool();

	for (RGBufferHandle buffer : m_buffersToAcquire)
	{
		lib::SharedPtr<rdr::Buffer> bufferInstance = resourcesPool.AcquireBuffer(context, RG_DEBUG_NAME(buffer->GetName()), buffer->GetBufferDefinition(), buffer->GetAllocationInfo(), std::move(buffer->AcquireDescriptorsAllocation()));
		buffer->AcquireResource(std::move(bufferInstance));
	}
}

void RGNode::ReleaseBuffers(const RGExecutionContext& context)
{
	const RenderGraphBuilder& graphBuilder = GetOwningGraphBuilder();
	RenderGraphResourcesPool& resourcesPool = graphBuilder.GetResourcesPool();

	for (RGBufferHandle buffer : m_buffersToRelease)
	{
		resourcesPool.ReleaseBuffer(context, buffer->ReleaseResource());
	}
}

//////////////////////////////////////////////////////////////////////////////////////////////////
// RGSubpass =====================================================================================

RGSubpass::RGSubpass(lib::MemoryArena& memoryArena, const RenderGraphDebugName& name)
	: m_boundShaderParams(memoryArena)
	, m_name(name)
{ }

const lib::HashedString& RGSubpass::GetName() const
{
#if DEBUG_RENDER_GRAPH
	return m_name.Get();
#else
	static lib::HashedString dummyName("Unknown Subpass");
	return dummyName;
#endif // DEBUG_RENDER_GRAPH
}

void RGSubpass::AddShaderParam(lib::HashedString type, rhi::DeviceAddress deviceAddress)
{
	SPT_CHECK(deviceAddress != 0u);
	SPT_CHECK(type.IsValid());

	m_boundShaderParams.EmplaceBack(RGBoundShaderParam{ type, deviceAddress });
}

void RGSubpass::Execute(const lib::SharedRef<rdr::RenderContext>& renderContext, rdr::CommandRecorder& recorder, const RGExecutionContext& context)
{
	SPT_PROFILER_FUNCTION();

	SPT_GPU_DEBUG_REGION(recorder, GetName().GetData(), lib::Color::Blue);
	SPT_GPU_STATISTICS_SCOPE(recorder, context.statisticsCollector, GetName().GetData());

	for (const RGBoundShaderParam& param : m_boundShaderParams)
	{
		recorder.BindShaderParams(param.type, param.deviceAddress);
	}

	DoExecute(renderContext, recorder);

	for (const RGBoundShaderParam& param : m_boundShaderParams)
	{
		recorder.UnbindShaderParams(param.type);
	}
}

RGRenderPassNodeBase::RGRenderPassNodeBase(RenderGraphBuilder& owningGraphBuilder, const RenderGraphDebugName& name, RGNodeID id, ERenderGraphNodeType type, const RGRenderPassDefinition& renderPassDef)
	: Super(owningGraphBuilder, name, id, type)
	, m_renderPassDef(renderPassDef)
	, m_subpasses(owningGraphBuilder.GetMemoryArena())
{ }

RGRenderPassNodeBase::~RGRenderPassNodeBase()
{
	for (RGSubpassHandle subpass : m_subpasses)
	{
		subpass->~RGSubpass();
	}
}

void RGRenderPassNodeBase::AppendSubpass(RGSubpassHandle subpass)
{
	m_subpasses.EmplaceBack(subpass);
}

void RGRenderPassNodeBase::OnExecute(const lib::SharedRef<rdr::RenderContext>& renderContext, rdr::CommandRecorder& recorder, const RGExecutionContext& context)
{
	const rdr::RenderingDefinition renderingDefinition = m_renderPassDef.CreateRenderingDefinition();

	recorder.BeginRendering(renderingDefinition);

	ExecuteRenderPass(renderContext, recorder);

	for (RGSubpassHandle subpass : m_subpasses)
	{
		subpass->Execute(renderContext, recorder, context);
	}

	recorder.EndRendering();
}

} // spt::rg
