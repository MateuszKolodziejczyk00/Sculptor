#include "SculptorShader.hlsli"

[[shader_params(VolumetricFogConstants, FOG_CONSTS)]]
[[shader_params(GPURenderView, VIEW)]]
[[shader_params(FilterInScatteringConstants, CONSTS)]]

#include "RenderStages/VolumetricFog/VolumetricFog.hlsli"


struct CS_INPUT
{
	uint3 groupID  : SV_GroupID;
	uint3 localID  : SV_GroupThreadID;
	uint  localIdx : SV_GroupIndex;
};


#define GROUP_SIZE 8

#define GROUP_THREADS (GROUP_SIZE * GROUP_SIZE)

#define TILE_SIZE (GROUP_SIZE + 2 * KERNEL_SIZE)

#define TILE_TEXELS (TILE_SIZE * TILE_SIZE)

#define HORIZONTAL_TEXELS (TILE_SIZE * GROUP_SIZE)

#define ITERATIONS_NUM(count) (((count) + GROUP_THREADS - 1) / GROUP_THREADS)


groupshared half3 inScatteringTile[SLICES_PER_GROUP][TILE_TEXELS];
groupshared half3 opticalDepthTile[SLICES_PER_GROUP][TILE_TEXELS];


// Tonemapping is done in fp32 because inverse tonemapping amplifies fp16 rounding of bright values (visible on highlights)
half3 Tonemap(in float3 value)
{
#if TONEMAPPED
	return half3(value / (value + 1.f));
#else
	return half3(value);
#endif
}


float3 InverseTonemap(in half3 value)
{
#if TONEMAPPED
	return float3(value) / (1.f - float3(value) + 0.0001f);
#else
	return float3(value);
#endif
}


[numthreads(GROUP_SIZE, GROUP_SIZE, 1)]
void FilterIntegratedInScatteringCS(CS_INPUT input)
{
	const uint firstZ = input.groupID.z * SLICES_PER_GROUP;

	const int2 groupBegin = int2(input.groupID.xy) * GROUP_SIZE;

	if (firstZ > ComputeCompositeMaxFroxelZ(*FOG_CONSTS, VIEW->sceneView, groupBegin, groupBegin + GROUP_SIZE))
	{
		return;
	}

	half weights[2 * KERNEL_SIZE + 1];
	[unroll]
	for (int weightIdx = 0; weightIdx <= 2 * KERNEL_SIZE; ++weightIdx)
	{
		weights[weightIdx] = half(CONSTS->weights[abs(weightIdx - KERNEL_SIZE)]);
	}

	const int2 maxCoords  = int2(FOG_CONSTS->fogGridRes.xy) - 1;

	[unroll]
	for (int loadIt = 0; loadIt < ITERATIONS_NUM(TILE_TEXELS); ++loadIt)
	{
		const int loadIdx = input.localIdx + loadIt * GROUP_THREADS;
		if (loadIdx < TILE_TEXELS)
		{
			const int2 loadCoords = clamp(groupBegin - KERNEL_SIZE + int2(loadIdx % TILE_SIZE, loadIdx / TILE_SIZE), 0, maxCoords);

			[unroll]
			for (int slice = 0; slice < SLICES_PER_GROUP; ++slice)
			{
				inScatteringTile[slice][loadIdx] = Tonemap(CONSTS->inScatteringTexture.Load(int4(loadCoords, firstZ + slice, 0)).rgb);
				opticalDepthTile[slice][loadIdx] = half3(CONSTS->opticalDepthTexture.Load(int4(loadCoords, firstZ + slice, 0)));
			}
		}
	}

	GroupMemoryBarrierWithGroupSync();

	half3 horizontalInScattering[SLICES_PER_GROUP][ITERATIONS_NUM(HORIZONTAL_TEXELS)];
	half3 horizontalOpticalDepth[SLICES_PER_GROUP][ITERATIONS_NUM(HORIZONTAL_TEXELS)];
	[unroll]
	for (int horizontalIt = 0; horizontalIt < ITERATIONS_NUM(HORIZONTAL_TEXELS); ++horizontalIt)
	{
		const int horizontalIdx = input.localIdx + horizontalIt * GROUP_THREADS;
		if (horizontalIdx < HORIZONTAL_TEXELS)
		{
			const int rowBegin = (horizontalIdx / GROUP_SIZE) * TILE_SIZE + (horizontalIdx % GROUP_SIZE);

			[unroll]
			for (int slice = 0; slice < SLICES_PER_GROUP; ++slice)
			{
				half3 inScatteringSum = 0.h;
				half3 opticalDepthSum = 0.h;
				[unroll]
				for (int tapIdx = 0; tapIdx <= 2 * KERNEL_SIZE; ++tapIdx)
				{
					inScatteringSum += inScatteringTile[slice][rowBegin + tapIdx] * weights[tapIdx];
					opticalDepthSum += opticalDepthTile[slice][rowBegin + tapIdx] * weights[tapIdx];
				}
				horizontalInScattering[slice][horizontalIt] = inScatteringSum;
				horizontalOpticalDepth[slice][horizontalIt] = opticalDepthSum;
			}
		}
	}

	GroupMemoryBarrierWithGroupSync();

	[unroll]
	for (int storeIt = 0; storeIt < ITERATIONS_NUM(HORIZONTAL_TEXELS); ++storeIt)
	{
		const int horizontalIdx = input.localIdx + storeIt * GROUP_THREADS;
		if (horizontalIdx < HORIZONTAL_TEXELS)
		{
			[unroll]
			for (int slice = 0; slice < SLICES_PER_GROUP; ++slice)
			{
				inScatteringTile[slice][horizontalIdx] = horizontalInScattering[slice][storeIt];
				opticalDepthTile[slice][horizontalIdx] = horizontalOpticalDepth[slice][storeIt];
			}
		}
	}

	GroupMemoryBarrierWithGroupSync();

	const int2 coords = groupBegin + int2(input.localID.xy);
	if (all(coords <= maxCoords))
	{
		[unroll]
		for (int slice = 0; slice < SLICES_PER_GROUP; ++slice)
		{
			half3 inScatteringSum = 0.h;
			half3 opticalDepthSum = 0.h;
			[unroll]
			for (int tapIdx = 0; tapIdx <= 2 * KERNEL_SIZE; ++tapIdx)
			{
				const int tileIdx = (input.localID.y + tapIdx) * GROUP_SIZE + input.localID.x;
				inScatteringSum += inScatteringTile[slice][tileIdx] * weights[tapIdx];
				opticalDepthSum += opticalDepthTile[slice][tileIdx] * weights[tapIdx];
			}

			CONSTS->rwInScatteringTexture[uint3(coords, firstZ + slice)] = float4(InverseTonemap(inScatteringSum), 0.f);
			CONSTS->rwOpticalDepthTexture[uint3(coords, firstZ + slice)] = float3(opticalDepthSum);
		}
	}
}
