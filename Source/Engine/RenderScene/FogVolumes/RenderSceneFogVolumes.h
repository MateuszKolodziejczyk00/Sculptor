#pragma once

#include "SculptorCoreTypes.h"
#include "RenderSceneMacros.h"
#include "ShaderStructs/ShaderStructs.h"
#include "Types/Buffer.h"
#include "Containers/PagedGenerationalPool.h"


namespace spt::rg
{
class RenderGraphBuilder;
} // spt::rg


namespace spt::rsc
{

struct FogVolumeData
{
	// Box is [-1, 1] in local space, so scale is the half extent
	math::Affine3f transform = math::Affine3f::Identity();

	math::Vector3f albedo     = math::Vector3f::Ones();
	math::Vector3f extinction = math::Vector3f::Zero();

	Real32 density  = 1.f;
	Real32 edgeFade = 0.f;
	Int32  priority = 0;

	Bool overrideDensity    = false;
	Bool overrideExtinction = false;
	Bool overrideAlbedo     = false;
};


using FogVolumeHandle = lib::PagedGenerationalPool<FogVolumeData>::Handle;


BEGIN_SHADER_STRUCT(GPUFogVolume)
	SHADER_STRUCT_FIELD(math::Matrix4f, worldToVolume)
	SHADER_STRUCT_FIELD(math::Vector3f, halfExtents)
	SHADER_STRUCT_FIELD(Real32,         edgeFade)
	SHADER_STRUCT_FIELD(math::Vector3f, albedo)
	SHADER_STRUCT_FIELD(Real32,         density)
	SHADER_STRUCT_FIELD(math::Vector3f, extinction)
	SHADER_STRUCT_FIELD(Bool,           overrideDensity)
	SHADER_STRUCT_FIELD(Bool,           overrideExtinction)
	SHADER_STRUCT_FIELD(Bool,           overrideAlbedo)
	SHADER_STRUCT_FIELD(Uint32,         sortKey)
END_SHADER_STRUCT();


// Scene fog volumes pool mirrored to GPU buffer indexed by pool slot
class RENDER_SCENE_API RenderSceneFogVolumes
{
public:

	static constexpr Uint32 s_indexSlotBits    = 16u;
	static constexpr Uint32 s_prioritySlotBits = 32u - s_indexSlotBits;
	static constexpr Uint32 s_maxVolumesNum    = 1u << s_indexSlotBits;
	static constexpr Int32  s_maxPriority      = (1 << s_prioritySlotBits) - 1;
	static constexpr Uint32 s_invalidSortKey   = 0xFFFFFFFFu;

	RenderSceneFogVolumes();

	void UpdateGPUData(rg::RenderGraphBuilder& graphBuilder);

	const lib::SharedPtr<rdr::Buffer>& GetGPUVolumes() const { return m_gpuVolumes; }

	Uint32 GetSlotsNum() const { return m_slotsNum; }

	lib::PagedGenerationalPool<FogVolumeData> volumes;

private:

	lib::SharedPtr<rdr::Buffer> m_gpuVolumes;
	Uint32                      m_slotsNum = 0u;
};


inline Uint32 ComputeFogVolumeSortKey(Int32 priority, Uint32 slotIdx)
{
	SPT_CHECK_MSG(priority >= 0 && priority < RenderSceneFogVolumes::s_maxPriority, "Fog volume priority {} out of range", priority);
	SPT_CHECK(slotIdx < RenderSceneFogVolumes::s_maxVolumesNum);

	const Uint32 sortKey = (static_cast<Uint32>(priority) << RenderSceneFogVolumes::s_indexSlotBits) | slotIdx;

	SPT_CHECK(sortKey != RenderSceneFogVolumes::s_invalidSortKey);
	return sortKey;
}

} // spt::rsc
