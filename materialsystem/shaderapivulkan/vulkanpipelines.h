#ifndef SOURCE_SHADERAPIVULKAN_VULKANPIPELINES_H
#define SOURCE_SHADERAPIVULKAN_VULKANPIPELINES_H

#include <map>

#include "vulkandevice.h"
#include "vulkanshadow.h"

namespace sourcevk
{
struct GraphicsDrawState
{
	VkShaderModule vertex;
	VkShaderModule fragment;
	VertexFormat_t meshFormat;
	VkPrimitiveTopology topology;
	VkFormat colorFormat;
	VkFormat depthStencilFormat;
	VkFrontFace frontFace;
};

// The pipeline layout and shader handles remain live until this cache is cleared.
// Callers retire all frames before destroying cached pipelines.
class VulkanGraphicsPipelines
{
public:
	explicit VulkanGraphicsPipelines(VulkanDevice &device) : device_(device) {}
	~VulkanGraphicsPipelines();
	VulkanGraphicsPipelines(const VulkanGraphicsPipelines &) = delete;
	VulkanGraphicsPipelines &operator=(const VulkanGraphicsPipelines &) = delete;

	VkPipeline Get(VkPipelineLayout layout, const GraphicsDrawState &draw, const ShadowState &shadow);
	size_t Size() const { return pipelines_.size(); }
	void Clear();

private:
	struct Key
	{
		VkPipelineLayout layout;
		GraphicsDrawState draw;
		VertexFormat_t shaderFormat;
		std::array<uint32_t, 24> state;

		bool operator<(const Key &other) const;
	};

	VkPipeline Create(VkPipelineLayout layout, const GraphicsDrawState &draw, const ShadowState &shadow);

	VulkanDevice &device_;
	std::map<Key, VkPipeline> pipelines_;
};
} // namespace sourcevk

#endif
