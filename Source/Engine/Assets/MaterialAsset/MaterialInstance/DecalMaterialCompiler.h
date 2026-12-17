#pragma once

#include "SculptorCoreTypes.h"
#include "AssetTypes.h"


namespace spt::as
{

struct DecalMaterialDefinition;


namespace material_compiler
{

lib::DynamicArray<Byte> CompileDecalMaterial(const AssetInstance& asset, const DecalMaterialDefinition& definition);

} // material_compiler

} // spt::as
