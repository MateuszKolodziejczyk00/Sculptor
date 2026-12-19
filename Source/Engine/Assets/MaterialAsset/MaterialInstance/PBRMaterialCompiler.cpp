#include "PBRMaterialCompiler.h"
#include "CompiledMaterial.h"
#include "MaterialTexturesCompiler.h"
#include "MathUtils.h"
#include "Pipelines/PSOsLibraryTypes.h"
#include "RenderGraphResourcesPool.h"
#include "ThreadContext.h"
#include "Utils/TransfersUtils.h"
#include "Types/Texture.h"
#include "ResourcesManager.h"
#include "RenderGraphBuilder.h"
#include "PBRMaterialInstance.h"
#include "DecalMaterialCompiler.h"
#include "Bindless/BindlessTypes.h"
#include "Loaders/GLTF.h"
#include "AssetsSystem.h"


SPT_DEFINE_LOG_CATEGORY(PBRMaterialCompiler, true);

namespace spt::as::material_compiler
{

BEGIN_SHADER_STRUCT(CompilePBRMaterialConstants)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector4f>, loadedBaseColor)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector2f>, loadedMetallicRoughness)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,         loadedRoughness)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector3f>, loadedNormals)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector4f>, loadedEmissive)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,         loadedDepth)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,         loadedDisplacement)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<Real32>,         rwAlpha)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector4f>, rwBaseColor)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector4f>, rwMetallicRoughness)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector2f>, rwNormals)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector4f>, rwEmissive)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<Real32>,         rwDepth)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<Real32>,         rwDisplacement)
	SHADER_STRUCT_FIELD(Real32,                            displacementScale)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(CompilePBRMaterialTexturesPSO, "Sculptor/Materials/CompilePBRMaterialTextures.hlsl", CompilePBRMaterialTexturesCS)


static void CompilePBRMaterialTextures(rg::RenderGraphBuilder& graphBuilder, math::Vector2u dispatchSize, const CompilePBRMaterialConstants& params)
{
	SPT_PROFILER_FUNCTION();

	const math::Vector3u dispatchGroupsNum(math::Utils::DivideCeil(dispatchSize.x(), 16u), math::Utils::DivideCeil(dispatchSize.y(), 16u), 1u);

	graphBuilder.Dispatch(RG_DEBUG_NAME("Compile PBR Material Textures"),
						  CompilePBRMaterialTexturesPSO::pso,
						  dispatchGroupsNum,
						  params);
}


struct PBRMaterialCompilationInput
{
	lib::SharedPtr<rdr::TextureView> baseColorTex;
	lib::SharedPtr<rdr::TextureView> metallicRoughnessTex;
	lib::SharedPtr<rdr::TextureView> roughnessTex;
	lib::SharedPtr<rdr::TextureView> normalsTex;
	lib::SharedPtr<rdr::TextureView> emissiveTex;

	math::Vector3f baseColorFactor = math::Vector3f::Ones();
	Real32 metallicFactor          = 0.f;
	Real32 roughnessFactor         = 1.f;
	math::Vector3f emissionFactor  = math::Vector3f::Zero();

	lib::SharedPtr<rdr::TextureView> depthTex;
	Real32 maxDepthCm = 0.f;

	Real32 clearCoatWeight    = 0.f;
	Real32 clearCoatRoughness = 0.f;
	math::Vector3f clearCoatTint = math::Vector3f::Ones();

	lib::SharedPtr<rdr::TextureView> displacementTex;
	Real32 displacementScale = 1.f;

	ResourcePathID detailMaterialPathID = InvalidResourcePathID;
	math::Vector2f detailUVScale        = math::Vector2f::Ones();
	math::Vector2f detailUVOffset       = math::Vector2f::Zero();

	Bool doubleSided    = true;
	Bool customOpacity  = false;
	Bool transparent    = false;
	Bool contributeToDI = true;
};


