#pragma once

#include "RenderSceneMacros.h"
#include "RenderSceneTypes.h"
#include "SculptorCoreTypes.h"
#include "Containers/PagedGenerationalPool.h"
#include "Materials/MaterialSets.h"
#include "StaticMeshes/RenderMesh.h"
#include "Utils/PersistentGPUArray.h"


namespace spt::rsc
{

BEGIN_SHADER_STRUCT(EmissiveElement)
	SHADER_STRUCT_FIELD(RenderEntityGPUPtr,      entityPtr)
	SHADER_STRUCT_FIELD(SubmeshGPUPtr,           submeshPtr) /* Invalid in free slots */
	SHADER_STRUCT_FIELD(mat::MaterialDataHandle, materialDataHandle)
	SHADER_STRUCT_FIELD(Uint16,                  emissiveMatFeatureID)
END_SHADER_STRUCT();


struct EmissiveSubmesh
{
	EmissiveElement                                   gpuData;
	lib::PagedGenerationalPoolHandle<EmissiveSubmesh> nextInDraw;
};


using EmissiveSubmeshHandle = lib::PagedGenerationalPoolHandle<EmissiveSubmesh>;


struct RetainedDraw
{
	RenderInstanceHandle      instance;
	lib::MTHandle<RenderMesh> mesh; // Its asset can be unloaded before the renderer flushes a deleted draw
	MaterialSetHandle         materialSet;
	EmissiveSubmeshHandle     firstEmissive;
};


using RetainedDrawHandle = lib::PagedGenerationalPoolHandle<RetainedDraw>;


BEGIN_SHADER_STRUCT(DrawGPUData)
	SHADER_STRUCT_FIELD(RenderEntityGPUPtr, entityPtr)
	SHADER_STRUCT_FIELD(MeshGPUPtr,         meshPtr) /* Invalid in free slots */
	SHADER_STRUCT_FIELD(Uint32,             materialSet)
END_SHADER_STRUCT();


// Scene mesh draws and their emissive submeshes, mirrored to GPU buffers indexed by pool slot
class RENDER_SCENE_API RetainedDraws
{
public:

	RetainedDraws();

	void UpdateGPUData(rg::RenderGraphBuilder& graphBuilder);

	const PersistentGPUArray<DrawGPUData>&     GetGPUDraws()     const { return m_gpuDraws; }
	const PersistentGPUArray<EmissiveElement>& GetGPUEmissives() const { return m_gpuEmissives; }

	lib::PagedGenerationalPool<RetainedDraw, 8u> draws;

private:

	void UpdateEmissives(RetainedDraw& draw);
	void DeleteEmissives(RetainedDraw& draw);

	lib::PagedGenerationalPool<EmissiveSubmesh> m_emissives;

	PersistentGPUArray<DrawGPUData>     m_gpuDraws;
	PersistentGPUArray<EmissiveElement> m_gpuEmissives;

	Uint32 m_emissiveParamsVersion = 0u;
};

} // spt::rsc
