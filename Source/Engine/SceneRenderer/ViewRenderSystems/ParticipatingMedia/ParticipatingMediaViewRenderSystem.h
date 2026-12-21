#pragma once

#include "ViewRenderSystems/ViewRenderSystem.h"
#include "ParticipatingMediaTypes.h"
#include "Utils/SceneRenderingTypes.h"


namespace spt::rdr
{
class TextureView;
} // spt::rdr


namespace spt::rg
{
class RenderGraphBuilder;
} // spt::rg


namespace spt::rsc
{

class RenderViewEntryContext;


class RENDER_SCENE_API ParticipatingMediaViewRenderSystem : public ViewRenderSystem
{
protected:

	using Super = ViewRenderSystem;

public:

	static constexpr EViewRenderSystem type  = EViewRenderSystem::ParticipatingMediaSystem;

	explicit ParticipatingMediaViewRenderSystem(RenderView& inRenderView);

	// Begin ViewRenderSystem interface
	void BeginFrame(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, ViewRenderingSpec& viewSpec);
	// End ViewRenderSystem interface

	const VolumetricFogParams& GetVolumetricFogParams() const;

	HeightFogParams GetHeightFogParams() const;

	static HeightFogParams CreateHeightFogParams(const struct HeightFogSettings& fogSettings, const math::Vector3f& sunDirection);

private:

	void RenderParticipatingMedia(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderViewEntryContext& context);

	TextureWithHistory m_directionalLightShadowTerm;

	VolumetricFogParams m_volumetricFogParams;

	const struct HeightFogSettings* m_sceneFogSettings = nullptr;

	math::Vector3f m_sunDirection = -math::Vector3f::UnitZ();
};

} // spt::rsc
