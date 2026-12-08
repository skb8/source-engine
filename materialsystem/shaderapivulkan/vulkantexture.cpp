#include "vulkantexture.h"
#include "vulkanupload.h"

#include <algorithm>
#include <cstring>
#include <limits>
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
	ImageFormat storage;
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

VkExtent2D MipExtent(VkExtent2D extent, uint32_t mip)
{
	return {std::max(1u, extent.width >> mip), std::max(1u, extent.height >> mip)};
}

bool ValidFormat(ImageFormat format)
{
	return format >= 0 && format < NUM_IMAGE_FORMATS;
}

int PackedRowSize(ImageFormat format, uint32_t width)
{
	if (!ValidFormat(format) || width > static_cast<uint32_t>(std::numeric_limits<int>::max() / 16))
		throw std::invalid_argument("Invalid Vulkan texture upload image format or row width");
	const int blocks = static_cast<int>((width + 3) / 4);
	switch (format)
	{
	case IMAGE_FORMAT_DXT1:
	case IMAGE_FORMAT_DXT1_ONEBITALPHA:
	case IMAGE_FORMAT_DXT1_RUNTIME:
	case IMAGE_FORMAT_ATI1N:
		return blocks * 8;
	case IMAGE_FORMAT_DXT3:
	case IMAGE_FORMAT_DXT5:
	case IMAGE_FORMAT_DXT5_RUNTIME:
	case IMAGE_FORMAT_ATI2N:
		return blocks * 16;
	default:
		break;
	}
	const int bytes = static_cast<int>(width) * ImageLoader::SizeInBytes(format);
	if (bytes <= 0)
		throw std::invalid_argument("Invalid Vulkan texture upload row size");
	return bytes;
}

void TransitionTexture(VkCommandBuffer commands, VkImage image, VkImageSubresourceRange range,
	bool forSampling, bool previouslyUploaded)
{
	constexpr VkPipelineStageFlags2 shaderStages = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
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
		barrier.dstStageMask = shaderStages;
		barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
	}
	else
	{
		barrier.oldLayout = previouslyUploaded ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
		if (previouslyUploaded)
		{
			barrier.srcStageMask = shaderStages | VK_PIPELINE_STAGE_2_COPY_BIT;
			barrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
		}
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
	Allocation(VulkanDevice &device, VkExtent2D extent, uint32_t mipLevels, ImageFormat storage)
		: device(device.Device()), allocator(device.Allocator()), extent(extent), mipLevels(mipLevels), storage(storage) {}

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
	VkExtent2D extent;
	uint32_t mipLevels;
	ImageFormat storage;
	VkImage image = VK_NULL_HANDLE;
	VmaAllocation memory = VK_NULL_HANDLE;
	std::array<VkImageView, 2> views{};
	VkSampler sampler = VK_NULL_HANDLE;
	bool uploaded = false;
};

struct VulkanTexture::Write
{
	uint32_t mip;
	VkRect2D bounds;
	ImageFormat format;
	const unsigned char *pixels;
	int sourceStride;
};

VulkanTexture::~VulkanTexture() = default;

VkImageView VulkanTexture::View(bool srgb) const { return allocation_ && allocation_->uploaded ? allocation_->views[srgb] : VK_NULL_HANDLE; }
VkSampler VulkanTexture::Sampler() const { return allocation_ ? allocation_->sampler : VK_NULL_HANDLE; }
std::shared_ptr<void> VulkanTexture::AllocationOwner() const { return allocation_; }

