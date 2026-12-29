#pragma once

#include "MaterialsMacros.h"
#include "SculptorCoreTypes.h"
#include "ShaderStructs.h"
#include "Bindless/BindlessTypes.h"
#include "Material.h"
#include "MaterialDrawTypes.h"


namespace spt::mat
{

BEGIN_SHADER_STRUCT(MaterialUnifiedData)
	SHADER_STRUCT_FIELD(gfx::ByteBufferRef, materialsData)
END_SHADER_STRUCT();


class MATERIALS_API MaterialsUnifiedData
{
public:

	static MaterialsUnifiedData& Get();

	MaterialsUnifiedData();

	void AddMaterialTexture(const lib::SharedRef<rdr::TextureView>& texture);

	rhi::RHIVirtualAllocation CreateMaterialDataSuballocation(Uint64 dataSize);
	rhi::RHIVirtualAllocation CreateMaterialDataSuballocation(const Byte* materialData, Uint64 dataSize);

	void UpdateMaterialData(const rhi::RHIVirtualAllocation& suballocation, const Byte* materialData, Uint64 dataSize);

	void UpdateMaterialDraw(MaterialDataHandle material, const MaterialDrawGPUData& materialDraw);

	const lib::SharedPtr<rdr::Buffer>& GetMaterialDrawsBuffer() const { return m_materialDrawsBuffer; }

	MaterialUnifiedData GetMaterialUnifiedData() const;

private:

	lib::SharedRef<rdr::Buffer> CreateMaterialsUnifiedBuffer() const;
	lib::SharedRef<rdr::Buffer> CreateMaterialDrawsBuffer() const;

	lib::SharedPtr<rdr::Buffer> m_materialsUnifiedBuffer;
	lib::SharedPtr<rdr::Buffer> m_materialDrawsBuffer; // Indexed with material data handle

	lib::DynamicArray<lib::SharedPtr<rdr::TextureView>> m_materialTextures;
};

} // spt::mat
