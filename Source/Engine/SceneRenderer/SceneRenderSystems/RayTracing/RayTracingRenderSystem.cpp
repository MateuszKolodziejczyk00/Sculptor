#include "RayTracingRenderSystem.h"
#include "RenderScene.h"
#include "RayTracingSceneTypes.h"
#include "Types/AccelerationStructure.h"
#include "ResourcesManager.h"
#include "CommandsRecorder/CommandRecorder.h"
#include "MaterialsSubsystem.h"
#include "MaterialsUnifiedData.h"
#include "RenderSceneConstants.h"

#include <bit>


namespace spt::rsc
{

namespace debug
{

BEGIN_SHADER_STRUCT(RTDebugInstanceInfo)
	SHADER_STRUCT_FIELD(RTTLASInstanceData, instance)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(RayTracingDebugConstants)
	SHADER_STRUCT_FIELD(math::Vector2f,                          rcpResolution)
	SHADER_STRUCT_FIELD(math::Vector2u,                          debugCrosshairPos)
	SHADER_STRUCT_FIELD(gfx::UAVTexture2D<math::Vector4f>,       rwDebugColor)
	SHADER_STRUCT_FIELD(gfx::RWTypedBuffer<RTDebugInstanceInfo>, rwDebugInstanceInfo)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(RayTracingDebugPermutation)
	SHADER_STRUCT_FIELD(rdr::DebugFeature, VISUALIZE_RT_INSTANCES)
END_SHADER_STRUCT();


RT_PSO(RayTracingDebugPSO)
{
	RAY_GEN_SHADER("Sculptor/RayTracing/RayTracingDebug.hlsl", RayTracingDebugRTG);

	MISS_SHADERS(
		SHADER_ENTRY("Sculptor/RayTracing/RayTracingDebug.hlsl", RayTracingDebugRTM)
	);

	HIT_GROUP
	{
		CLOSEST_HIT_SHADER("Sculptor/RayTracing/RayTracingDebug.hlsl", RayTracingDebugCHS);
		ANY_HIT_SHADER("Sculptor/RayTracing/RayTracingDebug.hlsl",     RayTracingDebugAH);

		HIT_PERMUTATION_DOMAIN(mat::RTHitGroupPermutation);
	};

	PERMUTATION_DOMAIN(RayTracingDebugPermutation);

	PRESET(rtInstances);
	
	static void PrecachePSOs(rdr::PSOCompilerInterface& compiler, const rdr::PSOPrecacheParams& params)
	{
		const rhi::RayTracingPipelineDefinition psoDefinition{ .maxRayRecursionDepth = 1u };
		rtInstances = CompilePermutation(compiler, psoDefinition, mat::MaterialsSubsystem::Get().GetRTHitGroups<HitGroup>(), RayTracingDebugPermutation{ .VISUALIZE_RT_INSTANCES = true });
	}
};


static void ExecuteRayTracingDebug(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& scene, ViewRenderingSpec& viewSpec, const RenderViewEntryContext& context)
{
	SPT_PROFILER_FUNCTION();

	const RenderViewEntryDelegates::DebugRenderAndEditorData& entryData = context.Get<RenderViewEntryDelegates::DebugRenderAndEditorData>();

	const math::Vector2u traceCount = viewSpec.GetRenderingRes();

	const rg::RGBufferViewHandle rtDebugInstanceInfo = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("RT Debug Instance Info"), sizeof(rdr::HLSLStorage<RTDebugInstanceInfo>));

	RayTracingDebugConstants constants;
	constants.rcpResolution       = traceCount.cast<Real32>().cwiseInverse();
	constants.debugCrosshairPos   = traceCount / 2u;
	constants.rwDebugColor        = entryData.color;
	constants.rwDebugInstanceInfo = rtDebugInstanceInfo;

	graphBuilder.TraceRays(RG_DEBUG_NAME("Ray Tracing Debug"),
						  RayTracingDebugPSO::rtInstances,
						  traceCount,
						  constants);
}

} // debug

SPT_REGISTER_SCENE_RENDER_SYSTEM(RayTracingRenderSystem);


