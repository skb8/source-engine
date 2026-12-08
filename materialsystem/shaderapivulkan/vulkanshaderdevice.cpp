#include "vulkanshaderdevice.h"
#include "vulkanshadow.h"
#include "vulkanvertex.h"

#include <SDL.h>
#include <SDL_vulkan.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "shaderapi/ishaderutil.h"
#include "tier1/KeyValues.h"

namespace sourcevk
{
namespace
{
VulkanDeviceManager manager;
VulkanShaderShadow shadow;

template <class Object>
void RemoveOwned(std::vector<std::unique_ptr<Object>> &objects, const void *value)
{
	const auto found = std::find_if(objects.begin(), objects.end(), [value](const auto &object)
		{ return static_cast<const void *>(object.get()) == value; });
	if (found != objects.end())
		objects.erase(found);
}

VkExtent2D GetDrawableExtent(SDL_Window *window, VkExtent2D headlessExtent)
{
	if (!window)
		return headlessExtent;
	if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)
		return {};
	int width = 0;
	int height = 0;
	SDL_Vulkan_GetDrawableSize(window, &width, &height);
	return {static_cast<uint32_t>(std::max(0, width)), static_cast<uint32_t>(std::max(0, height))};
}

void SetSdlMode(ShaderDisplayMode_t &target, const SDL_DisplayMode &display)
{
	target.m_nWidth = display.w;
	target.m_nHeight = display.h;
	target.m_Format = IMAGE_FORMAT_BGRA8888;
	target.m_nRefreshRateNumerator = display.refresh_rate;
	target.m_nRefreshRateDenominator = display.refresh_rate > 0;
}
} // namespace

VulkanDeviceManager &DeviceManager() { return manager; }
static VulkanShaderDevice &shaderDevice = manager.Device();
static VulkanHardwareConfig &hardwareConfig = manager.HardwareConfig();
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(VulkanDeviceManager, IShaderDeviceMgr, SHADER_DEVICE_MGR_INTERFACE_VERSION, manager)
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(VulkanShaderDevice, IShaderDevice, SHADER_DEVICE_INTERFACE_VERSION, shaderDevice)
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(VulkanShaderShadow, IShaderShadow, SHADERSHADOW_INTERFACE_VERSION, shadow)
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(VulkanHardwareConfig, IHardwareConfigInternal, MATERIALSYSTEM_HARDWARECONFIG_INTERFACE_VERSION, hardwareConfig)

VulkanShaderDevice::~VulkanShaderDevice()
{
	Shutdown();
}

bool VulkanShaderDevice::SetMode(SDL_Window *window, int adapter, const VulkanAdapter &description,
	const ShaderDeviceInfo_t &mode, std::atomic_uint *validationErrors)
{
	if (mode.m_nVersion != SHADER_DEVICE_INFO_VERSION || mode.m_DisplayMode.m_nVersion != SHADER_DISPLAY_MODE_VERSION ||
		mode.m_nAASamples > 1 || mode.m_bUsingMultipleWindows)
		return false;
	if (window && !(SDL_GetWindowFlags(window) & SDL_WINDOW_VULKAN))
		return false;
	if (!window && (mode.m_DisplayMode.m_nWidth <= 0 || mode.m_DisplayMode.m_nHeight <= 0))
		return false;
	if (device_ && (window != window_ || adapter != adapter_ || device_->FrameOpen()))
		return false;

	const VkExtent2D oldExtent = headlessExtent_;
	headlessExtent_ = {
		static_cast<uint32_t>(std::max(0, mode.m_DisplayMode.m_nWidth)),
		static_cast<uint32_t>(std::max(0, mode.m_DisplayMode.m_nHeight))
	};
	try
	{
		auto initialDevice = device_ ? std::unique_ptr<VulkanDevice>{} : std::make_unique<VulkanDevice>();
		auto &native = initialDevice ? *initialDevice : *device_;
		if (initialDevice)
			native.Initialize(window, validationErrors, &description.id);
		native.ConfigurePresentation(mode.m_bWaitForVSync, mode.m_nBackBufferCount > 1 ? 3 : 2);
		native.PrepareSwapchain(GetDrawableExtent(window, headlessExtent_));
		if (initialDevice)
			device_ = std::move(initialDevice);
	}
	catch (const std::exception &error)
	{
		headlessExtent_ = oldExtent;
		std::fprintf(stderr, "Cannot set Vulkan mode: %s\n", error.what());
		return false;
	}
	window_ = window;
	adapter_ = adapter;
	description_ = description.properties;
	presentationSuspended_ = false;
	return true;
}

