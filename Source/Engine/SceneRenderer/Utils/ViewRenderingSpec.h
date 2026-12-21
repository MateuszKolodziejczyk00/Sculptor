#pragma once

#include "SceneRenderingTypes.h"
#include "SceneRendererTypes.h"
#include "View/RenderView.h"
#include "Delegates/MulticastDelegate.h"
#include "Blackboard.h"

namespace spt::rg
{
class RenderGraphBuilder;
} // spt::rg


namespace spt::rsc
{

class RenderScene;
class ViewRenderingSpec;
class DepthCullingDS;
struct ViewShadingParams;
struct SharcCacheParams;
struct VolumetricFogParams;
struct GPUDecalsViewData;
class RenderStageBase;
class ViewRenderSystem;


namespace clouds
{
struct CloudscapeProbesParams;
} // clouds


#define SPT_RENDER_STAGE_META_DATA_DEBUG (defined(SPT_DEBUG) || defined(SPT_DEVELOPMENT))


class RenderViewEntryContext
{
public:

	RenderViewEntryContext() = default;
	
	template<typename TDataType>
	RenderViewEntryContext(const TDataType& data)
	{
		Bind(data);
	}

	template<typename TDataType>
	void Bind(const TDataType& data)
	{
#if SPT_RENDER_STAGE_META_DATA_DEBUG
		m_typeInfo = lib::TypeInfo<TDataType>();
#endif // SPT_RENDER_STAGE_META_DATA_DEBUG

		m_dataPtr = &data;
	}

	void Reset()
	{
		m_dataPtr = nullptr;
	}

	Bool IsValid() const
	{
		return m_dataPtr != nullptr;
	}

	template<typename TDataType>
	const TDataType& Get() const
	{
#if SPT_RENDER_STAGE_META_DATA_DEBUG
		SPT_CHECK(m_typeInfo == lib::TypeInfo<TDataType>());
#endif // SPT_RENDER_STAGE_META_DATA_DEBUG

		SPT_CHECK(m_dataPtr != nullptr);
		return *reinterpret_cast<const TDataType*>(m_dataPtr);
	}

private:

	const void* m_dataPtr = nullptr;

#if SPT_RENDER_STAGE_META_DATA_DEBUG
	lib::RuntimeTypeInfo m_typeInfo;
#endif // SPT_RENDER_STAGE_META_DATA_DEBUG
};


struct RenderStageExecutionContext
{
	explicit RenderStageExecutionContext(const SceneRendererSettings& inRendererSettings, ERenderStage inStage)
		: rendererSettings(inRendererSettings)
		, stage(inStage)
	{ }

	const SceneRendererSettings& rendererSettings;
	const ERenderStage           stage;
};


using RenderViewEntryDelegate = lib::MulticastDelegate<void(rg::RenderGraphBuilder& /*graphBuilder*/, SceneRendererInterface& /* rendererInterface */, const RenderScene& /*scene*/, ViewRenderingSpec& /*viewSpec*/, const RenderViewEntryContext& /*context*/)>;


enum class ERenderViewEntry
{
	PreRendering,
	BuildTLAS,
	RenderAerialPerspective,
	RenderCloudsTransmittanceMap,
	RenderParticipatingMedia,
	RenderToShadowMap,
	RenderGI,
	PrepareMaterialsPass,
	BuildLightsTiles,
	RenderVolumetricClouds,
	RenderVariableRateTexture,
	AntiAliasing,
	DebugRenderAndEditor,

