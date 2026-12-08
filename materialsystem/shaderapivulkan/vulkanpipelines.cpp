#include "vulkanpipelines.h"
#include "vulkanvertex.h"

#include <functional>
#include <stdexcept>
#include <tuple>

namespace sourcevk
{
bool VulkanGraphicsPipelines::Key::operator<(const Key &other) const
{
	if (layout != other.layout)
		return std::less<VkPipelineLayout>{}(layout, other.layout);
	if (draw.vertex != other.draw.vertex)
		return std::less<VkShaderModule>{}(draw.vertex, other.draw.vertex);
	if (draw.fragment != other.draw.fragment)
		return std::less<VkShaderModule>{}(draw.fragment, other.draw.fragment);
	return std::tie(draw.meshFormat, draw.topology, draw.colorFormat, draw.depthStencilFormat, shaderFormat, state) <
		std::tie(other.draw.meshFormat, other.draw.topology, other.draw.colorFormat, other.draw.depthStencilFormat,
			other.shaderFormat, other.state);
}

VulkanGraphicsPipelines::~VulkanGraphicsPipelines()
{
	Clear();
}

void VulkanGraphicsPipelines::Clear()
{
	for (const auto &entry : pipelines_)
		vkDestroyPipeline(device_.Device(), entry.second, nullptr);
	pipelines_.clear();
}

VkPipeline VulkanGraphicsPipelines::Get(VkPipelineLayout layout, const GraphicsDrawState &draw, const ShadowState &shadow)
{
	if (!layout || !draw.vertex || !draw.fragment || draw.colorFormat == VK_FORMAT_UNDEFINED)
		throw std::invalid_argument("Incomplete Vulkan graphics pipeline state");
	if (shadow.alphaTest || shadow.polygonMode != VK_POLYGON_MODE_FILL || shadow.polygonOffset != SHADER_POLYOFFSET_DISABLE)
		throw std::invalid_argument("This Vulkan pipeline path requires filled polygons without alpha test or depth bias");

	const auto depthStencil = shadow.DepthStencilState();
	const auto &stencil = depthStencil.front;
	const auto blend = shadow.ColorBlendAttachment();
	const Key key{layout, draw, shadow.vertexFormat, {
		depthStencil.depthCompareOp, stencil.failOp, stencil.passOp, stencil.depthFailOp, stencil.compareOp,
		stencil.compareMask, stencil.writeMask, stencil.reference,
		depthStencil.depthTestEnable, depthStencil.depthWriteEnable, depthStencil.stencilTestEnable,
		blend.blendEnable, blend.srcColorBlendFactor, blend.dstColorBlendFactor, blend.colorBlendOp,
		blend.srcAlphaBlendFactor, blend.dstAlphaBlendFactor, blend.alphaBlendOp, blend.colorWriteMask,
		shadow.polygonMode, shadow.polygonOffset, shadow.culling, shadow.alphaToCoverage, draw.frontFace
	}};

	const auto [position, inserted] = pipelines_.try_emplace(key, VK_NULL_HANDLE);
	if (inserted)
	{
		try
		{
			position->second = Create(layout, draw, shadow);
		}
		catch (...)
		{
			pipelines_.erase(position);
			throw;
		}
	}
	return position->second;
}

VkPipeline VulkanGraphicsPipelines::Create(VkPipelineLayout layout, const GraphicsDrawState &draw, const ShadowState &shadow)
{
	const VkPipelineShaderStageCreateInfo stages[] = {
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, draw.vertex, "main", nullptr},
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, draw.fragment, "main", nullptr},
	};
	const auto vertexInput = DescribeVertexInput(draw.meshFormat, shadow.vertexFormat);
	VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	input.vertexBindingDescriptionCount = 1;
	input.pVertexBindingDescriptions = &vertexInput.binding;
	input.vertexAttributeDescriptionCount = static_cast<uint32_t>(vertexInput.attributes.size());
	input.pVertexAttributeDescriptions = vertexInput.attributes.data();
	VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
	assembly.topology = draw.topology;
	VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
	viewport.viewportCount = 1;
	viewport.scissorCount = 1;
	const auto rasterization = shadow.RasterizationState(draw.frontFace);
	const auto depthStencil = shadow.DepthStencilState();
	VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	multisample.alphaToCoverageEnable = shadow.alphaToCoverage;
	const auto attachment = shadow.ColorBlendAttachment();
	VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	blend.attachmentCount = 1;
	blend.pAttachments = &attachment;
	const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
	dynamic.dynamicStateCount = 2;
	dynamic.pDynamicStates = states;
	VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
	rendering.colorAttachmentCount = 1;
	rendering.pColorAttachmentFormats = &draw.colorFormat;
	rendering.depthAttachmentFormat = draw.depthStencilFormat;
	rendering.stencilAttachmentFormat = draw.depthStencilFormat;

	VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
	info.stageCount = 2;
	info.pStages = stages;
	info.pVertexInputState = &input;
	info.pInputAssemblyState = &assembly;
	info.pViewportState = &viewport;
	info.pRasterizationState = &rasterization;
	info.pMultisampleState = &multisample;
	info.pDepthStencilState = &depthStencil;
	info.pColorBlendState = &blend;
	info.pDynamicState = &dynamic;
	info.layout = layout;

	VkPipeline pipeline = VK_NULL_HANDLE;
	const VkResult result = vkCreateGraphicsPipelines(device_.Device(), device_.PipelineCache(), 1, &info, nullptr, &pipeline);
	if (result != VK_SUCCESS)
	{
		vkDestroyPipeline(device_.Device(), pipeline, nullptr);
		Check(result, "vkCreateGraphicsPipelines");
	}
	return pipeline;
}
} // namespace sourcevk
