#include "NearestDepthMips.h"
#include "RenderGraphBuilder.h"
#include "ShaderStructs/ShaderStructs.h"
#include "Pipelines/PSOsLibraryTypes.h"

namespace spt::rsc
{

namespace nearest_depth
{

BEGIN_SHADER_STRUCT(BuildNearestDepthMipsConstants)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2DRef<Real32>, inputDepth)
	SHADER_STRUCT_FIELD(math::Vector2f,               inputInvRes)
	SHADER_STRUCT_FIELD(Uint32,                       downsampleMipsNum)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2DRef<Real32>, rwMip0)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<Real32>,    rwMip1)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<Real32>,    rwMip2)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<Real32>,    rwMip3)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<Real32>,    rwMip4)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(BuildNearestDepthMipsPSO, "Sculptor/RenderStages/DepthPrepass/BuildNearestDepthMips.hlsl", BuildNearestDepthMipsCS);


rg::RGTextureViewHandle BuildNearestDepthMips(rg::RenderGraphBuilder& graphBuilder, rg::RGTextureViewHandle depth)
{
	SPT_PROFILER_FUNCTION();

	SPT_RG_DIAGNOSTICS_SCOPE(graphBuilder, "Nearest Depth Mips");

	// Padding to max tile size keeps every texel of every mip aligned with exactly one screen tile
	const math::Vector2u resolution = math::Utils::DivideCeil(depth->GetResolution2D(), math::Vector2u(maxTileSize, maxTileSize)) * (maxTileSize / 2u);

	const rg::RGTextureViewHandle nearestDepth = graphBuilder.CreateTextureView(RG_DEBUG_NAME("Nearest Depth Mips"), rg::TextureDef(resolution, rhi::EFragmentFormat::R32_S_Float).SetMipLevelsNum(mipsNum));

	// Must match the number of rwMip fields in BuildNearestDepthMipsConstants and the thread group size
	constexpr Uint32 maxMipsPerDispatch = 5u;

	rg::RGTextureViewHandle inputDepth = depth;

	for (Uint32 firstMipIdx = 0u; firstMipIdx < mipsNum; firstMipIdx += maxMipsPerDispatch)
	{
		const Uint32 downsampleMipsNum = std::min(mipsNum - firstMipIdx, maxMipsPerDispatch);

		lib::StaticArray<rg::RGTextureViewHandle, maxMipsPerDispatch> mips;
		for (Uint32 i = 0u; i < downsampleMipsNum; ++i)
		{
			mips[i] = graphBuilder.CreateTextureMipView(nearestDepth, firstMipIdx + i);
		}

		BuildNearestDepthMipsConstants constants;
		constants.inputDepth        = inputDepth;
		constants.inputInvRes       = inputDepth->GetResolution2D().cast<Real32>().cwiseInverse();
		constants.downsampleMipsNum = downsampleMipsNum;
		constants.rwMip0            = mips[0];
		constants.rwMip1            = mips[1];
		constants.rwMip2            = mips[2];
		constants.rwMip3            = mips[3];
		constants.rwMip4            = mips[4];

		graphBuilder.Dispatch(RG_DEBUG_NAME(std::format("Build Nearest Depth (Mips {} - {})", firstMipIdx, firstMipIdx + downsampleMipsNum - 1u)),
							  BuildNearestDepthMipsPSO::pso,
							  math::Utils::DivideCeil(mips[0]->GetResolution(), math::Vector3u(16u, 16u, 1u)),
							  rg::ShaderParams(constants));

		inputDepth = mips[downsampleMipsNum - 1u];
	}

	return nearestDepth;
}

} // nearest_depth

} // spt::rsc
