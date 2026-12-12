#pragma once

#include "SculptorAliases.h"


namespace spt::vulkan
{

class GPUCrashTracker
{
public:

	static void EnableGPUCrashDumps();

	static void RegisterShaderBinary(const Byte* binary, SizeType size);

	static void SaveGPUCrashDump();
};

} // spt::vulkan
