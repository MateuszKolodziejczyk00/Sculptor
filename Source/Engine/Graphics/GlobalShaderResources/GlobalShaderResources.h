#pragma once

#include "GraphicsMacros.h"
#include "SculptorCoreTypes.h"
#include "Plugins/Plugin.h"
#include "Generated/GlobalShaderResourcesDef.h"


namespace spt::rdr
{
class Buffer;
} // spt::rdr


namespace spt::gfx
{

class GRAPHICS_API GlobalShaderResourcesManager : public engn::Plugin
{
	using Super = engn::Plugin;

public:

	GlobalShaderResourcesManager() = default;

	static GlobalShaderResourcesManager& Get();

	const GlobalShaderResources& GetResources() const { return m_resources; }

	void UpdateResources(const GlobalShaderResources& newResources);

protected:

	// Begin Plugin overrides
	virtual void OnPostEngineInit() override;
	// End Plugin overrides

private:

	void InitializeResources();
	void ReleaseResources();

	GlobalShaderResources m_resources;

	lib::SharedPtr<rdr::Buffer> m_resourcesBuffer;
};

} // spt::gfx
