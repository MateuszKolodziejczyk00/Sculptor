#pragma once

#include "SculptorCoreTypes.h"
#include "Utils/ViewRenderingSpec.h"
#include "VolumetricCloudsTypes.h"

namespace spt::rdr
{
class TextureView;
} // spt::rdr


namespace spt::rsc::clouds
{

class VolumetricCloudsRenderer
{
public:

	VolumetricCloudsRenderer();

	void Update(const RenderScene& renderScene);

	void RenderPerFrame(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const lib::DynamicPushArray<ViewRenderingSpec*>& viewSpecs, const SceneRendererSettings& settings);

	const CloudsTransmittanceMap& GetCloudsTransmittanceMap() const { return m_cloudsTransmittanceMap; }

	const lib::SharedPtr<rdr::TextureView>& GetCloudsTransmittanceTexture() const { return m_cloudscapeTransmittance; }

	math::Matrix4f ComputeCloudsTransmittanceMapViewProj(const math::Vector3f& lightDirection) const;

	Bool AreVolumetricCloudsEnabled() const { return m_volumetricCloudsEnabled; }

	const CloudscapeConstants& GetCloudscapeConstants() const { return m_cloudscapeConstants; }

private:

	void RenderPerView(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const CloudscapeContext& cloudscapeContext);

	void RenderVolumetricClouds(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& scene, ViewRenderingSpec& viewSpec, const RenderViewEntryContext& context, const CloudscapeContext cloudscapeContext);

	CloudscapeContext CreateFrameCloudscapeContext(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const lib::DynamicPushArray<ViewRenderingSpec*>& viewSpecs, const SceneRendererSettings& settings);

	void UpdateAllCloudscapeProbes(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const CloudscapeContext& cloudscapeContext);
	void UpdateCloudscapeProbesPerFrame(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const CloudscapeContext& cloudscapeContext);
	void UpdateCloudscapeProbes(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const CloudscapeContext& cloudscapeContext, Uint32 raysNumPerProbe, lib::Span<const math::Vector2u> probeCoords);

	void InitTextures();

	void LoadOrCreateBaseShapeNoiseTexture();
	void LoadOrCreateWeatherMapNoiseTexture();
	void LoadOrCreateDetailShapeNoiseTexture();
	void LoadCurlNoiseTexture();
	void LoadDensityLUTTexture();
	void LoadCirrusCloudsMaskTexture();

	Bool m_volumetricCloudsEnabled = false;

	Bool m_enqueuedCloudscapeProbesGlobalUpdate = true;

	lib::SharedPtr<rdr::TextureView> m_baseShapeNoiseTexture;
	lib::SharedPtr<rdr::TextureView> m_detailShapeNoiseTexture;

	lib::SharedPtr<rdr::TextureView> m_weatherMapNoiseTexture;

	lib::SharedPtr<rdr::TextureView> m_densityLUT;

	lib::SharedPtr<rdr::TextureView> m_curlNoise;

	lib::SharedPtr<rdr::TextureView> m_cloudscapeIrradianceProbes;
	lib::SharedPtr<rdr::TextureView> m_cloudscapeProbes;
	lib::SharedPtr<rdr::TextureView> m_cloudscapeHighResProbe;

	lib::SharedPtr<rdr::TextureView> m_cloudscapeTransmittance;

	lib::SharedPtr<rdr::TextureView> m_cirrusCloudsMask;

	TextureWithHistory m_mainViewClouds;
	TextureWithHistory m_mainViewCloudsDepth;
	TextureWithHistory m_mainViewCloudsAge;
	TextureWithHistory m_cloudscapeShadowCache;

	CloudscapeConstants m_cloudscapeConstants;

	CloudsTransmittanceMap m_cloudsTransmittanceMap;
};

} //spt::rsc::clouds
