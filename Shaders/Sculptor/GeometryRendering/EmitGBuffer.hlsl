#include "SculptorShader.hlsli"
#include "GeometryRendering/GeometryDefines.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]

[[shader_params(EmitGBufferConstants, CONSTS)]]

[[shader_params(MaterialBatchConstants, BATCH)]]

#define SPT_MATERIAL_SAMPLE_CUSTOM_DERIVATIVES 1
#define SPT_MATERIAL_ENABLE_DETAIL 1

#include "SceneRendering/GPUScene.hlsli"
#include "Utils/Quaternion.hlsli"
#include "Utils/Wave.hlsli"
#include "Utils/GBuffer/GBuffer.hlsli"
#include "GeometryRendering/GeometryCommon.hlsli"
#include "Terrain/SceneTerrain.hlsli"
#include "Terrain/Grass/GrassGeometry.hlsli"
#include "Terrain/Grass/GrassMaterial.hlsli"
#include "Materials/MaterialSystem.hlsli"
#include "GeometryRendering/Decals.hlsli"


#define MS_GROUP_SIZE_X 8
#define MS_GROUP_SIZE_Y 4
#define MS_GROUP_SIZE 32

// We output quads (2 triangles) in 8 x 4 blocks
//  This gives us 64 triangles and 45 vertices
#define MAX_NUM_PRIMS 64
#define MAX_NUM_VERTS 45


struct OutputVertex
{
	float4 locationCS : SV_Position;
	float2 screenUV   : TEXCOORD;
};


uint LocalVertexLocationToIndex(uint2 localLocation)
{
	return localLocation.x + localLocation.y * 9;
}


uint2 IndexToLocalVertexLocation(uint index)
{
	return uint2(index % 9, index / 9);
}


[outputtopology("triangle")]
[numthreads(MS_GROUP_SIZE, 1, 1)]
void EmitGBuffer_MS(
	in uint3 localID : SV_GroupThreadID,
	in uint3 groupID : SV_GroupID,
	out vertices OutputVertex outVerts[MAX_NUM_VERTS],
	out indices uint3 outTriangles[MAX_NUM_PRIMS]
	)
{
	const uint2 groupLocationOnGrid = uint2(groupID.x % CONSTS->groupsPerRow, groupID.x / CONSTS->groupsPerRow);
	const uint2 globalTileID = groupLocationOnGrid * uint2(MS_GROUP_SIZE_X, MS_GROUP_SIZE_Y) + uint2(localID.x % MS_GROUP_SIZE_X, localID.x / MS_GROUP_SIZE_X);

	const uint2 materialDepthTile = CONSTS->materialDepthTilesTexture.Load(uint3(globalTileID, 0u)).xy;
	const uint materialBatchIdx = BATCH->materialBatchIdx;

	const bool tileContainsMaterial = materialDepthTile.x <= materialBatchIdx && materialBatchIdx <= materialDepthTile.y;

	const uint2 tileContainsMaterialBallot = WaveActiveBallot(tileContainsMaterial).xy;
	const uint tilesContainingMaterialNum = countbits(tileContainsMaterialBallot.x) + countbits(tileContainsMaterialBallot.y);

	const uint outputTileIdx = GetCompactedIndex(tileContainsMaterialBallot, WaveGetLaneIndex());

	const uint trianglesNum = tilesContainingMaterialNum * 2;

	SetMeshOutputCounts(MAX_NUM_VERTS, trianglesNum);

	const float2 groupNDCLocation = -1.f + groupLocationOnGrid * float2(MS_GROUP_SIZE_X, MS_GROUP_SIZE_Y) * CONSTS->tileSizeNDC;

	for (uint vertexIdx = localID.x; vertexIdx < MAX_NUM_VERTS; vertexIdx += MS_GROUP_SIZE)
	{
		const uint2 vertexLocation = IndexToLocalVertexLocation(vertexIdx);

		const float3 vertexPositionNDC = float3(groupNDCLocation + vertexLocation * CONSTS->tileSizeNDC, BATCH->materialBatchDepth);
		OutputVertex vertex;
		vertex.locationCS = float4(vertexPositionNDC, 1.0f);
		vertex.screenUV   = (vertexPositionNDC.xy + 1.f) * 0.5f;

		outVerts[vertexIdx] = vertex;
	}

	if (tileContainsMaterial)
	{
		const uint localTileIdx = localID.x;
		const uint outputTriangleIdx = outputTileIdx * 2;

		const uint2 localTileOffset = uint2(localTileIdx % 8, localTileIdx / 8);
		
		outTriangles[outputTriangleIdx][0] = LocalVertexLocationToIndex(localTileOffset);
		outTriangles[outputTriangleIdx][1] = LocalVertexLocationToIndex(localTileOffset + uint2(1, 0));
		outTriangles[outputTriangleIdx][2] = LocalVertexLocationToIndex(localTileOffset + uint2(0, 1));

		outTriangles[outputTriangleIdx + 1][0] = LocalVertexLocationToIndex(localTileOffset + uint2(1, 0));
		outTriangles[outputTriangleIdx + 1][1] = LocalVertexLocationToIndex(localTileOffset + uint2(0, 1));
		outTriangles[outputTriangleIdx + 1][2] = LocalVertexLocationToIndex(localTileOffset + uint2(1, 1));
	}
}


