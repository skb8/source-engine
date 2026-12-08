#include "vulkanuniforms.h"
#include "vulkandevice.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace sourcevk
{
namespace
{
constexpr VkDeviceSize PageCapacity = 256 * 1024;
}

struct FrameUniforms::Page
{
	Page(VmaAllocator allocator, VkDeviceSize capacity) : allocator(allocator), capacity(capacity)
	{
		VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		info.size = capacity;
		info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;

		VmaAllocationCreateInfo memory{};
		memory.usage = VMA_MEMORY_USAGE_AUTO;
		memory.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo mapping;
		Check(vmaCreateBuffer(allocator, &info, &memory, &buffer, &allocation, &mapping),
			"vmaCreateBuffer (frame uniforms)");
		mapped = static_cast<unsigned char *>(mapping.pMappedData);
	}

	~Page() { vmaDestroyBuffer(allocator, buffer, allocation); }

	VmaAllocator allocator;
	VkDeviceSize capacity;
	VkDeviceSize written = 0;
	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;
	unsigned char *mapped = nullptr;
};

FrameUniforms::FrameUniforms(VmaAllocator allocator, const VkPhysicalDeviceLimits &limits)
	: allocator_(allocator), alignment_(limits.minUniformBufferOffsetAlignment), maxRange_(limits.maxUniformBufferRange)
{
}

FrameUniforms::~FrameUniforms() = default;

UniformSlice FrameUniforms::Upload(const void *data, size_t size)
{
	if (!data || size == 0 || size > maxRange_)
		throw std::invalid_argument("Invalid Vulkan uniform buffer range");

	while (currentPage_ < pages_.size())
	{
		Page &page = *pages_[currentPage_];
		// Vulkan guarantees a power-of-two minimum uniform offset alignment.
		const VkDeviceSize offset = (page.written + alignment_ - 1) & ~(alignment_ - 1);
		if (offset <= page.capacity && size <= page.capacity - offset)
		{
			std::memcpy(page.mapped + offset, data, size);
			page.written = offset + size;
			return {page.buffer, static_cast<uint32_t>(offset)};
		}
		++currentPage_;
	}

	auto page = std::make_unique<Page>(allocator_, std::max<VkDeviceSize>(PageCapacity, size));
	std::memcpy(page->mapped, data, size);
	page->written = size;
	const VkBuffer buffer = page->buffer;
	pages_.push_back(std::move(page));
	return {buffer, 0};
}

void FrameUniforms::Flush()
{
	for (const auto &page : pages_)
	{
		if (page->written)
			Check(vmaFlushAllocation(allocator_, page->allocation, 0, page->written), "vmaFlushAllocation (frame uniforms)");
	}
}

void FrameUniforms::Reset()
{
	currentPage_ = 0;
	for (const auto &page : pages_)
		page->written = 0;
}
} // namespace sourcevk
