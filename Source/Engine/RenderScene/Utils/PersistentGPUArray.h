#pragma once

#include "RenderSceneMacros.h"
#include "SculptorCoreTypes.h"
#include "RendererUtils.h"
#include "ShaderStructs/ShaderStructs.h"
#include "Types/Buffer.h"
#include "DeviceQueues/DeviceQueuesManager.h"
#include "RGResources/RGResourceHandles.h"


namespace spt::rg
{
class RenderGraphBuilder;
} // spt::rg


namespace spt::rsc
{

class RENDER_SCENE_API PersistentGPUArrayBase
{
public:

	// Can replace the buffer with a bigger one, which has no content until the next Flush
	void Reserve(Uint32 elementsNum);

	void Flush(rg::RenderGraphBuilder& graphBuilder);

	void ReleaseBuffers();

	// Flush can replace the buffer with a bigger one
	const lib::SharedPtr<rdr::Buffer>& GetBuffer() const { return m_buffer; }

	Uint32 GetElementsNum() const { return m_elementsNum; }

protected:

	PersistentGPUArrayBase(const rdr::RendererResourceName& name, Uint32 elementSize);

	void WriteElement(rg::RenderGraphBuilder& graphBuilder, Uint32 elementIdx, const Byte* element);

private:

	lib::SharedPtr<rdr::Buffer> AcquireWritesBuffer();

	void InitializeNewBuffer(rg::RenderGraphBuilder& graphBuilder);

	rdr::RendererResourceName   m_name;
	lib::SharedPtr<rdr::Buffer> m_buffer;
	lib::SharedPtr<rdr::Buffer> m_replacedBuffer;
	Bool                        m_isBufferInitialized = false;

	Uint32 m_elementSize = 0u;
	Uint32 m_writeSize   = 0u;
	Uint32 m_elementsNum = 0u;

	// Switched every frame, because the GPU can still read the writes of the previous one. Same scheme as constants of the render graph
	lib::StaticArray<lib::SharedPtr<rdr::Buffer>, 2u> m_stagingBuffers;
	Uint32                                            m_stagingBufferIdx = 0u;
	rdr::GPUTimelineSection                           m_stagingSection;

	// Writes that are not flushed yet. Staging buffer, or a temporary one when the frame writes more than the staging buffer holds
	lib::SharedPtr<rdr::Buffer> m_writesBuffer;
	Byte*                       m_writesPtr = nullptr;
	Uint32                      m_writesNum = 0u;
};


// GPU array that lives across frames. The CPU writes single elements by index, elements never written hold idxNone
template<typename TElement>
class PersistentGPUArray : public PersistentGPUArrayBase
{
public:

	explicit PersistentGPUArray(const rdr::RendererResourceName& name)
		: PersistentGPUArrayBase(name, sizeof(rdr::HLSLStorage<TElement>))
	{ }

	// Writes of a flush have no order on the GPU, so an element can be written only once per flush
	void Write(rg::RenderGraphBuilder& graphBuilder, Uint32 elementIdx, const TElement& element)
	{
		const rdr::HLSLStorage<TElement> hlslElement = element;
		WriteElement(graphBuilder, elementIdx, reinterpret_cast<const Byte*>(&hlslElement));
	}
};

} // spt::rsc