std::shared_ptr<VulkanTexture::Allocation> VulkanTexture::Allocate2D(VkExtent2D extent, uint32_t mipLevels,
	ImageFormat requestedFormat, int vtfFlags)
{
	if (allocation_)
		throw std::logic_error("Vulkan texture is already initialized");
	if (!device_.Device())
		throw std::logic_error("Vulkan texture creation requires an initialized device");
	uint32_t maxLevels = 0;
	for (uint32_t size = std::max(extent.width, extent.height); size; size >>= 1)
		++maxLevels;
	if (!extent.width || !extent.height || !mipLevels || mipLevels > maxLevels || !ValidFormat(requestedFormat))
		throw std::invalid_argument("Invalid Vulkan texture dimensions, mip count or format");

	const UploadFormat format = ChooseFormat(device_, requestedFormat);
	const VkFormat viewFormats[] = {format.linear, format.srgb};
	VkImageFormatListCreateInfo formats{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
	formats.viewFormatCount = static_cast<uint32_t>(std::size(viewFormats));
	formats.pViewFormats = viewFormats;
	VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &formats};
	image.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
	image.imageType = VK_IMAGE_TYPE_2D;
	image.format = format.linear;
	image.extent = {extent.width, extent.height, 1};
	image.mipLevels = mipLevels;
	image.arrayLayers = 1;
	image.samples = VK_SAMPLE_COUNT_1_BIT;
	image.tiling = VK_IMAGE_TILING_OPTIMAL;
	image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	VmaAllocationCreateInfo imageMemory{};
	imageMemory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	auto allocation = std::make_shared<Allocation>(device_, extent, mipLevels, format.storage);
	Check(vmaCreateImage(device_.Allocator(), &image, &imageMemory, &allocation->image, &allocation->memory, nullptr),
		"vmaCreateImage (sampled texture)");

	VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
	view.image = allocation->image;
	view.viewType = VK_IMAGE_VIEW_TYPE_2D;
	view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1};
	for (size_t i = 0; i < allocation->views.size(); ++i)
	{
		view.format = viewFormats[i];
		Check(vkCreateImageView(device_.Device(), &view, nullptr, &allocation->views[i]), "vkCreateImageView (sampled texture)");
	}

	VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	sampler.magFilter = sampler.minFilter = (vtfFlags & TEXTUREFLAGS_POINTSAMPLE) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
	sampler.mipmapMode = (vtfFlags & TEXTUREFLAGS_TRILINEAR) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
	sampler.addressModeU = (vtfFlags & TEXTUREFLAGS_CLAMPS) ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sampler.addressModeV = (vtfFlags & TEXTUREFLAGS_CLAMPT) ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sampler.maxLod = static_cast<float>(mipLevels - 1);
	if ((vtfFlags & TEXTUREFLAGS_ANISOTROPIC) && !(vtfFlags & TEXTUREFLAGS_POINTSAMPLE) &&
		device_.MaxSamplerAnisotropy() > 1.0f)
	{
		sampler.anisotropyEnable = VK_TRUE;
		sampler.maxAnisotropy = device_.MaxSamplerAnisotropy();
	}
	Check(vkCreateSampler(device_.Device(), &sampler, nullptr, &allocation->sampler), "vkCreateSampler (sampled texture)");
	return allocation;
}

void VulkanTexture::Create2D(VkExtent2D extent, uint32_t mipLevels, ImageFormat format, int vtfFlags)
{
	allocation_ = Allocate2D(extent, mipLevels, format, vtfFlags);
}

void VulkanTexture::Upload2D(IVTFTexture &texture, int frame)
{
	if (frame < 0 || frame >= texture.FrameCount() || texture.IsCubeMap() || texture.Depth() != 1 ||
		texture.Width() <= 0 || texture.Height() <= 0 || texture.MipCount() <= 0)
		throw std::invalid_argument("Vulkan texture upload requires a valid 2D VTF frame");

	const VkExtent2D extent{static_cast<uint32_t>(texture.Width()), static_cast<uint32_t>(texture.Height())};
	const auto levels = static_cast<uint32_t>(texture.MipCount());
	auto allocation = Allocate2D(extent, levels, texture.Format(), texture.Flags());
	std::vector<Write> writes;
	writes.reserve(levels);
	for (uint32_t mip = 0; mip < levels; ++mip)
		writes.push_back({mip, {{0, 0}, MipExtent(extent, mip)}, texture.Format(), texture.ImageData(frame, 0, mip), 0});
	Upload(allocation, writes.data(), writes.size());
	allocation_ = std::move(allocation);
}

void VulkanTexture::Update2D(uint32_t mip, VkRect2D bounds, ImageFormat format, const void *pixels, int sourceStride)
{
	if (!allocation_)
		throw std::logic_error("Vulkan texture update requires an allocated image");
	const Write write{mip, bounds, format, static_cast<const unsigned char *>(pixels), sourceStride};
	Upload(allocation_, &write, 1);
}

