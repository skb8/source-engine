#include "vulkandevice.h"

#include <SDL.h>
#include <SDL_vulkan.h>

#include <charconv>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>

namespace
{
using sourcevk::Check;

struct Vertex
{
	float position[2];
	float color[3];
};

struct Triangle
{
	Vertex vertices[3];
	uint16_t indices[3];
};

constexpr Triangle triangle = {
	{{{0.0f, -0.65f}, {1.0f, 0.1f, 0.05f}},
	 {{0.65f, 0.55f}, {0.05f, 1.0f, 0.1f}},
	 {{-0.65f, 0.55f}, {0.1f, 0.05f, 1.0f}}},
	{0, 1, 2}
};

struct Buffer
{
	VmaAllocator allocator;
	VkBuffer handle = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;

	explicit Buffer(VmaAllocator allocator) : allocator(allocator) {}
	Buffer(const Buffer &) = delete;
	Buffer &operator=(const Buffer &) = delete;
	~Buffer() { vmaDestroyBuffer(allocator, handle, allocation); }
};

struct UploadCommands
{
	VkDevice device;
	VkCommandPool pool = VK_NULL_HANDLE;
	VkFence completed = VK_NULL_HANDLE;

	~UploadCommands()
	{
		vkDestroyFence(device, completed, nullptr);
		vkDestroyCommandPool(device, pool, nullptr);
	}
};

void UploadTriangle(sourcevk::VulkanDevice &device, Buffer &mesh)
{
	Buffer staging(device.Allocator());
	VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size = sizeof(triangle);
	info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	VmaAllocationCreateInfo hostMemory{};
	hostMemory.usage = VMA_MEMORY_USAGE_AUTO;
	hostMemory.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VmaAllocationInfo mapping;
	Check(vmaCreateBuffer(device.Allocator(), &info, &hostMemory, &staging.handle, &staging.allocation, &mapping),
		"vmaCreateBuffer (staging)");
	std::memcpy(mapping.pMappedData, &triangle, sizeof(triangle));
	Check(vmaFlushAllocation(device.Allocator(), staging.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");

	info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
	VmaAllocationCreateInfo gpuMemory{};
	gpuMemory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	Check(vmaCreateBuffer(device.Allocator(), &info, &gpuMemory, &mesh.handle, &mesh.allocation, nullptr),
		"vmaCreateBuffer (geometry)");

	UploadCommands upload{device.Device()};
	VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
	poolInfo.queueFamilyIndex = device.GraphicsQueueFamily();
	Check(vkCreateCommandPool(upload.device, &poolInfo, nullptr, &upload.pool), "vkCreateCommandPool (upload)");
	VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	allocation.commandPool = upload.pool;
	allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	allocation.commandBufferCount = 1;
	VkCommandBuffer commands;
	Check(vkAllocateCommandBuffers(upload.device, &allocation, &commands), "vkAllocateCommandBuffers (upload)");
	VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	Check(vkBeginCommandBuffer(commands, &begin), "vkBeginCommandBuffer (upload)");
	const VkBufferCopy copy{0, 0, sizeof(triangle)};
	vkCmdCopyBuffer(commands, staging.handle, mesh.handle, 1, &copy);

	VkBufferMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = mesh.handle;
	barrier.size = VK_WHOLE_SIZE;
	VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
	dependency.bufferMemoryBarrierCount = 1;
	dependency.pBufferMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2(commands, &dependency);
	Check(vkEndCommandBuffer(commands), "vkEndCommandBuffer (upload)");

	VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	Check(vkCreateFence(upload.device, &fence, nullptr, &upload.completed), "vkCreateFence (upload)");
	VkCommandBufferSubmitInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
	commandInfo.commandBuffer = commands;
	VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
	submit.commandBufferInfoCount = 1;
	submit.pCommandBufferInfos = &commandInfo;
	Check(vkQueueSubmit2(device.GraphicsQueue(), 1, &submit, upload.completed), "vkQueueSubmit2 (upload)");
	Check(vkWaitForFences(upload.device, 1, &upload.completed, VK_TRUE, UINT64_MAX), "vkWaitForFences (upload)");
}

struct ShaderModule
{
	VkDevice device;
	VkShaderModule handle = VK_NULL_HANDLE;

	ShaderModule(VkDevice device, const std::string &path) : device(device)
	{
		std::ifstream file(path, std::ios::binary | std::ios::ate);
		const std::streamoff size = file.tellg();
		constexpr std::streamoff wordSize = sizeof(uint32_t);
		if (size < 5 * wordSize || size % wordSize != 0)
			throw std::runtime_error("Invalid SPIR-V size in " + path);
		std::vector<uint32_t> words(static_cast<size_t>(size) / sizeof(uint32_t));
		if (!file.seekg(0) || !file.read(reinterpret_cast<char *>(words.data()), size) || words[0] != 0x07230203)
			throw std::runtime_error("Cannot read SPIR-V from " + path);
		VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
		info.codeSize = static_cast<size_t>(size);
		info.pCode = words.data();
		Check(vkCreateShaderModule(device, &info, nullptr, &handle), "vkCreateShaderModule");
	}

	ShaderModule(const ShaderModule &) = delete;
	ShaderModule &operator=(const ShaderModule &) = delete;
	~ShaderModule() { vkDestroyShaderModule(device, handle, nullptr); }
};

class TriangleRenderer
{
public:
	TriangleRenderer(sourcevk::VulkanDevice &device, const std::string &shaderPath)
		: device_(device), mesh_(device.Allocator()),
		  vertex_(device.Device(), shaderPath + "triangle_vs.spv"),
		  pixel_(device.Device(), shaderPath + "triangle_ps.spv")
	{
		UploadTriangle(device_, mesh_);
		VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		Check(vkCreatePipelineLayout(device_.Device(), &info, nullptr, &layout_), "vkCreatePipelineLayout");
	}

	~TriangleRenderer()
	{
		vkDeviceWaitIdle(device_.Device());
		vkDestroyPipeline(device_.Device(), pipeline_, nullptr);
		vkDestroyPipelineLayout(device_.Device(), layout_, nullptr);
	}

	void Draw(const sourcevk::VulkanDevice::Frame &frame)
	{
		if (colorFormat_ != frame.colorFormat)
			CreatePipeline(frame.colorFormat);

		const VkViewport viewport{0.0f, 0.0f, static_cast<float>(frame.extent.width),
			static_cast<float>(frame.extent.height), 0.0f, 1.0f};
		const VkRect2D scissor{{0, 0}, frame.extent};
		const VkDeviceSize offset = offsetof(Triangle, vertices);
		vkCmdBindPipeline(frame.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
		vkCmdSetViewport(frame.commands, 0, 1, &viewport);
		vkCmdSetScissor(frame.commands, 0, 1, &scissor);
		vkCmdBindVertexBuffers(frame.commands, 0, 1, &mesh_.handle, &offset);
		vkCmdBindIndexBuffer(frame.commands, mesh_.handle, offsetof(Triangle, indices), VK_INDEX_TYPE_UINT16);
		vkCmdDrawIndexed(frame.commands, 3, 1, 0, 0, 0);
	}

private:
	void CreatePipeline(VkFormat format)
	{
		const VkPipelineShaderStageCreateInfo stages[] = {
			{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex_.handle, "VSMain", nullptr},
			{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, pixel_.handle, "PSMain", nullptr},
		};
		const VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
		const VkVertexInputAttributeDescription attributes[] = {
			{0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, position)},
			{1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, color)},
		};
		VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
		input.vertexBindingDescriptionCount = 1;
		input.pVertexBindingDescriptions = &binding;
		input.vertexAttributeDescriptionCount = 2;
		input.pVertexAttributeDescriptions = attributes;
		VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
		assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
		viewport.viewportCount = 1;
		viewport.scissorCount = 1;
		VkPipelineRasterizationStateCreateInfo rasterization{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
		rasterization.polygonMode = VK_POLYGON_MODE_FILL;
		rasterization.lineWidth = 1.0f;
		VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
		multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
		VkPipelineColorBlendAttachmentState attachment{};
		attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
			VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
		VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
		blend.attachmentCount = 1;
		blend.pAttachments = &attachment;
		const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
		VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
		dynamic.dynamicStateCount = 2;
		dynamic.pDynamicStates = states;
		VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
		rendering.colorAttachmentCount = 1;
		rendering.pColorAttachmentFormats = &format;

		VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
		info.stageCount = 2;
		info.pStages = stages;
		info.pVertexInputState = &input;
		info.pInputAssemblyState = &assembly;
		info.pViewportState = &viewport;
		info.pRasterizationState = &rasterization;
		info.pMultisampleState = &multisample;
		info.pColorBlendState = &blend;
		info.pDynamicState = &dynamic;
		info.layout = layout_;
		VkPipeline replacement = VK_NULL_HANDLE;
		Check(vkCreateGraphicsPipelines(device_.Device(), device_.PipelineCache(), 1, &info, nullptr, &replacement),
			"vkCreateGraphicsPipelines");
		// If the format changed, the device already retired the prior swapchain.
		vkDestroyPipeline(device_.Device(), pipeline_, nullptr);
		pipeline_ = replacement;
		colorFormat_ = format;
	}

	sourcevk::VulkanDevice &device_;
	Buffer mesh_;
	ShaderModule vertex_;
	ShaderModule pixel_;
	VkPipelineLayout layout_ = VK_NULL_HANDLE;
	VkPipeline pipeline_ = VK_NULL_HANDLE;
	VkFormat colorFormat_ = VK_FORMAT_UNDEFINED;
};

struct SdlVideo
{
	explicit SdlVideo(bool headless)
	{
		if (SDL_Init(headless ? 0 : SDL_INIT_VIDEO) != 0)
			throw std::runtime_error(SDL_GetError());
	}
	~SdlVideo() { SDL_Quit(); }
};

void Run(bool headless, std::atomic_uint *validationErrors, unsigned frameLimit)
{
	SdlVideo video(headless);
	std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(nullptr, SDL_DestroyWindow);
	if (!headless)
	{
		window.reset(SDL_CreateWindow("Source Engine Vulkan", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
			960, 540, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI));
		if (!window)
			throw std::runtime_error(SDL_GetError());
	}

	sourcevk::VulkanDevice device;
	device.Initialize(window.get(), validationErrors);
	std::unique_ptr<char, decltype(&SDL_free)> shaderPath(SDL_GetBasePath(), SDL_free);
	if (!shaderPath)
		throw std::runtime_error(SDL_GetError());
	TriangleRenderer renderer(device, shaderPath.get());

	const VkClearColorValue clear{{0.015f, 0.025f, 0.05f, 1.0f}};
	unsigned frames = 0;
	while (frameLimit == 0 || frames < frameLimit)
	{
		VkExtent2D drawableExtent = {960, 540};
		if (window)
		{
			SDL_Event event;
			while (SDL_PollEvent(&event))
			{
				if (event.type == SDL_QUIT || (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE))
					return;
			}
			int width = 0;
			int height = 0;
			if (!(SDL_GetWindowFlags(window.get()) & SDL_WINDOW_MINIMIZED))
				SDL_Vulkan_GetDrawableSize(window.get(), &width, &height);
			drawableExtent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
		}
		else if (frames >= frameLimit / 2)
		{
			// Exercise swapchain replacement as part of the headless smoke run.
			drawableExtent = {640, 480};
		}

		sourcevk::VulkanDevice::Frame frame;
		if (device.BeginFrame(drawableExtent, clear, frame))
		{
			renderer.Draw(frame);
			device.Present();
			++frames;
		}
		else
			SDL_Delay(16);
	}
	std::printf("Submitted %u Vulkan frames\n", frames);
}
} // namespace

int main(int argc, char **argv)
{
	try
	{
		bool validation = false;
		bool headless = false;
		unsigned frames = 0;
		for (int i = 1; i < argc; ++i)
		{
			if (std::strcmp(argv[i], "--validate") == 0)
				validation = true;
			else if (std::strcmp(argv[i], "--headless") == 0)
				headless = true;
			else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
			{
				const char *value = argv[++i];
				const char *end = value + std::strlen(value);
				const auto parsed = std::from_chars(value, end, frames);
				if (parsed.ec != std::errc{} || parsed.ptr != end || frames == 0)
					throw std::runtime_error("--frames requires a positive integer");
			}
			else
				throw std::runtime_error("Usage: vulkan_smoke [--validate] [--headless] [--frames N]");
		}
		if (headless && frames == 0)
			frames = 120;
		std::atomic_uint validationErrors{0};
		Run(headless, validation ? &validationErrors : nullptr, frames);
		if (validationErrors.load(std::memory_order_relaxed) != 0)
			throw std::runtime_error("Vulkan Validation Layers reported errors");
		return 0;
	}
	catch (const std::exception &error)
	{
		std::fprintf(stderr, "%s\n", error.what());
		return 1;
	}
}
