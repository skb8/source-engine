#include "vulkandevice.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <unistd.h>

namespace sourcevk
{
namespace
{
constexpr size_t MaxCacheBytes = 32 * 1024 * 1024;

std::vector<uint8_t> ReadCache(const std::string &path, const VkPhysicalDeviceProperties &properties)
{
	std::ifstream input(path, std::ios::binary | std::ios::ate);
	const std::streamoff length = input.tellg();
	if (length < static_cast<std::streamoff>(sizeof(VkPipelineCacheHeaderVersionOne)) ||
		length > static_cast<std::streamoff>(MaxCacheBytes))
		return {};

	VkPipelineCacheHeaderVersionOne header{};
	if (!input.seekg(0) || !input.read(reinterpret_cast<char *>(&header), sizeof(header)) ||
		header.headerSize < sizeof(header) || header.headerSize > static_cast<size_t>(length) ||
		header.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE || header.vendorID != properties.vendorID ||
		header.deviceID != properties.deviceID ||
		std::memcmp(header.pipelineCacheUUID, properties.pipelineCacheUUID, VK_UUID_SIZE) != 0)
		return {};

	std::vector<uint8_t> bytes(static_cast<size_t>(length));
	if (!input.seekg(0) || !input.read(reinterpret_cast<char *>(bytes.data()), length))
		return {};
	return bytes;
}

bool WriteCache(const std::string &path, const std::vector<uint8_t> &bytes)
{
	std::string temporary = path + ".tmp.XXXXXX";
	const int file = mkstemp(temporary.data());
	if (file < 0)
		return false;

	std::FILE *stream = fdopen(file, "wb");
	if (!stream)
	{
		close(file);
		unlink(temporary.c_str());
		return false;
	}
	const bool written = std::fwrite(bytes.data(), 1, bytes.size(), stream) == bytes.size();
	const bool closed = std::fclose(stream) == 0;
	if (written && closed && std::rename(temporary.c_str(), path.c_str()) == 0)
		return true;
	unlink(temporary.c_str());
	return false;
}
} // namespace

bool VulkanDevice::ConfigurePipelineCacheFile(const std::string &path)
{
	if (!device_ || frameOpen_)
		throw std::logic_error("Pipeline cache files require an initialized Vulkan device outside a frame");

	pipelineCachePath_ = path;
	if (path.empty())
		return false;

	VkPhysicalDeviceProperties properties;
	vkGetPhysicalDeviceProperties(physicalDevice_, &properties);
	const auto bytes = ReadCache(path, properties);
	if (bytes.empty())
		return false;

	VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
	info.initialDataSize = bytes.size();
	info.pInitialData = bytes.data();
	VkPipelineCache saved = VK_NULL_HANDLE;
	if (vkCreatePipelineCache(device_, &info, nullptr, &saved) != VK_SUCCESS)
		return false;

	const VkResult result = vkMergePipelineCaches(device_, pipelineCache_, 1, &saved);
	vkDestroyPipelineCache(device_, saved, nullptr);
	return result == VK_SUCCESS;
}

void VulkanDevice::SavePipelineCacheFile() const noexcept
{
	if (pipelineCachePath_.empty() || !pipelineCache_)
		return;

	try
	{
		size_t length = 0;
		Check(vkGetPipelineCacheData(device_, pipelineCache_, &length, nullptr), "vkGetPipelineCacheData (size)");
		if (length < sizeof(VkPipelineCacheHeaderVersionOne) || length > MaxCacheBytes)
			return;

		std::vector<uint8_t> bytes(length);
		Check(vkGetPipelineCacheData(device_, pipelineCache_, &length, bytes.data()), "vkGetPipelineCacheData");
		bytes.resize(length);
		if (!WriteCache(pipelineCachePath_, bytes))
			std::fprintf(stderr, "Cannot save Vulkan pipeline cache to %s\n", pipelineCachePath_.c_str());
	}
	catch (const std::exception &error)
	{
		std::fprintf(stderr, "Cannot save Vulkan pipeline cache: %s\n", error.what());
	}
}
} // namespace sourcevk
