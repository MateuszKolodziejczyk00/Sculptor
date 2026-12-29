#include "SculptorDLSSVulkan.h"
#include "RHIBridge/RHIImpl.h"
#include "RHICore/RHIPlugin.h"
#include "Engine.h"
#include "Utility/String/StringUtils.h"

#include "RHI/Vulkan/Device/LogicalDevice.h"
#include "RHI/Vulkan/VulkanRHIUtils.h"

#include "CommandsRecorder/CommandRecorder.h"
#include "Types/CommandBuffer.h"

#include "ResourcesManager.h"
#include "GPUApi.h"
#include "Types/DescriptorHeap.h"
#include "Descriptors/DescriptorManager.h"

#include "RenderGraphBuilder.h"
#include "RGNodeParametersStruct.h"

#include "nvsdk_ngx_vk.h"
#include "nvsdk_ngx_helpers_vk.h"
#include "nvsdk_ngx_helpers_dlssd_vk.h"


SPT_DEFINE_LOG_CATEGORY(DLSS, true);


namespace spt::dlss
{

namespace constants
{
// ID from example app
constexpr Uint64 dlssApplicationID = 231313132u;
} // constants

namespace priv
{


NVSDK_NGX_PerfQuality_Value ToNGXQuality(EDLSSQuality quality)
{
	switch (quality)
	{
	case EDLSSQuality::Low:    return NVSDK_NGX_PerfQuality_Value_MaxPerf;
	case EDLSSQuality::Medium: return NVSDK_NGX_PerfQuality_Value_Balanced;
	case EDLSSQuality::Ultra:  return NVSDK_NGX_PerfQuality_Value_MaxQuality;
	case EDLSSQuality::DLAA:   return NVSDK_NGX_PerfQuality_Value_DLAA;
	default:
		SPT_CHECK_NO_ENTRY();
	}

	return NVSDK_NGX_PerfQuality_Value_MaxQuality;
}


NVSDK_NGX_DLSS_Feature_Flags ToNGXFlags(EDLSSFlags flags)
{
	NVSDK_NGX_DLSS_Feature_Flags ngxFlags = NVSDK_NGX_DLSS_Feature_Flags_None;

	if (lib::HasAnyFlag(flags, EDLSSFlags::HDR))
	{
		lib::AddFlags(ngxFlags, NVSDK_NGX_DLSS_Feature_Flags_IsHDR);
	}

	if (lib::HasAnyFlag(flags, EDLSSFlags::ReversedDepth))
	{
		lib::AddFlags(ngxFlags, NVSDK_NGX_DLSS_Feature_Flags_DepthInverted);
	}

	if (lib::HasAnyFlag(flags, EDLSSFlags::MotionLowRes))
	{
		lib::AddFlags(ngxFlags, NVSDK_NGX_DLSS_Feature_Flags_MVLowRes);
	}

	return ngxFlags;
}


class DLSSRHIPlugin : public rhi::RHIPlugin
{
protected:

	using Super = rhi::RHIPlugin;

public:

	// Begin rhi::RHIExtensionsProvider overrides
	virtual void CollectExtensions(rhi::ExtensionsCollector& collector) const override;
	// End rhi::RHIExtensionsProvider overrides
};


void DLSSRHIPlugin::CollectExtensions(rhi::ExtensionsCollector& collector) const
{
	Super::CollectExtensions(collector);

	const char** deviceExtensions = nullptr;
	unsigned int deviceExtensionsCount = 0;

	const char** instanceExtensions = nullptr;
	unsigned int instanceExtensionsCount = 0;

	NVSDK_NGX_VULKAN_RequiredExtensions(OUT &instanceExtensionsCount, OUT &instanceExtensions, OUT &deviceExtensionsCount, OUT &deviceExtensions);

	for (unsigned int i = 0; i < instanceExtensionsCount; ++i)
	{
		collector.AddRHIExtension(lib::StringView(instanceExtensions[i]));
	}

	for (unsigned int i = 0; i < deviceExtensionsCount; ++i)
	{
		collector.AddDeviceExtension(lib::StringView(deviceExtensions[i]));
	}
}

DLSSRHIPlugin g_dlssRHIPlugin;

} // priv


namespace ngx
{

// TEST: With VK_EXT_descriptor_heap bound, NGX kernels read our resource heap using NVX image view handles as indices.
// We intercept NGX Vulkan calls and write descriptors into our heap at those indices.
// Relies on DescriptorManager allocating texture descriptors from the top of the heap, while driver NVX indices stay low.
// Note: hooks live in the module that initialized NGX, so this won't survive hot reload of that module
namespace hooks
{

// Engine samplers occupy sampler descriptors [0, N) (see GPUApi InitializeSamplerDescriptors)
constexpr Uint32 engineSamplerDescriptorsNum = 8u;

// Stored in NGXInstance (engine singleton), as hooks are called from module that initialized NGX, which may be different than the one evaluating DLSS
struct State
{
	lib::Lock lock;
	lib::HashMap<VkImageView, VkImageViewCreateInfo> ngxViews;
	lib::HashMap<VkSampler, VkSamplerCreateInfo>     ngxSamplers;
	lib::Span<const rhi::RHITextureView* const> evaluatedViews;
};

State& GetState();


struct EvaluatedViewsScope
{
	explicit EvaluatedViewsScope(lib::Span<const rhi::RHITextureView* const> views)
	{
		const lib::LockGuard guard(GetState().lock);
		GetState().evaluatedViews = views;
	}

