#include "World.h"
#include "JobSystem.h"
#include "MeshPrefab.h"
#include "ChildPrefab.h"
#include "LightPrefab.h"
#include "DecalPrefab.h"
#include "FogVolumePrefab.h"
#include "RenderScene.h"


SPT_DEFINE_LOG_CATEGORY(World, true);


namespace spt::gf
{

namespace utils
{

static void DestroyChildPrefabs(World& world, const PrefabInstance& instance)
{
	for (const PrefabInstanceHandle child : world.prefabs.ranges.Get(instance.children))
	{
		if (child.IsValid())
		{
			world.DestroyPrefabInstance(child);
		}
	}
}

static void DestroyEntityRanges(World& world, const PrefabInstance& instance)
{
	world.meshes.ranges.Destroy(instance.meshes);
	world.lights.ranges.Destroy(instance.lights);
	world.decals.ranges.Destroy(instance.decals);
	world.fogVolumes.ranges.Destroy(instance.fogVolumes);
	world.prefabs.ranges.Destroy(instance.children);
}

static Transform ComposeTransforms(const Transform& parent, const Transform& local)
{
	const math::Quaternionf parentRotation = math::Utils::EulerToQuaternionDegrees(parent.rotation.x(), parent.rotation.y(), parent.rotation.z());
	const math::Quaternionf localRotation  = math::Utils::EulerToQuaternionDegrees(local.rotation.x(), local.rotation.y(), local.rotation.z());

	const math::Vector3f eulerAngles = (parentRotation * localRotation).toRotationMatrix().eulerAngles(0, 1, 2);

	return Transform
	{
		.location = parent.location + parentRotation * parent.scale.cwiseProduct(local.location),
		.rotation = math::Vector3f(math::Utils::RadiansToDegrees(eulerAngles.x()), math::Utils::RadiansToDegrees(eulerAngles.y()), math::Utils::RadiansToDegrees(eulerAngles.z())),
		.scale    = parent.scale.cwiseProduct(local.scale)
	};
}

static Transform ComputeWorldTransform(const World& world, const PrefabInstance& instance)
{
	if (!instance.parent.IsValid())
	{
		return instance.localTransform;
	}

	const PrefabInstance& parent = world.prefabs.instances.GetRef(instance.parent);
	return ComposeTransforms(parent.worldTransform, instance.localTransform);
}

static void UpdateWorldTransforms(World& world, PrefabInstance& instance)
{
	instance.worldTransform = ComputeWorldTransform(world, instance);

	for (const MeshEntityHandle mesh : world.meshes.ranges.Get(instance.meshes))
	{
		world.meshes.entities.MarkAsDirty(mesh);
	}

	for (const DecalEntityHandle decal : world.decals.ranges.Get(instance.decals))
	{
		world.decals.entities.MarkAsDirty(decal);
	}

	for (const FogVolumeEntityHandle volume : world.fogVolumes.ranges.Get(instance.fogVolumes))
	{
		world.fogVolumes.entities.MarkAsDirty(volume);
	}

	for (const PrefabInstanceHandle child : world.prefabs.ranges.Get(instance.children))
	{
		if (child.IsValid())
		{
			UpdateWorldTransforms(world, world.prefabs.instances.GetRef(child));
		}
	}
}

} // utils

World::World()
	: prefabs(*(new WorldPrefabs()))
	, meshes(*(new WorldMeshes()))
	, lights(*(new WorldLights()))
	, decals(*(new WorldDecals()))
	, fogVolumes(*(new WorldFogVolumes()))
	, m_renderScene(lib::MakeShared<rsc::RenderScene>())
	, renderSceneSettings(*(new rsc::RenderSceneSettings()))
{
}

World::~World()
{
	const auto destroyEntityRanges = [this](PrefabInstanceHandle instanceHandle, const PrefabInstance& instance)
	{
		utils::DestroyEntityRanges(*this, instance);
	};

	// ForEach skips instances with pending delete
	prefabs.instances.Flush(destroyEntityRanges);
	prefabs.instances.ForEach(destroyEntityRanges);

	delete &prefabs;
	delete &meshes;
	delete &lights;
	delete &decals;
	delete &fogVolumes;
	delete &renderSceneSettings;
}

void World::BeginFrame(engn::FrameContext& frame)
{
	js::Launch(SPT_GENERIC_JOB_NAME,
			   [this, &frame]()
			   {
				   UpdateRenderScene(frame);
			   },
			   js::Prerequisites(frame.GetStageBeginEvent(engn::EFrameStage::TransferDataForRendering)),
			   js::JobDef().ExecuteBefore(frame.GetStageBeginEvent(engn::EFrameStage::RenderingBegin)));
}

PrefabInstanceHandle World::LoadScene(const as::SceneAssetHandle& scene)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(scene->IsInitialized());

