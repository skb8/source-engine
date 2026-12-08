#ifndef SOURCE_SHADERAPIVULKAN_VULKANMATERIALPASS_H
#define SOURCE_SHADERAPIVULKAN_VULKANMATERIALPASS_H

#include "vulkangeometry.h"
#include "vulkanpipelines.h"
#include "vulkanshadermodule.h"

#include <tuple>

namespace sourcevk
{
class VulkanTextureRegistry;

class VulkanMaterialPass
{
public:
	VulkanMaterialPass(VulkanDevice &device, std::string shaderDirectory);
	~VulkanMaterialPass();
	VulkanMaterialPass(const VulkanMaterialPass &) = delete;
	VulkanMaterialPass &operator=(const VulkanMaterialPass &) = delete;

	void LoadShaders(const ShadowState &snapshot, const DynamicMaterialState &state);
	void Draw(const VulkanDevice::Frame &frame, VulkanMesh &mesh, const CPrimList *ranges, int count,
		const ShadowState &snapshot, const DynamicMaterialState &state, const VulkanTextureRegistry &textures,
		VkFrontFace frontFace);
	size_t PipelineCount() const { return pipelines_.Size(); }

private:
	VkShaderModule Shader(VkShaderStageFlagBits stage, const ShaderSelection &selection, int dynamicCombo);

	using Variant = std::tuple<VkShaderStageFlagBits, std::string, int, int>;
	VulkanDevice &device_;
	std::string shaderDirectory_;
	std::map<Variant, VulkanShaderModule, std::less<>> shaders_;
	VulkanGraphicsPipelines pipelines_;
	VkPipelineLayout layout_ = VK_NULL_HANDLE;
};
} // namespace sourcevk

#endif