RayTracingRenderSystem::RayTracingRenderSystem(lib::MemoryArena& arena, RenderScene& owningScene)
	: Super(arena, owningScene)
{
	m_supportedStages = ERenderStage::PreRendering;
}

void RayTracingRenderSystem::Update(const SceneUpdateContext& context)
{
	Super::Update(context);

	constexpr Uint32 minCapacity = 64u * 1024u;

	const Uint32 requiredCapacity = std::max(GetOwningScene().rt.GetGeometriesNum(), minCapacity);

	if (requiredCapacity <= m_tlasCapacity)
	{
		return;
	}

	m_tlasCapacity = std::bit_ceil(requiredCapacity);

	// instanceCustomIndex of VkAccelerationStructureInstanceKHR has 24 bits
	SPT_CHECK_MSG(m_tlasCapacity <= 1u << 24u, "Too many RT geometries in the scene: {}", requiredCapacity);

	const rhi::TLASDefinition tlasDef
	{
		.maxInstancesNum = m_tlasCapacity
	};

	m_tlas = rdr::ResourcesManager::CreateTLAS(RENDERER_RESOURCE_NAME("Scene TLAS"), tlasDef);

	rhi::BufferDefinition instancesBufferDef;
	instancesBufferDef.size  = m_tlasCapacity * sizeof(rdr::HLSLStorage<RTTLASInstanceData>);
	instancesBufferDef.usage = lib::Flags(rhi::EBufferUsage::DeviceAddress, rhi::EBufferUsage::Storage);
	m_rtInstancesDataBuffer  = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("TLAS Instances Data Buffer"), instancesBufferDef, rhi::EMemoryUsage::GPUOnly);

	// OnBuildTLAS creates a new one filled with 0, so it has no instances of the previous frame to clear
	m_tlasBuildInstancesBuffer.reset();
	m_prevMaxTLASInstancesNum = 0u;
}

void RayTracingRenderSystem::UpdateGPUSceneData(const SceneUpdateContext& context, RenderSceneConstants& sceneData)
{
	RTSceneData rtSceneData;
	rtSceneData.tlas        = m_tlas;
	rtSceneData.rtInstances = m_rtInstancesDataBuffer->GetFullView();

	sceneData.rtScene = rtSceneData;
}

void RayTracingRenderSystem::RenderPerFrame(rg::RenderGraphBuilder& graphBuilder, const SceneRendererInterface& rendererInterface, const RenderScene& renderScene, const lib::DynamicPushArray<ViewRenderingSpec*>& viewSpecs, const SceneRendererSettings& settings)
{
	SPT_PROFILER_FUNCTION();

	Super::RenderPerFrame(graphBuilder, rendererInterface, renderScene, viewSpecs, settings);

	GetOwningScene().rt.UpdateGPUData(graphBuilder);

	ViewRenderingSpec* mainView = *viewSpecs.begin();
	SPT_CHECK(mainView != nullptr);

	mainView->GetRenderViewEntry(ERenderViewEntry::BuildTLAS).AddRawMember(this, &RayTracingRenderSystem::OnBuildTLAS);

	if (mainView->GetSettings().rayTracing.visualizeInstances)
	{
		mainView->GetRenderViewEntry(ERenderViewEntry::DebugRenderAndEditor).AddRaw(&debug::ExecuteRayTracingDebug);
	}
}


// Layout of VkAccelerationStructureInstanceKHR
BEGIN_SHADER_STRUCT(TLASBuildInstanceData)
	SHADER_STRUCT_FIELD(math::Vector4f, transformRow0)
	SHADER_STRUCT_FIELD(math::Vector4f, transformRow1)
	SHADER_STRUCT_FIELD(math::Vector4f, transformRow2)
	SHADER_STRUCT_FIELD(Uint32,         customIdxAndMask) /* [24 bits custom idx][8 bits mask] */
	SHADER_STRUCT_FIELD(Uint32,         sbtRecordOffsetAndFlags) /* [24 bits offset][8 bits flags] */
	SHADER_STRUCT_FIELD(Uint64,         blasAddress)
END_SHADER_STRUCT();


