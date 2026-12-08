#ifndef SOURCE_SHADERAPIVULKAN_VULKANSHADERMODULE_H
#define SOURCE_SHADERAPIVULKAN_VULKANSHADERMODULE_H

#include "vulkandevice.h"

#include <string>

#include "shaderapi/IShaderDevice.h"

namespace sourcevk
{
class SpirvShaderBuffer final : public IShaderBuffer
{
public:
	explicit SpirvShaderBuffer(const std::string &path);
	size_t GetSize() const override { return words_.size() * sizeof(uint32_t); }
	const void *GetBits() const override { return words_.data(); }
	void Release() override { delete this; }

private:
	std::vector<uint32_t> words_;
};

std::unique_ptr<SpirvShaderBuffer> CompileHlsl(const char *source, size_t size, const char *profile);

class VulkanShaderModule
{
public:
	VulkanShaderModule(VkDevice device, const IShaderBuffer &buffer, VkShaderStageFlagBits stage);
	~VulkanShaderModule();
	VulkanShaderModule(const VulkanShaderModule &) = delete;
	VulkanShaderModule &operator=(const VulkanShaderModule &) = delete;

	VkShaderModule Handle() const { return shader_; }

private:
	VkDevice device_;
	VkShaderModule shader_ = VK_NULL_HANDLE;
};
} // namespace sourcevk

#endif
