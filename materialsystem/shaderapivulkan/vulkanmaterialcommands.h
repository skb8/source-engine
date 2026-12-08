#ifndef SOURCE_SHADERAPIVULKAN_VULKANMATERIALCOMMANDS_H
#define SOURCE_SHADERAPIVULKAN_VULKANMATERIALCOMMANDS_H

#include <array>
#include <cstddef>
#include <initializer_list>
#include <vector>

#include "shaderapi/ishaderapi.h"

namespace sourcevk
{
using FloatRegister = std::array<float, 4>;
using VertexRegisters = std::array<FloatRegister, 256>;
using PixelRegisters = std::array<FloatRegister, 224>;

struct MaterialTextureBinding
{
	enum class Kind { Unbound, Handle, Standard };
	Kind kind = Kind::Unbound;
	ShaderAPITextureHandle_t id = 0;
};

struct DynamicMaterialState
{
	VertexRegisters vertexConstants{};
	PixelRegisters pixelConstants{};
	std::array<MaterialTextureBinding, SHADER_SAMPLER15 + 1> textures{};
	int vertexCombo = 0;
	int pixelCombo = 0;
};

struct MaterialCommandSpan
{
	const void *data;
	size_t size;
};

class VulkanMaterialCommands
{
public:
	// Copies command operands and resolves jumps and calls before any draw state changes.
	// All referenced streams must be supplied with their bounds.
	static VulkanMaterialCommands Compile(MaterialCommandSpan entry,
		std::initializer_list<MaterialCommandSpan> fragments = {});
	void Apply(DynamicMaterialState &state) const;

private:
	enum class Operation { VertexConstants, PixelConstants, Texture, VertexCombo, PixelCombo };
	struct Command
	{
		Operation operation;
		size_t destination;
		size_t offset = 0;
		size_t count = 0;
		MaterialTextureBinding texture;
	};

	std::vector<Command> commands_;
	std::vector<FloatRegister> constants_;
};
} // namespace sourcevk

#endif
