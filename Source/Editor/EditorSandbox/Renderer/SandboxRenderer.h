#pragma once

#include "EditorSandboxMacros.h"
#include "RenderScene.h"
#include "View/RenderView.h"
#include "SceneRenderer/SceneRenderer.h"
#include "RenderGraphResourcesPool.h"
#include "World.h"

namespace spt::rdr
{
class Texture;
class Window;
class Semaphore;
class TextureView;
} // spt::rdr


namespace spt::engn
{
class FrameContext;
} // spt::engn


namespace spt::rg::capture
{
class RGCaptureSourceContext;
} // spt::rg::capture


namespace spt::ed
{

class EDITOR_SANDBOX_API SandboxRenderer
{
public:

	explicit SandboxRenderer();
	~SandboxRenderer();

	void Update(engn::FrameContext& frame);
	void UpdatePreRender(engn::FrameContext& frame);

	void ProcessView(engn::FrameContext& frame, lib::SharedRef<rdr::TextureView> output);

	rsc::RenderView& GetRenderView() const;

	gf::World& GetWorld() const { return *m_world; }

	const lib::SharedPtr<rsc::RenderScene>& GetRenderScene();

	as::TerrainAssetHandle    GetTerrainAsset() const;
	as::CloudscapeAssetHandle GetCloudscapeAsset() const;

	void	SetFov(Real32 fovDegrees);
	Real32	GetFov();
	
	void	SetNearPlane(Real32 nearPlane);
	Real32	GetNearPlane();
	
	void	SetCameraSpeed(Real32 speed);
	Real32	GetCameraSpeed();

	void SetMousePositionOnViewport(const math::Vector2i& mousePosition);
	
	void SetViewportFocused(Bool isFocused);
	Bool IsViewportFocused() const { return m_isViewportFocused; }

	Bool sunMovement = false;
	Real32 sunMovementSpeed = 0.08f;

	Real32 sunAngleYaw = 0.83f;
	Real32 sunAnglePitch = 0.07f;
	Bool sunAngleDirty = false;

	enum class EDirLightType
	{
		Sun,
		Moon
	};

	EDirLightType dirLightType = EDirLightType::Sun;
	Bool dirLightTypeDirty = false;

	Bool resetAccumulation = false;

	Bool oneFrameDebugMousePosition = false;
	Bool keepDebugPixel = false;
	Bool resetPersistentDebugs = false;
	Bool resetShaderDebugUI = false;

	Bool wantsCaptureNextFrame = false;
	Bool captureTextures = true;
	Bool captureBuffers  = false;

	Bool wantsToCreateScreenshot = false;

private:

	void SaveCameraConfig(Uint32 slot) const;
	void LoadCameraConfig(Uint32 slot);

	void InitializeRenderScene();

	void PrepareRenderView(math::Vector2u outputResolution);

	lib::SharedPtr<gf::World>			m_world;

	rsc::RenderView*					m_renderView = nullptr;

	rsc::SceneRendererHandle			m_sceneRenderer;

	/** Default FOV value used when		scene image have same width as window */
	Real32								m_fovDegrees;
	Real32								m_nearPlane;
	
	Real32								m_cameraSpeed;

	math::Vector2i						m_mousePositionOnViewport;

	rg::RenderGraphResourcesPool		m_resourcesPool;

	Bool m_isViewportFocused;

	lib::SharedPtr<rg::capture::RGCaptureSourceContext> m_captureSourceContext;

	Bool resetAccumulationRenderFrame = false;

	math::Vector3f m_cameraDeltaLocation[2];
	math::Vector2f m_cameraDeltaRotation[2];

	Bool m_shaderDebugMousePressedLastFrame = false;
	Bool m_shaderDebugUILeftMousePressedLastFrame = false;
	math::Vector2f m_shaderDebugMouseUV = math::Vector2f::Constant(-2.f);
	Int32 m_cameraConfigSlotToSave = -1;

	lib::MemoryArena m_memoryArena;
};

} // spt::ed
