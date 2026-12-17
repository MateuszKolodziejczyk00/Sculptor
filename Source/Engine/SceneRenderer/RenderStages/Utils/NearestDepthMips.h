#pragma once

#include "SculptorCoreTypes.h"
#include "RGResources/RGResourceHandles.h"


namespace spt::rg
{
class RenderGraphBuilder;
} // spt::rg


namespace spt::rsc
{

namespace nearest_depth
{

// Mip 0 is half res, so mip k stores nearest depth of 2^(k+1) tiles. Read with LoadTileNearestDepth from Utils/NearestDepth.hlsli
constexpr Uint32 mipsNum     = 8u;
constexpr Uint32 maxTileSize = 2u << (mipsNum - 1u);

rg::RGTextureViewHandle BuildNearestDepthMips(rg::RenderGraphBuilder& graphBuilder, rg::RGTextureViewHandle depth);

} // nearest_depth

} // spt::rsc