BEGIN_SHADER_STRUCT(BuildTLASInstancesConstants)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<RTInstanceGPUData>,        instances)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<RTGeometryGPUData>,        geometries)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<mat::MaterialDataHandle>,  materialSets)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<mat::MaterialDrawGPUData>, materialDraws)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<Uint32>,                 rwTLASInstancesNum)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<TLASBuildInstanceData>,  rwTLASBuildInstances)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<RTTLASInstanceData>,     rwTLASInstancesData)
	SHADER_STRUCT_FIELD(RenderEntitiesArray,                           renderEntities)
	SHADER_STRUCT_FIELD(Uint32,                                        instancesNum)
	SHADER_STRUCT_FIELD(math::Vector3f,                                viewLocation)
	SHADER_STRUCT_FIELD(Real32,                                        sinMinHalfAngleSq)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(BuildTLASInstancesPSO, "Sculptor/RayTracing/BuildTLASInstances.hlsl", BuildTLASInstancesCS);


BEGIN_SHADER_STRUCT(ClearTLASInstancesConstants)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<Uint32>,                  tlasInstancesNum)
	SHADER_STRUCT_FIELD(gfx::TypedBufferRef<Uint32>,                  prevTLASInstancesNum)
	SHADER_STRUCT_FIELD(gfx::RWTypedBufferRef<TLASBuildInstanceData>, rwTLASBuildInstances)
END_SHADER_STRUCT();


SIMPLE_COMPUTE_PSO(ClearTLASInstancesPSO, "Sculptor/RayTracing/ClearTLASInstances.hlsl", ClearTLASInstancesCS);


void RayTracingRenderSystem::OnBuildTLAS(rg::RenderGraphBuilder& graphBuilder, SceneRendererInterface& rendererInterface, const RenderScene& scene, ViewRenderingSpec& viewSpec, const RenderViewEntryContext& context)
{
	SPT_PROFILER_FUNCTION();

	const rg::RGBufferViewHandle tlasBuildInstances = AcquireTLASBuildInstancesBuffer(graphBuilder);

	const rg::RGBufferViewHandle prevTLASInstancesNum = graphBuilder.AcquireExternalBufferView(m_prevTLASInstancesNumBuffer->GetFullView());

	const rg::RGBufferViewHandle tlasInstancesNum = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("TLAS Instances Num"), sizeof(Uint32));
	graphBuilder.FillBuffer(RG_DEBUG_NAME("Reset TLAS Instances Num"), tlasInstancesNum, 0u, sizeof(Uint32), 0u);

	const PersistentGPUArray<RTInstanceGPUData>& gpuInstances = scene.rt.GetGPUInstances();

	if (gpuInstances.GetElementsNum() > 0u)
	{
		const rg::RGBufferViewHandle tlasInstancesData = graphBuilder.AcquireExternalBufferView(m_rtInstancesDataBuffer->GetFullView());
		// Order of instances depends on atomics
		tlasInstancesData->SetNonDeterministic();

		const Real32 minAngularSize  = math::Utils::DegreesToRadians(viewSpec.GetSettings().rayTracing.instancesMinAngularSize);
		const Real32 sinMinHalfAngle = std::sin(0.5f * minAngularSize);

		BuildTLASInstancesConstants shaderConstants;
		shaderConstants.instances            = graphBuilder.AcquireExternalBufferView(gpuInstances.GetBuffer()->GetFullView());
		shaderConstants.geometries           = graphBuilder.AcquireExternalBufferView(RTGeometriesUnifiedData::Get().GetBuffer()->GetFullView());
		shaderConstants.materialSets         = graphBuilder.AcquireExternalBufferView(MaterialSets::Get().GetGPUSets()->GetFullView());
		shaderConstants.materialDraws        = graphBuilder.AcquireExternalBufferView(mat::MaterialsUnifiedData::Get().GetMaterialDrawsBuffer()->GetFullView());
		shaderConstants.rwTLASInstancesNum   = tlasInstancesNum;
		shaderConstants.rwTLASBuildInstances = tlasBuildInstances;
		shaderConstants.rwTLASInstancesData  = tlasInstancesData;
		shaderConstants.renderEntities       = scene.GetRenderEntitiesBuffer()->GetFullViewRef();
		shaderConstants.instancesNum         = gpuInstances.GetElementsNum();
		shaderConstants.viewLocation         = viewSpec.GetRenderView().GetLocation();
		shaderConstants.sinMinHalfAngleSq    = math::Utils::Square(sinMinHalfAngle);

		graphBuilder.Dispatch(RG_DEBUG_NAME("Build TLAS Instances"),
							  BuildTLASInstancesPSO::pso,
							  math::Utils::DivideCeil(shaderConstants.instancesNum, 64u),
							  rg::ShaderParams(shaderConstants));
	}

	if (m_prevMaxTLASInstancesNum > 0u)
	{
		ClearTLASInstancesConstants shaderConstants;
		shaderConstants.tlasInstancesNum     = tlasInstancesNum;
		shaderConstants.prevTLASInstancesNum = prevTLASInstancesNum;
		shaderConstants.rwTLASBuildInstances = tlasBuildInstances;

		graphBuilder.Dispatch(RG_DEBUG_NAME("Clear TLAS Instances"),
							  ClearTLASInstancesPSO::pso,
							  math::Utils::DivideCeil(m_prevMaxTLASInstancesNum, 64u),
							  rg::ShaderParams(shaderConstants));
	}

	graphBuilder.CopyBuffer(RG_DEBUG_NAME("Store TLAS Instances Num"), tlasInstancesNum, 0u, prevTLASInstancesNum, 0u, sizeof(Uint32));

	const Uint32 maxTLASInstancesNum = scene.rt.GetGeometriesNum();
	m_prevMaxTLASInstancesNum = maxTLASInstancesNum;

	const rg::RGBufferViewHandle scratchBuffer = graphBuilder.CreateStorageBufferView(RG_DEBUG_NAME("TLAS Builder Scratch Buffer"), m_tlas->GetRHI().GetBuildScratchSize(), rhi::EMemoryUsage::GPUOnly);
	scratchBuffer->SetNonDeterministic();

	// The number of written instances is known only on the GPU. The rest is inactive
	graphBuilder.BuildTLAS(RG_DEBUG_NAME("Build Scene TLAS"), 
			rg::TLASBuildCommand
			{
				.tlas                   = m_tlas,
				.instanceDefsBufferView = tlasBuildInstances,
				.instancesNum           = maxTLASInstancesNum,
				.scratchBufferView      = scratchBuffer
			});
}

