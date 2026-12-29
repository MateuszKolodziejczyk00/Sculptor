#pragma once

#include "RenderSceneMacros.h"
#include "SculptorCoreTypes.h"
#include "RenderSceneRegistry.h"
#include "ShaderStructs/ShaderStructs.h"
#include "Types/Buffer.h"
#include "Utility/Threading/Spinlock.h"


namespace spt::rdr
{
class BottomLevelAS;
} // spt::rdr


namespace spt::rg
{
class RenderGraphBuilder;
} // spt::rg


namespace spt::rsc
{

struct RayTracingGeometryDefinition
{
	lib::SharedPtr<rdr::BottomLevelAS> blas;

	/** 
	 * Identifier which allows get geometry definition. Type of this definition may vary depending on geometry type
	 * For example for static meshes we can use submeshes and store submesh index in this field
	 */
	Uint32 geometryDataID;

	Uint32 indicesDataUGBOffset   = 0u;
	Uint32 locationsDataUGBOffset = 0u;
	Uint32 uvsDataUGBOffset       = 0u;
	Uint32 normalsDataUGBOffset   = 0u;

	math::Vector2f uvsMin   = math::Vector2f::Zero();
	math::Vector2f uvsRange = math::Vector2f::Zero();
};


BEGIN_SHADER_STRUCT(RTGeometryGPUData)
	SHADER_STRUCT_FIELD(Uint64,         blasAddress) /* 0 without a BLAS */
	SHADER_STRUCT_FIELD(Uint32,         indicesDataUGBOffset)
	SHADER_STRUCT_FIELD(Uint32,         locationsDataUGBOffset)
	SHADER_STRUCT_FIELD(Uint32,         uvsDataUGBOffset)
	SHADER_STRUCT_FIELD(Uint32,         normalsDataUGBOffset)
	SHADER_STRUCT_FIELD(math::Vector2f, uvsMin)
	SHADER_STRUCT_FIELD(math::Vector2f, uvsRange)
END_SHADER_STRUCT();


struct RTGeometriesRange
{
	rhi::RHIVirtualAllocation suballocation;
	Uint32                    geometriesNum = 0u;

	Bool   IsValid() const { return suballocation.IsValid(); }
	Uint32 GetFirstGeometryIdx() const { return static_cast<Uint32>(suballocation.GetOffset() / sizeof(rdr::HLSLStorage<RTGeometryGPUData>)); }
};


// GPU buffer with ranges of RT geometries of all meshes and terrains
class RENDER_SCENE_API RTGeometriesUnifiedData
{
public:

	static RTGeometriesUnifiedData& Get();

	RTGeometriesUnifiedData();

	// Geometries of a new range have no BLASes
	RTGeometriesRange Allocate(Uint32 geometriesNum);
	void              Free(const RTGeometriesRange& range);

	// Entries of the range after the last geometry are written without a BLAS.
	// Upload doesn't wait for frames in flight, so a range that can change while they read it needs the graph version
	void Upload(const RTGeometriesRange& range, lib::Span<const RayTracingGeometryDefinition> geometries);
	void Upload(rg::RenderGraphBuilder& graphBuilder, const RTGeometriesRange& range, lib::Span<const RayTracingGeometryDefinition> geometries);

	const lib::SharedPtr<rdr::Buffer>& GetBuffer() const { return m_buffer; }

private:

	lib::SharedPtr<rdr::Buffer> m_buffer;

	lib::Spinlock m_suballocationsLock;
};

} // spt::rsc
