#include "vulkanvertex.h"

#include <array>
#include <stdexcept>

#include "../vertexdesc.h"

namespace sourcevk
{
VertexInput DescribeVertexInput(VertexFormat_t meshFormat, VertexFormat_t shaderFormat)
{
	constexpr unsigned int supportedFields = VERTEX_POSITION | VERTEX_COLOR | VERTEX_NORMAL;
	if ((shaderFormat & VERTEX_FORMAT_FIELD_MASK & ~supportedFields) || UserDataSize(shaderFormat))
		throw std::invalid_argument("Vulkan shader requests an unsupported vertex input");
	if (UserDataSize(meshFormat) > 4)
		throw std::invalid_argument("Invalid Source mesh user data size");
	for (int stage = 0; stage < VERTEX_MAX_TEXTURE_COORDINATES; ++stage)
	{
		const int meshSize = TexCoordSize(stage, meshFormat);
		if (meshSize < TexCoordSize(stage, shaderFormat) || meshSize > 4)
			throw std::invalid_argument("The Source mesh has incompatible texture coordinates");
	}

	// The engine's descriptor computes addresses relative to the vertex base.
	// Use a real aligned vertex for the calculation and read only the offsets.
	alignas(32) unsigned char storage[256];
	VertexDesc_t desc{};
	ComputeVertexDesc(storage, meshFormat, desc);

	VertexInput input;
	input.binding = {0, static_cast<uint32_t>(desc.m_ActualVertexSize), VK_VERTEX_INPUT_RATE_VERTEX};
	const auto addAttribute = [&](uint32_t location, VkFormat format, const void *address, int stride)
	{
		if (stride == 0)
			throw std::invalid_argument("The Source mesh is missing a Vulkan shader input");
		const auto offset = static_cast<const unsigned char *>(address) - storage;
		input.attributes.push_back({location, 0, format, static_cast<uint32_t>(offset)});
	};

	if (shaderFormat & VERTEX_POSITION)
		addAttribute(PositionLocation, VK_FORMAT_R32G32B32_SFLOAT, desc.m_pPosition, desc.m_VertexSize_Position);
#ifdef OPENGL_SWAP_COLORS
	constexpr VkFormat colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
#else
	constexpr VkFormat colorFormat = VK_FORMAT_B8G8R8A8_UNORM;
#endif
	if (shaderFormat & VERTEX_COLOR)
		addAttribute(ColorLocation, colorFormat, desc.m_pColor, desc.m_VertexSize_Color);
	if (shaderFormat & VERTEX_NORMAL)
	{
		if (meshFormat & VERTEX_FORMAT_COMPRESSED)
			throw std::invalid_argument("Vulkan normals require an uncompressed Source mesh");
		addAttribute(NormalLocation, VK_FORMAT_R32G32B32_SFLOAT, desc.m_pNormal, desc.m_VertexSize_Normal);
	}

	constexpr std::array<VkFormat, 4> floatFormats = {
		VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT
	};
	for (int stage = 0; stage < VERTEX_MAX_TEXTURE_COORDINATES; ++stage)
	{
		const int shaderSize = TexCoordSize(stage, shaderFormat);
		if (shaderSize == 0)
			continue;
		const int meshSize = TexCoordSize(stage, meshFormat);
		addAttribute(TexCoordLocation + stage, floatFormats[meshSize - 1], desc.m_pTexCoord[stage], desc.m_VertexSize_TexCoord[stage]);
	}
	return input;
}
} // namespace sourcevk