struct VertexData
{
	float3 worldLocation;
	float4 clipSpace;
	float3 normal;
	float3 tangent;
	float3 bitangent;
	float2 uv;
};


VertexData ProcessVertex(in RenderEntityGPUData entityData, in const SubmeshGPUData submesh, in const MeshletGPUData meshlet, in uint vertexIdx, inout bool hasTangent)
{
	const uint meshletGlobalVertexIndicesOffset = submesh.meshletsVerticesDataOffset + meshlet.meshletVerticesOffset;
	const uint globalVertexIdx    = UGB().LoadVertexIndex(meshletGlobalVertexIndicesOffset, vertexIdx);
	const float3 vertexLocation   = UGB().LoadLocation(submesh.locationsOffset, globalVertexIdx);
	const float3 vertexLocationWS = mul(entityData.transform, float4(vertexLocation, 1.f)).xyz;
	const float4 vertexCS = mul(VIEW->sceneView.viewProjectionMatrix, float4(vertexLocationWS, 1.f));

	VertexData vertexData;
	vertexData.clipSpace = vertexCS;
	vertexData.worldLocation = vertexLocationWS;

	if (submesh.normalsOffset != IDX_NONE_32)
	{
		const float3 vertexNormal = UGB().LoadNormal(submesh.normalsOffset, globalVertexIdx);
		vertexData.normal = normalize(mul(entityData.transform, float4(vertexNormal, 0.f)).xyz);

		hasTangent = hasTangent && submesh.tangentsOffset != IDX_NONE_32;
		if (hasTangent)
		{
			const float4 vertexTangent = UGB().LoadTangent(submesh.tangentsOffset, globalVertexIdx);
			vertexData.tangent   = normalize(mul(entityData.transform, float4(vertexTangent.xyz, 0.f)).xyz);
			vertexData.bitangent = normalize(cross(vertexData.normal, vertexData.tangent)) * vertexTangent.w;
		}
		else
		{
			vertexData.tangent = normalize(dot(vertexData.normal, UP_VECTOR) > 0.9f ? cross(vertexData.normal, RIGHT_VECTOR) : cross(vertexData.normal, UP_VECTOR));
			vertexData.bitangent = normalize(cross(vertexData.normal, vertexData.tangent));
		}
	}

	const float2 normalizedUV = UGB().LoadNormalizedUV(submesh.uvsOffset, globalVertexIdx);
	vertexData.uv = submesh.uvsMin + normalizedUV * submesh.uvsRange;

	return vertexData;
}


struct InterpolatedVertexData
{
	float3 worldLocation;
	float4 clipSpace;
	float3 normal;
	float3 tangent;
	float3 bitangent;
	bool hasTangent;
	TextureCoord uv;
	float2 uvScale;
#if PASS_ENABLE_DECALS
	float3 dPdx;
	float3 dPdy;
#endif // PASS_ENABLE_DECALS
};


