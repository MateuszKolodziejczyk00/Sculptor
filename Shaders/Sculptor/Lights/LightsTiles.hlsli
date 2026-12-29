uint2 GetLightsTile(float2 uv, float2 tileSize)
{
    return uint2(uv / tileSize);
}


uint GetLightsTileDataOffset(uint2 tile, uint2 tilesNum, uint lights32PerTile)
{
    return (tile.y * tilesNum.x + tile.x) * lights32PerTile;
}


uint GetLightsTileDataOffsetForLight(uint2 tile, uint2 tilesNum, uint lights32PerTile, uint lightIdx)
{
    return GetLightsTileDataOffset(tile, tilesNum, lights32PerTile) + (lightIdx / 32);
}


// Based on https://themaister.net/blog/2020/01/10/clustered-shading-evolution-in-granite/
uint ClusterMaskRange(uint mask, uint2 range, uint startIdx)
{
	range.x = clamp(range.x, startIdx, startIdx + 32u);
	range.y = clamp(range.y + 1u, range.x, startIdx + 32u);

	const uint numBits = range.y - range.x;
	const uint rangeMask = numBits == 32 ? 0xffffffffu : ((1u << numBits) - 1u) << (range.x - startIdx);
	return mask & uint(rangeMask);
}
