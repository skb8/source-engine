#include "vulkanupload.h"

namespace sourcevk
{
VulkanUpload::~VulkanUpload()
{
	vkDestroyFence(device_.Device(), completed_, nullptr);
	vkDestroyCommandPool(device_.Device(), pool_, nullptr);
}

VkCommandBuffer VulkanUpload::Begin()
{
	VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
	poolInfo.queueFamilyIndex = device_.GraphicsQueueFamily();
	Check(vkCreateCommandPool(device_.Device(), &poolInfo, nullptr, &pool_), "vkCreateCommandPool (upload)");

	VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	allocation.commandPool = pool_;
	allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	allocation.commandBufferCount = 1;
	Check(vkAllocateCommandBuffers(device_.Device(), &allocation, &commands_), "vkAllocateCommandBuffers (upload)");

	VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	Check(vkBeginCommandBuffer(commands_, &begin), "vkBeginCommandBuffer (upload)");
	return commands_;
}

void VulkanUpload::SubmitAndWait()
{
	Check(vkEndCommandBuffer(commands_), "vkEndCommandBuffer (upload)");

	VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	Check(vkCreateFence(device_.Device(), &fence, nullptr, &completed_), "vkCreateFence (upload)");
	VkCommandBufferSubmitInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
	commandInfo.commandBuffer = commands_;
	VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
	submit.commandBufferInfoCount = 1;
	submit.pCommandBufferInfos = &commandInfo;
	Check(vkQueueSubmit2(device_.GraphicsQueue(), 1, &submit, completed_), "vkQueueSubmit2 (upload)");
	Check(vkWaitForFences(device_.Device(), 1, &completed_, VK_TRUE, UINT64_MAX), "vkWaitForFences (upload)");
}

StagingBuffer::~StagingBuffer()
{
	vmaDestroyBuffer(allocator_, buffer_, allocation_);
}

unsigned char *StagingBuffer::Create(VkDeviceSize size)
{
	VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size = size;
	info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	VmaAllocationCreateInfo hostMemory{};
	hostMemory.usage = VMA_MEMORY_USAGE_AUTO;
	hostMemory.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VmaAllocationInfo mapping;
	Check(vmaCreateBuffer(allocator_, &info, &hostMemory, &buffer_, &allocation_, &mapping), "vmaCreateBuffer (staging)");
	return static_cast<unsigned char *>(mapping.pMappedData);
}

void StagingBuffer::Flush()
{
	Check(vmaFlushAllocation(allocator_, allocation_, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
}
} // namespace sourcevk