	~EvaluatedViewsScope()
	{
		const lib::LockGuard guard(GetState().lock);
		GetState().evaluatedViews = {};
	}
};


void WriteDescriptorForHandle(VkDevice device, const VkImageViewHandleInfoNVX& info, Uint64 handle)
{
	const Bool isStorage = info.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
	SPT_CHECK(isStorage || info.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || info.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);

	Uint64 textureHandle = handle;

	// Driver encodes sampler only for combined image samplers (sampler passed with other types is ignored)
	if (info.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
	{
		// Assumed layout of combined handle: texture index in low 20 bits, sampler index above. Validated against handle queried without sampler
		VkImageViewHandleInfoNVX textureInfo = info;
		textureInfo.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		textureInfo.sampler        = VK_NULL_HANDLE;
		textureHandle = vkGetImageViewHandleNVX(device, &textureInfo);

		SPT_CHECK_MSG((handle & 0xFFFFFu) == textureHandle, "Unexpected NVX combined handle layout: 0x{:x} (texture handle 0x{:x})", handle, textureHandle);

		const Uint64 samplerIdx = handle >> 20u;
		const rhi::RHIDescriptorHeap& samplerHeap = rdr::GPUApi::GetSamplerDescriptorHeap().GetRHI();
		SPT_CHECK_MSG(samplerIdx >= engineSamplerDescriptorsNum && samplerIdx < samplerHeap.GetSamplerDescriptorsNum(),
					  "NVX sampler index {} overlaps engine samplers or is outside of sampler heap ({} descriptors)", samplerIdx, samplerHeap.GetSamplerDescriptorsNum());

		const lib::LockGuard guard(GetState().lock);

		const auto samplerIt = GetState().ngxSamplers.find(info.sampler);
		SPT_CHECK_MSG(samplerIt != GetState().ngxSamplers.end(), "NVX handle requested for unknown sampler");

		const lib::Span<Byte> samplerDst = samplerHeap.GetSamplerDescriptorData(static_cast<Uint32>(samplerIdx));

		VkHostAddressRangeEXT samplerAddressRange;
		samplerAddressRange.address = samplerDst.data();
		samplerAddressRange.size    = samplerDst.size();

		vkWriteSamplerDescriptorsEXT(device, 1u, &samplerIt->second, &samplerAddressRange);
	}

	// Texture descriptors occupy first half of resource heap
	const rhi::RHIDescriptorHeap& resourceHeap = rdr::GPUApi::GetResourceDescriptorHeap().GetRHI();
	SPT_CHECK_MSG(textureHandle < resourceHeap.GetTextureDescriptorsNum() / 2u, "NVX handle {} is outside of texture descriptors range", textureHandle);
	SPT_CHECK_MSG(!rdr::GPUApi::GetDescriptorManager().GetTextureView(rdr::ResourceDescriptorIdx(static_cast<Uint32>(textureHandle))),
				  "NVX handle {} overlaps engine texture descriptor", textureHandle);

	const lib::Span<Byte> dst = resourceHeap.GetTextureDescriptorData(static_cast<Uint32>(textureHandle));

	const lib::LockGuard guard(GetState().lock);


	static Bool loggedOnce = false;
	if (!loggedOnce)
	{
		loggedOnce = true;
		SPT_LOG_INFO(DLSS, "NGX NVX handle interception active ({} tracked NGX views)", GetState().ngxViews.size());
	}

	if (const auto it = GetState().ngxViews.find(info.imageView); it != GetState().ngxViews.end())
	{
		VkImageDescriptorInfoEXT imageDescriptorInfo{ VK_STRUCTURE_TYPE_IMAGE_DESCRIPTOR_INFO_EXT };
		imageDescriptorInfo.pView  = &it->second;
		imageDescriptorInfo.layout = VK_IMAGE_LAYOUT_GENERAL;

		VkResourceDescriptorInfoEXT descriptorInfo{ VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT };
		descriptorInfo.type        = isStorage ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		descriptorInfo.data.pImage = &imageDescriptorInfo;

		VkHostAddressRangeEXT hostAddressRange;
		hostAddressRange.address = dst.data();
		hostAddressRange.size    = dst.size();

		vkWriteResourceDescriptorsEXT(device, 1u, &descriptorInfo, &hostAddressRange);
		return;
	}

	for (const rhi::RHITextureView* view : GetState().evaluatedViews)
	{
		if (view->GetHandle() == info.imageView)
		{
			isStorage ? view->CopyUAVDescriptor(dst) : view->CopySRVDescriptor(dst);
			return;
		}
	}

	SPT_CHECK_NO_ENTRY_MSG("NVX handle requested for unknown image view 0x{:x} (type {}, sampler 0x{:x}, handle 0x{:x}, evaluated views {})",
						   reinterpret_cast<Uint64>(info.imageView), static_cast<Int32>(info.descriptorType), reinterpret_cast<Uint64>(info.sampler), handle, GetState().evaluatedViews.size());
}


VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice device, const VkImageViewCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkImageView* pView)
{
	const VkResult result = vkCreateImageView(device, pCreateInfo, pAllocator, pView);

	if (result == VK_SUCCESS)
	{
		VkImageViewCreateInfo createInfo = *pCreateInfo;
		createInfo.pNext = nullptr;

		const lib::LockGuard guard(GetState().lock);
		GetState().ngxViews[*pView] = createInfo;
	}

	return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyImageView(VkDevice device, VkImageView imageView, const VkAllocationCallbacks* pAllocator)
{
	{
		const lib::LockGuard guard(GetState().lock);
		GetState().ngxViews.erase(imageView);
	}

	vkDestroyImageView(device, imageView, pAllocator);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateSampler(VkDevice device, const VkSamplerCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkSampler* pSampler)
{
	const VkResult result = vkCreateSampler(device, pCreateInfo, pAllocator, pSampler);

	if (result == VK_SUCCESS)
	{
		SPT_CHECK_MSG(pCreateInfo->pNext == nullptr, "NGX sampler with pNext chain is not supported");

		const lib::LockGuard guard(GetState().lock);
		GetState().ngxSamplers[*pSampler] = *pCreateInfo;
	}

	return result;
}

VKAPI_ATTR void VKAPI_CALL DestroySampler(VkDevice device, VkSampler sampler, const VkAllocationCallbacks* pAllocator)
{
	{
		const lib::LockGuard guard(GetState().lock);
		GetState().ngxSamplers.erase(sampler);
	}

	vkDestroySampler(device, sampler, pAllocator);
}

VKAPI_ATTR uint32_t VKAPI_CALL GetImageViewHandleNVX(VkDevice device, const VkImageViewHandleInfoNVX* pInfo)
{
	const uint32_t handle = vkGetImageViewHandleNVX(device, pInfo);
	WriteDescriptorForHandle(device, *pInfo, handle);
	return handle;
}

VKAPI_ATTR uint64_t VKAPI_CALL GetImageViewHandle64NVX(VkDevice device, const VkImageViewHandleInfoNVX* pInfo)
{
	const uint64_t handle = vkGetImageViewHandle64NVX(device, pInfo);
	WriteDescriptorForHandle(device, *pInfo, handle);
	return handle;
}

PFN_vkVoidFunction FindHook(const char* name);

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char* name)
{
	const PFN_vkVoidFunction hook = FindHook(name);
	return hook ? hook : vkGetDeviceProcAddr(device, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance, const char* name)
{
	const PFN_vkVoidFunction hook = FindHook(name);
	return hook ? hook : vkGetInstanceProcAddr(instance, name);
}

PFN_vkVoidFunction FindHook(const char* name)
{
	const lib::StringView nameView(name);

	if (nameView == "vkGetDeviceProcAddr")       return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceProcAddr);
	if (nameView == "vkGetInstanceProcAddr")     return reinterpret_cast<PFN_vkVoidFunction>(&GetInstanceProcAddr);
	if (nameView == "vkCreateImageView")         return reinterpret_cast<PFN_vkVoidFunction>(&CreateImageView);
	if (nameView == "vkDestroyImageView")        return reinterpret_cast<PFN_vkVoidFunction>(&DestroyImageView);
	if (nameView == "vkCreateSampler")           return reinterpret_cast<PFN_vkVoidFunction>(&CreateSampler);
	if (nameView == "vkDestroySampler")          return reinterpret_cast<PFN_vkVoidFunction>(&DestroySampler);
	if (nameView == "vkGetImageViewHandleNVX")   return reinterpret_cast<PFN_vkVoidFunction>(&GetImageViewHandleNVX);
	if (nameView == "vkGetImageViewHandle64NVX") return reinterpret_cast<PFN_vkVoidFunction>(&GetImageViewHandle64NVX);

	return nullptr;
}

} // hooks


// NGX functions must be called from the same library instance that initalized it. In our case, renderer is a separate dll, that is hot-reloadable
// so initializing library saves those pointers, so they can be called from any dll
struct API
{
	lib::RawCallable<NVSDK_NGX_Result(NVSDK_NGX_Parameter**)> GetCapabilityParameters;
	lib::RawCallable<NVSDK_NGX_Result(VkCommandBuffer, unsigned int, unsigned int, NVSDK_NGX_Handle**, NVSDK_NGX_Parameter*, NVSDK_NGX_DLSS_Create_Params*)> CreateDLSSFeature;
	lib::RawCallable<NVSDK_NGX_Result(VkDevice, VkCommandBuffer, unsigned int, unsigned int, NVSDK_NGX_Handle**, NVSDK_NGX_Parameter*, NVSDK_NGX_DLSSD_Create_Params*)> CreateDLSSRRFeature;
	lib::RawCallable<NVSDK_NGX_Result(VkCommandBuffer, NVSDK_NGX_Handle*, NVSDK_NGX_Parameter*, NVSDK_NGX_VK_DLSS_Eval_Params*)> EvaluateDLSS;
	lib::RawCallable<NVSDK_NGX_Result(VkCommandBuffer, NVSDK_NGX_Handle*, NVSDK_NGX_Parameter*, NVSDK_NGX_VK_DLSSD_Eval_Params*)> EvaluateDLSSRR;
	lib::RawCallable<NVSDK_NGX_Result(NVSDK_NGX_Handle*)> ReleaseDLSSFeature;
	lib::RawCallable<void(NVSDK_NGX_Parameter*, const char*, unsigned int)> ParameterSetUInt;
	lib::RawCallable<NVSDK_NGX_Result(NVSDK_NGX_Parameter* InParameters)> DestroyNGXParameters;
	lib::RawCallable<NVSDK_NGX_Result()> Shutdown;
};


class NGXInstance
{
public:

