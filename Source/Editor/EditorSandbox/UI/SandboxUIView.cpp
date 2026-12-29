#include "UI/SandboxUIView.h"
#include "UIUtils.h"
#include "Renderer/SandboxRenderer.h"
#include "JobSystem.h"
#include "GPUApi.h"
#include "RenderScene/SceneRendererStatsUIView.h"
#include "Types/UIBackend.h"
#include "Types/Texture.h"
#include "ImGui/DockBuilder.h"
#include "ProfilerUIView.h"
#include "TerrainEditor.h"
#include "CloudscapeEditor.h"
#include "UIElements/ApplicationUI.h"
#include "EngineFrame.h"
#include "ResourcesManager.h"
#include "PropertiesPanel.h"
#include "MeshPrefab.h"
#include "LightPrefab.h"
#include "GlobalShaderResources/GlobalShaderResources.h"

namespace spt::ed
{

SPT_DEFINE_LOG_CATEGORY(SandboxUI, true);


SandboxUIView::SandboxUIView(const scui::ViewDefinition& definition)
	: Super(definition)
	, m_sceneViewName(CreateUniqueName("Scene"))
	, m_sanboxUIViewName(CreateUniqueName("SandboxUI"))
{
	RecreateSceneRendererStats();
	RecreateProfilerView();

	m_requestedWindowFocus.Reset();
}

Bool SandboxUIView::IsFocused() const
{
	return m_renderer.IsViewportFocused();
}

void SandboxUIView::BuildDefaultLayout(ImGuiID dockspaceID)
{
	Super::BuildDefaultLayout(dockspaceID);

	ui::Build(dockspaceID,
			  ui::Split(ui::ESplit::Horizontal, 0.2f,
						ui::DockWindow(m_profilerPanelName),
						ui::Split(ui::ESplit::Horizontal, 0.8f,
								  ui::DockWindow(m_sceneViewName),
								  ui::Split(ui::ESplit::Vertical, 0.33f,
											ui::DockWindow(m_sanboxUIViewName),
											ui::DockWindow(m_sceneRendererStatsName)))));
}

void SandboxUIView::DrawUI()
{
	Super::DrawUI();

	if (m_requestedWindowFocus.IsValid())
	{
		FocusWindow(m_requestedWindowFocus);
		m_requestedWindowFocus.Reset();
	}

	DrawMenuBar();
	
	ImGui::SetNextWindowClass(&scui::CurrentViewBuildingContext::GetCurrentViewContentClass());
	
	ImGui::Begin(m_sceneViewName.GetData());

	const math::Vector2f imagePosition = ImGui::GetCurrentWindow()->DC.CursorPos;
	const math::Vector2f offset = math::Vector2f(ImGui::GetMousePos()) - imagePosition;
	m_renderer.SetMousePositionOnViewport((offset + math::Vector2f::Constant(0.5f)).cast<Int32>());

	m_renderer.SetViewportFocused(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootWindow));
	
	const math::Vector2f sceneContentSize = ui::UIUtils::GetWindowContentSize();

	if (sceneContentSize.x() >= 2.f && sceneContentSize.y() >= 2.f)
	{
		const ui::TextureID texture = PrepareViewportTexture(sceneContentSize.cast<Uint32>());

		engn::FrameContext& frame = scui::ApplicationUI::GetCurrentContext().GetCurrentFrame();

		js::Launch(SPT_GENERIC_JOB_NAME,
				   [this, &frame]
				   {
					   m_renderer.Update(frame);
				   },
				   js::JobDef()
				   .SetPriority(js::EJobPriority::High)
				   .ExecuteBefore(frame.GetStageBeginEvent(engn::EFrameStage::TransferDataForRendering)));


		js::Launch(SPT_GENERIC_JOB_NAME,
				   [this, &frame, texture = m_viewportTexture]
				   {
					   m_renderer.ProcessView(frame, lib::Ref(texture));
				   },
				   js::Prerequisites(frame.GetStageBeginEvent(engn::EFrameStage::ProcessViewsRendering)),
				   js::JobDef()
					   .SetPriority(js::EJobPriority::High)
					   .ExecuteBefore(frame.GetStageFinishedEvent(engn::EFrameStage::ProcessViewsRendering)));

		ImGui::Image(texture, sceneContentSize, ImVec2{}, ImVec2{ 1.f, 1.f });
	}

	ImGui::End();

	ImGui::SetNextWindowClass(&scui::CurrentViewBuildingContext::GetCurrentViewContentClass());

	ImGui::Begin(m_sanboxUIViewName.GetData());

	ImGui::Separator();
	DrawRendererSettings();
	ImGui::Separator();
	
#if WITH_SHADERS_HOT_RELOAD
	ImGui::Text("Shaders");
	ui::UIContext uiContext = scui::ApplicationUI::GetCurrentContext().GetUIContext();

