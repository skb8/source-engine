#include "vulkantexture.h"
#include "vulkanupload.h"

#include <cstring>
#include <stdexcept>

#include "vtf/vtf.h"

namespace sourcevk
{
namespace
{
struct UploadFormat
{
	VkFormat linear;
	VkFormat srgb;
	ImageFormat source;
};

UploadFormat ChooseFormat(const VulkanDevice &device, ImageFormat source)
{
	switch (source)
	{
	case IMAGE_FORMAT_BGRA8888:
		return {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB, source};
	case IMAGE_FORMAT_DXT1:
	case IMAGE_FORMAT_DXT1_RUNTIME:
		if (device.SupportsBCTextures())
			return {VK_FORMAT_BC1_RGB_UNORM_BLOCK, VK_FORMAT_BC1_RGB_SRGB_BLOCK, source};
		break;
	case IMAGE_FORMAT_DXT1_ONEBITALPHA:
		if (device.SupportsBCTextures())
			return {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, VK_FORMAT_BC1_RGBA_SRGB_BLOCK, source};
		break;
	case IMAGE_FORMAT_DXT3:
		if (device.SupportsBCTextures())
			return {VK_FORMAT_BC2_UNORM_BLOCK, VK_FORMAT_BC2_SRGB_BLOCK, source};
		break;
	case IMAGE_FORMAT_DXT5:
	case IMAGE_FORMAT_DXT5_RUNTIME:
		if (device.SupportsBCTextures())
			return {VK_FORMAT_BC3_UNORM_BLOCK, VK_FORMAT_BC3_SRGB_BLOCK, source};
		break;
	default:
		break;
	}
	return {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB, IMAGE_FORMAT_RGBA8888};
}

void TransitionTexture(VkCommandBuffer commands, VkImage image, VkImageSubresourceRange range, bool forSampling)
{
	VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
	barrier.image = image;
	barrier.subresourceRange = range;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	if (forSampling)
	{
		barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
		barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
		barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
	}
	else
	{
		barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
		barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	}
	VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
	dependency.imageMemoryBarrierCount = 1;
	dependency.pImageMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2(commands, &dependency);
}
} // namespace

struct VulkanTexture::Allocation
{
	explicit Allocation(VulkanDevice &device) : device(device.Device()), allocator(device.Allocator()) {}

	~Allocation()
	{
		vkDestroySampler(device, sampler, nullptr);
		for (VkImageView view : views)
			vkDestroyImageView(device, view, nullptr);
		if (image)
			vmaDestroyImage(allocator, image, memory);
	}

	VkDevice device;
	VmaAllocator allocator;
	VkImage image = VK_NULL_HANDLE;
	VmaAllocation memory = VK_NULL_HANDLE;
	std::array<VkImageView, 2> views{};
	VkSampler sampler = VK_NULL_HANDLE;
};

VulkanTexture::~VulkanTexture() = default;

VkImageView VulkanTexture::View(bool srgb) const { return allocation_ ? allocation_->views[srgb] : VK_NULL_HANDLE; }
VkSampler VulkanTexture::Sampler() const { return allocation_ ? allocation_->sampler : VK_NULL_HANDLE; }
std::shared_ptr<void> VulkanTexture::AllocationOwner() const { return allocation_; }

void VulkanTexture::Upload2D(IVTFTexture &texture, int frame)
{
	if (allocation_)
		throw std::logic_error("Vulkan texture is already initialized");
	if (frame < 0 || frame >= texture.FrameCount() || texture.IsCubeMap() || texture.Depth() != 1 ||
		texture.Width() <= 0 || texture.Height() <= 0 || texture.MipCount() <= 0)
		throw std::invalid_argument("Vulkan texture upload requires a valid 2D VTF frame");

	const UploadFormat format = ChooseFormat(device_, texture.Format());
	const uint32_t mipCount = static_cast<uint32_t>(texture.MipCount());
	const VkFormat viewFormats[] = {format.linear, format.srgb};
	VkImageFormatListCreateInfo formats{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
	formats.viewFormatCount = static_cast<uint32_t>(std::size(viewFormats));
	formats.pViewFormats = viewFormats;
	VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &formats};
	image.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
	image.imageType = VK_IMAGE_TYPE_2D;
	image.format = format.linear;
	image.extent = {static_cast<uint32_t>(texture.Width()), static_cast<uint32_t>(texture.Height()), 1};
	image.mipLevels = mipCount;
	image.arrayLayers = 1;
	image.samples = VK_SAMPLE_COUNT_1_BIT;
	image.tiling = VK_IMAGE_TILING_OPTIMAL;
	image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	VmaAllocationCreateInfo imageMemory{};
	imageMemory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	auto allocation = std::make_shared<Allocation>(device_);
	Check(vmaCreateImage(device_.Allocator(), &image, &imageMemory, &allocation->image, &allocation->memory, nullptr),
		"vmaCreateImage (VTF)");

	std::vector<VkBufferImageCopy> regions;
	regions.reserve(mipCount);
	VkDeviceSize bytes = 0;
	for (uint32_t mip = 0; mip < mipCount; ++mip)
	{
		int width, height, depth;
		texture.ComputeMipLevelDimensions(mip, &width, &height, &depth);
		VkBufferImageCopy copy{};
		copy.bufferOffset = bytes;
		copy.imageExtent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1};
		copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
		regions.push_back(copy);
		const int size = ImageLoader::GetMemRequired(width, height, 1, format.source, false);
		if (size <= 0)
			throw std::runtime_error("Invalid VTF mip size");
		bytes += static_cast<VkDeviceSize>(size);
	}