void VulkanShaderDevice::Shutdown()
{
	if (device_)
	{
		try
		{
			device_->WaitIdle();
		}
		catch (const std::exception &error)
		{
			std::fprintf(stderr, "%s\n", error.what());
		}
	}
	if (window_ && restoreGamma_)
		SDL_SetWindowGammaRamp(window_, originalRed_.data(), originalGreen_.data(), originalBlue_.data());
	restoreGamma_ = false;
	shaders_.clear();
	meshes_.clear();
	vertexBuffers_.clear();
	indexBuffers_.clear();
	dynamicVertices_.clear();
	dynamicIndices_.clear();
	draw_ = {};
	device_.reset();
	window_ = nullptr;
	adapter_ = -1;
	description_ = {};
	headlessExtent_ = {};
	presentationSuspended_ = false;
}

VulkanDevice &VulkanShaderDevice::Native()
{
	if (!device_)
		throw std::logic_error("The Vulkan shader device has no video mode");
	return *device_;
}

VkExtent2D VulkanShaderDevice::DrawableExtent() const
{
	return GetDrawableExtent(window_, headlessExtent_);
}

bool VulkanShaderDevice::BeginFrame(const VkClearColorValue &clear, VulkanDevice::Frame &frame,
	VulkanDevice::FrameTarget target)
{
	return device_ && !presentationSuspended_ && device_->BeginFrame(DrawableExtent(), clear, frame, target);
}

void VulkanShaderDevice::Present()
{
	if (device_ && device_->FrameOpen())
		device_->Present();
}

void VulkanShaderDevice::ReleaseResources()
{
	if (!device_ || presentationSuspended_)
		return;
	Present();
	device_->ReleaseSwapchain();
	for (const auto &mesh : meshes_)
		mesh->ReleaseAllocations();
	for (const auto &buffer : vertexBuffers_)
		buffer->ReleaseAllocation();
	for (const auto &buffer : indexBuffers_)
		buffer->ReleaseAllocation();
	for (const auto &stream : dynamicVertices_)
		stream.buffer->ReleaseAllocation();
	for (const auto &stream : dynamicIndices_)
		stream.buffer->ReleaseAllocation();
	presentationSuspended_ = true;
	if (shaderUtil_)
		shaderUtil_->OnThreadEvent(SHADER_THREAD_RELEASE_RESOURCES);
}

void VulkanShaderDevice::ReacquireResources()
{
	if (!device_ || !presentationSuspended_)
		return;
	device_->PrepareSwapchain(DrawableExtent());
	presentationSuspended_ = false;
	if (shaderUtil_)
		shaderUtil_->OnThreadEvent(SHADER_THREAD_ACQUIRE_RESOURCES);
}

ImageFormat VulkanShaderDevice::GetBackBufferFormat() const
{
	switch (BackBufferVkFormat())
	{
	case VK_FORMAT_B8G8R8A8_UNORM:
	case VK_FORMAT_B8G8R8A8_SRGB: return IMAGE_FORMAT_BGRA8888;
	case VK_FORMAT_R8G8B8A8_UNORM:
	case VK_FORMAT_R8G8B8A8_SRGB: return IMAGE_FORMAT_RGBA8888;
	default: return IMAGE_FORMAT_UNKNOWN;
	}
}

