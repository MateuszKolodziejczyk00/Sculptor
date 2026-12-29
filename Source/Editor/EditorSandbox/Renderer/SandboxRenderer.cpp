#include "Renderer/SandboxRenderer.h"
#include "CloudscapeEditorTypes.h"
#include "EditorFrame.h"
#include "TerrainEditorTypes.h"
#include "Types/Texture.h"
#include "Types/UIBackend.h"
#include "Types/Window.h"
#include "CommandsRecorder/CommandRecorder.h"
#include "GPUApi.h"
#include "JobSystem.h"
#include "RenderGraphBuilder.h"
#include "Engine.h"
#include "Paths.h"
#include "Utils/TransfersManager.h"
#include "Utils/TransfersUtils.h"
#include "SceneRenderer/SceneRenderer.h"
#include "InputManager.h"
#include "Lights/LightTypes.h"
#include "GPUDiagnose/Profiler/GPUStatisticsCollector.h"
#include "EngineFrame.h"
#include "Profiler/Profiler.h"
#include "Loaders/TextureLoader.h"
#include "RenderGraphCapturer.h"
#include "RenderGraphCaptureViewer.h"
#include "RenderGraphCaptureSourceContext.h"
#include "UIElements/ApplicationUI.h"
#include "FileSystem/File.h"
#include "ConfigUtils.h"
#include "Modules/Module.h"
#include "Techniques/TemporalAA/DLSSRenderer.h"
#include "Techniques/TemporalAA/StandardTAARenderer.h"
#include "Transfers/GPUDeferredCommandsQueue.h"

#if SPT_SHADERS_DEBUG_FEATURES
#include "Debug/ShaderDebugUtils.h"
#endif // SPT_SHADERS_DEBUG_FEATURES

namespace spt::ed
{

SPT_DEFINE_LOG_CATEGORY(Sandbox, true)

namespace
{

struct SandboxCameraConfig
{
	void Serialize(srl::Serializer& serializer)
	{
		serializer.Serialize("Location", location);
		serializer.Serialize("Rotation", rotation);
	}

