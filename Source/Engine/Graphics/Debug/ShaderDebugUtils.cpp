#include "ShaderDebugUtils.h"
#include "RenderGraphBuilder.h"
#include "ShaderMessageCommandsExecutor.h"
#include "ShaderDebugCommandsProcessor.h"
#include "JobSystem.h"
#include "EngineFrame.h"
#include "ResourcesManager.h"


namespace spt::gfx::dbg
{

//////////////////////////////////////////////////////////////////////////////////////////////////
// ShaderDebugCommandBuffer ======================================================================

ShaderDebugUtils& ShaderDebugUtils::Get()
{
	static ShaderDebugUtils instance;
	return instance;
}

void ShaderDebugUtils::Bind(rg::RenderGraphBuilder& graphBuilder, const ShaderDebugParameters& debugParameters)
{
	SPT_PROFILER_FUNCTION();

	{
		DebugRenderingFrameSettings dynamicDebugsSettings;
		dynamicDebugsSettings.clearGeometry = true;
		m_dynamicDebugRenderer->PrepareResourcesForRecording(graphBuilder, dynamicDebugsSettings);

		DebugRenderingFrameSettings persistentDebugsSettings;
		persistentDebugsSettings.clearGeometry = debugParameters.resetPersistentDebugGeometry;
		m_persistentDebugRenderer->PrepareResourcesForRecording(graphBuilder, persistentDebugsSettings);
	}

	PrepareBuffers(graphBuilder);

	PrepareUIState(graphBuilder, debugParameters);

	PrepareDebugOverlayTexture(graphBuilder, debugParameters);

	ShaderDebugCommandBufferParams shaderParams;
	shaderParams.mouseUV                     = debugParameters.mouseUV;
	shaderParams.viewportSize                = debugParameters.viewportSize;
	shaderParams.bufferSize                  = static_cast<Uint32>(m_debugCommandsBuffer->GetSize());
	shaderParams.dynamicDebugRendererData    = m_dynamicDebugRenderer->GetGPUDebugRendererData();
	shaderParams.persistentDebugRendererData = m_persistentDebugRenderer->GetGPUDebugRendererData();
	shaderParams.debugCommandsBuffer         = m_debugCommandsBuffer->GetFullView();
	shaderParams.debugCommandsBufferOffset   = m_debugCommandsBufferOffset->GetFullView();
	shaderParams.overlayTexture              = m_debugOverlayTexture;
	shaderParams.uiState                     = m_uiStateBuffer->GetFullView();
	shaderParams.uiMousePixel                = debugParameters.uiMousePixel;
	shaderParams.uiMouseButtons              = debugParameters.uiMouseButtons;

	graphBuilder.BindShaderParam(graphBuilder.CreateGPUData(shaderParams));
}

void ShaderDebugUtils::Unbind(rg::RenderGraphBuilder& graphBuilder)
{
	SPT_PROFILER_FUNCTION();

	graphBuilder.UnbindShaderParam<ShaderDebugCommandBufferParams>();

	const lib::SharedRef<rdr::Buffer> debugCommandsBuffer       = ExtractData(graphBuilder, lib::Ref(m_debugCommandsBuffer));
	const lib::SharedRef<rdr::Buffer> debugCommandsBufferOffset = ExtractData(graphBuilder, lib::Ref(m_debugCommandsBufferOffset));

	ScheduleCommandsExecution(graphBuilder, debugCommandsBuffer, debugCommandsBufferOffset);
}

void ShaderDebugUtils::BindCommandsExecutor(lib::SharedPtr<ShaderDebugCommandsExecutor> commandsExecutor)
{
	const lib::LockGuard lockGuard(m_commandsExecutorsLock);

	m_commandsExecutors.emplace_back(std::move(commandsExecutor));
}

ShaderDebugUtils::ShaderDebugUtils()
{
	const Uint32 bufferSize = 1024 * 1024 * 4;

	rhi::BufferDefinition debugCommandsBufferDefinition;
	debugCommandsBufferDefinition.size  = static_cast<Uint64>(bufferSize);
	debugCommandsBufferDefinition.usage = lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferSrc);
	m_debugCommandsBuffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("ShaderDebugCommandBuffer"), debugCommandsBufferDefinition, rhi::EMemoryUsage::GPUOnly);

	rhi::BufferDefinition debugCommandsBufferOffsetDefinition;
	debugCommandsBufferOffsetDefinition.size  = sizeof(Uint32);
	debugCommandsBufferOffsetDefinition.usage = lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferSrc, rhi::EBufferUsage::TransferDst);
	m_debugCommandsBufferOffset = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("ShaderDebugCommandBufferOffset"), debugCommandsBufferOffsetDefinition, rhi::EMemoryUsage::GPUOnly);

	// Must match layout in DebugScreen.hlsli
	constexpr Uint32 uiInteractionStateSize = 4u;
	constexpr Uint32 uiSlotsNum             = 64u;

	const rhi::BufferDefinition uiStateBufferDefinition(sizeof(Uint32) * (uiInteractionStateSize + uiSlotsNum), lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst));
	m_uiStateBuffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("Shader Debug UI State"), uiStateBufferDefinition, rhi::EMemoryUsage::GPUOnly);

	InitializeDefaultExecutors();

	m_dynamicDebugRenderer = std::make_unique<DebugRenderer>("Dynamic");
	m_persistentDebugRenderer = std::make_unique<DebugRenderer>("Persistent");

	rdr::GPUApi::GetOnRendererCleanupDelegate().AddLambda([this]
															{
																CleanupResources();
															});
}

void ShaderDebugUtils::InitializeDefaultExecutors()
{
	BindCommandsExecutor(lib::MakeShared<ShaderMessageCommandsExecutor>());
}

