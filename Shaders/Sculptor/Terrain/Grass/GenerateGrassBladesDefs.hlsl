#include "SculptorShader.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]
[[shader_params(GenerateGrassBladesDefsConstants, PARAMS_GENERATE_GRASS_BLADES_DEFS_CONSTANTS)]]

// Grass type is picked at random by material weights, so bilinear weights are enough. Bicubic lookup per blade was 3/4 of the pass time
#define SPT_TERRAIN_MATERIALS_BICUBIC_SAMPLING 0

#include "Terrain/SceneTerrain.hlsli"
#include "Utils/Random.hlsli"
#include "Terrain/Grass/GrassGeometry.hlsli"
#include "Utils/Culling.hlsli"
#include "Utils/Wave.hlsli"
#include "SceneRendering/GPUScene.hlsli"
#include "Terrain/TerrainMaterial.hlsli"
#include "Terrain/TerrainHeightBasedBlending.hlsli"


#define GRASS_TILE_SIZE 4.f


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
	uint3 groupID : SV_GroupID;
	uint3 localID : SV_GroupThreadID;
};



int2 FindClump(in float2 bladeLocation)
{
	const float clumpDist = 2.f;

	const int2 nearestClumpCoord = int2(round(bladeLocation / clumpDist));

	float minDistance2 = 1e10f;
	int2 closestClumpCoord;
	for (int y = -1; y <= 1; ++y)
	{
		for (int x = -1; x <= 1; ++x)
		{
			const int2 clumpCoord = nearestClumpCoord + int2(x, y);
			const float2 clumpCenter = float2(clumpCoord) * clumpDist;

			const uint2 clumpCoord8 = uint2(clumpCoord + 256 * 256) & 255u;
			RngState rng = RngState::Create(clumpCoord8, 0u);

			const float2 offset = (float2(rng.Next(), rng.Next()) - 0.5f) * clumpDist;
			const float2 clumpLocation = clumpCenter + offset;

			const float2 bladeToClump = clumpLocation - bladeLocation;
			const float distance2 = dot(bladeToClump, bladeToClump);

			if (distance2 < minDistance2)
			{
				minDistance2         = distance2;
				closestClumpCoord    = clumpCoord;
			}
		}
	}

	return closestClumpCoord;
}


uint GetGrassTypeAtLocation(inout RngState rng, in float2 location)
{
	const TerrainInterface terrain = SceneTerrain();

	TerrainMaterialsFactors materialFactors = terrain.GetMaterialsFactors(location);
	ApplyHeightBasedWeighting(materialFactors, location);

	float random = rng.Next();
	uint materialID = 0u;
	for (uint i = 0u; i < 4u; ++i)
	{
		random -= materialFactors.materialWeights[i];
		if (random <= 0.f)
		{
			materialID = materialFactors.materialIDs[i];
			break;
		}
	}

	return terrain.materialData.matEntries.Load(materialID).grassType;
}


#define GRASS_CELL_BLADES_MAX 16u


// Blades of a 0.25 m cell in rank order: (0, 0), then the rest of even coords, then the others.
// Density changes only add or remove the highest ranks, so blades keep their places
bool GenerateBlade(in int2 cellCoord, in uint cellBladeIdx, in uint lod, out GrassBladeDef outBladeDef)
{
	outBladeDef = (GrassBladeDef)0;

	const uint level = cellBladeIdx == 0u ? 0u : (cellBladeIdx < 4u ? 1u : 2u);

	uint2 subCoord = uint2(cellBladeIdx & 1u, (cellBladeIdx >> 1u) & 1u) * 2u;
	if (level == 2u)
	{
		const uint oddGroup = cellBladeIdx >> 2u;
		subCoord += uint2(oddGroup & 1u, oddGroup >> 1u);
	}

	const int2 coord = cellCoord * 4 + int2(subCoord);

	RngState rng = RngState::Create(uint2(coord), 0u);

	const float rankMin = level == 0u ? 0.f : (level == 1u ? 1.f / 16.f : 0.25f);
	const float rankMax = level == 0u ? 1.f / 16.f : (level == 1u ? 0.25f : 1.f);
	const float rank    = lerp(rankMin, rankMax, rng.Next());

	const float jitterRange = level == 0u ? 4.f : (level == 1u ? 2.f : 1.f);

	const float2 spacing = GRASS_TILE_SIZE / 64.f;
	const float2 pos2d = (float2(coord) + (float2(rng.Next(), rng.Next()) * jitterRange)) * spacing;

	const float densityAlpha = ComputeGrassDensityAlpha(distance(VIEW->sceneView.viewLocation.xy, pos2d));
	if (rank >= densityAlpha)
	{
		return false;
	}

	const uint grassType = GetGrassTypeAtLocation(rng, pos2d);
	if (grassType == IDX_NONE_8)
	{
		return false;
	}

	const int2 clumpCoord = FindClump(pos2d);
	const uint2 clumpCoord8 = uint2(clumpCoord + 256 * 256) & 255u;

	const uint lodFlag = (lod == 0u) ? GRASS_BLADE_FLAGS_NONE : GRASS_BLADE_FLAGS_LOD_1;

	outBladeDef.location    = pos2d;
	outBladeDef.flags       = uint16_t(lodFlag | (uint(rank * GRASS_BLADE_RANK_MAX) << 1u));
	outBladeDef.clumpCoords = uint16_t(clumpCoord8.x | (clumpCoord8.y << 8u));

	return true;
}


