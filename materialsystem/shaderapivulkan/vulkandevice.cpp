#include "vulkandevice.h"

#include <SDL.h>
#include <SDL_vulkan.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace sourcevk
{
void Check(VkResult result, const char *operation)
{
	if (result != VK_SUCCESS)
		throw std::runtime_error(std::string(operation) + " failed (VkResult " + std::to_string(result) + ")");
}

namespace
{
constexpr uint32_t InvalidFamily = std::numeric_limits<uint32_t>::max();
constexpr VkImageAspectFlags DepthStencilAspects = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;

template <typename T, typename Query>
std::vector<T> Enumerate(Query query, const char *operation)
{
	VkResult result;
	std::vector<T> values;
	do
	{
		uint32_t count = 0;
		Check(query(&count, nullptr), operation);
		if (count == 0)
			return {};
		values.resize(count);
		result = query(&count, values.data());
		values.resize(count);
	} while (result == VK_INCOMPLETE);
	Check(result, operation);
	return values;
}

bool HasExtension(const std::vector<VkExtensionProperties> &extensions, const char *name)
{
	return std::any_of(extensions.begin(), extensions.end(),
		[name](const VkExtensionProperties &extension) { return std::strcmp(extension.extensionName, name) == 0; });
}

VKAPI_ATTR VkBool32 VKAPI_CALL DebugMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
	VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT *data, void *userData)
{
	if (severity == VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
		static_cast<std::atomic_uint *>(userData)->fetch_add(1, std::memory_order_relaxed);
	std::fprintf(stderr, "%s\n", data->pMessage);
	return VK_FALSE;
}

VkSemaphore CreateBinarySemaphore(VkDevice device)
{
	VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
	VkSemaphore semaphore = VK_NULL_HANDLE;
	Check(vkCreateSemaphore(device, &info, nullptr, &semaphore), "vkCreateSemaphore");
	return semaphore;
}

void TransitionImage(VkCommandBuffer commands, VkImage image, VkImageAspectFlags aspects,
	VkImageLayout oldLayout, VkImageLayout newLayout,
	VkPipelineStageFlags2 sourceStage, VkAccessFlags2 sourceAccess,
	VkPipelineStageFlags2 targetStage, VkAccessFlags2 targetAccess)
{
	VkImageMemoryBarrier2 imageBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
	imageBarrier.srcStageMask = sourceStage;
	imageBarrier.srcAccessMask = sourceAccess;
	imageBarrier.dstStageMask = targetStage;
	imageBarrier.dstAccessMask = targetAccess;
	imageBarrier.oldLayout = oldLayout;
	imageBarrier.newLayout = newLayout;
	imageBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	imageBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	imageBarrier.image = image;
	imageBarrier.subresourceRange = {aspects, 0, 1, 0, 1};
	VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
	dependency.imageMemoryBarrierCount = 1;
	dependency.pImageMemoryBarriers = &imageBarrier;
	vkCmdPipelineBarrier2(commands, &dependency);
}

VkSurfaceFormatKHR ChooseSurfaceFormat(const std::vector<VkSurfaceFormatKHR> &formats)
{
	if (formats.empty())
		throw std::runtime_error("Vulkan surface exposes no formats");
	for (VkFormat preferred : {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB})
	{
		for (const VkSurfaceFormatKHR &format : formats)
		{
			if (format.format == preferred && format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
				return format;
		}
	}
	return formats.front();
}

int DeviceRank(VkPhysicalDeviceType type)
{
	switch (type)
	{
	case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 4;
	case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 3;
	case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 2;
	case VK_PHYSICAL_DEVICE_TYPE_CPU: return 1;
	default: return 0;
	}
}

void CheckLoaderVersion()
{
	uint32_t version = 0;
	Check(vkEnumerateInstanceVersion(&version), "vkEnumerateInstanceVersion");
	if (version < VK_API_VERSION_1_3)
		throw std::runtime_error("The Vulkan loader must support Vulkan 1.3");
}

VulkanAdapter ReadAdapter(VkPhysicalDevice device)
{
	VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
	VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
	vkGetPhysicalDeviceProperties2(device, &properties);
	VulkanAdapter adapter{};
	std::copy_n(id.deviceUUID, adapter.id.size(), adapter.id.begin());
	adapter.properties = properties.properties;
	return adapter;
}

std::vector<VkPhysicalDevice> PhysicalDevices(VkInstance instance)
{
	return Enumerate<VkPhysicalDevice>(
		[instance](uint32_t *count, VkPhysicalDevice *values) { return vkEnumeratePhysicalDevices(instance, count, values); },
		"vkEnumeratePhysicalDevices");
}

std::vector<VkExtensionProperties> DeviceExtensions(VkPhysicalDevice device)
{
	return Enumerate<VkExtensionProperties>(
		[device](uint32_t *count, VkExtensionProperties *values)
		{ return vkEnumerateDeviceExtensionProperties(device, nullptr, count, values); },
		"vkEnumerateDeviceExtensionProperties");
}

std::vector<VkQueueFamilyProperties> QueueFamilies(VkPhysicalDevice device)
{
	uint32_t count = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
	std::vector<VkQueueFamilyProperties> families(count);
	vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());
	families.resize(count);
	return families;
}

bool HasRequiredFeatures(VkPhysicalDevice device, VkPhysicalDeviceFeatures *supported = nullptr)
{
	VkPhysicalDeviceVulkan13Features features13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
	VkPhysicalDeviceVulkan12Features features12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &features13};
	VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &features12};
	vkGetPhysicalDeviceFeatures2(device, &features);
	if (supported)
		*supported = features.features;
	return features13.dynamicRendering && features13.synchronization2 && features12.timelineSemaphore;
}

