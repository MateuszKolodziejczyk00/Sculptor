#include "SculptorShader.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]
[[shader_params(RenderAerialPerspectiveConstants, CONSTS)]]

#include "Atmosphere/AerialPerspective.hlsli"
#include "Atmosphere/Atmosphere.hlsli"
#include "RenderStages/VolumetricFog/VolumetricFog.hlsli"
#include "Lights/Shadows.hlsli"


struct CS_INPUT
{
    uint3 globalID : SV_DispatchThreadID;
    uint3 groupID  : SV_GroupID;
    uint3 localID  : SV_GroupThreadID;
};


[numthreads(1, 1, 32)]
void RenderAerialPerspectiveCS(CS_INPUT input)
{
    const AtmosphereParams atmosphere = *CONSTS->atmosphereParams;
    const AerialPerspectiveParams ap = atmosphere.aerialPerspectiveParams;

    const DirectionalLightGPUData dirLight = CONSTS->directionalLights[0];

    const float3 toLightDir = -dirLight.direction;

    const float2 uv = float2(input.globalID.xy + 0.5f) * ap.rcpResolution.xy;

    const float3 viewDir = ComputeViewRayDirectionWS(VIEW->sceneView, uv);
    const float cosTheta = dot(viewDir, toLightDir);

    const float miePhaseValue      = GetMiePhase(cosTheta);
    const float rayleighPhaseValue = GetRayleighPhase(-cosTheta);

    const float rayLengthPerDepth = rcp(dot(viewDir, VIEW->sceneView.viewForward));

    float3 accumulatedTranmittance = 1.f;
    float3 accumulatedInScattering = 0.f;

    for(uint sliceIdx = WaveGetLaneIndex(); sliceIdx < ap.resolution.z; sliceIdx += WaveGetLaneCount())
    {
        const uint3 coords = uint3(input.globalID.xy, sliceIdx);
        const float3 uvw = float3(uv, (coords.z + 0.5f) * ap.rcpResolution.z);

        // The volume is read back with froxel centers at their depth, so a froxel stores light scattered up to its center:
        // a step goes from the center of the previous froxel to the center of this one
        const float stepBeginDepth = ComputeAPLinearDepth(ap, max(uvw.z - ap.rcpResolution.z, 0.0f));
        const float stepEndDepth   = ComputeAPLinearDepth(ap, uvw.z);
        const float sampleDepth    = lerp(stepBeginDepth, stepEndDepth, 0.5f);

        const float3 worldLocation = APToWS(ap, VIEW->sceneView, uvw.xy, sampleDepth);

        const float dt = (stepEndDepth - stepBeginDepth) * rayLengthPerDepth * ap.distanceScale * 0.000001f; // must be in mega meters

        const float3 atmosphereLocation = GetLocationInAtmosphere(atmosphere, worldLocation);

        const ScatteringValues scatteringValues = ComputeScatteringValues(atmosphere, atmosphereLocation);

        const float3 sampleTransmittance = exp(-dt * scatteringValues.extinction);

        const float3 pmUVW = ComputeFogFroxelUVW(uv, sampleDepth, CONSTS->participatingMediaNear, CONSTS->participatingMediaFar);

        // Fog shadow term ends at the fog far plane: its last froxel would shadow the rest of the ray. Behind it only clouds shadow the air
        float shadowTerm;
        if (pmUVW.z < 1.f)
        {
            shadowTerm = CONSTS->dirLightShadowTerm.SampleLevel(BindlessSamplers::LinearClampEdge(), pmUVW, 0.f);
        }
        else
        {
            shadowTerm = SampleCloudsTransmittance(worldLocation);
        }
        const float3 fogTransmittance = EvaluateHeightFogSunTransmittance(SCENE->lights.heightFog, worldLocation, toLightDir);
        const float3 lightTransmittance = GetTransmittanceFromLUT(atmosphere, CONSTS->transmittanceLUT, BindlessSamplers::LinearClampEdge(), atmosphereLocation, toLightDir);
        const float3 directLight = lightTransmittance * fogTransmittance * shadowTerm;

        const float3 rayleighScattering = scatteringValues.rayleighScattering * rayleighPhaseValue * directLight;
        const float3 mieScattering      = scatteringValues.mieScattering * miePhaseValue * directLight;

        const float3 inScattering = rayleighScattering + mieScattering;

        // Ambient light is GI: it knows the clouds and the real ground. GI froxels have lower range than AP: behind it the last froxel is used.
        // GI light is in nits, not relative to the sun illuminance as the direct light
        const float3 giAmbient = CONSTS->indirectInScatteringTexture.SampleLevel(BindlessSamplers::LinearClampEdge(), pmUVW, 0.f);
        const float3 giInScattering = (scatteringValues.rayleighScattering + scatteringValues.mieScattering) * giAmbient;

        const float3 scatteringIntegral   = (inScattering / scatteringValues.extinction) * (1.f - sampleTransmittance);
        const float3 giScatteringIntegral = (giInScattering / scatteringValues.extinction) * (1.f - sampleTransmittance);

        const float3 previousTransmittance = accumulatedTranmittance * WavePrefixProduct(sampleTransmittance);
        const float3 transmittance = previousTransmittance * sampleTransmittance;

        const float3 deltaInScatteredLight = (scatteringIntegral * dirLight.outerSpaceIlluminance + giScatteringIntegral) * previousTransmittance;
        const float3 integratedInScattering = accumulatedInScattering + WavePrefixSum(deltaInScatteredLight) + deltaInScatteredLight;

        CONSTS->rwAerialPerspective[coords]              = float4(LuminanceToExposedLuminance(integratedInScattering), 0.f);
        CONSTS->rwAerialPerspectiveTransmittance[coords] = float4(transmittance, 0.f);

        accumulatedTranmittance = WaveReadLaneAt(transmittance, WaveGetLaneCount() - 1u);
        accumulatedInScattering = WaveReadLaneAt(integratedInScattering, WaveGetLaneCount() - 1u);
    }
}
