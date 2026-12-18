#ifndef SPT_MATERIAL_TYPES_HLSLI
#define SPT_MATERIAL_TYPES_HLSLI

// Must match mat::constants::invalidMaterialDataID
#define SPT_INVALID_MATERIAL_DATA_ID 0xFFFF


struct MaterialEvaluationParameters
{
	float3  normal;

	float3  tangent;
	float3  bitangent;
	bool    hasTangent;

#ifdef SPT_MATERIAL_SAMPLE_CUSTOM_DERIVATIVES
	TextureCoord uv;
#else
	float2  uv;
#endif // SPT_MATERIAL_SAMPLE_CUSTOM_DERIVATIVES

	float3  worldLocation;
	
	float4  clipSpace;
};


struct CustomOpacityOutput
{
	bool shouldDiscard;
};


struct MaterialEvaluationOutput
{
	float3  shadingNormal;
	float3  geometryNormal;

	float   roughness;

	float3  baseColor;
	float   metallic;

	float   clearCoatWeight;
	float   clearCoatRoughness;
	float3  clearCoatTint;

	float   occlusion;

	float3  emissiveColor;
};


float3 ComputeClearCoatTransmittance(in float3 tint, in float weight)
{
	return lerp(1.f, tint, weight);
}

#endif // SPT_MATERIAL_TYPES_HLSLI
