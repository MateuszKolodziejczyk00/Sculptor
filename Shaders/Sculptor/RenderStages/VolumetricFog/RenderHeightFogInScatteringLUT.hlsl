#include "SculptorShader.hlsli"

[[shader_params(HeightFogInScatteringLUTConstants, CONSTS)]]

#include "RenderStages/VolumetricFog/VolumetricFog.hlsli"


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


[numthreads(8, 8, 1)]
void RenderHeightFogInScatteringLUTCS(CS_INPUT input)
{
	const uint2 pixel = input.globalID.xy;
	
	const float2 uv = (pixel + 0.5f) * CONSTS->rcpHeightFogInScatteringLUTRes;

	// Quadratic, to have more resolution close to the ground where height fog is dense
	const float height = Pow2(uv.x) * HEIGHT_FOG_MAX_HEIGHT;

	const float cosTheta = uv.y * 2.f - 1.f;

	const float3 rayDirection = float3(sqrt(1.f - cosTheta * cosTheta), 0.f, cosTheta);

	const float3 rayOrigin = float3(0.f, 0.f, height);

	const float sliceLength = HEIGHT_FOG_IN_SCATTERING_LUT_MAX_DST / HEIGHT_FOG_IN_SCATTERING_LUT_SLICES;

	// Slices are much longer than height fog scale height, so each one is integrated with multiple steps
	const uint stepsPerSlice = 16u;
	const float stepSize = sliceLength / stepsPerSlice;

	const float phaseFunction = 1.f / (4.f * PI); // For now assume isotropic scattering

	float3 integratedScattering   = 0.f;
	float3 integratedTransmittance = 1.f;

	CONSTS->rwHeightFogInScatteringLUT[uint3(pixel, 0u)] = 0.f;

	for (uint slice = 1u; slice < HEIGHT_FOG_IN_SCATTERING_LUT_SLICES; ++slice)
	{
		for (uint step = 0u; step < stepsPerSlice; ++step)
		{
			const float t = ((slice - 1u) * stepsPerSlice + step + 0.5f) * stepSize;

			const float3 currentLocation = rayOrigin + rayDirection * t;
			const float density = EvaluateHeightFogDensityAtLocation(CONSTS->heightFogParams, currentLocation);

			const float4 fogScatteringExtinction = ComputeScatteringAndExtinction(CONSTS->heightFogParams.albedo, CONSTS->heightFogParams.extinction, density);

			const float3 inScattering = phaseFunction * fogScatteringExtinction.rgb * CONSTS->heightFogParams.extinctionTint;
			const float3 extinction = max(fogScatteringExtinction.w * CONSTS->heightFogParams.extinctionTint, 0.0001f);

			const float3 transmittance = exp(-extinction * stepSize);

			integratedScattering    += integratedTransmittance * inScattering * (1.f - transmittance) / extinction;
			integratedTransmittance *= transmittance;
		}

		CONSTS->rwHeightFogInScatteringLUT[uint3(pixel, slice)] = float4(integratedScattering, 0.f);
	}
}
