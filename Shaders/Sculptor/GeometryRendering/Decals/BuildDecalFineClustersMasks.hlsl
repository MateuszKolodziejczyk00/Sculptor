#include "SculptorShader.hlsli"

[[shader_params(GPURenderView, VIEW)]]
[[shader_params(BuildDecalFineClustersMasksConstants, CONSTANTS)]]

#include "GeometryRendering/Decals/DecalsClusters.hlsli"


// One group per cluster and one thread per decal of the cluster. Bit of a decal in fine cluster mask is set if decal overlaps surfaces of the fine cluster
[numthreads(MAX_DECALS_PER_CLUSTER, 1, 1)]
void BuildDecalFineClustersMasksCS(uint3 groupID : SV_GroupID, uint threadIdx : SV_GroupIndex)
{
	const uint clusterIdx = groupID.x;
	const uint decalsNum  = CONSTANTS->clustersDecalsNum.Load(clusterIdx);

	const uint laneCount = WaveGetLaneCount();
	const uint waveIdx   = threadIdx / laneCount;

	// Mask words of decals after decals num are never read
	if (waveIdx * laneCount >= decalsNum)
	{
		return;
	}

	const uint2 tilesNum = CONSTANTS->clustersTilesNum;
	const uint2 tile     = uint2(clusterIdx % tilesNum.x, (clusterIdx / tilesNum.x) % tilesNum.y);
	const uint  sliceIdx = clusterIdx / (tilesNum.x * tilesNum.y);

	const bool isValidDecal = threadIdx < decalsNum;

	OrientedBoxVS box;
	if (isValidDecal)
	{
		const uint decalIdx = CONSTANTS->clustersDecals.Load(clusterIdx * MAX_DECALS_PER_CLUSTER + threadIdx);
		box = GetOrientedBoxVS(CONSTANTS->decals.Load(decalIdx).decalToWorld, VIEW->sceneView.viewMatrix);
	}

	const float2 sliceDepthRange = GetDecalClusterSliceDepthRange(sliceIdx, CONSTANTS->clusterSlicesNum, CONSTANTS->maxDistance);

	const uint  fineTilesPerTile = DECAL_CLUSTERS_TILE_SIZE / DECAL_CLUSTERS_FINE_TILE_SIZE;
	const uint2 fineTilesNum     = CONSTANTS->fineClustersTilesNum;
	const uint2 fineTileMin      = tile * fineTilesPerTile;
	const uint2 fineTileMax      = min(fineTileMin + fineTilesPerTile, fineTilesNum);

	for (uint fineTileY = fineTileMin.y; fineTileY < fineTileMax.y; ++fineTileY)
	{
		for (uint fineTileX = fineTileMin.x; fineTileX < fineTileMax.x; ++fineTileX)
		{
			const uint2  fineTile           = uint2(fineTileX, fineTileY);
			const float4 fineTileUV         = GetDecalTileUV(fineTile, DECAL_CLUSTERS_FINE_TILE_SIZE, CONSTANTS->invRenderingRes);
			const float2 fineTileDepthRange = LoadDecalTileDepthRange(CONSTANTS->nearestDepthMips, CONSTANTS->hiZ, CONSTANTS->hiZRes, fineTile, DECAL_CLUSTERS_FINE_TILE_SIZE, fineTileUV, VIEW->sceneView);

			// Fine clusters without surfaces are never read
			float3 boundsMinVS;
			float3 boundsMaxVS;
			if (!ComputeDecalClusterBounds(fineTileUV, fineTileDepthRange, sliceDepthRange, VIEW->sceneView, OUT boundsMinVS, OUT boundsMaxVS))
			{
				continue;
			}

			const uint fineClusterIdx = GetDecalClusterIdx(fineTile, sliceIdx, fineTilesNum);

			const bool overlaps = isValidDecal && IsOrientedBoxOverlappingAABB(box, boundsMinVS, boundsMaxVS);

			const uint4 ballot = WaveActiveBallot(overlaps);

			if (WaveIsFirstLane())
			{
				[unroll]
				for (uint ballotWordIdx = 0u; ballotWordIdx < laneCount / 32u; ++ballotWordIdx)
				{
					const uint maskWordIdx = waveIdx * (laneCount / 32u) + ballotWordIdx;
					CONSTANTS->rwFineClustersMasks.Store(fineClusterIdx * DECAL_FINE_CLUSTER_MASK_WORDS_NUM + maskWordIdx, ballot[ballotWordIdx]);
				}
			}
		}
	}
}
