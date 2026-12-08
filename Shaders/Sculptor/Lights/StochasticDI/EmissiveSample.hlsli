#ifndef EMISSIVE_SAMPLE_HLSLI
#define EMISSIVE_SAMPLE_HLSLI


struct EmissiveSample
{
	float3 location;
	float3 normal;
	float3 luminance;
	float pdf_A;
};


#endif // EMISSIVE_SAMPLE_HLSLI