VkFormat ChooseDepthStencilFormat(VkPhysicalDevice physicalDevice)
{
	for (VkFormat format : {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT})
	{
		VkFormatProperties properties;
		vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &properties);
		if (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
			return format;
	}
	return VK_FORMAT_UNDEFINED;
}

} // namespace

std::vector<VulkanAdapter> EnumerateAdapters()
{
	CheckLoaderVersion();
	VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.pApplicationName = "Source Engine Vulkan";
	app.apiVersion = VK_API_VERSION_1_3;
	VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	info.pApplicationInfo = &app;
	VkInstance instance = VK_NULL_HANDLE;
	Check(vkCreateInstance(&info, nullptr, &instance), "vkCreateInstance (adapter enumeration)");
	const auto destroy = [](VkInstance handle) { vkDestroyInstance(handle, nullptr); };
	std::unique_ptr<VkInstance_T, decltype(destroy)> owner(instance, destroy);

	std::vector<VulkanAdapter> adapters;
	for (VkPhysicalDevice device : PhysicalDevices(instance))
	{
		auto adapter = ReadAdapter(device);
		VkPhysicalDeviceFeatures supported{};
		if (adapter.properties.apiVersion < VK_API_VERSION_1_3 || !HasRequiredFeatures(device, &supported) ||
			!HasExtension(DeviceExtensions(device), VK_KHR_SWAPCHAIN_EXTENSION_NAME) ||
			ChooseDepthStencilFormat(device) == VK_FORMAT_UNDEFINED)
			continue;

		const auto families = QueueFamilies(device);
		if (!std::any_of(families.begin(), families.end(), [](const VkQueueFamilyProperties &family)
			{ return family.queueCount && (family.queueFlags & VK_QUEUE_GRAPHICS_BIT); }))
			continue;
		adapter.supportsBCTextures = supported.textureCompressionBC;
		if (supported.samplerAnisotropy)
			adapter.maxSamplerAnisotropy = adapter.properties.limits.maxSamplerAnisotropy;
		VkPhysicalDeviceMemoryProperties memory{};
		vkGetPhysicalDeviceMemoryProperties(device, &memory);
		for (uint32_t i = 0; i < memory.memoryHeapCount; ++i)
		{
			if (memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
				adapter.deviceLocalMemory += memory.memoryHeaps[i].size;
		}
		adapters.push_back(adapter);
	}
	std::sort(adapters.begin(), adapters.end(), [](const VulkanAdapter &a, const VulkanAdapter &b)
	{
		const int rankA = DeviceRank(a.properties.deviceType);
		const int rankB = DeviceRank(b.properties.deviceType);
		return rankA == rankB ? a.id < b.id : rankA > rankB;
	});
	return adapters;
}


VulkanDevice::~VulkanDevice()
{
	if (device_)
	{
		if (vkDeviceWaitIdle(device_) == VK_SUCCESS)
			WaitForPresentation();
		DestroySwapchain();
		for (FrameSlot &slot : slots_)
		{
			slot.materialDescriptors.reset();
			slot.resources.clear();
			slot.uniforms.reset();
			vkDestroySemaphore(device_, slot.imageAvailable, nullptr);
			vkDestroyCommandPool(device_, slot.pool, nullptr);
		}
		vkDestroyDescriptorSetLayout(device_, materialDescriptorLayout_, nullptr);
		vkDestroySemaphore(device_, timeline_, nullptr);
		SavePipelineCacheFile();
		vkDestroyPipelineCache(device_, pipelineCache_, nullptr);
		if (allocator_)
			vmaDestroyAllocator(allocator_);
		vkDestroyDevice(device_, nullptr);
	}
	if (instance_)
	{
		vkDestroySurfaceKHR(instance_, surface_, nullptr);
		if (messenger_)
		{
			auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
				vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
			destroyMessenger(instance_, messenger_, nullptr);
		}
		vkDestroyInstance(instance_, nullptr);
	}
}

void VulkanDevice::Initialize(SDL_Window *window, std::atomic_uint *validationErrors, const AdapterId *adapter)
{
	if (instance_)
		throw std::logic_error("VulkanDevice is already initialized");
	CreateInstance(window, validationErrors);
	CreateSurface(window);
	SelectPhysicalDevice(adapter);
	CreateDevice();
	CreateFrameSlots();
}

void VulkanDevice::CreateInstance(SDL_Window *window, std::atomic_uint *validationErrors)
{
	CheckLoaderVersion();

	std::vector<const char *> extensions;
	if (window)
	{
		unsigned extensionCount = 0;
		if (!SDL_Vulkan_GetInstanceExtensions(window, &extensionCount, nullptr))
			throw std::runtime_error(SDL_GetError());
		extensions.resize(extensionCount);
		if (!SDL_Vulkan_GetInstanceExtensions(window, &extensionCount, extensions.data()))
			throw std::runtime_error(SDL_GetError());
		extensions.resize(extensionCount);
	}
	else
		extensions = {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME};

	const auto available = Enumerate<VkExtensionProperties>(
		[](uint32_t *count, VkExtensionProperties *values)
		{ return vkEnumerateInstanceExtensionProperties(nullptr, count, values); },
		"vkEnumerateInstanceExtensionProperties");
	if (!window && !HasExtension(available, VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME))
		throw std::runtime_error("Headless mode requires VK_EXT_headless_surface");
	surfaceMaintenance_ = HasExtension(available, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME) &&
		HasExtension(available, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
	if (surfaceMaintenance_)
	{
		extensions.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
		extensions.push_back(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
	}

	const char *validationLayer = "VK_LAYER_KHRONOS_validation";
	VkValidationFeatureEnableEXT synchronizationValidation = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
	VkValidationFeaturesEXT validationFeatures{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
	validationFeatures.enabledValidationFeatureCount = 1;
	validationFeatures.pEnabledValidationFeatures = &synchronizationValidation;

	VkDebugUtilsMessengerCreateInfoEXT debugInfo{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
	debugInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
	debugInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
		VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
	debugInfo.pfnUserCallback = DebugMessage;
	debugInfo.pUserData = validationErrors;

	VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
	application.pApplicationName = "Source Engine Vulkan";
	application.apiVersion = VK_API_VERSION_1_3;
	VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	info.pApplicationInfo = &application;
	if (validationErrors)
	{
		extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
		extensions.push_back(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
		info.enabledLayerCount = 1;
		info.ppEnabledLayerNames = &validationLayer;
		validationFeatures.pNext = &debugInfo;
		info.pNext = &validationFeatures;
	}
	info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
	info.ppEnabledExtensionNames = extensions.data();
	Check(vkCreateInstance(&info, nullptr, &instance_), "vkCreateInstance");

	if (validationErrors)
	{
		auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
			vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
		if (!createMessenger)
			throw std::runtime_error("vkCreateDebugUtilsMessengerEXT is unavailable");
		Check(createMessenger(instance_, &debugInfo, nullptr, &messenger_), "vkCreateDebugUtilsMessengerEXT");
	}
}

void VulkanDevice::CreateSurface(SDL_Window *window)
{
	if (window)
	{
		if (!SDL_Vulkan_CreateSurface(window, instance_, &surface_))
			throw std::runtime_error(SDL_GetError());
		return;
	}

	auto createHeadlessSurface = reinterpret_cast<PFN_vkCreateHeadlessSurfaceEXT>(
		vkGetInstanceProcAddr(instance_, "vkCreateHeadlessSurfaceEXT"));
	if (!createHeadlessSurface)
		throw std::runtime_error("vkCreateHeadlessSurfaceEXT is unavailable");
	VkHeadlessSurfaceCreateInfoEXT info{VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
	Check(createHeadlessSurface(instance_, &info, nullptr, &surface_), "vkCreateHeadlessSurfaceEXT");
}


void VulkanDevice::SelectPhysicalDevice(const AdapterId *requested)
{
	int bestRank = -1;
	for (VkPhysicalDevice candidate : PhysicalDevices(instance_))
	{
		const auto adapter = ReadAdapter(candidate);
		const int rank = DeviceRank(adapter.properties.deviceType);
		if (adapter.properties.apiVersion < VK_API_VERSION_1_3 || rank < bestRank ||
			(requested && adapter.id != *requested))
			continue;

		VkPhysicalDeviceFeatures supported{};
		if (!HasRequiredFeatures(candidate, &supported))
			continue;

		const auto extensions = DeviceExtensions(candidate);
		if (!HasExtension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
			continue;

		const auto families = QueueFamilies(candidate);
		uint32_t graphics = InvalidFamily;
		uint32_t present = InvalidFamily;
		for (uint32_t i = 0; i < families.size(); ++i)
		{
			if (!families[i].queueCount)
				continue;
			const bool supportsGraphics = (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
			VkBool32 supportsPresent = VK_FALSE;
			Check(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface_, &supportsPresent),
				"vkGetPhysicalDeviceSurfaceSupportKHR");
			if (supportsGraphics && supportsPresent)
			{
				graphics = present = i;
				break;
			}
			if (supportsGraphics && graphics == InvalidFamily)
				graphics = i;
			if (supportsPresent && present == InvalidFamily)
				present = i;
		}

		if (graphics == InvalidFamily || present == InvalidFamily ||
			(rank == bestRank && (graphicsFamily_ == presentFamily_ || graphics != present)))
			continue;

		VkSurfaceCapabilitiesKHR caps;
		Check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(candidate, surface_, &caps),
			"vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
		uint32_t formatCount = 0;
		Check(vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, surface_, &formatCount, nullptr),
			"vkGetPhysicalDeviceSurfaceFormatsKHR");
		if (formatCount == 0 || !(caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
			continue;

		const VkFormat depthStencilFormat = ChooseDepthStencilFormat(candidate);
		if (depthStencilFormat == VK_FORMAT_UNDEFINED)
			continue;

		bestRank = rank;
		physicalDevice_ = candidate;
		depthStencilFormat_ = depthStencilFormat;
		supportsBCTextures_ = supported.textureCompressionBC;
		maxSamplerAnisotropy_ = supported.samplerAnisotropy ? adapter.properties.limits.maxSamplerAnisotropy : 0.0f;
		presentFences_ = false;
		if (surfaceMaintenance_ && HasExtension(extensions, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME))
		{
			VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance{
				VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
			VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &maintenance};
			vkGetPhysicalDeviceFeatures2(candidate, &features);
			presentFences_ = maintenance.swapchainMaintenance1;
		}
		graphicsFamily_ = graphics;
		presentFamily_ = present;
	}

	if (!physicalDevice_)
		throw std::runtime_error(requested ? "The selected Vulkan adapter cannot present to this surface" :
			"No Vulkan 1.3 adapter can render and present to this surface");
}

void VulkanDevice::CreateDevice()
{
	const float priority = 1.0f;
	VkDeviceQueueCreateInfo queues[2] = {};
	const uint32_t families[] = {graphicsFamily_, presentFamily_};
	for (uint32_t i = 0; i < 2; ++i)
	{
		queues[i].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		queues[i].queueFamilyIndex = families[i];
		queues[i].queueCount = 1;
		queues[i].pQueuePriorities = &priority;
	}

	VkPhysicalDeviceVulkan13Features features13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
	features13.dynamicRendering = VK_TRUE;
	features13.synchronization2 = VK_TRUE;
	VkPhysicalDeviceVulkan12Features features12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &features13};
	features12.timelineSemaphore = VK_TRUE;

	VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance{
		VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
	maintenance.swapchainMaintenance1 = VK_TRUE;
	if (presentFences_)
		features13.pNext = &maintenance;

	VkPhysicalDeviceFeatures enabledFeatures{};
	enabledFeatures.textureCompressionBC = supportsBCTextures_;
	enabledFeatures.samplerAnisotropy = maxSamplerAnisotropy_ > 1.0f;

	const char *extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME};
	VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &features12};
	info.pEnabledFeatures = &enabledFeatures;
	info.queueCreateInfoCount = graphicsFamily_ == presentFamily_ ? 1 : 2;
	info.pQueueCreateInfos = queues;
	info.enabledExtensionCount = presentFences_ ? 2 : 1;
	info.ppEnabledExtensionNames = extensions;
	Check(vkCreateDevice(physicalDevice_, &info, nullptr, &device_), "vkCreateDevice");
	vkGetDeviceQueue(device_, graphicsFamily_, 0, &graphicsQueue_);
	vkGetDeviceQueue(device_, presentFamily_, 0, &presentQueue_);

	VmaAllocatorCreateInfo allocatorInfo{};
	allocatorInfo.instance = instance_;
	allocatorInfo.physicalDevice = physicalDevice_;
	allocatorInfo.device = device_;
	allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3;
	Check(vmaCreateAllocator(&allocatorInfo, &allocator_), "vmaCreateAllocator");

	VkPipelineCacheCreateInfo cacheInfo{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
	Check(vkCreatePipelineCache(device_, &cacheInfo, nullptr, &pipelineCache_), "vkCreatePipelineCache");
}

void VulkanDevice::CreateFrameSlots()
{
	materialDescriptorLayout_ = CreateMaterialDescriptorLayout(device_);
	VkSemaphoreTypeCreateInfo timelineInfo{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
	timelineInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
	VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &timelineInfo};
	Check(vkCreateSemaphore(device_, &semaphoreInfo, nullptr, &timeline_), "vkCreateSemaphore (timeline)");

	VkPhysicalDeviceProperties properties;
	vkGetPhysicalDeviceProperties(physicalDevice_, &properties);
	for (FrameSlot &slot : slots_)
	{
		VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
		poolInfo.queueFamilyIndex = graphicsFamily_;
		Check(vkCreateCommandPool(device_, &poolInfo, nullptr, &slot.pool), "vkCreateCommandPool");
		VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
		allocation.commandPool = slot.pool;
		allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocation.commandBufferCount = 1;
		Check(vkAllocateCommandBuffers(device_, &allocation, &slot.commands), "vkAllocateCommandBuffers");
		slot.uniforms = std::make_unique<FrameUniforms>(allocator_, properties.limits);
		slot.materialDescriptors = std::make_unique<FrameMaterialDescriptors>(device_, materialDescriptorLayout_);
		slot.imageAvailable = CreateBinarySemaphore(device_);
	}
}

bool VulkanDevice::UpdateSwapchain(VkExtent2D drawableExtent)
{
	if (drawableExtent.width == 0 || drawableExtent.height == 0)
		return false;
	if (!swapchainDirty_ && drawableExtent.width == drawableExtent_.width && drawableExtent.height == drawableExtent_.height)
		return true;

	VkSurfaceCapabilitiesKHR caps;
	Check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_, surface_, &caps),
		"vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
	VkExtent2D extent = caps.currentExtent;
	if (extent.width == std::numeric_limits<uint32_t>::max())
	{
		extent.width = std::clamp(drawableExtent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
		extent.height = std::clamp(drawableExtent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
	}
	if (extent.width == 0 || extent.height == 0)
		return false;

	const auto formats = Enumerate<VkSurfaceFormatKHR>(
		[this](uint32_t *count, VkSurfaceFormatKHR *values)
		{ return vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, count, values); },
		"vkGetPhysicalDeviceSurfaceFormatsKHR");
	const auto format = ChooseSurfaceFormat(formats);
	uint32_t imageCount = std::max(caps.minImageCount, imageCount_);
	if (caps.maxImageCount)
		imageCount = std::min(imageCount, caps.maxImageCount);
	VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	for (auto mode : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
		VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
	{
		if (caps.supportedCompositeAlpha & mode)
		{
			alpha = mode;
			break;
		}
	}

	const uint32_t families[] = {graphicsFamily_, presentFamily_};
	VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
	info.surface = surface_;
	info.minImageCount = imageCount;
	info.imageFormat = format.format;
	info.imageColorSpace = format.colorSpace;
	info.imageExtent = extent;
	info.imageArrayLayers = 1;
	info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	if (graphicsFamily_ != presentFamily_)
	{
		info.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
		info.queueFamilyIndexCount = 2;
		info.pQueueFamilyIndices = families;
	}
	info.preTransform = caps.currentTransform;
	info.compositeAlpha = alpha;
	info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
	if (!verticalSync_)
	{
		const auto presentModes = Enumerate<VkPresentModeKHR>(
			[this](uint32_t *count, VkPresentModeKHR *modes)
			{ return vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice_, surface_, count, modes); },
			"vkGetPhysicalDeviceSurfacePresentModesKHR");
		for (VkPresentModeKHR preferred : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR})
		{
			if (std::find(presentModes.begin(), presentModes.end(), preferred) != presentModes.end())
			{
				info.presentMode = preferred;
				break;
			}
		}
	}
	info.clipped = VK_TRUE;
	info.oldSwapchain = swapchain_;

	if (swapchain_)
	{
		if (presentFences_)
		{
			VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
			wait.semaphoreCount = 1;
			wait.pSemaphores = &timeline_;
			wait.pValues = &lastSubmission_;
			Check(vkWaitSemaphores(device_, &wait, UINT64_MAX), "vkWaitSemaphores (swapchain)");
			Check(WaitForPresentation(), "vkWaitForFences (swapchain)");
		}
		else
			WaitIdle();
	}
	VkSwapchainKHR replacement = VK_NULL_HANDLE;
	const VkResult result = vkCreateSwapchainKHR(device_, &info, nullptr, &replacement);
	// Passing oldSwapchain retires it even when swapchain creation fails.
	DestroySwapchain();
	if (result == VK_ERROR_OUT_OF_DATE_KHR)
		return false;
	Check(result, "vkCreateSwapchainKHR");
	swapchain_ = replacement;

	try
	{
		const auto images = Enumerate<VkImage>(
			[this](uint32_t *count, VkImage *values) { return vkGetSwapchainImagesKHR(device_, swapchain_, count, values); },
			"vkGetSwapchainImagesKHR");
		images_.resize(images.size());
		for (size_t i = 0; i < images.size(); ++i)
		{
			SwapchainImage &image = images_[i];
			image.image = images[i];
			VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
			view.image = image.image;
			view.viewType = VK_IMAGE_VIEW_TYPE_2D;
			view.format = format.format;
			view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
			Check(vkCreateImageView(device_, &view, nullptr, &image.view), "vkCreateImageView");
			image.renderFinished = CreateBinarySemaphore(device_);
			if (presentFences_)
			{
				VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
				Check(vkCreateFence(device_, &fence, nullptr, &image.presentFence), "vkCreateFence (present)");
			}
		}

		for (FrameSlot &slot : slots_)
			CreateAttachment(slot.depthStencil, extent, depthStencilFormat_,
				VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, DepthStencilAspects);
	}
	catch (...)
	{
		DestroySwapchain();
		throw;
	}

	drawableExtent_ = drawableExtent;
	colorFormat_ = format.format;
	extent_ = extent;
	backBufferTransferDst_ = (info.imageUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0;
	swapchainDirty_ = false;
	return true;
}

void VulkanDevice::CreateAttachment(Attachment &attachment, VkExtent2D extent, VkFormat format,
	VkImageUsageFlags usage, VkImageAspectFlags aspects)
{
	VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	image.imageType = VK_IMAGE_TYPE_2D;
	image.format = format;
	image.extent = {extent.width, extent.height, 1};
	image.mipLevels = 1;
	image.arrayLayers = 1;
	image.samples = VK_SAMPLE_COUNT_1_BIT;
	image.tiling = VK_IMAGE_TILING_OPTIMAL;
	image.usage = usage;
	VmaAllocationCreateInfo memory{};
	memory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	Check(vmaCreateImage(allocator_, &image, &memory, &attachment.image, &attachment.allocation, nullptr),
		"vmaCreateImage (render attachment)");

	VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
	view.image = attachment.image;
	view.viewType = VK_IMAGE_VIEW_TYPE_2D;
	view.format = format;
	view.subresourceRange = {aspects, 0, 1, 0, 1};
	const VkResult result = vkCreateImageView(device_, &view, nullptr, &attachment.view);
	if (result != VK_SUCCESS)
	{
		DestroyAttachment(attachment);
		Check(result, "vkCreateImageView (render attachment)");
	}
}

void VulkanDevice::DestroyAttachment(Attachment &attachment)
{
	vkDestroyImageView(device_, attachment.view, nullptr);
	if (attachment.image)
		vmaDestroyImage(allocator_, attachment.image, attachment.allocation);
	attachment = {};
}

VkResult VulkanDevice::WaitForPresentation() const
{
	for (const SwapchainImage &image : images_)
	{
		if (!image.presentPending)
			continue;
		const VkResult result = vkWaitForFences(device_, 1, &image.presentFence, VK_TRUE, UINT64_MAX);
		if (result != VK_SUCCESS)
			return result;
	}
	return VK_SUCCESS;
}

void VulkanDevice::DestroySwapchain()
{
	for (FrameSlot &slot : slots_)
	{
		DestroyAttachment(slot.depthStencil);
		DestroyAttachment(slot.offscreenColor);
		slot.offscreenUsed = false;
	}
	for (const SwapchainImage &image : images_)
	{
		vkDestroyFence(device_, image.presentFence, nullptr);
		vkDestroySemaphore(device_, image.renderFinished, nullptr);
		vkDestroyImageView(device_, image.view, nullptr);
	}
	images_.clear();
	vkDestroySwapchainKHR(device_, swapchain_, nullptr);
	swapchain_ = VK_NULL_HANDLE;
	extent_ = {};
	colorFormat_ = VK_FORMAT_UNDEFINED;
	backBufferTransferDst_ = false;
	swapchainDirty_ = true;
}

bool VulkanDevice::BeginFrame(VkExtent2D drawableExtent, const VkClearColorValue &clear, Frame &frame,
	FrameTarget target)
{
	if (!device_ || frameOpen_)
		throw std::logic_error("BeginFrame requires an initialized device with no open frame");
	if (!UpdateSwapchain(drawableExtent))
		return false;

	FrameSlot &slot = slots_[slotIndex_];
	if (slot.lastSubmission)
	{
		VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
		wait.semaphoreCount = 1;
		wait.pSemaphores = &timeline_;
		wait.pValues = &slot.lastSubmission;
		Check(vkWaitSemaphores(device_, &wait, UINT64_MAX), "vkWaitSemaphores");
	}

	slot.materialDescriptors->Reset();
	slot.resources.clear();
	slot.uniforms->Reset();
	const bool offscreen = target == FrameTarget::Offscreen;
	if (offscreen)
	{
		if (!backBufferTransferDst_)
			throw std::runtime_error("The Vulkan surface does not support copying to its back buffer");
		if (!slot.offscreenColor.image)
			CreateAttachment(slot.offscreenColor, extent_, colorFormat_,
				VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
	}

	const VkResult acquire = vkAcquireNextImageKHR(device_, swapchain_, 16'000'000, slot.imageAvailable,
		VK_NULL_HANDLE, &imageIndex_);
	switch (acquire)
	{
	case VK_ERROR_OUT_OF_DATE_KHR:
		swapchainDirty_ = true;
		return false;
	case VK_NOT_READY:
	case VK_TIMEOUT:
		return false;
	case VK_SUBOPTIMAL_KHR:
		swapchainDirty_ = true;
		break;
	default:
		Check(acquire, "vkAcquireNextImageKHR");
	}

	Check(vkResetCommandPool(device_, slot.pool, 0), "vkResetCommandPool");
	VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	Check(vkBeginCommandBuffer(slot.commands, &begin), "vkBeginCommandBuffer");

	SwapchainImage &image = images_[imageIndex_];
	if (image.presentPending)
	{
		Check(vkWaitForFences(device_, 1, &image.presentFence, VK_TRUE, UINT64_MAX), "vkWaitForFences (present)");
		Check(vkResetFences(device_, 1, &image.presentFence), "vkResetFences (present)");
		image.presentPending = false;
	}
	if (offscreen)
	{
		TransitionImage(slot.commands, slot.offscreenColor.image, VK_IMAGE_ASPECT_COLOR_BIT,
			slot.offscreenUsed ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
			VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			slot.offscreenUsed ? VK_PIPELINE_STAGE_2_COPY_BIT : VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
	}
	else
	{
		// The acquire wait covers the first transition. Clearing discards the old contents.
		TransitionImage(slot.commands, image.image, VK_IMAGE_ASPECT_COLOR_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
	}
	constexpr VkPipelineStageFlags2 depthTests =
		VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
	TransitionImage(slot.commands, slot.depthStencil.image, DepthStencilAspects,
		VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
		depthTests, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, depthTests,
		VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

	frame = {slot.commands, extent_, colorFormat_, depthStencilFormat_};
	frameTarget_ = target;
	frameOpen_ = true;
	BeginRendering(clear, VK_ATTACHMENT_LOAD_OP_CLEAR);
	return true;
}

void VulkanDevice::BeginRendering(const VkClearColorValue &clear, VkAttachmentLoadOp loadOp)
{
	const FrameSlot &slot = slots_[slotIndex_];
	VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	color.imageView = frameTarget_ == FrameTarget::Offscreen ? slot.offscreenColor.view : images_[imageIndex_].view;
	color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	color.loadOp = loadOp;
	color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	color.clearValue.color = clear;
	VkRenderingAttachmentInfo depthStencil{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	depthStencil.imageView = slot.depthStencil.view;
	depthStencil.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	depthStencil.loadOp = loadOp;
	depthStencil.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	depthStencil.clearValue.depthStencil = {1.0f, 0};

	VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
	rendering.renderArea.extent = extent_;
	rendering.layerCount = 1;
	rendering.colorAttachmentCount = 1;
	rendering.pColorAttachments = &color;
	rendering.pDepthAttachment = &depthStencil;
	rendering.pStencilAttachment = &depthStencil;
	vkCmdBeginRendering(slot.commands, &rendering);
}

VkCommandBuffer VulkanDevice::PauseRenderingForTransfer()
{
	if (!frameOpen_ || renderingPaused_)
		throw std::logic_error("A Vulkan frame transfer requires active rendering");
	const VkCommandBuffer commands = slots_[slotIndex_].commands;
	vkCmdEndRendering(commands);
	renderingPaused_ = true;
	return commands;
}

void VulkanDevice::ResumeRenderingAfterTransfer()
{
	if (!renderingPaused_)
		throw std::logic_error("Resuming Vulkan rendering requires a frame transfer");
	const FrameSlot &slot = slots_[slotIndex_];
	const VkImage colorImage = frameTarget_ == FrameTarget::Offscreen ? slot.offscreenColor.image : images_[imageIndex_].image;
	constexpr VkPipelineStageFlags2 colorOutput = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	constexpr VkPipelineStageFlags2 depthTests =
		VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
	TransitionImage(slot.commands, colorImage, VK_IMAGE_ASPECT_COLOR_BIT,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		colorOutput, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, colorOutput,
		VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
	TransitionImage(slot.commands, slot.depthStencil.image, DepthStencilAspects,
		VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
		depthTests, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, depthTests,
		VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
	BeginRendering({}, VK_ATTACHMENT_LOAD_OP_LOAD);
	renderingPaused_ = false;
}

void VulkanDevice::Present()
{
	if (!frameOpen_ || renderingPaused_)
		throw std::logic_error("Present requires an active Vulkan rendering pass");
	FrameSlot &slot = slots_[slotIndex_];
	SwapchainImage &image = images_[imageIndex_];

	vkCmdEndRendering(slot.commands);
	VkImageLayout backBufferLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	VkPipelineStageFlags2 backBufferStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	VkAccessFlags2 backBufferAccess = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
	if (frameTarget_ == FrameTarget::Offscreen)
	{
		backBufferLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		backBufferStage = VK_PIPELINE_STAGE_2_COPY_BIT;
		backBufferAccess = VK_ACCESS_2_TRANSFER_WRITE_BIT;

		TransitionImage(slot.commands, slot.offscreenColor.image, VK_IMAGE_ASPECT_COLOR_BIT,
			VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
			VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
		TransitionImage(slot.commands, image.image, VK_IMAGE_ASPECT_COLOR_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, backBufferLayout, backBufferStage, VK_ACCESS_2_NONE,
			backBufferStage, backBufferAccess);

		VkImageCopy2 region{VK_STRUCTURE_TYPE_IMAGE_COPY_2};
		region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		region.dstSubresource = region.srcSubresource;
		region.extent = {extent_.width, extent_.height, 1};
		VkCopyImageInfo2 copy{VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2};
		copy.srcImage = slot.offscreenColor.image;
		copy.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		copy.dstImage = image.image;
		copy.dstImageLayout = backBufferLayout;
		copy.regionCount = 1;
		copy.pRegions = &region;
		vkCmdCopyImage2(slot.commands, &copy);
		slot.offscreenUsed = true;
	}
	TransitionImage(slot.commands, image.image, VK_IMAGE_ASPECT_COLOR_BIT,
		backBufferLayout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, backBufferStage, backBufferAccess,
		VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
	Check(vkEndCommandBuffer(slot.commands), "vkEndCommandBuffer");

	VkCommandBufferSubmitInfo commands{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
	commands.commandBuffer = slot.commands;
	VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
	wait.semaphore = slot.imageAvailable;
	wait.stageMask = backBufferStage;
	// Reacquiring this image guarantees its last presentation finished waiting on this semaphore.
	VkSemaphoreSubmitInfo signal[] = {
		{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, image.renderFinished, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0},
		{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, timeline_, lastSubmission_ + 1, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0},
	};
	VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
	submit.waitSemaphoreInfoCount = 1;
	submit.pWaitSemaphoreInfos = &wait;
	submit.commandBufferInfoCount = 1;
	submit.pCommandBufferInfos = &commands;
	submit.signalSemaphoreInfoCount = 2;
	submit.pSignalSemaphoreInfos = signal;
	slot.uniforms->Flush();
	Check(vkQueueSubmit2(graphicsQueue_, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit2");
	slot.lastSubmission = ++lastSubmission_;
	slotIndex_ = (slotIndex_ + 1) % slots_.size();
	frameOpen_ = false;

	VkSwapchainPresentFenceInfoEXT fence{VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT};
	fence.swapchainCount = 1;
	fence.pFences = &image.presentFence;
	VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, presentFences_ ? &fence : nullptr};
	present.waitSemaphoreCount = 1;
	present.pWaitSemaphores = &image.renderFinished;
	present.swapchainCount = 1;
	present.pSwapchains = &swapchain_;
	present.pImageIndices = &imageIndex_;
	const VkResult result = vkQueuePresentKHR(presentQueue_, &present);
	// A rejected out-of-date or lost-surface present still enqueues its synchronization operations.
	image.presentPending = presentFences_ && (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR ||
		result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_ERROR_SURFACE_LOST_KHR);
	if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
		swapchainDirty_ = true;
	else
		Check(result, "vkQueuePresentKHR");
}

void VulkanDevice::ConfigurePresentation(bool verticalSync, uint32_t imageCount)
{
	if (verticalSync_ == verticalSync && imageCount_ == imageCount)
		return;
	verticalSync_ = verticalSync;
	imageCount_ = imageCount;
	swapchainDirty_ = true;
}

bool VulkanDevice::PrepareSwapchain(VkExtent2D drawableExtent)
{
	if (frameOpen_ || !device_)
		throw std::logic_error("Preparing a swapchain requires an idle frame on an initialized device");
	return UpdateSwapchain(drawableExtent);
}

void VulkanDevice::ReleaseSwapchain()
{
	if (frameOpen_)
		throw std::logic_error("Present the active frame before releasing the swapchain");
	if (!swapchain_)
		return;
	WaitIdle();
	Check(WaitForPresentation(), "vkWaitForFences (release swapchain)");
	for (FrameSlot &slot : slots_)
	{
		slot.materialDescriptors->Reset();
		slot.resources.clear();
	}
	DestroySwapchain();
}

void VulkanDevice::Retain(std::shared_ptr<void> resource)
{
	if (!frameOpen_)
		throw std::logic_error("Resource retention requires an open Vulkan frame");
	slots_[slotIndex_].resources.push_back(std::move(resource));
}

UniformSlice VulkanDevice::UploadUniforms(const void *data, size_t size)
{
	if (!frameOpen_)
		throw std::logic_error("Uniform uploads require an open Vulkan frame");
	return slots_[slotIndex_].uniforms->Upload(data, size);
}

MaterialDescriptors VulkanDevice::PrepareMaterialDescriptors(const DynamicMaterialState &state,
	const MaterialTextures &textures)
{
	if (!frameOpen_)
		throw std::logic_error("Material descriptors require an open Vulkan frame");
	FrameSlot &slot = slots_[slotIndex_];
	const auto vertex = slot.uniforms->Upload(state.vertexConstants.data(), sizeof(state.vertexConstants));
	const auto pixel = slot.uniforms->Upload(state.pixelConstants.data(), sizeof(state.pixelConstants));
	return {slot.materialDescriptors->Get(vertex.buffer, pixel.buffer, textures), {vertex.dynamicOffset, pixel.dynamicOffset}};
}

void VulkanDevice::WaitIdle()
{
	Check(vkDeviceWaitIdle(device_), "vkDeviceWaitIdle");
}
} // namespace sourcevk
