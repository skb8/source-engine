#ifndef SOURCE_SHADERAPIVULKAN_VULKANTEXTURE_H
#define SOURCE_SHADERAPIVULKAN_VULKANTEXTURE_H

#include "vulkandevice.h"

class IVTFTexture;

namespace sourcevk
{
class VulkanTexture
{
public:
	explicit VulkanTexture(VulkanDevice &device) : device_(device) {}
	~VulkanTexture();
	VulkanTexture(const VulkanTexture &) = delete;
	VulkanTexture &operator=(const VulkanTexture &) = delete;

	// Upload all mip levels of one 2D VTF animation frame.
	void Upload2D(IVTFTexture &texture, int frame);
	void Create2D(VkExtent2D extent, uint32_t mipLevels, ImageFormat format, int vtfFlags = 0);
	void Update2D(uint32_t mip, VkRect2D bounds, ImageFormat format, const void *pixels, int sourceStride = 0);
	VkImageView View(bool srgb) const;
	VkSampler Sampler() const;

private:
	friend class FrameMaterialDescriptors;
	struct Allocation;
	struct Write;
	std::shared_ptr<void> AllocationOwner() const;
	std::shared_ptr<Allocation> Allocate2D(VkExtent2D extent, uint32_t mipLevels, ImageFormat format, int vtfFlags);
	void Upload(const std::shared_ptr<Allocation> &allocation, const Write *writes, size_t count);

	VulkanDevice &device_;
	std::shared_ptr<Allocation> allocation_;
};
} // namespace sourcevk

#endif