	static NGXInstance& GetInstance()
	{
		static engn::TEngineSingleton<NGXInstance> instance;
		return instance.Get();
	}

	static const API& GetAPI()
	{
		return GetInstance().m_api;
	}

	NGXInstance() = default;

	Bool TryInitialize()
	{
		if (!IsInitialized())
		{
			return Initialize();
		}

		return true;
	}

	Bool IsInitialized() const
	{
		return m_isInitialized;
	}

	hooks::State& GetHooksState()
	{
		return m_hooksState;
	}

private:

	Bool Initialize();
	void Uninitialize();

	API m_api;

	hooks::State m_hooksState;

	Bool m_isInitialized = false;
};


hooks::State& hooks::GetState()
{
	return NGXInstance::GetInstance().GetHooksState();
}

Bool NGXInstance::Initialize()
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(!m_isInitialized);

	const lib::WString dlssDataPathW = engn::GetEngine().GetPaths().executableDirectory.wstring();

	const auto callback = [](const char* message, NVSDK_NGX_Logging_Level loggingLevel, NVSDK_NGX_Feature sourceComponent)
	{
		SPT_LOG_INFO(DLSS, message);
	};

	NVSDK_NGX_FeatureCommonInfo featureInfo{};
	featureInfo.LoggingInfo.LoggingCallback     = callback;
	featureInfo.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;
	const NVSDK_NGX_Result initResult = NVSDK_NGX_VULKAN_Init(constants::dlssApplicationID, dlssDataPathW.c_str(), rhi::RHI::GetInstanceHandle(), rhi::RHI::GetPhysicalDeviceHandle(), rhi::RHI::GetDeviceHandle(), &hooks::GetInstanceProcAddr, &hooks::GetDeviceProcAddr, &featureInfo, NVSDK_NGX_Version_API);

