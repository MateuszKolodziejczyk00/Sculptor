#include "SculptorShader.hlsli"

[[shader_params(BuildTLASInstancesConstants, CONSTS)]]

#include "RayTracing/RTScene.hlsli"


// Scene params can't be used here, they bind rwTLASInstancesData for reading
SPT_NAMED_DESCRIPTOR(RenderEntitiesArray, CONSTS->renderEntities.GetIndex())


// Must match VkGeometryInstanceFlagBitsKHR
#define TLAS_INSTANCE_FLAG_FACING_CULL_DISABLE 0x1
#define TLAS_INSTANCE_FLAG_FORCE_OPAQUE        0x4

// Must match mat::EMaterialFlags
#define MATERIAL_FLAG_DOUBLE_SIDED   0x1
#define MATERIAL_FLAG_CUSTOM_OPACITY 0x2
#define MATERIAL_FLAG_TRANSPARENT    0x4


[numthreads(64, 1, 1)]
void BuildTLASInstancesCS(uint3 globalID : SV_DispatchThreadID)
{
	const uint instanceIdx = globalID.x;

	if (instanceIdx >= CONSTS->instancesNum)
	{
		return;
	}

	const RTInstanceGPUData instance = CONSTS->instances[instanceIdx];

	if (instance.firstGeometryIdx == IDX_NONE_32)
	{
		return;
	}

	float4x4 transform = float4x4(1.f, 0.f, 0.f, 0.f,
								  0.f, 1.f, 0.f, 0.f,
								  0.f, 0.f, 1.f, 0.f,
								  0.f, 0.f, 0.f, 1.f);
	float uniformScale = 1.f;

	if (instance.entityPtr.IsValid())
	{
		const RenderEntityGPUData entityData = instance.entityPtr.Load();
		transform    = entityData.transform;
		uniformScale = entityData.uniformScale;
	}

	const float3 sphereCenter = mul(transform, float4(instance.boundingSphereCenter, 1.f)).xyz;
	const float sphereRadius  = instance.boundingSphereRadius * uniformScale;
	const float3 toSphere     = sphereCenter - CONSTS->viewLocation;

	const bool isTooSmall = Pow2(sphereRadius) < CONSTS->sinMinHalfAngleSq * dot(toSphere, toSphere);
	if (isTooSmall)
	{
		return;
	}

	for (uint idx = 0u; idx < instance.geometriesNum; ++idx)
	{
		const RTGeometryGPUData geometry = CONSTS->geometries[instance.firstGeometryIdx + idx];

		if (geometry.blasAddress == 0u)
		{
			continue;
		}

		const MaterialDataHandle materialDataHandle = CONSTS->materialSets[instance.materialSet + idx];
		const MaterialDrawGPUData materialDraw      = CONSTS->materialDraws[materialDataHandle.id];

		const uint materialFlags   = uint(materialDraw.materialFlags);
		const bool isDoubleSided   = (materialFlags & MATERIAL_FLAG_DOUBLE_SIDED) != 0u;
		const bool isCustomOpacity = (materialFlags & MATERIAL_FLAG_CUSTOM_OPACITY) != 0u;
		const bool isTransparent   = (materialFlags & MATERIAL_FLAG_TRANSPARENT) != 0u;

		const uint mask  = isTransparent ? RT_INSTANCE_FLAG_TRANSPARENT : RT_INSTANCE_FLAG_OPAQUE;
		const uint flags = (isDoubleSided ? TLAS_INSTANCE_FLAG_FACING_CULL_DISABLE : 0u) | (isCustomOpacity ? 0u : TLAS_INSTANCE_FLAG_FORCE_OPAQUE);

		const uint tlasInstanceIdx = CONSTS->rwTLASInstancesNum.AtomicAdd(0u, 1u);

		TLASBuildInstanceData buildInstance;
		buildInstance.transformRow0           = transform[0];
		buildInstance.transformRow1           = transform[1];
		buildInstance.transformRow2           = transform[2];
		buildInstance.customIdxAndMask        = tlasInstanceIdx | (mask << 24u);
		buildInstance.sbtRecordOffsetAndFlags = uint(materialDraw.rtHitGroupIdx) | (flags << 24u);
		buildInstance.blasAddress             = geometry.blasAddress;
		CONSTS->rwTLASBuildInstances[tlasInstanceIdx] = buildInstance;

		RTTLASInstanceData tlasInstanceData;
		tlasInstanceData.entity                 = instance.entityPtr;
		tlasInstanceData.materialDataHandle     = materialDataHandle;
		tlasInstanceData.metarialRTFlags        = uint16_t(isDoubleSided ? MATERIAL_RT_DOUBLE_SIDED : 0u);
		tlasInstanceData.instanceType           = uint16_t(instance.instanceType);
		tlasInstanceData.indicesDataUGBOffset   = geometry.indicesDataUGBOffset;
		tlasInstanceData.locationsDataUGBOffset = geometry.locationsDataUGBOffset;
		tlasInstanceData.uvsDataUGBOffset       = geometry.uvsDataUGBOffset;
		tlasInstanceData.normalsDataUGBOffset   = geometry.normalsDataUGBOffset;
		tlasInstanceData.uvsMin                 = geometry.uvsMin;
		tlasInstanceData.uvsRange               = geometry.uvsRange;
		CONSTS->rwTLASInstancesData[tlasInstanceIdx] = tlasInstanceData;
	}
}
