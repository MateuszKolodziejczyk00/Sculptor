#pragma once

#include "SculptorCoreTypes.h"
#include "ShaderStructs/ShaderStructs.h"
#include "Material.h"
#include "MaterialDrawTypes.h"
#include "RenderSceneTypes.h"
#include "StaticMeshes/RetainedDraws.h"
#include "RGResources/RGResourceHandles.h"


namespace spt::rsc
{

BEGIN_SHADER_STRUCT(GeometryBatchElement)
	SHADER_STRUCT_FIELD(RenderEntityGPUPtr,      entityPtr)
	SHADER_STRUCT_FIELD(SubmeshGPUPtr,           submeshPtr)
	SHADER_STRUCT_FIELD(mat::MaterialDataHandle, materialDataHandle)
	SHADER_STRUCT_FIELD(Uint16,                  materialBatchIdx)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(GPUVisibleMeshlet)
	SHADER_STRUCT_FIELD(RenderEntityGPUPtr,      entityPtr)
	SHADER_STRUCT_FIELD(SubmeshGPUPtr,           submeshPtr)
	SHADER_STRUCT_FIELD(MeshletGPUPtr,           meshletPtr)
	SHADER_STRUCT_FIELD(mat::MaterialDataHandle, materialDataHandle)
	SHADER_STRUCT_FIELD(Uint16,                  materialBatchIdx)
END_SHADER_STRUCT();


// Batch of one view. Its elements are written on the GPU, into a range of the view's elements buffer
BEGIN_SHADER_STRUCT(GeometryGPUBatchData)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<GeometryBatchElement>, batchElements)
	SHADER_STRUCT_FIELD(Uint32,                                    elementsOffset)
	SHADER_STRUCT_FIELD(Uint32,                                    elementsCapacity)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<Uint32>,               elementsNums) /* Per geometry batch idx. Counts also elements that didn't fit in the capacity */
	SHADER_STRUCT_FIELD(Uint32,                                    batchIdx)
END_SHADER_STRUCT();


struct GeometryPassDataCollection
{
	mat::EDrawList drawList = mat::EDrawList::None;

	rg::RGBufferViewHandle draws;
	Uint32                 drawsNum = 0u;
	rg::RGBufferViewHandle materialSets;
	rg::RGBufferViewHandle materialDraws;

	// Batches of all materials, also these that have nothing to draw
	lib::Span<const mat::GeometryBatchPermutation> geometryBatches;
	lib::Span<const mat::MaterialBatchPermutation> materialBatches;
};

} // spt::rsc
