#include "SculptorShader.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]
[[shader_params(GrassBladesVisibilityPassConstants, PARAMS_GRASS_BLADES_VISIBILITY_PASS)]]

#include "GeometryRendering/GeometryCommon.hlsli"
#include "Terrain/Grass/GrassGeometry.hlsli"


#if GRASS_BLADES_LOD == 0
#define GRASS_BLADES_PER_GROUP  16u
#define GRASS_THREADS_PER_BLADE 2u
#else
#define GRASS_BLADES_PER_GROUP  32u
#define GRASS_THREADS_PER_BLADE 1u
#endif


struct MeshVertex
{
	float4 clipSpace : SV_Position;
};


struct PrimitiveData
{
	uint packedVisibilityInfo : PACKED_VISBILITY_INFO;
};


struct MeshShaderInput
{
	uint3 meshGroupID : SV_GroupID;
	uint localID      : SV_GroupIndex;
};


[outputtopology("triangle")]
[numthreads(GRASS_BLADES_PER_GROUP * GRASS_THREADS_PER_BLADE, 1, 1)]
void GrassBladesVisibilityPassMS(in MeshShaderInput input,
								 out vertices MeshVertex outVertices[GRASS_BLADES_PER_GROUP * GRASS_BLADE_VERTICES_NUM],
								 out indices uint3 outTriangles[GRASS_BLADES_PER_GROUP * GRASS_BLADE_TRIANGLES_NUM],
								 out primitives PrimitiveData outPrimitives[GRASS_BLADES_PER_GROUP * GRASS_BLADE_TRIANGLES_NUM])
{
	const uint bladesNum      = PARAMS_GRASS_BLADES_VISIBILITY_PASS->bladesNumLODs[GRASS_BLADES_LOD].Load(0u);
	const uint firstBladeIdx  = input.meshGroupID.x * GRASS_BLADES_PER_GROUP;
	const uint bladesInGroup  = firstBladeIdx < bladesNum ? min(GRASS_BLADES_PER_GROUP, bladesNum - firstBladeIdx) : 0u;
	const uint verticesNum    = bladesInGroup * GRASS_BLADE_VERTICES_NUM;
	const uint trianglesNum   = bladesInGroup * GRASS_BLADE_TRIANGLES_NUM;

	SetMeshOutputCounts(verticesNum, trianglesNum);

	const uint localBladeIdx  = input.localID / GRASS_THREADS_PER_BLADE;
	const uint bladeThreadIdx = input.localID % GRASS_THREADS_PER_BLADE;

	if (localBladeIdx >= bladesInGroup)
	{
		return;
	}

	const uint bladeIdx       = firstBladeIdx + localBladeIdx;
	const uint vertexOffset   = localBladeIdx * GRASS_BLADE_VERTICES_NUM;
	const uint triangleOffset = localBladeIdx * GRASS_BLADE_TRIANGLES_NUM;

	const GrassBladeDef bladeDef = PARAMS_GRASS_BLADES_VISIBILITY_PASS->bladeDefsLODs[GRASS_BLADES_LOD].Load(bladeIdx);
	GrassVertexProcessor vertexProcessor = GrassVertexProcessor::Create(bladeDef);

	for (uint bladeVertexIdx = bladeThreadIdx; bladeVertexIdx < GRASS_BLADE_VERTICES_NUM; bladeVertexIdx += GRASS_THREADS_PER_BLADE)
	{
		const float3 vertexLocationWS = vertexProcessor.GetVertexLocation(bladeVertexIdx);

		outVertices[vertexOffset + bladeVertexIdx].clipSpace = mul(VIEW->sceneView.viewProjectionMatrix, float4(vertexLocationWS, 1.f));
	}

	for (uint bladeTriangleIdx = bladeThreadIdx; bladeTriangleIdx < GRASS_BLADE_TRIANGLES_NUM; bladeTriangleIdx += GRASS_THREADS_PER_BLADE)
	{
		outTriangles[triangleOffset + bladeTriangleIdx] = LoadGrassBladeTriangleIndices(bladeTriangleIdx) + vertexOffset;
		outPrimitives[triangleOffset + bladeTriangleIdx].packedVisibilityInfo = PackGrassVisibilityInfo(bladeIdx, bladeTriangleIdx, GRASS_BLADES_LOD);
	}
}


struct FS_VIS_OUTPUT
{
	uint visibility : SV_TARGET0;
};


FS_VIS_OUTPUT GrassBladesVisibilityPassFS(in PrimitiveData primData)
{
	FS_VIS_OUTPUT output;
	output.visibility = primData.packedVisibilityInfo;
	return output;
}
