#include "vulkanhardwareconfig.h"
#include "vulkanshaderdevice.h"

#include <algorithm>
#include <limits>

#include <SDL.h>

namespace sourcevk
{
void VulkanHardwareConfig::SetAdapter(const VulkanAdapter &adapter)
{
	adapter_ = adapter;
}

void VulkanHardwareConfig::Reset()
{
	adapter_ = {};
	overrideStreamOffset_ = false;
	streamOffsetEnabled_ = true;
	hdrEnabled_ = false;
}

bool VulkanHardwareConfig::HasDestAlphaBuffer() const
{
	return GetFrameBufferColorDepth() > 0 && ImageLoader::IsTransparent(device_.GetBackBufferFormat());
}

int VulkanHardwareConfig::GetFrameBufferColorDepth() const
{
	const ImageFormat format = device_.GetBackBufferFormat();
	return format == IMAGE_FORMAT_UNKNOWN ? 0 : ImageLoader::SizeInBytes(format);
}

int VulkanHardwareConfig::GetSamplerCount() const
{
	const auto &limits = adapter_.properties.limits;
	return static_cast<int>(std::min({static_cast<uint32_t>(std::tuple_size<MaterialTextures>::value),
		limits.maxPerStageDescriptorSamplers, limits.maxPerStageDescriptorSampledImages}));
}

bool VulkanHardwareConfig::HasSetDeviceGammaRamp() const
{
	std::array<uint16_t, 256> red, green, blue;
	return device_.Window() && SDL_GetWindowGammaRamp(device_.Window(), red.data(), green.data(), blue.data()) == 0;
}

int VulkanHardwareConfig::TextureMemorySize() const
{
	return static_cast<int>(std::min<VkDeviceSize>(adapter_.deviceLocalMemory, std::numeric_limits<int>::max()));
}

int VulkanHardwareConfig::NumVertexShaderConstants() const { return std::tuple_size<VertexRegisters>::value; }
int VulkanHardwareConfig::NumPixelShaderConstants() const { return std::tuple_size<PixelRegisters>::value; }

bool VulkanHardwareConfig::IsAAEnabled() const { return device_.IsAAEnabled(); }
int VulkanHardwareConfig::StencilBufferBits() const { return device_.StencilBufferBits(); }

void VulkanHardwareConfig::OverrideStreamOffsetSupport(bool enabled, bool supported)
{
	overrideStreamOffset_ = enabled;
	streamOffsetEnabled_ = supported;
}

bool VulkanHardwareConfig::UsesSRGBCorrectBlending() const
{
	const VkFormat format = device_.BackBufferVkFormat();
	return format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB;
}

bool VulkanHardwareConfig::SupportsHDRMode(HDRType_t mode) const
{
	return mode == HDR_TYPE_NONE || mode == GetHardwareHDRType();
}
} // namespace sourcevk