	if (initResult != NVSDK_NGX_Result_Success)
	{
		SPT_LOG_ERROR(DLSS, "Failed to initialize NGX. Reason: {}", lib::StringUtils::ToMultibyteString(GetNGXResultAsString(initResult)));
		return false;
	}

	m_isInitialized = true;

	m_api.GetCapabilityParameters = NVSDK_NGX_VULKAN_GetCapabilityParameters;
	m_api.CreateDLSSFeature       = NGX_VULKAN_CREATE_DLSS_EXT;
	m_api.CreateDLSSRRFeature     = NGX_VULKAN_CREATE_DLSSD_EXT1;
	m_api.EvaluateDLSS            = NGX_VULKAN_EVALUATE_DLSS_EXT;
	m_api.EvaluateDLSSRR          = NGX_VULKAN_EVALUATE_DLSSD_EXT;
	m_api.ReleaseDLSSFeature      = NVSDK_NGX_VULKAN_ReleaseFeature;
	m_api.ParameterSetUInt        = NVSDK_NGX_Parameter_SetUI;
	m_api.DestroyNGXParameters    = NVSDK_NGX_VULKAN_DestroyParameters;
	m_api.Shutdown                = NVSDK_NGX_VULKAN_Shutdown;

	rdr::GPUApi::GetOnRendererCleanupDelegate().AddLambda(
		[this]()
		{
			Uninitialize();
		});