	SetTerrain(scene->GetTerrain());
	SetCloudscape(scene->GetCloudscape());
	scene->ApplySceneSettings(renderSceneSettings);

	if (!scene->GetPrefab().IsValid())
	{
		return PrefabInstanceHandle{};
	}

	return SpawnPrefab(scene->GetPrefab(), SpawnParams{});
}

PrefabInstanceHandle World::SpawnPrefab(const as::PrefabAssetHandle& prefab, const SpawnParams& params)
{
	SPT_PROFILER_FUNCTION();

	if (!prefab.IsValid())
	{
		SPT_LOG_ERROR(World, "Trying to spawn invalid prefab!");
		return PrefabInstanceHandle{};
	}

	const Transform transform
	{
		.location = params.location,
		.rotation = params.rotation,
		.scale    = params.scale
	};

	return SpawnInstance(prefab, PrefabInstanceHandle{}, transform);
}

PrefabInstanceHandle World::SpawnChildPrefab(PrefabInstanceHandle parentHandle, Uint32 childIdx, const as::PrefabAssetHandle& prefab, const Transform& localTransform)
{
	SPT_CHECK(parentHandle.IsValid());

	const PrefabInstanceHandle childHandle = SpawnInstance(prefab, parentHandle, localTransform);

	const PrefabInstance& parent = prefabs.instances.GetRef(parentHandle);
	prefabs.ranges.GetRef(parent.children, childIdx) = childHandle;

	return childHandle;
}

void World::DestroyPrefabInstance(PrefabInstanceHandle instanceHandle)
{
	utils::DestroyChildPrefabs(*this, prefabs.instances.GetRef(instanceHandle));

	prefabs.instances.Delete(instanceHandle);
}

void World::SetPrefabTransform(PrefabInstanceHandle instanceHandle, const Transform& transform)
{
	PrefabInstance& instance = prefabs.instances.GetRef(instanceHandle);
	instance.localTransform = transform;

	utils::UpdateWorldTransforms(*this, instance);
}

void World::SetPrefabParameter(PrefabInstanceHandle instanceHandle, lib::StringView name, const as::PrefabParameterPayload& payload)
{
	const PrefabInstance& instance = prefabs.instances.GetRef(instanceHandle);

	const SetParameterContext context
	{
		.world          = *this,
		.prefabInstance = instance
	};

	instance.prefab->SetParameter(&context, name, payload);
}

void World::SetBiome(const rsc::BiomeDefinition& biome, lib::DynamicArray<as::PrefabAssetHandle> placementAssets)
{
	m_placementSystem.SetBiome(biome, std::move(placementAssets));
}

void World::ProcessPlacements(rsc::SceneRendererHandle sceneRenderer)
{
	m_placementSystem.ProcessPlacements(*this, sceneRenderer);
}

rsc::PlacementCommand World::CreatePlacementCommand(engn::FrameContext& frame, math::Vector3f location)
{
	return m_placementSystem.CreatePlacementCommand(frame, location);
}