InterpolatedVertexData Interpolate(in VertexData vertices[3], in Barycentrics barycentrics, bool hasTangent)
{
	InterpolatedVertexData interpolatedVD;

	interpolatedVD.normal        = normalize(InterpolateAttribute<float3>(vertices[0].normal, vertices[1].normal, vertices[2].normal, barycentrics));
	interpolatedVD.tangent       = normalize(InterpolateAttribute<float3>(vertices[0].tangent, vertices[1].tangent, vertices[2].tangent, barycentrics));
	interpolatedVD.bitangent     = normalize(InterpolateAttribute<float3>(vertices[0].bitangent, vertices[1].bitangent, vertices[2].bitangent, barycentrics));
	interpolatedVD.hasTangent    = hasTangent;
	interpolatedVD.uv            = InterpolateTextureCoord(vertices[0].uv, vertices[1].uv, vertices[2].uv, barycentrics);
	interpolatedVD.worldLocation = InterpolateAttribute<float3>(vertices[0].worldLocation, vertices[1].worldLocation, vertices[2].worldLocation, barycentrics);
	interpolatedVD.clipSpace     = InterpolateAttribute<float4>(vertices[0].clipSpace, vertices[1].clipSpace, vertices[2].clipSpace, barycentrics);
	interpolatedVD.uvScale       = ComputeUVScale(vertices[0].worldLocation, vertices[1].worldLocation, vertices[2].worldLocation, vertices[0].uv, vertices[1].uv, vertices[2].uv);

#if PASS_ENABLE_DECALS
	const float3 p10 = vertices[1].worldLocation - vertices[0].worldLocation;
	const float3 p20 = vertices[2].worldLocation - vertices[0].worldLocation;
	interpolatedVD.dPdx = p10 * barycentrics.duvw_dx[1] + p20 * barycentrics.duvw_dx[2];
	interpolatedVD.dPdy = p10 * barycentrics.duvw_dy[1] + p20 * barycentrics.duvw_dy[2];
#endif // PASS_ENABLE_DECALS

	return interpolatedVD;
}


InterpolatedVertexData ProcessTriangle(in const GPUVisibleMeshlet visibleMeshlet, in uint triangleIdx, float2 screenPositionClip)
{
	const SubmeshGPUData submesh         = visibleMeshlet.submeshPtr.Load();
	const MeshletGPUData meshlet         = visibleMeshlet.meshletPtr.Load();
	const RenderEntityGPUData entityData = visibleMeshlet.entityPtr.Load();

	const uint primitiveIndicesOffset = submesh.meshletsPrimitivesDataOffset + meshlet.meshletPrimitivesOffset;

	const uint3 vertexIndices = LoadTriangleVertexIndices(primitiveIndicesOffset, triangleIdx);

	bool hasTangent = true;

	VertexData vertexData[3];
	for(uint triangleVertexIdx = 0u; triangleVertexIdx < 3u; ++triangleVertexIdx)
	{
		vertexData[triangleVertexIdx] = ProcessVertex(entityData, submesh, meshlet, vertexIndices[triangleVertexIdx], INOUT hasTangent);
	}

	const Barycentrics barycentrics = ComputeTriangleBarycentrics(screenPositionClip, vertexData[0].clipSpace, vertexData[1].clipSpace, vertexData[2].clipSpace, CONSTS->invScreenResolution);

	InterpolatedVertexData interpolatedData = Interpolate(vertexData, barycentrics, hasTangent);

#ifdef DOUBLE_SIDED
	const float det = determinant(float3x3(vertexData[0].clipSpace.xyw, vertexData[1].clipSpace.xyw, vertexData[2].clipSpace.xyw));
	const bool isBackface = det < 0.f;

	if(isBackface)
	{
		interpolatedData.normal    = -interpolatedData.normal;
		interpolatedData.tangent   = -interpolatedData.tangent;
		interpolatedData.bitangent = -interpolatedData.bitangent;
	}
#endif // DOUBLE_SIDED

	return interpolatedData;
}


