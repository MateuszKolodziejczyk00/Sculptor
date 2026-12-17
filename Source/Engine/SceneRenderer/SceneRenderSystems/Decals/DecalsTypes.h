#pragma once

#include "SculptorCoreTypes.h"
#include "ShaderStructs/ShaderStructs.h"
#include "Decals/RenderSceneDecals.h"
#include "Bindless/BindlessTypes.h"


namespace spt::rsc
{

namespace decals_constants
{

// Must match DECAL_CLUSTERS_TILE_SIZE in DecalsClusters.hlsli
static constexpr Uint32 clusterTileSize  = 256u;
// Must match DECAL_CLUSTERS_SLICES_NUM in DecalsClusters.hlsli
static constexpr Uint32 clusterSlicesNum = 32u;
static constexpr Real32 maxDistance      = 160.f;

// Must match DECAL_CLUSTERS_FINE_TILE_SIZE in DecalsClusters.hlsli
static constexpr Uint32 clusterFineTileSize = 32u;
SPT_STATIC_CHECK(clusterTileSize % clusterFineTileSize == 0u);

// Must match MAX_DECALS_PER_CLUSTER in DecalsClusters.hlsli
static constexpr Uint32 maxDecalsPerCluster = 256u;

} // decals_constants


BEGIN_SHADER_STRUCT(GPUDecalsViewData)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<GPUDecal>, decals)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<Uint32>,   clustersDecals)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<Uint32>,   clustersDecalsNum)
	SHADER_STRUCT_FIELD(gfx::TypedBuffer<Uint32>,   fineClustersMasks)
	SHADER_STRUCT_FIELD(math::Vector2u,             clustersTilesNum)
	SHADER_STRUCT_FIELD(math::Vector2u,             fineClustersTilesNum)
	SHADER_STRUCT_FIELD(Uint32,                     clusterSlicesNum)
	SHADER_STRUCT_FIELD(Real32,                     maxDistance)
END_SHADER_STRUCT();

} // spt::rsc
