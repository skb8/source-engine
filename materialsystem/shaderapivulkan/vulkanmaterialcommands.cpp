#include "vulkanmaterialcommands.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include "shaderapi/commandbuffer.h"

namespace sourcevk
{
namespace
{
class CommandReader
{
public:
	explicit CommandReader(MaterialCommandSpan span) : span_(span)
	{
		if (!span.data || !span.size)
			throw std::invalid_argument("Empty Source material command stream");
	}

	const unsigned char *Take(size_t bytes)
	{
		if (bytes > span_.size - position_)
			throw std::invalid_argument("Truncated Source material command stream");
		const auto *data = static_cast<const unsigned char *>(span_.data) + position_;
		position_ += bytes;
		return data;
	}

	template <typename T>
	T Read()
	{
		T result;
		std::memcpy(&result, Take(sizeof(T)), sizeof(T));
		return result;
	}

private:
	MaterialCommandSpan span_;
	size_t position_ = 0;
};

MaterialCommandSpan FindTarget(uintptr_t target, MaterialCommandSpan entry,
	std::initializer_list<MaterialCommandSpan> fragments)
{
	const auto find = [target](MaterialCommandSpan span) -> MaterialCommandSpan
	{
		const auto base = reinterpret_cast<uintptr_t>(span.data);
		if (!span.data || target < base || target - base >= span.size)
			return {nullptr, 0};
		const size_t offset = static_cast<size_t>(target - base);
		return {static_cast<const unsigned char *>(span.data) + offset, span.size - offset};
	};

	const auto first = find(entry);
	if (first.data)
		return first;
	for (const auto fragment : fragments)
	{
		const auto result = find(fragment);
		if (result.data)
			return result;
	}
	throw std::invalid_argument("Source material command target is outside the supplied streams");
}
} // namespace

VulkanMaterialCommands VulkanMaterialCommands::Compile(MaterialCommandSpan entry,
	std::initializer_list<MaterialCommandSpan> fragments)
{
	VulkanMaterialCommands result;
	CommandReader reader(entry);
	std::vector<CommandReader> returns;
	returns.reserve(20);
	for (size_t step = 0; step < 65536; ++step)
	{
		const int opcode = reader.Read<int>();
		switch (opcode)
		{
		case CBCMD_END:
			if (returns.empty())
				return result;
			reader = returns.back();
			returns.pop_back();
			break;
		case CBCMD_JUMP:
		case CBCMD_JSR:
		{
			const auto target = FindTarget(reader.Read<uintptr_t>(), entry, fragments);
			if (opcode == CBCMD_JSR)
			{
				if (returns.size() == 20)
					throw std::invalid_argument("Source material command call stack overflow");
				returns.push_back(reader);
			}
			reader = CommandReader(target);
			break;
		}
		case CBCMD_SET_VERTEX_SHADER_FLOAT_CONST:
		case CBCMD_SET_PIXEL_SHADER_FLOAT_CONST:
		{
			const bool vertex = opcode == CBCMD_SET_VERTEX_SHADER_FLOAT_CONST;
			const int capacity = vertex ? VertexRegisters{}.size() : PixelRegisters{}.size();
			const int first = reader.Read<int>();
			const int count = reader.Read<int>();
			if (first < 0 || count < 0 || first > capacity || count > capacity - first)
				throw std::invalid_argument("Invalid Source material constant register range");
			const size_t offset = result.constants_.size();
			if (count)
			{
				const size_t bytes = sizeof(FloatRegister) * count;
				const auto *data = reader.Take(bytes);
				result.constants_.resize(offset + count);
				std::memcpy(result.constants_.data() + offset, data, bytes);
				result.commands_.push_back({vertex ? Operation::VertexConstants : Operation::PixelConstants,
					static_cast<size_t>(first), offset, static_cast<size_t>(count), {}});
			}
			break;
		}
		case CBCMD_BIND_STANDARD_TEXTURE:
		case CBCMD_BIND_SHADERAPI_TEXTURE_HANDLE:
		{
			const int sampler = reader.Read<int>();
			if (sampler < 0 || sampler > SHADER_SAMPLER15)
				throw std::invalid_argument("Invalid Source material sampler index");
			MaterialTextureBinding binding;
			if (opcode == CBCMD_BIND_STANDARD_TEXTURE)
			{
				const int id = reader.Read<int>();
				if (id < 0 || id >= TEXTURE_MAX_STD_TEXTURES)
					throw std::invalid_argument("Invalid Source standard texture index");
				binding = {MaterialTextureBinding::Kind::Standard, id};
			}
			else
				binding = {MaterialTextureBinding::Kind::Handle, reader.Read<ShaderAPITextureHandle_t>()};
			result.commands_.push_back({Operation::Texture, static_cast<size_t>(sampler), 0, 0, binding});
			break;
		}
		case CBCMD_SET_VSHINDEX:
		case CBCMD_SET_PSHINDEX:
		{
			const int index = reader.Read<int>();
			if (index < 0)
				throw std::invalid_argument("Invalid Source dynamic shader combo index");
			result.commands_.push_back({opcode == CBCMD_SET_VSHINDEX ? Operation::VertexCombo : Operation::PixelCombo,
				static_cast<size_t>(index), 0, 0, {}});
			break;
		}
		default:
			throw std::invalid_argument("Unsupported Vulkan material command " + std::to_string(opcode));
		}
	}
	throw std::invalid_argument("Source material command stream exceeded the execution limit");
}

void VulkanMaterialCommands::Apply(DynamicMaterialState &state) const
{
	for (const auto &command : commands_)
	{
		switch (command.operation)
		{
		case Operation::VertexConstants:
			std::copy_n(constants_.data() + command.offset, command.count, state.vertexConstants.data() + command.destination);
			break;
		case Operation::PixelConstants:
			std::copy_n(constants_.data() + command.offset, command.count, state.pixelConstants.data() + command.destination);
			break;
		case Operation::Texture:
			state.textures[command.destination] = command.texture;
			break;
		case Operation::VertexCombo:
			state.vertexCombo = static_cast<int>(command.destination);
			break;
		case Operation::PixelCombo:
			state.pixelCombo = static_cast<int>(command.destination);
			break;
		}
	}
}
} // namespace sourcevk