void World::SetTerrain(as::TerrainAssetHandle terrainAsset)
{
	m_terrainAsset = std::move(terrainAsset);
}

void World::SetCloudscape(as::CloudscapeAssetHandle cloudscapeAsset)
{
	m_cloudscapeAsset = std::move(cloudscapeAsset);
}

PrefabInstanceHandle World::SpawnInstance(const as::PrefabAssetHandle& prefab, PrefabInstanceHandle parentHandle, const Transform& localTransform)
{
	SPT_CHECK(prefab.IsValid());

	PrefabInstanceHandle instanceHandle = prefabs.instances.Add();
	SPT_CHECK(instanceHandle.IsValid());

	PrefabInstance& instance = prefabs.instances.GetRef(instanceHandle);
	instance.parent         = parentHandle;
	instance.localTransform = localTransform;
	instance.worldTransform = utils::ComputeWorldTransform(*this, instance);

	instance.prefab     = prefab;
	instance.meshes     = meshes.ranges.Create(prefab->GetEntitiesNum<PrefabMeshEntityDefinition>());
	instance.lights     = lights.ranges.Create(prefab->GetEntitiesNum<PrefabLightEntityDefinition>());
	instance.decals     = decals.ranges.Create(prefab->GetEntitiesNum<PrefabDecalEntityDefinition>());
	instance.fogVolumes = fogVolumes.ranges.Create(prefab->GetEntitiesNum<PrefabFogVolumeEntityDefinition>());
	instance.children   = prefabs.ranges.Create(prefab->GetEntitiesNum<PrefabChildEntityDefinition>());

	SpawnContext spawnContext
	{
		.assetsSystem   = prefab->GetOwningSystem(),
		.world          = *this,
		.prefabInstance = instance
	};

	prefab->Spawn(&spawnContext);

	return instanceHandle;
}

