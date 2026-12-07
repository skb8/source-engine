#include "vulkandevice.h"
#include "vulkanshadow.h"
#include "vulkanvertex.h"
#include "vulkantexture.h"
#include "vulkanupload.h"
#include "../vertexdesc.h"

#include <SDL.h>
#include <SDL_vulkan.h>

#include "vtf/vtf.h"

#include <algorithm>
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

constexpr unsigned int vertexFlags = VERTEX_POSITION | VERTEX_COLOR;

std::vector<unsigned char> MakeTriangle(VertexFormat_t format)
{
	constexpr float positions[][3] = {{0.0f, -0.65f, 0.5f}, {0.65f, 0.55f, 0.5f}, {-0.65f, 0.55f, 0.5f}};
	constexpr float texCoords[][2] = {{0.5f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
	constexpr unsigned char colors[][4] = {{255, 26, 13, 255}, {13, 255, 26, 255}, {26, 13, 255, 255}};
	const auto stride = sourcevk::DescribeVertexInput(format, format).binding.stride;
	std::vector<unsigned char> bytes(3 * stride);
	for (uint32_t i = 0; i < 3; ++i)
	{
		VertexDesc_t desc{};
		ComputeVertexDesc(bytes.data() + i * stride, format, desc);
		std::memcpy(desc.m_pPosition, positions[i], sizeof(positions[i]));
		std::memcpy(desc.m_pTexCoord[0], texCoords[i], sizeof(texCoords[i]));
		std::memcpy(desc.m_pColor, colors[i], sizeof(colors[i]));
#ifndef OPENGL_SWAP_COLORS
		std::swap(desc.m_pColor[0], desc.m_pColor[2]);
#endif
	}
	return bytes;
}

sourcevk::ShadowState MakeShadowState()
{
	sourcevk::VulkanShaderShadow shadow;
	IShaderShadow &api = shadow;
	api.VertexShaderVertexFormat(vertexFlags, 1, nullptr, 0);
	api.SetVertexShader("unlitgeneric_vs20", 8);
	api.SetPixelShader("unlitgeneric_ps20b", 0);
	api.EnableTexture(SHADER_SAMPLER0, true);
	api.EnableSRGBRead(SHADER_SAMPLER0, true);
	api.EnableCulling(false);
	api.EnableAlphaWrites(true);
	api.EnableSRGBWrite(true);
	return shadow.State();
}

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

void UploadTriangle(sourcevk::VulkanDevice &device, Buffer &mesh, const std::vector<unsigned char> &vertices)
{
	constexpr uint16_t indices[] = {0, 1, 2};
	sourcevk::StagingBuffer staging(device.Allocator());
	const VkDeviceSize totalBytes = vertices.size() + sizeof(indices);
	unsigned char *mapped = staging.Create(totalBytes);
	std::memcpy(mapped, vertices.data(), vertices.size());
	std::memcpy(mapped + vertices.size(), indices, sizeof(indices));
	staging.Flush();

	VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size = totalBytes;
	info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
	VmaAllocationCreateInfo gpuMemory{};
	gpuMemory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	Check(vmaCreateBuffer(device.Allocator(), &info, &gpuMemory, &mesh.handle, &mesh.allocation, nullptr),
		"vmaCreateBuffer (geometry)");

	sourcevk::VulkanUpload upload(device);
	const VkCommandBuffer commands = upload.Begin();
	const VkBufferCopy copy{0, 0, info.size};
	vkCmdCopyBuffer(commands, staging.Buffer(), mesh.handle, 1, &copy);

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
	upload.SubmitAndWait();
}

void UploadCheckerboard(sourcevk::VulkanTexture &texture, bool srgb)
{
	std::unique_ptr<IVTFTexture, decltype(&DestroyVTFTexture)> vtf(CreateVTFTexture(), DestroyVTFTexture);
	if (!vtf->Init(4, 4, 1, IMAGE_FORMAT_RGBA8888, TEXTUREFLAGS_POINTSAMPLE, 1))
		throw std::runtime_error("Cannot initialize the smoke VTF texture");

	for (int mip = 0; mip < vtf->MipCount(); ++mip)
	{
		int width, height, depth;
		vtf->ComputeMipLevelDimensions(mip, &width, &height, &depth);
		for (int y = 0; y < height; ++y)
		{
			for (int x = 0; x < width; ++x)
			{
				auto *pixel = vtf->ImageData(0, 0, mip, x, y);
				const unsigned char shade = (x + y) % 2 ? 80 : 255;
				std::fill_n(pixel, 3, shade);
				pixel[3] = 255;
			}
		}
	}
	texture.Upload2D(*vtf, 0, srgb);
}

using VertexRegisters = std::array<std::array<float, 4>, 256>;

void UploadVertexRegisters(Buffer &buffer)
{
	VertexRegisters registers{};
	for (unsigned int i = 0; i < 4; ++i)
		registers[8 + i][i] = 1.0f; // cViewProj
	registers[47] = {1, 1, 1, 1}; // cModulationColor
	registers[48] = {1, 0, 0, 0}; // cBaseTextureTransform
	registers[49] = {0, 1, 0, 0};
	registers[54][0] = 1.0f; // g_vVertexColor
	for (unsigned int i = 0; i < 3; ++i)
		registers[58 + i][i] = 1.0f; // cModel[0]

	VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size = sizeof(registers);
	info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
	VmaAllocationCreateInfo memory{};
	memory.usage = VMA_MEMORY_USAGE_AUTO;
	memory.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VmaAllocationInfo mapping;
	Check(vmaCreateBuffer(buffer.allocator, &info, &memory, &buffer.handle, &buffer.allocation, &mapping),
		"vmaCreateBuffer (vertex constants)");
	std::memcpy(mapping.pMappedData, registers.data(), sizeof(registers));
	Check(vmaFlushAllocation(buffer.allocator, buffer.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation (vertex constants)");
}

struct DrawDescriptors
{
	VkDevice device;
	VkDescriptorSetLayout layout = VK_NULL_HANDLE;
	VkDescriptorPool pool = VK_NULL_HANDLE;
	VkDescriptorSet set = VK_NULL_HANDLE;

	~DrawDescriptors()
	{
		vkDestroyDescriptorPool(device, pool, nullptr);
		vkDestroyDescriptorSetLayout(device, layout, nullptr);
	}

	void Initialize(const sourcevk::VulkanTexture &texture, VkBuffer vertexConstants)
	{
		const VkDescriptorSetLayoutBinding bindings[] = {
			{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
			{1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
			{2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		};
		VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
		layoutInfo.bindingCount = 3;
		layoutInfo.pBindings = bindings;
		Check(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &layout), "vkCreateDescriptorSetLayout");

		const VkDescriptorPoolSize sizes[] = {
			{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1}, {VK_DESCRIPTOR_TYPE_SAMPLER, 1}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
		};
		VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
		poolInfo.maxSets = 1;
		poolInfo.poolSizeCount = 3;
		poolInfo.pPoolSizes = sizes;
		Check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool), "vkCreateDescriptorPool");

		VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
		alloc.descriptorPool = pool;
		alloc.descriptorSetCount = 1;
		alloc.pSetLayouts = &layout;
		Check(vkAllocateDescriptorSets(device, &alloc, &set), "vkAllocateDescriptorSets");

		const VkDescriptorImageInfo image{VK_NULL_HANDLE, texture.View(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		const VkDescriptorImageInfo sampler{texture.Sampler(), VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
		const VkDescriptorBufferInfo constants{vertexConstants, 0, sizeof(VertexRegisters)};
		const VkWriteDescriptorSet writes[] = {
			{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &image, nullptr, nullptr},
			{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &sampler, nullptr, nullptr},
			{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 2, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &constants, nullptr},
		};
		vkUpdateDescriptorSets(device, 3, writes, 0, nullptr);
	}
};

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

std::string ShaderFilename(const sourcevk::ShaderSelection &selection, int dynamicCombo)
{
	return selection.name + "." + std::to_string(selection.staticCombo) + "." + std::to_string(dynamicCombo) + ".spv";
}

class TriangleRenderer
{
public:
	TriangleRenderer(sourcevk::VulkanDevice &device, const std::string &shaderPath)
		: device_(device), shadow_(MakeShadowState()), mesh_(device.Allocator()),
		  texture_(device), vertexConstants_(device.Allocator()), binding_{device.Device()},
		  vertex_(device.Device(), shaderPath + ShaderFilename(shadow_.vertexShader, 0)),
		  pixel_(device.Device(), shaderPath + ShaderFilename(shadow_.pixelShader, 0))
	{
		const auto vertices = MakeTriangle(shadow_.vertexFormat);
		indexOffset_ = vertices.size();
		UploadTriangle(device_, mesh_, vertices);
		UploadCheckerboard(texture_, shadow_.samplers[SHADER_SAMPLER0].srgbRead);
		UploadVertexRegisters(vertexConstants_);
		binding_.Initialize(texture_, vertexConstants_.handle);
		VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		info.setLayoutCount = 1;
		info.pSetLayouts = &binding_.layout;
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
			CreatePipeline(frame.colorFormat, frame.depthStencilFormat);

		const VkViewport viewport{0.0f, 0.0f, static_cast<float>(frame.extent.width),
			static_cast<float>(frame.extent.height), 0.0f, 1.0f};
		const VkRect2D scissor{{0, 0}, frame.extent};
		const VkDeviceSize offset = 0;
		vkCmdBindPipeline(frame.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
		vkCmdBindDescriptorSets(frame.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &binding_.set, 0, nullptr);
		vkCmdSetViewport(frame.commands, 0, 1, &viewport);
		vkCmdSetScissor(frame.commands, 0, 1, &scissor);
		vkCmdBindVertexBuffers(frame.commands, 0, 1, &mesh_.handle, &offset);
		vkCmdBindIndexBuffer(frame.commands, mesh_.handle, indexOffset_, VK_INDEX_TYPE_UINT16);
		vkCmdDrawIndexed(frame.commands, 3, 1, 0, 0, 0);
	}

private:
	void CreatePipeline(VkFormat format, VkFormat depthStencilFormat)
	{
		const VkPipelineShaderStageCreateInfo stages[] = {
			{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex_.handle, "main", nullptr},
			{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, pixel_.handle, "main", nullptr},
		};
		const auto vertexInput = sourcevk::DescribeVertexInput(shadow_.vertexFormat, shadow_.vertexFormat);
		VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
		input.vertexBindingDescriptionCount = 1;
		input.pVertexBindingDescriptions = &vertexInput.binding;
		input.vertexAttributeDescriptionCount = static_cast<uint32_t>(vertexInput.attributes.size());
		input.pVertexAttributeDescriptions = vertexInput.attributes.data();
		VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
		assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
		viewport.viewportCount = 1;
		viewport.scissorCount = 1;
		const auto rasterization = shadow_.RasterizationState(VK_FRONT_FACE_CLOCKWISE);
		const auto depthStencil = shadow_.DepthStencilState();
		VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
		multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
		multisample.alphaToCoverageEnable = shadow_.alphaToCoverage;
		const auto attachment = shadow_.ColorBlendAttachment();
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
		rendering.depthAttachmentFormat = depthStencilFormat;
		rendering.stencilAttachmentFormat = depthStencilFormat;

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
	sourcevk::ShadowState shadow_;
	Buffer mesh_;
	VkDeviceSize indexOffset_ = 0;
	sourcevk::VulkanTexture texture_;
	Buffer vertexConstants_;
	DrawDescriptors binding_;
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
