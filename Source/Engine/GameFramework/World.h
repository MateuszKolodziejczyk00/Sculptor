#pragma once

#include "GameFrameworkMacros.h"
#include "PrefabInstance.h"
#include "SculptorCoreTypes.h"
#include "EngineFrame.h"
#include "PlacementSystem/WorldPlacementSystem.h"
#include "SceneAsset.h"


namespace spt::rsc
{
class RenderScene;
struct RenderSceneSettings;
} // spt::rsc


namespace spt::gf
{

struct SpawnParams
{
	math::Vector3f location = math::Vector3f::Zero();
	math::Vector3f rotation = math::Vector3f::Zero();
	math::Vector3f scale    = math::Vector3f::Ones();
};


class World
{
public:

	World();
	~World();

	const lib::SharedPtr<rsc::RenderScene>& GetRenderScene() const { return m_renderScene; }

	rsc::RenderScene&       GetRenderSceneRef()       { return *m_renderScene; }
	const rsc::RenderScene& GetRenderSceneRef() const { return *m_renderScene; }

	void BeginFrame(engn::FrameContext& frame);

	// Returns the root prefab instance, invalid if the scene has no prefab
	PrefabInstanceHandle LoadScene(const as::SceneAssetHandle& scene);

	PrefabInstanceHandle SpawnPrefab(const as::PrefabAssetHandle& prefab, const SpawnParams& params);
	PrefabInstanceHandle SpawnChildPrefab(PrefabInstanceHandle parentHandle, Uint32 childIdx, const as::PrefabAssetHandle& prefab, const Transform& localTransform);
	void                 DestroyPrefabInstance(PrefabInstanceHandle instanceHandle);

	// Transform is relative to the parent, if there is one. Lights stay in place
	void SetPrefabTransform(PrefabInstanceHandle instanceHandle, const Transform& transform);

	template<typename TParameterType>
	void SetPrefabParameter(PrefabInstanceHandle instanceHandle, lib::StringView name, const TParameterType& value);
	void SetPrefabParameter(PrefabInstanceHandle instanceHandle, lib::StringView name, const as::PrefabParameterPayload& payload);

	void                  SetBiome(const rsc::BiomeDefinition& biome, lib::DynamicArray<as::PrefabAssetHandle> placementAssets);
	void                  ProcessPlacements(rsc::SceneRendererHandle sceneRenderer);
	rsc::PlacementCommand CreatePlacementCommand(engn::FrameContext& frame, math::Vector3f location);

	void                          SetTerrain(as::TerrainAssetHandle terrainAsset);
	const as::TerrainAssetHandle& GetTerrainAsset() const { return m_terrainAsset; }

	void                             SetCloudscape(as::CloudscapeAssetHandle cloudscapeAsset);
	const as::CloudscapeAssetHandle& GetCloudscapeAsset() const { return m_cloudscapeAsset; }

	struct WorldPrefabs&    prefabs;
	struct WorldMeshes&     meshes;
	struct WorldLights&     lights;
	struct WorldDecals&     decals;
	struct WorldFogVolumes& fogVolumes;

	struct rsc::RenderSceneSettings& renderSceneSettings;

private:

	PrefabInstanceHandle SpawnInstance(const as::PrefabAssetHandle& prefab, PrefabInstanceHandle parentHandle, const Transform& localTransform);

	void UpdateRenderScene(engn::FrameContext& frame);

	lib::SharedPtr<rsc::RenderScene> m_renderScene;

	WorldPlacementSystem m_placementSystem;

	as::TerrainAssetHandle    m_terrainAsset;
	as::CloudscapeAssetHandle m_cloudscapeAsset;
};

template<typename TParameterType>
void World::SetPrefabParameter(PrefabInstanceHandle instanceHandle, lib::StringView name, const TParameterType& value)
{
	const as::PrefabParameterPayload payload
	{
		.type = lib::TypeInfo<TParameterType>::id,
		.data = &value
	};

	SetPrefabParameter(instanceHandle, name, payload);
}

} // spt::gf
