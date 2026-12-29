#include "SculptorShader.hlsli"

[[shader_params(RenderSceneConstants, SCENE)]]
[[shader_params(GPURenderView, VIEW)]]

[[shader_params(ExpandDrawsConstants, CONSTS)]]

#include "Utils/Culling.hlsli"
#include "SceneRendering/GPUScene.hlsli"


[numthreads(64, 1, 1)]
void ExpandDrawsCS(uint3 globalID : SV_DispatchThreadID)
{
	const uint drawIdx = globalID.x;

	if (drawIdx >= CONSTS->drawsNum)
	{
		return;
	}

	const DrawGPUData draw = CONSTS->draws[drawIdx];

	if (!draw.meshPtr.IsValid())
	{
		return;
	}

	const RenderEntityGPUData entityData = draw.entityPtr.Load();
	const MeshGPUData mesh               = draw.meshPtr.Load();

	const float3 meshBoundingSphereCenter = mul(entityData.transform, float4(mesh.boundingSphereCenter, 1.f)).xyz;
	const float meshBoundingSphereRadius  = mesh.boundingSphereRadius * entityData.uniformScale;

	if (!IsSphereInFrustum(VIEW->cullingData.cullingPlanes, meshBoundingSphereCenter, meshBoundingSphereRadius))
	{
		return;
	}

	for (uint submeshIdx = 0u; submeshIdx < mesh.submeshes.GetSize(); ++submeshIdx)
	{
		const MaterialDataHandle materialDataHandle = CONSTS->materialSets[draw.materialSet + submeshIdx];
		const MaterialDrawGPUData materialDraw      = CONSTS->materialDraws[materialDataHandle.id];

		if ((uint(materialDraw.drawLists) & CONSTS->drawList) == 0u)
		{
			continue;
		}

		const BatchElementsRange elementsRange = CONSTS->elementsRanges[materialDraw.geometryBatchIdx];

		// Counts also elements over the capacity, so the CPU can read back what the batch requires
		const uint batchElementIdx = CONSTS->rwElementsNums.AtomicAdd(materialDraw.geometryBatchIdx, 1u);

		if (batchElementIdx >= elementsRange.capacity)
		{
			continue;
		}

		GeometryBatchElement batchElement;
		batchElement.entityPtr          = draw.entityPtr;
		batchElement.submeshPtr         = mesh.submeshes.GetElemPtr(submeshIdx);
		batchElement.materialDataHandle = materialDataHandle;
		batchElement.materialBatchIdx   = materialDraw.materialBatchIdx;

		CONSTS->rwElements[elementsRange.offset + batchElementIdx] = batchElement;
	}
}