	StagingBuffer staging(device_.Allocator());
	unsigned char *mapped = staging.Create(bytes);
	const bool directCopy = format.source == texture.Format();
	for (uint32_t mip = 0; mip < mipCount; ++mip)
	{
		const auto &copy = regions[mip];
		const unsigned char *pixels = texture.ImageData(frame, 0, mip);
		unsigned char *destination = mapped + copy.bufferOffset;
		if (directCopy)
		{
			const VkDeviceSize next = mip + 1 == mipCount ? bytes : regions[mip + 1].bufferOffset;
			std::memcpy(destination, pixels, next - copy.bufferOffset);
		}
		else if (!ImageLoader::ConvertImageFormat(pixels, texture.Format(), destination, format.source,
			copy.imageExtent.width, copy.imageExtent.height))
			throw std::runtime_error("The VTF format cannot be converted to RGBA8888");
	}
	staging.Flush();

	const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, mipCount, 0, 1};
	VulkanUpload upload(device_);
	const VkCommandBuffer commands = upload.Begin();
	TransitionTexture(commands, allocation->image, range, false);
	vkCmdCopyBufferToImage(commands, staging.Buffer(), allocation->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		mipCount, regions.data());
	TransitionTexture(commands, allocation->image, range, true);
	upload.SubmitAndWait();

	VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
	view.image = allocation->image;
	view.viewType = VK_IMAGE_VIEW_TYPE_2D;
	view.subresourceRange = range;
	for (size_t i = 0; i < allocation->views.size(); ++i)
	{
		view.format = viewFormats[i];
		Check(vkCreateImageView(device_.Device(), &view, nullptr, &allocation->views[i]), "vkCreateImageView (VTF)");
	}

	const int flags = texture.Flags();
	VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	sampler.magFilter = sampler.minFilter = (flags & TEXTUREFLAGS_POINTSAMPLE) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
	sampler.mipmapMode = (flags & TEXTUREFLAGS_TRILINEAR) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
	sampler.addressModeU = (flags & TEXTUREFLAGS_CLAMPS) ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sampler.addressModeV = (flags & TEXTUREFLAGS_CLAMPT) ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sampler.maxLod = static_cast<float>(mipCount - 1);
	if ((flags & TEXTUREFLAGS_ANISOTROPIC) && !(flags & TEXTUREFLAGS_POINTSAMPLE) && device_.MaxSamplerAnisotropy() > 1.0f)
	{
		sampler.anisotropyEnable = VK_TRUE;
		sampler.maxAnisotropy = device_.MaxSamplerAnisotropy();
	}
	Check(vkCreateSampler(device_.Device(), &sampler, nullptr, &allocation->sampler), "vkCreateSampler (VTF)");
	allocation_ = std::move(allocation);
}
} // namespace sourcevk
