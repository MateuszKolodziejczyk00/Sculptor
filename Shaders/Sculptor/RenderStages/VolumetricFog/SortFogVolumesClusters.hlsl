#include "SculptorShader.hlsli"

[[shader_params(SortFogVolumesClustersConstants, CONSTS)]]

#include "RenderStages/VolumetricFog/FogVolumesClusters.hlsli"


groupshared uint gs_volumes[MAX_FOG_VOLUMES_PER_CLUSTER];


// One group per cluster. Sorts appended sort keys (so volumes are applied in priority order) and translates them to slots in fog volumes buffer
[numthreads(MAX_FOG_VOLUMES_PER_CLUSTER, 1, 1)]
void SortFogVolumesClustersCS(uint3 groupID : SV_GroupID, uint threadIdx : SV_GroupIndex)
{
	const uint clusterIdx = groupID.x;

	// Clusters can overflow, in that case volumes that were appended last are dropped
	const uint volumesNum = min(CONSTS->rwClustersVolumesNum.Load(clusterIdx), MAX_FOG_VOLUMES_PER_CLUSTER);

	if (volumesNum == 0u)
	{
		return;
	}

	const uint clusterOffset = clusterIdx * MAX_FOG_VOLUMES_PER_CLUSTER;

	gs_volumes[threadIdx] = threadIdx < volumesNum ? CONSTS->rwClustersVolumes.Load(clusterOffset + threadIdx) : FOG_VOLUME_INVALID_SORT_KEY;

	GroupMemoryBarrierWithGroupSync();

	// Bitonic sort of the smallest power of 2 range that contains all volumes. Padding is max uint, so it stays at the end
	const uint sortSize = volumesNum > 1u ? (2u << firstbithigh(volumesNum - 1u)) : 1u;

	for (uint blockSize = 2u; blockSize <= sortSize; blockSize <<= 1u)
	{
		for (uint stride = blockSize >> 1u; stride > 0u; stride >>= 1u)
		{
			const uint otherIdx = threadIdx ^ stride;
			if (otherIdx > threadIdx)
			{
				const uint value      = gs_volumes[threadIdx];
				const uint otherValue = gs_volumes[otherIdx];

				const bool ascending = (threadIdx & blockSize) == 0u;
				if ((value > otherValue) == ascending)
				{
					gs_volumes[threadIdx] = otherValue;
					gs_volumes[otherIdx]  = value;
				}
			}

			GroupMemoryBarrierWithGroupSync();
		}
	}

	if (threadIdx < volumesNum)
	{
		CONSTS->rwClustersVolumes.Store(clusterOffset + threadIdx, gs_volumes[threadIdx] & FOG_VOLUME_INDEX_SLOT_MASK);
	}

	if (threadIdx == 0u)
	{
		CONSTS->rwClustersVolumesNum.Store(clusterIdx, volumesNum);
	}
}
