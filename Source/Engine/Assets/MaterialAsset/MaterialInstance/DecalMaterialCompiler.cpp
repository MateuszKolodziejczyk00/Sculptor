#include "DecalMaterialCompiler.h"
#include "DecalMaterialInstance.h"
#include "CompiledMaterial.h"
#include "MaterialTexturesCompiler.h"
#include "MathUtils.h"
#include "Pipelines/PSOsLibraryTypes.h"
#include "RenderGraphResourcesPool.h"
#include "RenderGraphBuilder.h"
#include "ThreadContext.h"
#include "Utils/TransfersUtils.h"
#include "Types/Texture.h"
#include "Bindless/BindlessTypes.h"
#include "MaterialAsset.h"
#include "AssetsSystem.h"


SPT_DEFINE_LOG_CATEGORY(DecalMaterialCompiler, true);

namespace spt::as::material_compiler
{

BEGIN_SHADER_STRUCT(CompileDecalMaterialConstants)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector4f>, loadedBaseColor)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector4f>, loadedEmissive)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector2f>, loadedMetallicRoughness)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,         loadedRoughness)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector3f>, loadedNormals)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector4f>, loadedColorAlpha)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector4f>, loadedNormalsAlpha)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector4f>, loadedRoughnessAlpha)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector4f>, loadedClearCoatAlpha)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector4f>, rwBaseColor)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector4f>, rwEmissive)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector4f>, rwMetallicRoughness)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector2f>, rwNormals)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector2f>, rwNormalsColorAlpha)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector2f>, rwRoughnessClearCoatAlpha)
	SHADER_STRUCT_FIELD(Uint32,                            colorAlphaChannel)
	SHADER_STRUCT_FIELD(Uint32,                            normalsAlphaChannel)
	SHADER_STRUCT_FIELD(Uint32,                            roughnessAlphaChannel)
	SHADER_STRUCT_FIELD(Uint32,                            clearCoatAlphaChannel)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(CompileDecalMaterialTexturesPSO, "Sculptor/Materials/CompileDecalMaterialTextures.hlsl", CompileDecalMaterialTexturesCS)


