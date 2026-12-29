#include "DeferredShadingRenderStage.h"
#include "RenderGraphBuilder.h"
#include "ShaderStructs/ShaderStructs.h"
#include "RenderScene.h"
#include "SceneRenderSystems/DDGI/DDGIRenderSystem.h"
#include "ViewRenderSystems/ParticipatingMedia/ParticipatingMediaViewRenderSystem.h"
#include "Pipelines/PSOsLibraryTypes.h"
#include "Utils/StochasticDIRenderer.h"
#include "ScenerenderSystems/Lights/ViewShadingInput.h"

namespace spt::rsc
{

REGISTER_RENDER_STAGE(ERenderStage::DeferredShading, DeferredShadingRenderStage);



namespace deferred_shading
{

BEGIN_SHADER_STRUCT(DeferredShadingContstants)
	SHADER_STRUCT_FIELD(math::Vector2u,                    resolution)
	SHADER_STRUCT_FIELD(math::Vector2f,                    pixelSize)
	SHADER_STRUCT_FIELD(Bool,                              isAmbientOcclusionEnabled)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>,         depthTexture)
	SHADER_STRUCT_FIELD(GPUGBuffer,                        gBuffer)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector4f>, luminanceTexture)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(DeferredShadingPermutation)
	SHADER_STRUCT_FIELD(Bool, ENABLE_DDGI)
END_SHADER_STRUCT();


COMPUTE_PSO(DeferredShadingPSO)
{
	COMPUTE_SHADER("Sculptor/Shading/DeferredShading.hlsl", DeferredShadingCS);

	PERMUTATION_DOMAIN(DeferredShadingPermutation);
	
	static void PrecachePSOs(rdr::PSOCompilerInterface& compiler, const rdr::PSOPrecacheParams& params)
	{
		CompilePermutation(compiler, DeferredShadingPermutation
						   {
								.ENABLE_DDGI = false
						   });

		CompilePermutation(compiler, DeferredShadingPermutation
						   {
								.ENABLE_DDGI = true
						   });
	}
};


struct DeferredShadingParams
{
	const SceneRendererInterface& rendererInterface;
	ViewRenderingSpec& viewSpec;
	const RenderScene& renderScene;

	rg::RGTextureViewHandle outputLuminance;
};


void ExecuteDeferredShading(rg::RenderGraphBuilder& graphBuilder, const DeferredShadingParams& shadingParams)
{
	SPT_PROFILER_FUNCTION();

	ViewRenderingSpec& viewSpec = shadingParams.viewSpec;

	const math::Vector2u resolution = viewSpec.GetRenderingRes();

	ShadingViewContext& viewContext = viewSpec.GetShadingViewContext();
	const GBuffer& gBuffer = viewContext.gBuffer;

	DeferredShadingContstants shaderConstants;
	shaderConstants.resolution                = resolution;
	shaderConstants.pixelSize                 = math::Vector2f::Ones().cwiseQuotient(resolution.cast<Real32>());
	shaderConstants.isAmbientOcclusionEnabled = viewContext.ambientOcclusion.IsValid();
	shaderConstants.depthTexture             = viewContext.depth;
	shaderConstants.gBuffer                  = gBuffer.GetGPUGBuffer(viewContext.depth);
	shaderConstants.luminanceTexture         = shadingParams.outputLuminance;

	DeferredShadingPermutation permutation;
	permutation.ENABLE_DDGI = false;

	rdr::GPUPtr<ddgi::DDGIGPUScene> ddgiScene;
	if (permutation.ENABLE_DDGI)
	{
		const ddgi::DDGIRenderSystem& ddgiRenderSystem = shadingParams.rendererInterface.GetRenderSystemChecked<ddgi::DDGIRenderSystem>();
		ddgiScene = ddgiRenderSystem.GetDDGIGPUScene();
	}

	graphBuilder.Dispatch(RG_DEBUG_NAME("Deferred Shading"),
						  DeferredShadingPSO::GetPermutation(permutation),
						  math::Utils::DivideCeil(resolution, math::Vector2u{ 8u, 8u }),
						  rg::ShaderParams(shaderConstants, viewContext.viewShadingParams, ddgiScene));
}

} // deferred_shading


