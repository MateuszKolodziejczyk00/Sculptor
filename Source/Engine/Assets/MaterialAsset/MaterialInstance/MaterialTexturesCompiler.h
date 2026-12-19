#pragma once

#include "SculptorCoreTypes.h"
#include "FileSystem/File.h"
#include "RGResources/RGResourceHandles.h"
#include "RHICore/RHITextureTypes.h"


namespace spt::rdr
{
class TextureView;
class Buffer;
} // spt::rdr


namespace spt::rg
{
class RenderGraphBuilder;
} // spt::rg


namespace spt::as
{

struct MaterialTextureDefinition;


namespace material_compiler
{

enum class EMaterialMipsFilter
{
	Linear,
	SRGB,
	TangentNormals,
	Box
};


lib::SharedPtr<rdr::TextureView> TryLoadTexture(const lib::Path& path);

rg::RGTextureViewHandle ConvertNormalMapToEngineSpace(rg::RenderGraphBuilder& graphBuilder, rg::RGTextureViewHandle loadedNormals);
rg::RGTextureViewHandle GenerateHeightMapFromNormals(rg::RenderGraphBuilder& graphBuilder, rg::RGTextureViewHandle normals, rg::RGTextureViewHandle alpha, Real32 maxDepthCm);
rg::RGTextureViewHandle GenerateOcclusionMap(rg::RenderGraphBuilder& graphBuilder, rg::RGTextureViewHandle depth, rg::RGTextureViewHandle normals, rg::RGTextureViewHandle alpha, Real32 maxDepthCm);


class MaterialTexturesCompiler
{
public:

	MaterialTexturesCompiler(lib::MemoryArena& arena, rg::RenderGraphBuilder& graphBuilder);

	// Texture data is laid out in the blob in the order of AddTexture calls. Invalid texture leaves outDef empty.
	// mipsWeight must be added too, unweighted. Each mip is weighted by the weight mip at the same distance from the last mip.
	void AddTexture(MaterialTextureDefinition& outDef, rg::RGTextureViewHandle texture, rhi::EFragmentFormat compressedFormat, EMaterialMipsFilter filter, rg::RGTextureViewHandle mipsWeight = {}, Uint32 mipsWeightChannel = 0u);

	// Blob starts with headerSize bytes reserved for the caller's header
	lib::DynamicArray<Byte> Compile(Uint32 headerSize);

private:

	struct TextureEntry
	{
		MaterialTextureDefinition* def = nullptr;
		rg::RGTextureViewHandle    texture;
		rhi::EFragmentFormat       compressedFormat = rhi::EFragmentFormat::None;
		EMaterialMipsFilter        filter           = EMaterialMipsFilter::Linear;
		rg::RGTextureViewHandle    mipsWeight;
		Uint32                     mipsWeightChannel = 0u;

		lib::ManagedSpan<lib::SharedPtr<rdr::Buffer>> stagedMips;
	};

	void GenerateMips(const TextureEntry& entry);

	lib::MemoryArena&       m_arena;
	rg::RenderGraphBuilder& m_graphBuilder;

	lib::DynamicArenaArray<TextureEntry> m_textures;
};

} // material_compiler

} // spt::as