static lib::DynamicArray<Byte> CompilePBRMaterialImpl(const AssetInstance& asset, const PBRMaterialCompilationInput& compilationInput)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK_MSG(compilationInput.maxDepthCm > 0.f && compilationInput.maxDepthCm <= PBRMaterialDefinition::s_maxDepthLimitCm,
				  "MaxDepthCm must be in range (0, {}]. Material: {}", PBRMaterialDefinition::s_maxDepthLimitCm, asset.GetName().GetData());

	PBRMaterialDataHeader headerData;
	headerData.baseColorFactor      = compilationInput.baseColorFactor;
	headerData.metallicFactor       = compilationInput.metallicFactor;
	headerData.roughnessFactor      = compilationInput.roughnessFactor;
	headerData.emissionFactor       = compilationInput.emissionFactor;
	headerData.clearCoatWeight      = compilationInput.clearCoatWeight;
	headerData.clearCoatRoughness   = compilationInput.clearCoatRoughness;
	headerData.clearCoatTint        = compilationInput.clearCoatTint;
	headerData.maxDepthCm           = compilationInput.maxDepthCm;
	headerData.detailMaterialPathID = compilationInput.detailMaterialPathID;
	headerData.detailUVScale        = compilationInput.detailUVScale;
	headerData.detailUVOffset       = compilationInput.detailUVOffset;
	headerData.doubleSided          = compilationInput.doubleSided   ? 1u : 0u;
	headerData.customOpacity        = compilationInput.customOpacity ? 1u : 0u;
	headerData.transparent          = compilationInput.transparent   ? 1u : 0u;
	headerData.contributeToDI       = (compilationInput.emissionFactor != math::Vector3f::Zero() && compilationInput.contributeToDI) ? 1u : 0u;

	lib::DynamicArray<Byte> compiledData;

	const Bool usesAnyTexture = compilationInput.baseColorTex || compilationInput.metallicRoughnessTex || compilationInput.roughnessTex || compilationInput.normalsTex || compilationInput.emissiveTex || compilationInput.depthTex || compilationInput.displacementTex;

	if (usesAnyTexture)
	{
		TCX_SCRATCH_SCOPE();

		rg::RenderGraphResourcesPool renderResourcesPool;
		rg::RenderGraphBuilder graphBuilder(tcx::Scratch(), renderResourcesPool);

		math::Vector2u maxDimentions = math::Vector2u::Zero();

		const auto acquireRGTextures = [&](const lib::SharedPtr<rdr::TextureView>& texture, rhi::EFragmentFormat targetFormat) -> std::pair<rg::RGTextureViewHandle, rg::RGTextureViewHandle>
		{
			if (texture)
			{
				const rg::RGTextureViewHandle loadedTex = graphBuilder.AcquireExternalTextureView(texture);

				const math::Vector2u resolution = loadedTex->GetResolution2D();
				const Uint32 mipLevelsNum       = rhi::texture_utils::ComputeBlockCompressedMipsNumForResolution(resolution);
				const rg::RGTextureViewHandle tex = graphBuilder.CreateTextureView(RG_DEBUG_NAME(texture->GetRHI().GetName()), rg::TextureDef(resolution, targetFormat).SetMipLevelsNum(mipLevelsNum));

				maxDimentions = maxDimentions.cwiseMax(resolution);

				return std::make_pair(loadedTex, tex);
			}

			return {};
		};

		const auto [loadedBaseColor, baseColor]                 = acquireRGTextures(compilationInput.baseColorTex,         rhi::EFragmentFormat::RGBA8_UN_Float);
		const auto [loadedEmissive, emissive]                   = acquireRGTextures(compilationInput.emissiveTex,          rhi::EFragmentFormat::RGBA8_UN_Float);
		auto [loadedNormals, normals]                           = acquireRGTextures(compilationInput.normalsTex,           rhi::EFragmentFormat::RG8_UN_Float);
		auto [loadedMetallicRoughness, metallicRoughness]       = acquireRGTextures(compilationInput.metallicRoughnessTex, rhi::EFragmentFormat::RGBA8_UN_Float);
		auto [loadedDepth, depth]                               = acquireRGTextures(compilationInput.depthTex,             rhi::EFragmentFormat::R8_UN_Float);
		const auto [loadedRoughness, roughness]                 = acquireRGTextures(compilationInput.roughnessTex,         rhi::EFragmentFormat::RGBA8_UN_Float);
		const auto [loadedDisplacement, displacement]           = acquireRGTextures(compilationInput.displacementTex,      rhi::EFragmentFormat::R8_UN_Float);

		if (loadedNormals.IsValid())
		{
			loadedNormals = ConvertNormalMapToEngineSpace(graphBuilder, loadedNormals);
		}

		if (metallicRoughness.IsValid() && roughness.IsValid())
		{
			SPT_LOG_ERROR(PBRMaterialCompiler, "Roughness texture provided and MetallicRoughness is also valid. This is not valid, Roughness texture will be ignored. Material: {}", asset.GetName().GetData());
		}

		if (!metallicRoughness.IsValid() && roughness.IsValid())
		{
			metallicRoughness = roughness;
		}

		rg::RGTextureViewHandle alpha;
		if (baseColor.IsValid() && compilationInput.customOpacity)
		{
			alpha = graphBuilder.CreateTextureView(RG_DEBUG_NAME("PBR Material Alpha"), rg::TextureDef(baseColor->GetResolution2D(), rhi::EFragmentFormat::R8_UN_Float).SetMipLevelsNum(baseColor->GetMipLevelsNum()));
		}

		CompilePBRMaterialConstants compilationConstants;
		compilationConstants.loadedBaseColor         = loadedBaseColor;
		compilationConstants.loadedNormals           = loadedNormals;
		compilationConstants.loadedEmissive          = loadedEmissive;
		compilationConstants.loadedDepth             = loadedDepth;
		compilationConstants.loadedDisplacement      = loadedDisplacement;
		compilationConstants.rwAlpha                 = alpha;
		compilationConstants.rwBaseColor             = baseColor;
		compilationConstants.rwMetallicRoughness     = metallicRoughness;
		compilationConstants.rwNormals               = normals;
		compilationConstants.rwEmissive              = emissive;
		compilationConstants.rwDepth                 = depth;
		compilationConstants.rwDisplacement          = displacement;
		compilationConstants.displacementScale       = compilationInput.displacementScale;

		if (loadedRoughness.IsValid())
		{
			compilationConstants.loadedRoughness = loadedRoughness;
		}
		else
		{
			compilationConstants.loadedMetallicRoughness = loadedMetallicRoughness;
		}

		CompilePBRMaterialTextures(graphBuilder, maxDimentions, compilationConstants);

		if (!depth.IsValid() && loadedNormals.IsValid())
		{
			depth = GenerateHeightMapFromNormals(graphBuilder, loadedNormals, alpha, compilationInput.maxDepthCm);
		}

		rg::RGTextureViewHandle occlusion;
		if (depth.IsValid() && normals.IsValid())
		{
			occlusion = GenerateOcclusionMap(graphBuilder, depth, loadedNormals, alpha, compilationInput.maxDepthCm);
		}

		MaterialTexturesCompiler texturesCompiler(tcx::Scratch(), graphBuilder);
		texturesCompiler.AddTexture(headerData.baseColorTexture,         baseColor,         rhi::EFragmentFormat::BC1_sRGB, EMaterialMipsFilter::SRGB,           alpha);
		texturesCompiler.AddTexture(headerData.metallicRoughnessTexture, metallicRoughness, rhi::EFragmentFormat::BC1_UN,   EMaterialMipsFilter::Linear,         alpha);
		texturesCompiler.AddTexture(headerData.normalsTexture,           normals,           rhi::EFragmentFormat::BC5_UN,   EMaterialMipsFilter::TangentNormals, alpha);
		texturesCompiler.AddTexture(headerData.emissiveTexture,          emissive,          rhi::EFragmentFormat::BC1_sRGB, EMaterialMipsFilter::SRGB,           alpha);
		texturesCompiler.AddTexture(headerData.alphaTexture,             alpha,             rhi::EFragmentFormat::BC4_UN,   EMaterialMipsFilter::Box);
		texturesCompiler.AddTexture(headerData.depthTexture,             depth,             rhi::EFragmentFormat::BC4_UN,   EMaterialMipsFilter::Linear,         alpha);
		texturesCompiler.AddTexture(headerData.occlusionTexture,         occlusion,         rhi::EFragmentFormat::BC4_UN,   EMaterialMipsFilter::Linear,         alpha);
		texturesCompiler.AddTexture(headerData.displacementTexture,      displacement,      rhi::EFragmentFormat::BC4_UN,   EMaterialMipsFilter::Linear,         alpha);

		compiledData = texturesCompiler.Compile(sizeof(PBRMaterialDataHeader));
	}
	else
	{
		compiledData.resize(sizeof(PBRMaterialDataHeader));
	}

	std::memcpy(compiledData.data(), &headerData, sizeof(PBRMaterialDataHeader));

	return compiledData;
}

