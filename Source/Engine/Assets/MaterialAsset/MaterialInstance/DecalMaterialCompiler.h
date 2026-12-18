#pragma once

#include "SculptorCoreTypes.h"
#include "AssetTypes.h"


namespace spt::as
{

struct DecalMaterialDefinition;


namespace material_compiler
{

lib::DynamicArray<Byte> CompileDecalMaterial(const AssetInstance& asset, const DecalMaterialDefinition& definition);

Bool CompileDetailMaterialReference(const AssetInstance& asset, const lib::Path& detailMaterialPath, ResourcePathID& outPathID);

} // material_compiler

} // spt::as
