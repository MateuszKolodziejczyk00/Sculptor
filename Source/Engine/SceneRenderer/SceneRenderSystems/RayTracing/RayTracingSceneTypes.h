#pragma once

#include "SculptorCoreTypes.h"
#include "RenderSceneRegistry.h"
#include "Bindless/BindlessTypes.h"
#include "RenderSceneTypes.h"
#include "Material.h"


namespace spt::rsc
{

// Data for shading a hit, one per TLAS instance (geometry of an RTInstance)
BEGIN_SHADER_STRUCT(RTTLASInstanceData)
	SHADER_STRUCT_FIELD(RenderEntityGPUPtr,      entity)
	SHADER_STRUCT_FIELD(mat::MaterialDataHandle, materialDataHandle)
	SHADER_STRUCT_FIELD(Uint16,                  metarialRTFlags) // MATERIAL_RT_ flags in RTScene.hlsli
	SHADER_STRUCT_FIELD(Uint16,                  instanceType) // ERTInstanceType
	SHADER_STRUCT_FIELD(Uint32,                  indicesDataUGBOffset)
	SHADER_STRUCT_FIELD(Uint32,                  locationsDataUGBOffset)
	SHADER_STRUCT_FIELD(Uint32,                  uvsDataUGBOffset)
	SHADER_STRUCT_FIELD(Uint32,                  normalsDataUGBOffset)
	SHADER_STRUCT_FIELD(math::Vector2f,          uvsMin)
	SHADER_STRUCT_FIELD(math::Vector2f,          uvsRange)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(RTSceneData)
	SHADER_STRUCT_FIELD(gfx::TLASRef,                            tlas)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<RTTLASInstanceData>, rtInstances)
END_SHADER_STRUCT();

} // spt::rsc
