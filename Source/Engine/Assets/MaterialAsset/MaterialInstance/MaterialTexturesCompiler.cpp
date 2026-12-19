#include "MaterialTexturesCompiler.h"
#include "CompiledMaterial.h"
#include "MathUtils.h"
#include "Pipelines/PSOsLibraryTypes.h"
#include "RenderGraphBuilder.h"
#include "GPUApi.h"
#include "Types/Texture.h"
#include "Types/Buffer.h"
#include "Loaders/TextureLoader.h"
#include "Bindless/BindlessTypes.h"
#include "Compression/TextureCompressor.h"


SPT_DEFINE_LOG_CATEGORY(MaterialTexturesCompiler, true);

namespace spt::as::material_compiler
{

lib::SharedPtr<rdr::TextureView> TryLoadTexture(const lib::Path& path)
{
	const rhi::ETextureUsage loadedTexturesUsage = lib::Flags(rhi::ETextureUsage::SampledTexture, rhi::ETextureUsage::TransferDest, rhi::ETextureUsage::TransferDest);

	lib::SharedPtr<rdr::Texture> loadedTexture;

	if (!path.empty())
	{
		loadedTexture = gfx::TextureLoader::LoadTexture(path.generic_string(), loadedTexturesUsage);

		if (!loadedTexture)
		{
			SPT_LOG_ERROR(MaterialTexturesCompiler, "Failed to load texture from path: {}", path.generic_string());
		}
	}

	return loadedTexture ? loadedTexture->CreateView(RENDERER_RESOURCE_NAME(path.generic_string())) : lib::SharedPtr<rdr::TextureView>{};
}


BEGIN_SHADER_STRUCT(ConvertNormalMapConstants)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<math::Vector4f>, loadedNormals)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2DRef<math::Vector4f>, rwNormals)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(ConvertNormalMapPSO, "Sculptor/Materials/ConvertNormalMap.hlsl", ConvertNormalMapCS);


rg::RGTextureViewHandle ConvertNormalMapToEngineSpace(rg::RenderGraphBuilder& graphBuilder, rg::RGTextureViewHandle loadedNormals)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(loadedNormals.IsValid());

	const math::Vector2u resolution = loadedNormals->GetResolution2D();
	const rg::RGTextureViewHandle normals = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Engine Space Normals"), rg::TextureDef(resolution, rhi::EFragmentFormat::RGBA8_UN_Float));

	ConvertNormalMapConstants constants;
	constants.loadedNormals = loadedNormals;
	constants.rwNormals     = normals;

	graphBuilder.Dispatch(RG_DEBUG_NAME("Convert Normal Map"),
						  ConvertNormalMapPSO::pso,
						  math::Vector3u(math::Utils::DivideCeil(resolution.x(), 16u), math::Utils::DivideCeil(resolution.y(), 16u), 1u),
						  constants);

	return normals;
}


BEGIN_SHADER_STRUCT(GenerateDepthMapFromNormalsConstants)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,         alpha)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector4f>, normals)
	SHADER_STRUCT_FIELD(Real32,                            maxDepthMeters)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<Real32>,         rwDepth)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(GenerateDepthMapFromNormalsPSO, "Sculptor/Materials/GenerateDepthMapFromNormals.hlsl", GenerateCS);


rg::RGTextureViewHandle GenerateHeightMapFromNormals(rg::RenderGraphBuilder& graphBuilder, rg::RGTextureViewHandle normals, rg::RGTextureViewHandle alpha, Real32 maxDepthCm)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(normals.IsValid());

	const math::Vector2u resolution = normals->GetResolution2D();
	const Uint32 mipLevelsNum = rhi::texture_utils::ComputeBlockCompressedMipsNumForResolution(resolution);
	const rg::RGTextureViewHandle depth = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Depth Map"), rg::TextureDef(resolution, rhi::EFragmentFormat::R8_UN_Float).SetMipLevelsNum(mipLevelsNum));

	GenerateDepthMapFromNormalsConstants constants;
	constants.normals        = normals;
	constants.alpha          = alpha;
	constants.maxDepthMeters = maxDepthCm * 0.01f;
	constants.rwDepth        = depth;

	graphBuilder.Dispatch(RG_DEBUG_NAME("Generate Depth Map From Normals"),
						  GenerateDepthMapFromNormalsPSO::pso,
						  math::Vector3u(math::Utils::DivideCeil(resolution.x(), 16u), math::Utils::DivideCeil(resolution.y(), 16u), 1u),
						  constants);

	return depth;
}