lib::DynamicArray<Byte> CompilePBRMaterial(const AssetInstance& asset, const PBRMaterialDefinition& definition)
{
	SPT_PROFILER_FUNCTION();

	ResourcePathID detailMaterialPathID = InvalidResourcePathID;
	if (!CompileDetailMaterialReference(asset, definition.detailMaterialPath, OUT detailMaterialPathID))
	{
		return {};
	}

	const lib::Path referencePath         = asset.GetDirectoryPath();
	const lib::Path baseColorPath         = !definition.baseColorTexPath.empty() ? (referencePath / definition.baseColorTexPath) : lib::Path{};
	const lib::Path metallicRoughnessPath = !definition.metallicRoughnessTexPath.empty() ? (referencePath / definition.metallicRoughnessTexPath) : lib::Path{};
	const lib::Path roughnessPath         = !definition.roughnessTexPath.empty() ? (referencePath / definition.roughnessTexPath) : lib::Path{};
	const lib::Path normalsPath           = !definition.normalsTexPath.empty() ? (referencePath / definition.normalsTexPath) : lib::Path{};
	const lib::Path emissivePath          = !definition.emissiveTexPath.empty() ? (referencePath / definition.emissiveTexPath) : lib::Path{};
	const lib::Path depthPath             = !definition.depthTexPath.empty() ? (referencePath / definition.depthTexPath) : lib::Path{};
	const lib::Path displacementPath      = !definition.displacementTexPath.empty() ? (referencePath / definition.displacementTexPath) : lib::Path{};

	PBRMaterialCompilationInput compilationInput;
	compilationInput.baseColorTex         = TryLoadTexture(baseColorPath);
	compilationInput.metallicRoughnessTex = TryLoadTexture(metallicRoughnessPath);
	compilationInput.roughnessTex         = TryLoadTexture(roughnessPath);
	compilationInput.normalsTex           = TryLoadTexture(normalsPath);
	compilationInput.emissiveTex          = TryLoadTexture(emissivePath);
	compilationInput.depthTex             = TryLoadTexture(depthPath);
	compilationInput.displacementTex      = TryLoadTexture(displacementPath);
	compilationInput.displacementScale    = definition.displacementScale;
	compilationInput.baseColorFactor      = definition.baseColorFactor;
	compilationInput.metallicFactor       = definition.metallicFactor;
	compilationInput.roughnessFactor      = definition.roughnessFactor;
	compilationInput.emissionFactor       = definition.emissionFactor;
	compilationInput.clearCoatWeight      = definition.clearCoatWeight;
	compilationInput.clearCoatRoughness   = definition.clearCoatRoughness;
	compilationInput.clearCoatTint        = definition.clearCoatTint;
	compilationInput.maxDepthCm           = definition.maxDepthCm;
	compilationInput.doubleSided          = definition.doubleSided;
	compilationInput.customOpacity        = definition.customOpacity;
	compilationInput.contributeToDI       = definition.contributeToDI;
	compilationInput.detailMaterialPathID = detailMaterialPathID;
	compilationInput.detailUVScale        = definition.detailUVScale;
	compilationInput.detailUVOffset       = definition.detailUVOffset;

	rdr::FlushPendingUploads();

	return CompilePBRMaterialImpl(asset, compilationInput);
}