void ShaderDebugUtils::CleanupResources()
{
	{
		const lib::LockGuard lockGuard(m_commandsExecutorsLock);
		m_commandsExecutors.clear();
	}

	m_debugCommandsBuffer.reset();
	m_debugCommandsBufferOffset.reset();
	m_uiStateBuffer.reset();

	m_debugOverlayTexture.reset();

	m_dynamicDebugRenderer.reset();
	m_persistentDebugRenderer.reset();
}

void ShaderDebugUtils::PrepareBuffers(rg::RenderGraphBuilder& graphBuilder)
{
	SPT_PROFILER_FUNCTION();

	const rg::RGBufferViewHandle debugCommandsBufferView = graphBuilder.AcquireExternalBufferView(m_debugCommandsBufferOffset->GetFullView());

	graphBuilder.FillBuffer(RG_DEBUG_NAME("Zero Debug Commands Buffer Offset"), debugCommandsBufferView, 0, debugCommandsBufferView->GetSize(), 0);
}

void ShaderDebugUtils::PrepareUIState(rg::RenderGraphBuilder& graphBuilder, const ShaderDebugParameters& debugParameters)
{
	SPT_PROFILER_FUNCTION();

	const rg::RGBufferViewHandle uiStateView = graphBuilder.AcquireExternalBufferView(m_uiStateBuffer->GetFullView());
	uiStateView->SetNonDeterministic(); // Keeps it out of render tests hashes of all render passes

	if (!m_isUIStateInitialized || debugParameters.resetUIState)
	{
		graphBuilder.FillFullBuffer(RG_DEBUG_NAME("Reset Shader Debug UI State"), uiStateView, 0u);
		m_isUIStateInitialized = true;
	}
}

void ShaderDebugUtils::PrepareDebugOverlayTexture(rg::RenderGraphBuilder& graphBuilder, const ShaderDebugParameters& debugParameters)
{
	SPT_PROFILER_FUNCTION();

	const math::Vector2u currentTextureRes = m_debugOverlayTexture ? m_debugOverlayTexture->GetResolution2D() : math::Vector2u(0, 0);
	if (currentTextureRes.x() < debugParameters.viewportSize.x() || currentTextureRes.y() < debugParameters.viewportSize.y())
	{
		rhi::TextureDefinition overlayTextureDefinition;
		overlayTextureDefinition.resolution = debugParameters.viewportSize;
		overlayTextureDefinition.format     = rhi::EFragmentFormat::RGBA8_UN_Float;
		overlayTextureDefinition.usage      = lib::Flags(rhi::ETextureUsage::StorageTexture, rhi::ETextureUsage::SampledTexture, rhi::ETextureUsage::TransferDest);
		m_debugOverlayTexture = rdr::ResourcesManager::CreateTextureView(RENDERER_RESOURCE_NAME("Shader Debug Overlay Texture"), overlayTextureDefinition, rhi::EMemoryUsage::GPUOnly);
	}

	const rg::RGTextureViewHandle debugOverlayTextureView = graphBuilder.AcquireExternalTextureView(m_debugOverlayTexture);
	debugOverlayTextureView->SetNonDeterministic(); // Overlapping writes. Also keeps it out of render tests hashes of all render passes
	graphBuilder.ClearTexture(RG_DEBUG_NAME("Clear Debug Overlay Texture"), debugOverlayTextureView, rhi::ClearColor(0.f, 0.f, 0.f, 0.f));
}

lib::SharedRef<rdr::Buffer> ShaderDebugUtils::ExtractData(rg::RenderGraphBuilder& graphBuilder, const lib::SharedRef<rdr::Buffer>& sourceBuffer)
{
	SPT_PROFILER_FUNCTION();

	const rg::RGBufferViewHandle sourceBufferView = graphBuilder.AcquireExternalBufferView(sourceBuffer->GetFullView());

	return graphBuilder.DownloadBuffer(RG_DEBUG_NAME("ShaderDebugCommandBuffer::ExtractData"), sourceBufferView, 0, sourceBufferView->GetSize());
}

void ShaderDebugUtils::ScheduleCommandsExecution(rg::RenderGraphBuilder& graphBuilder, const lib::SharedRef<rdr::Buffer>& commands, const lib::SharedRef<rdr::Buffer>& size) const
{
	SPT_PROFILER_FUNCTION();

	lib::UniquePtr<ShaderDebugCommandsProcessor> commandsProcessor = std::make_unique<ShaderDebugCommandsProcessor>(commands, size);

	{
		const lib::LockGuard lockGuard(m_commandsExecutorsLock);

		commandsProcessor->BindExecutors(m_commandsExecutors);
	}

	js::Launch(SPT_GENERIC_JOB_NAME,
			   [jobProcessor = std::move(commandsProcessor)]
			   {
				   jobProcessor->ProcessCommands();
			   },
			   js::Prerequisites(graphBuilder.GetGPUFinishedEvent()));
}

//////////////////////////////////////////////////////////////////////////////////////////////////
// ShaderDebugCommandsCollectingScope ============================================================

ShaderDebugScope::ShaderDebugScope(rg::RenderGraphBuilder& graphBuilder, const ShaderDebugParameters& debugParameters)
	: m_graphBuilder(graphBuilder)
{
	SPT_PROFILER_FUNCTION();

	ShaderDebugUtils::Get().Bind(graphBuilder, debugParameters);
}

ShaderDebugScope::~ShaderDebugScope()
{
	SPT_PROFILER_FUNCTION();

	ShaderDebugUtils::Get().Unbind(m_graphBuilder);
}

} // spt::gfx::dbg
