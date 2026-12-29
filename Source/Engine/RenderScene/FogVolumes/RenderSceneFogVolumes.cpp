#include "FogVolumes/RenderSceneFogVolumes.h"
#include "RenderGraphBuilder.h"
#include "ResourcesManager.h"
#include "Utils/TransfersUtils.h"
#include "Pipelines/PSOsLibraryTypes.h"
#include "ThreadContext.h"


namespace spt::rsc
{

BEGIN_SHADER_STRUCT(UpdateFogVolumesConstants)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<Uint32>,         updatedSlots)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<GPUFogVolume>,   updatedVolumes)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<GPUFogVolume>, rwVolumes)
	SHADER_STRUCT_FIELD(Uint32,                              updatesNum)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(UpdateFogVolumesPSO, "Sculptor/RenderStages/VolumetricFog/UpdateFogVolumes.hlsl", UpdateFogVolumesCS);


static constexpr Uint32 s_gpuVolumesCapacityGranularity = 4096u;


static rg::RGBufferViewHandle UploadUpdateData(rg::RenderGraphBuilder& graphBuilder, const lib::Span<const Byte> data)
{
	const lib::SharedRef<rdr::Buffer> buffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("Fog Volumes Upload"), rhi::BufferDefinition(data.size(), lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferSrc)), rhi::EMemoryUsage::CPUToGPU);
	rdr::UploadDataToBuffer(buffer, 0u, data.data(), data.size());
	return graphBuilder.AcquireExternalBufferView(buffer->GetFullView());
}


static rg::RGBufferViewHandle AcquireGPUVolumesBuffer(rg::RenderGraphBuilder& graphBuilder, lib::SharedPtr<rdr::Buffer>& buffer, Uint32 slotsNum)
{
	const Uint64 volumeSize   = sizeof(rdr::HLSLStorage<GPUFogVolume>);
	const Uint64 requiredSize = slotsNum * volumeSize;

	if (buffer && buffer->GetSize() >= requiredSize)
	{
		return graphBuilder.AcquireExternalBufferView(buffer->GetFullView());
	}

	const rhi::BufferDefinition bufferDef(math::Utils::RoundUp(requiredSize, s_gpuVolumesCapacityGranularity * volumeSize), lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferSrc, rhi::EBufferUsage::TransferDst));
	const lib::SharedRef<rdr::Buffer> newBuffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("Scene Fog Volumes"), bufferDef, rhi::EMemoryUsage::GPUOnly);
	const rg::RGBufferViewHandle newBufferView = graphBuilder.AcquireExternalBufferView(newBuffer->GetFullView());

	SPT_STATIC_CHECK(RenderSceneFogVolumes::s_invalidSortKey == idxNone<Uint32>);
	graphBuilder.FillBuffer(RG_DEBUG_NAME("Clear Fog Volumes Buffer"), newBufferView, 0u, newBuffer->GetSize(), idxNone<Uint32>);

	if (buffer)
	{
		graphBuilder.CopyBuffer(RG_DEBUG_NAME("Copy To Reallocated Fog Volumes Buffer"), graphBuilder.AcquireExternalBufferView(buffer->GetFullView()), 0u, newBufferView, 0u, buffer->GetSize());
	}

	buffer = newBuffer.ToSharedPtr();

	return newBufferView;
}


RenderSceneFogVolumes::RenderSceneFogVolumes()
	: volumes("RenderSceneFogVolumes_VolumesPool", 128u, s_maxVolumesNum)
{
}

void RenderSceneFogVolumes::UpdateGPUData(rg::RenderGraphBuilder& graphBuilder)
{
	SPT_PROFILER_FUNCTION();

	TCX_SCRATCH_SCOPE();

	lib::DynamicArenaArray<Uint32>                          updatedSlots(tcx::Scratch());
	lib::DynamicArenaArray<rdr::HLSLStorage<GPUFogVolume>> updatedVolumes(tcx::Scratch());

	GPUFogVolume emptyVolume;
	emptyVolume.sortKey = s_invalidSortKey;

	volumes.ForEachDirty([&](FogVolumeHandle handle, const FogVolumeData& volume)
	{
		// Box space without scale, so edge fade is in meters on every axis
		math::Matrix3f rotation;
		math::Matrix3f scaling;
		volume.transform.computeRotationScaling(&rotation, &scaling);

		math::Affine3f volumeToWorld = math::Affine3f::Identity();
		volumeToWorld.linear()      = rotation;
		volumeToWorld.translation() = volume.transform.translation();

		GPUFogVolume gpuVolume;
		gpuVolume.worldToVolume      = volumeToWorld.inverse().matrix();
		gpuVolume.halfExtents        = scaling.diagonal();
		gpuVolume.edgeFade           = volume.edgeFade;
		gpuVolume.albedo             = volume.albedo;
		gpuVolume.density            = volume.density;
		gpuVolume.extinction         = volume.extinction;
		gpuVolume.overrideDensity    = volume.overrideDensity;
		gpuVolume.overrideExtinction = volume.overrideExtinction;
		gpuVolume.overrideAlbedo     = volume.overrideAlbedo;
		gpuVolume.sortKey            = ComputeFogVolumeSortKey(volume.priority, handle.idx);

		updatedSlots.EmplaceBack(handle.idx);
		updatedVolumes.EmplaceBack(gpuVolume);

		m_slotsNum = std::max(m_slotsNum, handle.idx + 1u);
	});

	volumes.Flush([&](FogVolumeHandle handle, FogVolumeData&)
	{
		if (handle.idx < m_slotsNum)
		{
			updatedSlots.EmplaceBack(handle.idx);
			updatedVolumes.EmplaceBack(emptyVolume);
		}
	});

	if (!updatedSlots.empty())
	{
		UpdateFogVolumesConstants shaderConstants;
		shaderConstants.updatedSlots   = UploadUpdateData(graphBuilder, lib::Span<const Byte>(reinterpret_cast<const Byte*>(updatedSlots.data()), updatedSlots.size() * sizeof(Uint32)));
		shaderConstants.updatedVolumes = UploadUpdateData(graphBuilder, lib::Span<const Byte>(reinterpret_cast<const Byte*>(updatedVolumes.data()), updatedVolumes.size() * sizeof(rdr::HLSLStorage<GPUFogVolume>)));
		shaderConstants.rwVolumes      = AcquireGPUVolumesBuffer(graphBuilder, m_gpuVolumes, m_slotsNum);
		shaderConstants.updatesNum     = static_cast<Uint32>(updatedSlots.size());

		graphBuilder.Dispatch(RG_DEBUG_NAME("Update Fog Volumes"),
							  UpdateFogVolumesPSO::pso,
							  math::Vector3u(math::Utils::DivideCeil(shaderConstants.updatesNum, 64u), 1u, 1u),
							  rg::ShaderParams(shaderConstants));
	}
}

} // spt::rsc
