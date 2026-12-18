#pragma once

#include "SculptorCoreTypes.h"
#include "RHICore/RHITextureTypes.h"
#include "Transfers/GPUDeferredCommandsQueueTypes.h"
#include "ResourcePath.h"


namespace spt::rdr
{
class TextureView;
struct RendererResourceName;
} // spt::rdr


namespace spt::as
{

struct DDCLoadedBin;

struct MaterialTextureMipDefinition
{
	Uint32 dataOffset = 0u;
	Uint32 dataSize   = 0u;
};


struct MaterialTextureDefinition
{
	static constexpr Uint32 s_maxMipLevelsNum = 14u;

	math::Vector2u resolution   = math::Vector2u::Zero();
	Uint32 mipLevelsNum         = 0u;
	rhi::EFragmentFormat format = rhi::EFragmentFormat::None;
	MaterialTextureMipDefinition mipLevels[s_maxMipLevelsNum];
};


struct PBRMaterialDataHeader
{
	math::Vector3f baseColorFactor = math::Vector3f::Ones();
	Real32 metallicFactor          = 0.f;
	Real32 roughnessFactor         = 0.f;
	math::Vector3f emissionFactor  = math::Vector3f::Zero();
	Real32 maxDepthCm              = 0.f;
	Real32 clearCoatWeight         = 0.f;
	Real32 clearCoatRoughness      = 0.f;
	math::Vector3f clearCoatTint   = math::Vector3f::Ones();

	ResourcePathID detailMaterialPathID = InvalidResourcePathID;
	math::Vector2f detailUVScale        = math::Vector2f::Ones();
	math::Vector2f detailUVOffset       = math::Vector2f::Zero();

	Uint8 doubleSided    = 0u;
	Uint8 customOpacity  = 0u;
	Uint8 transparent    = 0u;
	Uint8 contributeToDI = 0u;

	MaterialTextureDefinition baseColorTexture;
	MaterialTextureDefinition metallicRoughnessTexture;
	MaterialTextureDefinition roughnessTexture;
	MaterialTextureDefinition normalsTexture;
	MaterialTextureDefinition emissiveTexture;
	MaterialTextureDefinition alphaTexture;
	MaterialTextureDefinition depthTexture;
	MaterialTextureDefinition occlusionTexture;
	MaterialTextureDefinition displacementTexture;
};


struct DecalMaterialDataHeader
{
	Uint32 blendMode = 0u;

	math::Vector3f baseColorFactor = math::Vector3f::Ones();
	math::Vector3f emissionFactor  = math::Vector3f::Zero();
	Real32 metallicFactor          = 0.f;
	Real32 roughnessFactor         = 0.f;
	Real32 clearCoatWeight         = 0.f;
	Real32 clearCoatRoughness      = 0.f;
	math::Vector3f clearCoatTint   = math::Vector3f::Ones();

	Real32 colorAlphaFactor     = 0.f;
	Real32 normalsAlphaFactor   = 0.f;
	Real32 roughnessAlphaFactor = 0.f;
	Real32 clearCoatAlphaFactor = 0.f;

	MaterialTextureDefinition baseColorTexture;
	MaterialTextureDefinition emissiveTexture;
	MaterialTextureDefinition metallicRoughnessTexture;
	MaterialTextureDefinition normalsTexture;
	MaterialTextureDefinition occlusionTexture;
	MaterialTextureDefinition normalsColorAlphaTexture;
	MaterialTextureDefinition roughnessClearCoatAlphaTexture;
};

class MaterialTextureUploadRequest : public gfx::GPUDeferredUploadRequest
{
public:

	MaterialTextureUploadRequest() = default;

	// Begin GPUDeferredUploadRequest overrides
	virtual void EnqueueUploads() override;
	// End GPUDeferredUploadRequest overrides
	
	lib::SharedPtr<rdr::TextureView> dstTextureView;
	const MaterialTextureDefinition* textureDef = nullptr;
	lib::MTHandle<DDCLoadedBin>      blob;
};


lib::SharedPtr<rdr::TextureView> CreateMaterialTexture(const rdr::RendererResourceName& name, const MaterialTextureDefinition& textureDef, lib::MTHandle<DDCLoadedBin> blob);

} // spt::as
