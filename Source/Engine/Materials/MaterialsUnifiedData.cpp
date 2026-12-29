#include "MaterialsUnifiedData.h"
#include "ResourcesManager.h"
#include "Utils/TransfersUtils.h"
#include "GPUApi.h"
#include "MaterialTypes.h"


namespace spt::mat
{

MaterialsUnifiedData& MaterialsUnifiedData::Get()
{
	static engn::TEngineSingleton<MaterialsUnifiedData> instance;
	return instance.Get();
}

MaterialUnifiedData MaterialsUnifiedData::GetMaterialUnifiedData() const
{
	MaterialUnifiedData materials;
	materials.materialsData = m_materialsUnifiedBuffer->GetFullView();
	return materials;
}

void MaterialsUnifiedData::AddMaterialTexture(const lib::SharedRef<rdr::TextureView>& textureView)
{
	SPT_PROFILER_FUNCTION();

	m_materialTextures.emplace_back(textureView);
}

rhi::RHIVirtualAllocation MaterialsUnifiedData::CreateMaterialDataSuballocation(Uint64 dataSize)
{
	SPT_PROFILER_FUNCTION();

	const rhi::VirtualAllocationDefinition virtualAllocationDef(dataSize, constants::materialDataAlignment, rhi::EVirtualAllocationFlags::PreferMinMemory);

	return m_materialsUnifiedBuffer->GetRHI().CreateSuballocation(virtualAllocationDef);
}

rhi::RHIVirtualAllocation MaterialsUnifiedData::CreateMaterialDataSuballocation(const Byte* materialData, Uint64 dataSize)
{
	SPT_PROFILER_FUNCTION();

	const rhi::RHIVirtualAllocation suballocation = CreateMaterialDataSuballocation(dataSize);
	SPT_CHECK(suballocation.IsValid());

	rdr::UploadDataToBuffer(lib::Ref(m_materialsUnifiedBuffer), suballocation.GetOffset(), materialData, dataSize);
	
	return suballocation;
}

void MaterialsUnifiedData::UpdateMaterialData(const rhi::RHIVirtualAllocation& suballocation, const Byte* materialData, Uint64 dataSize)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(suballocation.IsValid());

	rdr::UploadDataToBuffer(lib::Ref(m_materialsUnifiedBuffer), suballocation.GetOffset(), materialData, dataSize);
}

void MaterialsUnifiedData::UpdateMaterialDraw(MaterialDataHandle material, const MaterialDrawGPUData& materialDraw)
{
	const rdr::HLSLStorage<MaterialDrawGPUData> hlslMaterialDraw = materialDraw;
	rdr::UploadDataToBuffer(lib::Ref(m_materialDrawsBuffer), material.id * sizeof(hlslMaterialDraw), reinterpret_cast<const Byte*>(&hlslMaterialDraw), sizeof(hlslMaterialDraw));
}

MaterialsUnifiedData::MaterialsUnifiedData()
	: m_materialsUnifiedBuffer(CreateMaterialsUnifiedBuffer())
	, m_materialDrawsBuffer(CreateMaterialDrawsBuffer())
{
	rdr::GPUApi::GetOnRendererCleanupDelegate().AddLambda([this]
															{
																m_materialsUnifiedBuffer.reset();
																m_materialDrawsBuffer.reset();
																m_materialTextures.clear();
															});
}

lib::SharedRef<rdr::Buffer> MaterialsUnifiedData::CreateMaterialsUnifiedBuffer() const
{
	const rhi::RHIAllocationInfo allocationInfo(rhi::EMemoryUsage::GPUOnly);

	const rhi::BufferDefinition bufferDefinition(1024 * 1024, lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst), rhi::EBufferFlags::WithVirtualSuballocations);

	return rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("MaterialsUnifiedData"), bufferDefinition, allocationInfo);
}

lib::SharedRef<rdr::Buffer> MaterialsUnifiedData::CreateMaterialDrawsBuffer() const
{
	constexpr Uint64 materialDataHandlesNum = maxValue<Uint16> + 1u;

	const rhi::BufferDefinition bufferDefinition(materialDataHandlesNum * sizeof(rdr::HLSLStorage<MaterialDrawGPUData>), lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst));

	return rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("MaterialDraws"), bufferDefinition, rhi::EMemoryUsage::GPUOnly);
}

} // spt::mat