static const cgltf_material* FindSourceMaterial(const rsc::GLTFModel& model, const PBRGLTFMaterialDefinition& definition)
{
	const lib::Span<const cgltf_material> materials(model->materials, model->materials_count);

	if (!definition.materialName.empty())
	{
		for (const cgltf_material& mat : materials)
		{
			if (mat.name && definition.materialName == mat.name)
			{
				return &mat;
			}
		}

		return nullptr;
	}
	else
	{
		return definition.materialIdx < materials.size() ? &materials[definition.materialIdx] : nullptr;
	}
}


static rhi::EFragmentFormat GetGLTFImageFormat(const rsc::GLTFImageData& image, Bool isSRGB)
{
	const Bool is8Bit  = image.bitsPerComponent == 8u;
	const Bool is16Bit = image.bitsPerComponent == 16u;

	if (image.componentsNum == 1u)
	{
		SPT_CHECK(!isSRGB);

		if (is8Bit)  return rhi::EFragmentFormat::R8_UN_Float;
		if (is16Bit) return rhi::EFragmentFormat::R16_UN_Float;
	}
	else if (image.componentsNum == 2u)
	{
		SPT_CHECK(!isSRGB);

		if (is8Bit)  return rhi::EFragmentFormat::RG8_UN_Float;
		if (is16Bit) return rhi::EFragmentFormat::RG16_UN_Float;
	}
	else if (image.componentsNum == 3u)
	{
		SPT_CHECK(!isSRGB);

		// Return RGBA format because RGB format is not supported on many devices
		if (is8Bit)  return rhi::EFragmentFormat::RGBA8_UN_Float;
		if (is16Bit) return rhi::EFragmentFormat::RGB16_UN_Float;
	}
	else if (image.componentsNum == 4u)
	{
		if (is8Bit)
		{
			return isSRGB ? rhi::EFragmentFormat::RGBA8_sRGB_Float : rhi::EFragmentFormat::RGBA8_UN_Float;
		}
		if (is16Bit)
		{
			SPT_CHECK(!isSRGB);
			return rhi::EFragmentFormat::RGBA16_UN_Float;
		}
	}

	SPT_CHECK_NO_ENTRY();
	return rhi::EFragmentFormat::None;
}



