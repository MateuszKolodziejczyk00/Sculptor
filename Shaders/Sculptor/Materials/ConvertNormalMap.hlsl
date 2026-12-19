#include "SculptorShader.hlsli"

[[shader_params(ConvertNormalMapConstants, CONSTS)]]


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


[numthreads(16, 16, 1)]
void ConvertNormalMapCS(CS_INPUT input)
{
	const uint2 coords = input.globalID.xy;

	const uint2 resolution = CONSTS->rwNormals.GetResolution();
	if (any(coords >= resolution))
	{
		return;
	}

	float4 normal = CONSTS->loadedNormals.Load(coords);
	// OpenGL green points to -V, engine bitangent to +V
	normal.g = 1.f - normal.g;

	CONSTS->rwNormals.Store(coords, normal);
}