BEGIN_SHADER_STRUCT(GenerateOcclusionMapConstants)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,            alpha)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<Real32>,         depth)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<math::Vector4f>, normals)
	SHADER_STRUCT_FIELD(Real32,                               maxDepthMeters)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2DRef<Real32>,         rwOcclusion)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(GenerateOcclusionMapPSO, "Sculptor/Materials/GenerateOcclusionMap.hlsl", GenerateCS);


rg::RGTextureViewHandle GenerateOcclusionMap(rg::RenderGraphBuilder& graphBuilder, rg::RGTextureViewHandle depth, rg::RGTextureViewHandle normals, rg::RGTextureViewHandle alpha, Real32 maxDepthCm)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(depth.IsValid());

	const math::Vector2u resolution = depth->GetResolution2D();
	const Uint32 mipLevelsNum = rhi::texture_utils::ComputeBlockCompressedMipsNumForResolution(resolution);
	const rg::RGTextureViewHandle occlusion = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Occlusion Map"), rg::TextureDef(resolution, rhi::EFragmentFormat::R8_UN_Float).SetMipLevelsNum(mipLevelsNum));

	GenerateOcclusionMapConstants constants;
	constants.alpha          = alpha;
	constants.depth          = depth;
	constants.normals        = normals;
	constants.maxDepthMeters = maxDepthCm * 0.01f;
	constants.rwOcclusion    = occlusion;

	graphBuilder.Dispatch(RG_DEBUG_NAME("Generate Occlusion Map"),
						  GenerateOcclusionMapPSO::pso,
						  math::Vector3u(math::Utils::DivideCeil(resolution.x(), 16u), math::Utils::DivideCeil(resolution.y(), 16u), 1u),
						  constants);

	return occlusion;
}


// Inputs and outputs are typed by the texture channels count
BEGIN_SHADER_STRUCT(GenerateMaterialTextureMipConstants)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector2f>, weight)
	SHADER_STRUCT_FIELD(Uint32,                            weightChannel)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,         inputR)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector2f>, inputRG)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<math::Vector4f>, inputRGBA)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<Real32>,         rwOutputR)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector2f>, rwOutputRG)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector4f>, rwOutputRGBA)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(GenerateLinearMipPSO,         "Sculptor/Materials/GenerateMaterialTextureMips.hlsl", GenerateLinearMipCS);
SIMPLE_COMPUTE_PSO(GenerateSRGBMipPSO,           "Sculptor/Materials/GenerateMaterialTextureMips.hlsl", GenerateSRGBMipCS);
SIMPLE_COMPUTE_PSO(GenerateTangentNormalsMipPSO, "Sculptor/Materials/GenerateMaterialTextureMips.hlsl", GenerateTangentNormalsMipCS);
SIMPLE_COMPUTE_PSO(GenerateBoxMipPSO,            "Sculptor/Materials/GenerateMaterialTextureMips.hlsl", GenerateBoxMipCS);