[numthreads(16, 16, 1)]
void GenerateGrassBladesDefsCS(CS_INPUT input)
{
	const int2 tileCoord = PARAMS_GENERATE_GRASS_BLADES_DEFS_CONSTANTS->originTile + input.groupID.xy;

	const float inflate = 2.f;

	const float2 tileMin = float2(tileCoord) * GRASS_TILE_SIZE - inflate;
	const float2 tileMax = tileMin + GRASS_TILE_SIZE + inflate;
	const float2 tileCenter = (tileMin + tileMax) * 0.5f;
	const float2 tileMinMaxHeight = SceneTerrain().GetTileHeightMinMaxAtLocation(tileCenter);
	const float averageZ = (tileMinMaxHeight.x + tileMinMaxHeight.y) * 0.5f;
	const float radius = length(float3(GRASS_TILE_SIZE, GRASS_TILE_SIZE, (tileMinMaxHeight.y - tileMinMaxHeight.x) * 0.5f) + inflate);
	const bool isTileVisible = IsSphereInFrustum(VIEW->cullingData.cullingPlanes, float3(tileCenter, averageZ), radius);

	if (!isTileVisible)
	{
		return;
	}

	const float2 tileToView = (float2(tileCoord) + 0.5f) * GRASS_TILE_SIZE - VIEW->sceneView.viewLocation.xy;
	const float tileDistance = WaveReadLaneFirst(length(tileToView));

	const uint lod = tileDistance < GRASS_LOD0_DISTANCE ? 0u : 1u;

	const float tileRadius = GRASS_TILE_SIZE * 0.71f;
	const float tileMaxDensityAlpha = ComputeGrassDensityAlpha(max(tileDistance - tileRadius, 0.01f));

	const uint cellBladesNum = tileMaxDensityAlpha > 0.25f ? GRASS_CELL_BLADES_MAX : (tileMaxDensityAlpha > 1.f / 16.f ? 4u : 1u);

	const int2 cellCoord = tileCoord * 16 + int2(input.localID.xy);

	GrassBladeDef bladeDefs[GRASS_CELL_BLADES_MAX];
	uint bladesNum = 0u;

	for (uint cellBladeIdx = 0u; cellBladeIdx < cellBladesNum; ++cellBladeIdx)
	{
		GrassBladeDef bladeDef;
		if (GenerateBlade(cellCoord, cellBladeIdx, lod, OUT bladeDef))
		{
			bladeDefs[bladesNum++] = bladeDef;
		}
	}

	const uint waveBladesNum = WaveActiveSum(bladesNum);
	const uint waveOffset    = WavePrefixSum(bladesNum);

	uint offset = 0u;
	if (WaveIsFirstLane())
	{
		offset = PARAMS_GENERATE_GRASS_BLADES_DEFS_CONSTANTS->rwBladesNumLODs[lod].AtomicAdd(0u, waveBladesNum);
	}
	offset = WaveReadLaneFirst(offset) + waveOffset;

	for (uint bladeIdx = 0u; bladeIdx < bladesNum; ++bladeIdx)
	{
		PARAMS_GENERATE_GRASS_BLADES_DEFS_CONSTANTS->rwBladeDefsLODs[lod].Store(offset + bladeIdx, bladeDefs[bladeIdx]);
	}
}
