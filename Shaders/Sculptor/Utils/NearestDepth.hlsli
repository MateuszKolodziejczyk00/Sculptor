#ifndef NEAREST_DEPTH_HLSLI
#define NEAREST_DEPTH_HLSLI

// Layout must match nearest_depth::BuildNearestDepthMips (NearestDepthMips.h): mip 0 is half res, padded to max tile size (128)
float LoadTileNearestDepth(SRVTexture2D<float> nearestDepthMips, uint2 tileCoords, uint tileSize)
{
	SPT_CHECK_MSG(tileSize >= 2u && tileSize <= 128u && countbits(tileSize) == 1u, L"LoadTileNearestDepth: Invalid tile size - {}", tileSize);

	return nearestDepthMips.Load(int3(tileCoords, firstbithigh(tileSize) - 1u));
}

#endif // NEAREST_DEPTH_HLSLI
