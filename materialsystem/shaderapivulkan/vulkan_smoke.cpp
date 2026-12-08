#include "vulkanshaderdevice.h"
#include "vulkanshadow.h"
#include "vulkanmaterialcommands.h"
#include "vulkanpipelines.h"
#include "vulkantextureregistry.h"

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

enum class SmokeShader { LegacyUnlit, SharedUnlit, Lightmapped };

void BuildTriangle(IMesh &mesh, bool lightmapped)
{
	constexpr float positions[][3] = {{0.0f, -0.65f, 0.5f}, {0.65f, 0.55f, 0.5f}, {-0.65f, 0.55f, 0.5f}};
	constexpr float texCoords[][2] = {{0.5f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
	constexpr unsigned char colors[][4] = {{255, 26, 13, 255}, {13, 255, 26, 255}, {26, 13, 255, 255}};
	CMeshBuilder builder;
	builder.Begin(&mesh, MATERIAL_TRIANGLES, 3, 3);
	for (uint16_t i = 0; i < 3; ++i)
	{
		builder.Position3fv(positions[i]);
		if (!lightmapped)
			builder.Color4ubv(colors[i]);
		builder.TexCoord2fv(0, texCoords[i]);
		if (lightmapped)
			builder.TexCoord2f(1, 0.125f + texCoords[i][0] * 0.75f, 0.125f + texCoords[i][1] * 0.75f);
		builder.AdvanceVertex();
		builder.Index(i);
		builder.AdvanceIndex();
	}
	builder.End();
}

void SetTriangleShadow(IShaderShadow &api, bool textured, SmokeShader shader)
{
	api.SetDefaultState();
	const bool lightmapped = textured && shader == SmokeShader::Lightmapped;
	const bool vertexColor = textured && !lightmapped;
	api.VertexShaderVertexFormat(vertexColor ? vertexFlags : VERTEX_POSITION, lightmapped ? 2 : 1, nullptr, 0);
	if (lightmapped)
	{
		api.SetVertexShader("lightmappedgeneric_vs20", 0);
		api.SetPixelShader("lightmappedgeneric_ps20b", 0);
		api.EnableTexture(SHADER_SAMPLER1, true);
		api.EnableSRGBRead(SHADER_SAMPLER1, true);
	}
	else if (shader != SmokeShader::LegacyUnlit)
	{
		api.SetVertexShader("vertexlit_and_unlit_generic_vs20", vertexColor ? 192 : 0);
		api.SetPixelShader("vertexlit_and_unlit_generic_ps20b", vertexColor ? 384 : 0);
	}
	else
	{
		api.SetVertexShader("unlitgeneric_vs20", vertexColor ? 8 : 0);
		api.SetPixelShader("unlitgeneric_ps20b", 0);
	}
	api.EnableTexture(SHADER_SAMPLER0, true);
	api.EnableSRGBRead(SHADER_SAMPLER0, textured);
	api.EnableCulling(false);
	api.EnableAlphaWrites(true);
	api.EnableSRGBWrite(true);
	if (!textured)
	{
		api.EnableBlending(true);
		api.BlendFunc(SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA);
	}
}

ShaderAPITextureHandle_t UploadCheckerboard(sourcevk::VulkanTextureRegistry &textures)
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
	return textures.CreateVtf(*vtf, 0);
}

ShaderAPITextureHandle_t UploadVtf(sourcevk::VulkanTextureRegistry &textures, const std::string &path)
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
	const auto handle = textures.CreateVtf(*vtf, 0);
	std::printf("VTF loaded: %dx%d, %d mip levels\n", vtf->Width(), vtf->Height(), vtf->MipCount());
	return handle;
}