MaterialEvaluationParameters CreateMaterialEvalParams(in InterpolatedVertexData vertexData)
{
	MaterialEvaluationParameters materialEvalParams;

	materialEvalParams.normal        = vertexData.normal;
	materialEvalParams.tangent       = vertexData.tangent;
	materialEvalParams.bitangent     = vertexData.bitangent;
	materialEvalParams.hasTangent    = vertexData.hasTangent;
	materialEvalParams.uv            = vertexData.uv;
	materialEvalParams.worldLocation = vertexData.worldLocation;
	materialEvalParams.clipSpace     = vertexData.clipSpace;

	return materialEvalParams;
}


float ApplyParallax(inout float2 uv, in MaterialDepthData materialDepthData, in SamplerState sampler, in float3 toView, in float2 uvScale, in float minSteps = 10.f, in float maxSteps = 32.f)
{
	const float texLevel = 0.f;
	const float heightScale = materialDepthData.maxDepthMeters;

	float layersNum = lerp(maxSteps, minSteps, abs(toView.z)); 
	float layerDepth = 1.f / layersNum;
	float currentLayerDepth = 0.f;

	float2 P = (toView.xy / max(toView.z, 0.05f)) * heightScale * uvScale;
	float2 deltaUV = P / layersNum;

	float2 currentUV = uv;
	float currentDepth = materialDepthData.depthTexture.SampleLevel(sampler, currentUV, texLevel);
	
	float prevHeight = 0.f;

	while (currentLayerDepth < currentDepth)
	{
		prevHeight = currentDepth;
		currentUV -= deltaUV;
		currentDepth = materialDepthData.depthTexture.SampleLevel(sampler, currentUV, texLevel);
		currentLayerDepth += layerDepth;
	}

	float2 prevUV = currentUV + deltaUV;
	float nextDepth = currentDepth - currentLayerDepth;
	float prevDepth = prevHeight - (currentLayerDepth - layerDepth);

	float weight = nextDepth / (nextDepth - prevDepth);
	uv = lerp(currentUV, prevUV, weight);

	const float finalDepth = lerp(currentLayerDepth, currentLayerDepth - layerDepth, weight) * heightScale;
	const float dist = finalDepth / abs(toView.z);
	return dist;
}


float ApplyParallax(inout MaterialEvaluationParameters evalParams, in MaterialDepthData materialDepthData, in SamplerState sampler, in float3 toView, in float2 uvScale, in float minSteps = 10.f, in float maxSteps = 32.f)
{
	return ApplyParallax(INOUT evalParams.uv.uv, materialDepthData, sampler, toView, uvScale, minSteps, maxSteps);
}


float3 ClampNormalToViewHemisphere(in float3 normal, in float3 toView)
{
	const float minNoV = 0.01f;
	const float missingNoV = max(minNoV - dot(normal, toView), 0.f);
	return normalize(normal + toView * missingNoV);
}


struct FS_Output
{
	float4 gBuffer0  : SV_TARGET0;
	float4 gBuffer1  : SV_TARGET1;
	float4 gBuffer2  : SV_TARGET2;
	float3 gBuffer3  : SV_TARGET3;
	uint   gBuffer4  : SV_TARGET4;
	float  occlusion : SV_TARGET5;
#if PASS_ENABLE_POM
	float  pomDepth  : SV_TARGET6;
#endif // PASS_ENABLE_POM
};

