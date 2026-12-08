#include "SculptorShader.hlsli"

[[shader_params(BuildNearestDepthMipsConstants, PARAMS_BUILD_NEAREST_DEPTH)]]


groupshared float groupDepths[16][16];


void WriteMip(uint mipIdx, uint2 texel, float depth)
{
	switch(mipIdx)
	{
	case 1: PARAMS_BUILD_NEAREST_DEPTH->rwMip1[texel] = depth; break;
	case 2: PARAMS_BUILD_NEAREST_DEPTH->rwMip2[texel] = depth; break;
	case 3: PARAMS_BUILD_NEAREST_DEPTH->rwMip3[texel] = depth; break;
	case 4: PARAMS_BUILD_NEAREST_DEPTH->rwMip4[texel] = depth; break;
	}
}


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
	uint3 localID  : SV_GroupThreadID;
};


[numthreads(16, 16, 1)]
void BuildNearestDepthMipsCS(CS_INPUT input)
{
	const uint2 texel = input.globalID.xy;

	// UV lies exactly between 2x2 input texels, so max reduction sampler returns their nearest (reversed Z) depth.
	// Clamp to edge replicates the edge pixels into padding, which belong to the same tiles
	const float2 uv = float2(2u * texel + 1u) * PARAMS_BUILD_NEAREST_DEPTH->inputInvRes;
	float depth = PARAMS_BUILD_NEAREST_DEPTH->inputDepth.SampleLevel(BindlessSamplers::LinearMaxClampEdge(), uv, 0.f);
	PARAMS_BUILD_NEAREST_DEPTH->rwMip0[texel] = depth;

	uint2 localTexel = input.localID.xy;
	bool isActive = true;

	for(uint mipIdx = 1u; mipIdx < PARAMS_BUILD_NEAREST_DEPTH->downsampleMipsNum; ++mipIdx)
	{
		GroupMemoryBarrierWithGroupSync();
		if(isActive)
		{
			groupDepths[localTexel.x][localTexel.y] = depth;
		}
		GroupMemoryBarrierWithGroupSync();

		isActive = all((input.localID.xy & ((1u << mipIdx) - 1u)) == 0u);
		if(isActive)
		{
			depth = max(max(groupDepths[localTexel.x][localTexel.y],     groupDepths[localTexel.x + 1][localTexel.y]),
			            max(groupDepths[localTexel.x][localTexel.y + 1], groupDepths[localTexel.x + 1][localTexel.y + 1]));
			WriteMip(mipIdx, texel >> mipIdx, depth);
		}

		localTexel >>= 1u;
	}
}
