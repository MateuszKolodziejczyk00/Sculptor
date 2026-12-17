#ifndef DECALS_CLUSTERS_HLSLI
#define DECALS_CLUSTERS_HLSLI

#include "Utils/SceneViewUtils.hlsli"
#include "Utils/Culling.hlsli"
#include "Utils/NearestDepth.hlsli"

// Logarithmic slices close to the near plane would be tiny
#define DECAL_CLUSTERS_FIRST_SLICE_DEPTH 2.f

// Must match decals_constants::clusterSlicesNum
#define DECAL_CLUSTERS_SLICES_NUM 32

// Must match decals_constants::maxDecalsPerCluster
#define MAX_DECALS_PER_CLUSTER 256

// Must match RenderSceneDecals::s_indexSlotBits
#define DECAL_INDEX_SLOT_BITS 17
#define DECAL_INDEX_SLOT_MASK ((1u << DECAL_INDEX_SLOT_BITS) - 1u)

// Must match RenderSceneDecals::s_invalidSortKey
#define DECAL_INVALID_SORT_KEY 0xFFFFFFFFu

// Must match decals_constants::clusterTileSize
#define DECAL_CLUSTERS_TILE_SIZE 256

// Must match decals_constants::clusterFineTileSize
#define DECAL_CLUSTERS_FINE_TILE_SIZE 32

#define DECAL_FINE_CLUSTER_MASK_WORDS_NUM (MAX_DECALS_PER_CLUSTER / 32)


uint GetDecalClusterSliceIdx(in float linearDepth, in uint slicesNum, in float maxDistance)
{
	if (linearDepth < DECAL_CLUSTERS_FIRST_SLICE_DEPTH)
	{
		return 0u;
	}

	const float slice = log(linearDepth / DECAL_CLUSTERS_FIRST_SLICE_DEPTH) / log(maxDistance / DECAL_CLUSTERS_FIRST_SLICE_DEPTH) * float(slicesNum - 1u);
	return min(1u + uint(slice), slicesNum - 1u);
}


uint GetDecalClusterIdx(in uint2 tile, in uint sliceIdx, in uint2 tilesNum)
{
	return (sliceIdx * tilesNum.y + tile.y) * tilesNum.x + tile.x;
}


float2 GetDecalClusterSliceDepthRange(in uint sliceIdx, in uint slicesNum, in float maxDistance)
{
	const float depthRatio = maxDistance / DECAL_CLUSTERS_FIRST_SLICE_DEPTH;
	const float sliceNear  = sliceIdx == 0u ? 0.f : DECAL_CLUSTERS_FIRST_SLICE_DEPTH * pow(depthRatio, float(sliceIdx - 1u) / float(slicesNum - 1u));
	const float sliceFar   = DECAL_CLUSTERS_FIRST_SLICE_DEPTH * pow(depthRatio, float(sliceIdx) / float(slicesNum - 1u));
	return float2(sliceNear, sliceFar);
}


float4 GetDecalTileUV(in uint2 tile, in uint tileSize, in float2 invRenderingRes)
{
	const float2 uvMin = tile * tileSize * invRenderingRes;
	const float2 uvMax = min((tile + 1u) * tileSize * invRenderingRes, 1.f);
	return float4(uvMin, uvMax);
}


float2 LoadDecalTileDepthRange(in SRVTexture2D<float> nearestDepthMips, in SRVTexture2D<float> hiZ, in float2 hiZRes, in uint2 tile, in uint tileSize, in float4 tileUV, in SceneViewData sceneView)
{
	const float nearestDepth = LoadTileNearestDepth(nearestDepthMips, tile, tileSize);
	if (nearestDepth == 0.f)
	{
		return float2(1.f, 0.f);
	}

	const float furthestDepth = SampleHiZFurthestDepth(hiZ, BindlessSamplers::LinearMinClampEdge(), hiZRes, tileUV);
	return float2(ComputeLinearDepth(nearestDepth, sceneView), furthestDepth > 0.f ? ComputeLinearDepth(furthestDepth, sceneView) : FLOAT_MAX);
}


bool ComputeDecalClusterBounds(in float4 tileUV, in float2 tileDepthRange, in float2 sliceDepthRange, in SceneViewData sceneView, out float3 boundsMinVS, out float3 boundsMaxVS)
{
	boundsMinVS = FLOAT_MAX;
	boundsMaxVS = -FLOAT_MAX;

	const float nearDepth = max(tileDepthRange.x, sliceDepthRange.x * 0.999f);
	const float farDepth  = min(tileDepthRange.y, sliceDepthRange.y * 1.001f);

	if (nearDepth > farDepth)
	{
		return false;
	}

	for (uint cornerIdx = 0u; cornerIdx < 4u; ++cornerIdx)
	{
		const float2 uv = float2((cornerIdx & 1u) ? tileUV.z : tileUV.x, (cornerIdx & 2u) ? tileUV.w : tileUV.y);
		const float3 pointVS = NDCToViewSpace(float3(uv * 2.f - 1.f, 1.f), sceneView);
		const float3 ray     = pointVS / pointVS.x;

		boundsMinVS = min(boundsMinVS, min(ray * nearDepth, ray * farDepth));
		boundsMaxVS = max(boundsMaxVS, max(ray * nearDepth, ray * farDepth));
	}

	const float margin = boundsMaxVS.x * 0.001f;
	boundsMinVS -= margin;
	boundsMaxVS += margin;

	return true;
}


struct DecalBoxVS
{
	float3 center;
	float3 halfAxes[3];
};


DecalBoxVS GetDecalBoxVS(in float4x4 decalToWorld, in float4x4 viewMatrix)
{
	// Decal box is [-1, 1]^3 in local space
	const float3 center = float3(decalToWorld[0][3], decalToWorld[1][3], decalToWorld[2][3]);
	const float3 axisX  = float3(decalToWorld[0][0], decalToWorld[1][0], decalToWorld[2][0]);
	const float3 axisY  = float3(decalToWorld[0][1], decalToWorld[1][1], decalToWorld[2][1]);
	const float3 axisZ  = float3(decalToWorld[0][2], decalToWorld[1][2], decalToWorld[2][2]);

	DecalBoxVS box;
	box.center  = mul(viewMatrix, float4(center, 1.f)).xyz;
	box.halfAxes[0] = mul((float3x3)viewMatrix, axisX);
	box.halfAxes[1] = mul((float3x3)viewMatrix, axisY);
	box.halfAxes[2] = mul((float3x3)viewMatrix, axisZ);
	return box;
}


// Separating axis theorem for box vs AABB intersection
bool IsDecalBoxOverlappingAABB(in DecalBoxVS box, in float3 aabbMinVS, in float3 aabbMaxVS)
{
	const float3 aabbCenter = (aabbMaxVS + aabbMinVS) * 0.5f;
	const float3 aabbExtent = (aabbMaxVS - aabbMinVS) * 0.5f;

	const float3 offset = box.center - aabbCenter;

	const float3 boxExtent = abs(box.halfAxes[0]) + abs(box.halfAxes[1]) + abs(box.halfAxes[2]);
	if (any(abs(offset) > aabbExtent + boxExtent))
	{
		return false;
	}

	// Axes are not normalized, so projections are scaled by axis length
	[unroll]
	for (uint axisIdx = 0u; axisIdx < 3u; ++axisIdx)
	{
		const float3 axis = box.halfAxes[axisIdx];
		if (abs(dot(offset, axis)) > dot(axis, axis) + dot(aabbExtent, abs(axis)))
		{
			return false;
		}
	}

	return true;
}

#endif // DECALS_CLUSTERS_HLSLI
