#include "SculptorShader.hlsli"


[[shader_params(VolumetricFogConstants, FOG)]]
[[shader_params(GPURenderView, VIEW)]]
[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_struct(GPUFogVolume)]]
[[shader_params(RenderParticipatingMediaParams, CONSTS)]]

#include "RenderStages/VolumetricFog/VolumetricFog.hlsli"
#include "Utils/PerlinNoise.hlsli"
#include "Utils/SceneViewUtils.hlsli"
#include "SceneRendering/GPUScene.hlsli"
#include "Utils/Packing.hlsli"
#include "RenderStages/VolumetricFog/FogVolumesClusters.hlsli"


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


float ComputeDensityNoise(in float3 location)
{
	return perlin_noise::Evaluate(location) * 0.5f + 0.5f;
}


float EvaluateDensityAtLocation(in RenderParticipatingMediaParams params, in float3 location)
{
	const float globalDensity = params.constantFogDensity;
	return EvaluateHeightBasedDensityAtLocation(globalDensity, location, params.fogHeightFalloff);
}


[numthreads(4, 4, 4)]
void ParticipatingMediaCS(CS_INPUT input)
{
	if (all(input.globalID < FOG->fogGridRes))
	{
		const float3 fogFroxelUVW = ComputeFogGridSampleUVW(*FOG, VIEW->sceneView, input.globalID.xyz, FOG->fogGridRes, FOG->depthTexture, BindlessSamplers::LinearMinClampEdge());
		
		const float fogNearPlane = FOG->fogNearPlane;
		const float fogFarPlane = FOG->fogFarPlane;
		
		const float fogFroxelLinearDepth = ComputeFogFroxelLinearDepth(fogFroxelUVW.z, fogNearPlane, fogFarPlane);

		const float3 fogFroxelNDC = FogFroxelToNDC(fogFroxelUVW.xy, fogFroxelLinearDepth, GetNearPlane(VIEW->sceneView));
		
		const float3 fogFroxelWorldLocation = NDCToWorldSpaceNoJitter(fogFroxelNDC, VIEW->sceneView);

		float density          = EvaluateDensityAtLocation(*CONSTS, fogFroxelWorldLocation);
		float3 extinctionColor = CONSTS->constantFogExtinction * CONSTS->extinctionTint;
		float3 albedo          = CONSTS->constantFogAlbedo;

		if (CONSTS->hasFogVolumes)
		{
			const uint clusterIdx    = GetFogVolumesClusterIdx(input.globalID, CONSTS->clustersTilesNum);
			const uint clusterOffset = clusterIdx * MAX_FOG_VOLUMES_PER_CLUSTER;
			const uint volumesNum    = CONSTS->clustersVolumesNum[clusterIdx];

			for (uint volumeIdx = 0u; volumeIdx < volumesNum; ++volumeIdx)
			{
				const uint volumeSlot     = CONSTS->clustersVolumes[clusterOffset + volumeIdx];
				const GPUFogVolume volume = CONSTS->fogVolumes[volumeSlot];

				const float3 volumeLocation = mul(volume.worldToVolume, float4(fogFroxelWorldLocation, 1.f)).xyz;
				const float3 distToEdge     = volume.halfExtents - abs(volumeLocation);
				const float weight          = saturate(min(min(distToEdge.x, distToEdge.y), distToEdge.z) / max(volume.edgeFade, 0.001f));

				if (weight > 0.f)
				{
					if (volume.overrideDensity)
					{
						density = lerp(density, volume.density, weight);
					}
					if (volume.overrideExtinction)
					{
						extinctionColor = lerp(extinctionColor, volume.extinction, weight);
					}
					if (volume.overrideAlbedo)
					{
						albedo = lerp(albedo, volume.albedo, weight);
					}
				}
			}
		}

		const float3 extinction = extinctionColor * density;

		CONSTS->extinctionTexture[input.globalID] = PackRGB9E5(extinction);
		CONSTS->albedoTexture[input.globalID]     = float4(albedo, 0.f);
	}
}
