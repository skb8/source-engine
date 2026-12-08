#ifndef SOURCE_SHADERAPIVULKAN_VULKANDEVICE_H
#define SOURCE_SHADERAPIVULKAN_VULKANDEVICE_H

#include "vulkanmaterialdescriptors.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct SDL_Window;

namespace sourcevk
{
void Check(VkResult result, const char *operation);

using AdapterId = std::array<uint8_t, VK_UUID_SIZE>;

struct VulkanAdapter
{
	AdapterId id;
	VkPhysicalDeviceProperties properties;
	VkDeviceSize deviceLocalMemory = 0;
	float maxSamplerAnisotropy = 0.0f;
	bool supportsBCTextures = false;
};

std::vector<VulkanAdapter> EnumerateAdapters();

class VulkanDevice
{
public:
	static constexpr size_t FramesInFlight = 2;

	struct Frame
	{
		VkCommandBuffer commands;
		VkExtent2D extent;
		VkFormat colorFormat;
		VkFormat depthStencilFormat;
	};
	enum class FrameTarget { BackBuffer, Offscreen };

	VulkanDevice() = default;
	~VulkanDevice();
	VulkanDevice(const VulkanDevice &) = delete;
	VulkanDevice &operator=(const VulkanDevice &) = delete;

	// A null window requests VK_EXT_headless_surface. The validation counter, if supplied, must outlive the device.
	void Initialize(SDL_Window *window, std::atomic_uint *validationErrors, const AdapterId *adapter = nullptr);
	void ConfigurePresentation(bool verticalSync, uint32_t imageCount);
	bool PrepareSwapchain(VkExtent2D drawableExtent);
	void ReleaseSwapchain();
	// A zero drawable extent suspends rendering. Every acquired frame must be presented.
	bool BeginFrame(VkExtent2D drawableExtent, const VkClearColorValue &clear, Frame &frame,
		FrameTarget target = FrameTarget::BackBuffer);
	// Record a transfer at its position in the draw stream, outside dynamic rendering.
	VkCommandBuffer PauseRenderingForTransfer();
	void ResumeRenderingAfterTransfer();
	void Present();
	void WaitIdle();
	bool ConfigurePipelineCacheFile(const std::string &path);
	void Retain(std::shared_ptr<void> resource);
	UniformSlice UploadUniforms(const void *data, size_t size);
	MaterialDescriptors PrepareMaterialDescriptors(const DynamicMaterialState &state, const MaterialTextures &textures);

	bool FrameOpen() const { return frameOpen_; }
	uint64_t FrameSubmissionValue() const { return lastSubmission_ + 1; }
	VkExtent2D BackBufferExtent() const { return extent_; }
	VkFormat BackBufferFormat() const { return colorFormat_; }

	VkDevice Device() const { return device_; }
	VkQueue GraphicsQueue() const { return graphicsQueue_; }
	uint32_t GraphicsQueueFamily() const { return graphicsFamily_; }
	VmaAllocator Allocator() const { return allocator_; }
	VkDescriptorSetLayout MaterialDescriptorLayout() const { return materialDescriptorLayout_; }
	VkPipelineCache PipelineCache() const { return pipelineCache_; }
	bool SupportsBCTextures() const { return supportsBCTextures_; }
	float MaxSamplerAnisotropy() const { return maxSamplerAnisotropy_; }

private:
	struct Attachment
	{
		VkImage image = VK_NULL_HANDLE;
		VmaAllocation allocation = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
	};

	struct FrameSlot
	{
		VkCommandPool pool = VK_NULL_HANDLE;
		VkCommandBuffer commands = VK_NULL_HANDLE;
		VkSemaphore imageAvailable = VK_NULL_HANDLE;
		uint64_t lastSubmission = 0;
		Attachment depthStencil;
		Attachment offscreenColor;
		bool offscreenUsed = false;
		std::unique_ptr<FrameUniforms> uniforms;
		std::unique_ptr<FrameMaterialDescriptors> materialDescriptors;
		std::vector<std::shared_ptr<void>> resources;
	};

	struct SwapchainImage
	{
		VkImage image = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		VkSemaphore renderFinished = VK_NULL_HANDLE;
		VkFence presentFence = VK_NULL_HANDLE;
		bool presentPending = false;
	};

	void CreateInstance(SDL_Window *window, std::atomic_uint *validationErrors);
	void CreateSurface(SDL_Window *window);
	void SelectPhysicalDevice(const AdapterId *adapter);
	void CreateDevice();
	void CreateFrameSlots();
	void SavePipelineCacheFile() const noexcept;
	bool UpdateSwapchain(VkExtent2D drawableExtent);
	VkResult WaitForPresentation() const;
	void CreateAttachment(Attachment &attachment, VkExtent2D extent, VkFormat format,
		VkImageUsageFlags usage, VkImageAspectFlags aspects);
	void DestroyAttachment(Attachment &attachment);
	void BeginRendering(const VkClearColorValue &clear, VkAttachmentLoadOp loadOp);
	void DestroySwapchain();

	VkInstance instance_ = VK_NULL_HANDLE;
	VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
	VkSurfaceKHR surface_ = VK_NULL_HANDLE;
	bool surfaceMaintenance_ = false;
	bool presentFences_ = false;
	bool supportsBCTextures_ = false;
	float maxSamplerAnisotropy_ = 0.0f;
	VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
	VkDevice device_ = VK_NULL_HANDLE;
	uint32_t graphicsFamily_ = 0;
	uint32_t presentFamily_ = 0;
	VkQueue graphicsQueue_ = VK_NULL_HANDLE;
	VkQueue presentQueue_ = VK_NULL_HANDLE;
	VmaAllocator allocator_ = VK_NULL_HANDLE;
	VkDescriptorSetLayout materialDescriptorLayout_ = VK_NULL_HANDLE;
	VkPipelineCache pipelineCache_ = VK_NULL_HANDLE;
	std::string pipelineCachePath_;
	VkSemaphore timeline_ = VK_NULL_HANDLE;
	uint64_t lastSubmission_ = 0;
	std::array<FrameSlot, FramesInFlight> slots_;
	size_t slotIndex_ = 0;
	uint32_t imageIndex_ = 0;
	bool frameOpen_ = false;
	bool renderingPaused_ = false;
	FrameTarget frameTarget_ = FrameTarget::BackBuffer;
	bool backBufferTransferDst_ = false;
	bool swapchainDirty_ = true;
	bool verticalSync_ = true;
	uint32_t imageCount_ = 3;
	VkExtent2D drawableExtent_ = {};
	VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
	std::vector<SwapchainImage> images_;
	VkFormat colorFormat_ = VK_FORMAT_UNDEFINED;
	VkFormat depthStencilFormat_ = VK_FORMAT_UNDEFINED;
	VkExtent2D extent_ = {};
};
} // namespace sourcevk

#endif