lib::DynamicArray<Byte> CompileDecalMaterial(const AssetInstance& asset, const DecalMaterialDefinition& definition)
{
	SPT_PROFILER_FUNCTION();

	const Bool isDetail = definition.blendMode == EDecalBlendMode::Detail;

	if (isDetail && (definition.metallicFactor != 0.f || !definition.emissiveTexPath.empty() || !definition.emissionFactor.isZero() || definition.clearCoatWeight != 0.f))
	{
		SPT_LOG_ERROR(DecalMaterialCompiler, "Detail decal material can't use metallic, emissive or clear coat. Material: {}", asset.GetName().GetData());
		return {};
	}

	const lib::Path referencePath = asset.GetDirectoryPath();

	const auto loadTexture = [&referencePath](const lib::Path& texPath)
	{
		return TryLoadTexture(!texPath.empty() ? (referencePath / texPath) : lib::Path{});
	};

	const lib::SharedPtr<rdr::TextureView> baseColorTex         = loadTexture(definition.baseColorTexPath);
	const lib::SharedPtr<rdr::TextureView> emissiveTex          = loadTexture(definition.emissiveTexPath);
	const lib::SharedPtr<rdr::TextureView> metallicRoughnessTex = loadTexture(definition.metallicRoughnessTexPath);
	const lib::SharedPtr<rdr::TextureView> roughnessTex         = loadTexture(definition.roughnessTexPath);
	const lib::SharedPtr<rdr::TextureView> normalsTex           = loadTexture(definition.normalsTexPath);
	const lib::SharedPtr<rdr::TextureView> colorAlphaTex        = loadTexture(definition.colorAlpha.texPath);
	const lib::SharedPtr<rdr::TextureView> normalsAlphaTex      = loadTexture(definition.normalsAlpha.texPath);
	const lib::SharedPtr<rdr::TextureView> roughnessAlphaTex    = loadTexture(definition.roughnessAlpha.texPath);
	const lib::SharedPtr<rdr::TextureView> clearCoatAlphaTex    = loadTexture(definition.clearCoatAlpha.texPath);

	rdr::FlushPendingUploads();

	DecalMaterialDataHeader headerData;
	headerData.blendMode            = static_cast<Uint32>(definition.blendMode);
	headerData.baseColorFactor      = definition.baseColorFactor;
	headerData.emissionFactor       = definition.emissionFactor;
	headerData.metallicFactor       = definition.metallicFactor;
	headerData.roughnessFactor      = definition.roughnessFactor;
	headerData.clearCoatWeight      = definition.clearCoatWeight;
	headerData.clearCoatRoughness   = definition.clearCoatRoughness;
	headerData.clearCoatTint        = definition.clearCoatTint;
	headerData.colorAlphaFactor     = definition.colorAlpha.factor;
	headerData.normalsAlphaFactor   = definition.normalsAlpha.factor;
	headerData.roughnessAlphaFactor = definition.roughnessAlpha.factor;
	headerData.clearCoatAlphaFactor = definition.clearCoatAlpha.factor;

	lib::DynamicArray<Byte> compiledData;

	const Bool usesAnyTexture = baseColorTex || emissiveTex || metallicRoughnessTex || roughnessTex || normalsTex || colorAlphaTex || normalsAlphaTex || roughnessAlphaTex || clearCoatAlphaTex;

	if (usesAnyTexture)
	{
		TCX_SCRATCH_SCOPE();

		rg::RenderGraphResourcesPool renderResourcesPool;
		rg::RenderGraphBuilder graphBuilder(tcx::Scratch(), renderResourcesPool);

		math::Vector2u maxDimensions = math::Vector2u::Zero();

		const auto acquireRGTextures = [&](const lib::SharedPtr<rdr::TextureView>& texture, rhi::EFragmentFormat targetFormat) -> std::pair<rg::RGTextureViewHandle, rg::RGTextureViewHandle>
		{
			if (!texture)
			{
				return {};
			}

			const rg::RGTextureViewHandle loadedTex = graphBuilder.AcquireExternalTextureView(texture);

			const math::Vector2u resolution   = loadedTex->GetResolution2D();
			const Uint32 mipLevelsNum         = rhi::texture_utils::ComputeBlockCompressedMipsNumForResolution(resolution);
			const rg::RGTextureViewHandle tex = graphBuilder.CreateTextureView(RG_DEBUG_NAME(texture->GetRHI().GetName()), rg::TextureDef(resolution, targetFormat).SetMipLevelsNum(mipLevelsNum));

			maxDimensions = maxDimensions.cwiseMax(resolution);

			return std::make_pair(loadedTex, tex);
		};

		const auto [loadedBaseColor, baseColor]           = acquireRGTextures(baseColorTex,         rhi::EFragmentFormat::RGBA8_UN_Float);
		const auto [loadedEmissive, emissive]             = acquireRGTextures(emissiveTex,          rhi::EFragmentFormat::RGBA8_UN_Float);
		auto [loadedMetallicRoughness, metallicRoughness] = acquireRGTextures(metallicRoughnessTex, rhi::EFragmentFormat::RGBA8_UN_Float);
		const auto [loadedRoughness, roughness]           = acquireRGTextures(roughnessTex,         rhi::EFragmentFormat::RGBA8_UN_Float);
		auto [loadedNormals, normals]                     = acquireRGTextures(normalsTex,           rhi::EFragmentFormat::RG8_UN_Float);

		if (loadedNormals.IsValid())
		{
			loadedNormals = ConvertNormalMapToEngineSpace(graphBuilder, loadedNormals);
		}

		const auto acquireExternalTexture = [&graphBuilder](const lib::SharedPtr<rdr::TextureView>& texture)
		{
			return texture ? graphBuilder.AcquireExternalTextureView(texture) : rg::RGTextureViewHandle{};
		};

		const rg::RGTextureViewHandle loadedColorAlpha     = acquireExternalTexture(colorAlphaTex);
		const rg::RGTextureViewHandle loadedNormalsAlpha   = acquireExternalTexture(normalsAlphaTex);
		const rg::RGTextureViewHandle loadedRoughnessAlpha = acquireExternalTexture(roughnessAlphaTex);
		const rg::RGTextureViewHandle loadedClearCoatAlpha = acquireExternalTexture(clearCoatAlphaTex);

		const auto createAlphaPair = [&](const rg::RenderGraphDebugName& name, rg::RGTextureViewHandle loadedR, rg::RGTextureViewHandle loadedG)
		{
			if (!loadedR.IsValid() && !loadedG.IsValid())
			{
				return rg::RGTextureViewHandle{};
			}

			math::Vector2u resolution = math::Vector2u::Zero();
			for (const rg::RGTextureViewHandle loaded : { loadedR, loadedG })
			{
				if (loaded.IsValid())
				{
					resolution = resolution.cwiseMax(loaded->GetResolution2D());
				}
			}

			maxDimensions = maxDimensions.cwiseMax(resolution);

			const Uint32 mipLevelsNum = rhi::texture_utils::ComputeBlockCompressedMipsNumForResolution(resolution);
			return graphBuilder.CreateTextureView(name, rg::TextureDef(resolution, rhi::EFragmentFormat::RG8_UN_Float).SetMipLevelsNum(mipLevelsNum));
		};

		// Normals alpha goes to R, because height map and occlusion generation read alpha from R
		const rg::RGTextureViewHandle normalsColorAlpha       = createAlphaPair(RG_DEBUG_NAME("Decal Normals Color Alpha"), loadedNormalsAlpha, loadedColorAlpha);
		const rg::RGTextureViewHandle roughnessClearCoatAlpha = createAlphaPair(RG_DEBUG_NAME("Decal Roughness Clear Coat Alpha"), loadedRoughnessAlpha, loadedClearCoatAlpha);

		if (metallicRoughness.IsValid() && roughness.IsValid())
		{
			SPT_LOG_ERROR(DecalMaterialCompiler, "Roughness texture provided and MetallicRoughness is also valid. This is not valid, Roughness texture will be ignored. Material: {}", asset.GetName().GetData());
		}

		if (!metallicRoughness.IsValid() && roughness.IsValid())
		{
			metallicRoughness = roughness;
		}

		CompileDecalMaterialConstants compilationConstants;
		compilationConstants.loadedBaseColor           = loadedBaseColor;
		compilationConstants.loadedEmissive            = loadedEmissive;
		compilationConstants.loadedNormals             = loadedNormals;
		compilationConstants.loadedColorAlpha          = loadedColorAlpha;
		compilationConstants.loadedNormalsAlpha        = loadedNormalsAlpha;
		compilationConstants.loadedRoughnessAlpha      = loadedRoughnessAlpha;
		compilationConstants.loadedClearCoatAlpha      = loadedClearCoatAlpha;
		compilationConstants.rwBaseColor               = baseColor;
		compilationConstants.rwEmissive                = emissive;
		compilationConstants.rwMetallicRoughness       = metallicRoughness;
		compilationConstants.rwNormals                 = normals;
		compilationConstants.rwNormalsColorAlpha       = normalsColorAlpha;
		compilationConstants.rwRoughnessClearCoatAlpha = roughnessClearCoatAlpha;
		compilationConstants.colorAlphaChannel         = static_cast<Uint32>(definition.colorAlpha.channel);
		compilationConstants.normalsAlphaChannel       = static_cast<Uint32>(definition.normalsAlpha.channel);
		compilationConstants.roughnessAlphaChannel     = static_cast<Uint32>(definition.roughnessAlpha.channel);
		compilationConstants.clearCoatAlphaChannel     = static_cast<Uint32>(definition.clearCoatAlpha.channel);

		if (loadedRoughness.IsValid())
		{
			compilationConstants.loadedRoughness = loadedRoughness;
		}
		else
		{
			compilationConstants.loadedMetallicRoughness = loadedMetallicRoughness;
		}

		graphBuilder.Dispatch(RG_DEBUG_NAME("Compile Decal Material Textures"),
							  CompileDecalMaterialTexturesPSO::pso,
							  math::Vector3u(math::Utils::DivideCeil(maxDimensions.x(), 16u), math::Utils::DivideCeil(maxDimensions.y(), 16u), 1u),
							  compilationConstants);

		rg::RGTextureViewHandle occlusion;
		if (loadedNormals.IsValid())
		{
			const rg::RGTextureViewHandle depth = GenerateHeightMapFromNormals(graphBuilder, loadedNormals, normalsColorAlpha, definition.maxDepthCm);
			occlusion = GenerateOcclusionMap(graphBuilder, depth, loadedNormals, normalsColorAlpha, definition.maxDepthCm);
		}

		MaterialTexturesCompiler texturesCompiler(tcx::Scratch(), graphBuilder);
		texturesCompiler.AddTexture(headerData.baseColorTexture,               baseColor,               rhi::EFragmentFormat::BC1_sRGB, EMaterialMipsFilter::SRGB,           normalsColorAlpha, 1u);
		texturesCompiler.AddTexture(headerData.emissiveTexture,                emissive,                rhi::EFragmentFormat::BC1_sRGB, EMaterialMipsFilter::SRGB,           normalsColorAlpha, 1u);
		texturesCompiler.AddTexture(headerData.metallicRoughnessTexture,       metallicRoughness,       rhi::EFragmentFormat::BC1_UN,   EMaterialMipsFilter::Linear,         normalsColorAlpha, 1u);
		texturesCompiler.AddTexture(headerData.normalsTexture,                 normals,                 rhi::EFragmentFormat::BC5_UN,   EMaterialMipsFilter::TangentNormals, normalsColorAlpha, 0u);
		texturesCompiler.AddTexture(headerData.occlusionTexture,               occlusion,               rhi::EFragmentFormat::BC4_UN,   EMaterialMipsFilter::Linear,         normalsColorAlpha, 0u);
		texturesCompiler.AddTexture(headerData.normalsColorAlphaTexture,       normalsColorAlpha,       rhi::EFragmentFormat::BC5_UN,   EMaterialMipsFilter::Box);
		texturesCompiler.AddTexture(headerData.roughnessClearCoatAlphaTexture, roughnessClearCoatAlpha, rhi::EFragmentFormat::BC5_UN,   EMaterialMipsFilter::Box);

		compiledData = texturesCompiler.Compile(sizeof(DecalMaterialDataHeader));
	}
	else
	{
		compiledData.resize(sizeof(DecalMaterialDataHeader));
	}

	std::memcpy(compiledData.data(), &headerData, sizeof(DecalMaterialDataHeader));

	return compiledData;
}