	NUM
};


namespace RenderViewEntryDelegates
{

struct RenderAerialPerspectiveData
{
	const VolumetricFogParams* fogParams = nullptr;
};

struct PrepareMaterialsPassData
{
	// Built from depth before POM offset
	rg::RGTextureViewHandle hiZ;
	rg::RGTextureViewHandle nearestDepthMips;
};

struct RenderSceneDebugLayerData
{
	rg::RGTextureViewHandle texture;
};

struct DebugRenderAndEditorData
{
	rg::RGTextureViewHandle depth;
	rg::RGTextureViewHandle color;
};

} // RenderViewEntryDelegates


struct ShadingViewRenderingSystemsInfo
{
	// If true, all per-feature denoisers should be disabled and lighting should be composited with noisy signal that will be denoised later in the unified pass
	Bool useUnifiedDenoising = false;
};


struct ShadingViewResourcesUsageInfo
{
	Bool useHalfResRoughnessWithHistory = false;
	Bool useHalfResBaseColorWithHistory = false;

	Bool useLinearDepthHalfRes = false;
	Bool useLinearDepth        = false;

	Bool useRoughnessHistory             = false;
	Bool useBaseColorHistory             = false;
	Bool useOctahedronNormalsWithHistory = false;
};


struct ShadingViewContext
{
	rg::RGBufferViewHandle viewExposureData;

	rg::RGTextureViewHandle depth;
	rg::RGTextureViewHandle depthHalfRes;

	rg::RGTextureViewHandle linearDepth;
	rg::RGTextureViewHandle linearDepthHalfRes;

	rg::RGTextureViewHandle hiZ;

	rg::RGTextureViewHandle nearestDepthMips;

	rg::RGTextureViewHandle historyDepth;
	rg::RGTextureViewHandle historyDepthHalfRes;

	lib::MTHandle<DepthCullingDS> depthCullingDS;
	rdr::GPUPtr<DepthCullingData> depthCullingGPUData;

	rg::RGTextureViewHandle motion;
	rg::RGTextureViewHandle motionHalfRes;
	
	rg::RGTextureViewHandle historyBaseColor;

	rg::RGTextureViewHandle octahedronNormals;
	rg::RGTextureViewHandle historyOctahedronNormals;
	
	rg::RGTextureViewHandle baseColorHalfRes;
	rg::RGTextureViewHandle historyBaseColorHalfRes;

	rg::RGTextureViewHandle normalsHalfRes;
	rg::RGTextureViewHandle historyNormalsHalfRes;

	rg::RGTextureViewHandle roughnessHalfRes;
	rg::RGTextureViewHandle historyRoughnessHalfRes;

	rg::RGTextureViewHandle historyRoughness;

	rg::RGTextureViewHandle ambientOcclusion;

	rg::RGTextureViewHandle dirLightShadowMask;
	
	rg::RGTextureViewHandle skyViewLUT;
	rg::RGTextureViewHandle skyProbe;

	rg::RGTextureViewHandle aerialPerspective;
	rg::RGTextureViewHandle aerialPerspectiveTransmittance;

	rg::RGTextureViewHandle cirrusClouds;

	rg::RGTextureViewHandle volumetricClouds;
	rg::RGTextureViewHandle volumetricCloudsDepth;

	rdr::GPUPtr<clouds::CloudscapeProbesParams> cloudscapeProbesParams;

	GBuffer gBuffer;

	// Invalid if decals are disabled or scene has no decals
	rdr::GPUPtr<GPUDecalsViewData> decals;

	rdr::GPUPtr<ViewShadingParams> viewShadingParams;

	rdr::GPUPtr<SharcCacheParams> sharcCacheParams;

	rg::RGTextureViewHandle specularHitDistance;

	rg::RGTextureViewHandle luminance;

	rg::RGTextureViewHandle output;
};


class RenderViewPrivate : public RenderView
{
public:

	RenderViewPrivate(const RenderViewDefinition& definition);
	~RenderViewPrivate();

	lib::MemoryArena viewMemArena;

	const ERenderStage supportedStages = ERenderStage::None;

	Uint32 frameIdx = 0u;

	lib::SharedPtr<rdr::Buffer> viewExposureBuffer;