	SPT_CHECK(IsInitialized());
	return true;
}

void NGXInstance::Uninitialize()
{
	SPT_PROFILER_FUNCTION();

	m_api.Shutdown();
}

} // ngx


namespace priv
{

BEGIN_RG_NODE_PARAMETERS_STRUCT(DLSSRenderNodeParams)
	RG_TEXTURE_VIEW(input,    rg::ERGTextureAccess::ShaderRead,  rhi::EPipelineStage::ComputeShader)
	RG_TEXTURE_VIEW(output,   rg::ERGTextureAccess::ShaderWrite, rhi::EPipelineStage::ComputeShader)
	RG_TEXTURE_VIEW(depth,    rg::ERGTextureAccess::ShaderRead,  rhi::EPipelineStage::ComputeShader)
	RG_TEXTURE_VIEW(motion,   rg::ERGTextureAccess::ShaderRead,  rhi::EPipelineStage::ComputeShader)
	RG_TEXTURE_VIEW(exposure, rg::ERGTextureAccess::ShaderRead,  rhi::EPipelineStage::ComputeShader)
END_RG_NODE_PARAMETERS_STRUCT();


BEGIN_RG_NODE_PARAMETERS_STRUCT(DLSSRayReconstructionParams)
	RG_TEXTURE_VIEW(diffuseAlbedo,       rg::ERGTextureAccess::ShaderRead, rhi::EPipelineStage::ComputeShader)
	RG_TEXTURE_VIEW(specularAlbedo,      rg::ERGTextureAccess::ShaderRead, rhi::EPipelineStage::ComputeShader)
	RG_TEXTURE_VIEW(normals,             rg::ERGTextureAccess::ShaderRead, rhi::EPipelineStage::ComputeShader)
	RG_TEXTURE_VIEW(roughness,           rg::ERGTextureAccess::ShaderRead, rhi::EPipelineStage::ComputeShader)
	RG_TEXTURE_VIEW(specularHitDistance, rg::ERGTextureAccess::ShaderRead, rhi::EPipelineStage::ComputeShader)
END_RG_NODE_PARAMETERS_STRUCT()


NVSDK_NGX_Resource_VK CreateNGXTexture(const rhi::RHITextureView& rhiView)
{
	SPT_CHECK(rhiView.IsValid());

	const rhi::RHITexture* rhiTexture = rhiView.GetTexture();
	SPT_CHECK(!!rhiTexture);
	SPT_CHECK(rhiTexture->IsValid());

	const rhi::TextureSubresourceRange& subresourceRange = rhiView.GetSubresourceRange();

	NVSDK_NGX_Resource_VK resource;
	resource.Type = NVSDK_NGX_RESOURCE_VK_TYPE_VK_IMAGEVIEW;
	resource.Resource.ImageViewInfo.ImageView                       = rhiView.GetHandle();
	resource.Resource.ImageViewInfo.Image                           = rhiTexture->GetHandle();
	resource.Resource.ImageViewInfo.SubresourceRange.aspectMask     = rhi::RHIToVulkan::GetAspectFlags(subresourceRange.aspect);
	resource.Resource.ImageViewInfo.SubresourceRange.baseMipLevel   = subresourceRange.baseMipLevel;
	resource.Resource.ImageViewInfo.SubresourceRange.levelCount     = subresourceRange.mipLevelsNum;
	resource.Resource.ImageViewInfo.SubresourceRange.baseArrayLayer = subresourceRange.baseArrayLayer;
	resource.Resource.ImageViewInfo.SubresourceRange.layerCount     = subresourceRange.arrayLayersNum;
	resource.Resource.ImageViewInfo.Format                          = rhi::RHITexture::GetVulkanFormat(rhiTexture->GetFormat());
	resource.Resource.ImageViewInfo.Width                           = rhiTexture->GetResolution().x();
	resource.Resource.ImageViewInfo.Height                          = rhiTexture->GetResolution().y();
	resource.ReadWrite                                              = lib::HasAnyFlag(rhiTexture->GetDefinition().usage, rhi::ETextureUsage::StorageTexture);

	return resource;
}


void EvaluateDLSS(rdr::CommandRecorder& commandRecorder, const DLSSRenderingParams& renderingParams, const DLSSParams& dlssParams, NVSDK_NGX_Handle& dlssHandle, NVSDK_NGX_Parameter& ngxParams)
{
	NVSDK_NGX_Resource_VK depthResource    = CreateNGXTexture(renderingParams.depth->GetRHI());
	NVSDK_NGX_Resource_VK motionResource   = CreateNGXTexture(renderingParams.motion->GetRHI());
	NVSDK_NGX_Resource_VK exposureResource = CreateNGXTexture(renderingParams.exposure->GetRHI());
	NVSDK_NGX_Resource_VK inputResouce     = CreateNGXTexture(renderingParams.inputColor->GetRHI());
	NVSDK_NGX_Resource_VK outputResouce    = CreateNGXTexture(renderingParams.outputColor->GetRHI());

	const Real32 resolutionX = static_cast<Real32>(dlssParams.inputResolution.x());
	const Real32 resolutionY = static_cast<Real32>(dlssParams.inputResolution.y());

	NVSDK_NGX_VK_DLSS_Eval_Params dlssEvalParams{};
	dlssEvalParams.pInDepth                         = &depthResource;
	dlssEvalParams.pInMotionVectors                 = &motionResource;
	dlssEvalParams.InJitterOffsetX                  = renderingParams.jitter.x() * resolutionX;
	dlssEvalParams.InJitterOffsetY                  = renderingParams.jitter.y() * resolutionY;
	dlssEvalParams.InReset                          = renderingParams.resetAccumulation ? 1 : 0;
	dlssEvalParams.InMVScaleX                       = -resolutionX;
	dlssEvalParams.InMVScaleY                       = -resolutionY;
	dlssEvalParams.pInExposureTexture               = &exposureResource;
	dlssEvalParams.InRenderSubrectDimensions.Width  = dlssParams.inputResolution.x();
	dlssEvalParams.InRenderSubrectDimensions.Height = dlssParams.inputResolution.y();

	dlssEvalParams.Feature.InSharpness = renderingParams.sharpness;
	dlssEvalParams.Feature.pInColor    = &inputResouce;
	dlssEvalParams.Feature.pInOutput   = &outputResouce;

	const rhi::RHITextureView* evaluatedViews[] =
	{
		&renderingParams.depth->GetRHI(), &renderingParams.motion->GetRHI(), &renderingParams.exposure->GetRHI(), &renderingParams.inputColor->GetRHI(), &renderingParams.outputColor->GetRHI()
	};
	const ngx::hooks::EvaluatedViewsScope evaluatedViewsScope(evaluatedViews);

	const rhi::RHICommandBuffer& rhiCmdBuffer = commandRecorder.GetCommandBuffer()->GetRHI();

	const ngx::API& ngxAPI = ngx::NGXInstance::GetAPI();

	const NVSDK_NGX_Result result = ngxAPI.EvaluateDLSS(rhiCmdBuffer.GetHandle(), &dlssHandle, &ngxParams, &dlssEvalParams);

	if (result != NVSDK_NGX_Result_Success)
	{
		SPT_LOG_ERROR(DLSS, "Failed to evaluate DLSS. Reason: {}", lib::StringUtils::ToMultibyteString(GetNGXResultAsString(result)));
	}
}


void EvaluateDLSSRR(rdr::CommandRecorder& commandRecorder, const DLSSRenderingParams& renderingParams, const DLSSRayReconstructionParams& rayReconstructionParams, const DLSSParams& dlssParams, NVSDK_NGX_Handle& dlssHandle, NVSDK_NGX_Parameter& ngxParams)
{
	NVSDK_NGX_Resource_VK depthResource    = CreateNGXTexture(renderingParams.depth->GetRHI());
	NVSDK_NGX_Resource_VK motionResource   = CreateNGXTexture(renderingParams.motion->GetRHI());
	NVSDK_NGX_Resource_VK exposureResource = CreateNGXTexture(renderingParams.exposure->GetRHI());
	NVSDK_NGX_Resource_VK inputResouce     = CreateNGXTexture(renderingParams.inputColor->GetRHI());
	NVSDK_NGX_Resource_VK outputResouce    = CreateNGXTexture(renderingParams.outputColor->GetRHI());

	NVSDK_NGX_Resource_VK diffuseAlbedoResource       = CreateNGXTexture(rayReconstructionParams.diffuseAlbedo->GetRHI());
	NVSDK_NGX_Resource_VK specularAlbedoResource      = CreateNGXTexture(rayReconstructionParams.specularAlbedo->GetRHI());
	NVSDK_NGX_Resource_VK normalsResource             = CreateNGXTexture(rayReconstructionParams.normals->GetRHI());
	NVSDK_NGX_Resource_VK roughnessResource           = CreateNGXTexture(rayReconstructionParams.roughness->GetRHI());
	NVSDK_NGX_Resource_VK specularHitDistanceResource = CreateNGXTexture(rayReconstructionParams.specularHitDistance->GetRHI());

	const Real32 resolutionX = static_cast<Real32>(dlssParams.inputResolution.x());
	const Real32 resolutionY = static_cast<Real32>(dlssParams.inputResolution.y());

	math::Matrix4f worldToView = renderingParams.rayReconstructionParams->worldToView;
	math::Matrix4f viewToClip = renderingParams.rayReconstructionParams->viewToClip;

	NVSDK_NGX_VK_DLSSD_Eval_Params dlssEvalParams{};
	dlssEvalParams.pInDepth                         = &depthResource;
	dlssEvalParams.pInMotionVectors                 = &motionResource;
	dlssEvalParams.InJitterOffsetX                  = renderingParams.jitter.x() * resolutionX;
	dlssEvalParams.InJitterOffsetY                  = renderingParams.jitter.y() * resolutionY;
	dlssEvalParams.InReset                          = renderingParams.resetAccumulation ? 1 : 0;
	dlssEvalParams.InMVScaleX                       = -resolutionX;
	dlssEvalParams.InMVScaleY                       = -resolutionY;
	dlssEvalParams.pInExposureTexture               = &exposureResource;
	dlssEvalParams.InRenderSubrectDimensions.Width  = dlssParams.inputResolution.x();
	dlssEvalParams.InRenderSubrectDimensions.Height = dlssParams.inputResolution.y();

	dlssEvalParams.pInWorldToViewMatrix = worldToView.data();
	dlssEvalParams.pInViewToClipMatrix  = viewToClip.data();

	dlssEvalParams.pInDiffuseAlbedo       = &diffuseAlbedoResource;
	dlssEvalParams.pInSpecularAlbedo      = &specularAlbedoResource;
	dlssEvalParams.pInNormals             = &normalsResource;
	dlssEvalParams.pInRoughness           = &roughnessResource;
	dlssEvalParams.pInSpecularHitDistance = &specularHitDistanceResource;

	dlssEvalParams.pInColor  = &inputResouce;
	dlssEvalParams.pInOutput = &outputResouce;

	const rhi::RHITextureView* evaluatedViews[] =
	{
		&renderingParams.depth->GetRHI(), &renderingParams.motion->GetRHI(), &renderingParams.exposure->GetRHI(), &renderingParams.inputColor->GetRHI(), &renderingParams.outputColor->GetRHI(),
		&rayReconstructionParams.diffuseAlbedo->GetRHI(), &rayReconstructionParams.specularAlbedo->GetRHI(), &rayReconstructionParams.normals->GetRHI(), &rayReconstructionParams.roughness->GetRHI(), &rayReconstructionParams.specularHitDistance->GetRHI()
	};
	const ngx::hooks::EvaluatedViewsScope evaluatedViewsScope(evaluatedViews);

	const rhi::RHICommandBuffer& rhiCmdBuffer = commandRecorder.GetCommandBuffer()->GetRHI();

	const ngx::API& ngxAPI = ngx::NGXInstance::GetAPI();
	const NVSDK_NGX_Result result = ngxAPI.EvaluateDLSSRR(rhiCmdBuffer.GetHandle(), &dlssHandle, &ngxParams, &dlssEvalParams);

	if (result != NVSDK_NGX_Result_Success)
	{
		SPT_LOG_ERROR(DLSS, "Failed to evaluate DLSS. Reason: {}", lib::StringUtils::ToMultibyteString(GetNGXResultAsString(result)));
	}
}

} // priv


Bool SculptorDLSSVulkan::InitializeDLSS()
{
	return ngx::NGXInstance::GetInstance().TryInitialize();
}

SculptorDLSSVulkan::SculptorDLSSVulkan()
	: m_isInitialized(false)
{
}

SculptorDLSSVulkan::~SculptorDLSSVulkan()
{
	if (IsInitialized())
	{
		Uninitialize();
	}

	SPT_CHECK(!IsInitialized());
}

Bool SculptorDLSSVulkan::Initialize()
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(!IsInitialized());