Bool CompileDetailMaterialReference(const AssetInstance& asset, const lib::Path& detailMaterialPath, ResourcePathID& outPathID)
{
	outPathID = InvalidResourcePathID;

	if (detailMaterialPath.empty())
	{
		return true;
	}

	const ResourcePath resolvedPath = asset.ResolveAssetRelativePath(detailMaterialPath);
	if (!asset.GetOwningSystem().CompileAssetIfDeprecated(resolvedPath))
	{
		SPT_LOG_ERROR(DecalMaterialCompiler, "Detail material '{}' could not be compiled. Material: {}", resolvedPath.GetPath(), asset.GetName().GetData());
		return false;
	}

	const MaterialAssetHandle detailMaterial = asset.GetOwningSystem().LoadAndInitAssetChecked<MaterialAsset>(resolvedPath.GetID());
	const DecalMaterialDefinition* detailDefinition = detailMaterial->GetBlackboard().Find<DecalMaterialDefinition>();
	if (!detailDefinition || detailDefinition->blendMode != EDecalBlendMode::Detail)
	{
		SPT_LOG_ERROR(DecalMaterialCompiler, "Detail material '{}' must be a Detail-mode decal material. Material: {}", resolvedPath.GetPath(), asset.GetName().GetData());
		return false;
	}

	outPathID = resolvedPath.GetID();
	return true;
}

} // spt::as::material_compiler