sourcevk::VulkanMaterialCommands MakeTriangleCommands(bool textured, SmokeShader shader, ShaderAPITextureHandle_t baseTexture)
{
	const bool lightmapped = textured && shader == SmokeShader::Lightmapped;
	CCommandBufferBuilder<CFixedCommandStorageBuffer<256>> common;
	constexpr float viewProjection[] = {
		1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1
	};
	constexpr float textureTransform[] = {1, 0, 0, 0, 0, 1, 0, 0};
	constexpr float model[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
	common.SetVertexShaderConstant(lightmapped ? 4 : 8, viewProjection, 4);
	common.SetVertexShaderConstant4(lightmapped ? 12 : 13, 0, 0, 1, 0);
	common.SetVertexShaderConstant(48, textureTransform, 2);
	common.SetVertexShaderConstant(58, model, 3);
	common.End();

	CCommandBufferBuilder<CFixedCommandStorageBuffer<192>> draw;
	draw.Call(common.Base());
	draw.SetVertexShaderIndex(0);
	draw.SetPixelShaderIndex(0);
	if (lightmapped)
	{
		draw.SetVertexShaderConstant4(47, 1, 1, 1, 1);
		draw.SetPixelShaderConstant4(12, 1, 1, 1, 1);
		draw.SetPixelShaderConstant4(30, 1, 1, 1, 1);
		draw.BindStandardTexture(SHADER_SAMPLER1, TEXTURE_LIGHTMAP);
	}
	else if (shader != SmokeShader::LegacyUnlit)
	{
		if (textured)
			draw.SetPixelShaderConstant4(1, 1, 1, 1, 1);
		else
			draw.SetPixelShaderConstant4(1, 1, 0.65f, 0.65f, 0.85f);
		draw.SetPixelShaderConstant4(30, 1, 1, 1, 1);
	}
	else if (textured)
	{
		draw.SetVertexShaderConstant4(47, 1, 1, 1, 1);
		draw.SetVertexShaderConstant4(54, 1, 0, 0, 0);
	}
	else
		draw.SetVertexShaderConstant4(47, 1, 0.65f, 0.65f, 0.85f);

	if (textured)
		draw.BindTexture(SHADER_SAMPLER0, baseTexture);
	else
		draw.BindStandardTexture(SHADER_SAMPLER0, TEXTURE_WHITE);
	draw.End();
	return sourcevk::VulkanMaterialCommands::Compile({draw.Base(), draw.Size()}, {{common.Base(), common.Size()}});
}

ShaderAPITextureHandle_t UploadWhite(sourcevk::VulkanTextureRegistry &textures)
{
	const auto handle = textures.Create2D({2, 2}, 1, IMAGE_FORMAT_BGRX8888, TEXTUREFLAGS_POINTSAMPLE);
	constexpr unsigned char pixels[][12] = {
		{255, 255, 255, 0, 255, 255, 255, 0}, {255, 255, 255, 0, 255, 255, 255, 0}
	};
	textures.Get(handle).Update2D(0, {{0, 0}, {2, 2}}, IMAGE_FORMAT_BGRX8888, pixels, sizeof(pixels[0]));
	textures.SetStandard(TEXTURE_WHITE, handle);
	return handle;
}

ShaderAPITextureHandle_t UploadLightmap(sourcevk::VulkanTextureRegistry &textures)
{
	constexpr VkExtent2D extent{4, 4};
	const auto handle = textures.Create2D(extent, 1, IMAGE_FORMAT_BGRX8888, TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT);
	unsigned char lightmap[extent.height][extent.width][4]{};
	for (uint32_t y = 0; y < extent.height; ++y)
	{
		for (uint32_t x = 0; x < extent.width; ++x)
			std::fill_n(lightmap[y][x], 3, 60 + 40 * x + 20 * y);
	}
	textures.Get(handle).Update2D(0, {{0, 0}, extent}, IMAGE_FORMAT_BGRX8888, lightmap);
	textures.SetStandard(TEXTURE_LIGHTMAP, handle);
	return handle;
}

struct ShaderHandles
{
	IShaderDevice &device;
	std::array<VertexShaderHandle_t, 2> vertices{};
	std::array<PixelShaderHandle_t, 2> pixels{};

	~ShaderHandles()
	{
		for (auto pixel : pixels)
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
		IShaderShadow &apiShadow, const std::string &shaderPath, const std::string &vtfPath, SmokeShader shader)
		: engineDevice_(engineDevice), device_(engineDevice.Native()), apiDevice_(apiDevice),
		  textures_(device_), shaders_{apiDevice}, pipelines_(device_)
	{
		const auto baseTexture = vtfPath.empty() ? UploadCheckerboard(textures_) : UploadVtf(textures_, vtfPath);
		updateTexture_ = UploadWhite(textures_);
		const bool lightmapped = shader == SmokeShader::Lightmapped;
		if (lightmapped)
			updateTexture_ = UploadLightmap(textures_);
		for (unsigned int panel = 0; panel < materials_.size(); ++panel)
		{
			const bool textured = panel == 0;
			SetTriangleShadow(apiShadow, textured, shader);
			shadows_[panel] = static_cast<sourcevk::VulkanShaderShadow &>(apiShadow).State();
			materials_[panel] = MakeTriangleCommands(textured, shader, baseTexture);
			materials_[panel].Apply(drawState_);
			sourcevk::SpirvShaderBuffer vertex(shaderPath + ShaderFilename(shadows_[panel].vertexShader, drawState_.vertexCombo));
			shaders_.vertices[panel] = apiDevice_.CreateVertexShader(&vertex);
			if (!shaders_.vertices[panel])
				throw std::runtime_error("Cannot create the Vulkan material vertex shader");
			sourcevk::SpirvShaderBuffer pixel(shaderPath + ShaderFilename(shadows_[panel].pixelShader, drawState_.pixelCombo));
			shaders_.pixels[panel] = apiDevice_.CreatePixelShader(&pixel);
			if (!shaders_.pixels[panel])
				throw std::runtime_error("Cannot create the Vulkan material pixel shader");
		}

		mesh_ = apiDevice_.CreateStaticMesh(shadows_[0].vertexFormat, "Vulkan smoke");
		BuildTriangle(*mesh_, lightmapped);
		const VkDescriptorSetLayout descriptorLayout = device_.MaterialDescriptorLayout();
		VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		info.setLayoutCount = 1;
		info.pSetLayouts = &descriptorLayout;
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
			if (panel == 1 && !updatedTexture_)
			{
				constexpr unsigned char whitePixel[] = {255, 255, 255, 0};
				textures_.Get(updateTexture_).Update2D(0, {{1, 1}, {1, 1}}, IMAGE_FORMAT_BGRX8888, whitePixel);
				updatedTexture_ = true;
			}
			materials_[panel].Apply(drawState_);
			const sourcevk::GraphicsDrawState draw{
				engineDevice_.ShaderModule(shaders_.vertices[panel]), engineDevice_.ShaderModule(shaders_.pixels[panel]),
				mesh_->GetVertexFormat(), VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
				frame.colorFormat, frame.depthStencilFormat, VK_FRONT_FACE_CLOCKWISE
			};
			const VkPipeline pipeline = pipelines_.Get(layout_, draw, shadows_[panel]);
			vkCmdBindPipeline(frame.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);

			const auto textures = textures_.Resolve(drawState_, shadows_[panel]);
			const auto descriptors = device_.PrepareMaterialDescriptors(drawState_, textures);
			vkCmdBindDescriptorSets(frame.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &descriptors.set,
				static_cast<uint32_t>(descriptors.offsets.size()), descriptors.offsets.data());
			const VkViewport viewport{panel * halfWidth, 0.0f, halfWidth, static_cast<float>(frame.extent.height), 0.0f, 1.0f};
			vkCmdSetViewport(frame.commands, 0, 1, &viewport);
			mesh_->Draw();
		}
		commands_ = VK_NULL_HANDLE;
	}

private:
	sourcevk::VulkanShaderDevice &engineDevice_;
	sourcevk::VulkanDevice &device_;
	IShaderDevice &apiDevice_;
	std::array<sourcevk::ShadowState, 2> shadows_;
	std::array<sourcevk::VulkanMaterialCommands, 2> materials_;
	sourcevk::DynamicMaterialState drawState_;
	IMesh *mesh_ = nullptr;
	sourcevk::VulkanTextureRegistry textures_;
	ShaderAPITextureHandle_t updateTexture_ = INVALID_SHADERAPI_TEXTURE_HANDLE;
	bool updatedTexture_ = false;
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

void Run(bool headless, bool offscreen, SmokeShader shader, std::atomic_uint *validationErrors, unsigned frameLimit,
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
	auto *hardware = static_cast<IHardwareConfigInternal *>(factory(MATERIALSYSTEM_HARDWARECONFIG_INTERFACE_VERSION, nullptr));
	if (!hardware || hardware->GetSamplerCount() != SHADER_SAMPLER15 + 1 || hardware->MaxTextureWidth() <= 0 ||
		hardware->NumVertexShaderConstants() != static_cast<int>(std::tuple_size<sourcevk::VertexRegisters>::value) ||
		hardware->NumPixelShaderConstants() != static_cast<int>(std::tuple_size<sourcevk::PixelRegisters>::value))
		throw std::runtime_error("The Vulkan factory did not report the Source material capabilities");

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
	if (!hardware->HasStencilBuffer() || hardware->StencilBufferBits() != apiDevice->StencilBufferBits())
		throw std::runtime_error("The Vulkan hardware config does not match the video mode");
	apiDevice->SpewDriverInfo();
	if (!cachePath.empty())
	{
		const bool loaded = internal.Device().Native().ConfigurePipelineCacheFile(cachePath);
		std::printf("Vulkan pipeline cache: %s\n", loaded ? "loaded" : "empty");
	}

	TriangleRenderer renderer(internal.Device(), *apiDevice, *apiShadow, shaderPath.get(), vtfPath, shader);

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
	const char *shaderLabel = shader == SmokeShader::Lightmapped ? "LightmappedGeneric"
		: shader == SmokeShader::SharedUnlit ? "shared UnlitGeneric" : "legacy UnlitGeneric";
	std::printf("Submitted %u Vulkan frames using %zu graphics pipelines (%s, %s)\n", frames,
		renderer.PipelineCount(), offscreen ? "offscreen copy" : "direct back buffer",
		shaderLabel);
}
} // namespace

int main(int argc, char **argv)
{
	try
	{
		bool validation = false;
		bool headless = false;
		bool offscreen = false;
		SmokeShader shader = SmokeShader::LegacyUnlit;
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
			else if (std::strcmp(argv[i], "--shared-unlit") == 0)
				shader = SmokeShader::SharedUnlit;
			else if (std::strcmp(argv[i], "--lightmapped") == 0)
				shader = SmokeShader::Lightmapped;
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
				throw std::runtime_error("Usage: vulkan_smoke [--validate] [--headless] [--offscreen] [--shared-unlit|--lightmapped] "
					"[--frames N] [--vtf FILE] [--pipeline-cache FILE]");
		}
		if (headless && frames == 0)
			frames = 120;
		std::atomic_uint validationErrors{0};
		Run(headless, offscreen, shader, validation ? &validationErrors : nullptr, frames, vtfPath, cachePath);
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
