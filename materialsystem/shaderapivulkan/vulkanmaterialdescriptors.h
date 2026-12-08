#ifndef SOURCE_SHADERAPIVULKAN_VULKANMATERIALDESCRIPTORS_H
#define SOURCE_SHADERAPIVULKAN_VULKANMATERIALDESCRIPTORS_H

#include "vulkanmaterialcommands.h"
#include "vulkanuniforms.h"

#include <memory>

namespace sourcevk
{
class VulkanTexture;

struct SampledMaterialTexture
{
	const VulkanTexture *texture = nullptr;
	bool srgbRead = false;
};

using MaterialTextures = std::array<SampledMaterialTexture, SHADER_SAMPLER15 + 1>;

struct MaterialDescriptors
{
	VkDescriptorSet set;
	std::array<uint32_t, 2> offsets;
};

VkDescriptorSetLayout CreateMaterialDescriptorLayout(VkDevice device);

class FrameMaterialDescriptors
{
public:
	FrameMaterialDescriptors(VkDevice device, VkDescriptorSetLayout layout);
	~FrameMaterialDescriptors();
	FrameMaterialDescriptors(const FrameMaterialDescriptors &) = delete;
	FrameMaterialDescriptors &operator=(const FrameMaterialDescriptors &) = delete;

	VkDescriptorSet Get(VkBuffer vertexConstants, VkBuffer pixelConstants, const MaterialTextures &textures);
	void Reset();

private:
	struct Storage;
	VkDevice device_;
	VkDescriptorSetLayout layout_;
	std::unique_ptr<Storage> storage_;
};
} // namespace sourcevk

#endif
