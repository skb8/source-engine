#ifndef SOURCE_SHADERAPIVULKAN_VULKANTEXTUREREGISTRY_H
#define SOURCE_SHADERAPIVULKAN_VULKANTEXTUREREGISTRY_H

#include "vulkantexture.h"

#include <unordered_map>

namespace sourcevk
{
struct ShadowState;

class VulkanTextureRegistry
{
public:
	explicit VulkanTextureRegistry(VulkanDevice &device) : device_(device) {}

	ShaderAPITextureHandle_t Create2D(VkExtent2D extent, uint32_t mipLevels, ImageFormat format, int vtfFlags = 0);
	ShaderAPITextureHandle_t CreateVtf(IVTFTexture &texture, int frame);
	void Delete(ShaderAPITextureHandle_t handle);
	VulkanTexture &Get(ShaderAPITextureHandle_t handle) const;
	void SetStandard(StandardTextureId_t id, ShaderAPITextureHandle_t handle);
	MaterialTextures Resolve(const DynamicMaterialState &state, const ShadowState &snapshot) const;

private:
	ShaderAPITextureHandle_t Add(std::unique_ptr<VulkanTexture> texture);

	VulkanDevice &device_;
	ShaderAPITextureHandle_t nextHandle_ = INVALID_SHADERAPI_TEXTURE_HANDLE + 1;
	std::unordered_map<ShaderAPITextureHandle_t, std::unique_ptr<VulkanTexture>> textures_;
	std::array<ShaderAPITextureHandle_t, TEXTURE_MAX_STD_TEXTURES> standard_{};
};
} // namespace sourcevk

#endif
