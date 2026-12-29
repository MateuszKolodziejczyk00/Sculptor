#pragma once

#include "Material.h"
#include "MaterialFeatures.h"
#include "RenderSceneRegistry.h"
#include "ShaderStructs.h"
#include "Bindless/BindlessTypes.h"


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

} // spt::rsc