static MaterialTextureMipDefinition AppendCompressedMip(lib::DynamicArray<Byte>& blob, const gfx::compressor::Surface2D& mip, rhi::EFragmentFormat compressedFormat)
{
	const Uint32 dataOffset = static_cast<Uint32>(blob.size());
	const Uint64 texelsNum  = mip.res.x() * mip.res.y();

	switch (compressedFormat)
	{
	case rhi::EFragmentFormat::BC1_sRGB:
	case rhi::EFragmentFormat::BC1_UN:
		SPT_CHECK(mip.data.size() == texelsNum * 4u); // RGBA8
		blob.resize(dataOffset + gfx::compressor::ComputeCompressedSizeBC1(mip.res));
		gfx::compressor::CompressSurfaceToBC1(lib::Span<Byte>(blob.data() + dataOffset, blob.size() - dataOffset), mip);
		break;

	case rhi::EFragmentFormat::BC4_UN:
		SPT_CHECK(mip.data.size() == texelsNum); // R8
		blob.resize(dataOffset + gfx::compressor::ComputeCompressedSizeBC4(mip.res));
		gfx::compressor::CompressSurfaceToBC4(lib::Span<Byte>(blob.data() + dataOffset, blob.size() - dataOffset), mip);
		break;

	case rhi::EFragmentFormat::BC5_UN:
		SPT_CHECK(mip.data.size() == texelsNum * 2u); // RG8
		blob.resize(dataOffset + gfx::compressor::ComputeCompressedSizeBC5(mip.res));
		gfx::compressor::CompressSurfaceToBC5(lib::Span<Byte>(blob.data() + dataOffset, blob.size() - dataOffset), mip);
		break;

	default:
		SPT_CHECK_NO_ENTRY();
	}

	return MaterialTextureMipDefinition{ .dataOffset = dataOffset, .dataSize = static_cast<Uint32>(blob.size()) - dataOffset };
}


MaterialTexturesCompiler::MaterialTexturesCompiler(lib::MemoryArena& arena, rg::RenderGraphBuilder& graphBuilder)
	: m_arena(arena)
	, m_graphBuilder(graphBuilder)
	, m_textures(arena)
{
}

void MaterialTexturesCompiler::AddTexture(MaterialTextureDefinition& outDef, rg::RGTextureViewHandle texture, rhi::EFragmentFormat compressedFormat, EMaterialMipsFilter filter, rg::RGTextureViewHandle mipsWeight, Uint32 mipsWeightChannel)
{
	if (!texture.IsValid())
	{
		return;
	}

	SPT_CHECK(texture->GetMipLevelsNum() == rhi::texture_utils::ComputeBlockCompressedMipsNumForResolution(texture->GetResolution2D()));
	SPT_CHECK(texture->GetMipLevelsNum() < MaterialTextureDefinition::s_maxMipLevelsNum);
	SPT_CHECK(mipsWeightChannel == 0u || !mipsWeight.IsValid() || mipsWeight->GetFormat() == rhi::EFragmentFormat::RG8_UN_Float);

	m_textures.EmplaceBack(TextureEntry
						   {
							   .def               = &outDef,
							   .texture           = texture,
							   .compressedFormat  = compressedFormat,
							   .filter            = filter,
							   .mipsWeight        = mipsWeight,
							   .mipsWeightChannel = mipsWeightChannel
						   });
}

lib::DynamicArray<Byte> MaterialTexturesCompiler::Compile(Uint32 headerSize)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(!m_textures.empty());

	// Weights first, so weighted textures read their final mips
	for (const TextureEntry& entry : m_textures)
	{
		if (!entry.mipsWeight.IsValid())
		{
			GenerateMips(entry);
		}
	}

	for (const TextureEntry& entry : m_textures)
	{
		if (entry.mipsWeight.IsValid())
		{
			SPT_CHECK(std::any_of(m_textures.cbegin(), m_textures.cend(), [&entry](const TextureEntry& weight) { return weight.texture == entry.mipsWeight && !weight.mipsWeight.IsValid(); }));
			GenerateMips(entry);
		}
	}

	for (TextureEntry& entry : m_textures)
	{
		const Uint32 mipLevelsNum = entry.texture->GetMipLevelsNum();

		entry.stagedMips = m_arena.AllocateArray<lib::SharedPtr<rdr::Buffer>>(mipLevelsNum);

		for (Uint32 mipIdx = 0u; mipIdx < mipLevelsNum; ++mipIdx)
		{
			const rg::RGTextureViewHandle mipView = m_graphBuilder.CreateTextureMipView(entry.texture, mipIdx);
			entry.stagedMips[mipIdx] = m_graphBuilder.DownloadTextureToBuffer(RG_DEBUG_NAME("Download Mip Data"), mipView);
		}
	}

	m_graphBuilder.Execute();

	rdr::GPUApi::WaitIdle();

	lib::DynamicArray<Byte> compiledData(headerSize);

	for (const TextureEntry& entry : m_textures)
	{
		const math::Vector2u resolution = entry.texture->GetResolution2D();
		const Uint32 mipLevelsNum       = entry.texture->GetMipLevelsNum();

		MaterialTextureDefinition& textureDef = *entry.def;
		textureDef.resolution   = resolution;
		textureDef.format       = entry.compressedFormat;
		textureDef.mipLevelsNum = mipLevelsNum;

		for (Uint32 mipIdx = 0u; mipIdx < mipLevelsNum; ++mipIdx)
		{
			const rhi::RHIMappedByteBuffer mipData(entry.stagedMips[mipIdx]->GetRHI());
			const gfx::compressor::Surface2D mipSurface{ math::Utils::ComputeMipResolution(resolution, mipIdx), mipData.GetSpan() };

			textureDef.mipLevels[mipIdx] = AppendCompressedMip(compiledData, mipSurface, entry.compressedFormat);
		}
	}

	return compiledData;
}

