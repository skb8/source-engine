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
	void Upload2D(IVTFTexture &texture, int frame, bool srgb);
	VkImageView View() const { return view_; }
	VkSampler Sampler() const { return sampler_; }

private:
	VulkanDevice &device_;
	VkImage image_ = VK_NULL_HANDLE;
	VmaAllocation allocation_ = VK_NULL_HANDLE;
	VkImageView view_ = VK_NULL_HANDLE;
	VkSampler sampler_ = VK_NULL_HANDLE;
};
} // namespace sourcevk

#endif