FS_Output EmitGBuffer_FS(in OutputVertex vertexInput)
{
	FS_Output output = (FS_Output )0;

	const uint2 pixelCoord = CONSTS->screenResolution * vertexInput.screenUV;
	
	const uint packedVisibilityInfo = CONSTS->visibilityTexture.Load(uint3(pixelCoord, 0u));

	uint visibleMeshletIdx = 0;
	uint visibleTriangleIdx = 0;
	const bool isValidGeometry = UnpackVisibilityInfo(packedVisibilityInfo, OUT visibleMeshletIdx, OUT visibleTriangleIdx);

	if (isValidGeometry)
	{
		const GPUVisibleMeshlet visibleMeshlet = CONSTS->visibleMeshlets[visibleMeshletIdx];
		
		const float2 screenPositionClip = vertexInput.screenUV * 2.f - 1.f;
		const InterpolatedVertexData vertexData = ProcessTriangle(visibleMeshlet, visibleTriangleIdx, screenPositionClip);

		MaterialEvaluationParameters materialEvalParams = CreateMaterialEvalParams(vertexData);

		const PermutationMaterialData materialData = LoadMaterialData(visibleMeshlet.materialDataHandle);

		const float3 toViewWS = normalize(VIEW->sceneView.viewLocation - vertexData.worldLocation);

#if PASS_ENABLE_POM
		float pomDepth = 0.f;
#if MATERIAL_ENABLE_POM
		MaterialDepthData materialDepthData;
		if (PermutationMaterial::TryGetDepthData(materialData, OUT materialDepthData) && materialDepthData.depthTexture.IsValid())
		{
			const float3x3 tbn = float3x3(vertexData.tangent, vertexData.bitangent, vertexData.normal);
			const float3 toViewTS = normalize(mul(tbn, toViewWS));
			pomDepth = ApplyParallax(materialEvalParams, materialDepthData, BindlessSamplers::MaterialAniso(), toViewTS, vertexData.uvScale);
			pomDepth *=  100.f / POM_MAX_DEPTH_OFFSET_CM;
			pomDepth *= abs(dot(VIEW->sceneView.viewForward, toViewWS));
		}
#endif // MATERIAL_ENABLE_POM
#endif // PASS_ENABLE_POM

		MaterialEvaluationOutput evaluatedMaterial = EvaluateMaterial(materialEvalParams, materialData);

		evaluatedMaterial.baseColor *= ComputeClearCoatTransmittance(evaluatedMaterial.clearCoatTint, evaluatedMaterial.clearCoatWeight);

#if PASS_ENABLE_DECALS
		const float depth = CONSTS->depthTexture.Load(uint3(pixelCoord, 0u)).x;

		DecalEvaluationParams decalParams;
		decalParams.worldLocation = vertexData.worldLocation;
		decalParams.dPdx          = vertexData.dPdx;
		decalParams.dPdy          = vertexData.dPdy;
		decalParams.pixelCoord    = pixelCoord;
		decalParams.linearDepth   = ComputeLinearDepth(depth, VIEW->sceneView);

		ApplyDecals(*CONSTS->decals, decalParams, INOUT evaluatedMaterial);
#endif // PASS_ENABLE_DECALS

		GBufferData gBufferData;
		gBufferData.baseColor          = evaluatedMaterial.baseColor;
		gBufferData.metallic           = evaluatedMaterial.metallic;
		gBufferData.normal             = ClampNormalToViewHemisphere(evaluatedMaterial.shadingNormal, toViewWS);
		gBufferData.tangent            = vertexData.tangent;
		gBufferData.bitangent          = vertexData.bitangent;
		gBufferData.roughness          = evaluatedMaterial.roughness;
		gBufferData.clearCoatWeight    = evaluatedMaterial.clearCoatWeight;
		gBufferData.clearCoatRoughness = evaluatedMaterial.clearCoatRoughness;
		gBufferData.emissive           = evaluatedMaterial.emissiveColor;

		const GBufferOutput gBufferOutput = EncodeGBuffer(gBufferData);

		output.gBuffer0  = gBufferOutput.gBuffer0;
		output.gBuffer1  = gBufferOutput.gBuffer1;
		output.gBuffer2  = gBufferOutput.gBuffer2;
		output.gBuffer3  = gBufferOutput.gBuffer3;
		output.gBuffer4  = gBufferOutput.gBuffer4;
		output.occlusion = evaluatedMaterial.occlusion;
#if PASS_ENABLE_POM
		output.pomDepth  = pomDepth;
#endif // PASS_ENABLE_POM
	}

	return output;
}


