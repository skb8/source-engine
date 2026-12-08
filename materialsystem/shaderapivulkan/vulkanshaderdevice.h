#ifndef SOURCE_SHADERAPIVULKAN_VULKANSHADERDEVICE_H
#define SOURCE_SHADERAPIVULKAN_VULKANSHADERDEVICE_H

#include "vulkangeometry.h"
#include "vulkanhardwareconfig.h"
#include "vulkanshadermodule.h"

#include "shaderapi/IShaderDevice.h"

class IShaderUtil;

namespace sourcevk
{
class VulkanShaderDevice final : public IShaderDevice
{
public:
	~VulkanShaderDevice();
	bool SetMode(SDL_Window *window, int adapter, const VulkanAdapter &description,
		const ShaderDeviceInfo_t &mode, std::atomic_uint *validationErrors);
	void Shutdown();

	VulkanDevice &Native();
	bool BeginFrame(const VkClearColorValue &clear, VulkanDevice::Frame &frame,
		VulkanDevice::FrameTarget target = VulkanDevice::FrameTarget::BackBuffer);
	void SetDrawCallback(VulkanMesh::DrawCallback callback) { draw_ = std::move(callback); }
	void SetShaderUtil(IShaderUtil *util) { shaderUtil_ = util; }
	SDL_Window *Window() const { return window_; }
	VkFormat BackBufferVkFormat() const { return device_ ? device_->BackBufferFormat() : VK_FORMAT_UNDEFINED; }
	VkShaderModule ShaderModule(const void *handle) const;

	void ReleaseResources() override;
	void ReacquireResources() override;
	ImageFormat GetBackBufferFormat() const override;
	void GetBackBufferDimensions(int &width, int &height) const override;
	int GetCurrentAdapter() const override { return adapter_; }
	bool IsUsingGraphics() const override { return static_cast<bool>(device_); }
	void SpewDriverInfo() const override;
	int StencilBufferBits() const override { return device_ ? 8 : 0; }
	bool IsAAEnabled() const override { return false; }
	void Present() override;
	void GetWindowSize(int &width, int &height) const override;
	void SetHardwareGammaRamp(float gamma, float tvMin, float tvMax, float tvExponent, bool tvEnabled) override;
	bool AddView(void *window) override;
	void RemoveView(void *window) override;
	void SetView(void *window) override;

	IShaderBuffer *CompileShader(const char *source, size_t size, const char *profile) override;
	VertexShaderHandle_t CreateVertexShader(IShaderBuffer *buffer) override;
	void DestroyVertexShader(VertexShaderHandle_t shader) override;
	GeometryShaderHandle_t CreateGeometryShader(IShaderBuffer *buffer) override;
	void DestroyGeometryShader(GeometryShaderHandle_t shader) override;
	PixelShaderHandle_t CreatePixelShader(IShaderBuffer *buffer) override;
	void DestroyPixelShader(PixelShaderHandle_t shader) override;

	IMesh *CreateStaticMesh(VertexFormat_t format, const char *budget, IMaterial *material = nullptr) override;
	void DestroyStaticMesh(IMesh *mesh) override;
	IVertexBuffer *CreateVertexBuffer(ShaderBufferType_t type, VertexFormat_t format, int count, const char *budget) override;
	void DestroyVertexBuffer(IVertexBuffer *buffer) override;
	IIndexBuffer *CreateIndexBuffer(ShaderBufferType_t type, MaterialIndexFormat_t format, int count, const char *budget) override;
	void DestroyIndexBuffer(IIndexBuffer *buffer) override;
	IVertexBuffer *GetDynamicVertexBuffer(int streamId, VertexFormat_t format, bool buffered) override;
	IIndexBuffer *GetDynamicIndexBuffer(MaterialIndexFormat_t format, bool buffered) override;

	void EnableNonInteractiveMode(MaterialNonInteractiveMode_t mode, ShaderNonInteractiveInfo_t *info) override;
	void RefreshFrontBufferNonInteractive() override;
	void HandleThreadEvent(uint32 event) override;
#ifdef DX_TO_GL_ABSTRACTION
	void DoStartupShaderPreloading() override;
#endif
	char *GetDisplayDeviceName() override { return description_.deviceName; }

private:
	struct DynamicVertexStream
	{
		int streamId;
		bool buffered;
		std::unique_ptr<VulkanVertexBuffer> buffer;
	};

	struct DynamicIndexStream
	{
		MaterialIndexFormat_t format;
		bool buffered;
		std::unique_ptr<VulkanIndexBuffer> buffer;
	};

	VkExtent2D DrawableExtent() const;
	VulkanShaderModule *CreateModule(IShaderBuffer *buffer, VkShaderStageFlagBits stage);
	void DestroyModule(const void *handle);

	std::unique_ptr<VulkanDevice> device_;
	std::vector<std::unique_ptr<VulkanShaderModule>> shaders_;
	std::vector<std::unique_ptr<VulkanMesh>> meshes_;
	std::vector<std::unique_ptr<VulkanVertexBuffer>> vertexBuffers_;
	std::vector<std::unique_ptr<VulkanIndexBuffer>> indexBuffers_;
	std::vector<DynamicVertexStream> dynamicVertices_;
	std::vector<DynamicIndexStream> dynamicIndices_;
	VulkanMesh::DrawCallback draw_;
	IShaderUtil *shaderUtil_ = nullptr;
	SDL_Window *window_ = nullptr;
	VkExtent2D headlessExtent_{};
	VkPhysicalDeviceProperties description_{};
	std::array<uint16_t, 256> originalRed_{}, originalGreen_{}, originalBlue_{};
	bool restoreGamma_ = false;
	bool presentationSuspended_ = false;
	int adapter_ = -1;
};

class VulkanDeviceManager final : public IShaderDeviceMgr
{
public:
	bool Connect(CreateInterfaceFn factory) override;
	void Disconnect() override;
	void *QueryInterface(const char *name) override;
	InitReturnVal_t Init() override;
	void Shutdown() override;

	int GetAdapterCount() const override;
	void GetAdapterInfo(int adapter, MaterialAdapterInfo_t &info) const override;
	bool GetRecommendedConfigurationInfo(int adapter, int dxLevel, KeyValues *configuration) override;
	int GetModeCount(int adapter) const override;
	void GetModeInfo(ShaderDisplayMode_t *info, int adapter, int mode) const override;
	void GetCurrentModeInfo(ShaderDisplayMode_t *info, int adapter) const override;
	bool SetAdapter(int adapter, int flags) override;
	CreateInterfaceFn SetMode(void *window, int adapter, const ShaderDeviceInfo_t &mode) override;
	void AddModeChangeCallback(ShaderModeChangeCallbackFunc_t callback) override;
	void RemoveModeChangeCallback(ShaderModeChangeCallbackFunc_t callback) override;

	VulkanShaderDevice &Device() { return device_; }
	VulkanHardwareConfig &HardwareConfig() { return hardwareConfig_; }
	void SetValidationCounter(std::atomic_uint *errors) { validationErrors_ = errors; }

private:
	bool ValidAdapter(int adapter) const;
	int DisplayIndex() const;

	std::vector<VulkanAdapter> adapters_;
	std::vector<ShaderModeChangeCallbackFunc_t> callbacks_;
	VulkanShaderDevice device_;
	VulkanHardwareConfig hardwareConfig_{device_};
	std::atomic_uint *validationErrors_ = nullptr;
	int selectedAdapter_ = 0;
};

VulkanDeviceManager &DeviceManager();
} // namespace sourcevk

#endif
