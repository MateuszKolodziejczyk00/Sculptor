#include "SculptorShader.hlsli"

[[shader_params(GPURenderView, VIEW)]]
[[shader_params(VolumetricFogConstants, FOG)]]
[[shader_struct(GPUFogVolume)]]
[[shader_params(AssignFogVolumesToClustersConstants, CONSTS)]]

#include "RenderStages/VolumetricFog/VolumetricFog.hlsli"
#include "RenderStages/VolumetricFog/FogVolumesClusters.hlsli"


#define ASSIGN_GROUP_SIZE 64


float4x4 GetFogVolumeBoxToWorld(in GPUFogVolume volume)
{
	const float3x3 worldToVolumeRotation = (float3x3)volume.worldToVolume;
	const float3   worldToVolumeOffset   = float3(volume.worldToVolume[0][3], volume.worldToVolume[1][3], volume.worldToVolume[2][3]);

	const float3   centerWS   = -mul(worldToVolumeOffset, worldToVolumeRotation);
	const float3x3 halfAxesWS = transpose(float3x3(worldToVolumeRotation[0] * volume.halfExtents.x,
												   worldToVolumeRotation[1] * volume.halfExtents.y,
												   worldToVolumeRotation[2] * volume.halfExtents.z));

	return float4x4(float4(halfAxesWS[0], centerWS.x),
					float4(halfAxesWS[1], centerWS.y),
					float4(halfAxesWS[2], centerWS.z),
					float4(0.f, 0.f, 0.f, 1.f));
}


// Froxel z samples depths in slices [z - 1, z + 1) (depth jitter and the shift by one slice in front of geometry)
void ComputeClusterBounds(in uint2 tile, in uint sliceIdx, out float3 boundsMinVS, out float3 boundsMaxVS)
{
	const float2 tileUVSize = FOG_VOLUMES_CLUSTER_TILE_SIZE * FOG->fogGridInvRes.xy;
	const float4 tileUV     = float4(tile * tileUVSize, min((tile + 1u) * tileUVSize, 1.f));

	const float nearDepth = ComputeFogFroxelLinearDepth((float(sliceIdx * FOG_VOLUMES_CLUSTER_SLICES) - 1.f) * FOG->fogGridInvRes.z, FOG->fogNearPlane, FOG->fogFarPlane) * 0.999f;
	const float farDepth  = ComputeFogFroxelLinearDepth(float((sliceIdx + 1u) * FOG_VOLUMES_CLUSTER_SLICES) * FOG->fogGridInvRes.z, FOG->fogNearPlane, FOG->fogFarPlane) * 1.001f;

	boundsMinVS = FLOAT_MAX;
	boundsMaxVS = -FLOAT_MAX;

	for (uint cornerIdx = 0u; cornerIdx < 4u; ++cornerIdx)
	{
		const float2 uv      = float2((cornerIdx & 1u) ? tileUV.z : tileUV.x, (cornerIdx & 2u) ? tileUV.w : tileUV.y);
		const float3 pointVS = NDCToViewSpaceNoJitter(float3(uv * 2.f - 1.f, 1.f), VIEW->sceneView);
		const float3 rayVS   = pointVS / pointVS.x;

		boundsMinVS = min(boundsMinVS, min(rayVS * nearDepth, rayVS * farDepth));
		boundsMaxVS = max(boundsMaxVS, max(rayVS * nearDepth, rayVS * farDepth));
	}

	const float margin = boundsMaxVS.x * 0.001f;
	boundsMinVS -= margin;
	boundsMaxVS += margin;
}


