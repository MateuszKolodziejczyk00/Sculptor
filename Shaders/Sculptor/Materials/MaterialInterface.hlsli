#ifndef MATERIAL_INTERFACE_HLSLI
#define MATERIAL_INTERFACE_HLSLI

#include "Materials/MaterialTypes.hlsli"


interface IMaterialSampler
{
	T Sample<T : ITexelElement & IWeightable>(in SRVTexture2D<T> texture, SamplerState sampler, in float2 uv);
	T SampleLevel<T : ITexelElement & IWeightable>(in SRVTexture2D<T> texture, SamplerState sampler, in float2 uv, in float level);
	T SampleGrad<T : ITexelElement & IWeightable>(in SRVTexture2D<T> texture, SamplerState sampler, in float2 uv, in float2 ddx, in float2 ddy);

	float2 SampleNormal(in SRVTexture2D<float2> texture, SamplerState sampler, in float2 uv)
	{
		return Sample(texture, sampler, uv);
	}
};


struct DefaultMaterialSampler : IMaterialSampler
{
	static DefaultMaterialSampler Initialize(MaterialEvaluationParameters evalParams)
	{
		DefaultMaterialSampler sampler;
		return sampler;
	}

	T Sample<T : ITexelElement & IWeightable>(in SRVTexture2D<T> texture, SamplerState sampler, in float2 uv)
	{
		return texture.Sample(sampler, uv);
	}

	T SampleLevel<T : ITexelElement & IWeightable>(in SRVTexture2D<T> texture, SamplerState sampler, in float2 uv, in float level)
	{
		return texture.SampleLevel(sampler, uv, level);
	}

	T SampleGrad<T : ITexelElement & IWeightable>(in SRVTexture2D<T> texture, SamplerState sampler, in float2 uv, in float2 ddx, in float2 ddy)
	{
		return texture.SampleGrad(sampler, uv, ddx, ddy);
	}
};


[[shader_struct(MaterialDepthData)]]
[[shader_struct(MaterialDisplacementData)]]


interface IMaterial
{
	associatedtype Data;

	static CustomOpacityOutput EvaluateOpacity<TSampler : IMaterialSampler>(TSampler sampler, MaterialEvaluationParameters evalParams, Data materialData);

	static MaterialEvaluationOutput Evaluate<TSampler : IMaterialSampler>(TSampler sampler, MaterialEvaluationParameters evalParams, Data materialData);

	// Optional data, materials that have it override these. Result is a compile-time constant per material
	static bool TryGetDepthData(Data materialData, out MaterialDepthData depthData)
	{
		depthData = (MaterialDepthData)0;
		return false;
	}

	static bool TryGetDisplacementData(Data materialData, out MaterialDisplacementData displacementData)
	{
		displacementData = (MaterialDisplacementData)0;
		return false;
	}
};


#if defined(SPT_MATERIAL_SAMPLE_EXPLICIT_LEVEL)
#define SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL BindlessSamplers::LinearRepeat()
#else
#define SPT_SAMPLER_ANISO_IF_NOT_EXPLICIT_LEVEL BindlessSamplers::MaterialAniso()
#endif // SPT_MATERIAL_SAMPLE_EXPLICIT_LEVEL


#if defined(SPT_MATERIAL_SAMPLE_EXPLICIT_LEVEL)

#define SPT_MATERIAL_SAMPLE(texture, sampler, uv) SampleLevel(texture, sampler, uv, SPT_MATERIAL_SAMPLE_EXPLICIT_LEVEL)
#define SPT_MATERIAL_SAMPLE_NORMAL(texture, sampler, uv) SPT_MATERIAL_SAMPLE(texture, sampler, uv)
#define SPT_MATERIAL_SAMPLE_LEVEL(texture, sampler, uv, level) SampleLevel(texture, sampler, uv, level)

#elif defined(SPT_MATERIAL_SAMPLE_CUSTOM_DERIVATIVES)

#define SPT_MATERIAL_SAMPLE(texture, sampler, coord) SampleGrad(texture, sampler, coord.uv, coord.duv_dx, coord.duv_dy)
#define SPT_MATERIAL_SAMPLE_NORMAL(texture, sampler, coord) SPT_MATERIAL_SAMPLE(texture, sampler, coord)
#define SPT_MATERIAL_SAMPLE_LEVEL(texture, sampler, coord, level) SampleLevel(texture, sampler, coord.uv, level)

#else

#define SPT_MATERIAL_SAMPLE(texture, sampler, uv) Sample(texture, sampler, uv)
#define SPT_MATERIAL_SAMPLE_NORMAL(texture, sampler, uv) SampleNormal(texture, sampler, uv)
#define SPT_MATERIAL_SAMPLE_LEVEL(texture, sampler, uv, level) SampleLevel(texture, sampler, uv, level)

#endif

#endif // MATERIAL_INTERFACE_HLSLI