static lib::SharedRef<rdr::Texture> CreateGLTFImage(const rsc::GLTFImageData& image, const lib::String& name, Bool isSRGB)
{
	SPT_PROFILER_FUNCTION();

	const rhi::RHIAllocationInfo allocationInfo(rhi::EMemoryUsage::GPUOnly);

	rhi::TextureDefinition textureDef;
	textureDef.resolution  = math::Vector3u(image.width, image.height, 1);
	textureDef.usage       = lib::Flags(rhi::ETextureUsage::SampledTexture, rhi::ETextureUsage::TransferDest, rhi::ETextureUsage::TransferSource);
	textureDef.format      = GetGLTFImageFormat(image, isSRGB);

	return rdr::ResourcesManager::CreateTexture(RENDERER_RESOURCE_NAME(name), textureDef, allocationInfo);
}


lib::SharedPtr<rdr::TextureView> LoadTexture(const rsc::GLTFModel& model, const cgltf_texture* gltfTexture, Bool isSRGB)
{
	const cgltf_image* gltfImage = gltfTexture ? gltfTexture->image : nullptr;

	if (!gltfImage)
	{
		return nullptr;
	}

	const std::optional<rsc::GLTFImageData> image = rsc::LoadGLTFImage(model, *gltfImage);
	if (!image)
	{
		return nullptr;
	}

	const lib::String imageName = gltfImage->name ? gltfImage->name : "";
	const lib::SharedRef<rdr::Texture> texture = CreateGLTFImage(*image, imageName, isSRGB);

	if (image->componentsNum == 3u)
	{
		// Handle 3 channel images by converting them to 4 channels (RGBA) with alpha set to 255
		TCX_SCRATCH_SCOPE();

		SPT_CHECK(image->bitsPerComponent == 8u);

		const Uint32 pixelsNum = image->width * image->height;
		const Uint32 extenedDataSize = pixelsNum * 4u;

		const lib::Span<Byte> extendedData = tcx::Scratch().AllocateSpanUninitialized<Byte>(extenedDataSize);

		for (Uint32 pixelIdx = 0u; pixelIdx < pixelsNum; ++pixelIdx)
		{
			const Uint32 srcOffset = pixelIdx * 3u;
			const Uint32 dstOffset = pixelIdx * 4u;

			extendedData[dstOffset + 0u] = image->data[srcOffset + 0u];
			extendedData[dstOffset + 1u] = image->data[srcOffset + 1u];
			extendedData[dstOffset + 2u] = image->data[srcOffset + 2u];
			extendedData[dstOffset + 3u] = Byte(255u);
		}

		rdr::UploadDataToTexture(extendedData.data(), extendedData.size(), texture, rhi::ETextureAspect::Color, texture->GetResolution());
	}
	else
	{
		rdr::UploadDataToTexture(image->data.data(), image->data.size(), texture, rhi::ETextureAspect::Color, texture->GetResolution());
	}

	return texture->CreateView(RENDERER_RESOURCE_NAME("GLTF Texture View"));
}

