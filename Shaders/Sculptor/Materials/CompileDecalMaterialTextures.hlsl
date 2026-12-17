#include "SculptorShader.hlsli"

[[shader_params(CompileDecalMaterialConstants, CONSTS)]]

#include "Utils/Packing.hlsli"


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


// Sampled by UV, because both alphas of a pair are stored at the larger resolution of their sources
// Factor-only alpha stores 1, so the runtime alpha is just its factor
float LoadAlpha(in SRVTexture2D<float4> loadedAlpha, in float2 uv, in uint channel)
{
	if (!loadedAlpha.IsValid())
	{
		return 1.f;
	}

	return loadedAlpha.SampleLevel(BindlessSamplers::LinearClampEdge(), uv, 0.f)[channel];
}


[numthreads(16, 16, 1)]
void CompileDecalMaterialTexturesCS(CS_INPUT input)
{
	const int2 coords = input.globalID.xy;

	if (CONSTS->rwBaseColor.IsValid())
	{
		const float3 color = CONSTS->loadedBaseColor.Load(coords).rgb;
		CONSTS->rwBaseColor.Store(coords, float4(color, 1.f));
	}

	if (CONSTS->rwEmissive.IsValid())
	{
		const float3 emissive = CONSTS->loadedEmissive.Load(coords).rgb;
		CONSTS->rwEmissive.Store(coords, float4(emissive, 1.f));
	}

	if (CONSTS->rwMetallicRoughness.IsValid())
	{
		float2 metallicRoughness = 1.f;
		if (CONSTS->loadedMetallicRoughness.IsValid())
		{
			metallicRoughness = CONSTS->loadedMetallicRoughness.Load(coords);
		}
		else if (CONSTS->loadedRoughness.IsValid())
		{
			metallicRoughness.y = CONSTS->loadedRoughness.Load(coords);
		}

		CONSTS->rwMetallicRoughness.Store(coords, float4(metallicRoughness, 0.f, 0.f));
	}

	if (CONSTS->rwNormals.IsValid())
	{
		float3 normal = CONSTS->loadedNormals.Load(coords).xyz;
		normal.xy = normal.xy * 2.f - 1.f;
		CONSTS->rwNormals.Store(coords, PackTangentNormalToXY(normal));
	}

	if (CONSTS->rwNormalsColorAlpha.IsValid())
	{
		const float2 uv = (float2(coords) + 0.5f) / CONSTS->rwNormalsColorAlpha.GetResolution();
		const float normalsAlpha = LoadAlpha(CONSTS->loadedNormalsAlpha, uv, CONSTS->normalsAlphaChannel);
		const float colorAlpha   = LoadAlpha(CONSTS->loadedColorAlpha, uv, CONSTS->colorAlphaChannel);
		CONSTS->rwNormalsColorAlpha.Store(coords, float2(normalsAlpha, colorAlpha));
	}

	if (CONSTS->rwRoughnessClearCoatAlpha.IsValid())
	{
		const float2 uv = (float2(coords) + 0.5f) / CONSTS->rwRoughnessClearCoatAlpha.GetResolution();
		const float roughnessAlpha = LoadAlpha(CONSTS->loadedRoughnessAlpha, uv, CONSTS->roughnessAlphaChannel);
		const float clearCoatAlpha = LoadAlpha(CONSTS->loadedClearCoatAlpha, uv, CONSTS->clearCoatAlphaChannel);
		CONSTS->rwRoughnessClearCoatAlpha.Store(coords, float2(roughnessAlpha, clearCoatAlpha));
	}
}
