#include "vulkanshadow.h"

#include <algorithm>
#include <stdexcept>

namespace sourcevk
{
namespace
{
constexpr std::array<VkCompareOp, 8> compareOps = {
	VK_COMPARE_OP_NEVER,
	VK_COMPARE_OP_LESS,
	VK_COMPARE_OP_EQUAL,
	VK_COMPARE_OP_LESS_OR_EQUAL,
	VK_COMPARE_OP_GREATER,
	VK_COMPARE_OP_NOT_EQUAL,
	VK_COMPARE_OP_GREATER_OR_EQUAL,
	VK_COMPARE_OP_ALWAYS
};

constexpr std::array<VkStencilOp, 8> stencilOps = {
	VK_STENCIL_OP_KEEP,
	VK_STENCIL_OP_ZERO,
	VK_STENCIL_OP_REPLACE,
	VK_STENCIL_OP_INCREMENT_AND_CLAMP,
	VK_STENCIL_OP_DECREMENT_AND_CLAMP,
	VK_STENCIL_OP_INVERT,
	VK_STENCIL_OP_INCREMENT_AND_WRAP,
	VK_STENCIL_OP_DECREMENT_AND_WRAP
};

constexpr std::array<VkBlendFactor, 11> blendFactors = {
	VK_BLEND_FACTOR_ZERO,
	VK_BLEND_FACTOR_ONE,
	VK_BLEND_FACTOR_DST_COLOR,
	VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
	VK_BLEND_FACTOR_SRC_ALPHA,
	VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
	VK_BLEND_FACTOR_DST_ALPHA,
	VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
	VK_BLEND_FACTOR_SRC_ALPHA_SATURATE,
	VK_BLEND_FACTOR_SRC_COLOR,
	VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR
};

constexpr std::array<VkBlendOp, 5> blendOps = {
	VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_MIN, VK_BLEND_OP_MAX
};

constexpr VkColorComponentFlags rgb = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
} // namespace

VkPipelineDepthStencilStateCreateInfo ShadowState::DepthStencilState() const
{
	VkPipelineDepthStencilStateCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	info.depthTestEnable = depthTest;
	info.depthWriteEnable = depthWrites;
	info.depthCompareOp = depthCompare;
	info.stencilTestEnable = stencilTest;
	info.front = stencil;
	info.back = stencil;
	return info;
}

VkPipelineRasterizationStateCreateInfo ShadowState::RasterizationState(VkFrontFace frontFace) const
{
	VkPipelineRasterizationStateCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	info.polygonMode = polygonMode;
	info.cullMode = culling ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
	info.frontFace = frontFace;
	info.depthBiasEnable = polygonOffset != SHADER_POLYOFFSET_DISABLE;
	info.lineWidth = 1.0f;
	return info;
}

VkPipelineColorBlendAttachmentState ShadowState::ColorBlendAttachment() const
{
	VkPipelineColorBlendAttachmentState result = blend;
	if (!separateAlpha)
	{
		result.srcAlphaBlendFactor = result.srcColorBlendFactor;
		result.dstAlphaBlendFactor = result.dstColorBlendFactor;
		result.alphaBlendOp = result.colorBlendOp;
	}
	return result;
}

void VulkanShaderShadow::DepthFunc(ShaderDepthFunc_t func)
{
	state_.depthCompare = compareOps.at(func);
}

void VulkanShaderShadow::StencilFunc(ShaderStencilFunc_t func)
{
	state_.stencil.compareOp = compareOps.at(func);
}

void VulkanShaderShadow::StencilPassOp(ShaderStencilOp_t op)
{
	state_.stencil.passOp = stencilOps.at(op);
}

void VulkanShaderShadow::StencilFailOp(ShaderStencilOp_t op)
{
	state_.stencil.failOp = stencilOps.at(op);
}

void VulkanShaderShadow::StencilDepthFailOp(ShaderStencilOp_t op)
{
	state_.stencil.depthFailOp = stencilOps.at(op);
}

void VulkanShaderShadow::EnableColorWrites(bool enabled)
{
	state_.blend.colorWriteMask = (state_.blend.colorWriteMask & ~rgb) | (enabled ? rgb : 0u);
}

void VulkanShaderShadow::EnableAlphaWrites(bool enabled)
{
	constexpr VkColorComponentFlags alpha = VK_COLOR_COMPONENT_A_BIT;
	state_.blend.colorWriteMask = (state_.blend.colorWriteMask & ~alpha) | (enabled ? alpha : 0u);
}

void VulkanShaderShadow::BlendFunc(ShaderBlendFactor_t source, ShaderBlendFactor_t destination)
{
	state_.blend.srcColorBlendFactor = blendFactors.at(source);
	state_.blend.dstColorBlendFactor = blendFactors.at(destination);
}

void VulkanShaderShadow::BlendFuncSeparateAlpha(ShaderBlendFactor_t source, ShaderBlendFactor_t destination)
{
	state_.blend.srcAlphaBlendFactor = blendFactors.at(source);
	state_.blend.dstAlphaBlendFactor = blendFactors.at(destination);
}

void VulkanShaderShadow::BlendOp(ShaderBlendOp_t op)
{
	state_.blend.colorBlendOp = blendOps.at(op);
}

void VulkanShaderShadow::BlendOpSeparateAlpha(ShaderBlendOp_t op)
{
	state_.blend.alphaBlendOp = blendOps.at(op);
}

void VulkanShaderShadow::AlphaFunc(ShaderAlphaFunc_t func, float reference)
{
	state_.alphaCompare = compareOps.at(func);
	state_.alphaReference = std::clamp(reference, 0.0f, 1.0f);
}

void VulkanShaderShadow::PolyMode(ShaderPolyModeFace_t face, ShaderPolyMode_t mode)
{
	// Match the single fill mode of the original PC backend.
	if (face != SHADER_POLYMODEFACE_BACK)
	{
		constexpr std::array<VkPolygonMode, 3> modes = {
			VK_POLYGON_MODE_POINT, VK_POLYGON_MODE_LINE, VK_POLYGON_MODE_FILL
		};
		state_.polygonMode = modes.at(mode);
	}
}

void VulkanShaderShadow::VertexShaderVertexFormat(unsigned int flags, int texCoordCount,
	int *texCoordDimensions, int userDataSize)
{
	if (texCoordCount < 0 || texCoordCount > VERTEX_MAX_TEXTURE_COORDINATES || userDataSize < 0 || userDataSize > 4)
		throw std::invalid_argument("Invalid Source shader vertex format");
	// Meshes own bone index selection and may request an exact stream layout when allocated.
	VertexFormat_t format = (flags & ~(VERTEX_BONE_INDEX | VERTEX_FORMAT_USE_EXACT_FORMAT)) |
		VERTEX_FORMAT_VERTEX_SHADER | VERTEX_USERDATA_SIZE(userDataSize);
	for (int i = 0; i < texCoordCount; ++i)
	{
		const int dimensions = texCoordDimensions ? texCoordDimensions[i] : 2;
		if (dimensions < 0 || dimensions > 4)
			throw std::invalid_argument("Invalid Source texture coordinate size");
		format |= VERTEX_TEXCOORD_SIZE(i, dimensions);
	}
	state_.vertexFormat = format;
}

void VulkanShaderShadow::SetVertexShader(const char *name, int staticCombo)
{
	state_.vertexShader = {name ? name : "", staticCombo};
}

void VulkanShaderShadow::SetPixelShader(const char *name, int staticCombo)
{
	state_.pixelShader = {name ? name : "", staticCombo};
}

void VulkanShaderShadow::CustomTextureOperation(TextureStage_t stage, ShaderTexChannel_t channel,
	ShaderTexOp_t op, ShaderTexArg_t first, ShaderTexArg_t second)
{
	state_.textureStages.at(stage).operations.at(channel) = {op, first, second};
}
} // namespace sourcevk
