#pragma once

#include "SculptorCoreTypes.h"
#include "ShaderStructs/ShaderStructs.h"
#include "Bindless/BindlessTypes.h"


namespace spt::rsc
{

enum class ELocalLightFlags : Uint32
{
	None                   = 0u,
	ContributeToDI         = BIT(0u),
	ContributeToScattering = BIT(1u),

	Default = ContributeToScattering | ContributeToDI
};


BEGIN_SHADER_STRUCT(DirectionalLightGPUData)
	SHADER_STRUCT_FIELD(math::Vector3f, illuminance) // Lux
	SHADER_STRUCT_FIELD(Real32,         sunDiskLuminanceScale) // 1 / disk solid angle
	SHADER_STRUCT_FIELD(math::Vector3f, direction)
	SHADER_STRUCT_FIELD(Real32,         sunShadingDiskCos)
	SHADER_STRUCT_FIELD(Real32,         sunShadingDiskSin)
	SHADER_STRUCT_FIELD(Real32,         sunDiskCos)
	SHADER_STRUCT_FIELD(math::Vector3f, outerSpaceIlluminance) // Lux
	SHADER_STRUCT_FIELD(Uint32,         firstShadowCascadeIdx)
	SHADER_STRUCT_FIELD(Uint32,         shadowCascadesNum)
END_SHADER_STRUCT();


enum class ELocalLightType : Uint32
{
	PointLight,
	SpotLight,
	NUM
};


BEGIN_SHADER_STRUCT(LocalLightGPUData)
	SHADER_STRUCT_FIELD(Uint32,                         type)
	SHADER_STRUCT_FIELD(math::Vector3f,                 color)
	SHADER_STRUCT_FIELD(Real32,                         luminousPower) // Lumens
	SHADER_STRUCT_FIELD(math::Vector3f,                 location)
	SHADER_STRUCT_FIELD(Real32,                         range)
	SHADER_STRUCT_FIELD(Uint32,                         shadowMapFirstFaceIdx)
	SHADER_STRUCT_FIELD(Uint32,                         flags)
	SHADER_STRUCT_FIELD(gfx::ConstSRVTexture2D<Real32>, iesProfile)
	SHADER_STRUCT_FIELD(math::Vector4f,                 worldToLight) // Quaternion, light forward
	// Spot only begin
	SHADER_STRUCT_FIELD(math::Vector3f, direction)
	SHADER_STRUCT_FIELD(Real32,         halfAngleCos)
	SHADER_STRUCT_FIELD(Real32,         halfAngleTan)
	SHADER_STRUCT_FIELD(Real32,         boundingSphereRadius)
	SHADER_STRUCT_FIELD(Real32,         lightAngleScale)
	SHADER_STRUCT_FIELD(Real32,         lightAngleOffset)
	// Spot only end
END_SHADER_STRUCT();


// Illuminance in the atmosphere
struct DirectionalLightIlluminance
{
	// Both values in lux
	math::Vector3f outerSpaceIlluminance;
	math::Vector3f illuminance; // based on atmosphere transmittance in the direction of the light
};


struct DirectionalLightData
{
	math::Vector3f color = math::Vector3f::Ones();

	// Illuminance in lux
	Real32 zenithIlluminance = 1.f;

	math::Vector3f direction      = -math::Vector3f::UnitZ();
	Real32         lightConeAngle = 0.f;

	// Multiplier applied only for visible sun disk
	Real32 sunDiskAngleMultiplier = 1.f;
};


struct PointLightData
{
	math::Vector3f color = math::Vector3f::Ones();

	// Luminous power in lumens
	Real32 luminousPower = 1.f;

	math::Vector3f    location = math::Vector3f::Zero();
	Real32            radius   = 1.f;
	math::Quaternionf rotation = math::Quaternionf::Identity();

	ELocalLightFlags flags = ELocalLightFlags::Default;

	lib::SharedPtr<rdr::TextureView> iesProfileTexture;
};


struct SpotLightData
{
	math::Vector3f	color = math::Vector3f::Ones();

	// Luminous power in lumens
	Real32 luminousPower = 1.f;

	math::Vector3f    location       = math::Vector3f::Zero();
	math::Quaternionf rotation       = math::Quaternionf::Identity(); // Spot direction is local +X
	Real32            range          = 1.f;
	Real32            innerHalfAngle = 22.5f;
	Real32            outerHalfAngle = 45.f;

	ELocalLightFlags flags = ELocalLightFlags::Default;

