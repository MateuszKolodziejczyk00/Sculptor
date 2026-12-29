#include "SculptorShader.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]

[[shader_params(PresampleEmissivesConstants, CONSTS)]]

#include "Lights/StochasticDI/EmissiveSampling.hlsli"


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


[numthreads(64, 1, 1)]
void PresampleEmissivesCS(CS_INPUT input)
{
	const uint sampleIdx = input.globalID.x;

	RngState rngState = RngState::Create(uint2(sampleIdx, 0u), SCENE->gpuScene.frameIdx + 3917u);

	const EmissivesSampler sampler = CONSTS->emissivesSampler;

	const uint elementIdx = min(uint(rngState.Next() * sampler.emissiveSlotsNum), sampler.emissiveSlotsNum - 1u);

	const EmissiveElement emissive = sampler.emissives.Load(elementIdx);
	if (!emissive.submeshPtr.IsValid())
	{
		// Free slots have to stay in the pool as black samples, because pdf of other samples includes them
		PackedEmissiveSample blackSample = (PackedEmissiveSample)0;
		blackSample.pdf_A = 1.f;
		CONSTS->rwPresampledEmissives.Store(sampleIdx, blackSample);
		return;
	}

	const uint trianglesNum = emissive.submeshPtr.Load().indicesNum / 3u;
	const uint triangleIdx  = min(uint(rngState.Next() * trianglesNum), trianglesNum - 1u);

	const EmissiveSample sample = GenerateEmissiveSampleOnTriangle(rngState, sampler, elementIdx, triangleIdx);

	PackedEmissiveSample packedSample;
	packedSample.location        = sample.location;
	packedSample.packedLuminance = EncodeRGBToLogLuv(sample.luminance);
	packedSample.normal          = OctahedronEncodeNormal(sample.normal);
	packedSample.pdf_A           = sample.pdf_A / (sampler.emissiveSlotsNum * trianglesNum);

	CONSTS->rwPresampledEmissives.Store(sampleIdx, packedSample);
}
