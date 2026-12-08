#ifndef SOURCE_SHADERAPIVULKAN_VULKANUNIFORMS_H
#define SOURCE_SHADERAPIVULKAN_VULKANUNIFORMS_H

#include <vk_mem_alloc.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace sourcevk
{
struct UniformSlice
{
	VkBuffer buffer;
	uint32_t dynamicOffset;
};

class FrameUniforms
{
public:
	FrameUniforms(VmaAllocator allocator, const VkPhysicalDeviceLimits &limits);
	~FrameUniforms();
	FrameUniforms(const FrameUniforms &) = delete;
	FrameUniforms &operator=(const FrameUniforms &) = delete;

	UniformSlice Upload(const void *data, size_t size);
	void Flush();
	void Reset();

private:
	struct Page;

	VmaAllocator allocator_;
	VkDeviceSize alignment_;
	VkDeviceSize maxRange_;
	std::vector<std::unique_ptr<Page>> pages_;
	size_t currentPage_ = 0;
};
} // namespace sourcevk

#endif
