#include "SculptorShader.hlsli"
#include "GeometryRendering/GeometryDefines.hlsli"

#if GEOMETRY_PASS_IDX != SPT_GEOMETRY_VISIBLE_GEOMETRY_PASS && GEOMETRY_PASS_IDX != SPT_GEOMETRY_DISOCCLUDED_GEOMETRY_PASS
	#error "Invalid geometry pass index"
#endif

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]

[[shader_params(GeometryGPUBatchData, BATCH)]]

[[shader_params(GeometryCullingParams, PARAMS_GEOMETRY_CULLING)]]

#if GEOMETRY_PASS_IDX == SPT_GEOMETRY_VISIBLE_GEOMETRY_PASS
[[shader_params(GeometryCullSubmeshes_VisibleGeometryPassParams, PASS)]]
#elif GEOMETRY_PASS_IDX == SPT_GEOMETRY_DISOCCLUDED_GEOMETRY_PASS
[[shader_params(GeometryCullSubmeshes_DisoccludedGeometryPassParams, PASS)]]
#endif // GEOMETRY_PASS_IDX

#include "Utils/Wave.hlsli"
#include "Utils/Culling.hlsli"
#include "GeometryRendering/GeometryCommon.hlsli"


#if GEOMETRY_PASS_IDX == SPT_GEOMETRY_VISIBLE_GEOMETRY_PASS
void AppendOccludedBatchElement(in OccludedBatchElement occludedBatchElem)
{
	const uint2 submeshOccludedBallot = WaveActiveBallot(true).xy;
	const uint occludedSubmeshesNum = countbits(submeshOccludedBallot.x) + countbits(submeshOccludedBallot.y);
	uint outputOccludedBatchElemIdx = 0;
	if (WaveIsFirstLane())
	{
		outputOccludedBatchElemIdx = PASS->occludedBatchElementsCount.AtomicAdd(0u, occludedSubmeshesNum);

		const uint newOccludedSubmeshesCount = outputOccludedBatchElemIdx + occludedSubmeshesNum;
		const uint groupsToDispatch = (newOccludedSubmeshesCount + 63u) / 64u;

		PASS->dispatchOccludedElementsCommand.Cast<uint>().AtomicMax(0, groupsToDispatch);
	}
	outputOccludedBatchElemIdx = WaveReadLaneFirst(outputOccludedBatchElemIdx) + GetCompactedIndex(submeshOccludedBallot, WaveGetLaneIndex());

	PASS->occludedBatchElements[outputOccludedBatchElemIdx] = occludedBatchElem;
}
#endif // GEOMETRY_PASS_IDX == SPT_GEOMETRY_VISIBLE_GEOMETRY_PASS


void AppendTaskGroups(in uint batchElemIdx, in uint taskGroupsNum)
{
	const uint waveTaskGroupsNum = WaveActiveSum(taskGroupsNum);
	uint firstTaskGroupIdx = 0u;
	if (WaveIsFirstLane())
	{
		firstTaskGroupIdx = PASS->taskGroupsNums.AtomicAdd(BATCH->batchIdx, waveTaskGroupsNum);

		const uint drawnTaskGroupsNum = min(firstTaskGroupIdx + waveTaskGroupsNum, PASS->taskGroupsCapacity);
		PASS->drawTaskGroupsCommand.Cast<uint>().AtomicMax(0u, drawnTaskGroupsNum);
	}
	firstTaskGroupIdx = WaveReadLaneFirst(firstTaskGroupIdx) + WavePrefixSum(taskGroupsNum);

	const uint endTaskGroupIdx = min(firstTaskGroupIdx + taskGroupsNum, PASS->taskGroupsCapacity);

	for (uint taskGroupIdx = firstTaskGroupIdx; taskGroupIdx < endTaskGroupIdx; ++taskGroupIdx)
	{
		GeometryTaskGroup taskGroup;
		taskGroup.batchElemIdx         = batchElemIdx;
		taskGroup.firstLocalMeshletIdx = (taskGroupIdx - firstTaskGroupIdx) * TS_GROUP_SIZE;

		PASS->taskGroups[taskGroupIdx] = taskGroup;
	}
}


