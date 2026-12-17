#include "Decals/RenderSceneDecals.h"
#include "Materials/MaterialsRenderingCommon.h"
#include "RenderGraphBuilder.h"
#include "ResourcesManager.h"
#include "Utils/TransfersUtils.h"
#include "Pipelines/PSOsLibraryTypes.h"
#include "ThreadContext.h"


namespace spt::rsc
{

BEGIN_SHADER_STRUCT(UpdateDecalsConstants)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<Uint32>,     updatedSlots)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<GPUDecal>,   updatedDecals)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<GPUDecal>, rwDecals)
	SHADER_STRUCT_FIELD(Uint32,                          updatesNum)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(UpdateDecalsPSO, "Sculptor/GeometryRendering/Decals/UpdateDecals.hlsl", UpdateDecalsCS);


static constexpr Uint32 s_gpuDecalsCapacityGranularity = 4096u;


static rg::RGBufferViewHandle UploadToTransientBuffer(rg::RenderGraphBuilder& graphBuilder, const lib::Span<const Byte> data)
{
	const lib::SharedRef<rdr::Buffer> buffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("Decals Upload"), rhi::BufferDefinition(data.size(), lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferSrc)), rhi::EMemoryUsage::CPUToGPU);
	rdr::UploadDataToBuffer(buffer, 0u, data.data(), data.size());
	return graphBuilder.AcquireExternalBufferView(buffer->GetFullView());
}


static rg::RGBufferViewHandle AcquireGPUDecalsBuffer(rg::RenderGraphBuilder& graphBuilder, lib::SharedPtr<rdr::Buffer>& buffer, Uint32 slotsNum)
{
	const Uint64 decalSize    = sizeof(rdr::HLSLStorage<GPUDecal>);
	const Uint64 requiredSize = slotsNum * decalSize;

	if (buffer && buffer->GetSize() >= requiredSize)
	{
		return graphBuilder.AcquireExternalBufferView(buffer->GetFullView());
	}

	const rhi::BufferDefinition bufferDef(math::Utils::RoundUp(requiredSize, s_gpuDecalsCapacityGranularity * decalSize), lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferSrc, rhi::EBufferUsage::TransferDst));
	const lib::SharedRef<rdr::Buffer> newBuffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("Scene Decals"), bufferDef, rhi::EMemoryUsage::GPUOnly);
	const rg::RGBufferViewHandle newBufferView = graphBuilder.AcquireExternalBufferView(newBuffer->GetFullView());

	SPT_STATIC_CHECK(RenderSceneDecals::s_invalidSortKey == idxNone<Uint32>);
	graphBuilder.FillBuffer(RG_DEBUG_NAME("Clear Decals Buffer"), newBufferView, 0u, newBuffer->GetSize(), idxNone<Uint32>);

	if (buffer)
	{
		graphBuilder.CopyBuffer(RG_DEBUG_NAME("Copy To Reallocated Decals Buffer"), graphBuilder.AcquireExternalBufferView(buffer->GetFullView()), 0u, newBufferView, 0u, buffer->GetSize());
	}

	buffer = newBuffer.ToSharedPtr();

	return newBufferView;
}


RenderSceneDecals::RenderSceneDecals()
	: decals("RenderSceneDecals_DecalsPool", 128u, s_maxDecalsNum)
{
}

void RenderSceneDecals::UpdateGPUData(rg::RenderGraphBuilder& graphBuilder)
{
	SPT_PROFILER_FUNCTION();

	TCX_SCRATCH_SCOPE();

	lib::DynamicArenaArray<Uint32>                      updatedSlots(tcx::Scratch());
	lib::DynamicArenaArray<rdr::HLSLStorage<GPUDecal>> updatedDecals(tcx::Scratch());

	GPUDecal emptyDecal;
	emptyDecal.sortKey = s_invalidSortKey;

	decals.Flush([&](DecalHandle handle, DecalData&)
	{
		if (handle.idx < m_slotsNum)
		{
			updatedSlots.EmplaceBack(handle.idx);
			updatedDecals.EmplaceBack(emptyDecal);
		}
	});

	const lib::HashedString decalMaterialDataStructName = MaterialPBRData::GetStructName();

	decals.ForEachDirty([&](DecalHandle handle, const DecalData& decal)
	{
		const mat::MaterialProxyComponent& materialProxy = decal.material.get<const mat::MaterialProxyComponent>();
		SPT_CHECK_MSG(materialProxy.params.shader.materialDataStructName == decalMaterialDataStructName, "Decals support only DefaultPBR materials");

		GPUDecal gpuDecal;
		gpuDecal.worldToDecal       = decal.transform.inverse().matrix();
		gpuDecal.decalToWorld       = decal.transform.matrix();
		gpuDecal.materialDataHandle = materialProxy.GetMaterialDataHandle();
		gpuDecal.opacity            = decal.opacity;
		gpuDecal.sortKey            = ComputeDecalSortKey(decal.priority, handle.idx);

		updatedSlots.EmplaceBack(handle.idx);
		updatedDecals.EmplaceBack(gpuDecal);

		m_slotsNum = std::max(m_slotsNum, handle.idx + 1u);
	});

	if (!updatedSlots.empty())
	{
		UpdateDecalsConstants shaderConstants;
		shaderConstants.updatedSlots  = UploadToTransientBuffer(graphBuilder, lib::Span<const Byte>(reinterpret_cast<const Byte*>(updatedSlots.data()), updatedSlots.size() * sizeof(Uint32)));
		shaderConstants.updatedDecals = UploadToTransientBuffer(graphBuilder, lib::Span<const Byte>(reinterpret_cast<const Byte*>(updatedDecals.data()), updatedDecals.size() * sizeof(rdr::HLSLStorage<GPUDecal>)));
		shaderConstants.rwDecals      = AcquireGPUDecalsBuffer(graphBuilder, m_gpuDecals, m_slotsNum);
		shaderConstants.updatesNum    = static_cast<Uint32>(updatedSlots.size());

		graphBuilder.Dispatch(RG_DEBUG_NAME("Update Decals"),
							  UpdateDecalsPSO::pso,
							  math::Vector3u(math::Utils::DivideCeil(shaderConstants.updatesNum, 64u), 1u, 1u),
							  rg::ShaderParams(shaderConstants));
	}
}

} // spt::rsc
