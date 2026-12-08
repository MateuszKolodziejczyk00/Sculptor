#include "SculptorShader.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]

[[shader_params(DIBoilingFilterConstants, CONSTS)]]

#include "SceneRendering/GPUScene.hlsli"
#include "RayTracing/RTScene.hlsli"
#include "Lights/StochasticDI/StochasticDI.hlsli"


struct CS_INPUT
{
	uint3 globalID      : SV_DispatchThreadID;
	uint3 groupThreadID : SV_GroupThreadID;
};


static const uint threadsNum = BOILING_FILTER_GROUP_SIZE * BOILING_FILTER_GROUP_SIZE;

groupshared float gs_waveSums[threadsNum];
groupshared uint  gs_waveCounts[threadsNum];


// Must be called by all threads of the group
float ComputeGroupNonZeroMean(in float value, in uint threadIdx)
{
	const float waveSum   = WaveActiveSum(value);
	const uint  waveCount = WaveActiveCountBits(value > 0.f);
	if (WaveIsFirstLane())
	{
		gs_waveSums[threadIdx / WaveGetLaneCount()]   = waveSum;
		gs_waveCounts[threadIdx / WaveGetLaneCount()] = waveCount;
	}
	GroupMemoryBarrierWithGroupSync();

	float sum   = 0.f;
	uint  count = 0u;
	for (uint waveIdx = 0u; waveIdx < threadsNum / WaveGetLaneCount(); ++waveIdx)
	{
		sum   += gs_waveSums[waveIdx];
		count += gs_waveCounts[waveIdx];
	}
	GroupMemoryBarrierWithGroupSync();

	return count > 0u ? sum / count : 0.f;
}


[numthreads(BOILING_FILTER_GROUP_SIZE, BOILING_FILTER_GROUP_SIZE, 1)]
void DIBoilingFilterCS(CS_INPUT input)
{
	const uint2 reservoirCoords = input.globalID.xy;
	const uint  threadIdx       = input.groupThreadID.y * BOILING_FILTER_GROUP_SIZE + input.groupThreadID.x;

	uint  reservoirIdx = 0u;
	float contribution = 0.f;

	if (all(reservoirCoords < CONSTS->reservoirsGridRes))
	{
		reservoirIdx = GetScreenReservoirIdx(reservoirCoords, CONSTS->reservoirsResolution);
		contribution = CONSTS->contributions.Load(reservoirIdx);
	}

	const float thresholdMultiplier = VIEW->settings.stochasticDI.boilingFilterThreshold;

	// Second mean is winsorized with the first one, so a few boiling reservoirs can't raise the threshold that is meant to catch them
	const float mean       = ComputeGroupNonZeroMean(contribution, threadIdx);
	const float robustMean = ComputeGroupNonZeroMean(min(contribution, mean * thresholdMultiplier), threadIdx);
	const float threshold  = robustMean * thresholdMultiplier;

	if (contribution > threshold)
	{
		DIPackedReservoir packedReservoir = CONSTS->rwReservoirs.Load(reservoirIdx);
		packedReservoir.weight *= threshold / contribution;
		CONSTS->rwReservoirs.Store(reservoirIdx, packedReservoir);
	}
}
