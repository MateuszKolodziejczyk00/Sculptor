#include "SculptorShader.hlsli"

[[shader_params(GPURenderView, VIEW)]]
[[shader_params(ResolveStochasticDIConstants, CONSTS)]]

#include "Utils/GBuffer/GBuffer.hlsli"


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


[numthreads(8, 8, 1)]
void ResolveStochasticDICS(CS_INPUT input)
{
	const uint2 coords = input.globalID.xy;

	const GBufferInterface gBuffer = GBufferInterface(CONSTS->gBuffer);

	const SurfaceInfo surface = gBuffer.GetSurfaceInfo(coords);

	const float3 demodulatedSpecularLo = CONSTS->specular.Load(coords);
	const float3 demodulatedDiffuseLo  = CONSTS->diffuse.Load(coords);

	const float3 diffuseLo = demodulatedDiffuseLo * surface.diffuseColor;

	const float3 V = normalize(VIEW->sceneView.viewLocation - surface.location);

	const float NdotV = saturate(dot(surface.normal, V));
	const float2 integratedBRDF = GLOBALS->brdfIntegrationLUT.SampleLevel(BindlessSamplers::LinearClampEdge(), float2(NdotV, surface.roughness), 0);
	const float3 specularLo = demodulatedSpecularLo * (surface.specularColor * integratedBRDF.x + integratedBRDF.y);

	const float3 prevLo = CONSTS->rwLuminance.Load(coords);

	const float3 finalLo = prevLo + diffuseLo + specularLo;

	CONSTS->rwLuminance.Store(coords, finalLo);
}