// One group per slot of fog volumes buffer, its threads split the clusters in the volume's bounds (a volume near the camera covers thousands).
// Visible volume appends its sort key to lists of all clusters it overlaps
[numthreads(ASSIGN_GROUP_SIZE, 1, 1)]
void AssignFogVolumesToClustersCS(uint3 groupID : SV_GroupID, uint threadIdx : SV_GroupIndex)
{
	const uint slotIdx = groupID.x;

	const GPUFogVolume volume = CONSTS->fogVolumes.Load(slotIdx);

	if (volume.sortKey == FOG_VOLUME_INVALID_SORT_KEY)
	{
		return;
	}

	const float4x4 boxToWorld = GetFogVolumeBoxToWorld(volume);

	const OrientedBoxVS box = GetOrientedBoxVS(boxToWorld, VIEW->sceneView.viewMatrix);
	const float radius = sqrt(dot(box.halfAxes[0], box.halfAxes[0]) + dot(box.halfAxes[1], box.halfAxes[1]) + dot(box.halfAxes[2], box.halfAxes[2]));

	const float3 centerWS = float3(boxToWorld[0][3], boxToWorld[1][3], boxToWorld[2][3]);
	if (!IsSphereInFrustum(VIEW->cullingData.cullingPlanes, centerWS, radius))
	{
		return;
	}

	float2 uvMin    = 1.f;
	float2 uvMax    = 0.f;
	float  minDepth = FLOAT_MAX;
	float  maxDepth = -FLOAT_MAX;

	for (uint cornerIdx = 0u; cornerIdx < 8u; ++cornerIdx)
	{
		const float3 cornerVS = box.center
							  + ((cornerIdx & 1u) ? box.halfAxes[0] : -box.halfAxes[0])
							  + ((cornerIdx & 2u) ? box.halfAxes[1] : -box.halfAxes[1])
							  + ((cornerIdx & 4u) ? box.halfAxes[2] : -box.halfAxes[2]);

		minDepth = min(minDepth, cornerVS.x);
		maxDepth = max(maxDepth, cornerVS.x);

		const float2 uv = ViewSpaceToNDCNoJitter(cornerVS, VIEW->sceneView).xy * 0.5f + 0.5f;
		uvMin = min(uvMin, uv);
		uvMax = max(uvMax, uv);
	}

	const float zRes = float(FOG->fogGridRes.z);

	const float minSampleDepth = ComputeFogFroxelLinearDepth(-FOG->fogGridInvRes.z, FOG->fogNearPlane, FOG->fogFarPlane);
	if (maxDepth * 1.001f < minSampleDepth)
	{
		return;
	}

	// Cluster k covers froxel w in [k * SLICES - 1, (k + 1) * SLICES)
	const float wMin = ComputeFogFroxelUVW(0.f, max(minDepth * 0.999f, minSampleDepth), FOG->fogNearPlane, FOG->fogFarPlane).z * zRes;
	const float wMax = ComputeFogFroxelUVW(0.f, maxDepth * 1.001f, FOG->fogNearPlane, FOG->fogFarPlane).z * zRes;
	if (wMin > zRes)
	{
		return;
	}

	const uint slicesNum = FOG->fogGridRes.z / FOG_VOLUMES_CLUSTER_SLICES;
	const uint sliceMin  = uint(max(wMin - 1.f, 0.f) / FOG_VOLUMES_CLUSTER_SLICES);
	const uint sliceMax  = min(uint((wMax + 1.f) / FOG_VOLUMES_CLUSTER_SLICES), slicesNum - 1u);

	const float near = GetNearPlane(VIEW->sceneView);
	const float4 uvBounds = minDepth > near ? float4(uvMin, uvMax) : float4(0.f, 0.f, 1.f, 1.f);

	const uint2  tilesNum = CONSTS->clustersTilesNum;
	const float2 uvToTile = float2(FOG->fogGridRes.xy) / FOG_VOLUMES_CLUSTER_TILE_SIZE;
	const uint2  tileMin  = uint2(clamp(uvBounds.xy * uvToTile, 0.f, float2(tilesNum - 1u)));
	const uint2  tileMax  = uint2(clamp(uvBounds.zw * uvToTile, 0.f, float2(tilesNum - 1u)));

	const uint2 rangeTilesNum    = tileMax - tileMin + 1u;
	const uint  rangeClustersNum = rangeTilesNum.x * rangeTilesNum.y * (sliceMax - sliceMin + 1u);

	for (uint rangeIdx = threadIdx; rangeIdx < rangeClustersNum; rangeIdx += ASSIGN_GROUP_SIZE)
	{
		const uint  rangeTileIdx = rangeIdx % (rangeTilesNum.x * rangeTilesNum.y);
		const uint2 tile         = tileMin + uint2(rangeTileIdx % rangeTilesNum.x, rangeTileIdx / rangeTilesNum.x);
		const uint  sliceIdx     = sliceMin + rangeIdx / (rangeTilesNum.x * rangeTilesNum.y);

		float3 boundsMinVS;
		float3 boundsMaxVS;
		ComputeClusterBounds(tile, sliceIdx, OUT boundsMinVS, OUT boundsMaxVS);

		if (!IsOrientedBoxOverlappingAABB(box, boundsMinVS, boundsMaxVS))
		{
			continue;
		}

		const uint clusterIdx         = (sliceIdx * tilesNum.y + tile.y) * tilesNum.x + tile.x;
		const uint volumeIdxInCluster = CONSTS->rwClustersVolumesNum.AtomicAdd(clusterIdx, 1u);
		if (volumeIdxInCluster < MAX_FOG_VOLUMES_PER_CLUSTER)
		{
			CONSTS->rwClustersVolumes.Store(clusterIdx * MAX_FOG_VOLUMES_PER_CLUSTER + volumeIdxInCluster, volume.sortKey);
		}
	}
}
