#include "SculptorShader.hlsli"

[[shader_params(FinalizePresampledTilesConstants, CONSTS)]]


struct CS_INPUT
{
	uint3 groupID       : SV_GroupID;
	uint3 groupThreadID : SV_GroupThreadID;
};


static const uint groupSize = 64u;

groupshared float gs_waveSums[groupSize];


[numthreads(groupSize, 1, 1)]
void FinalizePresampledTilesCS(CS_INPUT input)
{
	const uint tileIdx = input.groupID.x;

	float sum = 0.f;
	for (uint reservoirIdx = input.groupThreadID.x; reservoirIdx < PRESAMPLED_RESERVOIRS_PER_TILE; reservoirIdx += groupSize)
	{
		sum += CONSTS->tileReservoirs.Load(tileIdx * PRESAMPLED_RESERVOIRS_PER_TILE + reservoirIdx).targetIntegral;
	}

	const uint waveIdx = input.groupThreadID.x / WaveGetLaneCount();
	sum = WaveActiveSum(sum);
	if (WaveIsFirstLane())
	{
		gs_waveSums[waveIdx] = sum;
	}
	GroupMemoryBarrierWithGroupSync();

	if (input.groupThreadID.x == 0u)
	{
		float tileSum = 0.f;
		for (uint idx = 0u; idx < groupSize / WaveGetLaneCount(); ++idx)
		{
			tileSum += gs_waveSums[idx];
		}

		PresampledTileData tile = CONSTS->rwTilesData.Load(tileIdx);
		tile.targetIntegral = tileSum / PRESAMPLED_RESERVOIRS_PER_TILE;
		CONSTS->rwTilesData.Store(tileIdx, tile);
	}
}
