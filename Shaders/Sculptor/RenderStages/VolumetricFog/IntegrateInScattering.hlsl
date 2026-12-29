#include "SculptorShader.hlsli"

[[shader_params(VolumetricFogConstants, FOG_CONSTS)]]
[[shader_params(GPURenderView, VIEW)]]
[[shader_params(IntegrateInScatteringConstants, CONSTS)]]

#include "RenderStages/VolumetricFog/VolumetricFog.hlsli"
#include "Utils/SceneViewUtils.hlsli"
#include "Utils/Packing.hlsli"


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
	uint3 groupID  : SV_GroupID;
};


#define GROUP_SIZE 8


[numthreads(GROUP_SIZE, GROUP_SIZE, 1)]
void IntegrateInScatteringCS(CS_INPUT input)
{
	if (all(input.globalID.xy < FOG_CONSTS->fogGridRes.xy))
	{
		const float2 uv = (input.globalID.xy + 0.5f) * FOG_CONSTS->fogGridInvRes.xy;

		const float3 viewDir = ComputeViewRayDirectionWSNoJitter(VIEW->sceneView, uv);
		const float rayLengthPerDepth = rcp(dot(viewDir, VIEW->sceneView.viewForward));

		float currentZ = 0.f;

		float3 integratedScattering = 0.f;
		float3 integratedTransmittance = 1.f;
		float3 integratedOpticalDepth = 0.f;

		const int2 groupBegin = int2(input.groupID.xy) * GROUP_SIZE;
		const int filterRadius = int(CONSTS->filterKernelSize);
		const uint maxZ = ComputeCompositeMaxFroxelZ(*FOG_CONSTS, VIEW->sceneView, groupBegin - filterRadius, groupBegin + GROUP_SIZE + filterRadius);

		for (uint z = 0; z <= maxZ; ++z)
		{
			const float fogFroxelDepth = (z + 0.5f) * FOG_CONSTS->fogGridInvRes.z;
			const float nextZ = ComputeFogFroxelLinearDepth(fogFroxelDepth, FOG_CONSTS->fogNearPlane, FOG_CONSTS->fogFarPlane);

			const float3 inScattering = CONSTS->inScatteringTexture.SampleLevel(BindlessSamplers::NearestClampEdge(), float3(uv, z * FOG_CONSTS->fogGridInvRes.z), 0).rgb;

			const float3 extinction = UnpackRGB9E5(CONSTS->extinctionTexture.Load(uint4(input.globalID.xy, z, 0u)));

			const float sliceLength = (nextZ - currentZ) * rayLengthPerDepth;
			const float3 opticalDepth = extinction * sliceLength;

			const float3 transmittance = exp(-opticalDepth);

			// L - slice length, S - in-scattering
			// Light scattered in the slice, dimmed by the fog in front of it: integral of S * exp(-extinction * x) over [0, L] = S * (1 - transmittance) / extinction
			// For small optical depth this converges to S * L. Used there, because (1 - transmittance) loses float precision and it's 0 / 0 without  fog
			const float3 scattering = select(opticalDepth > 0.001f, (inScattering * (1.f - transmittance)) / extinction, inScattering * sliceLength);

			integratedScattering += scattering * integratedTransmittance;
			integratedTransmittance *= max(transmittance, 0.f);
			integratedOpticalDepth += opticalDepth;

			currentZ = nextZ;

			CONSTS->integratedInScatteringTexture[uint3(input.globalID.xy, z)] = float4(integratedScattering, 0.f);
			CONSTS->integratedOpticalDepthTexture[uint3(input.globalID.xy, z)] = integratedOpticalDepth;
		}
	}
}