void VulkanShaderDevice::GetBackBufferDimensions(int &width, int &height) const
{
	const auto extent = device_ ? device_->BackBufferExtent() : VkExtent2D{};
	width = static_cast<int>(extent.width);
	height = static_cast<int>(extent.height);
}

void VulkanShaderDevice::GetWindowSize(int &width, int &height) const
{
	if (window_)
		SDL_GetWindowSize(window_, &width, &height);
	else
	{
		width = static_cast<int>(headlessExtent_.width);
		height = static_cast<int>(headlessExtent_.height);
	}
}

void VulkanShaderDevice::SpewDriverInfo() const
{
	if (device_)
		std::fprintf(stderr, "Vulkan adapter %d: %s (%04x:%04x), API %u.%u.%u, driver %#x\n",
			adapter_, description_.deviceName, description_.vendorID, description_.deviceID,
			VK_API_VERSION_MAJOR(description_.apiVersion), VK_API_VERSION_MINOR(description_.apiVersion),
			VK_API_VERSION_PATCH(description_.apiVersion), description_.driverVersion);
}

void VulkanShaderDevice::SetHardwareGammaRamp(float gamma, float tvMin, float tvMax, float tvExponent, bool tvEnabled)
{
	if (!window_ || !std::isfinite(gamma) || gamma <= 0.0f ||
		(tvEnabled && (!std::isfinite(tvExponent) || tvExponent <= 0.0f || !std::isfinite(tvMin) || !std::isfinite(tvMax))))
		return;
	if (!restoreGamma_ && SDL_GetWindowGammaRamp(window_, originalRed_.data(), originalGreen_.data(), originalBlue_.data()) != 0)
		return;

	std::array<uint16_t, 256> values;
	for (size_t i = 0; i < values.size(); ++i)
	{
		float corrected = std::pow(static_cast<float>(i) / 255.0f, gamma / 2.2f);
		if (tvEnabled)
			corrected = (std::pow(corrected, 2.2f / tvExponent) * (tvMax - tvMin) + tvMin) / 255.0f;
		values[i] = static_cast<uint16_t>(std::clamp(corrected, 0.0f, 1.0f) * 65535.0f);
	}
	if (SDL_SetWindowGammaRamp(window_, values.data(), values.data(), values.data()) == 0)
		restoreGamma_ = true;
}

bool VulkanShaderDevice::AddView(void *window)
{
	return window && window_ == window && device_;
}

void VulkanShaderDevice::RemoveView(void *window)
{
	if (AddView(window))
		ReleaseResources();
}

void VulkanShaderDevice::SetView(void *window)
{
	if (AddView(window))
		ReacquireResources();
	else if (!window)
		ReleaseResources();
}

IShaderBuffer *VulkanShaderDevice::CompileShader(const char *source, size_t size, const char *profile)
{
	try
	{
		return CompileHlsl(source, size, profile).release();
	}
	catch (const std::exception &error)
	{
		std::fprintf(stderr, "Vulkan shader compilation: %s\n", error.what());
		return nullptr;
	}
}

VulkanShaderModule *VulkanShaderDevice::CreateModule(IShaderBuffer *buffer, VkShaderStageFlagBits stage)
{
	if (!buffer || !device_)
		return nullptr;
	try
	{
		shaders_.push_back(std::make_unique<VulkanShaderModule>(device_->Device(), *buffer, stage));
		return shaders_.back().get();
	}
	catch (const std::exception &error)
	{
		std::fprintf(stderr, "Vulkan shader creation: %s\n", error.what());
		return nullptr;
	}
}

void VulkanShaderDevice::DestroyModule(const void *handle) { RemoveOwned(shaders_, handle); }

