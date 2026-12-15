#pragma once

#include "SculptorCoreTypes.h"
#include "ECSRegistry.h"
#include "Containers/PagedGenerationalPool.h"


namespace spt::rsc
{

struct DecalData
{
	math::Affine3f transform = math::Affine3f::Identity();

	// Always DefaultPBR material
	ecs::EntityHandle material;

	Real32 opacity  = 1.f;
	Int32  priority = 0;
};


using DecalHandle = lib::PagedGenerationalPool<DecalData>::Handle;


struct DecalsStorage
{
	DecalsStorage()
		: decals("DecalsStorage_DecalsPool")
	{
	}

	lib::PagedGenerationalPool<DecalData> decals;
};

} // spt::rsc
