#pragma once

#include "Lights/LightingScene.h"
#include "Decals/RenderSceneDecals.h"
#include "FogVolumes/RenderSceneFogVolumes.h"
#include "RayTracing/RTScene.h"
#include "RenderSceneMacros.h"
#include "SculptorCoreTypes.h"
#include "RenderSceneRegistry.h"
#include "RenderSceneTypes.h"
#include "StaticMeshes/RetainedDraws.h"
#include "Terrain/TerrainDefinition.h"
#include "Cloudscape/CloudscapeDefinition.h"
#include "Generated/RenderSceneSettingsDef.h"


namespace spt::engn
{
class FrameContext;
} // spt::engn


namespace spt::rsc
{

using RenderInstances = lib::PagedGenerationalPool<RenderInstance, 8u>;


struct RenderInstanceDef
{
	math::Affine3f transform;
};


class RENDER_SCENE_API RenderScene
{
public:

	RenderScene();

	void BeginFrame(const engn::FrameContext& frame);
	void EndFrame();

	void PostFrameDataUpdate(const engn::FrameContext& frame);

	const engn::FrameContext& GetCurrentFrameRef() const;

	// Instances ============================================================

	RenderInstanceHandle CreateInstance(const RenderInstanceDef& def);
	void                 SetInstanceTransform(RenderInstanceHandle instanceHandle, const math::Affine3f& transform);
	void                 DeleteInstance(RenderInstanceHandle instanceHandle);

	void ReserveInstancesGPUBuffer();
	void UpdateInstancesGPUData(rg::RenderGraphBuilder& graphBuilder);

	// Terrain ==============================================================

	void SetTerrainDefinition(const TerrainDefinition& definition);
	const TerrainDefinition& GetTerrainDefinition() const;

	// Cloudscape ===========================================================

	void SetCloudscapeDefinition(const CloudscapeDefinition& definition);
	const CloudscapeDefinition& GetCloudscapeDefinition() const;

	// Rendering ============================================================

	const lib::SharedPtr<rdr::Buffer>& GetRenderEntitiesBuffer() const;

	// Scene Data ===========================================================

	RTScene rt;

	RetainedDraws draws;

	LightingScene lighting;

	RenderSceneDecals decals;

	RenderSceneFogVolumes fogVolumes;

	RenderSceneSettings settings;

	const RenderInstances& GetInstances() const { return m_instances; }

private:

	TerrainDefinition    m_terrainDefinition;
	CloudscapeDefinition m_cloudscapeDefinition;

	RenderInstances m_instances;

	PersistentGPUArray<RenderEntityGPUData> m_gpuRenderEntities;

	lib::SharedPtr<const engn::FrameContext> m_currentFrame;
};

} // spt::rsc
