#pragma once

#include "SculptorCoreTypes.h"
#include "RenderSceneMacros.h"
#include "ECSRegistry.h"
#include "ShaderStructs/ShaderStructs.h"
#include "Types/Buffer.h"
#include "Material.h"
#include "Containers/PagedGenerationalPool.h"


namespace spt::rg
{
class RenderGraphBuilder;
} // spt::rg


namespace spt::rsc
{

struct DecalData
{
	math::Affine3f transform = math::Affine3f::Identity();

	ecs::EntityHandle material;

	Real32 opacity  = 1.f;
	Int32  priority = 0;
};


using DecalHandle = lib::PagedGenerationalPool<DecalData>::Handle;


BEGIN_SHADER_STRUCT(GPUDecal)
	SHADER_STRUCT_FIELD(math::Matrix4f,          worldToDecal)
	SHADER_STRUCT_FIELD(math::Matrix4f,          decalToWorld)
	SHADER_STRUCT_FIELD(mat::MaterialDataHandle, materialDataHandle)
	SHADER_STRUCT_FIELD(Real32,                  opacity)
	SHADER_STRUCT_FIELD(Uint32,                  sortKey)
END_SHADER_STRUCT();


// Scene decals pool mirrored to GPU buffer indexed by pool slot
class RENDER_SCENE_API RenderSceneDecals
{
public:

	// Must match DecalsClusters.hlsli
	static constexpr Uint32 s_indexSlotBits    = 17u;
	static constexpr Uint32 s_prioritySlotBits = 32u - s_indexSlotBits;
	static constexpr Uint32 s_maxDecalsNum     = 1u << s_indexSlotBits;
	static constexpr Int32  s_maxPriority      = (1 << s_prioritySlotBits) - 1;
	static constexpr Uint32 s_invalidSortKey   = 0xFFFFFFFFu;

	RenderSceneDecals();

	void UpdateGPUData(rg::RenderGraphBuilder& graphBuilder);

	const lib::SharedPtr<rdr::Buffer>& GetGPUDecals() const { return m_gpuDecals; }

	Uint32 GetSlotsNum() const { return m_slotsNum; }

	lib::PagedGenerationalPool<DecalData> decals;

private:

	lib::SharedPtr<rdr::Buffer> m_gpuDecals;
	Uint32                      m_slotsNum = 0u;
};


inline Uint32 ComputeDecalSortKey(Int32 priority, Uint32 slotIdx)
{
	SPT_CHECK_MSG(priority >= 0 && priority < RenderSceneDecals::s_maxPriority, "Decal priority {} out of range", priority);
	SPT_CHECK(slotIdx < RenderSceneDecals::s_maxDecalsNum);

	const Uint32 sortKey = (static_cast<Uint32>(priority) << RenderSceneDecals::s_indexSlotBits) | slotIdx;

	SPT_CHECK(sortKey != RenderSceneDecals::s_invalidSortKey);
	return sortKey;
}

} // spt::rsc
