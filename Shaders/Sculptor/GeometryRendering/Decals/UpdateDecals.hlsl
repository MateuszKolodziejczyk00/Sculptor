#include "SculptorShader.hlsli"

[[shader_params(UpdateDecalsConstants, CONSTANTS)]]


[numthreads(64, 1, 1)]
void UpdateDecalsCS(uint3 globalID : SV_DispatchThreadID)
{
	const uint updateIdx = globalID.x;

	if (updateIdx < CONSTANTS->updatesNum)
	{
		CONSTANTS->rwDecals.Store(CONSTANTS->updatedSlots.Load(updateIdx), CONSTANTS->updatedDecals.Load(updateIdx));
	}
}
