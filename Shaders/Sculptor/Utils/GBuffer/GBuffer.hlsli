#ifndef GBUFFER_HLSLI
#define GBUFFER_HLSLI

#include "Utils/Quaternion.hlsli"
#include "Utils/SceneViewUtils.hlsli"
#include "Shading/Shading.hlsli"


#define GBUFFER_FLAG_TANGENT_FRAME_INVERSE_HANDEDNESS 0x1


// 0 - 4 bytes [baseColor - 24bits] [metallic - 8bits]
// 1 - 4 bytes [tangent frame - 32bits]
// 2 - 2 bytes [roughness - 16 its]
// 3 - 4 bytes [emissive - 32bits]
// 4 - 1 byte  [flags - 8bits] - 0: tangent frame handedness, other bits are reserved

struct GBufferOutput
{
	float4 gBuffer0;
	float4 gBuffer1;
	float4 gBuffer2;
	float3 gBuffer3;
	uint   gBuffer4;
};


struct GBufferInput
{
	SRVTexture2D<float4> gBuffer0;
	SRVTexture2D<float4> gBuffer1;
	SRVTexture2D<float4> gBuffer2;
	SRVTexture2D<float3> gBuffer3;
	SRVTexture2D<uint>   gBuffer4;
};


struct GBufferData
{
	float3 baseColor;
	float  metallic;
	float3 normal;
	float3 tangent;
	float3 bitangent;
	float  roughness;
	float  clearCoatWeight;
	float  clearCoatRoughness;
	float3 emissive;
};


GBufferData DecodeGBuffer(in GBufferInput input, in uint3 pixel)
{
	GBufferData data;

	const uint flags = input.gBuffer4.Load(pixel);

	float tangentFrameHandedness = flags & GBUFFER_FLAG_TANGENT_FRAME_INVERSE_HANDEDNESS ? -1.0f : 1.0f;
	const Quaternion tangentFrame = UnpackQuaternion(input.gBuffer1.Load(pixel));
	float3x3 tangentFrameMatrix = QuatTo3x3(tangentFrame);
	tangentFrameMatrix[1] *= tangentFrameHandedness;

	const float4 baseColorMetallic = input.gBuffer0.Load(pixel);

	const float4 gbuffer2 = input.gBuffer2.Load(pixel);

	data.baseColor          = baseColorMetallic.rgb;
	data.metallic           = baseColorMetallic.a;
	data.normal             = tangentFrameMatrix[2];
	data.tangent            = tangentFrameMatrix[0];
	data.bitangent          = tangentFrameMatrix[1];
	data.roughness          = gbuffer2.x;
	data.clearCoatWeight    = gbuffer2.y;
	data.clearCoatRoughness = gbuffer2.z;
	data.emissive           = input.gBuffer3.Load(pixel);

	return data;
}


float3 DecodeGBufferNormal(in float4 tangentFrame)
{
	return QuatTo3x3(UnpackQuaternion(tangentFrame))[2];
}


GBufferOutput EncodeGBuffer(in GBufferData data)
{
	GBufferOutput output;

	uint flags = 0;

	// Normal mapped normal is not perpendicular to the mesh tangent. Quaternion can store only perpendicular axes, so it would decode to a different normal
	const float3 tangent   = normalize(data.tangent - data.normal * dot(data.tangent, data.normal));
	const float3 bitangent = cross(data.normal, tangent);

	const bool invertBitangent = dot(data.bitangent, bitangent) < 0.0f;
	if(invertBitangent)
	{
		flags |= GBUFFER_FLAG_TANGENT_FRAME_INVERSE_HANDEDNESS;
	}

	const Quaternion tangentFrame = QuatFrom3x3(float3x3(tangent, bitangent, data.normal));
	const float4 packedTangentFrame = PackQuaternion(tangentFrame);

	output.gBuffer0 = float4(data.baseColor, data.metallic);
	output.gBuffer1 = packedTangentFrame;
	output.gBuffer2 = float4(data.roughness, data.clearCoatWeight, data.clearCoatRoughness, 0.f);
	output.gBuffer3 = data.emissive;
	output.gBuffer4 = flags;

	return output;
}


struct SurfaceInfo
{
	float3 location;
	float2 uv;
	float  depth;
	float4 baseColorMetallic;
	float3 diffuseColor;
	float3 specularColor;
	float3 normal;
	float3 tangent;
	float3 bitangent;
	float  roughness;
	float  clearCoatWeight;
	float  clearCoatRoughness;
	float3 emissive;

	ShadedSurface GetShadingSurface()
	{
		ShadedSurface surface;
		surface.normal             = normal;
		surface.roughness          = roughness;
		surface.clearCoatWeight    = clearCoatWeight;
		surface.clearCoatRoughness = clearCoatRoughness;
		surface.albedo             = diffuseColor;
		surface.f0                 = specularColor;

		return surface;
	}
};


[[shader_struct(GPUGBuffer)]]

#ifdef PARAM_GPURenderView

extension GPUGBuffer
{
	uint2 GetResolution()
	{
		return resolution;
	}

	float3 GetWorldLocation(in uint2 coords)
	{
		const float2 uv = float2(coords + 0.5f) * pixelSize;
		const float d = depth.Load(coords);
		const float3 ndc = float3(uv * 2.f - 1.f, d);
		return NDCToWorldSpace(ndc, VIEW->sceneView);
	}

	float3 GetWorldNormal(in uint2 coords)
	{
		return DecodeGBufferNormal(gBuffer1.Load(uint3(coords, 0u)));
	}

	GBufferData GetGBufferData(in uint2 coords)
	{
		GBufferInput inputTextures;
		inputTextures.gBuffer0 = gBuffer0;
		inputTextures.gBuffer1 = gBuffer1;
		inputTextures.gBuffer2 = gBuffer2;
		inputTextures.gBuffer3 = gBuffer3;
		inputTextures.gBuffer4 = gBuffer4;

		return DecodeGBuffer(inputTextures, uint3(coords, 0u));
	}

	SurfaceInfo GetSurfaceInfo(in uint2 coords)
	{
		const GBufferData gBufferData = GetGBufferData(coords);

		const float2 uv = float2(coords + 0.5f) * pixelSize;
		const float d = depth.Load(coords);
		const float3 ndc = float3(uv * 2.f - 1.f, d);
		const float3 location = NDCToWorldSpace(ndc, VIEW->sceneView);

		SurfaceInfo surfaceInfo;
		surfaceInfo.location           = location;
		surfaceInfo.uv                 = uv;
		surfaceInfo.depth              = d;
		surfaceInfo.baseColorMetallic  = float4(gBufferData.baseColor, gBufferData.metallic);
		surfaceInfo.normal             = gBufferData.normal;
		surfaceInfo.tangent            = gBufferData.tangent;
		surfaceInfo.bitangent          = gBufferData.bitangent;
		surfaceInfo.roughness          = gBufferData.roughness;
		surfaceInfo.clearCoatWeight    = gBufferData.clearCoatWeight;
		surfaceInfo.clearCoatRoughness = gBufferData.clearCoatRoughness;
		surfaceInfo.emissive           = gBufferData.emissive;

		ComputeSurfaceColor(gBufferData.baseColor, gBufferData.metallic, OUT surfaceInfo.diffuseColor, OUT surfaceInfo.specularColor);

		return surfaceInfo;
	}
};

typealias GBufferInterface = GPUGBuffer;

#endif // PARAM_GPURenderView

#endif // GBUFFER_HLSLI
