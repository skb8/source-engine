#include "vulkanmaterialpass.h"
#include "vulkantextureregistry.h"

#include <stdexcept>
#include <string_view>

namespace sourcevk
{
namespace
{
VkPrimitiveTopology Topology(MaterialPrimitiveType_t primitive)
{
	switch (primitive)
	{
	case MATERIAL_LINES: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
	case MATERIAL_LINE_STRIP: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
	case MATERIAL_TRIANGLES: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	case MATERIAL_TRIANGLE_STRIP: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
	default: throw std::invalid_argument("Unsupported Vulkan material pass primitive");
	}
}
} // namespace

VulkanMaterialPass::VulkanMaterialPass(VulkanDevice &device, std::string shaderDirectory)
	: device_(device), shaderDirectory_(std::move(shaderDirectory)), pipelines_(device)
{
	if (!shaderDirectory_.empty() && shaderDirectory_.back() != '/')
		shaderDirectory_ += '/';
	const auto descriptorLayout = device_.MaterialDescriptorLayout();
	VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	info.setLayoutCount = 1;
	info.pSetLayouts = &descriptorLayout;
	Check(vkCreatePipelineLayout(device_.Device(), &info, nullptr, &layout_), "vkCreatePipelineLayout (materials)");
}

VulkanMaterialPass::~VulkanMaterialPass()
{
	vkDeviceWaitIdle(device_.Device());
	pipelines_.Clear();
	vkDestroyPipelineLayout(device_.Device(), layout_, nullptr);
}

VkShaderModule VulkanMaterialPass::Shader(VkShaderStageFlagBits stage, const ShaderSelection &selection, int dynamicCombo)
{
	const auto lookup = std::make_tuple(stage, std::string_view(selection.name), selection.staticCombo, dynamicCombo);
	const auto found = shaders_.find(lookup);
	if (found != shaders_.end())
		return found->second.Handle();
	if (selection.name.empty() || selection.name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")
		!= std::string::npos || selection.staticCombo < 0 || dynamicCombo < 0)
		throw std::invalid_argument("Invalid Vulkan shader variant");
	const std::string path = shaderDirectory_ + selection.name + "." + std::to_string(selection.staticCombo)
		+ "." + std::to_string(dynamicCombo) + ".spv";
	const SpirvShaderBuffer spirv(path);
	const Variant key{stage, selection.name, selection.staticCombo, dynamicCombo};
	return shaders_.try_emplace(key, device_.Device(), spirv, stage).first->second.Handle();
}

void VulkanMaterialPass::LoadShaders(const ShadowState &snapshot, const DynamicMaterialState &state)
{
	Shader(VK_SHADER_STAGE_VERTEX_BIT, snapshot.vertexShader, state.vertexCombo);
	Shader(VK_SHADER_STAGE_FRAGMENT_BIT, snapshot.pixelShader, state.pixelCombo);
}

void VulkanMaterialPass::Draw(const VulkanDevice::Frame &frame, VulkanMesh &mesh, const CPrimList *ranges, int count,
	const ShadowState &snapshot, const DynamicMaterialState &state, const VulkanTextureRegistry &textures, VkFrontFace frontFace)
{
	const GraphicsDrawState draw{
		Shader(VK_SHADER_STAGE_VERTEX_BIT, snapshot.vertexShader, state.vertexCombo),
		Shader(VK_SHADER_STAGE_FRAGMENT_BIT, snapshot.pixelShader, state.pixelCombo),
		mesh.GetVertexFormat(), Topology(mesh.Primitive()), frame.colorFormat, frame.depthStencilFormat, frontFace
	};
	const VkPipeline pipeline = pipelines_.Get(layout_, draw, snapshot);
	const auto descriptors = device_.PrepareMaterialDescriptors(state, textures.Resolve(state, snapshot));
	vkCmdBindPipeline(frame.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
	vkCmdBindDescriptorSets(frame.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &descriptors.set,
		static_cast<uint32_t>(descriptors.offsets.size()), descriptors.offsets.data());
	mesh.Bind(frame.commands);
	for (int i = 0; i < count; ++i)
	{
		if (mesh.HasIndices())
			vkCmdDrawIndexed(frame.commands, ranges[i].m_NumIndices, 1, ranges[i].m_FirstIndex, 0, 0);
		else
			vkCmdDraw(frame.commands, ranges[i].m_NumIndices, 1, ranges[i].m_FirstIndex, 0);
	}
}
} // namespace sourcevk