	const Bool ngxInitialized = ngx::NGXInstance::GetInstance().TryInitialize();
	if (!ngxInitialized)
	{
		return false;
	}

	const ngx::API& ngxAPI = ngx::NGXInstance::GetAPI();
	const NVSDK_NGX_Result capabilityParamsResult = ngxAPI.GetCapabilityParameters(&m_ngxParams);
	if (capabilityParamsResult != NVSDK_NGX_Result_Success)
	{
		SPT_LOG_ERROR(DLSS, "Failed to fetch NGX parameters. Reason: {}", lib::StringUtils::ToMultibyteString(GetNGXResultAsString(capabilityParamsResult)));
		return false;
	}

	int isSuperSamplingAvailable = 0;
	const NVSDK_NGX_Result superResolutionAvailableResult = m_ngxParams->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &isSuperSamplingAvailable);
	if (superResolutionAvailableResult != NVSDK_NGX_Result_Success)
	{
		SPT_LOG_ERROR(DLSS, "Failed to check if Super Resolution is available. Reason: {}", lib::StringUtils::ToMultibyteString(GetNGXResultAsString(superResolutionAvailableResult)));
		return false;
	}

	if (isSuperSamplingAvailable == 0)
	{
		SPT_LOG_ERROR(DLSS, "Super Resolution is not available.");
		return false;
	}

	int isSuperSamplingDenoisingAvailable = 0;
	const NVSDK_NGX_Result superResolutionDenoisingAvailableResult = m_ngxParams->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &isSuperSamplingDenoisingAvailable);
	if (superResolutionDenoisingAvailableResult != NVSDK_NGX_Result_Success)
	{
		SPT_LOG_ERROR(DLSS, "Failed to check if Super Resolution Denoising is available. Reason: {}", lib::StringUtils::ToMultibyteString(GetNGXResultAsString(superResolutionDenoisingAvailableResult)));
		return false;
	}

	if (isSuperSamplingDenoisingAvailable == 0)
	{
		SPT_LOG_ERROR(DLSS, "Super Resolution Denoising is not available.");
		return false;
	}

	m_isInitialized = true;

	SPT_CHECK(IsInitialized());

	return true;
}

void SculptorDLSSVulkan::Uninitialize()
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(IsInitialized());

	if (m_dlssHandle)
	{
		ReleaseDLSSFeature();
	}

	ReleaseNGXResources();

	m_isInitialized = false;

	SPT_CHECK(!IsInitialized());
}

Bool SculptorDLSSVulkan::IsInitialized() const
{
	return m_isInitialized;
}

Bool SculptorDLSSVulkan::IsDirty(const DLSSParams& params) const
{
	SPT_CHECK(IsInitialized());

	return RequiresFeatureRecreation(params, m_dlssParams);
}