namespace lights_tiles_debug
{

BEGIN_SHADER_STRUCT(LightsTilesDebugViewConstants)
	SHADER_STRUCT_FIELD(math::Vector2f,            invOutputRes)
	SHADER_STRUCT_FIELD(math::Vector2f,            invRenderingRes)
	SHADER_STRUCT_FIELD(gfx::SRVTexture2D<Real32>, depth)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(LightsTilesDebugViewPSO, "Sculptor/Lights/LightsTilesDebugView.hlsl", LightsTilesDebugViewCS);


static void RenderDebugView(rg::RenderGraphBuilder& graphBuilder, ViewRenderingSpec& viewSpec)
{
	SPT_PROFILER_FUNCTION();

	const math::Vector2u outputRes        = viewSpec.GetOutputRes();
	const ShadingViewContext& viewContext = viewSpec.GetShadingViewContext();

	LightsTilesDebugViewConstants shaderConstants;
	shaderConstants.invOutputRes    = outputRes.cast<Real32>().cwiseInverse();
	shaderConstants.invRenderingRes = viewSpec.GetRenderingRes().cast<Real32>().cwiseInverse();
	shaderConstants.depth           = viewContext.depth;

	graphBuilder.Dispatch(RG_DEBUG_NAME("Lights Tiles Debug View"),
						  LightsTilesDebugViewPSO::pso,
						  math::Utils::DivideCeil(outputRes, math::Vector2u{ 8u, 8u }),
						  rg::ShaderParams(shaderConstants, viewContext.viewShadingParams));
}

} // lights_tiles_debug

DeferredShadingRenderStage::DeferredShadingRenderStage()
{
}

void DeferredShadingRenderStage::BeginFrame(const RenderScene& renderScene, ViewRenderingSpec& viewSpec)
{
	Super::BeginFrame(renderScene, viewSpec);

	if (viewSpec.GetSettings().shading.enableStochasticLighting)
	{
		m_stochasticDIRenderer.BeginFrame(viewSpec);
	}
}

void DeferredShadingRenderStage::OnRender(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& renderScene, ViewRenderingSpec& viewSpec, const RenderStageExecutionContext& stageContext)
{
	SPT_PROFILER_FUNCTION();

	viewSpec.GetRenderViewEntry(ERenderViewEntry::BuildLightsTiles).Broadcast(graphBuilder, rendererInterface, renderScene, viewSpec, RenderViewEntryContext{});

	const math::Vector2u resolution = viewSpec.GetRenderingRes();
	ShadingViewContext& viewContext = viewSpec.GetShadingViewContext();

	const rg::RGTextureViewHandle luminance = graphBuilder.CreateTextureView(RG_DEBUG_NAME("View Luminance Texture"), rg::TextureDef(resolution, SceneRendererStatics::hdrFormat));

	if (viewSpec.GetSettings().shading.enableStochasticLighting)
	{
		const deferred_shading::DeferredShadingParams params{ rendererInterface, viewSpec, renderScene, luminance };
		deferred_shading::ExecuteDeferredShading(graphBuilder, params);

		const stochastic_di::StochasticDIParams diParams
		{
			.outputLuminance = luminance
		};

		m_stochasticDIRenderer.Render(graphBuilder, renderScene, viewSpec, diParams);
	}
	else
	{
		const deferred_shading::DeferredShadingParams params{ rendererInterface, viewSpec, renderScene, luminance };

		deferred_shading::ExecuteDeferredShading(graphBuilder, params);
	}

	if (viewSpec.GetSettings().shading.tiledShadingDebug)
	{
		lights_tiles_debug::RenderDebugView(graphBuilder, viewSpec);
	}

	viewContext.luminance = luminance;

	viewSpec.GetRenderViewEntry(ERenderViewEntry::RenderParticipatingMedia).Broadcast(graphBuilder, rendererInterface, renderScene, viewSpec, RenderViewEntryContext{});
}

} // spt::rsc
