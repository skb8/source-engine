#ifndef SOURCE_SHADERAPIVULKAN_VULKANUPLOAD_H
#define SOURCE_SHADERAPIVULKAN_VULKANUPLOAD_H

#include "vulkandevice.h"

namespace sourcevk
{
// Synchronous uploads for resources created before rendering starts.
class VulkanUpload
{
public:
	explicit VulkanUpload(VulkanDevice &device) : device_(device) {}
	~VulkanUpload();
	VulkanUpload(const VulkanUpload &) = delete;
	VulkanUpload &operator=(const VulkanUpload &) = delete;

	VkCommandBuffer Begin();
	void SubmitAndWait();

private:
	VulkanDevice &device_;
	VkCommandPool pool_ = VK_NULL_HANDLE;
	VkCommandBuffer commands_ = VK_NULL_HANDLE;
	VkFence completed_ = VK_NULL_HANDLE;
};

class StagingBuffer
{
public:
	explicit StagingBuffer(VmaAllocator allocator) : allocator_(allocator) {}
	~StagingBuffer();
	StagingBuffer(const StagingBuffer &) = delete;
	StagingBuffer &operator=(const StagingBuffer &) = delete;

	unsigned char *Create(VkDeviceSize size);
	void Flush();
	VkBuffer Buffer() const { return buffer_; }

private:
	VmaAllocator allocator_;
	VkBuffer buffer_ = VK_NULL_HANDLE;
	VmaAllocation allocation_ = VK_NULL_HANDLE;
};
} // namespace sourcevk

#endif
