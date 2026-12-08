#include "vulkanshaderdevice.h"
#include "vulkanshadow.h"
#include "vulkanmaterialcommands.h"
#include "vulkanpipelines.h"
#include "vulkantexture.h"

#include <SDL.h>
#include <SDL_vulkan.h>

#include "vtf/vtf.h"
#include "../stdshaders/commandbuilder.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>

namespace
{
using sourcevk::Check;

constexpr unsigned int vertexFlags = VERTEX_POSITION | VERTEX_COLOR;

void BuildTriangle(IMesh &mesh)
{
	constexpr float positions[][3] = {{0.0f, -0.65f, 0.5f}, {0.65f, 0.55f, 0.5f}, {-0.65f, 0.55f, 0.5f}};
	constexpr float texCoords[][2] = {{0.5f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
	constexpr unsigned char colors[][4] = {{255, 26, 13, 255}, {13, 255, 26, 255}, {26, 13, 255, 255}};
	CMeshBuilder builder;
	builder.Begin(&mesh, MATERIAL_TRIANGLES, 3, 3);
	for (uint16_t i = 0; i < 3; ++i)
	{
		builder.Position3fv(positions[i]);
		builder.Color4ubv(colors[i]);
		builder.TexCoord2fv(0, texCoords[i]);
		builder.AdvanceVertex();
		builder.Index(i);
		builder.AdvanceIndex();
	}
	builder.End();
}

void SetTriangleShadow(IShaderShadow &api, bool vertexColor)
{
	api.SetDefaultState();
	api.VertexShaderVertexFormat(vertexColor ? vertexFlags : VERTEX_POSITION, 1, nullptr, 0);
	api.SetVertexShader("unlitgeneric_vs20", vertexColor ? 8 : 0);
	api.SetPixelShader("unlitgeneric_ps20b", 0);
	api.EnableTexture(SHADER_SAMPLER0, true);
	api.EnableSRGBRead(SHADER_SAMPLER0, true);
	api.EnableCulling(false);
	api.EnableAlphaWrites(true);
	api.EnableSRGBWrite(true);
	if (!vertexColor)
	{
		api.EnableBlending(true);
		api.BlendFunc(SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA);
	}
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

void UploadVtf(sourcevk::VulkanTexture &texture, const std::string &path, bool srgb)
{
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	const auto size = file.tellg();
	if (size <= 0 || size > std::numeric_limits<int>::max())
		throw std::runtime_error("Cannot read VTF file: " + path);
	std::vector<unsigned char> bytes(static_cast<size_t>(size));
	if (!file.seekg(0) || !file.read(reinterpret_cast<char *>(bytes.data()), size))
		throw std::runtime_error("Cannot read VTF file: " + path);

	CUtlBuffer data(bytes.data(), static_cast<int>(bytes.size()), CUtlBuffer::READ_ONLY);
	std::unique_ptr<IVTFTexture, decltype(&DestroyVTFTexture)> vtf(CreateVTFTexture(), DestroyVTFTexture);
	if (!vtf->Unserialize(data))
		throw std::runtime_error("Cannot decode VTF: " + path);
	texture.Upload2D(*vtf, 0, srgb);
	std::printf("VTF loaded: %dx%d, %d mip levels\n", vtf->Width(), vtf->Height(), vtf->MipCount());
}

constexpr ShaderAPITextureHandle_t BaseTextureHandle = 1;

sourcevk::VulkanMaterialCommands MakeTriangleCommands(bool vertexColor)
{
	CCommandBufferBuilder<CFixedCommandStorageBuffer<256>> common;
	constexpr float viewProjection[] = {
		1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1
	};
	constexpr float textureTransform[] = {1, 0, 0, 0, 0, 1, 0, 0};
	constexpr float model[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
	common.SetVertexShaderConstant(8, viewProjection, 4);
	common.SetVertexShaderConstant(48, textureTransform, 2);
	common.SetVertexShaderConstant(58, model, 3);
	common.End();

	CCommandBufferBuilder<CFixedCommandStorageBuffer<128>> draw;
	draw.Call(common.Base());
	draw.SetVertexShaderIndex(0);
	draw.SetPixelShaderIndex(0);
	if (vertexColor)
	{
		draw.SetVertexShaderConstant4(47, 1, 1, 1, 1);
		draw.SetVertexShaderConstant4(54, 1, 0, 0, 0);
		draw.BindTexture(SHADER_SAMPLER0, BaseTextureHandle);
	}
	else
	{
		draw.SetVertexShaderConstant4(47, 1, 0.65f, 0.65f, 0.85f);
		draw.BindStandardTexture(SHADER_SAMPLER0, TEXTURE_WHITE);
	}
	draw.End();
	return sourcevk::VulkanMaterialCommands::Compile({draw.Base(), draw.Size()}, {{common.Base(), common.Size()}});
}

void UploadWhite(sourcevk::VulkanTexture &texture)
{
	std::unique_ptr<IVTFTexture, decltype(&DestroyVTFTexture)> vtf(CreateVTFTexture(), DestroyVTFTexture);
	if (!vtf->Init(1, 1, 1, IMAGE_FORMAT_RGBA8888, TEXTUREFLAGS_POINTSAMPLE, 1))
		throw std::runtime_error("Cannot initialize the standard white texture");
	std::fill_n(vtf->ImageData(0, 0, 0), 4, 255);
	texture.Upload2D(*vtf, 0, true);
}

struct DrawDescriptors
{
	VkDevice device;
	VkDescriptorSetLayout layout = VK_NULL_HANDLE;
	VkDescriptorPool pool = VK_NULL_HANDLE;
	struct Entry
	{
		VkBuffer uniforms = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		VkSampler sampler = VK_NULL_HANDLE;
		VkDescriptorSet descriptors = VK_NULL_HANDLE;
	};
	std::array<Entry, sourcevk::VulkanDevice::FramesInFlight * 2> sets{};

	~DrawDescriptors()
	{
		vkDestroyDescriptorPool(device, pool, nullptr);
		vkDestroyDescriptorSetLayout(device, layout, nullptr);
	}

	void Initialize()
	{
		const VkDescriptorSetLayoutBinding bindings[] = {
			{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
			{1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
			{2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		};
		VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
		layoutInfo.bindingCount = 3;
		layoutInfo.pBindings = bindings;
		Check(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &layout), "vkCreateDescriptorSetLayout");

		const uint32_t count = static_cast<uint32_t>(sets.size());
		const VkDescriptorPoolSize sizes[] = {
			{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, count}, {VK_DESCRIPTOR_TYPE_SAMPLER, count},
			{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, count},
		};
		VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
		poolInfo.maxSets = count;
		poolInfo.poolSizeCount = 3;
		poolInfo.pPoolSizes = sizes;
		Check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool), "vkCreateDescriptorPool");

	}

	VkDescriptorSet ForBuffer(const sourcevk::VulkanTexture &texture, VkBuffer vertexConstants)
	{
		auto slot = std::find_if(sets.begin(), sets.end(), [&texture, vertexConstants](const Entry &entry)
		{
			return entry.uniforms == vertexConstants && entry.view == texture.View() && entry.sampler == texture.Sampler();
		});
		if (slot != sets.end())
			return slot->descriptors;
		slot = std::find_if(sets.begin(), sets.end(), [](const Entry &entry) { return !entry.uniforms; });
		if (slot == sets.end())
			throw std::logic_error("The smoke draw exceeded its descriptor pool");

		VkDescriptorSet set = VK_NULL_HANDLE;
		VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
		alloc.descriptorPool = pool;
		alloc.descriptorSetCount = 1;
		alloc.pSetLayouts = &layout;
		Check(vkAllocateDescriptorSets(device, &alloc, &set), "vkAllocateDescriptorSets");

		const VkDescriptorImageInfo image{VK_NULL_HANDLE, texture.View(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		const VkDescriptorImageInfo sampler{texture.Sampler(), VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
		const VkDescriptorBufferInfo constants{vertexConstants, 0, sizeof(sourcevk::VertexRegisters)};
		const VkWriteDescriptorSet writes[] = {
			{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &image, nullptr, nullptr},
			{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &sampler, nullptr, nullptr},
			{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 2, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &constants, nullptr},
		};
		vkUpdateDescriptorSets(device, 3, writes, 0, nullptr);
		*slot = {vertexConstants, texture.View(), texture.Sampler(), set};
		return set;
	}
};

struct ShaderHandles
{
	IShaderDevice &device;
	std::array<VertexShaderHandle_t, 2> vertices{};
	PixelShaderHandle_t pixel = PIXEL_SHADER_HANDLE_INVALID;

	~ShaderHandles()
	{
		device.DestroyPixelShader(pixel);
		for (auto vertex : vertices)
			device.DestroyVertexShader(vertex);
	}
};

std::string ShaderFilename(const sourcevk::ShaderSelection &selection, int dynamicCombo)
{
	return selection.name + "." + std::to_string(selection.staticCombo) + "." + std::to_string(dynamicCombo) + ".spv";
}

class TriangleRenderer
{
public:
	TriangleRenderer(sourcevk::VulkanShaderDevice &engineDevice, IShaderDevice &apiDevice,
		IShaderShadow &apiShadow, const std::string &shaderPath, const std::string &vtfPath)
		: engineDevice_(engineDevice), device_(engineDevice.Native()), apiDevice_(apiDevice),
		  texture_(device_), white_(device_), binding_{device_.Device()}, shaders_{apiDevice}, pipelines_(device_)
	{
		for (unsigned int panel = 0; panel < materials_.size(); ++panel)
		{
			const bool vertexColor = panel == 0;
			SetTriangleShadow(apiShadow, vertexColor);
			shadows_[panel] = static_cast<sourcevk::VulkanShaderShadow &>(apiShadow).State();
			materials_[panel] = MakeTriangleCommands(vertexColor);
			materials_[panel].Apply(drawState_);
			sourcevk::SpirvShaderBuffer vertex(shaderPath + ShaderFilename(shadows_[panel].vertexShader, drawState_.vertexCombo));
			shaders_.vertices[panel] = apiDevice_.CreateVertexShader(&vertex);
			if (!shaders_.vertices[panel])
				throw std::runtime_error("Cannot create the Vulkan material vertex shader");
		}
		sourcevk::SpirvShaderBuffer pixel(shaderPath + ShaderFilename(shadows_[0].pixelShader, drawState_.pixelCombo));
		shaders_.pixel = apiDevice_.CreatePixelShader(&pixel);
		if (!shaders_.pixel)
			throw std::runtime_error("Cannot create the Vulkan material pixel shader");

		mesh_ = apiDevice_.CreateStaticMesh(shadows_[0].vertexFormat, "Vulkan smoke");
		BuildTriangle(*mesh_);
		UploadWhite(white_);
		const bool srgb = shadows_[0].samplers[SHADER_SAMPLER0].srgbRead;
		if (vtfPath.empty())
			UploadCheckerboard(texture_, srgb);
		else
			UploadVtf(texture_, vtfPath, srgb);
		binding_.Initialize();
		VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		info.setLayoutCount = 1;
		info.pSetLayouts = &binding_.layout;
		Check(vkCreatePipelineLayout(device_.Device(), &info, nullptr, &layout_), "vkCreatePipelineLayout");
		engineDevice_.SetDrawCallback([this](sourcevk::VulkanMesh &mesh, const CPrimList *ranges, int count)
		{
			if (!commands_)
				throw std::logic_error("The smoke mesh requires an active Vulkan command buffer");
			if (mesh.Primitive() != MATERIAL_TRIANGLES)
				throw std::logic_error("The smoke pipeline requires a Source triangle mesh");
			mesh.Bind(commands_);
			for (int i = 0; i < count; ++i)
			{
				if (mesh.HasIndices())
					vkCmdDrawIndexed(commands_, ranges[i].m_NumIndices, 1, ranges[i].m_FirstIndex, 0, 0);
				else
					vkCmdDraw(commands_, ranges[i].m_NumIndices, 1, ranges[i].m_FirstIndex, 0);
			}
		});
	}

	~TriangleRenderer()
	{
		vkDeviceWaitIdle(device_.Device());
		engineDevice_.SetDrawCallback({});
		apiDevice_.DestroyStaticMesh(mesh_);
		pipelines_.Clear();
		vkDestroyPipelineLayout(device_.Device(), layout_, nullptr);
	}

	size_t PipelineCount() const { return pipelines_.Size(); }

	void Draw(const sourcevk::VulkanDevice::Frame &frame)
	{
		const VkRect2D scissor{{0, 0}, frame.extent};
		const float halfWidth = static_cast<float>(frame.extent.width) * 0.5f;
		vkCmdSetScissor(frame.commands, 0, 1, &scissor);
		commands_ = frame.commands;
		for (unsigned int panel = 0; panel < materials_.size(); ++panel)
		{
			materials_[panel].Apply(drawState_);
			const sourcevk::GraphicsDrawState draw{
				engineDevice_.ShaderModule(shaders_.vertices[panel]), engineDevice_.ShaderModule(shaders_.pixel),
				mesh_->GetVertexFormat(), VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
				frame.colorFormat, frame.depthStencilFormat, VK_FRONT_FACE_CLOCKWISE
			};
			const VkPipeline pipeline = pipelines_.Get(layout_, draw, shadows_[panel]);
			vkCmdBindPipeline(frame.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);

			const auto uniforms = device_.UploadUniforms(drawState_.vertexConstants.data(), sizeof(drawState_.vertexConstants));
			const VkDescriptorSet set = binding_.ForBuffer(ResolveTexture(drawState_.textures[SHADER_SAMPLER0]), uniforms.buffer);
			vkCmdBindDescriptorSets(frame.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set,
				1, &uniforms.dynamicOffset);
			const VkViewport viewport{panel * halfWidth, 0.0f, halfWidth, static_cast<float>(frame.extent.height), 0.0f, 1.0f};
			vkCmdSetViewport(frame.commands, 0, 1, &viewport);
			mesh_->Draw();
		}
		commands_ = VK_NULL_HANDLE;
	}

private:
	const sourcevk::VulkanTexture &ResolveTexture(sourcevk::MaterialTextureBinding binding) const
	{
		using Kind = sourcevk::MaterialTextureBinding::Kind;
		if (binding.kind == Kind::Handle && binding.id == BaseTextureHandle)
			return texture_;
		if (binding.kind == Kind::Standard && binding.id == TEXTURE_WHITE)
			return white_;
		throw std::logic_error("The smoke material references an unavailable texture");
	}

	sourcevk::VulkanShaderDevice &engineDevice_;
	sourcevk::VulkanDevice &device_;
	IShaderDevice &apiDevice_;
	std::array<sourcevk::ShadowState, 2> shadows_;
	std::array<sourcevk::VulkanMaterialCommands, 2> materials_;
	sourcevk::DynamicMaterialState drawState_;
	IMesh *mesh_ = nullptr;
	sourcevk::VulkanTexture texture_;
	sourcevk::VulkanTexture white_;
	DrawDescriptors binding_;
	ShaderHandles shaders_;
	sourcevk::VulkanGraphicsPipelines pipelines_;
	VkCommandBuffer commands_ = VK_NULL_HANDLE;
	VkPipelineLayout layout_ = VK_NULL_HANDLE;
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

void Run(bool headless, bool offscreen, std::atomic_uint *validationErrors, unsigned frameLimit,
	const std::string &vtfPath, const std::string &cachePath)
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

	std::unique_ptr<char, decltype(&SDL_free)> shaderPath(SDL_GetBasePath(), SDL_free);
	if (!shaderPath)
		throw std::runtime_error(SDL_GetError());
	const std::string library = std::string(shaderPath.get()) + "libshaderapivulkan.so";
	std::unique_ptr<CSysModule, decltype(&Sys_UnloadModule)> module(Sys_LoadModule(library.c_str()), Sys_UnloadModule);
	const auto factory = module ? Sys_GetFactory(module.get()) : nullptr;
	auto *manager = factory ? static_cast<IShaderDeviceMgr *>(factory(SHADER_DEVICE_MGR_INTERFACE_VERSION, nullptr)) : nullptr;
	if (!manager || manager->Init() != INIT_OK || !manager->SetAdapter(0, 0))
		throw std::runtime_error("Cannot initialize the Vulkan shader device manager");
	const auto shutdown = [](IShaderDeviceMgr *mgr) { mgr->Shutdown(); };
	std::unique_ptr<IShaderDeviceMgr, decltype(shutdown)> deviceSession(manager, shutdown);

	auto &internal = sourcevk::DeviceManager();
	internal.SetValidationCounter(validationErrors);
	ShaderDeviceInfo_t mode;
	mode.m_bWindowed = true;
	mode.m_bWaitForVSync = true;
	mode.m_bUseStencil = true;
	mode.m_nBackBufferCount = 2;
	mode.m_DisplayMode.m_nWidth = 960;
	mode.m_DisplayMode.m_nHeight = 540;
	const auto interfaces = manager->SetMode(window.get(), 0, mode);
	if (!interfaces)
		throw std::runtime_error("Cannot open a Vulkan video mode");

	auto *apiDevice = static_cast<IShaderDevice *>(interfaces(SHADER_DEVICE_INTERFACE_VERSION, nullptr));
	auto *apiShadow = static_cast<IShaderShadow *>(interfaces(SHADERSHADOW_INTERFACE_VERSION, nullptr));
	if (!apiDevice || !apiDevice->IsUsingGraphics() || !apiShadow)
		throw std::runtime_error("Vulkan interfaces are unavailable after setting the mode");
	apiDevice->SpewDriverInfo();
	if (!cachePath.empty())
	{
		const bool loaded = internal.Device().Native().ConfigurePipelineCacheFile(cachePath);
		std::printf("Vulkan pipeline cache: %s\n", loaded ? "loaded" : "empty");
	}

	TriangleRenderer renderer(internal.Device(), *apiDevice, *apiShadow, shaderPath.get(), vtfPath);

	const auto target = offscreen ? sourcevk::VulkanDevice::FrameTarget::Offscreen
		: sourcevk::VulkanDevice::FrameTarget::BackBuffer;
	const VkClearColorValue clear{{0.015f, 0.025f, 0.05f, 1.0f}};
	unsigned frames = 0;
	while (frameLimit == 0 || frames < frameLimit)
	{
		if (window)
		{
			SDL_Event event;
			while (SDL_PollEvent(&event))
			{
				if (event.type == SDL_QUIT || (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE))
					return;
			}
		}

		sourcevk::VulkanDevice::Frame frame;
		if (internal.Device().BeginFrame(clear, frame, target))
		{
			renderer.Draw(frame);
			apiDevice->Present();
			++frames;
			if (headless && frames == frameLimit / 2)
			{
				apiDevice->ReleaseResources();
				mode.m_DisplayMode.m_nWidth = 640;
				mode.m_DisplayMode.m_nHeight = 480;
				mode.m_bWaitForVSync = false;
				if (!manager->SetMode(nullptr, 0, mode))
					throw std::runtime_error("Cannot resize the headless Vulkan mode");
			}
		}
		else
			SDL_Delay(16);
	}
	std::printf("Submitted %u Vulkan frames using %zu graphics pipelines (%s)\n", frames,
		renderer.PipelineCount(), offscreen ? "offscreen copy" : "direct back buffer");
}
} // namespace

int main(int argc, char **argv)
{
	try
	{
		bool validation = false;
		bool headless = false;
		bool offscreen = false;
		unsigned frames = 0;
		std::string vtfPath;
		std::string cachePath;
		for (int i = 1; i < argc; ++i)
		{
			if (std::strcmp(argv[i], "--validate") == 0)
				validation = true;
			else if (std::strcmp(argv[i], "--headless") == 0)
				headless = true;
			else if (std::strcmp(argv[i], "--offscreen") == 0)
				offscreen = true;
			else if (std::strcmp(argv[i], "--pipeline-cache") == 0 && i + 1 < argc)
				cachePath = argv[++i];
			else if (std::strcmp(argv[i], "--vtf") == 0 && i + 1 < argc)
				vtfPath = argv[++i];
			else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
			{
				const char *value = argv[++i];
				const char *end = value + std::strlen(value);
				const auto parsed = std::from_chars(value, end, frames);
				if (parsed.ec != std::errc{} || parsed.ptr != end || frames == 0)
					throw std::runtime_error("--frames requires a positive integer");
			}
			else
				throw std::runtime_error("Usage: vulkan_smoke [--validate] [--headless] [--offscreen] "
					"[--frames N] [--vtf FILE] [--pipeline-cache FILE]");
		}
		if (headless && frames == 0)
			frames = 120;
		std::atomic_uint validationErrors{0};
		Run(headless, offscreen, validation ? &validationErrors : nullptr, frames, vtfPath, cachePath);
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