	const ImGuiID hotReloadShadersID = ImGui::GetID("HotReload Shaders");
	ui::UIUtils::SetShortcut(uiContext, hotReloadShadersID, ui::ShortcutBinding::Create(inp::EKey::LShift, inp::EKey::R));
	if (ImGui::Button("HotReload Shaders"))
	{
		rdr::GPUApi::HotReloadShaders();
	}
	ImGui::Separator();

	// Camera location
	{
		const math::Vector3f cameraLocation = m_renderer.GetRenderView().GetLocation();
		ImGui::Text("Camera Location: (%.2f, %.2f, %.2f)", cameraLocation.x(), cameraLocation.y(), cameraLocation.z());
	}

	ImGui::Separator();
#endif WITH_SHADERS_HOT_RELOAD

	{
		const gf::World& world = m_renderer.GetWorld();
		ImGui::Text("Prefab Instances: %u", world.prefabs.instances.GetNum());
		ImGui::Text("Mesh Entities: %u", world.meshes.entities.GetNum());
		ImGui::Text("Light Entities: %u", world.lights.entities.GetNum());
		ImGui::Text("Decal Entities: %u", world.decals.entities.GetNum());
	}

	ImGui::Separator();

	const ui::Property props[] =
	{
		ui::Property("Scene Settings", m_renderer.GetWorld().renderSceneSettings),
		ui::Property("View Settings", m_renderer.GetRenderView().settings)
	};
	ui::DrawPropertiesPanel("Renderer Properties", props);

	gfx::GlobalShaderResourcesManager& globalResourcesManager = gfx::GlobalShaderResourcesManager::Get();
	gfx::GlobalShaderResources globalResources = globalResourcesManager.GetResources();
	if (ui::DrawPropertiesPanel("Global Shader Resources", globalResources))
	{
		globalResourcesManager.UpdateResources(globalResources);
	}

	ImGui::End();
}

ImGuiWindowFlags SandboxUIView::GetWindowFlags() const
{
	return Super::GetWindowFlags() | ImGuiWindowFlags_MenuBar;
}

