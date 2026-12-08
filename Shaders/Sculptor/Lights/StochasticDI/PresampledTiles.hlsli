#ifndef PRESAMPLED_TILES_HLSLI
#define PRESAMPLED_TILES_HLSLI

[[shader_struct(PresampledTileData)]]


// Target can't be 0 for emitters that face away from the line, because they can still light pixels of the tile off the line, and initial sampling would never select them (bias)
static const float emitterCosineFloor = 0.05f;


float EvaluateTileTarget(in PresampledTileData tile, in float3 location, in float3 normal, in float luminance)
{
	const float  t      = clamp(dot(location - tile.lineStart, tile.lineDirection), tile.lineBegin, tile.lineEnd);
	const float3 toLine = tile.lineStart + tile.lineDirection * t - location;
	// Tile footprint radius grows linearly with the distance along the line
	const float  r2     = max(dot(toLine, toLine), max(Pow2(t * tile.radiusPerDistance), 0.01f));
	const float  cosine = max(dot(normal, toLine * rsqrt(max(dot(toLine, toLine), 1e-8f))), emitterCosineFloor);
	return luminance * cosine / r2;
}

#endif // PRESAMPLED_TILES_HLSLI
