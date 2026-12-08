#pragma once

#include "SculptorCoreTypes.h"
#include "RGResources/RGResourceHandles.h"
#include "Utils/Denoisers/SpecularReflectionsDenoiser/SRDenoiser.h"


namespace spt::rg
{
class RenderGraphBuilder;
} // spt::rg


namespace spt::rdr
{
class Buffer;
} // spt::rdr


namespace spt::rsc
{

class RenderScene;
class ViewRenderingSpec;
struct SceneRendererInterface;


namespace stochastic_di
{

struct StochasticDIParams
{
	rg::RGTextureViewHandle outputLuminance;
};


class Renderer
{
public:

	Renderer();

	void BeginFrame(ViewRenderingSpec& viewSpec);

	void Render(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const StochasticDIParams& diParams);

private:

	math::Vector2u              m_historyResolution;
	Bool                        m_historyQuarterResolution = false;
	lib::SharedPtr<rdr::Buffer> m_historyReservoirs;

	lib::SharedPtr<rdr::Buffer> m_tileReservoirs;
	lib::SharedPtr<rdr::Buffer> m_historyTileReservoirs;

	lib::SharedPtr<rdr::Buffer> m_visibleSamples;
	lib::SharedPtr<rdr::Buffer> m_historyVisibleSamples;

	sr_denoiser::Denoiser m_denoiser;
};

} // stochastic_di

} // spt::rsc