	lib::StaticArray<RenderStageBase*, MaxRenderStagesNum>       renderStages;
	lib::StaticArray<ViewRenderSystem*, MaxViewRenderSystemsNum> renderSystems;
};


BEGIN_SHADER_STRUCT(ViewExposureData)
	SHADER_STRUCT_FIELD(Real32, exposureLastFrame)
	SHADER_STRUCT_FIELD(Real32, rcpExposureLastFrame)
	SHADER_STRUCT_FIELD(Real32, exposure)
	SHADER_STRUCT_FIELD(Real32, rcpExposure)
	SHADER_STRUCT_FIELD(Real32, EV100)
	SHADER_STRUCT_FIELD(Real32, averageLogLuminance)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(RenderViewData)
	SHADER_STRUCT_FIELD(math::Vector2u, renderingResolution)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(GPURenderView)
	SHADER_STRUCT_FIELD(SceneViewData,                 prevFrameSceneView)
	SHADER_STRUCT_FIELD(SceneViewData,                 sceneView)
	SHADER_STRUCT_FIELD(SceneViewCullingData,          cullingData)
	SHADER_STRUCT_FIELD(math::Vector2u,                renderingResolution)
	SHADER_STRUCT_FIELD(rdr::GPUPtr<ViewExposureData>, viewExposure)
	SHADER_STRUCT_FIELD(RenderViewSettings,            settings)
END_SHADER_STRUCT();


class ViewRenderingSpec
{
public:

	ViewRenderingSpec();

	void Initialize(rg::RenderGraphBuilder& graphBuilder, RenderViewPrivate& renderView);

	void CollectRenderViews(const RenderScene& renderScene, INOUT RenderViewsCollector& viewsCollector) const;

	void BeginFrame(rg::RenderGraphBuilder& graphBuilder, const RenderScene& scene);
	void EndFrame(rg::RenderGraphBuilder& graphBuilder, const RenderScene& scene);

	void SetRenderingRes(const math::Vector2u& res);
	void SetJitter(const math::Vector2f& jitter);
	void ResetJitter();

	Uint32 GetFrameIdx() const { return m_renderView->frameIdx; }

	const RenderViewSettings& GetSettings() const { return m_renderView->settings ; }

	const rdr::GPUPtr<GPURenderView>& GetViewShaderParams() const { return m_gpuRenderView; }

	template<typename TRenderSystem>
	TRenderSystem* GetRenderSystem() const
	{
		constexpr EViewRenderSystem type = TRenderSystem::type;
		const Uint32 typeIdx = GetViewRenderSystemIdx(type);
		return static_cast<TRenderSystem*>(m_renderView->renderSystems[typeIdx]);
	}

	template<typename TRenderSystem>
	TRenderSystem& GetRenderSystemChecked() const
	{
		TRenderSystem* renderSystem = GetRenderSystem<TRenderSystem>();
		SPT_CHECK(renderSystem != nullptr);
		return *renderSystem;
	}
	
	RenderView&  GetRenderView() const;
	ERenderStage GetSupportedStages() const;
	Bool         SupportsStage(ERenderStage stage) const;

	math::Vector2u GetRenderingRes() const;
	math::Vector3u GetRenderingRes3D() const;
	math::Vector2u GetRenderingHalfRes() const;

	math::Vector2u GetOutputRes() const;

	ShadingViewContext&       GetShadingViewContext();
	const ShadingViewContext& GetShadingViewContext() const;

	const lib::Blackboard&	GetBlackboard() const;
	lib::Blackboard&		GetBlackboard();

	RenderViewEntryDelegate&	GetRenderViewEntry(ERenderViewEntry entry);

private:

	lib::StaticArray<RenderViewEntryDelegate, static_cast<SizeType>(ERenderViewEntry::NUM)> m_viewEntries;

	lib::Blackboard m_blackboard;
	rdr::GPUPtr<GPURenderView> m_gpuRenderView;

	RenderViewPrivate* m_renderView;

	math::Vector2u m_renderingRes = math::Vector2u(0u, 0u);
};

} // spt::rsc