void MaterialTexturesCompiler::GenerateMips(const TextureEntry& entry)
{
	SPT_PROFILER_FUNCTION();

	rdr::PSOPreset pso;
	switch (entry.filter)
	{
	case EMaterialMipsFilter::Linear:         pso = GenerateLinearMipPSO::pso;         break;
	case EMaterialMipsFilter::SRGB:           pso = GenerateSRGBMipPSO::pso;           break;
	case EMaterialMipsFilter::TangentNormals: pso = GenerateTangentNormalsMipPSO::pso; break;
	case EMaterialMipsFilter::Box:            pso = GenerateBoxMipPSO::pso;            break;
	}

	const rhi::EFragmentFormat format = entry.texture->GetFormat();
	const Uint32 mipLevelsNum         = entry.texture->GetMipLevelsNum();

	// Mip chains are aligned at their last mips, so texture and weight of different resolutions sample the same UV footprint
	const Int32 weightMipOffset = entry.mipsWeight.IsValid() ? static_cast<Int32>(entry.mipsWeight->GetMipLevelsNum()) - static_cast<Int32>(mipLevelsNum) : 0;

	for (Uint32 dstMipIdx = 1u; dstMipIdx < mipLevelsNum; ++dstMipIdx)
	{
		const Uint32 srcMipIdx = dstMipIdx - 1u;

		const rg::RGTextureViewHandle srcMip = m_graphBuilder.CreateTextureMipView(entry.texture, srcMipIdx);
		const rg::RGTextureViewHandle dstMip = m_graphBuilder.CreateTextureMipView(entry.texture, dstMipIdx);

		GenerateMaterialTextureMipConstants constants;

		switch (format)
		{
		case rhi::EFragmentFormat::R8_UN_Float:
			constants.inputR    = srcMip;
			constants.rwOutputR = dstMip;
			break;

		case rhi::EFragmentFormat::RG8_UN_Float:
			constants.inputRG    = srcMip;
			constants.rwOutputRG = dstMip;
			break;

		case rhi::EFragmentFormat::RGBA8_UN_Float:
			constants.inputRGBA    = srcMip;
			constants.rwOutputRGBA = dstMip;
			break;

		default:
			SPT_CHECK_NO_ENTRY();
		}

		const Int32 weightMipIdx = static_cast<Int32>(srcMipIdx) + weightMipOffset;
		if (entry.mipsWeight.IsValid() && weightMipIdx >= 0)
		{
			constants.weight        = m_graphBuilder.CreateTextureMipView(entry.mipsWeight, static_cast<Uint32>(weightMipIdx));
			constants.weightChannel = entry.mipsWeightChannel;
		}

		const math::Vector2u dstResolution = dstMip->GetResolution2D();

		m_graphBuilder.Dispatch(RG_DEBUG_NAME("Generate Material Texture Mip"),
								pso,
								math::Vector3u(math::Utils::DivideCeil(dstResolution.x(), 16u), math::Utils::DivideCeil(dstResolution.y(), 16u), 1u),
								constants);
	}
}

} // spt::as::material_compiler
