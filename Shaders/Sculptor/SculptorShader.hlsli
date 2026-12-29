#ifndef SCULPTOR_SHADER_HLSLI
#define SCULPTOR_SHADER_HLSLI

#include "Hashing.hlsli"

#define SPT_SINGLE_ARG(...) __VA_ARGS__

#define IDX_NONE_32 0xffffffff
#define IDX_NONE_8  0xff

#define FLOAT_MAX 3.402823466e+38
#define HALF_MAX 65504.f

#define PI 3.14159265359
#define INV_PI 0.31830988618

#define TWO_PI 6.28318530718
#define INV_TWO_PI 0.15915494309

#define SPT_GOLDEN_RATIO 1.61803398875


#define SPT_NAN (0.f / 0.f)


#define SMALL_NUMBER 1.e-6f

#define POM_MAX_DEPTH_OFFSET_CM 6.f


// Offset due to 16.8 fixed point rounding in texture fetches
// In theory it might be different on some GPUs, but in practice almost every GPU seems to use 8 bits
// See: https://www.reedbeta.com/blog/texture-gathers-and-coordinate-precision/
#define SPT_SUB_PIXEL_PRECITION_OFFSET (1.f / 512.f)


#define IN
#define OUT
#define INOUT

#define ZERO_VECTOR     (float3(0.f, 0.f, 0.f))

#define FORWARD_VECTOR  (float3(1.f, 0.f, 0.f))
#define RIGHT_VECTOR    (float3(0.f, 1.f, 0.f))
#define UP_VECTOR       (float3(0.f, 0.f, 1.f))

#define RT_INSTANCE_FLAG_NONE        0x0
#define RT_INSTANCE_FLAG_OPAQUE      0x1
#define RT_INSTANCE_FLAG_TRANSPARENT 0x2
#define RT_INSTNACE_FLAG_ALL         0xFF


#include "BindlessTypes.hlsli"
#include "GlobalShaderResources.hlsli"


#if defined(SPT_META_PARAM_DEBUG_FEATURES)

#define SPT_ENABLE_CHECKS true

#include "Debug/DebugMessage.hlsli"
#include "Debug/GPUDebugRenderer.hlsli"
#include "Debug/DebugScreen.hlsli"

#else

#define SPT_DEBUG_PRINTF(...)
#define SPT_CHECK_MSG(...)
#define SPT_CHECK(...)
#define SPT_ENABLE_CHECKS false

#endif // defined(SPT_META_PARAM_DEBUG_FEATURES)

#if defined(SPT_RT_GENERATION_SHADER) || defined(SPT_RT_ANY_HIT_SHADER) || defined(SPT_RT_CLOSEST_HIT_SHADER) || defined(SPT_RT_MISS_SHADER) || defined(SPT_RT_INTERSECTION_SHADER)
#define SPT_RAY_TRACING_SHADER 1
#else
#define SPT_RAY_TRACING_SHADER 0
#endif


#define SPT_NAMED_DESCRIPTOR(name, access) \
struct Accessor_##name : INamedBuffer \
{ \
	static uint Get() \
	{ \
		return access; \
	} \
};


interface IWeightable
{
	[mutating]
	void Accumulate(This value, float weight);

	[mutating]
	void Normalize(float weight);

	static This Lerp(This a, This b, float t)
	{
		This result = Zero<This>();
		result.Accumulate(a, 1.0f - t);
		result.Accumulate(b, t);
		return result;
	}
};


extension float : IWeightable
{
	[mutating]
	void Accumulate(float value, float weight)
	{
		this += value * weight;
	}

	[mutating]
	void Normalize(float weight)
	{
		this /= weight;
	}
};

extension float2 : IWeightable
{
	[mutating]
	void Accumulate(float2 value, float weight)
	{
		this += value * weight;
	}

	[mutating]
	void Normalize(float weight)
	{
		this /= weight;
	}
};

extension float3 : IWeightable
{
	[mutating]
	void Accumulate(float3 value, float weight)
	{
		this += value * weight;
	}

