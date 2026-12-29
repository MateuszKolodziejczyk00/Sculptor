#pragma once

#include "MaterialsMacros.h"
#include "SculptorCoreTypes.h"
#include "RHICore/RHIAllocationTypes.h"
#include "Utility/NamedType.h"
#include "MaterialTypes.h"
#include "ComponentsRegistry.h"
#include "MaterialShader.h"


namespace spt::mat
{

enum class EMaterialFlags : Flags32
{
	None          = 0,
	DoubleSided   = BIT(0),
	CustomOpacity = BIT(1),
	Transparent   = BIT(2),
	Emissive      = BIT(3),
};


struct MaterialShaderSourceComponent
{
	lib::HashedString shaderPath;
	lib::HashedString materialClass;

	lib::DynamicArray<lib::HashedString> macroDefinitions;
};
SPT_REGISTER_COMPONENT_TYPE(MaterialShaderSourceComponent, ecs::Registry);


template<typename TMaterialData, typename TFeature>
Uint16 GetMaterialFeatureID()
{
	constexpr Uint32 featureOffset = rdr::OffsetOfType<TMaterialData, TFeature>();
	if constexpr (featureOffset == idxNone<Uint32>)
	{
		return idxNone<Uint8>;
	}
	else
	{
		return static_cast<Uint16>(featureOffset);
	}
}


struct MaterialFeatures
{
	Uint16 emissiveDataID     = idxNone<Uint16>;
	Uint16 displacementDataID = idxNone<Uint16>;
};


struct MaterialStaticParameters
{
	MaterialStaticParameters()
		: customOpacity(false)
		, doubleSided(false)
		, transparent(false)
		, emissive(false)
	{ }

	Bool IsDataOnly() const
	{
		return !shader.materialShaderHandle;
	}

	MaterialShader shader;

	MaterialFeatures features;

	Uint8 customOpacity : 1;
	Uint8 doubleSided   : 1;
	Uint8 transparent   : 1;
	Uint8 emissive      : 1;
};


BEGIN_SHADER_STRUCT(MaterialDataHandle)
	SHADER_STRUCT_FIELD(Uint16, id)
END_SHADER_STRUCT()


struct MaterialProxyComponent
{
	MaterialProxyComponent()
	{ }

	Bool SupportsRayTracing() const
	{
		return true;
	}

	MaterialDataHandle GetMaterialDataHandle() const
	{
		const Uint64 materialDataOffset = materialDataSuballocation.GetOffset();
		SPT_CHECK((materialDataOffset & constants::materialDataAlignmentMask) == 0u);
		const Uint16 materialDataID = static_cast<Uint16>(materialDataOffset >> constants::materialDataAlignmentBits);
		SPT_CHECK((Uint64(materialDataID) << constants::materialDataAlignmentBits) == materialDataOffset);
		SPT_CHECK(materialDataID != constants::invalidMaterialDataID);
		return MaterialDataHandle{ materialDataID };
	}

	rhi::RHIVirtualAllocation materialDataSuballocation;

	MaterialStaticParameters params;
};


using MaterialHandle = ecs::EntityHandle;


BEGIN_SHADER_STRUCT(RTHitGroupPermutation)
	SHADER_STRUCT_FIELD(MaterialShader, SHADER)
END_SHADER_STRUCT()

} // spt::mat