VkShaderModule VulkanShaderDevice::ShaderModule(const void *handle) const
{
	const auto found = std::find_if(shaders_.begin(), shaders_.end(), [handle](const auto &shader)
		{ return shader.get() == handle; });
	return found == shaders_.end() ? VK_NULL_HANDLE : (*found)->Handle();
}

VertexShaderHandle_t VulkanShaderDevice::CreateVertexShader(IShaderBuffer *buffer)
{
	return reinterpret_cast<VertexShaderHandle_t>(CreateModule(buffer, VK_SHADER_STAGE_VERTEX_BIT));
}

void VulkanShaderDevice::DestroyVertexShader(VertexShaderHandle_t shader) { DestroyModule(shader); }

GeometryShaderHandle_t VulkanShaderDevice::CreateGeometryShader(IShaderBuffer *buffer)
{
	return reinterpret_cast<GeometryShaderHandle_t>(CreateModule(buffer, VK_SHADER_STAGE_GEOMETRY_BIT));
}

void VulkanShaderDevice::DestroyGeometryShader(GeometryShaderHandle_t shader) { DestroyModule(shader); }

PixelShaderHandle_t VulkanShaderDevice::CreatePixelShader(IShaderBuffer *buffer)
{
	return reinterpret_cast<PixelShaderHandle_t>(CreateModule(buffer, VK_SHADER_STAGE_FRAGMENT_BIT));
}

void VulkanShaderDevice::DestroyPixelShader(PixelShaderHandle_t shader) { DestroyModule(shader); }

IMesh *VulkanShaderDevice::CreateStaticMesh(VertexFormat_t format, const char *, IMaterial *material)
{
	meshes_.push_back(std::make_unique<VulkanMesh>(Native(), format, material, draw_));
	return meshes_.back().get();
}

void VulkanShaderDevice::DestroyStaticMesh(IMesh *mesh) { RemoveOwned(meshes_, mesh); }

IVertexBuffer *VulkanShaderDevice::CreateVertexBuffer(ShaderBufferType_t type, VertexFormat_t format, int count, const char *)
{
	vertexBuffers_.push_back(std::make_unique<VulkanVertexBuffer>(Native(), format, count, IsDynamicBufferType(type)));
	return vertexBuffers_.back().get();
}

void VulkanShaderDevice::DestroyVertexBuffer(IVertexBuffer *buffer) { RemoveOwned(vertexBuffers_, buffer); }

IIndexBuffer *VulkanShaderDevice::CreateIndexBuffer(ShaderBufferType_t type, MaterialIndexFormat_t format, int count, const char *)
{
	indexBuffers_.push_back(std::make_unique<VulkanIndexBuffer>(Native(), format, count, IsDynamicBufferType(type)));
	return indexBuffers_.back().get();
}

void VulkanShaderDevice::DestroyIndexBuffer(IIndexBuffer *buffer) { RemoveOwned(indexBuffers_, buffer); }

IVertexBuffer *VulkanShaderDevice::GetDynamicVertexBuffer(int streamId, VertexFormat_t format, bool buffered)
{
	const auto found = std::find_if(dynamicVertices_.begin(), dynamicVertices_.end(), [&](const auto &stream)
		{ return stream.streamId == streamId && stream.buffered == buffered; });
	if (found != dynamicVertices_.end())
	{
		found->buffer->BeginCastBuffer(format);
		return found->buffer.get();
	}
	const auto stride = DescribeVertexInput(format, 0).binding.stride;
	if (stride == 0)
		return nullptr;
	const int count = DYNAMIC_VERTEX_BUFFER_MEMORY / stride;
	dynamicVertices_.push_back({streamId, buffered, std::make_unique<VulkanVertexBuffer>(Native(), format, count, true)});
	return dynamicVertices_.back().buffer.get();
}

