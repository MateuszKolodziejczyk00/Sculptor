#include "MeshPrefab.h"
#include "PrefabAsset.h"
#include "MeshAsset.h"
#include "MaterialAsset.h"
#include "AssetsSystem.h"
#include "World.h"
#include "ThreadContext.h"


SPT_DEFINE_LOG_CATEGORY(PrefabMeshEntity, true);

namespace spt::gf
{

static constexpr lib::HashedString::KeyType materialsMember = lib::HashedString::HashString("materials");


struct CompiledMeshEntity
{
	Transform transform;

	as::ResourcePathID mesh = as::InvalidResourcePathID;
	Uint32 materialsNum = 0u;
};


static lib::Span<const as::ResourcePathID> GetMaterialIDs(lib::Span<const Byte> compiledData)
{
	const CompiledMeshEntity& compiledMesh = *reinterpret_cast<const CompiledMeshEntity*>(compiledData.data());
	return lib::Span<const as::ResourcePathID>(reinterpret_cast<const as::ResourcePathID*>(compiledData.data() + sizeof(CompiledMeshEntity)), compiledMesh.materialsNum);
}

PrefabMeshRuntimeData::PrefabMeshRuntimeData(const as::PrefabEntityInitParams& params)
{
	TCX_SCRATCH_SCOPE();

	const lib::Span<const as::ResourcePathID> materialIDs = GetMaterialIDs(params.compiledData);
	if (materialIDs.empty())
	{
		return;
	}

	const lib::Span<mat::MaterialHandle> materialHandles = tcx::Scratch().AllocateSpanUninitialized<mat::MaterialHandle>(materialIDs.size());
	for (Uint32 matIdx = 0u; matIdx < materialIDs.size(); ++matIdx)
	{
		const as::MaterialAssetHandle material = params.assetsSystem.GetLoadedAsset<as::MaterialAsset>(materialIDs[matIdx]);
		if (!material.IsValid())
		{
			SPT_LOG_ERROR(PrefabMeshEntity, "Material {} of PrefabMeshEntity is invalid, the entity will not be spawned", matIdx);
			return;
		}

		materialHandles[matIdx] = material->GetMaterialEntity();
		SPT_CHECK(materialHandles[matIdx].valid());
	}

	defaultMaterialSet = rsc::MaterialSets::Get().Create(materialHandles);
}


lib::DynamicArray<Byte> PrefabMeshEntityDefinition::Compile(as::PrefabCompiler& compiler) const
{
	const Uint32 materialsNum = static_cast<Uint32>(materials.size());
	const Uint32 materialsDataSize = materialsNum * sizeof(as::ResourcePathID);

	CompiledMeshEntity compiledEntity;
	compiledEntity.transform.location = location;
	compiledEntity.transform.rotation = rotation;
	compiledEntity.transform.scale    = scale;

	compiledEntity.mesh = as::prefab_compiler_api::CreateAssetDependency(compiler, mesh);

	compiledEntity.materialsNum = materialsNum;

	const Uint32 compiledDataSize = sizeof(CompiledMeshEntity) + materialsDataSize;
	lib::DynamicArray<Byte> compiledData(compiledDataSize);
	std::memcpy(compiledData.data(), &compiledEntity, sizeof(CompiledMeshEntity));

	lib::Span<as::ResourcePathID> outMaterialIDs(reinterpret_cast<as::ResourcePathID*>(compiledData.data() + sizeof(CompiledMeshEntity)), materialsNum);
	for(Uint32 matIdx = 0u; matIdx < materialsNum; ++matIdx)
	{
		outMaterialIDs[matIdx] = as::prefab_compiler_api::CreateAssetDependency(compiler, materials[matIdx]);
	}

	return compiledData;
}

lib::TypeID PrefabMeshEntityDefinition::GetParameterType(const as::PrefabParameterResolveContext& context, lib::HashedString::KeyType member, Uint32 elementIdx) const
{
	return (member == materialsMember && elementIdx < materials.size()) ? lib::TypeID(lib::TypeInfo<as::MaterialAssetHandle>::id) : lib::TypeID(0u);
}

void PrefabMeshEntityDefinition::ApplyParameter(const SetParameterContext& context, const as::CompiledPrefabBinding& binding, const as::PrefabParameterPayload& payload)
{
	SPT_CHECK(binding.memberKey == materialsMember);

	const Uint32 idxInType = context.prefabInstance.prefab->GetIdxInType(binding.entityIdx);
	const MeshEntityHandle meshHandle = context.world.meshes.ranges.GetRef(context.prefabInstance.meshes, idxInType);
	MeshEntity& mesh = context.world.meshes.entities.GetRef(meshHandle);

	const as::MaterialAssetHandle& materialAsset = *static_cast<const as::MaterialAssetHandle*>(payload.data);
	SPT_CHECK(materialAsset.IsValid());

	const mat::MaterialHandle material = materialAsset->GetMaterialEntity();
	SPT_CHECK(material.valid());

	rsc::MaterialSets& materialSets = rsc::MaterialSets::Get();

	const lib::Span<const mat::MaterialHandle> prevMaterials = materialSets.GetMaterials(mesh.render.materialSet);
	SPT_CHECK(binding.elementIdx < prevMaterials.size());

	if (prevMaterials[binding.elementIdx] == material)
	{
		return;
	}

	// Shared with the prefab, or with the draw that the previous frame may still be rendering
	if (materialSets.IsShared(mesh.render.materialSet))
	{
		TCX_SCRATCH_SCOPE();

		const lib::Span<mat::MaterialHandle> newMaterials = tcx::Scratch().AllocateSpanUninitialized<mat::MaterialHandle>(prevMaterials.size());
		std::ranges::copy(prevMaterials, newMaterials.begin());
		newMaterials[binding.elementIdx] = material;

		mesh.render.materialSet = materialSets.Create(newMaterials);
	}
	else
	{
		materialSets.SetMaterial(mesh.render.materialSet, binding.elementIdx, material);
	}

	context.world.meshes.entities.MarkAsDirty(meshHandle);
}

void PrefabMeshEntityDefinition::Spawn(const TypedEntitySpawnParams<RuntimeData>& params)
{
	SpawnContext& context = params.context;

	const CompiledMeshEntity& compiledMesh = *reinterpret_cast<const CompiledMeshEntity*>(params.compiledData.data());

	as::MeshAssetHandle meshAsset = context.assetsSystem.GetLoadedAsset<as::MeshAsset>(compiledMesh.mesh);
	if (!meshAsset.IsValid())
	{
		SPT_LOG_ERROR(PrefabMeshEntity, "Failed to spawn PrefabMeshEntity - mesh asset ({}) is invalid. Resolved path: {}", compiledMesh.mesh, context.assetsSystem.ResolvePath(compiledMesh.mesh).GetPath());
		return;
	}

	if (meshAsset->GetSubmeshesNum() != compiledMesh.materialsNum)
	{
		SPT_LOG_ERROR(PrefabMeshEntity, "Failed to spawn PrefabMeshEntity - number of materials ({}) does not match number of submeshes ({}) in mesh asset ({})", compiledMesh.materialsNum, meshAsset->GetSubmeshesNum(), compiledMesh.mesh);
		return;
	}

	const rsc::MaterialSetHandle& materialSet = params.runtimeData.defaultMaterialSet;
	if (!materialSet.IsValid())
	{
		return;
	}

	const MeshEntityHandle meshHandle = context.world.meshes.entities.Add(MeshEntity
		{
			.def =
			{
				.mesh         = meshAsset,
				.transform    = compiledMesh.transform,
				.owningPrefab = &context.prefabInstance
			},
			.render =
			{
				.materialSet = materialSet
			}
		});

	context.world.meshes.ranges.GetRef(context.prefabInstance.meshes, params.idxInType) = meshHandle;
}

} // spt::gf