lib::DynamicArray<Byte> CompilePBRMaterial(const AssetInstance& asset, const PBRGLTFMaterialDefinition& definition)
{
	SPT_PROFILER_FUNCTION();

	const lib::Path referencePath  = asset.GetDirectoryPath();
	const lib::Path gltfSourcePath = !definition.gltfSourcePath.empty() ? (referencePath / definition.gltfSourcePath) : lib::Path{};
	const lib::String gltfSourcePathAsString = gltfSourcePath.generic_string();

	const std::optional<rsc::GLTFModel>& gltfModel = asset.GetOwningSystem().GetCompilationInputData<std::optional<rsc::GLTFModel>>(gltfSourcePathAsString,
			[&gltfSourcePathAsString]()
			{
				return rsc::LoadGLTFModel(gltfSourcePathAsString);
			});

	if (!gltfModel)
	{
		return {};
	}

	const cgltf_material* srcMat = FindSourceMaterial(*gltfModel, definition);
	if (!srcMat)
	{
		return {};
	}

	cgltf_pbr_metallic_roughness srcMatPBR{};
	srcMatPBR.base_color_factor[0] = srcMatPBR.base_color_factor[1] = srcMatPBR.base_color_factor[2] = srcMatPBR.base_color_factor[3] = 1.f;
	srcMatPBR.metallic_factor  = 1.f;
	srcMatPBR.roughness_factor = 1.f;
	if (srcMat->has_pbr_metallic_roughness)
	{
		srcMatPBR = srcMat->pbr_metallic_roughness;
	}

	float emissiveStrength = 1.f;
	if (srcMat->has_emissive_strength)
	{
		emissiveStrength = srcMat->emissive_strength.emissive_strength;
	}

	//const Bool isTransparent = srcMat->alphaMode == "BLEND" || srcMat->name.find("Glass") != lib::String::npos || srcMat->name.find("glass") != lib::String::npos ;
	const Bool isMasked      = srcMat->alpha_mode == cgltf_alpha_mode_mask || srcMat->alpha_mode == cgltf_alpha_mode_blend;
	const Bool isTransparent = false;

	PBRMaterialCompilationInput compilationInput;
	compilationInput.baseColorTex         = LoadTexture(*gltfModel, srcMatPBR.base_color_texture.texture, false);
	compilationInput.metallicRoughnessTex = LoadTexture(*gltfModel, srcMatPBR.metallic_roughness_texture.texture, false);
	compilationInput.normalsTex           = LoadTexture(*gltfModel, srcMat->normal_texture.texture, false);
	compilationInput.emissiveTex          = LoadTexture(*gltfModel, srcMat->emissive_texture.texture, false);
	compilationInput.baseColorFactor      = math::Map<const math::Vector3f>(srcMatPBR.base_color_factor);
	compilationInput.metallicFactor       = srcMatPBR.metallic_factor;
	compilationInput.roughnessFactor      = srcMatPBR.roughness_factor;
	compilationInput.emissionFactor       = math::Map<const math::Vector3f>(srcMat->emissive_factor) * emissiveStrength;
	compilationInput.maxDepthCm           = PBRMaterialDefinition::s_defultMaxDepthCm;
	compilationInput.doubleSided          = srcMat->double_sided;
	compilationInput.customOpacity        = isMasked;
	compilationInput.transparent          = isTransparent;
	compilationInput.contributeToDI       = true;

	rdr::FlushPendingUploads();

	return CompilePBRMaterialImpl(asset, compilationInput);
}

} // spt::as::material_compiler