IIndexBuffer *VulkanShaderDevice::GetDynamicIndexBuffer(MaterialIndexFormat_t format, bool buffered)
{
	const auto found = std::find_if(dynamicIndices_.begin(), dynamicIndices_.end(), [&](const auto &stream)
		{ return stream.format == format && stream.buffered == buffered; });
	if (found != dynamicIndices_.end())
	{
		found->buffer->BeginCastBuffer(format);
		return found->buffer.get();
	}
	dynamicIndices_.push_back({format, buffered, std::make_unique<VulkanIndexBuffer>(Native(), format, INDEX_BUFFER_SIZE, true)});
	return dynamicIndices_.back().buffer.get();
}

void VulkanShaderDevice::EnableNonInteractiveMode(MaterialNonInteractiveMode_t, ShaderNonInteractiveInfo_t *)
{
	// Source reserves the alternate loading presentation path for Xbox 360.
}

void VulkanShaderDevice::RefreshFrontBufferNonInteractive()
{
	// The PC loading path uses the regular presentation call.
}

void VulkanShaderDevice::HandleThreadEvent(uint32 event)
{
	switch (event)
	{
	case SHADER_THREAD_RELEASE_RESOURCES:
	case SHADER_THREAD_EVICT_RESOURCES:
	case SHADER_THREAD_DEVICE_LOST:
	case SHADER_THREAD_OTHER_APP_START:
		ReleaseResources();
		break;
	case SHADER_THREAD_ACQUIRE_RESOURCES:
	case SHADER_THREAD_OTHER_APP_END:
		ReacquireResources();
		break;
	default:
		break;
	}
}

#ifdef DX_TO_GL_ABSTRACTION
void VulkanShaderDevice::DoStartupShaderPreloading()
{
	// The conditional Source ABI entry is for ToGL translation. Vulkan variants are built by Waf.
}
#endif

bool VulkanDeviceManager::Connect(CreateInterfaceFn factory)
{
	if (!factory)
		return false;
	auto *util = static_cast<IShaderUtil *>(factory(SHADER_UTIL_INTERFACE_VERSION, nullptr));
	device_.SetShaderUtil(util);
	return util != nullptr;
}

void VulkanDeviceManager::Disconnect()
{
	Shutdown();
	device_.SetShaderUtil(nullptr);
}

void *VulkanDeviceManager::QueryInterface(const char *name)
{
	return name ? Sys_GetFactoryThis()(name, nullptr) : nullptr;
}

InitReturnVal_t VulkanDeviceManager::Init()
{
	if (!adapters_.empty())
		return INIT_OK;
	try
	{
		adapters_ = EnumerateAdapters();
		if (adapters_.empty())
		{
			std::fprintf(stderr, "No Vulkan 1.3 render adapters were found\n");
			return INIT_FAILED;
		}
		hardwareConfig_.SetAdapter(adapters_[selectedAdapter_]);
		return INIT_OK;
	}
	catch (const std::exception &error)
	{
		std::fprintf(stderr, "Vulkan adapter discovery: %s\n", error.what());
		return INIT_FAILED;
	}
}

void VulkanDeviceManager::Shutdown()
{
	device_.Shutdown();
	hardwareConfig_.Reset();
	adapters_.clear();
	callbacks_.clear();
	validationErrors_ = nullptr;
	selectedAdapter_ = 0;
}

bool VulkanDeviceManager::ValidAdapter(int adapter) const
{
	return adapter >= 0 && static_cast<size_t>(adapter) < adapters_.size();
}

int VulkanDeviceManager::GetAdapterCount() const { return static_cast<int>(adapters_.size()); }

void VulkanDeviceManager::GetAdapterInfo(int adapter, MaterialAdapterInfo_t &info) const
{
	info = {};
	if (!ValidAdapter(adapter))
		return;
	const auto &properties = adapters_[adapter].properties;
	std::snprintf(info.m_pDriverName, sizeof(info.m_pDriverName), "%s", properties.deviceName);
	info.m_VendorID = properties.vendorID;
	info.m_DeviceID = properties.deviceID;
	info.m_nDriverVersionLow = properties.driverVersion;
	info.m_nDXSupportLevel = info.m_nMaxDXSupportLevel = VulkanHardwareConfig::ShaderLevel;
}

