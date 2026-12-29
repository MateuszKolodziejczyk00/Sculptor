#include "SculptorShader.hlsli"

[[shader_params(GPURenderView, VIEW)]]
[[shader_params(AssignDecalsToClustersConstants, CONSTANTS)]]

#include "GeometryRendering/Decals/DecalsClusters.hlsli"


// One thread per slot of decals buffer. Visible decal appends its sort key to lists of all clusters it overlaps
[numthreads(64, 1, 1)]
void AssignDecalsToClustersCS(uint3 globalID : SV_DispatchThreadID)
{
	const uint slotIdx = globalID.x;

	if (slotIdx >= CONSTANTS->slotsNum)
	{
		return;
	}

	const GPUDecal decal = CONSTANTS->decals.Load(slotIdx);

	if (decal.sortKey == DECAL_INVALID_SORT_KEY)
	{
		return;
	}

	const float4x4 decalToWorld = decal.decalToWorld;

	const OrientedBoxVS box = GetOrientedBoxVS(decalToWorld, VIEW->sceneView.viewMatrix);
	const float radius = sqrt(dot(box.halfAxes[0], box.halfAxes[0]) + dot(box.halfAxes[1], box.halfAxes[1]) + dot(box.halfAxes[2], box.halfAxes[2]));

	const float3 centerWS = float3(decalToWorld[0][3], decalToWorld[1][3], decalToWorld[2][3]);
	if (box.center.x - radius >= CONSTANTS->maxDistance || !IsSphereInFrustum(VIEW->cullingData.cullingPlanes, centerWS, radius))
	{
		return;
	}

	float2 uvMin    = 1.f;
	float2 uvMax    = 0.f;
	float  minDepth = FLOAT_MAX;
	float  maxDepth = 0.f;

	for (uint cornerIdx = 0u; cornerIdx < 8u; ++cornerIdx)
	{
		const float3 cornerVS = box.center
							  + ((cornerIdx & 1u) ? box.halfAxes[0] : -box.halfAxes[0])
							  + ((cornerIdx & 2u) ? box.halfAxes[1] : -box.halfAxes[1])
							  + ((cornerIdx & 4u) ? box.halfAxes[2] : -box.halfAxes[2]);

		minDepth = min(minDepth, cornerVS.x);
		maxDepth = max(maxDepth, cornerVS.x);

		const float2 uv = ViewSpaceToNDC(cornerVS, VIEW->sceneView).xy * 0.5f + 0.5f;
		uvMin = min(uvMin, uv);
		uvMax = max(uvMax, uv);
	}

	const float near = GetNearPlane(VIEW->sceneView);
	const float4 uvBounds = minDepth > near ? float4(uvMin, uvMax) : float4(0.f, 0.f, 1.f, 1.f);

	const uint2 tilesNum = CONSTANTS->clustersTilesNum;
	const uint2 tileMin  = uint2(clamp(uvBounds.xy * CONSTANTS->renderingRes / DECAL_CLUSTERS_TILE_SIZE, 0.f, float2(tilesNum - 1u)));
	const uint2 tileMax  = uint2(clamp(uvBounds.zw * CONSTANTS->renderingRes / DECAL_CLUSTERS_TILE_SIZE, 0.f, float2(tilesNum - 1u)));

	const uint slicesNum = CONSTANTS->clusterSlicesNum;
	// Slices of surface points are computed from depth buffer, so range is extended to cover precision differences
	const uint sliceMin  = GetDecalClusterSliceIdx(max(minDepth * 0.999f, 0.f), slicesNum, CONSTANTS->maxDistance);
	const uint sliceMax  = GetDecalClusterSliceIdx(min(maxDepth * 1.001f, CONSTANTS->maxDistance), slicesNum, CONSTANTS->maxDistance);

	for (uint tileY = tileMin.y; tileY <= tileMax.y; ++tileY)
	{
		for (uint tileX = tileMin.x; tileX <= tileMax.x; ++tileX)
		{
			const uint2  tile           = uint2(tileX, tileY);
			const float4 tileUV         = GetDecalTileUV(tile, DECAL_CLUSTERS_TILE_SIZE, CONSTANTS->invRenderingRes);
			const float2 tileDepthRange = LoadDecalTileDepthRange(CONSTANTS->nearestDepthMips, CONSTANTS->hiZ, CONSTANTS->hiZRes, tile, DECAL_CLUSTERS_TILE_SIZE, tileUV, VIEW->sceneView);

			for (uint sliceIdx = sliceMin; sliceIdx <= sliceMax; ++sliceIdx)
			{
				const float2 sliceDepthRange = GetDecalClusterSliceDepthRange(sliceIdx, slicesNum, CONSTANTS->maxDistance);

				float3 boundsMinVS;
				float3 boundsMaxVS;
				if (!ComputeDecalClusterBounds(tileUV, tileDepthRange, sliceDepthRange, VIEW->sceneView, OUT boundsMinVS, OUT boundsMaxVS))
				{
					continue;
				}

				if (!IsOrientedBoxOverlappingAABB(box, boundsMinVS, boundsMaxVS))
				{
					continue;
				}

				const uint clusterIdx        = GetDecalClusterIdx(tile, sliceIdx, tilesNum);
				const uint decalIdxInCluster = CONSTANTS->rwClustersDecalsNum.AtomicAdd(clusterIdx, 1u);
				if (decalIdxInCluster < MAX_DECALS_PER_CLUSTER)
				{
					CONSTANTS->rwClustersDecals.Store(clusterIdx * MAX_DECALS_PER_CLUSTER + decalIdxInCluster, decal.sortKey);
				}
			}
		}
	}
}