void World::UpdateRenderScene(engn::FrameContext& frame)
{
	SPT_PROFILER_FUNCTION();

	rsc::RenderScene& renderScene = GetRenderSceneRef();

	renderScene.settings = renderSceneSettings;

	const auto updateRenderMesh = [&renderScene](MeshEntityHandle meshHandle, MeshEntity& mesh)
	{
		SPT_PROFILER_SCOPE("Update Render Mesh");

		SPT_CHECK(mesh.def.mesh.IsValid());
		SPT_CHECK(!!mesh.def.owningPrefab)

		const math::Affine3f transform = mesh.def.owningPrefab->worldTransform.GetAffineTransform() * mesh.def.transform.GetAffineTransform();

		if (mesh.render.instance.IsValid())
		{
			renderScene.SetInstanceTransform(mesh.render.instance, transform);
		}
		else
		{
			mesh.render.instance = renderScene.CreateInstance(rsc::RenderInstanceDef{ .transform = transform });
		}

		if (mesh.render.draw.IsValid())
		{
			rsc::RetainedDraw& draw = renderScene.draws.draws.GetRef(mesh.render.draw);

			if (draw.materialSet != mesh.render.materialSet)
			{
				draw.materialSet = mesh.render.materialSet;
				renderScene.draws.draws.MarkAsDirty(mesh.render.draw);

				if (mesh.render.rtInstance.IsValid())
				{
					renderScene.rt.SetInstanceMaterialSet(mesh.render.rtInstance, mesh.render.materialSet);
				}
			}
		}
		else
		{
			mesh.render.draw = renderScene.draws.draws.Add(rsc::RetainedDraw
				{
					.instance    = mesh.render.instance,
					.mesh        = mesh.def.mesh->GetRenderMesh(),
					.materialSet = mesh.render.materialSet
				});
		}

		const Real32 rtImportance = mesh.def.mesh->GetRayTracingImportance();

		if (rtImportance > 0.f && !mesh.render.rtInstance.IsValid())
		{
			const rsc::RenderMesh& renderMesh = *mesh.def.mesh->GetRenderMesh();

			mesh.render.rtInstance = renderScene.rt.AddInstance(
				rsc::RTInstance
				{
					.instance             = mesh.render.instance,
					.firstGeometryIdx     = renderMesh.GetRTGeometriesRange().GetFirstGeometryIdx(),
					.geometriesNum        = renderMesh.GetRTGeometriesRange().geometriesNum,
					.materialSet          = mesh.render.materialSet,
					.boundingSphereCenter = renderMesh.GetBoundingSphereCenter(),
					.boundingSphereRadius = renderMesh.GetBoundingSphereRadius() * rtImportance
				});
		}
	};

	const auto updateRenderLight = [&renderScene](LightEntityHandle lightHandle, LightEntity& light)
	{
		SPT_CHECK(!!light.owningPrefab);

		if (light.render.light.IsValid())
		{
			return;
		}

		const math::Affine3f    transform = light.owningPrefab->worldTransform.GetAffineTransform() * light.def.transform.GetAffineTransform();
		const math::Quaternionf rotation(transform.rotation());

		if (light.def.type == rsc::ELocalLightType::PointLight)
		{
			rsc::PointLightData pointLight;
			pointLight.color             = light.def.color;
			pointLight.luminousPower     = light.def.luminousPower;
			pointLight.location          = transform.translation();
			pointLight.rotation          = rotation;
			pointLight.radius            = light.def.range;
			pointLight.flags             = light.def.flags;
			pointLight.iesProfileTexture = light.def.iesProfile.IsValid() ? light.def.iesProfile->GetTextureView() : nullptr;
			light.render.light =renderScene.lighting.pointLights.Add(pointLight);
		}
		else
		{
			SPT_CHECK(light.def.type == rsc::ELocalLightType::SpotLight);

			rsc::SpotLightData spotLight;
			spotLight.color             = light.def.color;
			spotLight.luminousPower     = light.def.luminousPower;
			spotLight.location          = transform.translation();
			spotLight.rotation          = rotation;
			spotLight.range             = light.def.range;
			spotLight.innerHalfAngle    = light.def.innerHalfAngle;
			spotLight.outerHalfAngle    = light.def.outerHalfAngle;
			spotLight.flags             = light.def.flags;
			spotLight.iesProfileTexture = light.def.iesProfile.IsValid() ? light.def.iesProfile->GetTextureView() : nullptr;
			light.render.light =renderScene.lighting.spotLights.Add(spotLight);
		}

		SPT_CHECK(light.render.light.IsValid());
	};

	const auto updateRenderDecal = [&renderScene](DecalEntityHandle decalHandle, DecalEntity& decal)
	{
		SPT_CHECK(!!decal.owningPrefab);
		SPT_CHECK(decal.def.material.IsValid());

		const rsc::DecalData decalData
		{
			.transform = decal.owningPrefab->worldTransform.GetAffineTransform() * decal.def.transform.GetAffineTransform(),
			.material  = decal.def.material->GetMaterialEntity(),
			.opacity   = decal.def.opacity,
			.priority  = decal.def.priority
		};

		if (decal.render.decal.IsValid())
		{
			renderScene.decals.decals.GetRef(decal.render.decal) = decalData;
			renderScene.decals.decals.MarkAsDirty(decal.render.decal);
		}
		else
		{
			decal.render.decal = renderScene.decals.decals.Add(decalData);
		}
	};

	const auto updateRenderFogVolume = [&renderScene](FogVolumeEntityHandle volumeHandle, FogVolumeEntity& volume)
	{
		SPT_CHECK(!!volume.owningPrefab);

		const rsc::FogVolumeData volumeData
		{
			.transform          = volume.owningPrefab->worldTransform.GetAffineTransform() * volume.def.transform.GetAffineTransform(),
			.albedo             = volume.def.albedo,
			.extinction         = volume.def.extinction,
			.density            = volume.def.density,
			.edgeFade           = volume.def.edgeFade,
			.priority           = volume.def.priority,
			.overrideDensity    = volume.def.overrideDensity,
			.overrideExtinction = volume.def.overrideExtinction,
			.overrideAlbedo     = volume.def.overrideAlbedo
		};

		if (volume.render.volume.IsValid())
		{
			renderScene.fogVolumes.volumes.GetRef(volume.render.volume) = volumeData;
			renderScene.fogVolumes.volumes.MarkAsDirty(volume.render.volume);
		}
		else
		{
			volume.render.volume = renderScene.fogVolumes.volumes.Add(volumeData);
		}
	};

	const auto preDeleteInstance = [this, &renderScene](PrefabInstanceHandle instanceHandle, PrefabInstance& instance)
	{
		for (const MeshEntityHandle meshHandle : meshes.ranges.Get(instance.meshes))
		{
			if (!meshHandle.IsValid())
			{
				continue;
			}

			SPT_PROFILER_SCOPE("Delete Render Mesh");

			const MeshEntity& mesh = meshes.entities.GetRef(meshHandle);

			if (mesh.render.draw.IsValid())
			{
				renderScene.draws.draws.Delete(mesh.render.draw);
			}

			if (mesh.render.rtInstance.IsValid())
			{
				renderScene.rt.DeleteInstance(mesh.render.rtInstance);
			}

			if (mesh.render.instance.IsValid())
			{
				renderScene.DeleteInstance(mesh.render.instance);
			}

			meshes.entities.Delete(meshHandle);
		}

		for (const LightEntityHandle lightHandle : lights.ranges.Get(instance.lights))
		{
			if (!lightHandle.IsValid())
			{
				continue;
			}

			const LightEntity& light = lights.entities.GetRef(lightHandle);

			if (light.render.light.IsValid())
			{
				if (light.render.light.IsPointLight())
				{
					renderScene.lighting.pointLights.Delete(light.render.light.AsPointLight());
				}
				else
				{
					renderScene.lighting.spotLights.Delete(light.render.light.AsSpotLight());
				}
			}

			lights.entities.Delete(lightHandle);
		}

		for (const DecalEntityHandle decalHandle : decals.ranges.Get(instance.decals))
		{
			if (!decalHandle.IsValid())
			{
				continue;
			}

			const DecalEntity& decal = decals.entities.GetRef(decalHandle);

			if (decal.render.decal.IsValid())
			{
				renderScene.decals.decals.Delete(decal.render.decal);
			}

			decals.entities.Delete(decalHandle);
		}

		for (const FogVolumeEntityHandle volumeHandle : fogVolumes.ranges.Get(instance.fogVolumes))
		{
			if (!volumeHandle.IsValid())
			{
				continue;
			}

			const FogVolumeEntity& volume = fogVolumes.entities.GetRef(volumeHandle);

			if (volume.render.volume.IsValid())
			{
				renderScene.fogVolumes.volumes.Delete(volume.render.volume);
			}

			fogVolumes.entities.Delete(volumeHandle);
		}

		utils::DestroyEntityRanges(*this, instance);
	};

	meshes.entities.ForEachDirty(updateRenderMesh);
	lights.entities.ForEachDirty(updateRenderLight);
	decals.entities.ForEachDirty(updateRenderDecal);
	fogVolumes.entities.ForEachDirty(updateRenderFogVolume);

	prefabs.instances.Flush(preDeleteInstance);

	meshes.entities.Flush();
	lights.entities.Flush();
	decals.entities.Flush();
	fogVolumes.entities.Flush();

	renderScene.PostFrameDataUpdate(frame);

	renderScene.SetTerrainDefinition(m_terrainAsset.IsValid() ? m_terrainAsset->GetTerrainDefinition() : rsc::TerrainDefinition{});

	renderScene.SetCloudscapeDefinition(m_cloudscapeAsset.IsValid() ? m_cloudscapeAsset->GetCloudscapeDefinition() : rsc::CloudscapeDefinition{});
}

} // spt::gf