	math::Vector3f location  = math::Vector3f(0.f, 0.f, 1.f);
	math::Vector3f rotation  = math::Vector3f::Zero();
};

lib::String BuildCameraConfigFileName(Uint32 slot)
{
	return "SandboxCameraConfig_" + std::to_string(slot) + ".json";
}

Int32 GetPressedCameraConfigSlot()
{
	inp::InputManager& inputManager = inp::InputManager::Get();

	for (Uint32 slot = 0u; slot <= 9u; ++slot)
	{
		if (inputManager.WasKeyJustPressed((inp::EKey)((Uint32)inp::EKey::_0 + slot)))
		{
			return static_cast<Int32>(slot);
		}
	}

	return -1;
}

} // namespace


SandboxRenderer::SandboxRenderer()
	: m_fovDegrees(90.f)
	, m_nearPlane(0.1f)
	, m_cameraSpeed(5.f)
	, m_world(lib::MakeShared<gf::World>())
	, m_captureSourceContext(lib::MakeShared<rg::capture::RGCaptureSourceContext>())
	, m_memoryArena("Sandbox Renderer Arena", 4 * 1024 * 1024, 32 * 1024 * 1024)
{
	engn::Engine::Get().GetModulesManager().LoadModule("SceneRenderer");

	InitializeRenderScene();

	const SceneRendererDLLModuleAPI* sceneRendererAPI = engn::Engine::Get().GetModulesManager().GetModuleAPI<SceneRendererDLLModuleAPI>();
	if (sceneRendererAPI)
	{
		const rsc::SceneRendererDefinition sceneRendererDef
		{
			.scene         = m_world->GetRenderSceneRef(),
			.renderSystems = rsc::ESceneRenderSystem::ALL
		};
		m_sceneRenderer = sceneRendererAPI->CreateSceneRenderer(sceneRendererDef);
	}
}

SandboxRenderer::~SandboxRenderer()
{
	const SceneRendererDLLModuleAPI* sceneRendererAPI = engn::Engine::Get().GetModulesManager().GetModuleAPI<SceneRendererDLLModuleAPI>();

	if (sceneRendererAPI)
	{
		// explicit destroy view before scene
		sceneRendererAPI->DestroyRenderView(m_renderView);
		sceneRendererAPI->DestroySceneRenderer(m_sceneRenderer);
	}
}

void SandboxRenderer::Update(engn::FrameContext& frame)
{
	SPT_PROFILER_FUNCTION();

	m_world->BeginFrame(frame);

	math::Vector3f& cameraDeltaLocation = m_cameraDeltaLocation[frame.GetFrameIdx() & 1u];
	math::Vector2f& cameraDeltaRotation = m_cameraDeltaRotation[frame.GetFrameIdx() & 1u];

	cameraDeltaLocation = math::Vector3f::Zero();
	cameraDeltaRotation = math::Vector2f::Zero();

	const Bool isCtrlPressed = inp::InputManager::Get().IsKeyPressed(inp::EKey::LCtrl)
							|| inp::InputManager::Get().IsKeyPressed(inp::EKey::RCtrl);
	const Bool isShiftPressed = inp::InputManager::Get().IsKeyPressed(inp::EKey::LShift)
							 || inp::InputManager::Get().IsKeyPressed(inp::EKey::RShift);

	const Int32 cameraConfigSlot = GetPressedCameraConfigSlot();
	const Bool wantsToSaveCameraConfig = isShiftPressed && cameraConfigSlot >= 0;
	const Bool wantsToLoadCameraConfig = isCtrlPressed && cameraConfigSlot >= 0;

	if (wantsToSaveCameraConfig)
	{
		m_cameraConfigSlotToSave = cameraConfigSlot;
	}
	else if (wantsToLoadCameraConfig)
	{
		LoadCameraConfig(static_cast<Uint32>(cameraConfigSlot));
	}

	if (m_renderView && m_isViewportFocused && !wantsToSaveCameraConfig && !wantsToLoadCameraConfig)
	{
		const Real32 deltaTime = frame.GetDeltaTime();

		Real32 currentCameraSpeed = m_cameraSpeed;
		if (inp::InputManager::Get().IsKeyPressed(inp::EKey::LShift))
		{
			currentCameraSpeed *= 10.f;
		}

		if (inp::InputManager::Get().IsKeyPressed(inp::EKey::W))
		{
			cameraDeltaLocation += m_renderView->GetRotation() * (deltaTime * currentCameraSpeed * math::Vector3f::UnitX());
		}
		if (inp::InputManager::Get().IsKeyPressed(inp::EKey::S))
		{
			cameraDeltaLocation += m_renderView->GetRotation() * (deltaTime * currentCameraSpeed * -math::Vector3f::UnitX());
		}
		if (inp::InputManager::Get().IsKeyPressed(inp::EKey::D))
		{
			cameraDeltaLocation += m_renderView->GetRotation() * (deltaTime * currentCameraSpeed * math::Vector3f::UnitY());
		}
		if (inp::InputManager::Get().IsKeyPressed(inp::EKey::A))
		{
			cameraDeltaLocation += m_renderView->GetRotation() * (deltaTime * currentCameraSpeed * -math::Vector3f::UnitY());
		}
		if (inp::InputManager::Get().IsKeyPressed(inp::EKey::E))
		{
			cameraDeltaLocation += m_renderView->GetRotation() * (deltaTime * currentCameraSpeed * math::Vector3f::UnitZ());
		}
		if (inp::InputManager::Get().IsKeyPressed(inp::EKey::Q))
		{
			cameraDeltaLocation += m_renderView->GetRotation() * (deltaTime * currentCameraSpeed * -math::Vector3f::UnitZ());
		}

		if (inp::InputManager::Get().IsKeyPressed(inp::EKey::RightMouseButton))
		{
			const math::Vector2f mouseVel = inp::InputManager::Get().GetMouseMoveDelta().cast<Real32>();
			if (mouseVel.squaredNorm() > math::Utils::Square(5.f) * deltaTime)
			{
				const Real32 rotationSpeed = 0.0045f;
				const math::Vector2f rotationDelta = rotationSpeed * mouseVel;

				cameraDeltaRotation += rotationDelta;
			}
		}
	}

	if (m_sceneRenderer)
	{
		m_world->ProcessPlacements(m_sceneRenderer);
	}
}

void SandboxRenderer::UpdatePreRender(engn::FrameContext& frame)
{
	SPT_PROFILER_FUNCTION();

	const Uint64 frameIdx = frame.GetFrameIdx();

	const math::Vector3f& cameraDeltaLocation = m_cameraDeltaLocation[frameIdx & 1u];
	const math::Vector2f& cameraDeltaRotation = m_cameraDeltaRotation[frameIdx & 1u];

	if (m_renderView)
	{
		m_renderView->Move(cameraDeltaLocation);

		m_renderView->Rotate(math::AngleAxisf(cameraDeltaRotation.x(), math::Vector3f::UnitZ()));
		m_renderView->Rotate(math::AngleAxisf(cameraDeltaRotation.y(), m_renderView->GetRotation() * math::Vector3f::UnitY()));
	}

	if (m_cameraConfigSlotToSave >= 0)
	{
		SaveCameraConfig(static_cast<Uint32>(m_cameraConfigSlotToSave));
		m_cameraConfigSlotToSave = -1;
	}

	if (sunMovement)
	{
		sunAngleYaw   = pi<Real32> * 0.5f;
		sunAnglePitch = std::fmodf(engn::Engine::Get().GetTime() * sunMovementSpeed, 2.f * pi<Real32>);
		sunAngleDirty = true;
	}

	if (sunAngleDirty)
	{
		sunAngleDirty = false;

		rsc::DirectionalLightData dirLightData = m_world->GetRenderScene()->lighting.GetDirectionalLight();
		const math::Quaternionf pitchQuat = math::Utils::EulerToQuaternionRadians(0.f, sunAnglePitch, 0.f);
		const math::Quaternionf yawQuat = math::Utils::EulerToQuaternionRadians(0.f, 0.f, sunAngleYaw);
		dirLightData.direction = yawQuat * pitchQuat * math::Vector3f::UnitX();
		m_world->GetRenderScene()->lighting.SetDirectionalLight(dirLightData);
	}

	if (dirLightTypeDirty)
	{
		dirLightTypeDirty = false;

		rsc::DirectionalLightData dirLightData = m_world->GetRenderScene()->lighting.GetDirectionalLight();
		if (dirLightType == EDirLightType::Sun)
		{
			dirLightData.color             = math::Vector3f(1.f, 0.95f, 0.88f);
			dirLightData.zenithIlluminance = 132000.f;
		}
		else
		{
			dirLightData.color             = math::Vector3f(0.3f, 0.3f, 0.35f);
			dirLightData.zenithIlluminance = 0.1f;
		}

		m_world->GetRenderScene()->lighting.SetDirectionalLight(dirLightData);
	}
}

void SandboxRenderer::ProcessView(engn::FrameContext& frame, lib::SharedRef<rdr::TextureView> output)
{
	SPT_PROFILER_FUNCTION();

	m_memoryArena.Reset();
	
	UpdatePreRender(frame);

	m_world->GetRenderScene()->BeginFrame(frame);

	PrepareRenderView(output->GetTexture()->GetResolution2D());

	const lib::SharedRef<rdr::GPUStatisticsCollector> gpuStatisticsCollector = lib::MakeShared<rdr::GPUStatisticsCollector>();

	rg::RenderGraphBuilder graphBuilder(m_memoryArena, m_resourcesPool);
	graphBuilder.BindGPUStatisticsCollector(gpuStatisticsCollector);

	rg::capture::RGCaptureSourceInfo captureSource;
	captureSource.sourceContext = m_captureSourceContext;

	rg::capture::CaptureParameters captureParams
	{
		.captureTextures = captureTextures,
		.captureBuffers  = captureBuffers
	};
	rg::capture::RenderGraphCapturer capturer(captureParams, captureSource);

	if (wantsCaptureNextFrame)
	{
		capturer.Capture(graphBuilder);
		wantsCaptureNextFrame = false;
	}

	m_captureSourceContext->ExecuteOnSetupNewGraphBuilder(graphBuilder);

	js::Launch(SPT_GENERIC_JOB_NAME,
			   [resolution = output->GetResolution2D(), gpuStatisticsCollector]
			   {
				   prf::Profiler::Get().SetGPUFrameStatistics(resolution, *gpuStatisticsCollector);
			   },
			   js::Prerequisites(graphBuilder.GetGPUFinishedEvent()));

	rsc::SceneRendererSettings rendererSettings{ frame };
	rendererSettings.outputFormat      = rhi::EFragmentFormat::RGBA8_UN_Float;
	rendererSettings.resetAccumulation = resetAccumulation || frame.GetFrameIdx() < 2u;

	rendererSettings.editorRendering.mouseUV = math::Vector2f((m_mousePositionOnViewport.cast<Real32>() + math::Vector2f::Constant(0.5f)).cwiseQuotient(output->GetResolution2D().cast<Real32>()));

	ed::EditorFrameContext& editorFrameContext = static_cast<ed::EditorFrameContext&>(frame);

	if (editorFrameContext.terrainEditorState)
	{
		rendererSettings.editorRendering.terrain.influenceGizmo = editorFrameContext.terrainEditorState->activeTerrainGizmo;

		if (m_isViewportFocused)
		{
			rendererSettings.editorRendering.terrain.materialPaintCommand = editorFrameContext.terrainEditorState->materialTerrainPaintCommand;
		}

		if (editorFrameContext.terrainEditorState->paintedMaterialMap)
		{
			rendererSettings.editorRendering.terrain.paintedMaterialMap = graphBuilder.AcquireExternalTextureView(editorFrameContext.terrainEditorState->paintedMaterialMap);
		}
	}

	if (editorFrameContext.cloudscapeEditorState)
	{
		rendererSettings.editorRendering.cloudscape.influenceGizmo = editorFrameContext.cloudscapeEditorState->activeCloudscapeGizmo;

		if (m_isViewportFocused)
		{
			rendererSettings.editorRendering.cloudscape.weatherMapPaintCommand = editorFrameContext.cloudscapeEditorState->weatherMapPaintCommand;
		}

		if (editorFrameContext.cloudscapeEditorState->paintedWeatherMap)
		{
			rendererSettings.editorRendering.cloudscape.paintedWeatherMap = graphBuilder.AcquireExternalTextureView(editorFrameContext.cloudscapeEditorState->paintedWeatherMap);
		}
	}
	
	if (m_renderView)
	{
		rendererSettings.placementCommand = m_world->CreatePlacementCommand(frame, m_renderView->GetLocation());
	}

	resetAccumulation = false;

	const SceneRendererDLLModuleAPI* sceneRendererAPI = engn::Engine::Get().GetModulesManager().GetModuleAPI<SceneRendererDLLModuleAPI>();

	rg::RGTextureViewHandle sceneRenderingResultTextureView;

	{
#if SPT_SHADERS_DEBUG_FEATURES
		const Bool shaderDebugMousePressed = inp::InputManager::Get().IsKeyPressed(inp::EKey::LShift);

		const Bool enableMouseDebugging = oneFrameDebugMousePosition ? (shaderDebugMousePressed && !m_shaderDebugMousePressedLastFrame) : shaderDebugMousePressed;

		if (enableMouseDebugging)
		{
			m_shaderDebugMouseUV = rendererSettings.editorRendering.mouseUV;
		}
		else if (oneFrameDebugMousePosition || !keepDebugPixel)
		{
			m_shaderDebugMouseUV = math::Vector2f::Constant(-2.f);
		}

		const Bool uiLeftMousePressed  = m_isViewportFocused && inp::InputManager::Get().IsKeyPressed(inp::EKey::LeftMouseButton);
		const Bool uiRightMousePressed = m_isViewportFocused && inp::InputManager::Get().IsKeyPressed(inp::EKey::RightMouseButton);
		const Bool uiLeftMouseJustPressed = uiLeftMousePressed && !m_shaderDebugUILeftMousePressedLastFrame;

		gfx::dbg::ShaderDebugParameters shaderDebugParameters;
		shaderDebugParameters.mouseUV = m_shaderDebugMouseUV;
		shaderDebugParameters.viewportSize = output->GetResolution2D();
		shaderDebugParameters.resetPersistentDebugGeometry = resetPersistentDebugs;
		shaderDebugParameters.uiMouseButtons = math::Vector3u(uiLeftMousePressed, uiRightMousePressed, uiLeftMouseJustPressed);
		shaderDebugParameters.resetUIState = resetShaderDebugUI;
		if (m_isViewportFocused)
		{
			shaderDebugParameters.uiMousePixel = m_mousePositionOnViewport;
		}
		const gfx::dbg::ShaderDebugScope shaderDebugCommandsCollectingScope(graphBuilder, shaderDebugParameters);
		resetPersistentDebugs = false;
		resetShaderDebugUI = false;
		m_shaderDebugMousePressedLastFrame = shaderDebugMousePressed;
		m_shaderDebugUILeftMousePressedLastFrame = uiLeftMousePressed;

		rendererSettings.debugOverlayTexture     = shaderDebugCommandsCollectingScope.GetDebugOverlayTexture();
		rendererSettings.dynamicDebugRenderer    = &shaderDebugCommandsCollectingScope.GetDynamicDebugRenderer();
		rendererSettings.persistentDebugRenderer = &shaderDebugCommandsCollectingScope.GetPersistentDebugRenderer();
#endif // SPT_SHADERS_DEBUG_FEATURES

		sceneRenderingResultTextureView = sceneRendererAPI->ExecuteSceneRendering(m_sceneRenderer, graphBuilder, m_world->GetRenderSceneRef(), *m_renderView, rendererSettings);
	}

	SPT_CHECK(sceneRenderingResultTextureView.IsValid());

	const rg::RGTextureViewHandle sceneUItextureView = graphBuilder.AcquireExternalTextureView(output);

	if (wantsToCreateScreenshot)
	{
		const lib::String screenshotFileName = lib::File::Utils::CreateFileNameFromTime("png");
		const lib::String screenshotFilePath = (engn::GetEngine().GetPaths().savedPath / "Screenshots" / screenshotFileName).generic_string();
		SPT_LOG_INFO(Sandbox, "Writing screenshot to {}", screenshotFilePath);
		js::JobWithResult<Bool> saveJob = gfx::TextureWriter::SaveTexture(graphBuilder, sceneRenderingResultTextureView, screenshotFilePath);

		js::Launch(SPT_GENERIC_JOB_NAME,
				   [saveJob, screenshotFilePath]
				   {
					   const Bool saveResult = saveJob.GetResult();
					   if (saveResult)
					   {
						   SPT_LOG_INFO(Sandbox, "Screenshot saved to {}", screenshotFilePath);
					   }
					   else
					   {
						   SPT_LOG_ERROR(Sandbox, "Failed to save screenshot to {}", screenshotFilePath);
					   }

				   },
				   js::Prerequisites(saveJob));

		wantsToCreateScreenshot = false;
	}

	graphBuilder.CopyTexture(RG_DEBUG_NAME("Copy Scene Result Texture"),
							 sceneRenderingResultTextureView, math::Vector3i::Zero(),
							 sceneUItextureView, math::Vector3i::Zero(),
							 sceneRenderingResultTextureView->GetResolution());

	// prepare for UI pass
	graphBuilder.ReleaseTextureWithTransition(sceneUItextureView->GetTexture(), rhi::TextureTransition::ShaderRead);

	graphBuilder.Execute();

	if (capturer.HasValidCapture())
	{
		js::Launch(SPT_GENERIC_JOB_NAME,
				   [rgCapture = lib::Ref(capturer.GetCapture())]
				   {
					   scui::ViewDefinition viewDef("Render Graph Capture Viewer");
					   viewDef.minimumSize = math::Vector2u(800, 600);
					   lib::SharedRef<rg::capture::RenderGraphCaptureViewer> captureView = lib::MakeShared<rg::capture::RenderGraphCaptureViewer>(viewDef, std::move(rgCapture));
					   scui::ApplicationUI::AddView(std::move(captureView));
				   },
				   js::Prerequisites(graphBuilder.GetGPUFinishedEvent()));
	}

	m_world->GetRenderScene()->EndFrame();
}

const lib::SharedPtr<rsc::RenderScene>& SandboxRenderer::GetRenderScene()
{
	return m_world->GetRenderScene();
}

as::TerrainAssetHandle SandboxRenderer::GetTerrainAsset() const
{
	return m_world->GetTerrainAsset();
}

as::CloudscapeAssetHandle SandboxRenderer::GetCloudscapeAsset() const
{
	return m_world->GetCloudscapeAsset();
}

void SandboxRenderer::SaveCameraConfig(Uint32 slot) const
{
	const math::Quaternionf rotation = m_renderView->GetRotation();

	SandboxCameraConfig cameraConfig;
	cameraConfig.location = m_renderView->GetLocation();
	cameraConfig.rotation = rotation.toRotationMatrix().eulerAngles(0u, 1u, 2u);

	const lib::String configFileName = BuildCameraConfigFileName(slot);
	engn::ConfigUtils::SaveConfigData(cameraConfig, configFileName);
}

void SandboxRenderer::LoadCameraConfig(Uint32 slot)
{
	SandboxCameraConfig cameraConfig;
	const lib::String configFileName = BuildCameraConfigFileName(slot);
	const Bool loaded = engn::ConfigUtils::LoadConfigData(cameraConfig, configFileName);

	if (loaded)
	{
		m_renderView->SetLocation(cameraConfig.location);

		const math::Quaternionf rotationQuat = math::Utils::EulerToQuaternionRadians(cameraConfig.rotation.x(), cameraConfig.rotation.y(), cameraConfig.rotation.z());
		m_renderView->SetRotation(rotationQuat);
	}
}

rsc::RenderView& SandboxRenderer::GetRenderView() const
{
	return *m_renderView;
}

void SandboxRenderer::SetFov(Real32 fovDegrees)
{
	m_fovDegrees = fovDegrees;
}

Real32 SandboxRenderer::GetFov()
{
	return m_fovDegrees;
}

void SandboxRenderer::SetNearPlane(Real32 nearPlane)
{
	m_nearPlane = nearPlane;
}

Real32 SandboxRenderer::GetNearPlane()
{
	return m_nearPlane;
}

void SandboxRenderer::SetCameraSpeed(Real32 speed)
{
	m_cameraSpeed = speed;
}

Real32 SandboxRenderer::GetCameraSpeed()
{
	return m_cameraSpeed;
}

void SandboxRenderer::SetMousePositionOnViewport(const math::Vector2i& mousePosition)
{
	m_mousePositionOnViewport = mousePosition;
}

void SandboxRenderer::SetViewportFocused(Bool isFocused)
{
	m_isViewportFocused = isFocused;
}

void SandboxRenderer::InitializeRenderScene()
{
	SPT_PROFILER_FUNCTION();

	const js::JobWithResult dlssInitJob = js::Launch(SPT_GENERIC_JOB_NAME,
													 []()
													 {
														 return gfx::DLSSRenderer::InitializeDLSS();
													 });

	const engn::CommandLineArguments& cmdLineArgs = engn::Engine::Get().GetCmdLineArgs();
	const lib::String scenePath = cmdLineArgs.Contains("-Scene") ? cmdLineArgs.GetValue("-Scene").ToString() : lib::String("Private/NeonBeach/NeonBeachScene.sptasset");

	as::SceneAssetHandle scene = engn::Engine::Get().GetAssetsSystem().LoadAssetChecked<as::SceneAsset>(as::ResourcePath(scenePath));
	scene->AwaitInitialization();
	m_world->LoadScene(scene);

	const SceneRendererDLLModuleAPI* sceneRendererAPI = engn::Engine::Get().GetModulesManager().GetModuleAPI<SceneRendererDLLModuleAPI>();

	rsc::RenderViewDefinition viewDef;
	viewDef.renderStages  = rsc::ERenderStage::DeferredRendererStages;
	viewDef.renderSystems = rsc::EViewRenderSystem::ALL;

	if (rdr::GPUApi::IsRayTracingEnabled())
	{
		lib::AddFlags(viewDef.renderStages, rsc::ERenderStage::RayTracingRenderStages);
	}

	if (sceneRendererAPI)
	{
		m_renderView = sceneRendererAPI->CreateRenderView(viewDef);
		m_renderView->SetLocation(math::Vector3f(0.f, 0.f, 1.f));
		m_renderView->SetOutputRes(math::Vector2u(1920, 1080));
		m_renderView->SetPerspectiveProjection(math::Utils::DegreesToRadians(m_fovDegrees), 1920.f / 1080.f, m_nearPlane);
		LoadCameraConfig(1u);
	}

	{
		rsc::DirectionalLightData directionalLightData;
		directionalLightData.color                  = math::Vector3f(1.f, 0.95f, 0.88f);
		directionalLightData.zenithIlluminance      = 132000.f;
		directionalLightData.direction              = math::Vector3f(-0.5f, -0.3f, -1.7f).normalized();
		directionalLightData.lightConeAngle         = 0.0046f;
		directionalLightData.sunDiskAngleMultiplier = 3.8f;
		m_world->GetRenderScene()->lighting.SetDirectionalLight(directionalLightData);
	}

	dirLightTypeDirty = true;
	sunAngleDirty = true;

	lib::MemoryArena tempArena("Sandbox Renderer Temp Arena", 0u, 16u * 1024u * 1024u);
	gfx::GPUDeferredCommandsQueue& commandsQueue = engn::GetEngine().GetPluginsManager().GetPluginChecked<gfx::GPUDeferredCommandsQueue>();
	commandsQueue.ForceFlushCommands(tempArena);

	dlssInitJob.Wait();

	SPT_LOG_INFO(Sandbox, "Render Scene Initialization Finished");
}

void SandboxRenderer::PrepareRenderView(math::Vector2u outputResolution)
{
	if (!m_renderView)
	{
		return;
	}

	m_renderView->SetOutputRes(outputResolution);

	const Real32 defaultAspectRatio = 16.f / 9.f;

	const Real32 imageAspectRatio = static_cast<Real32>(outputResolution.x()) / static_cast<Real32>(outputResolution.y());

	const Real32 renderingFov = m_fovDegrees * std::min<Real32>((imageAspectRatio / defaultAspectRatio), 1.f);
	const Real32 renderingFovRadians = math::Utils::DegreesToRadians(renderingFov);
	const Real32 reneringAspect = static_cast<Real32>(outputResolution.x()) / static_cast<Real32>(outputResolution.y());

	m_renderView->SetPerspectiveProjection(renderingFovRadians, reneringAspect, m_nearPlane);
}

} // spt::ed