	[mutating]
	void Normalize(float weight)
	{
		this /= weight;
	}
};

extension float4 : IWeightable
{
	[mutating]
	void Accumulate(float4 value, float weight)
	{
		this += value * weight;
	}

	[mutating]
	void Normalize(float weight)
	{
		this /= weight;
	}
};


TType DefaultValue<TType>()
{
	TType value = {};
	return value;
}


TType Zero<TType>()
{
	TType value = {};
	return value;
}


struct TextureCoord
{
	static TextureCoord Zero()
	{
		TextureCoord coord;
		coord.uv     = 0.f;
		coord.duv_dx = 0.f;
		coord.duv_dy = 0.f;
		return coord;
	}

	float2 uv;
	float2 duv_dx;
	float2 duv_dy;
};


TType Pow2<TType : IArithmetic>(TType val)
{
    return val * val;
}

TType Pow3<TType : IArithmetic>(TType val)
{
    return Pow2(val) * val;
}

TType Pow4<TType : IArithmetic>(TType val)
{
	const TType p2 = Pow2(val);
    return Pow2(p2);
}

TType Pow5<TType : IArithmetic>(TType val)
{
    return Pow4(val) * val;
}

TType Pow8<TType : IArithmetic>(TType val)
{
    const TType p4 = Pow4(val);
	return Pow2(p4);
}

TType Pow16<TType : IArithmetic>(TType val)
{
    const TType p4 = Pow4(val);
	return Pow4(p4);
}

TType Pow32<TType : IArithmetic>(TType val)
{
    const TType p4 = Pow4(val);
	return Pow8(p4);
}

TType Pow64<TType : IArithmetic>(TType val)
{
    const TType p8 = Pow8(val);
	return Pow8(p8);
}

T Dist2<let N : int, T : __BuiltinFloatingPointType>(in vector<T, N> a, in vector<T, N> b)
{
    const vector<T, N> d = b - a;
    return dot<T, N>(d, d);
}

T Dist<let N : int, T : __BuiltinFloatingPointType>(in vector<T, N> a, in vector<T, N> b)
{
    return sqrt(Dist2<N, T>(a, b));
}

void Swap<TType>(inout TType a, inout TType b)
{
	TType temp = a;
	a = b;
	b = temp;
}

bool IsNearlyZero(in float value, in float epsilon = 0.000001f)
{
	return abs(value) < epsilon;
}

bool AreNearlyEqual(in float a, in float b, in float epsilon = 0.000001f)
{
	return abs(a - b) < epsilon;
}

bool3 AreNearlyEqual(in float3 a, in float3 b, in float epsilon = 0.000001f)
{
	return abs(a - b) < epsilon;
}

// Keeps value finite when stored as half float
float3 ClampToHalf(float3 val)
{
	return min(val, HALF_MAX);
}


float Luminance(float3 color)
{
    return dot(color, float3(0.2126729, 0.7151522, 0.0721750));
}


half Luminance(half3 color)
{
    return dot(color, half3(0.2126729, 0.7151522, 0.0721750));
}


float AverageComponent(in float3 value)
{
	return (value.x + value.y + value.z) / 3.f;
}


float MaxComponent(in float2 value)
{
    return max(value.x, value.y);
}


float MaxComponent(in float3 value)
{
    return max(value.x, max(value.y, value.z));
}


float MaxComponent(in float4 value)
{
    return max(value.x, max(value.y, max(value.z, value.w)));
}


float MinComponent(in float3 value)
{
	return min(value.x, min(value.y, value.z));
}


float MinComponent(in float4 value)
{
	return min(value.x, min(value.y, min(value.z, value.w)));
}


TType Lerp<TType : __BuiltinFloatingPointType>(TType a, TType b, TType t)
{
	return a + (b - a) * t;
}


