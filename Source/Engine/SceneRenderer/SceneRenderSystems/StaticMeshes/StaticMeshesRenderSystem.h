#pragma once

#include "SceneRenderSystems/SceneRenderSystem.h"
#include "Utils/Geometry/GeometryTypes.h"


namespace spt::rsc
{

class RenderView;
struct PointLightData;


class RENDER_SCENE_API StaticMeshesRenderSystem : public SceneRenderSystem
{
protected:

	using Super = SceneRenderSystem;

public:

	static constexpr ESceneRenderSystem systemType = ESceneRenderSystem::StaticMeshesSystem;
	
	explicit StaticMeshesRenderSystem(lib::MemoryArena& arena, RenderScene& owningScene);

	// Begin SceneRenderSystem overrides
	void Update(const SceneUpdateContext& context);
	void RenderPerFrame(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const lib::DynamicPushArray<ViewRenderingSpec*>& viewSpecs, const SceneRendererSettings& settings);
	// End SceneRenderSystem overrides

	const GeometryPassDataCollection& GetGeometryPassData(mat::EDrawList drawList) const { return m_geometryPassData[mat::GetDrawListIdx(drawList)]; }

private:

	void RenderPerView(rg::RenderGraphBuilder& graphBuilder, const RenderScene& renderScene, ViewRenderingSpec& viewSpec);

	void UpdateGeometryPassData(rg::RenderGraphBuilder& graphBuilder);

	lib::StaticArray<GeometryPassDataCollection, mat::drawListsNum> m_geometryPassData;
};

} // spt::rsc