Bool SculptorDLSSVulkan::PrepareForRendering(const DLSSParams& params)
{
	Bool result = true;

	if (IsDirty(params))
	{
		lib::MemoryArena tempArena("DLSS Temp Arena", 0u, 2u * 1024u);
		lib::SharedRef<rdr::RenderContext> renderContext = rdr::ResourcesManager::CreateContext(RENDERER_RESOURCE_NAME("DLSS Preparation Render Context"), rhi::ContextDefinition(tempArena));

		rhi::CommandBufferDefinition cmdBufferDef;
		cmdBufferDef.complexityClass = rhi::ECommandBufferComplexityClass::Low;

		const lib::UniquePtr<rdr::CommandRecorder> cmdRecorder = rdr::ResourcesManager::CreateCommandRecorder(RENDERER_RESOURCE_NAME("DLSS Preparation Cmd Recorder"),
																											  renderContext,
																											  cmdBufferDef);

		result = PrepareForRendering(*cmdRecorder, params);

		lib::SharedRef<rdr::GPUWorkload> workload = cmdRecorder->FinishRecording();

		rdr::GPUApi::GetDeviceQueuesManager().Submit(workload, rdr::EGPUWorkloadSubmitFlags::CorePipe);
	}

	return result;
}

Bool SculptorDLSSVulkan::PrepareForRendering(const rdr::CommandRecorder& cmdRecorder, const DLSSParams& params)
{
	SPT_PROFILER_FUNCTION();

	if (!IsInitialized())
	{
		return false;
	}

	const Bool requiresRecreation = RequiresFeatureRecreation(m_dlssParams, params);

	Bool featureCreated = !requiresRecreation;

	if (requiresRecreation)
	{
		if (m_dlssHandle)
		{
			ReleaseDLSSFeature();
		}

		const ngx::API& ngxAPI = ngx::NGXInstance::GetAPI();

		if (params.enableRayReconstruction)
		{
			const NVSDK_NGX_RayReconstruction_Hint_Render_Preset newPreset = NVSDK_NGX_RayReconstruction_Hint_Render_Preset::NVSDK_NGX_RayReconstruction_Hint_Render_Preset_Default;

			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Balanced, newPreset);
			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Quality, newPreset);
			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Balanced, newPreset);
			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Performance, newPreset);
			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_UltraPerformance, newPreset);
			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_UltraQuality, newPreset);
		}
		else
		{
			const NVSDK_NGX_DLSS_Hint_Render_Preset newPreset = params.enableTransformerModel 
				                                              ? NVSDK_NGX_DLSS_Hint_Render_Preset::NVSDK_NGX_DLSS_Hint_Render_Preset_J
				                                              : NVSDK_NGX_DLSS_Hint_Render_Preset::NVSDK_NGX_DLSS_Hint_Render_Preset_Default;

			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, newPreset);
			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, newPreset);
			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, newPreset);
			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, newPreset);
			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, newPreset);
			ngxAPI.ParameterSetUInt(m_ngxParams, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality, newPreset);
		}

		if (params.enableRayReconstruction)
		{
			featureCreated = CreateDLLSRRFeature(cmdRecorder, params);
		}
		else
		{
			featureCreated = CreateDLLSFeature(cmdRecorder, params);
		}
	}

	if (featureCreated)
	{
		m_dlssParams = params;
	}

	return m_dlssHandle != nullptr;
}

void SculptorDLSSVulkan::Render(rg::RenderGraphBuilder& graphBuilder, const DLSSRenderingParams& renderingParams)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(IsInitialized());

	SPT_CHECK(!!m_dlssHandle);
	SPT_CHECK(!!m_ngxParams);

	SPT_CHECK(!m_dlssParams.enableRayReconstruction || !!renderingParams.rayReconstructionParams)

	priv::DLSSRenderNodeParams dlssNodeParams;
	dlssNodeParams.input    = renderingParams.inputColor;
	dlssNodeParams.output   = renderingParams.outputColor;
	dlssNodeParams.depth    = renderingParams.depth;
	dlssNodeParams.motion   = renderingParams.motion;
	dlssNodeParams.exposure = renderingParams.exposure;

	priv::DLSSRayReconstructionParams rayReconstructionParams;
	if (m_dlssParams.enableRayReconstruction)
	{
		const DLSSRayReconstructionRenderingParams& rayReconstructionParamsData = *renderingParams.rayReconstructionParams;

		rayReconstructionParams.diffuseAlbedo       = rayReconstructionParamsData.diffuseAlbedo;
		rayReconstructionParams.specularAlbedo      = rayReconstructionParamsData.specularAlbedo;
		rayReconstructionParams.normals             = rayReconstructionParamsData.normals;
		rayReconstructionParams.roughness           = rayReconstructionParamsData.roughness;
		rayReconstructionParams.specularHitDistance = rayReconstructionParamsData.specularHitDistance;
	}

	renderingParams.outputColor->GetTexture()->TryAppendUsage(rhi::ETextureUsage::TransferDest);

	if (m_dlssParams.enableRayReconstruction)
	{
		graphBuilder.AddLambdaPass(RG_DEBUG_NAME("DLSS RR: Evaluate"),
								   std::tie(dlssNodeParams, rayReconstructionParams),
								   [renderingParams, rayReconstructionParams, dlssParams = m_dlssParams, dlssHandle = m_dlssHandle, ngxParams = m_ngxParams]
								   (const lib::SharedRef<rdr::RenderContext>& renderContext, rdr::CommandRecorder& recorder)
								   {
									   priv::EvaluateDLSSRR(recorder, renderingParams, rayReconstructionParams, dlssParams, *dlssHandle, *ngxParams);
								   });
	}
	else
	{
		graphBuilder.AddLambdaPass(RG_DEBUG_NAME("DLSS: Evaluate"),
								   std::tie(dlssNodeParams),
								   [renderingParams, dlssParams = m_dlssParams, dlssHandle = m_dlssHandle, ngxParams = m_ngxParams]
								   (const lib::SharedRef<rdr::RenderContext>& renderContext, rdr::CommandRecorder& recorder)
								   {
									   priv::EvaluateDLSS(recorder, renderingParams, dlssParams, *dlssHandle, *ngxParams);
								   });
	}
}

