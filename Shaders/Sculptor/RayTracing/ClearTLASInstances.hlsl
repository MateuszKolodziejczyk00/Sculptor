#include "SculptorShader.hlsli"

[[shader_params(ClearTLASInstancesConstants, CONSTS)]]


// Slots after the instances of the previous frame are already inactive
[numthreads(64, 1, 1)]
void ClearTLASInstancesCS(uint3 globalID : SV_DispatchThreadID)
{
	const uint tlasInstanceIdx = CONSTS->tlasInstancesNum[0] + globalID.x;

	if (tlasInstanceIdx < CONSTS->prevTLASInstancesNum[0])
	{
		CONSTS->rwTLASBuildInstances[tlasInstanceIdx] = (TLASBuildInstanceData)0;
	}
}
