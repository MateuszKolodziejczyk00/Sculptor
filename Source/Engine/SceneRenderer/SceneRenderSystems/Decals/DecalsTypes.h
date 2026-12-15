#pragma once

#include "SculptorCoreTypes.h"
#include "ShaderStructs/ShaderStructs.h"
#include "Material.h"


namespace spt::rsc
{

BEGIN_SHADER_STRUCT(GPUDecal)
	SHADER_STRUCT_FIELD(math::Matrix4f,          worldToDecal)
	SHADER_STRUCT_FIELD(mat::MaterialDataHandle, materialDataHandle)
	SHADER_STRUCT_FIELD(Real32,                  opacity)
END_SHADER_STRUCT();

} // spt::rsc
