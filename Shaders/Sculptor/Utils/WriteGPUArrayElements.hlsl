#include "SculptorShader.hlsli"

[[shader_params(WriteGPUArrayElementsConstants, CONSTS)]]


[numthreads(64, 1, 1)]
void WriteGPUArrayElementsCS(uint3 globalID : SV_DispatchThreadID)
{
	const uint writeIdx = globalID.x;

	if (writeIdx >= CONSTS->writesNum)
	{
		return;
	}

	const uint writeOffset = writeIdx * CONSTS->writeSize;
	const uint elementIdx  = CONSTS->writes.Load<uint>(writeOffset);
	const uint srcOffset   = writeOffset + 4u;
	const uint dstOffset   = elementIdx * CONSTS->elementSize;

	// The smallest element, MaterialDataHandle, has 16 bits
	for (uint wordOffset = 0u; wordOffset < CONSTS->elementSize; wordOffset += 2u)
	{
		const uint16_t word = CONSTS->writes.Load<uint16_t>(srcOffset + wordOffset);
		CONSTS->rwArray.Store<uint16_t>(dstOffset + wordOffset, word);
	}
}