void SandboxUIView::DrawMenuBar()
{
	if (!ImGui::BeginMenuBar())
	{
		return;
	}

	if (ImGui::BeginMenu("Windows"))
	{
		if (ImGui::MenuItem("Scene"))
		{
			FocusWindow(m_sceneViewName);
		}

		if (ImGui::MenuItem("Sandbox"))
		{
			FocusWindow(m_sanboxUIViewName);
		}

		ImGui::Separator();

		if (ImGui::MenuItem("Profiler"))
		{
			RecreateProfilerView();
		}

		if (ImGui::MenuItem("Scene Renderer Stats"))
		{
			RecreateSceneRendererStats();
		}

		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Editors"))
	{
		if (ImGui::MenuItem("Terrain Editor"))
		{
			RecreateTerrainEditor();
		}

		if (ImGui::MenuItem("Cloudscape Editor"))
		{
			RecreateCloudscapeEditor();
		}

		ImGui::EndMenu();
	}

	ImGui::EndMenuBar();
}

void SandboxUIView::DrawRendererSettings()
{
	ImGui::Text("Renderer Settings");

	Real32 fov = m_renderer.GetFov();
	if (ImGui::SliderFloat("FOV (Degrees)", &fov, 40.f, 90.f))
	{
		m_renderer.SetFov(fov);
	}
	
	Real32 cameraSpeed = m_renderer.GetCameraSpeed();
	if (ImGui::SliderFloat("Camera Speed", &cameraSpeed, 0.1f, 100.f))
	{
		m_renderer.SetCameraSpeed(cameraSpeed);
	}

	Real32 nearPlane = m_renderer.GetNearPlane();
	if (ImGui::SliderFloat("Near Plane", &nearPlane, 0.01f, 10.f))
	{
		m_renderer.SetNearPlane(nearPlane);
	}

	ui::UIContext uiContext = scui::ApplicationUI::GetCurrentContext().GetUIContext();

	const ImGuiID captureID = ImGui::GetID("Capture Render Graph");
	ui::UIUtils::SetShortcut(uiContext, captureID, ui::ShortcutBinding::Create(inp::EKey::LShift, inp::EKey::C));

	const ImGuiID screenshotID = ImGui::GetID("Create Screenshot");
	ui::UIUtils::SetShortcut(uiContext, screenshotID, ui::ShortcutBinding::Create(inp::EKey::LShift, inp::EKey::V));

	ImGui::Checkbox("Auto Sun Movement", &m_renderer.sunMovement);

	if (m_renderer.sunMovement)
	{
		ImGui::SliderFloat("Sun Movement Speed", &m_renderer.sunMovementSpeed, 0.01f, 1.f);
	}
	else
	{
		m_renderer.sunAngleDirty |= ImGui::SliderAngle("Sun Angle Pitch", &m_renderer.sunAnglePitch, -180.f, 180.f);
		m_renderer.sunAngleDirty |= ImGui::SliderAngle("Sun Angle Yaw", &m_renderer.sunAngleYaw, 0.f, 360.f);
	}

	const char* dirLightTypeNames[] = { "Sun", "Moon" };
	if (ImGui::Combo("Dir Light Type", reinterpret_cast<int*>(&m_renderer.dirLightType), dirLightTypeNames, SPT_ARRAY_SIZE(dirLightTypeNames)))
	{
		m_renderer.dirLightTypeDirty = true;
	}

	if (ImGui::Button("Reset Accumulation"))
	{
		m_renderer.resetAccumulation = true;
	}

	ImGui::Checkbox("One Frame Debug Mouse Pos", &m_renderer.oneFrameDebugMousePosition);

	ImGui::BeginDisabled(m_renderer.oneFrameDebugMousePosition);
	ImGui::Checkbox("Keep Debug Pixel", &m_renderer.keepDebugPixel);
	ImGui::EndDisabled();

	if (ImGui::Button("Reset Shader Debug UI"))
	{
		m_renderer.resetShaderDebugUI = true;
	}

	if (ImGui::Button("Reset Persistent Debug Geometry"))
	{
		m_renderer.resetPersistentDebugs = true;
	}

	if (ImGui::Button("Capture Render Graph"))
	{
		m_renderer.wantsCaptureNextFrame = true;
	}

	ImGui::Checkbox("Capture Textures", &m_renderer.captureTextures);
	ImGui::SameLine();
	ImGui::Checkbox("Capture Buffers",  &m_renderer.captureBuffers);

	if (ImGui::Button("Create Screenshot"))
	{
		m_renderer.wantsToCreateScreenshot = true;
	}
}

void SandboxUIView::FocusWindow(const lib::HashedString& windowName)
{
	if (!windowName.IsValid())
	{
		return;
	}

	ImGui::DockBuilderDockWindow(windowName.GetData(), scui::CurrentViewBuildingContext::GetCurrentViewContentClass().ClassId);
	ImGui::SetWindowCollapsed(windowName.GetData(), false);
	ImGui::SetWindowFocus(windowName.GetData());
}

void SandboxUIView::RecreateSceneRendererStats()
{
	RemoveChild(m_sceneRendererStatsView);

	const lib::SharedRef<rsc::SceneRendererStatsUIView> view = lib::MakeShared<rsc::SceneRendererStatsUIView>(scui::ViewDefinition("Scene Renderer Stats"));
	m_sceneRendererStatsView = view.ToSharedPtr();
	m_sceneRendererStatsName = AddChild(view);
	m_requestedWindowFocus = m_sceneRendererStatsName;
}

void SandboxUIView::RecreateProfilerView()
{
	RemoveChild(m_profilerPanelView);

	const lib::SharedRef<prf::ProfilerUIView> view = lib::MakeShared<prf::ProfilerUIView>(scui::ViewDefinition("ProfilerView"));
	m_profilerPanelView = view.ToSharedPtr();
	m_profilerPanelName = AddChild(view);
	m_requestedWindowFocus = m_profilerPanelName;
}

void SandboxUIView::RecreateTerrainEditor()
{
	RemoveChild(m_terrainEditorView);

	const lib::SharedRef<TerrainEditorUIView> view = lib::MakeShared<TerrainEditorUIView>(scui::ViewDefinition("Terrain Editor"), *this, m_renderer.GetTerrainAsset());
	m_terrainEditorView = view.ToSharedPtr();
	m_terrainEditorName = AddChild(view);
	m_requestedWindowFocus = m_terrainEditorName;
}

void SandboxUIView::RecreateCloudscapeEditor()
{
	RemoveChild(m_cloudscapeEditorView);

	const lib::SharedRef<CloudscapeEditorUIView> view = lib::MakeShared<CloudscapeEditorUIView>(scui::ViewDefinition("Cloudscape Editor"), *this, m_renderer.GetCloudscapeAsset());
	m_cloudscapeEditorView = view.ToSharedPtr();
	m_cloudscapeEditorName = AddChild(view);
	m_requestedWindowFocus = m_cloudscapeEditorName;
}

ui::TextureID SandboxUIView::PrepareViewportTexture(math::Vector2u resolution)
{
	if (!m_viewportTexture || m_viewportTexture->GetResolution2D() != resolution)
	{
		rhi::TextureDefinition textureDef;
		textureDef.resolution = resolution;
		textureDef.format     = rhi::EFragmentFormat::RGBA8_UN_Float;
		textureDef.usage      = lib::Flags(rhi::ETextureUsage::SampledTexture, rhi::ETextureUsage::TransferDest);
		m_viewportTexture = rdr::ResourcesManager::CreateTextureView(RENDERER_RESOURCE_NAME("Viewport Texture"), textureDef, rhi::EMemoryUsage::GPUOnly);
	}

	return rdr::UIBackend::GetUITextureID(lib::Ref(m_viewportTexture));
}

} // spt::ed
