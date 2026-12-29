#pragma once

#include "SculptorCoreTypes.h"
#include "Materials/MaterialSets.h"
#include "RayTracing/RayTracingGeometry.h"
#include "RenderSceneMacros.h"
#include "RenderSceneTypes.h"
#include "Containers/PagedGenerationalPool.h"
#include "Utils/PersistentGPUArray.h"


namespace spt::rsc
{

enum class ERTInstanceType : Uint16
{
	StaticMesh,
	Terrain
};


struct RTInstance
{
	RenderInstanceHandle instance;
	ERTInstanceType      type = ERTInstanceType::StaticMesh;
	Uint32               firstGeometryIdx = idxNone<Uint32>;
	Uint32               geometriesNum    = 0u;
	MaterialSetHandle    materialSet;
	math::Vector3f       boundingSphereCenter = math::Vector3f::Zero();
	Real32               boundingSphereRadius = std::numeric_limits<Real32>::infinity();
};


using RTInstanceHandle = lib::PagedGenerationalPoolHandle<RTInstance>;


// RTInstance on the GPU, one per pool slot
BEGIN_SHADER_STRUCT(RTInstanceGPUData)
	SHADER_STRUCT_FIELD(RenderEntityGPUPtr,     entityPtr) /* Invalid for instances in world space */
	SHADER_STRUCT_FIELD_DEFAULT(Uint32,         firstGeometryIdx, idxNone<Uint32>) /* idxNone in free slots */
	SHADER_STRUCT_FIELD(Uint32,                 geometriesNum)
	SHADER_STRUCT_FIELD(Uint32,                 materialSet)
	SHADER_STRUCT_FIELD(Uint32,                 instanceType) /* ERTInstanceType */
	SHADER_STRUCT_FIELD_DEFAULT(math::Vector3f, boundingSphereCenter, math::Vector3f::Zero())
	SHADER_STRUCT_FIELD(Real32,                 boundingSphereRadius)
END_SHADER_STRUCT();


// Scene RT instances mirrored to a GPU buffer indexed by pool slot
class RENDER_SCENE_API RTScene
{
public:

	RTScene();

	RTInstanceHandle AddInstance(const RTInstance& instance);
	void             SetInstanceMaterialSet(RTInstanceHandle instanceHandle, const MaterialSetHandle& materialSet);
	void             DeleteInstance(RTInstanceHandle instanceHandle);

	void UpdateGPUData(rg::RenderGraphBuilder& graphBuilder);

	const PersistentGPUArray<RTInstanceGPUData>& GetGPUInstances() const { return m_gpuInstances; }

	// Geometries of all instances, so also the most TLAS instances that a frame can have
	Uint32 GetGeometriesNum() const { return m_geometriesNum.load(); }

private:

	lib::PagedGenerationalPool<RTInstance, 8u> m_instances;

	PersistentGPUArray<RTInstanceGPUData> m_gpuInstances;

	std::atomic<Uint32> m_geometriesNum = 0u;
};

} // spt::rsc