bool VulkanDeviceManager::GetRecommendedConfigurationInfo(int adapter, int dxLevel, KeyValues *configuration)
{
	if (!ValidAdapter(adapter) || !configuration || (dxLevel != 0 && dxLevel != VulkanHardwareConfig::ShaderLevel))
		return false;
	configuration->SetInt("ConVar.mat_antialias", 0);
	configuration->SetInt("ConVar.mat_aaquality", 0);
	return true;
}

int VulkanDeviceManager::DisplayIndex() const
{
	if (device_.Window())
		return std::max(0, SDL_GetWindowDisplayIndex(device_.Window()));
	return 0;
}

int VulkanDeviceManager::GetModeCount(int adapter) const
{
	if (!ValidAdapter(adapter) || !SDL_WasInit(SDL_INIT_VIDEO))
		return 0;
	return std::max(0, SDL_GetNumDisplayModes(DisplayIndex()));
}

void VulkanDeviceManager::GetModeInfo(ShaderDisplayMode_t *info, int adapter, int mode) const
{
	if (!info)
		return;
	*info = ShaderDisplayMode_t{};
	SDL_DisplayMode display{};
	if (mode >= 0 && mode < GetModeCount(adapter) && SDL_GetDisplayMode(DisplayIndex(), mode, &display) == 0)
		SetSdlMode(*info, display);
}

void VulkanDeviceManager::GetCurrentModeInfo(ShaderDisplayMode_t *info, int adapter) const
{
	if (!info)
		return;
	*info = ShaderDisplayMode_t{};
	if (!ValidAdapter(adapter))
		return;
	SDL_DisplayMode display{};
	if (SDL_WasInit(SDL_INIT_VIDEO) && SDL_GetCurrentDisplayMode(DisplayIndex(), &display) == 0)
		SetSdlMode(*info, display);
	else if (adapter == device_.GetCurrentAdapter())
	{
		device_.GetBackBufferDimensions(info->m_nWidth, info->m_nHeight);
		info->m_Format = device_.GetBackBufferFormat();
	}
}

bool VulkanDeviceManager::SetAdapter(int adapter, int flags)
{
	if (!ValidAdapter(adapter) || (device_.IsUsingGraphics() && adapter != device_.GetCurrentAdapter()))
		return false;
	if ((flags & MATERIAL_INIT_REFERENCE_RASTERIZER) &&
		adapters_[adapter].properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU)
		return false;
	selectedAdapter_ = adapter;
	hardwareConfig_.SetAdapter(adapters_[adapter]);
	return true;
}

CreateInterfaceFn VulkanDeviceManager::SetMode(void *window, int adapter, const ShaderDeviceInfo_t &mode)
{
	if (adapter == -1)
		adapter = selectedAdapter_;
	if (!ValidAdapter(adapter) || !device_.SetMode(static_cast<SDL_Window *>(window), adapter, adapters_[adapter], mode, validationErrors_))
		return nullptr;
	SetAdapter(adapter, 0);
	const auto callbacks = callbacks_;
	for (const auto callback : callbacks)
		callback();
	return Sys_GetFactoryThis();
}

void VulkanDeviceManager::AddModeChangeCallback(ShaderModeChangeCallbackFunc_t callback)
{
	if (callback && std::find(callbacks_.begin(), callbacks_.end(), callback) == callbacks_.end())
		callbacks_.push_back(callback);
}

void VulkanDeviceManager::RemoveModeChangeCallback(ShaderModeChangeCallbackFunc_t callback)
{
	callbacks_.erase(std::remove(callbacks_.begin(), callbacks_.end(), callback), callbacks_.end());
}
} // namespace sourcevk