rg::RGBufferViewHandle RayTracingRenderSystem::AcquireTLASBuildInstancesBuffer(rg::RenderGraphBuilder& graphBuilder)
{
	const Bool createBuffers = !m_tlasBuildInstancesBuffer;

	if (createBuffers)
	{
		SPT_CHECK(rhi::RHIASUtils::GetInstancesBufferSize(1u) == sizeof(rdr::HLSLStorage<TLASBuildInstanceData>));

		const rhi::BufferDefinition tlasBuildInstancesDef(rhi::RHIASUtils::GetInstancesBufferSize(m_tlasCapacity),
														  lib::Flags(rhi::EBufferUsage::DeviceAddress, rhi::EBufferUsage::ASBuildInputReadOnly, rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst));
		m_tlasBuildInstancesBuffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("TLAS Build Instances Buffer"), tlasBuildInstancesDef, rhi::EMemoryUsage::GPUOnly);

		const rhi::BufferDefinition instancesNumDef(sizeof(Uint32), lib::Flags(rhi::EBufferUsage::Storage, rhi::EBufferUsage::TransferDst));
		m_prevTLASInstancesNumBuffer = rdr::ResourcesManager::CreateBuffer(RENDERER_RESOURCE_NAME("Prev TLAS Instances Num"), instancesNumDef, rhi::EMemoryUsage::GPUOnly);
	}

	const rg::RGBufferViewHandle tlasBuildInstances = graphBuilder.AcquireExternalBufferView(m_tlasBuildInstancesBuffer->GetFullView());
	tlasBuildInstances->SetNonDeterministic();

	if (createBuffers)
	{
		graphBuilder.FillBuffer(RG_DEBUG_NAME("Clear TLAS Build Instances Buffer"), tlasBuildInstances, 0u, tlasBuildInstances->GetSize(), 0u);
	}

	return tlasBuildInstances;
}

} // spt::rsc
