#pragma once

#include "SculptorCoreTypes.h"
#include "PrefabAsset.h"
#include "GameFrameworkTypes.h"
#include "Containers/PagedGenerationalPool.h"
#include "MeshPrefab.h"
#include "LightPrefab.h"
#include "DecalPrefab.h"
#include "FogVolumePrefab.h"


namespace spt::gf
{

struct PrefabInstance;

using PrefabInstanceHandle = lib::PagedGenerationalPoolHandle<PrefabInstance>;


struct PrefabInstance
{
	PrefabInstanceHandle parent;

	Transform localTransform;
	Transform worldTransform;

	as::PrefabAssetHandle prefab;

	EntityRanges<MeshEntityHandle>::Range      meshes;
	EntityRanges<LightEntityHandle>::Range     lights;
	EntityRanges<DecalEntityHandle>::Range     decals;
	EntityRanges<FogVolumeEntityHandle>::Range fogVolumes;
	EntityRanges<PrefabInstanceHandle>::Range  children;
};


struct WorldPrefabs
{
	WorldPrefabs()
		: instances("World_PrefabInstancesPool", 128u, 2048u * 1024u)
		, ranges("World_PrefabInstanceRangesPool")
	{
	}

	lib::PagedGenerationalPool<PrefabInstance, 8u> instances;
	EntityRanges<PrefabInstanceHandle> ranges;
};


} // spt::gf
