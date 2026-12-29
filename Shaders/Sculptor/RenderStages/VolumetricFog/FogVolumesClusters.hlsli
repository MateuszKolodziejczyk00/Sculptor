#ifndef FOG_VOLUMES_CLUSTERS_HLSLI
#define FOG_VOLUMES_CLUSTERS_HLSLI

// Must match fog_volumes_clusters::tileSize (in froxels)
#define FOG_VOLUMES_CLUSTER_TILE_SIZE 8

// Must match fog_volumes_clusters::slicesPerCluster (in froxel slices)
#define FOG_VOLUMES_CLUSTER_SLICES 4

// Must match fog_volumes_clusters::maxVolumesPerCluster
#define MAX_FOG_VOLUMES_PER_CLUSTER 32

// Must match RenderSceneFogVolumes::s_indexSlotBits
#define FOG_VOLUME_INDEX_SLOT_BITS 16
#define FOG_VOLUME_INDEX_SLOT_MASK ((1u << FOG_VOLUME_INDEX_SLOT_BITS) - 1u)

// Must match RenderSceneFogVolumes::s_invalidSortKey
#define FOG_VOLUME_INVALID_SORT_KEY 0xFFFFFFFFu


uint GetFogVolumesClusterIdx(in uint3 froxel, in uint2 clustersTilesNum)
{
	const uint3 cluster = froxel / uint3(FOG_VOLUMES_CLUSTER_TILE_SIZE, FOG_VOLUMES_CLUSTER_TILE_SIZE, FOG_VOLUMES_CLUSTER_SLICES);
	return (cluster.z * clustersTilesNum.y + cluster.y) * clustersTilesNum.x + cluster.x;
}

#endif // FOG_VOLUMES_CLUSTERS_HLSLI