FS_Output EmitTerrainGBuffer_FS(in OutputVertex vertexInput)
{
	const uint2  pixelCoord = CONSTS->screenResolution * vertexInput.screenUV;
	const float  depth      = CONSTS->depthTexture.Load(uint3(pixelCoord, 0u)).x;
	const float3 ndc        = float3(vertexInput.screenUV * 2.f - 1.f, depth);

	const float3 locationWS = NDCToWorldSpace(ndc, VIEW->sceneView);

	const TerrainInterface terrain = SceneTerrain();

	const float3 terrainNormal    = terrain.GetNormal(locationWS.xy);
	const float3 terrainTangent   = terrain.GetTangent(locationWS.xy);
	const float3 terrainBitangent = terrain.GetBitangent(locationWS.xy);

	MaterialEvaluationParameters materialEvalParams;
	materialEvalParams.normal        = terrainNormal;
	materialEvalParams.tangent       = terrainTangent;
	materialEvalParams.bitangent     = terrainBitangent;
	materialEvalParams.hasTangent    = true;
	materialEvalParams.uv            = TextureCoord::Zero(); // No UVs for terrain, we use world position instead
	materialEvalParams.worldLocation = locationWS;
	materialEvalParams.clipSpace     = float4(ndc, 1.f);

	const PermutationMaterialData materialData = (PermutationMaterialData)0; // Terrain material data is not used, we sample terrain materials directly in EvaluateTerrainMaterial

	const float3 toViewWS = normalize(VIEW->sceneView.viewLocation - locationWS);

#if PASS_ENABLE_POM
	float pomDepth = 0.f;
#if defined(TERRAIN_MATERIAL) && MATERIAL_ENABLE_POM
	TerrainPOMData terrainPOM = GetTerrainPOMDepthData(materialEvalParams);
	if (terrainPOM.matDepth.depthTexture.IsValid())
	{
		const float3x3 tbn = float3x3(terrainTangent, terrainBitangent, terrainNormal);
		const float3 toViewTS = normalize(mul(tbn, toViewWS));

		pomDepth = ApplyParallax(terrainPOM.uv, terrainPOM.matDepth, BindlessSamplers::LinearRepeat(), toViewTS, terrainPOM.uvScale);
		pomDepth *= terrainPOM.pomStrenght;

		materialEvalParams.worldLocation -= toViewWS * pomDepth;

		pomDepth *=  100.f / POM_MAX_DEPTH_OFFSET_CM;
		pomDepth *= abs(dot(VIEW->sceneView.viewForward, toViewWS));
	}
#endif // defined(TERRAIN_MATERIAL) && MATERIAL_ENABLE_POM
#endif // PASS_ENABLE_POM

	MaterialEvaluationOutput evaluatedMaterial = EvaluateMaterial(materialEvalParams, materialData);

	GBufferData gBufferData;
	gBufferData.baseColor = evaluatedMaterial.baseColor;
	gBufferData.metallic  = evaluatedMaterial.metallic;
	gBufferData.normal    = ClampNormalToViewHemisphere(evaluatedMaterial.shadingNormal, toViewWS);
	gBufferData.tangent   = terrainTangent;
	gBufferData.bitangent = terrainBitangent;
	gBufferData.roughness = evaluatedMaterial.roughness;
	gBufferData.emissive  = evaluatedMaterial.emissiveColor;

	const GBufferOutput gBufferOutput = EncodeGBuffer(gBufferData);

	FS_Output output = (FS_Output)0;
	output.gBuffer0  = gBufferOutput.gBuffer0;
	output.gBuffer1  = gBufferOutput.gBuffer1;
	output.gBuffer2  = gBufferOutput.gBuffer2;
	output.gBuffer3  = gBufferOutput.gBuffer3;
	output.gBuffer4  = gBufferOutput.gBuffer4;
	output.occlusion = evaluatedMaterial.occlusion;
#if PASS_ENABLE_POM
	output.pomDepth  = pomDepth;
#endif // PASS_ENABLE_POM

	return output;
}


