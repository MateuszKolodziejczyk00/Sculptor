#include "Utils/PersistentGPUArray.h"
#include "Bindless/BindlessTypes.h"
#include "RenderGraphBuilder.h"
#include "ResourcesManager.h"
#include "GPUApi.h"
#include "Pipelines/PSOsLibraryTypes.h"

#include <bit>


namespace spt::rsc
{

// A write is the element index followed by the element
BEGIN_SHADER_STRUCT(WriteGPUArrayElementsConstants)
	SHADER_STRUCT_FIELD(gfx::ByteBufferRef,   writes)
	SHADER_STRUCT_FIELD(gfx::RWByteBufferRef, rwArray)
	SHADER_STRUCT_FIELD(Uint32,               writesNum)
	SHADER_STRUCT_FIELD(Uint32,               writeSize)
	SHADER_STRUCT_FIELD(Uint32,               elementSize)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(WriteGPUArrayElementsPSO, "Sculptor/Utils/WriteGPUArrayElements.hlsl", WriteGPUArrayElementsCS);


static constexpr Uint32 s_minCapacity = 4096u;

void PersistentGPUArrayBase::Reserve(Uint32 elementsNum)
{
	const Uint64 requiredSize = static_cast<Uint64>(elementsNum) * m_elementSize;
	const Uint64 currentSize  = m_buffer ? m_buffer->GetSize() : 0u;

	if (currentSize >= requiredSize)
	{
		return;
	}

	// A buffer replaced before its first Flush has nothing to copy
	if (m_isBufferInitialized)
	{
		m_replacedBuffer = m_buffer;
	}

	const Uint64 capacity = std::bit_ceil(std::max(elementsNum, s_minCapacity));

	const rhi::BufferDefinition bufferDef(capacity * m_elementSize, lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferSrc, rhi::EBufferUsage::TransferDst));
	m_buffer = rdr::ResourcesManager::CreateBuffer(m_name, bufferDef, rhi::EMemoryUsage::GPUOnly);

	m_isBufferInitialized = false;
}

void PersistentGPUArrayBase::Flush(rg::RenderGraphBuilder& graphBuilder)
{
	SPT_PROFILER_FUNCTION();

	Reserve(m_elementsNum);

	if (m_buffer && !m_isBufferInitialized)
	{
		InitializeNewBuffer(graphBuilder);
	}

	if (m_writesNum == 0u)
	{
		return;
	}

	WriteGPUArrayElementsConstants shaderConstants;
	shaderConstants.writes      = graphBuilder.AcquireExternalBufferView(m_writesBuffer->GetFullView());
	shaderConstants.rwArray     = graphBuilder.AcquireExternalBufferView(m_buffer->GetFullView());
	shaderConstants.writesNum   = m_writesNum;
	shaderConstants.writeSize   = m_writeSize;
	shaderConstants.elementSize = m_elementSize;

	graphBuilder.Dispatch(RG_DEBUG_NAME("Write GPU Array Elements"),
						  WriteGPUArrayElementsPSO::pso,
						  math::Vector3u(math::Utils::DivideCeil(shaderConstants.writesNum, 64u), 1u, 1u),
						  rg::ShaderParams(shaderConstants));

	m_writesBuffer.reset();
	m_writesPtr = nullptr;
	m_writesNum = 0u;
}

void PersistentGPUArrayBase::ReleaseBuffers()
{
	SPT_CHECK(m_writesNum == 0u);

	m_buffer.reset();
	m_replacedBuffer.reset();
	m_isBufferInitialized = false;
	m_stagingBuffers      = {};
}

PersistentGPUArrayBase::PersistentGPUArrayBase(const rdr::RendererResourceName& name, Uint32 elementSize)
	: m_name(name)
	, m_elementSize(elementSize)
	, m_writeSize(sizeof(Uint32) + math::Utils::RoundUp<Uint32>(elementSize, sizeof(Uint32)))
{
	// WriteGPUArrayElements.hlsl copies 16-bit words
	SPT_CHECK(elementSize % sizeof(Uint16) == 0u);
}

static constexpr Uint32 s_maxWritesPerBuffer = 16u * 1024u;

void PersistentGPUArrayBase::WriteElement(rg::RenderGraphBuilder& graphBuilder, Uint32 elementIdx, const Byte* element)
{
	SPT_CHECK(elementIdx != idxNone<Uint32>);

	if (m_writesNum == s_maxWritesPerBuffer)
	{
		Flush(graphBuilder);
	}

	if (!m_writesBuffer)
	{
		m_writesBuffer = AcquireWritesBuffer();
		m_writesPtr    = m_writesBuffer->GetRHI().MapPtr();
	}

	Byte* write = m_writesPtr + static_cast<SizeType>(m_writesNum) * m_writeSize;
	std::memcpy(write, &elementIdx, sizeof(Uint32));
	std::memcpy(write + sizeof(Uint32), element, m_elementSize);
	++m_writesNum;

	m_elementsNum = std::max(m_elementsNum, elementIdx + 1u);
}

static lib::SharedPtr<rdr::Buffer> CreateWritesBuffer(Uint64 size)
{
	const rhi::BufferDefinition bufferDef(size, rhi::EBufferUsage::Storage);
	const rhi::RHIAllocationInfo allocationInfo{ rhi::EMemoryUsage::CPUToGPU, rhi::EAllocationFlags::CreateMapped };
	return rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("GPU Array Writes"), bufferDef, allocationInfo).ToSharedPtr();
}

lib::SharedPtr<rdr::Buffer> PersistentGPUArrayBase::AcquireWritesBuffer()
{
	const Uint64 writesBufferSize = static_cast<Uint64>(s_maxWritesPerBuffer) * m_writeSize;

	const rdr::GPUTimelineSection recordedSection = rdr::GPUApi::GetDeviceQueuesManager().GetRecordedSection();

	// The staging buffer of this frame is already read by a pass of its render graph, which the GPU executes later
	if (m_stagingSection == recordedSection)
	{
		return CreateWritesBuffer(writesBufferSize);
	}

	m_stagingSection   = recordedSection;
	m_stagingBufferIdx = (m_stagingBufferIdx + 1u) % static_cast<Uint32>(m_stagingBuffers.size());

	lib::SharedPtr<rdr::Buffer>& stagingBuffer = m_stagingBuffers[m_stagingBufferIdx];
	if (!stagingBuffer)
	{
		stagingBuffer = CreateWritesBuffer(writesBufferSize);
	}

	return stagingBuffer;
}

void PersistentGPUArrayBase::InitializeNewBuffer(rg::RenderGraphBuilder& graphBuilder)
{
	const rg::RGBufferViewHandle bufferView = graphBuilder.AcquireExternalBufferView(m_buffer->GetFullView());

	graphBuilder.FillBuffer(RG_DEBUG_NAME("Clear GPU Array"), bufferView, 0u, m_buffer->GetSize(), idxNone<Uint32>);

	if (m_replacedBuffer)
	{
		graphBuilder.CopyBuffer(RG_DEBUG_NAME("Copy To Reallocated GPU Array"), graphBuilder.AcquireExternalBufferView(m_replacedBuffer->GetFullView()), 0u, bufferView, 0u, m_replacedBuffer->GetSize());
		m_replacedBuffer.reset();
	}

	m_isBufferInitialized = true;
}

} // spt::rsc
