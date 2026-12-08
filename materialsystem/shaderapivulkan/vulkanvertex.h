#ifndef SOURCE_SHADERAPIVULKAN_VULKANVERTEX_H
#define SOURCE_SHADERAPIVULKAN_VULKANVERTEX_H

#include <vulkan/vulkan.h>

#include <vector>

#include "materialsystem/imesh.h"

namespace sourcevk
{
// Fixed locations shared by the Vulkan HLSL ports.
constexpr uint32_t PositionLocation = 0;
constexpr uint32_t ColorLocation = 1;
constexpr uint32_t TexCoordLocation = 2;
constexpr uint32_t NormalLocation = TexCoordLocation + VERTEX_MAX_TEXTURE_COORDINATES;

struct VertexInput
{
	VkVertexInputBindingDescription binding;
	std::vector<VkVertexInputAttributeDescription> attributes;
};

// Build bindings for the shader's declared inputs using the offsets of the allocated mesh.
VertexInput DescribeVertexInput(VertexFormat_t meshFormat, VertexFormat_t shaderFormat);
} // namespace sourcevk

#endif
