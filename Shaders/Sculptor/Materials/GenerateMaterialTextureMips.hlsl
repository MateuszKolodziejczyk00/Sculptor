#include "SculptorShader.hlsli"

[[shader_params(GenerateMaterialTextureMipConstants, CONSTS)]]

#include "Utils/ColorSpaces.hlsli"
#include "Utils/Packing.hlsli"


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


void DownsampleLinear<T : ITexelElement & IFloat>(in SRVTexture2D<T> inputTexture, in UAVTexture2D<T> outputTexture, in int2 outputCoords)
{
	if (any(outputCoords >= outputTexture.GetResolution()))
	{
		return;
	}

	const uint2 inputRes = inputTexture.GetResolution();

	T sum = {};
	float weightSum = 0.f;

	const int2 inputCoords = outputCoords * 2;

	for (int y = 0; y < 2; ++y)
	{
		for (int x = 0; x < 2; ++x)
		{
			const int2 sampleCoords = inputCoords + int2(x, y);

			const T sample = inputTexture.Load(sampleCoords);
			float weight = 1.f;

			if (CONSTS->weight.IsValid())
			{
				const float2 sampleUV = (float2(sampleCoords) + 0.5f) / inputRes.xy;
				const float alpha = CONSTS->weight.SampleLevel(BindlessSamplers::LinearClampEdge(), sampleUV, 0.f)[CONSTS->weightChannel];
				weight *= alpha;
			}

			sum = sum + sample * (T)weight;
			weightSum += weight;
		}
	}

	const T result = weightSum > 0.f ? sum / (T)weightSum : DefaultValue<T>();
	outputTexture.Store(outputCoords, result);
}


void DownsampleSRGB(in SRVTexture2D<float4> inputTexture, in UAVTexture2D<float4> outputTexture, in int2 outputCoords)
{
	if (any(outputCoords >= outputTexture.GetResolution()))
	{
		return;
	}

	const uint2 inputRes = inputTexture.GetResolution();

	float4 sum = 0.f;
	float weightSum = 0.f;

	const int2 inputCoords = outputCoords * 2;

	for (int y = 0; y < 2; ++y)
	{
		for (int x = 0; x < 2; ++x)
		{
			const int2 sampleCoords = inputCoords + int2(x, y);

			const float4 sample = inputTexture.Load(sampleCoords);
			float weight = 1.f;

			if (CONSTS->weight.IsValid())
			{
				const float2 sampleUV = (float2(sampleCoords) + 0.5f) / inputRes.xy;
				const float alpha = CONSTS->weight.SampleLevel(BindlessSamplers::LinearClampEdge(), sampleUV, 0)[CONSTS->weightChannel];
				weight *= alpha;
			}

			sum += float4(SRGBToLinear(sample.xyz), sample.w) * weight;
			weightSum += weight;
		}
	}

	const float4 avgLinear = weightSum > 0.f ? sum / weightSum : 0.f;
	outputTexture.Store(outputCoords, float4(LinearTosRGB(avgLinear.xyz), avgLinear.w));
}


void DownsampleNormals(in SRVTexture2D<float2> inputTexture, in UAVTexture2D<float2> outputTexture, in int2 outputCoords)
{
	if (any(outputCoords >= outputTexture.GetResolution()))
	{
		return;
	}

	const uint2 inputRes = inputTexture.GetResolution();

	float3 sum = 0.f;
	float weightSum = 0.f;

	const int2 inputCoords = outputCoords * 2;

	for (int y = 0; y < 2; ++y)
	{
		for (int x = 0; x < 2; ++x)
		{
			const int2 sampleCoords = inputCoords + int2(x, y);

			const float2 sample = inputTexture.Load(sampleCoords);
			float weight = 1.f;

			if (CONSTS->weight.IsValid())
			{
				const float2 sampleUV = (float2(sampleCoords) + 0.5f) / inputRes.xy;
				const float alpha = CONSTS->weight.SampleLevel(BindlessSamplers::LinearClampEdge(), sampleUV, 0)[CONSTS->weightChannel];
				weight *= alpha;
			}

			sum += UnpackTangentNormalFromXY(sample) * weight;
			weightSum += weight;
		}
	}

	const float3 avgNormal = weightSum > 0.f ? normalize(sum / weightSum) : float3(0.f, 0.f, 1.f);
	outputTexture.Store(outputCoords, PackTangentNormalToXY(avgNormal));
}


[numthreads(16, 16, 1)]
void GenerateLinearMipCS(CS_INPUT input)
{
	const int2 coords = input.globalID.xy;

	if (CONSTS->rwOutputR.IsValid())
	{
		DownsampleLinear(CONSTS->inputR, CONSTS->rwOutputR, coords);
	}
	else
	{
		DownsampleLinear(CONSTS->inputRGBA, CONSTS->rwOutputRGBA, coords);
	}
}


[numthreads(16, 16, 1)]
void GenerateSRGBMipCS(CS_INPUT input)
{
	DownsampleSRGB(CONSTS->inputRGBA, CONSTS->rwOutputRGBA, input.globalID.xy);
}


[numthreads(16, 16, 1)]
void GenerateTangentNormalsMipCS(CS_INPUT input)
{
	DownsampleNormals(CONSTS->inputRG, CONSTS->rwOutputRG, input.globalID.xy);
}


[numthreads(16, 16, 1)]
void GenerateBoxMipCS(CS_INPUT input)
{
	const int2 coords = input.globalID.xy;

	if (CONSTS->rwOutputR.IsValid())
	{
		if (any(coords >= CONSTS->rwOutputR.GetResolution()))
		{
			return;
		}

		const float2 uv = (float2(coords) + 0.5f) / CONSTS->rwOutputR.GetResolution().xy;
		const float average = dot(CONSTS->inputR.Gather(BindlessSamplers::LinearClampEdge(), uv), 0.25f);
		CONSTS->rwOutputR.Store(coords, average);
	}
	else
	{
		if (any(coords >= CONSTS->rwOutputRG.GetResolution()))
		{
			return;
		}

		const float2 uv = (float2(coords) + 0.5f) / CONSTS->rwOutputRG.GetResolution().xy;
		const float2 average = float2(dot(CONSTS->inputRG.GatherRed(BindlessSamplers::LinearClampEdge(), uv), 0.25f),
									  dot(CONSTS->inputRG.GatherGreen(BindlessSamplers::LinearClampEdge(), uv), 0.25f));
		CONSTS->rwOutputRG.Store(coords, average);
	}
}
