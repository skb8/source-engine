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
	VkImageView View(bool srgb) const;
	VkSampler Sampler() const;

private:
	friend class FrameMaterialDescriptors;
	struct Allocation;
	std::shared_ptr<void> AllocationOwner() const;

	VulkanDevice &device_;
	std::shared_ptr<Allocation> allocation_;
};
} // namespace sourcevk

#endif
