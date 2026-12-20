#include "SculptorShader.hlsli"

[[shader_params(GenerateDepthMapFromNormalsConstants, CONSTS)]]

#define POM_PIXEL_FOOTPRINT 0.01f
#define POM_MAX_RAY_LENGTH 64.f


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


[numthreads(16, 16, 1)]
void GenerateCS(CS_INPUT input)
{
	const int2 coords = input.globalID.xy;

	const uint2 resolution = CONSTS->rwDepth.GetResolution();
	if (any(coords >= resolution))
	{
		return;
	}

	const float2 rcpResolution = 1.f / resolution;

	const float raysNum = 64.f;
	const float angleStep = 2.f * PI / raysNum;

	// Surface is at the mean height along the rays, so short rays keep flat areas and wide shapes at depth 0
	const float rayLength = min(max(resolution.x, resolution.y) / 2.f, POM_MAX_RAY_LENGTH);

	float heightSum = 0.f;
	float samplesNum = 0.f;

	for (float i = 0; i < raysNum; ++i)
	{
		const float angle = i * angleStep;
		const float2 dir = float2(cos(angle), sin(angle));

		float rayHeight = 0.f;

		for (float t = 1.f; t < rayLength; t += 1.f)
		{
			// Textures tile, so rays continue on the other side
			const float2 unwrappedCoords = coords + dir * t;
			const float2 sampleCoords    = unwrappedCoords - floor(unwrappedCoords * rcpResolution) * resolution;

			if (CONSTS->alpha.IsValid())
			{
				const float2 sampleUV = (float2(sampleCoords) + 0.5f) * rcpResolution;
				const float alpha = CONSTS->alpha.SampleLevel(BindlessSamplers::LinearClampEdge(), sampleUV, 0);
				if (alpha < 0.5f)
				{
					break;
				}
			}

			float3 normal = CONSTS->normals.Load(min(int2(sampleCoords), int2(resolution) - 1)).xyz;
			normal.xy = normal.xy * 2.f - 1.f;
			normal = normalize(normal);

			const float slope = -dot(normal, float3(dir, 0.f));
			const float heightDiff = slope * POM_PIXEL_FOOTPRINT;

			rayHeight += heightDiff;

			samplesNum += 1.f;
			heightSum += rayHeight;
		}
	}

	const float strength = 0.6f;

	float finalDepth = -(heightSum / samplesNum);
	finalDepth /= CONSTS->maxDepthMeters;
	finalDepth *= strength;
	finalDepth = saturate(finalDepth + 1.f);

	CONSTS->rwDepth.Store(coords, 1.f - finalDepth);
}