TType RemapNoClamp<TType : __BuiltinFloatingPointType>(TType value, TType inputMin, TType inputMax, TType outputMin, TType outputMax)
{
	const TType t = (value - inputMin) / (inputMax - inputMin);
	return Lerp(outputMin, outputMax, t);
}


TType Remap<TType : __BuiltinFloatingPointType>(TType value, TType inputMin, TType inputMax, TType outputMin, TType outputMax)
{
	value = clamp(value, inputMin, inputMax);
	const TType t = (value - inputMin) / (inputMax - inputMin);
	return Lerp(outputMin, outputMax, t);
}

float S_Curve(float x, float steepness)
{
    const float val = x * 2.f - 1.f;
    return saturate((atan(val * steepness) / atan(steepness)) * 0.5f + 0.5f);
}


float3 FibbonaciSphereDistribution(in int i, in int num)
{
    const float b = (sqrt(5.f) * 0.5f + 0.5f) - 1.f;
    float phi = 2.f * PI * frac(i * b);
    float cosTheta = 1.f - (2.f * i + 1.f) * (1.f / num);
    float sinTheta = sqrt(saturate(1.f - (cosTheta * cosTheta)));

    return float3((cos(phi) * sinTheta), (sin(phi) * sinTheta), cosTheta);
}

float RadicalInverse_VdC(in uint bits) 
{
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10; // / 0x100000000
}

float2 Hammersley(in uint i, in uint N)
{
    return float2(float(i)/float(N), RadicalInverse_VdC(i));
}  

// Octahedron mapping =========================================================================

float SignNotZero(float v)
{
    return (v >= 0.f) ? 1.f : -1.f;
}


float2 SignNotZero(float2 v)
{
    return float2(SignNotZero(v.x), SignNotZero(v.y));
}

// Complex numbers

float2 ComplexMultiply(in float2 rhs, in float2 lhs)
{
    return float2(rhs.x * lhs.x - rhs.y * lhs.y, rhs.x * lhs.y + rhs.y * lhs.x);
}


float GaussianBlurWeight(int x, float sigma)
{
    const float sigmaSquared = Pow2(sigma);
    return exp(-0.5f * Pow2(x) / sigmaSquared) / (sqrt(2.f * PI * sigmaSquared));
}


bool HasAllBits(in uint value, in uint requiredBits)
{
	return (value & requiredBits) == requiredBits;
}

// Based on Playdead TAA:
// https://gdcvault.com/play/1022970/Temporal-Reprojection-Anti-Aliasing-in
float3 ClipAABB(in float3 aabb_min, in float3 aabb_max, in float3 value)
{
    const float3 p_clip = 0.5 * (aabb_max + aabb_min);
    const float3 e_clip = 0.5 * (aabb_max - aabb_min);
    const float3 v_clip = value - p_clip;
    const float3 v_unit = v_clip.xyz / e_clip;
    const float3 a_unit = abs(v_unit);
    const float ma_unit = max(a_unit.x, max(a_unit.y, a_unit.z));

    if (ma_unit > 1.0)
    {
        return p_clip + v_clip / ma_unit;
    }
    else
    {
        return value;
    }
}


float3x3 Diag(float3 v)
{
	return float3x3(
		v.x, 0.f, 0.f,
		0.f, v.y, 0.f,
		0.f, 0.f, v.z
	);
}


float4 BlendOver(float4 src, float4 dst)
{
	return float4(src.rgb * src.a + dst.rgb * (1.f - src.a), (1.f - (1.f - src.a) * (1.f - dst.a)));
}


float3x3 WorldToTangentFrame(in float3 normal)
{
	const float3 tangent   = normalize(abs(dot(normal, UP_VECTOR)) > 0.9f ? cross(normal, RIGHT_VECTOR) : cross(normal, UP_VECTOR));
	const float3 bitangent = cross(normal, tangent);

	return float3x3(tangent, bitangent, normal);
}


float3x3 TangentFrameToWorld(in float3 normal)
{
	return transpose(WorldToTangentFrame(normal));
}

#endif // SCULPTOR_SHADER_HLSLI
