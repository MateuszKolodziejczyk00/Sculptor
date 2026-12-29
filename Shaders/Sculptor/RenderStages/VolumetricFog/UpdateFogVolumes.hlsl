#include "SculptorShader.hlsli"

[[shader_params(UpdateFogVolumesConstants, CONSTS)]]


[numthreads(64, 1, 1)]
void UpdateFogVolumesCS(uint3 globalID : SV_DispatchThreadID)
{
	const uint updateIdx = globalID.x;

	if (updateIdx < CONSTS->updatesNum)
	{
		CONSTS->rwVolumes.Store(CONSTS->updatedSlots.Load(updateIdx), CONSTS->updatedVolumes.Load(updateIdx));
	}
}
