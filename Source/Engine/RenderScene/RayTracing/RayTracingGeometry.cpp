#include "RayTracing/RayTracingGeometry.h"
#include "Types/AccelerationStructure.h"
#include "Utils/TransfersUtils.h"
#include "RenderGraphBuilder.h"
#include "ResourcesManager.h"
#include "ThreadContext.h"
#include "GPUApi.h"
#include "Engine.h"


namespace spt::rsc
{

RTGeometriesUnifiedData& RTGeometriesUnifiedData::Get()
{
	static engn::TEngineSingleton<RTGeometriesUnifiedData> instance;
	return instance.Get();
}

static constexpr Uint32 s_maxRTGeometriesNum = 32u * 1024u;

RTGeometriesUnifiedData::RTGeometriesUnifiedData()
{
	const rhi::BufferDefinition bufferDef(s_maxRTGeometriesNum * sizeof(rdr::HLSLStorage<RTGeometryGPUData>),
										  lib::Flags(rhi::EBufferUsage::TransferDst, rhi::EBufferUsage::Storage),
										  rhi::EBufferFlags::WithVirtualSuballocations);
	m_buffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("RT Geometries Buffer"), bufferDef, rhi::EMemoryUsage::GPUOnly);

	rdr::GPUApi::GetOnRendererCleanupDelegate().AddLambda([this]
														  {
															  m_buffer.reset();
														  });
}

RTGeometriesRange RTGeometriesUnifiedData::Allocate(Uint32 geometriesNum)
{
	SPT_CHECK(geometriesNum > 0u);

	constexpr Uint64 geometrySize = sizeof(rdr::HLSLStorage<RTGeometryGPUData>);
	const rhi::VirtualAllocationDefinition suballocationDef(geometriesNum * geometrySize, geometrySize, rhi::EVirtualAllocationFlags::PreferMinMemory);

	RTGeometriesRange range;
	range.geometriesNum = geometriesNum;

	{
		const lib::LockGuard lock(m_suballocationsLock);
		range.suballocation = m_buffer->GetRHI().CreateSuballocation(suballocationDef);
	}

	SPT_CHECK_MSG(range.IsValid(), "RT geometries buffer is full, capacity: {} geometries", s_maxRTGeometriesNum);

	Upload(range, {});

	return range;
}

void RTGeometriesUnifiedData::Free(const RTGeometriesRange& range)
{
	SPT_CHECK(range.IsValid());

	// A new owner uploads to the range right after it is allocated
	rdr::GPUApi::ReleaseDeferred(rdr::GPUReleaseQueue::ReleaseEntry::CreateLambda([this, suballocation = range.suballocation]
	{
		const lib::LockGuard lock(m_suballocationsLock);
		m_buffer->GetRHI().DestroySuballocation(suballocation);
	}));
}

static void WriteGPUGeometries(lib::Span<rdr::HLSLStorage<RTGeometryGPUData>> gpuGeometries, lib::Span<const RayTracingGeometryDefinition> geometries)
{
	SPT_CHECK(geometries.size() <= gpuGeometries.size());

	for (SizeType idx = 0u; idx < geometries.size(); ++idx)
	{
		const RayTracingGeometryDefinition& geometry = geometries[idx];

		RTGeometryGPUData gpuGeometry;
		gpuGeometry.blasAddress            = geometry.blas ? geometry.blas->GetRHI().GetDeviceAddress() : 0u;
		gpuGeometry.indicesDataUGBOffset   = geometry.indicesDataUGBOffset;
		gpuGeometry.locationsDataUGBOffset = geometry.locationsDataUGBOffset;
		gpuGeometry.uvsDataUGBOffset       = geometry.uvsDataUGBOffset;
		gpuGeometry.normalsDataUGBOffset   = geometry.normalsDataUGBOffset;
		gpuGeometry.uvsMin                 = geometry.uvsMin;
		gpuGeometry.uvsRange               = geometry.uvsRange;

		gpuGeometries[idx] = gpuGeometry;
	}

	const lib::Span<rdr::HLSLStorage<RTGeometryGPUData>> unusedGeometries = gpuGeometries.subspan(geometries.size());
	std::memset(unusedGeometries.data(), 0, unusedGeometries.size_bytes());
}

void RTGeometriesUnifiedData::Upload(const RTGeometriesRange& range, lib::Span<const RayTracingGeometryDefinition> geometries)
{
	SPT_PROFILER_FUNCTION();

	TCX_SCRATCH_SCOPE();

	const lib::Span<rdr::HLSLStorage<RTGeometryGPUData>> gpuGeometries = tcx::Scratch().AllocateSpanUninitialized<rdr::HLSLStorage<RTGeometryGPUData>>(range.geometriesNum);
	WriteGPUGeometries(gpuGeometries, geometries);

	rdr::UploadDataToBuffer(lib::Ref(m_buffer), range.suballocation.GetOffset(), reinterpret_cast<const Byte*>(gpuGeometries.data()), gpuGeometries.size_bytes());
}

void RTGeometriesUnifiedData::Upload(rg::RenderGraphBuilder& graphBuilder, const RTGeometriesRange& range, lib::Span<const RayTracingGeometryDefinition> geometries)
{
	SPT_PROFILER_FUNCTION();

	const rhi::BufferDefinition stagingBufferDef(range.geometriesNum * sizeof(rdr::HLSLStorage<RTGeometryGPUData>), rhi::EBufferUsage::TransferSrc);
	const lib::SharedRef<rdr::Buffer> stagingBuffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("RT Geometries Staging Buffer"), stagingBufferDef, rhi::EMemoryUsage::CPUToGPU);

	{
		const rhi::RHIMappedByteBuffer mappedBuffer(stagingBuffer->GetRHI());
		WriteGPUGeometries({ reinterpret_cast<rdr::HLSLStorage<RTGeometryGPUData>*>(mappedBuffer.GetPtr()), range.geometriesNum }, geometries);
	}

	graphBuilder.CopyBuffer(RG_DEBUG_NAME("Upload RT Geometries"),
							graphBuilder.AcquireExternalBufferView(stagingBuffer->GetFullView()), 0u,
							graphBuilder.AcquireExternalBufferView(m_buffer->GetFullView()), range.suballocation.GetOffset(),
							stagingBufferDef.size);
}

} // spt::rsc