	lib::SharedPtr<rdr::TextureView> iesProfileTexture;
};


struct GPUDataBuilder
{
public:

	static DirectionalLightGPUData CreateDirectionalLightGPUData(const DirectionalLightData& lightData, const DirectionalLightIlluminance& illuminance)
	{
		DirectionalLightGPUData gpuData;
		gpuData.illuminance           = illuminance.illuminance;
		gpuData.outerSpaceIlluminance = illuminance.outerSpaceIlluminance;
		gpuData.direction             = lightData.direction;
		gpuData.sunShadingDiskCos     = std::cos(lightData.lightConeAngle);
		gpuData.sunShadingDiskSin     = std::sin(lightData.lightConeAngle);
		const Real32 sunDiskAngle = lightData.lightConeAngle * lightData.sunDiskAngleMultiplier;
		SPT_CHECK(sunDiskAngle > 0.f);
		// Solid angle of the disc is 2pi * (1 - cos(angle)) = 4pi * sin^2(angle / 2). The second form keeps float precision for tiny angles
		const Real32 sunDiskHalfAngleSin = std::sin(0.5f * sunDiskAngle);
		const Real32 sunDiskSolidAngle   = 4.f * math::Pi<Real32> * sunDiskHalfAngleSin * sunDiskHalfAngleSin;
		gpuData.sunDiskCos            = std::cos(sunDiskAngle);
		gpuData.sunDiskLuminanceScale = 1.f / sunDiskSolidAngle; // Disc luminance = illuminance / solid angle
		return gpuData;
	}

	static LocalLightGPUData CreatePointLightGPUData(const PointLightData& lightData)
	{
		SPT_CHECK(std::abs(lightData.rotation.norm() - 1.f) < 0.001f);

		LocalLightGPUData gpuData;
		gpuData.type          = static_cast<Uint32>(ELocalLightType::PointLight);
		gpuData.color         = lightData.color;
		gpuData.luminousPower = lightData.luminousPower;
		gpuData.location      = lightData.location;
		gpuData.range         = lightData.radius;
		gpuData.iesProfile    = lightData.iesProfileTexture;
		gpuData.flags         = static_cast<Uint32>(lightData.flags);
		gpuData.worldToLight  = lightData.rotation.conjugate().coeffs();
		return gpuData;
	}

	static LocalLightGPUData CreateSpotLightGPUData(const SpotLightData& lightData)
	{
		SPT_CHECK(std::abs(lightData.rotation.norm() - 1.f) < 0.001f);

		const Real32 innerAngleRadians = math::Utils::DegreesToRadians(lightData.innerHalfAngle);
		const Real32 outerAngleRadians = math::Utils::DegreesToRadians(lightData.outerHalfAngle);

		const Real32 innerAngleCos = std::cos(innerAngleRadians);
		const Real32 outerAngleCos = std::cos(outerAngleRadians);

		// https://bartwronski.com/2017/04/13/cull-that-cone/
		Real32 boundingSphereRadius;
		if (lightData.outerHalfAngle < 45.f)
		{
			boundingSphereRadius = lightData.range / (2.f * outerAngleCos);
		}
		else if (lightData.outerHalfAngle < 90.f)
		{
			boundingSphereRadius = lightData.range * std::sin(outerAngleRadians);
		}
		else
		{
			boundingSphereRadius = lightData.range;
		}

		LocalLightGPUData gpuData;
		gpuData.type                 = static_cast<Uint32>(ELocalLightType::SpotLight);
		gpuData.color                = lightData.color;
		gpuData.luminousPower        = lightData.luminousPower;
		gpuData.location             = lightData.location;
		gpuData.range                = lightData.range;
		gpuData.direction            = lightData.rotation * math::Vector3f::UnitX();
		gpuData.worldToLight         = lightData.rotation.conjugate().coeffs();
		gpuData.iesProfile           = lightData.iesProfileTexture;
		gpuData.flags                = static_cast<Uint32>(lightData.flags);
		gpuData.halfAngleCos         = outerAngleCos;
		gpuData.halfAngleTan         = std::tan(outerAngleRadians);
		gpuData.boundingSphereRadius = boundingSphereRadius;
		gpuData.lightAngleScale      = 1.f / std::max(0.001f, (innerAngleCos - outerAngleCos));
		gpuData.lightAngleOffset     = -outerAngleCos * gpuData.lightAngleScale;

		return gpuData;
	}
};

} // spt::rsc
