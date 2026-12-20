#pragma once

#include "SceneRenderSystems/SceneRenderSystem.h"
#include "Clouds/VolumetricCloudsRenderer.h"
#include "Lights/LightTypes.h"


namespace spt::rsc
{

class RENDER_SCENE_API AtmosphereRenderSystem : public SceneRenderSystem
{
protected:

	using Super = SceneRenderSystem;

public:

	static constexpr ESceneRenderSystem systemType = ESceneRenderSystem::AtmosphereSystem;

	AtmosphereRenderSystem(lib::MemoryArena& arena, RenderScene& owningScene);

	// Begin SceneRenderSystem overrides
	void Update(const SceneUpdateContext& context);
	void UpdateGPUSceneData(const SceneUpdateContext& context, RenderSceneConstants& sceneData);
	void RenderPerFrame(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const lib::DynamicPushArray<ViewRenderingSpec*>& viewSpecs, const SceneRendererSettings& settings);
	// End SceneRenderSystem overrides

	const AtmosphereContext& GetAtmosphereContext() const { return m_atmosphereContext; }
	const AtmosphereParams& GetAtmosphereParams() const { return m_atmosphereParams; }

	const clouds::CloudsTransmittanceMap& GetCloudsTransmittanceMap() const { return m_volumetricCloudsRenderer.GetCloudsTransmittanceMap(); }

	Bool AreVolumetricCloudsEnabled() const { return m_volumetricCloudsRenderer.AreVolumetricCloudsEnabled(); }

	const clouds::CloudscapeConstants& GetCloudscapeConstants() const { return m_volumetricCloudsRenderer.GetCloudscapeConstants(); }

	const lib::SharedPtr<rdr::TextureView>& GetCloudsTransmittanceTexture() const { return m_volumetricCloudsRenderer.GetCloudsTransmittanceTexture(); }

	math::Matrix4f ComputeCloudsTransmittanceMapViewProj() const;

	const DirectionalLightIlluminance& GetDirectionalLightIlluminance() const { return m_directionalLightIlluminance; }

private:

	void RenderPerView(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, ViewRenderingSpec& viewSpec);

	void RenderAerialPerspective(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderViewEntryContext& context) const;

	void InitializeResources();

	Bool ApplyAtmosphereSettings(const AtmosphereSettings& settings);

	void UpdateAtmosphereContext();

	void UpdateDirectionalLightIlluminance(const DirectionalLightData& dirLight);

	clouds::VolumetricCloudsRenderer m_volumetricCloudsRenderer;

	AtmosphereContext m_atmosphereContext;

	AtmosphereParams m_atmosphereParams;

	Bool m_isAtmosphereTextureDirty;

	Bool m_shouldUpdateTransmittanceLUT;;

	math::Vector3f m_transmittanceAtZenith;

	DirectionalLightIlluminance m_directionalLightIlluminance;
};

} // spt::rsc
