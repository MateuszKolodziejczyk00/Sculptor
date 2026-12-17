#include "CompiledMaterial.h"
#include "AssetTypes.h"
#include "Utils/TransfersUtils.h"
#include "Types/Texture.h"
#include "Engine.h"
#include "ResourcesManager.h"
#include "Transfers/GPUDeferredCommandsQueue.h"


namespace spt::as
{

void MaterialTextureUploadRequest::EnqueueUploads()
{
	SPT_PROFILER_FUNCTION();

	const lib::SharedRef<rdr::Texture>& texture = dstTextureView->GetTexture();

	const Uint32 mipLevelsNum = texture->GetRHI().GetDefinition().mipLevels;
	SPT_CHECK_MSG(mipLevelsNum == textureDef->mipLevelsNum, "Mismatch between texture definition and data");

	const rhi::ETextureAspect textureAspect = dstTextureView->GetRHI().GetAspect();

	const lib::Span<const Byte> textureData =  blob->bin;

	for (Uint32 mipLevelIdx = 0u; mipLevelIdx < mipLevelsNum; ++mipLevelIdx)
	{
		const MaterialTextureMipDefinition& mip = textureDef->mipLevels[mipLevelIdx];

		SPT_CHECK(mip.dataOffset + mip.dataSize <= textureData.size());
		rdr::UploadDataToTexture(textureData.data() + mip.dataOffset, mip.dataSize, texture, textureAspect, texture->GetRHI().GetMipResolution(mipLevelIdx), math::Vector3u::Zero(), mipLevelIdx, 0u);
	}
}

lib::SharedPtr<rdr::TextureView> CreateMaterialTexture(const rdr::RendererResourceName& name, const MaterialTextureDefinition& textureDef, lib::MTHandle<DDCLoadedBin> blob)
{
	if (textureDef.format == rhi::EFragmentFormat::None)
	{
		return nullptr;
	}

	SPT_CHECK(textureDef.resolution.x() > 0u && textureDef.resolution.y() > 0u);
	SPT_CHECK(textureDef.mipLevelsNum > 0u);

	rhi::TextureDefinition gpuTextureDef;
	gpuTextureDef.resolution = textureDef.resolution;
	gpuTextureDef.format     = textureDef.format;
	gpuTextureDef.mipLevels  = textureDef.mipLevelsNum;
	gpuTextureDef.type       = rhi::ETextureType::Texture2D;
	gpuTextureDef.usage      = lib::Flags(rhi::ETextureUsage::SampledTexture, rhi::ETextureUsage::TransferDest);
	lib::SharedPtr<rdr::TextureView> gpuTexture = rdr::ResourcesManager::CreateTextureView(name, gpuTextureDef, rhi::EMemoryUsage::GPUOnly);

	gfx::GPUDeferredCommandsQueue& commandsQueue = engn::GetEngine().GetPluginsManager().GetPluginChecked<gfx::GPUDeferredCommandsQueue>();

	auto uploadRequest = lib::MakeUnique<MaterialTextureUploadRequest>();
	uploadRequest->dstTextureView = gpuTexture;
	uploadRequest->textureDef     = &textureDef;
	uploadRequest->blob           = std::move(blob);

	commandsQueue.RequestUpload(std::move(uploadRequest));

	return gpuTexture;
}

} // spt::as