struct CS_INPUT
{
	uint3 globalID : SV_DispatchThreadID;
};


[numthreads(64, 1, 1)]
void CullSubmeshesCS(CS_INPUT input)
{
#if GEOMETRY_PASS_IDX == SPT_GEOMETRY_VISIBLE_GEOMETRY_PASS
	const uint batchElementIdx = input.globalID.x;
#elif GEOMETRY_PASS_IDX == SPT_GEOMETRY_DISOCCLUDED_GEOMETRY_PASS
	if(input.globalID.x >= PASS->occludedBatchElementsCount[0])
	{
		return;
	}

	const OccludedBatchElement occludedBatchElem = PASS->occludedBatchElements[input.globalID.x];
	const uint batchElementIdx = occludedBatchElem.batchElemIdx;
#endif // GEOMETRY_PASS_IDX

	const uint elementsNum = min(BATCH->elementsNums[BATCH->batchIdx], BATCH->elementsCapacity);

	if(batchElementIdx < elementsNum)
	{
		const GeometryBatchElement batchElement = BATCH->batchElements[BATCH->elementsOffset + batchElementIdx];
		const SubmeshGPUData submesh            = batchElement.submeshPtr.Load();
		const RenderEntityGPUData entityData    = batchElement.entityPtr.Load();

		const float3 submeshBoundingSphereCenter = mul(entityData.transform, float4(submesh.boundingSphereCenter, 1.f)).xyz;
		const float submeshBoundingSphereRadius = submesh.boundingSphereRadius * entityData.uniformScale;

		bool isSubmeshVisible = false;

		const Sphere submeshBoundingSphere = Sphere::Create(submeshBoundingSphereCenter, submeshBoundingSphereRadius);

#if GEOMETRY_PASS_IDX == SPT_GEOMETRY_VISIBLE_GEOMETRY_PASS

		const bool isSubmeshInFrustum = IsSphereInFrustum(VIEW->cullingData.cullingPlanes, submeshBoundingSphere.center, submeshBoundingSphere.radius);

		if(isSubmeshInFrustum)
		{
			bool isOccluded = false;
			if(PARAMS_GEOMETRY_CULLING->hasHistoryHiZ)
			{
				const HiZCullingProcessor occlusionCullingProcessor = HiZCullingProcessor::Create(PARAMS_GEOMETRY_CULLING->historyHiZTexture, PARAMS_GEOMETRY_CULLING->historyHiZResolution, VIEW->prevFrameSceneView);
				isOccluded = !occlusionCullingProcessor.DoCulling(VIEW->sceneView, submeshBoundingSphere);
			}

			if(isOccluded)
			{
				OccludedBatchElement occludedBatchElem;
				occludedBatchElem.batchElemIdx = batchElementIdx;
				AppendOccludedBatchElement(occludedBatchElem);
			}

			isSubmeshVisible = !isOccluded;
		}

#elif GEOMETRY_PASS_IDX == SPT_GEOMETRY_DISOCCLUDED_GEOMETRY_PASS

		const HiZCullingProcessor occlusionCullingProcessor = HiZCullingProcessor::Create(PARAMS_GEOMETRY_CULLING->hiZTexture, PARAMS_GEOMETRY_CULLING->hiZResolution, VIEW->sceneView);
		isSubmeshVisible = occlusionCullingProcessor.DoCulling(VIEW->sceneView, submeshBoundingSphere);

#endif // GEOMETRY_PASS_IDX

		if(isSubmeshVisible)
		{
			const uint taskGroupsNum = (submesh.meshlets.GetSize() + TS_GROUP_SIZE - 1u) / TS_GROUP_SIZE;

			AppendTaskGroups(batchElementIdx, taskGroupsNum);
		}
	}
}