FS_Output EmitGrassGBuffer_FS(in OutputVertex vertexInput)
{
	const uint2 pixelCoord = CONSTS->screenResolution * vertexInput.screenUV;
	
	const uint packedVisibilityInfo = CONSTS->visibilityTexture.Load(uint3(pixelCoord, 0u));

	uint grassBladeIdx = 0;
	uint triangleIdx = 0;
	uint lodIdx = 0;
	UnpackGrassVisibilityInfo(packedVisibilityInfo, OUT grassBladeIdx, OUT triangleIdx, OUT lodIdx);

	const GrassBladeDef bladeDef = CONSTS->grassBladeDefsLODs[lodIdx].Load(grassBladeIdx);

	GrassVertexProcessor grassProcessor = GrassVertexProcessor::Create(bladeDef);

	GrassBladeVertex triangleVertex[3];
	ProcessGrassBladeTriangleVertices(grassProcessor, triangleIdx, OUT triangleVertex[0], OUT triangleVertex[1], OUT triangleVertex[2]);

	const float4 triangleVertexCS0 = mul(VIEW->sceneView.viewProjectionMatrix, float4(triangleVertex[0].location, 1.f));
	const float4 triangleVertexCS1 = mul(VIEW->sceneView.viewProjectionMatrix, float4(triangleVertex[1].location, 1.f));
	const float4 triangleVertexCS2 = mul(VIEW->sceneView.viewProjectionMatrix, float4(triangleVertex[2].location, 1.f));
	const float2 screenPositionClip = vertexInput.screenUV * 2.f - 1.f;
	const Barycentrics barycentrics = ComputeTriangleBarycentrics(screenPositionClip, triangleVertexCS0, triangleVertexCS1, triangleVertexCS2, CONSTS->invScreenResolution);

	const float3 locationWS = InterpolateAttribute<float3>(triangleVertex[0].location, triangleVertex[1].location, triangleVertex[2].location, barycentrics);
	float3 triangleNormal = normalize(InterpolateAttribute<float3>(triangleVertex[0].normal, triangleVertex[1].normal, triangleVertex[2].normal, barycentrics));

	// Blades are two sided, so face is chosen by geometric normal before rounding it towards blade edges (rounding bends normals outwards on both sides)
	const float3 toViewWS = normalize(VIEW->sceneView.viewLocation - locationWS);
	if (dot(triangleNormal, toViewWS) < 0.f)
	{
		triangleNormal = -triangleNormal;
	}

	const float widthAlpha = InterpolateAttribute<float>(triangleVertex[0].widthAlpha, triangleVertex[1].widthAlpha, triangleVertex[2].widthAlpha, barycentrics);
	triangleNormal = normalize(triangleNormal + grassProcessor.GetBladeTangent() * widthAlpha * 0.5f);

	// Blades have no transmission, so ones facing away from the light would be black. Bending normals up lights the field more like the ground under it
	triangleNormal = normalize(triangleNormal + float3(0.f, 0.f, 0.8f));

	float3 triangleTangent = grassProcessor.GetBladeTangent();
	triangleTangent = normalize(triangleTangent - triangleNormal * dot(triangleTangent, triangleNormal));
	const float3 triangleBitangent = normalize(cross(triangleNormal, triangleTangent));

	const float bladeHeightAlpha = saturate(InterpolateAttribute<float>(triangleVertex[0].heightAlpha, triangleVertex[1].heightAlpha, triangleVertex[2].heightAlpha, barycentrics));
	const EvaluatedGrassMaterial grassMaterial = EvaluateGrassMaterial(bladeHeightAlpha, grassProcessor.bladeRng, grassProcessor.clumpRng);
	
	GBufferData gBufferData;
	gBufferData.baseColor          = grassMaterial.baseColor;
	gBufferData.metallic           = 0.f;
	gBufferData.normal             = triangleNormal;
	gBufferData.tangent            = triangleTangent;
	gBufferData.bitangent          = triangleBitangent;
	gBufferData.roughness          = grassMaterial.roughness;
	gBufferData.emissive           = 0.f;
	gBufferData.clearCoatWeight    = 0.f;
	gBufferData.clearCoatRoughness = 0.f;

	const GBufferOutput gBufferOutput = EncodeGBuffer(gBufferData);

	FS_Output output = (FS_Output)0;
	output.gBuffer0  = gBufferOutput.gBuffer0;
	output.gBuffer1  = gBufferOutput.gBuffer1;
	output.gBuffer2  = gBufferOutput.gBuffer2;
	output.gBuffer3  = gBufferOutput.gBuffer3;
	output.gBuffer4  = gBufferOutput.gBuffer4;
	output.occlusion = grassMaterial.visibility;
#if PASS_ENABLE_POM
	output.pomDepth  = 0.f;
#endif // PASS_ENABLE_POM

	return output;
}