void VulkanTexture::Upload(const std::shared_ptr<Allocation> &allocation, const Write *writes, size_t count)
{
	const bool compressed = ImageLoader::IsCompressed(allocation->storage);
	std::vector<VkBufferImageCopy> regions;
	regions.reserve(count);
	VkDeviceSize bytes = 0;
	for (size_t i = 0; i < count; ++i)
	{
		const Write &write = writes[i];
		const auto &bounds = write.bounds;
		if (write.mip >= allocation->mipLevels || !write.pixels || bounds.offset.x < 0 || bounds.offset.y < 0 ||
			!bounds.extent.width || !bounds.extent.height)
			throw std::invalid_argument("Invalid Vulkan texture upload region");
		const auto mipExtent = MipExtent(allocation->extent, write.mip);
		const auto x = static_cast<uint32_t>(bounds.offset.x);
		const auto y = static_cast<uint32_t>(bounds.offset.y);
		if (x >= mipExtent.width || y >= mipExtent.height || bounds.extent.width > mipExtent.width - x ||
			bounds.extent.height > mipExtent.height - y)
			throw std::invalid_argument("Vulkan texture upload exceeds the mip extent");
		if (compressed && (x % 4 || y % 4 ||
			(bounds.extent.width % 4 && x + bounds.extent.width != mipExtent.width) ||
			(bounds.extent.height % 4 && y + bounds.extent.height != mipExtent.height)))
			throw std::invalid_argument("Vulkan compressed texture updates must cover whole blocks or reach the mip edge");

		VkBufferImageCopy copy{};
		copy.bufferOffset = bytes;
		copy.imageExtent = {bounds.extent.width, bounds.extent.height, 1};
		copy.imageOffset = {bounds.offset.x, bounds.offset.y, 0};
		copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, write.mip, 0, 1};
		regions.push_back(copy);
		const uint32_t rows = compressed ? (bounds.extent.height + 3) / 4 : bounds.extent.height;
		bytes += static_cast<VkDeviceSize>(PackedRowSize(allocation->storage, bounds.extent.width)) * rows;
	}

	auto staging = std::make_shared<StagingBuffer>(device_.Allocator());
	unsigned char *mapped = staging->Create(bytes);
	for (size_t i = 0; i < count; ++i)
	{
		const Write &write = writes[i];
		const auto extent = write.bounds.extent;
		const int packedStride = PackedRowSize(write.format, extent.width);
		const int sourceStride = write.sourceStride ? write.sourceStride : packedStride;
		if (sourceStride < packedStride)
			throw std::invalid_argument("Vulkan texture source stride is shorter than one row");
		auto *destination = mapped + regions[i].bufferOffset;
		if (write.format == allocation->storage)
		{
			const uint32_t rows = compressed ? (extent.height + 3) / 4 : extent.height;
			if (packedStride == sourceStride)
				std::memcpy(destination, write.pixels, rows * static_cast<size_t>(packedStride));
			else
			{
				for (uint32_t row = 0; row < rows; ++row)
					std::memcpy(destination + row * static_cast<size_t>(packedStride),
						write.pixels + row * static_cast<size_t>(sourceStride), packedStride);
			}
		}
		else if (compressed || (ImageLoader::IsCompressed(write.format) && sourceStride != packedStride) ||
			!ImageLoader::ConvertImageFormat(write.pixels, write.format, destination, allocation->storage,
				extent.width, extent.height, ImageLoader::IsCompressed(write.format) ? 0 : sourceStride, 0))
			throw std::runtime_error("Cannot convert the image data to the Vulkan texture storage format");
	}
	staging->Flush();

	const VkImageSubresourceRange range = allocation->uploaded
		? VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, writes[0].mip, 1, 0, 1}
		: VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, allocation->mipLevels, 0, 1};
	const auto record = [&](VkCommandBuffer commands)
	{
		TransitionTexture(commands, allocation->image, range, false, allocation->uploaded);
		vkCmdCopyBufferToImage(commands, staging->Buffer(), allocation->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			static_cast<uint32_t>(regions.size()), regions.data());
		TransitionTexture(commands, allocation->image, range, true, allocation->uploaded);
	};
	if (device_.FrameOpen())
	{
		device_.Retain(staging);
		device_.Retain(allocation);
		record(device_.PauseRenderingForTransfer());
		device_.ResumeRenderingAfterTransfer();
	}
	else
	{
		VulkanUpload upload(device_);
		record(upload.Begin());
		upload.SubmitAndWait();
	}
	allocation->uploaded = true;
}
} // namespace sourcevk
