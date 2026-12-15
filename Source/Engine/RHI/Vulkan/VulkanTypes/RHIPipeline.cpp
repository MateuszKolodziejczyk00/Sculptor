#include "RHIPipeline.h"
#include "Vulkan/VulkanRHI.h"
#include "Vulkan/VulkanRHIUtils.h"
#include "Vulkan/VulkanUtils.h"
#include "ThreadContext.h"

namespace spt::vulkan
{

#define RHI_DEBUG_PIPELINE_INFO (0 && SPT_RHI_DEBUG)

SPT_DEFINE_LOG_CATEGORY(RHIPipeline, RHI_DEBUG_PIPELINE_INFO)

//////////////////////////////////////////////////////////////////////////////////////////////////
// Helpers =======================================================================================

namespace helpers
{

static VkPipelineShaderStageCreateInfo BuildPipelineShaderStageInfo(const rhi::RHIShaderModule& shaderModule)
{
	SPT_CHECK(shaderModule.IsValid());

	VkPipelineShaderStageCreateInfo stageInfo{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
	stageInfo.stage = RHIToVulkan::GetShaderStage(shaderModule.GetStage());
	stageInfo.module = shaderModule.GetHandle();
	stageInfo.pName = shaderModule.GetEntryPoint().GetData();

	return stageInfo;
}

static void ReleasePipelineResource(VkPipeline pipelineHandle)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(pipelineHandle != VK_NULL_HANDLE);

	vkDestroyPipeline(VulkanRHI::GetDeviceHandle(), pipelineHandle, VulkanRHI::GetAllocationCallbacks());
}

//////////////////////////////////////////////////////////////////////////////////////////////////
// Gfx ===========================================================================================

namespace gfx
{

struct GraphicsPipelineBuildDefinition
{
	GraphicsPipelineBuildDefinition(const rhi::GraphicsPipelineShadersDefinition& inShaderStagesDef,
									const rhi::GraphicsPipelineDefinition& inPipelineDefinition)
		: shaderStagesDef(inShaderStagesDef)
		, pipelineDefinition(inPipelineDefinition)
	{
	}

