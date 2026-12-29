#pragma once

#include "SculptorCoreTypes.h"
#include "ShaderStructs/ShaderStructs.h"
#include "MathUtils.h"
#include "MaterialShader.h"


namespace spt::mat
{

enum class EDrawList : Flags8
{
	None          = 0,
	Opaque        = BIT(0),
	OpaqueShadows = BIT(1),
	Transparent   = BIT(2),
};

static constexpr Uint32 drawListsNum = 3u;


inline Uint32 GetDrawListIdx(EDrawList drawList)
{
	const Uint32 drawListBit = static_cast<Uint32>(drawList);
	SPT_CHECK_MSG(std::has_single_bit(drawListBit), "Expected exactly one draw list");
	return math::Utils::LowestSetBitIdx(drawListBit);
}


// Batch for visiblity buffer generation
BEGIN_SHADER_STRUCT(GeometryBatchPermutation)
	SHADER_STRUCT_FIELD(MaterialShader, SHADER)
	SHADER_STRUCT_FIELD(Bool,           DOUBLE_SIDED)
	SHADER_STRUCT_FIELD(Bool,           CUSTOM_OPACITY)
END_SHADER_STRUCT();


// Batch for g-buffer buffer generation
BEGIN_SHADER_STRUCT(MaterialBatchPermutation)
	SHADER_STRUCT_FIELD(MaterialShader, SHADER)
	SHADER_STRUCT_FIELD(Bool,           DOUBLE_SIDED)
	SHADER_STRUCT_FIELD(Bool,           MATERIAL_ENABLE_POM)
END_SHADER_STRUCT();


static constexpr SizeType maxDrawBatchesNum = 64u;


BEGIN_SHADER_STRUCT(MaterialDrawGPUData)
	SHADER_STRUCT_FIELD(Uint16, drawLists)
	SHADER_STRUCT_FIELD(Uint16, geometryBatchIdx)
	SHADER_STRUCT_FIELD(Uint16, materialBatchIdx) /* Only in the Opaque list */
	SHADER_STRUCT_FIELD(Uint16, materialFlags)
	SHADER_STRUCT_FIELD(Uint16, rtHitGroupIdx)
END_SHADER_STRUCT();

} // spt::mat
