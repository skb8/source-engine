#include "vulkanshadermodule.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <spawn.h>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace sourcevk
{
namespace
{
constexpr uint32_t SpirvMagic = 0x07230203;
constexpr size_t SpirvHeaderWords = 5;

struct ShaderFiles
{
	explicit ShaderFiles(const char *temporaryDirectory)
	{
		std::string pattern = std::string(temporaryDirectory) + "/source-vulkan-shader-XXXXXX";
		const char *result = mkdtemp(pattern.data());
		if (!result)
			throw std::runtime_error("Cannot create DXC temporary directory");
		directory = std::move(pattern);
		source = directory + "/shader.hlsl";
		output = directory + "/shader.spv";
	}

	~ShaderFiles()
	{
		unlink(output.c_str());
		unlink(source.c_str());
		rmdir(directory.c_str());
	}

	std::string directory;
	std::string source;
	std::string output;
};

uint32_t ExecutionModel(VkShaderStageFlagBits stage)
{
	switch (stage)
	{
	case VK_SHADER_STAGE_VERTEX_BIT: return 0;
	case VK_SHADER_STAGE_GEOMETRY_BIT: return 3;
	case VK_SHADER_STAGE_FRAGMENT_BIT: return 4;
	default: throw std::invalid_argument("Unsupported Vulkan shader stage");
	}
}

bool HasStage(const std::vector<uint32_t> &words, uint32_t executionModel)
{
	bool matches = false;
	for (size_t i = SpirvHeaderWords; i < words.size();)
	{
		const uint32_t length = words[i] >> 16;
		constexpr uint32_t opEntryPoint = 15;
		if (length == 0 || length > words.size() - i)
			return false;
		if ((words[i] & 0xFFFFu) == opEntryPoint && length >= 4 && words[i + 1] == executionModel)
			matches = true;
		i += length;
	}
	return matches;
}
} // namespace

SpirvShaderBuffer::SpirvShaderBuffer(const std::string &path)
{
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	const std::streamoff bytes = file.tellg();
	constexpr std::streamoff wordBytes = sizeof(uint32_t);
	if (bytes < static_cast<std::streamoff>(SpirvHeaderWords) * wordBytes || bytes % wordBytes)
		throw std::runtime_error("Invalid SPIR-V size in " + path);
	words_.resize(static_cast<size_t>(bytes / wordBytes));
	if (!file.seekg(0) || !file.read(reinterpret_cast<char *>(words_.data()), bytes) || words_[0] != SpirvMagic)
		throw std::runtime_error("Cannot read SPIR-V from " + path);
}

std::unique_ptr<SpirvShaderBuffer> CompileHlsl(const char *source, size_t size, const char *profile)
{
	if (!source || !size || !profile || (std::strncmp(profile, "vs_6_", 5) != 0 &&
		std::strncmp(profile, "ps_6_", 5) != 0 && std::strncmp(profile, "gs_6_", 5) != 0))
		throw std::invalid_argument("Runtime Vulkan shader compilation requires HLSL with an explicit Shader Model 6 profile");

	const char *temporaryDirectory = std::getenv("TMPDIR");
	ShaderFiles files(temporaryDirectory && *temporaryDirectory ? temporaryDirectory : "/tmp");
	{
		std::ofstream stream(files.source, std::ios::binary);
		stream.write(source, size);
		stream.close();
		if (!stream)
			throw std::runtime_error("Cannot write DXC input");
	}
	std::array<std::string, 10> args = {
		"dxc", "-spirv", "-fspv-target-env=vulkan1.3", "-T", profile, "-E", "main", "-Fo", files.output, files.source
	};
	std::array<char *, 11> argv{};
	for (size_t i = 0; i < args.size(); ++i)
		argv[i] = args[i].data();

	pid_t child;
	const int error = posix_spawnp(&child, argv[0], nullptr, nullptr, argv.data(), environ);
	if (error)
		throw std::runtime_error(std::string("Cannot start DXC: ") + std::strerror(error));
	int status;
	pid_t result;
	do
		result = waitpid(child, &status, 0);
	while (result == -1 && errno == EINTR);
	if (result != child || !WIFEXITED(status) || WEXITSTATUS(status))
		throw std::runtime_error("DXC failed to compile the Vulkan shader");
	return std::make_unique<SpirvShaderBuffer>(files.output);
}

VulkanShaderModule::VulkanShaderModule(VkDevice device, const IShaderBuffer &buffer, VkShaderStageFlagBits stage)
	: device_(device)
{
	const size_t size = buffer.GetSize();
	if (!buffer.GetBits() || size < SpirvHeaderWords * sizeof(uint32_t) || size % sizeof(uint32_t))
		throw std::invalid_argument("Invalid Vulkan shader bytecode length");

	std::vector<uint32_t> words(size / sizeof(uint32_t));
	std::memcpy(words.data(), buffer.GetBits(), size);
	if (words[0] != SpirvMagic || !HasStage(words, ExecutionModel(stage)))
		throw std::invalid_argument("SPIR-V does not contain the requested shader stage");

	VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	info.codeSize = size;
	info.pCode = words.data();
	Check(vkCreateShaderModule(device_, &info, nullptr, &shader_), "vkCreateShaderModule");
}

VulkanShaderModule::~VulkanShaderModule()
{
	vkDestroyShaderModule(device_, shader_, nullptr);
}
} // namespace sourcevk