	const rhi::GraphicsPipelineShadersDefinition& shaderStagesDef;
	const rhi::GraphicsPipelineDefinition& pipelineDefinition;
};


static lib::DynamicArray<VkPipelineShaderStageCreateInfo> BuildShaderInfos(const GraphicsPipelineBuildDefinition& pipelineBuildDef)
{
	SPT_PROFILER_FUNCTION();

	const rhi::GraphicsPipelineShadersDefinition& shadersDef = pipelineBuildDef.shaderStagesDef;

	lib::DynamicArray<VkPipelineShaderStageCreateInfo> outShaderStageInfos;
	outShaderStageInfos.reserve(3);

	if (shadersDef.vertexShader.IsValid())
	{
		outShaderStageInfos.emplace_back(BuildPipelineShaderStageInfo(shadersDef.vertexShader));
	}

	if (shadersDef.taskShader.IsValid())
	{
		outShaderStageInfos.emplace_back(BuildPipelineShaderStageInfo(shadersDef.taskShader));
	}

	if (shadersDef.meshShader.IsValid())
	{
		outShaderStageInfos.emplace_back(BuildPipelineShaderStageInfo(shadersDef.meshShader));
	}

	SPT_CHECK(shadersDef.fragmentShader.IsValid());
	outShaderStageInfos.emplace_back(BuildPipelineShaderStageInfo(shadersDef.fragmentShader));

	return outShaderStageInfos;
}

static VkPipelineInputAssemblyStateCreateInfo BuildInputAssemblyInfo(const GraphicsPipelineBuildDefinition& pipelineBuildDef)
{
	SPT_PROFILER_FUNCTION();

	VkPipelineInputAssemblyStateCreateInfo assemblyState{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    assemblyState.topology					= RHIToVulkan::GetPrimitiveTopology(pipelineBuildDef.pipelineDefinition.primitiveTopology);
    assemblyState.primitiveRestartEnable	= VK_FALSE;

	return assemblyState;
}

static VkPipelineRasterizationStateCreateInfo BuildRasterizationStateInfo(const GraphicsPipelineBuildDefinition& pipelineBuildDef, VkPipelineRasterizationConservativeStateCreateInfoEXT& outConservativeRasterizationState)
{
	SPT_PROFILER_FUNCTION();

	const rhi::PipelineRasterizationDefinition& rasterizationDefinition = pipelineBuildDef.pipelineDefinition.rasterizationDefinition;

	VkPipelineRasterizationStateCreateInfo rasterizationState{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rasterizationState.depthClampEnable			= VK_FALSE;
	rasterizationState.polygonMode				= RHIToVulkan::GetPolygonMode(rasterizationDefinition.polygonMode);
	rasterizationState.cullMode					= RHIToVulkan::GetCullMode(rasterizationDefinition.cullMode);
    rasterizationState.frontFace				= VK_FRONT_FACE_CLOCKWISE;
    rasterizationState.lineWidth				= 1.f;

	if (rasterizationDefinition.rasterizationType != rhi::ERasterizationType::Default)
	{
		const VkConservativeRasterizationModeEXT mode = rasterizationDefinition.rasterizationType == rhi::ERasterizationType::ConservativeOverestimate
													  ? VK_CONSERVATIVE_RASTERIZATION_MODE_OVERESTIMATE_EXT
													  : VK_CONSERVATIVE_RASTERIZATION_MODE_UNDERESTIMATE_EXT;
		outConservativeRasterizationState = VkPipelineRasterizationConservativeStateCreateInfoEXT{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_CONSERVATIVE_STATE_CREATE_INFO_EXT };
		outConservativeRasterizationState.conservativeRasterizationMode = mode;

		rasterizationState.pNext = &outConservativeRasterizationState;
	}

	return rasterizationState;
}

static VkPipelineMultisampleStateCreateInfo BuildMultisampleStateInfo(const GraphicsPipelineBuildDefinition& pipelineBuildDef)
{
	SPT_PROFILER_FUNCTION();

	const rhi::MultisamplingDefinition& multisampleStateDefinition = pipelineBuildDef.pipelineDefinition.multisamplingDefinition;

	VkPipelineMultisampleStateCreateInfo multisampleState{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	multisampleState.rasterizationSamples = RHIToVulkan::GetSampleCount(multisampleStateDefinition.samplesNum);

	return multisampleState;
}

static VkPipelineDepthStencilStateCreateInfo BuildDepthStencilStateInfo(const GraphicsPipelineBuildDefinition& pipelineBuildDef)
{
	SPT_PROFILER_FUNCTION();

	const rhi::PipelineRenderTargetsDefinition& renderTargetsDefinition = pipelineBuildDef.pipelineDefinition.renderTargetsDefinition;
	const rhi::DepthRenderTargetDefinition& depthRTDef = renderTargetsDefinition.depthRTDefinition;

	const Bool enableCompare = depthRTDef.depthCompareOp != rhi::ECompareOp::None;

	VkPipelineDepthStencilStateCreateInfo depthStencilState{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    depthStencilState.depthTestEnable = enableCompare;
	if (enableCompare)
	{
		depthStencilState.depthCompareOp = RHIToVulkan::GetCompareOp(depthRTDef.depthCompareOp);
	}
	depthStencilState.depthWriteEnable = depthRTDef.enableDepthWrite;

	return depthStencilState;
}

static VkPipelineVertexInputStateCreateInfo BuildVertexInputState(const GraphicsPipelineBuildDefinition& pipelineBuildDef)
{
	VkPipelineVertexInputStateCreateInfo vertexInputState{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };

	// We're not using any vertex input
	return vertexInputState;
}

static VkPipelineViewportStateCreateInfo BuildViewportState(const GraphicsPipelineBuildDefinition& pipelineBuildDef)
{
	VkPipelineViewportStateCreateInfo viewportStateCreateInfo{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	viewportStateCreateInfo.viewportCount	= 1;
	viewportStateCreateInfo.scissorCount	= 1;

	return viewportStateCreateInfo;
}

static void SetVulkanBlendType(rhi::ERenderTargetBlendType blendType, VkBlendFactor& outSrcBlendFactor, VkBlendFactor& outDstBlendFactor, VkBlendOp& outBlendOp)
{
	switch (blendType)
	{
	case rhi::ERenderTargetBlendType::Copy:
		outSrcBlendFactor = VK_BLEND_FACTOR_ONE;
		outDstBlendFactor = VK_BLEND_FACTOR_ZERO;
		outBlendOp = VK_BLEND_OP_ADD;
		break;
	
	case rhi::ERenderTargetBlendType::Add:
		outSrcBlendFactor = VK_BLEND_FACTOR_ONE;
		outDstBlendFactor = VK_BLEND_FACTOR_ONE;
		outBlendOp = VK_BLEND_OP_ADD;
		break;

	case rhi::ERenderTargetBlendType::AlphaBlend:
		outSrcBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
		outDstBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		outBlendOp = VK_BLEND_OP_ADD;
		break;
	
	default:

		SPT_CHECK_NO_ENTRY();
		break;
	}
}

static VkPipelineColorBlendStateCreateInfo BuildColorBlendStateInfo(const GraphicsPipelineBuildDefinition& pipelineBuildDef, lib::DynamicArray<VkPipelineColorBlendAttachmentState>& outBlendAttachmentStates)
{
	SPT_PROFILER_FUNCTION();

	const rhi::PipelineRenderTargetsDefinition& renderTargetsDefinition = pipelineBuildDef.pipelineDefinition.renderTargetsDefinition;
	const lib::DynamicArray<rhi::ColorRenderTargetDefinition>& colorRTsDefinition = renderTargetsDefinition.colorRTsDefinition;

	outBlendAttachmentStates.reserve(colorRTsDefinition.size());

	std::transform(std::cbegin(colorRTsDefinition), std::cend(colorRTsDefinition),
				   std::back_inserter(outBlendAttachmentStates),
				   [](const rhi::ColorRenderTargetDefinition& colorRTDef)
				   {
					   SPT_CHECK_MSG((colorRTDef.colorBlendType == rhi::ERenderTargetBlendType::Disabled) == (colorRTDef.alphaBlendType == rhi::ERenderTargetBlendType::Disabled),
									 "Incompatible blend states (both color and alpha blends must be enbled or disabled");

						const Bool enableBlend = colorRTDef.colorBlendType != rhi::ERenderTargetBlendType::Disabled;

					   VkPipelineColorBlendAttachmentState attachmentBlendState{};
					   attachmentBlendState.blendEnable = enableBlend ? VK_TRUE : VK_FALSE;
					   if (enableBlend)
					   {
						   SetVulkanBlendType(colorRTDef.colorBlendType, attachmentBlendState.srcColorBlendFactor, attachmentBlendState.dstColorBlendFactor, attachmentBlendState.colorBlendOp);
						   SetVulkanBlendType(colorRTDef.alphaBlendType, attachmentBlendState.srcAlphaBlendFactor, attachmentBlendState.dstAlphaBlendFactor, attachmentBlendState.alphaBlendOp);
					   }
					   attachmentBlendState.colorWriteMask = RHIToVulkan::GetColorComponentFlags(colorRTDef.colorWriteMask);;

					   return attachmentBlendState;
				   });

	VkPipelineColorBlendStateCreateInfo colorBlendState{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    colorBlendState.logicOpEnable		= VK_FALSE;
    colorBlendState.attachmentCount		= static_cast<Uint32>(outBlendAttachmentStates.size());
    colorBlendState.pAttachments		= outBlendAttachmentStates.data();
	colorBlendState.blendConstants[0]	= 0.f;
	colorBlendState.blendConstants[1]	= 0.f;
	colorBlendState.blendConstants[2]	= 0.f;
	colorBlendState.blendConstants[3]	= 0.f;

	return colorBlendState;
}

static VkPipelineDynamicStateCreateInfo BuildDynamicStatesInfo(const GraphicsPipelineBuildDefinition& pipelineBuildDef, lib::DynamicArray<VkDynamicState>& outDynamicStates)
{
	SPT_PROFILER_FUNCTION();

	outDynamicStates.emplace_back(VK_DYNAMIC_STATE_VIEWPORT);
	outDynamicStates.emplace_back(VK_DYNAMIC_STATE_SCISSOR);

	VkPipelineDynamicStateCreateInfo dynamicStateInfo{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dynamicStateInfo.dynamicStateCount	= static_cast<Uint32>(outDynamicStates.size());
    dynamicStateInfo.pDynamicStates		= outDynamicStates.data();

	return dynamicStateInfo;
}

static VkPipelineRenderingCreateInfo BuildPipelineRenderingInfo(const GraphicsPipelineBuildDefinition& pipelineBuildDef, lib::DynamicArray<VkFormat>& outColorRTFormats)
{
	SPT_PROFILER_FUNCTION();

	const rhi::PipelineRenderTargetsDefinition& renderTargetsDefinition = pipelineBuildDef.pipelineDefinition.renderTargetsDefinition;
	const lib::DynamicArray<rhi::ColorRenderTargetDefinition>& colorRTsDefinition = renderTargetsDefinition.colorRTsDefinition;

	outColorRTFormats.reserve(colorRTsDefinition.size());

	std::transform(std::cbegin(colorRTsDefinition), std::cend(colorRTsDefinition),
				   std::back_inserter(outColorRTFormats),
				   [](const rhi::ColorRenderTargetDefinition& colorRTDefinition)
				   {
					   return RHIToVulkan::GetVulkanFormat(colorRTDefinition.format);
				   });

	const VkFormat depthRTFormat	= RHIToVulkan::GetVulkanFormat(renderTargetsDefinition.depthRTDefinition.format);
	const VkFormat stencilRTFormat	= RHIToVulkan::GetVulkanFormat(renderTargetsDefinition.stencilRTDefinition.format);

	VkPipelineRenderingCreateInfo pipelineRenderingInfo{ VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
    pipelineRenderingInfo.colorAttachmentCount		= static_cast<Uint32>(outColorRTFormats.size());
    pipelineRenderingInfo.pColorAttachmentFormats	= outColorRTFormats.data();
    pipelineRenderingInfo.depthAttachmentFormat		= depthRTFormat;
    pipelineRenderingInfo.stencilAttachmentFormat	= stencilRTFormat;

	return pipelineRenderingInfo;
}

static VkPipeline BuildGraphicsPipeline(const GraphicsPipelineBuildDefinition& pipelineBuildDef)
{
	SPT_PROFILER_FUNCTION();

	VkPipelineRasterizationConservativeStateCreateInfoEXT conservativeRasterizationState{};

	const lib::DynamicArray<VkPipelineShaderStageCreateInfo> shaderStages	= BuildShaderInfos(pipelineBuildDef);
	const VkPipelineInputAssemblyStateCreateInfo inputAssemblyStateInfo		= BuildInputAssemblyInfo(pipelineBuildDef);
	const VkPipelineRasterizationStateCreateInfo rasterizationStateInfo		= BuildRasterizationStateInfo(pipelineBuildDef, OUT conservativeRasterizationState);
	const VkPipelineMultisampleStateCreateInfo multisampleStateInfo			= BuildMultisampleStateInfo(pipelineBuildDef);
	const VkPipelineDepthStencilStateCreateInfo depthStencilStateInfo		= BuildDepthStencilStateInfo(pipelineBuildDef);
	const VkPipelineVertexInputStateCreateInfo vertexInputState				= BuildVertexInputState(pipelineBuildDef);
    const VkPipelineViewportStateCreateInfo viewportStateInfo				= BuildViewportState(pipelineBuildDef);

	lib::DynamicArray<VkPipelineColorBlendAttachmentState> blendAttachmentStates;
	const VkPipelineColorBlendStateCreateInfo colorBlendStateInfo = BuildColorBlendStateInfo(pipelineBuildDef, OUT blendAttachmentStates);

	lib::DynamicArray<VkDynamicState> dynamicStates;
	const VkPipelineDynamicStateCreateInfo dynamicStateInfo = BuildDynamicStatesInfo(pipelineBuildDef, OUT dynamicStates);

	lib::DynamicArray<VkFormat> colorRTFormats;
	const VkPipelineRenderingCreateInfo pipelineRenderingInfo = BuildPipelineRenderingInfo(pipelineBuildDef, OUT colorRTFormats);

	VkPipelineCreateFlags2CreateInfo pipelineFlags2{ VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO };
	pipelineFlags2.flags = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT | VK_PIPELINE_CREATE_2_CAPTURE_STATISTICS_BIT_KHR;

	VkGraphicsPipelineCreateInfo pipelineInfo{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
	pipelineInfo.stageCount				= static_cast<Uint32>(shaderStages.size());
	pipelineInfo.pStages				= shaderStages.data();
	pipelineInfo.pVertexInputState		= &vertexInputState;
	pipelineInfo.pInputAssemblyState	= &inputAssemblyStateInfo;
	pipelineInfo.pTessellationState		= VK_NULL_HANDLE;
	pipelineInfo.pViewportState			= &viewportStateInfo;
	pipelineInfo.pRasterizationState	= &rasterizationStateInfo;
	pipelineInfo.pMultisampleState		= &multisampleStateInfo;
	pipelineInfo.pDepthStencilState		= &depthStencilStateInfo;
	pipelineInfo.pColorBlendState		= &colorBlendStateInfo;
	pipelineInfo.pDynamicState			= &dynamicStateInfo;
	pipelineInfo.renderPass				= VK_NULL_HANDLE; // we use dynamic rendering, so render pass doesn't have to be specified
	pipelineInfo.subpass				= 0;
	pipelineInfo.basePipelineHandle		= VK_NULL_HANDLE;
	pipelineInfo.basePipelineIndex		= 0;

	VulkanStructsLinkedList piplineInfoLinkedList(pipelineInfo);
	piplineInfoLinkedList.Append(pipelineRenderingInfo);
	piplineInfoLinkedList.Append(pipelineFlags2);

	VkPipeline pipelineHandle = VK_NULL_HANDLE;

	const VkPipelineCache pipelineCache = VK_NULL_HANDLE;

	SPT_VK_CHECK(vkCreateGraphicsPipelines(VulkanRHI::GetDeviceHandle(),
										   pipelineCache,
										   1,
										   &pipelineInfo,
										   VulkanRHI::GetAllocationCallbacks(),
										   &pipelineHandle));

	return pipelineHandle;
}

} // gfx

//////////////////////////////////////////////////////////////////////////////////////////////////
// Compute =======================================================================================
 
namespace compute
{

struct ComputePipelineBuildDefinition
{
	ComputePipelineBuildDefinition(const RHIShaderModule& inComputeShaderModule)
		: computeShaderModule(inComputeShaderModule)
	{ }

	const RHIShaderModule& computeShaderModule;
};

static VkPipeline BuildComputePipeline(const ComputePipelineBuildDefinition& pipelineBuildDef)
{
	SPT_PROFILER_FUNCTION();

	VkComputePipelineCreateInfo pipelineInfo{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
	pipelineInfo.stage				= BuildPipelineShaderStageInfo(pipelineBuildDef.computeShaderModule);
	pipelineInfo.basePipelineHandle	= VK_NULL_HANDLE;
	pipelineInfo.basePipelineIndex	= 0;

	VkPipelineCreateFlags2CreateInfo pipelineFlags2{ VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO };
	pipelineFlags2.flags = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT | VK_PIPELINE_CREATE_2_CAPTURE_STATISTICS_BIT_KHR;

	VulkanStructsLinkedList piplineInfoLinkedList(pipelineInfo);
	piplineInfoLinkedList.Append(pipelineFlags2);

	const VkPipelineCache pipelineCache = VK_NULL_HANDLE;

	VkPipeline pipelineHandle = VK_NULL_HANDLE;

	SPT_VK_CHECK(vkCreateComputePipelines(VulkanRHI::GetDeviceHandle(),
										  pipelineCache,
										  1,
										  &pipelineInfo,
										  VulkanRHI::GetAllocationCallbacks(),
										  &pipelineHandle));

	return pipelineHandle;
}

} // compute

//////////////////////////////////////////////////////////////////////////////////////////////////
// Ray Tracing ===================================================================================
 
namespace ray_tracing
{

struct RayTracingPipelineBuildDefinition
{
	RayTracingPipelineBuildDefinition(const rhi::RayTracingShadersDefinition& inShadersDef, const rhi::RayTracingPipelineDefinition& inPipelineDefintion)
		: shadersDef(inShadersDef)
		, pipelineDefinition(inPipelineDefintion)
	{ }

	const rhi::RayTracingShadersDefinition&		shadersDef;
	const rhi::RayTracingPipelineDefinition&	pipelineDefinition;
};

static void AppendShaderStageInfos(INOUT lib::DynamicArray<VkPipelineShaderStageCreateInfo>& stageInfos, const lib::DynamicArray<RHIShaderModule>& shaderModules)
{
	for (const RHIShaderModule& module : shaderModules)
	{
		stageInfos.emplace_back(helpers::BuildPipelineShaderStageInfo(module));
	}
}

static void AppendShaderStageInfos(INOUT lib::DynamicArray<VkPipelineShaderStageCreateInfo>& stageInfos, const lib::DynamicArray<rhi::RayTracingHitGroupDefinition>& hitGroups)
{
	for (const rhi::RayTracingHitGroupDefinition& hitGroup : hitGroups)
	{
		if (hitGroup.closestHitModule.IsValid())
		{
			stageInfos.emplace_back(helpers::BuildPipelineShaderStageInfo(hitGroup.closestHitModule));
		}

		if (hitGroup.anyHitModule.IsValid())
		{
			stageInfos.emplace_back(helpers::BuildPipelineShaderStageInfo(hitGroup.anyHitModule));
		}

		if (hitGroup.intersectionModule.IsValid())
		{
			stageInfos.emplace_back(helpers::BuildPipelineShaderStageInfo(hitGroup.intersectionModule));
		}
	}
}

static VkRayTracingShaderGroupCreateInfoKHR CreateGeneralShaderGroup(Uint32 generalShaderIdx)
{
	VkRayTracingShaderGroupCreateInfoKHR group{ VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR };
	group.type					= VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
	group.generalShader			= generalShaderIdx;
	group.closestHitShader		= VK_SHADER_UNUSED_KHR;
	group.anyHitShader			= VK_SHADER_UNUSED_KHR;
	group.intersectionShader	= VK_SHADER_UNUSED_KHR;

	return group;
}

static VkPipeline BuildRayTracingPipeline(const RayTracingPipelineBuildDefinition& pipelineBuildDef)
{
	SPT_PROFILER_FUNCTION();

	const rhi::RayTracingPipelineDefinition& pipelineDef	= pipelineBuildDef.pipelineDefinition;
	const rhi::RayTracingShadersDefinition& shadersDef		= pipelineBuildDef.shadersDef;

	SPT_CHECK(shadersDef.rayGenerationModule.IsValid());
	
	// We need to add 1 because of the ray generation shader
	const SizeType shadersNum = shadersDef.GetHitShadersNum() + shadersDef.missModules.size() + 1;

	lib::DynamicArray<VkPipelineShaderStageCreateInfo> shaderStages;
	shaderStages.reserve(shadersNum);
	shaderStages.emplace_back(helpers::BuildPipelineShaderStageInfo(shadersDef.rayGenerationModule));
	AppendShaderStageInfos(shaderStages, shadersDef.hitGroups);
	AppendShaderStageInfos(shaderStages, shadersDef.missModules);

	Uint32 shaderIdx = 0;

	lib::DynamicArray<VkRayTracingShaderGroupCreateInfoKHR>	shaderGroups;
	shaderGroups.reserve(shadersNum);

	// Ray generation shader group
	shaderGroups.emplace_back(CreateGeneralShaderGroup(shaderIdx++));

	// Hit shader groups
	std::generate_n(std::back_inserter(shaderGroups), shadersDef.hitGroups.size(),
					[&shaderIdx, currentHitGroupIdx = 0u, &shadersDef]() mutable
					{
						const rhi::RayTracingHitGroupDefinition& hitGroup = shadersDef.hitGroups[currentHitGroupIdx++];

						VkRayTracingShaderGroupCreateInfoKHR group{ VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR };
						group.type					= VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
						group.generalShader			= VK_SHADER_UNUSED_KHR;
						group.closestHitShader		= hitGroup.closestHitModule.IsValid()	? shaderIdx++ : VK_SHADER_UNUSED_KHR;
						group.anyHitShader			= hitGroup.anyHitModule.IsValid()		? shaderIdx++ : VK_SHADER_UNUSED_KHR;
						group.intersectionShader	= hitGroup.intersectionModule.IsValid()	? shaderIdx++ : VK_SHADER_UNUSED_KHR;
	
						return group;
					});

	// Miss shader groups
	std::generate_n(std::back_inserter(shaderGroups), shadersDef.missModules.size(), [ &shaderIdx ] { return CreateGeneralShaderGroup(shaderIdx++); });

	VkRayTracingPipelineCreateInfoKHR pipelineInfo{ VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR };
	pipelineInfo.stageCount						= static_cast<Uint32>(shaderStages.size());
	pipelineInfo.pStages						= shaderStages.data();
	pipelineInfo.groupCount						= static_cast<Uint32>(shaderGroups.size());
	pipelineInfo.pGroups						= shaderGroups.data();
	pipelineInfo.maxPipelineRayRecursionDepth	= pipelineDef.maxRayRecursionDepth;

	VkPipelineCreateFlags2CreateInfo pipelineFlags2{ VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO };
	pipelineFlags2.flags = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT | VK_PIPELINE_CREATE_2_CAPTURE_STATISTICS_BIT_KHR;

	VulkanStructsLinkedList piplineInfoLinkedList(pipelineInfo);
	piplineInfoLinkedList.Append(pipelineFlags2);

	const VkPipelineCache pipelineCache = VK_NULL_HANDLE;

	VkPipeline pipelineHandle = VK_NULL_HANDLE;

	SPT_VK_CHECK(vkCreateRayTracingPipelinesKHR(VulkanRHI::GetDeviceHandle(), VK_NULL_HANDLE, pipelineCache, 1, &pipelineInfo, VulkanRHI::GetAllocationCallbacks(), &pipelineHandle));
	
	return pipelineHandle;
}

} // ray_tracing

void LogPipelineStatistics(const RHIPipeline& pipeline)
{
	SPT_LOG_INFO(RHIPipeline, "Pipeline {} statistics:", pipeline.GetName().GetData());

	for (const rhi::PipelineStatistic& statistic : pipeline.GetPipelineStatistics().statistics)
	{
		const lib::String statValue = std::visit([](const auto& value) -> lib::String { return std::to_string(value); }, statistic.value);
		SPT_LOG_INFO(RHIPipeline, "    {} - {}", statistic.name.data(), statValue.data());
	}
}

} // helpers

//////////////////////////////////////////////////////////////////////////////////////////////////
// RHIPipelineReleaseTicket ======================================================================

void RHIPipelineReleaseTicket::ExecuteReleaseRHI()
{
	if (handle.IsValid())
	{
		helpers::ReleasePipelineResource(handle.GetValue());
		handle.Reset();
	}
}

//////////////////////////////////////////////////////////////////////////////////////////////////
// RHIPipeline ===================================================================================

RHIPipeline::RHIPipeline()
	: m_handle(VK_NULL_HANDLE)
	, m_pipelineType(rhi::EPipelineType::None)
{ }

void RHIPipeline::InitializeRHI(const rhi::GraphicsPipelineShadersDefinition& shaderStagesDef, const rhi::GraphicsPipelineDefinition& pipelineDefinition)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(!IsValid());

	InitializeGraphicsPipeline(shaderStagesDef, pipelineDefinition);
}

void RHIPipeline::InitializeRHI(const rhi::RHIShaderModule& computeShaderModule)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(!IsValid());

	InitializeComputePipeline(computeShaderModule);
}

void RHIPipeline::InitializeRHI(const rhi::RayTracingShadersDefinition& shadersDef, const rhi::RayTracingPipelineDefinition& pipelineDef)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(!IsValid());

	InitializeRayTracingPipeline(shadersDef, pipelineDef);
}

void RHIPipeline::ReleaseRHI()
{
	RHIPipelineReleaseTicket releaseTicket = DeferredReleaseRHI();
	releaseTicket.ExecuteReleaseRHI();
}

RHIPipelineReleaseTicket RHIPipeline::DeferredReleaseRHI()
{
	SPT_CHECK(IsValid());

	RHIPipelineReleaseTicket releaseTicket;
	releaseTicket.handle = m_handle;

#if SPT_RHI_DEBUG
	releaseTicket.name = GetName();
#endif // SPT_RHI_DEBUG

	m_debugName.Reset(reinterpret_cast<Uint64>(m_handle), VK_OBJECT_TYPE_PIPELINE);
	m_handle = VK_NULL_HANDLE;
	m_pipelineType = rhi::EPipelineType::None;

	SPT_CHECK(!IsValid());

	return releaseTicket;
}

Bool RHIPipeline::IsValid() const
{
	return m_handle != VK_NULL_HANDLE;
}

rhi::EPipelineType RHIPipeline::GetPipelineType() const
{
	return m_pipelineType;
}

rhi::PipelineStatistics RHIPipeline::GetPipelineStatistics() const
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(IsValid());

	TCX_SCRATCH_SCOPE();

	VkPipelineInfoKHR pipelineInfo{ VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR };
	pipelineInfo.pipeline = GetHandle();

	Uint32 executablesNum = 0;
	vkGetPipelineExecutablePropertiesKHR(VulkanRHI::GetDeviceHandle(), &pipelineInfo, &executablesNum, nullptr);

	const lib::Span<VkPipelineExecutablePropertiesKHR> executables = tcx::Scratch().AllocateSpanUninitialized<VkPipelineExecutablePropertiesKHR>(executablesNum);
	std::fill(executables.begin(), executables.end(), VkPipelineExecutablePropertiesKHR{ VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR });
	vkGetPipelineExecutablePropertiesKHR(VulkanRHI::GetDeviceHandle(), &pipelineInfo, &executablesNum, executables.data());

	rhi::PipelineStatistics outStats;

	const auto getStatisticValue = [](const VkPipelineExecutableStatisticKHR& statistic) -> rhi::PipelineStatisticValue
	{
		switch (statistic.format)
		{
		case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR:
			return rhi::PipelineStatisticValue{ static_cast<Bool>(statistic.value.b32) };
		case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR:
			return rhi::PipelineStatisticValue{ statistic.value.i64 };
		case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR:
			return rhi::PipelineStatisticValue{ statistic.value.u64 };
		case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR:
			return rhi::PipelineStatisticValue{ statistic.value.f64 };
		default:
			SPT_CHECK_NO_ENTRY();
			return rhi::PipelineStatisticValue{};
		}
	};

	for (Uint32 executableIdx = 0u; executableIdx < executablesNum; ++executableIdx)
	{
		VkPipelineExecutableInfoKHR pipelineExecutableInfo{ VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR };
		pipelineExecutableInfo.pipeline        = GetHandle();
		pipelineExecutableInfo.executableIndex = executableIdx;

		Uint32 statisticsNum = 0;
		vkGetPipelineExecutableStatisticsKHR(VulkanRHI::GetDeviceHandle(), &pipelineExecutableInfo, &statisticsNum, nullptr);

		const lib::Span<VkPipelineExecutableStatisticKHR> statistics = tcx::Scratch().AllocateSpanUninitialized<VkPipelineExecutableStatisticKHR>(statisticsNum);
		std::fill(statistics.begin(), statistics.end(), VkPipelineExecutableStatisticKHR{ VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR });
		vkGetPipelineExecutableStatisticsKHR(VulkanRHI::GetDeviceHandle(), &pipelineExecutableInfo, &statisticsNum, statistics.data());

		// Single executable pipelines (compute) keep plain names. Multi-stage pipelines prefix them with the executable (stage) name
		const lib::String namePrefix = executablesNum > 1u ? lib::String(executables[executableIdx].name) + " " : lib::String();

		for (const VkPipelineExecutableStatisticKHR& statistic : statistics)
		{
			rhi::PipelineStatistic newStat;
			newStat.name        = namePrefix + statistic.name;
			newStat.description = statistic.description;
			newStat.value       = getStatisticValue(statistic);

			outStats.statistics.emplace_back(newStat);
		}
	}

	return outStats;
}

void RHIPipeline::SetName(const lib::HashedString& name)
{
	SPT_CHECK(IsValid());

	m_debugName.Set(name, reinterpret_cast<Uint64>(m_handle), VK_OBJECT_TYPE_PIPELINE);

#if RHI_DEBUG_PIPELINE_INFO
	if (IsValid() && (m_pipelineType == rhi::EPipelineType::Graphics || m_pipelineType == rhi::EPipelineType::Compute))
	{
		helpers::LogPipelineStatistics(*this);
	}
#endif // RHI_DEBUG_PIPELINE_INFO
}

const lib::HashedString& RHIPipeline::GetName() const
{
	return m_debugName.Get();
}

VkPipeline RHIPipeline::GetHandle() const
{
	return m_handle;
}

void RHIPipeline::InitializeGraphicsPipeline(const rhi::GraphicsPipelineShadersDefinition& shaderStagesDef, const rhi::GraphicsPipelineDefinition& pipelineDefinition)
{
	SPT_PROFILER_FUNCTION();

	const helpers::gfx::GraphicsPipelineBuildDefinition pipelineBuildDefinition(shaderStagesDef, pipelineDefinition);
	m_handle = helpers::gfx::BuildGraphicsPipeline(pipelineBuildDefinition);

	m_pipelineType = rhi::EPipelineType::Graphics;
}

void RHIPipeline::InitializeComputePipeline(const rhi::RHIShaderModule& computeShaderModule)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(computeShaderModule.IsValid());

	const helpers::compute::ComputePipelineBuildDefinition pipelineBuildDefinition(computeShaderModule);
	m_handle = helpers::compute::BuildComputePipeline(pipelineBuildDefinition);

	m_pipelineType = rhi::EPipelineType::Compute;
}

void RHIPipeline::InitializeRayTracingPipeline(const rhi::RayTracingShadersDefinition& shadersDef, const rhi::RayTracingPipelineDefinition& pipelineDef)
{
	SPT_PROFILER_FUNCTION();

	const helpers::ray_tracing::RayTracingPipelineBuildDefinition pipelineBuildDefinition(shadersDef, pipelineDef);
	m_handle = helpers::ray_tracing::BuildRayTracingPipeline(pipelineBuildDefinition);

	m_pipelineType = rhi::EPipelineType::RayTracing;
}

} // spt::vulkan