Bool SculptorDLSSVulkan::RequiresFeatureRecreation(const DLSSParams& oldParams, const DLSSParams& newParams) const
{
	SPT_CHECK(IsInitialized());

	return oldParams != newParams;
}

Bool SculptorDLSSVulkan::CreateDLLSFeature(const rdr::CommandRecorder& cmdRecorder, const DLSSParams& params)
{
	SPT_CHECK(!m_dlssHandle);

	NVSDK_NGX_DLSS_Create_Params dlssParams;
	dlssParams.Feature.InWidth            = params.inputResolution.x();
	dlssParams.Feature.InHeight           = params.inputResolution.y();
	dlssParams.Feature.InTargetWidth      = params.outputResolution.x();
	dlssParams.Feature.InTargetHeight     = params.outputResolution.y();
	dlssParams.Feature.InPerfQualityValue = priv::ToNGXQuality(params.quality);
	dlssParams.InFeatureCreateFlags       = priv::ToNGXFlags(params.flags);
	dlssParams.InEnableOutputSubrects     = false;

	const lib::SharedPtr<rdr::CommandBuffer>& cmdBuffer = cmdRecorder.GetCommandBuffer();
	const rhi::RHICommandBuffer& rhiCmdBuffer = cmdBuffer->GetRHI();

	// Only for multi-GPU configurations
	const Uint32 creationNodeMask   = 1u;
	const Uint32 visibilityNodeMask = 1u;

	const ngx::API& ngxAPI = ngx::NGXInstance::GetAPI();

	const NVSDK_NGX_Result createDLSSResult = ngxAPI.CreateDLSSFeature(rhiCmdBuffer.GetHandle(), creationNodeMask, visibilityNodeMask, OUT &m_dlssHandle, m_ngxParams, &dlssParams);

	if (createDLSSResult != NVSDK_NGX_Result_Success)
	{
		SPT_LOG_ERROR(DLSS, "Failed to create DLSS feature. Reason: {}", lib::StringUtils::ToMultibyteString(GetNGXResultAsString((createDLSSResult))));
	}
	else
	{
		SPT_CHECK(m_dlssHandle != nullptr);
	}

	return m_dlssHandle != nullptr;
}

Bool SculptorDLSSVulkan::CreateDLLSRRFeature(const rdr::CommandRecorder& cmdRecorder, const DLSSParams& params)
{
	SPT_CHECK(!m_dlssHandle);

	NVSDK_NGX_DLSSD_Create_Params dlssParams{};
    dlssParams.InDenoiseMode        = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
    dlssParams.InRoughnessMode      = NVSDK_NGX_DLSS_Roughness_Mode_Unpacked;
    dlssParams.InUseHWDepth         = NVSDK_NGX_DLSS_Depth_Type_HW;
    dlssParams.InWidth              = params.inputResolution.x();
    dlssParams.InHeight             = params.inputResolution.y();
    dlssParams.InTargetWidth        = params.outputResolution.x();
    dlssParams.InTargetHeight       = params.outputResolution.y();
	dlssParams.InPerfQualityValue   = priv::ToNGXQuality(params.quality);
	dlssParams.InFeatureCreateFlags = priv::ToNGXFlags(params.flags);

	const lib::SharedPtr<rdr::CommandBuffer>& cmdBuffer = cmdRecorder.GetCommandBuffer();
	const rhi::RHICommandBuffer& rhiCmdBuffer = cmdBuffer->GetRHI();

	// Only for multi-GPU configurations
	const uint32_t creationNodeMask   = 1u;
	const uint32_t visibilityNodeMask = 1u;

	const ngx::API& ngxAPI = ngx::NGXInstance::GetAPI();
	const NVSDK_NGX_Result createDLSSResult = ngxAPI.CreateDLSSRRFeature(VK_NULL_HANDLE, rhiCmdBuffer.GetHandle(), creationNodeMask, visibilityNodeMask, OUT &m_dlssHandle, m_ngxParams, &dlssParams);

	if (createDLSSResult != NVSDK_NGX_Result_Success)
	{
		SPT_LOG_ERROR(DLSS, "Failed to create DLSS RR feature. Reason: {}", lib::StringUtils::ToMultibyteString(GetNGXResultAsString((createDLSSResult))));
	}
	else
	{
		SPT_CHECK(m_dlssHandle != nullptr);
	}

	return m_dlssHandle != nullptr;
}

void SculptorDLSSVulkan::ReleaseDLSSFeature()
{
	SPT_CHECK(!!m_dlssHandle);

	rdr::GPUApi::WaitIdle(false);

	const ngx::API& ngxAPI = ngx::NGXInstance::GetAPI();
	const NVSDK_NGX_Result result = ngxAPI.ReleaseDLSSFeature(m_dlssHandle);

	if (result == NVSDK_NGX_Result_Success)
	{
		m_dlssHandle = nullptr;
	}
	else
	{
		SPT_CHECK_MSG(false, "Failed to release DLSS feature. Reason: {}", lib::StringUtils::ToMultibyteString(GetNGXResultAsString(result)));
	}
}

void SculptorDLSSVulkan::ReleaseNGXResources()
{
	SPT_CHECK(!!m_ngxParams);

	const ngx::API& ngxAPI = ngx::NGXInstance::GetAPI();
	const NVSDK_NGX_Result result = ngxAPI.DestroyNGXParameters(m_ngxParams);

	if (result == NVSDK_NGX_Result_Success)
	{
		m_ngxParams = nullptr;
	}
	else
	{
		SPT_CHECK_MSG(false, "Failed to destroy NGX parameters. Reason: {}", lib::StringUtils::ToMultibyteString(GetNGXResultAsString(result)));
	}
}

} // spt::dlss
