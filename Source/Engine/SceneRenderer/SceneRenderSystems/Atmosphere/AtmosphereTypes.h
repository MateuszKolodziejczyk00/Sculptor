#pragma once

#include "SculptorCoreTypes.h"
#include "ShaderStructs/ShaderStructs.h"
#include "RGResources/RGResourceHandles.h"
#include "Lights/LightTypes.h"


namespace spt::rdr
{
class Buffer;
class TextureView;
} // spt::rdr


namespace spt::rsc
{

BEGIN_SHADER_STRUCT(AerialPerspectiveParams)
	SHADER_STRUCT_FIELD(math::Vector3u, resolution)
	SHADER_STRUCT_FIELD(Real32,         nearPlane)
	SHADER_STRUCT_FIELD(math::Vector3f, rcpResolution)
	SHADER_STRUCT_FIELD(Real32,         farPlane)
	SHADER_STRUCT_FIELD(Real32,         distanceScale)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(AtmosphereParams)
	SHADER_STRUCT_FIELD(Uint32, directionalLightsNum)
	
	SHADER_STRUCT_FIELD(Real32, groundRadiusMM)
	SHADER_STRUCT_FIELD(Real32, atmosphereRadiusMM)

	SHADER_STRUCT_FIELD(Real32, mieScattering)

	SHADER_STRUCT_FIELD(math::Vector3f, groundAlbedo)

	SHADER_STRUCT_FIELD(Real32, mieAbsorption)

	SHADER_STRUCT_FIELD(math::Vector3f, rayleighScattering)
	SHADER_STRUCT_FIELD(Real32, rayleighAbsorption)

	SHADER_STRUCT_FIELD(math::Vector3f, ozoneAbsorption)

	SHADER_STRUCT_FIELD(math::Vector3f, transmittanceAtZenith)

	SHADER_STRUCT_FIELD(AerialPerspectiveParams, aerialPerspectiveParams)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(SceneAtmosphereData)
	SHADER_STRUCT_FIELD(AtmosphereParams,                  atmosphereParams)
	SHADER_STRUCT_FIELD(DirectionalLightGPUData,           mainDirectionalLight)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector3f>, transmittanceLUT)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector3f>, multiScatteringLUT)
END_SHADER_STRUCT();


struct AtmosphereContext
{
	rdr::GPUPtr<AtmosphereParams> atmosphereParams;

	lib::SharedPtr<rdr::Buffer> directionalLightsBuffer;

	lib::SharedPtr<rdr::TextureView> transmittanceLUT;

	lib::SharedPtr<rdr::TextureView> multiScatteringLUT;

	std::optional<DirectionalLightGPUData> mainDirectionalLight;
};


namespace atmosphere_utils
{

math::Vector3f ComputeTransmittanceAtZenith(const AtmosphereParams& atmosphere);

DirectionalLightIlluminance ComputeDirectionalLightIlluminanceInAtmosphere(const AtmosphereParams& atmosphere, math::Vector3f lightDirection, math::Vector3f illuminanceGroundAtZenith, Real32 lightConeAngleRadians);

} // atmosphere_utils

} // spt::rsc
