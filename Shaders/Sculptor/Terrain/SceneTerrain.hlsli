#ifndef TERRAIN_HLSLI
#define TERRAIN_HLSLI

#include "Terrain/TerrainTypes.hlsli"
#include "Utils/Sampling.hlsli"

[[shader_struct(TerrainSceneData)]]


#define TERRAIN_MESHLETS_PER_TILE 1u
#define TERRAIN_TILE_MAX_LOD 7u


#define TERRAIN_TILE_LOD_CHANGE_NORTH (1u << 0)
#define TERRAIN_TILE_LOD_CHANGE_EAST  (1u << 1)
#define TERRAIN_TILE_LOD_CHANGE_SOUTH (1u << 2)
#define TERRAIN_TILE_LOD_CHANGE_WEST  (1u << 3)

#define TERRAIN_TILE_LOD_CHANGE_NORTH_4 (1u << 4)
#define TERRAIN_TILE_LOD_CHANGE_EAST_4  (1u << 5)
#define TERRAIN_TILE_LOD_CHANGE_SOUTH_4 (1u << 6)
#define TERRAIN_TILE_LOD_CHANGE_WEST_4  (1u << 7)

#define TERRAIN_LOD_MASK        0xFF
#define TERRAIN_LOD_CHANGE_MASK 0xF


uint PackTileDrawCommand(uint tileIdx, uint tileLOD)
{
	return (tileIdx << 8u) | (tileLOD & TERRAIN_LOD_MASK);
}


void UnpackTileDrawCommand(uint tileLODAndChangeMask, out uint tileIdx, out uint tileLOD)
{
	tileIdx = tileLODAndChangeMask >> 8u;
	tileLOD = tileLODAndChangeMask & TERRAIN_LOD_MASK;
}


extension TerrainSceneData
{
	TerrainClipmapTileGPU GetTile(uint tileIdx)
	{
		return tiles.Load(tileIdx);
	}

	uint GetTileLOD(uint tileIdx)
	{
		return tilesLODs.Load(tileIdx) & TERRAIN_LOD_MASK;
	}

	uint GetTileLODAndLODChangeMask(uint tileIdx, out uint changeMask)
	{
		const uint tileLODAndChange = tilesLODs.Load(tileIdx);
		changeMask = ((tileLODAndChange >> 8u) & TERRAIN_LOD_CHANGE_MASK);
		return tileLODAndChange & TERRAIN_LOD_MASK;
	}

	float2 GetHeightMapUV(float2 locationXY)
	{
		return locationXY * heightMap.invSpanMeters + 0.5f;
	}

	float2 GetHeightSampleOffset(float2 locationXY)
	{
		return heightMap.metersPerTexel;
	}

	float GetHeight(float2 locationXY)
	{
		const float heightMapValue = heightMap.texture.SampleLevel(BindlessSamplers::LinearClampEdge(), GetHeightMapUV(locationXY), 0);
		return lerp(heightMap.minHeight, heightMap.maxHeight, heightMapValue);
	}

	float GetHeightSmooth(float2 locationXY)
	{
		const float2 uv = GetHeightMapUV(locationXY);
		const float heightMapValue = SampleTricubicBSpline(heightMap.texture, BindlessSamplers::LinearClampEdge(), uv, heightMap.res, heightMap.invRes);
		return lerp(heightMap.minHeight, heightMap.maxHeight, heightMapValue);
	}

	float2 LoadMinMaxHeightFromMap(uint2 coords)
	{
		const float2 minMax = tileHeightMinMaxMap.Load(coords);
		float2 result;
		result.x = lerp(heightMap.minHeight, heightMap.maxHeight, minMax.x);
		result.y = lerp(heightMap.minHeight, heightMap.maxHeight, minMax.y);
		return result;
	}

	float2 GetTileHeightMinMaxAtLocation(float2 locationXY)
	{
		const float2 uv = locationXY * heightMap.invSpanMeters + 0.5f;
		const uint2 coords = uint2(uv * tileHeightMinMaxMapResolution - 0.5f);
		return LoadMinMaxHeightFromMap(coords);
	}

	float2 GetTileHeightMinMax(TerrainClipmapTileGPU tile)
	{
		const uint2 halfRes = tilesRes >> 1u;
		return LoadMinMaxHeightFromMap(uint2(tile.tileCoordX, tile.tileCoordY) + halfRes);
	}

