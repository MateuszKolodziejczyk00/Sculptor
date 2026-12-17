#include "SculptorShader.hlsli"

[[shader_params(SortDecalClustersConstants, CONSTANTS)]]

#include "GeometryRendering/Decals/DecalsClusters.hlsli"


groupshared uint gs_decals[MAX_DECALS_PER_CLUSTER];


// One group per cluster. Sorts appended sort keys (so decals are in priority order) and translates them to slots in decals buffer
[numthreads(MAX_DECALS_PER_CLUSTER, 1, 1)]
void SortDecalClustersCS(uint3 groupID : SV_GroupID, uint threadIdx : SV_GroupIndex)
{
	const uint clusterIdx = groupID.x;

	// Clusters can overflow, in that case decals that were appended last are dropped
	const uint decalsNum = min(CONSTANTS->rwClustersDecalsNum.Load(clusterIdx), MAX_DECALS_PER_CLUSTER);

	if (decalsNum == 0u)
	{
		return;
	}

	const uint clusterOffset = clusterIdx * MAX_DECALS_PER_CLUSTER;

	gs_decals[threadIdx] = threadIdx < decalsNum ? CONSTANTS->rwClustersDecals.Load(clusterOffset + threadIdx) : 0xFFFFFFFFu;

	GroupMemoryBarrierWithGroupSync();

	// Bitonic sort of the smallest power of 2 range that contains all decals. Padding is max uint, so it stays at the end
	const uint sortSize = decalsNum > 1u ? (2u << firstbithigh(decalsNum - 1u)) : 1u;

	for (uint blockSize = 2u; blockSize <= sortSize; blockSize <<= 1u)
	{
		for (uint stride = blockSize >> 1u; stride > 0u; stride >>= 1u)
		{
			const uint otherIdx = threadIdx ^ stride;
			if (otherIdx > threadIdx)
			{
				const uint value      = gs_decals[threadIdx];
				const uint otherValue = gs_decals[otherIdx];

				const bool ascending = (threadIdx & blockSize) == 0u;
				if ((value > otherValue) == ascending)
				{
					gs_decals[threadIdx] = otherValue;
					gs_decals[otherIdx]  = value;
				}
			}

			GroupMemoryBarrierWithGroupSync();
		}
	}

	if (threadIdx < decalsNum)
	{
		CONSTANTS->rwClustersDecals.Store(clusterOffset + threadIdx, gs_decals[threadIdx] & DECAL_INDEX_SLOT_MASK);
	}

	if (threadIdx == 0u)
	{
		CONSTANTS->rwClustersDecalsNum.Store(clusterIdx, decalsNum);
	}
}
