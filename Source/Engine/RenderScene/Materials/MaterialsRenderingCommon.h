#pragma once

#include "Material.h"
#include "MaterialFeatures.h"
#include "RenderSceneRegistry.h"
#include "ShaderStructs.h"
#include "Bindless/BindlessTypes.h"
#include "Containers/PagedGenerationalPool.h"


namespace spt::rsc
{

BEGIN_SHADER_STRUCT(MaterialPBRData)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<math::Vector3f>, baseColorTexture)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<math::Vector2f>, metallicRoughnessTexture)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<math::Vector2f>, normalsTexture)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<Real32>,         alphaTexture)
	SHADER_STRUCT_FIELD(mat::EmissiveMaterialData,              emissiveData)
	SHADER_STRUCT_FIELD(mat::MaterialDepthData,                 depthData)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<Real32>,         occlusionTexture)
	SHADER_STRUCT_FIELD(mat::MaterialDisplacementData,          displacementData)
	SHADER_STRUCT_FIELD(Real32,                                 metallicFactor)
	SHADER_STRUCT_FIELD(math::Vector3f,                         baseColorFactor)
	SHADER_STRUCT_FIELD(Real32,                                 roughnessFactor)
	SHADER_STRUCT_FIELD(Real32,                                 clearCoatWeight)
	SHADER_STRUCT_FIELD(Real32,                                 clearCoatRoughness)
	SHADER_STRUCT_FIELD(math::Vector3f,                         clearCoatTint)
	SHADER_STRUCT_FIELD(math::Vector2f,                         detailUVScale)
	SHADER_STRUCT_FIELD(math::Vector2f,                         detailUVOffset)
	SHADER_STRUCT_FIELD(mat::MaterialDataHandle,                detailMaterial)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(MaterialDecalData)
	SHADER_STRUCT_FIELD(math::Vector3f,                         baseColorFactor)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<math::Vector3f>, baseColorTexture)
	SHADER_STRUCT_FIELD(math::Vector3f,                         emissiveFactor)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<math::Vector3f>, emissiveTexture)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<math::Vector2f>, metallicRoughnessTexture)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<math::Vector2f>, normalsTexture)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<Real32>,         occlusionTexture)
	SHADER_STRUCT_FIELD(math::Vector3f,                         clearCoatTint)
	SHADER_STRUCT_FIELD(Real32,                                 metallicFactor)
	SHADER_STRUCT_FIELD(Real32,                                 roughnessFactor)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<math::Vector2f>, normalsColorAlphaTexture)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<math::Vector2f>, roughnessClearCoatAlphaTexture)
	SHADER_STRUCT_FIELD(Real32,                                 colorAlphaFactor)
	SHADER_STRUCT_FIELD(Real32,                                 normalsAlphaFactor)
	SHADER_STRUCT_FIELD(Real32,                                 roughnessAlphaFactor)
	SHADER_STRUCT_FIELD(Real32,                                 clearCoatAlphaFactor)
	SHADER_STRUCT_FIELD(Real32,                                 clearCoatWeight)
	SHADER_STRUCT_FIELD(Real32,                                 clearCoatRoughness)
	SHADER_STRUCT_FIELD(Uint32,                                 blendMode)
	SHADER_STRUCT_FIELD(Real32,                                 texelsPerUV)
END_SHADER_STRUCT();


using MaterialSlotsChunkHandle = lib::PagedGenerationalPoolHandle<struct MaterialSlotsChunk>;


struct MaterialSlotsChunk
{
	lib::StaticArray<ecs::EntityHandle, 8u> slots;
	MaterialSlotsChunkHandle next;
};


struct SceneMaterials
{
	SceneMaterials()
		: slots("SceneMaterials_MaterialSlotsPool")
	{
	}

	lib::PagedGenerationalPool<MaterialSlotsChunk> slots;

	MaterialSlotsChunkHandle CreateMaterialSlotsChain(lib::Span<const ecs::EntityHandle> slotsArray)
	{
		if (slotsArray.empty())
		{
			return MaterialSlotsChunkHandle{};
		}

		Uint32 createdSlotsNum = 0u;
		MaterialSlotsChunkHandle firstChunkHandle;

		MaterialSlotsChunk* lastChunk = nullptr;

		while (createdSlotsNum < slotsArray.size())
		{
			const lib::Span<const ecs::EntityHandle> chunkSlots = slotsArray.subspan(createdSlotsNum, std::min<Uint32>(8u, static_cast<Uint32>(slotsArray.size() - createdSlotsNum)));

			MaterialSlotsChunk chunk;
			for (SizeType idx = 0; idx < chunkSlots.size(); ++idx)
			{
				chunk.slots[idx] = chunkSlots[idx];
			}

			const MaterialSlotsChunkHandle newChunkHandle = slots.Add(chunk);

			if (lastChunk != nullptr)
			{
				lastChunk->next = newChunkHandle;
			}
			else
			{
				SPT_CHECK(!firstChunkHandle.IsValid());
				firstChunkHandle = newChunkHandle;
			}

			lastChunk = slots.Get(newChunkHandle);
			createdSlotsNum += static_cast<Uint32>(chunkSlots.size());
		}

		return firstChunkHandle;
	}

	void WriteMaterialSlotsChain(MaterialSlotsChunkHandle firstChunkHandle, lib::Span<const ecs::EntityHandle> slotsArray)
	{
		MaterialSlotsChunk* chunk = &slots.GetRef(firstChunkHandle);
		for (SizeType slotIdx = 0u; slotIdx < slotsArray.size(); ++slotIdx)
		{
			if (slotIdx > 0u && slotIdx % chunk->slots.size() == 0u)
			{
				chunk = &slots.GetRef(chunk->next);
			}

			chunk->slots[slotIdx % chunk->slots.size()] = slotsArray[slotIdx];
		}
	}

	void DestroyMaterialSlotsChain(MaterialSlotsChunkHandle firstChunkHandle)
	{
		MaterialSlotsChunkHandle currentHandle = firstChunkHandle;
		const MaterialSlotsChunk* chunk = slots.Get(firstChunkHandle);
		while (chunk)
		{
			const MaterialSlotsChunkHandle nextHandle = chunk->next;
			slots.Delete(currentHandle);

			currentHandle = nextHandle;
			chunk = slots.Get(currentHandle);
		}
	}

	void CreateMaterialSlot(ecs::EntityHandle slot)
	{
		MaterialSlotsChunk chunk;
		chunk.slots[0] = slot;

		slots.Add(chunk);
	}
};

} // spt::rsc