	TerrainMaterialsFactors GetMaterialsFactors(float2 locationXY)
	{
		return SampleTerrainMaterialsMap(materialsMap, locationXY);
	}

	float2 GetHeightDerivatives(float2 locationXY)
	{
		const float2 sampleOffset = GetHeightSampleOffset(locationXY);

#if 1
		const float heightPosXPosY = GetHeight(locationXY + float2(sampleOffset.x, sampleOffset.y));
		const float heightPosX     = GetHeight(locationXY + float2(sampleOffset.x, 0.f));
		const float heightPosXNegY = GetHeight(locationXY + float2(sampleOffset.x, -sampleOffset.y));
		const float heightPosY     = GetHeight(locationXY + float2(0.f, sampleOffset.y));
		const float heightNegY     = GetHeight(locationXY + float2(0.f, -sampleOffset.y));
		const float heightNegXPosY = GetHeight(locationXY + float2(-sampleOffset.x, sampleOffset.y));
		const float heightNegX     = GetHeight(locationXY + float2(-sampleOffset.x, 0.f));
		const float heightNegXNegY = GetHeight(locationXY + float2(-sampleOffset.x, -sampleOffset.y));

		const float dHeightDX = ((heightPosXNegY + 2.f * heightPosX + heightPosXPosY) - (heightNegXNegY + 2.f * heightNegX + heightNegXPosY)) / (8.f * sampleOffset.x);
		const float dHeightDY = ((heightNegXPosY + 2.f * heightPosY + heightPosXPosY) - (heightNegXNegY + 2.f * heightNegY + heightPosXNegY)) / (8.f * sampleOffset.y);

		return float2(dHeightDX, dHeightDY);
#else
		const float heightXP = GetHeight(locationXY + float2(sampleOffset.x, 0.f));
		const float heightXM = GetHeight(locationXY - float2(sampleOffset.x, 0.f));
		const float heightYP = GetHeight(locationXY + float2(0.f, sampleOffset.y));
		const float heightYM = GetHeight(locationXY - float2(0.f, sampleOffset.y));

		return float2((heightXP - heightXM) / (2.f * sampleOffset.x),
					  (heightYP - heightYM) / (2.f * sampleOffset.y));
#endif
	}

	float3 GetNormal(float2 locationXY)
	{
		const float2 heightDerivatives = GetHeightDerivatives(locationXY);
		return normalize(float3(-heightDerivatives.x, -heightDerivatives.y, 1.f));
	}

	float3 GetTangent(float2 locationXY)
	{
		const float dHeightDX = GetHeightDerivatives(locationXY).x;
		return normalize(float3(1.f, 0.f, dHeightDX));
	}

	float3 GetBitangent(float2 locationXY)
	{
		const float dHeightDY = GetHeightDerivatives(locationXY).y;
		return normalize(float3(0.f, -1.f, -dHeightDY));
	}

	void EvaluateFarLODMaterial(float2 locationXY, out float3 baseColor, out float roughness, out float metallic, out float occlusion)
	{
		const float2 uv = (locationXY - farLODMinBounds) * farLODRcpBounds;

		baseColor    = farLODBaseColor.SampleLevel(BindlessSamplers::LinearClampEdge(), uv, 0);
		float3 props = farLODProps.SampleLevel(BindlessSamplers::LinearClampEdge(), uv, 0);

		roughness = props.x;
		metallic  = props.y;
		occlusion = props.z;
	}

	float GetDisplacement(float2 locationXY)
	{
		for (int i = 4u; i < 8u; ++i)
		{
			const TerrrainMaterialCacheLOD matCacheLOD = materialCache.lods[i];
			const float2 lodUV = (locationXY - matCacheLOD.minBounds) * matCacheLOD.rcpRange;
			if (all(lodUV > matCacheLOD.rcpResolution) && all(lodUV < 1.f - matCacheLOD.rcpResolution))
			{
				const float2 uv = locationXY * matCacheLOD.rcpRange;
				return matCacheLOD.displacement.SampleLevel(BindlessSamplers::LinearRepeat(), uv, 0);
			}
		}

		return 0.f;
	}
};

typealias TerrainInterface = TerrainSceneData;

#if defined(PARAM_RenderSceneConstants)
TerrainInterface SceneTerrain()
{
	return SCENE->terrain;
}
#endif // PARAM_RenderSceneConstants

#endif // TERRAIN_HLSLI
