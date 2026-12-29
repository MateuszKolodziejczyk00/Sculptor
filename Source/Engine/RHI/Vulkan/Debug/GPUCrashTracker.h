#pragma once

#include "SculptorAliases.h"


namespace spt::vulkan
{

class GPUCrashTracker
{
public:

	static void EnableGPUCrashDumps();

	static void RegisterShaderBinary(const Byte* binary, SizeType size);

	// Records VK_EXT_device_address_binding_report events, so that page faults can be matched to (also destroyed) resources
	static void EnableAddressBindingTracking();
	static void DisableAddressBindingTracking();
	static void OnObjectNamed(Uint64 object, const char* name);

	static void SaveGPUCrashDump();
};

} // spt::vulkan
