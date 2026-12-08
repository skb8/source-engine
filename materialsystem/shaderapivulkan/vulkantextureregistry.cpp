#include "vulkantextureregistry.h"
#include "vulkanshadow.h"

#include <limits>
#include <stdexcept>

namespace sourcevk
{
ShaderAPITextureHandle_t VulkanTextureRegistry::Add(std::unique_ptr<VulkanTexture> texture)
{
	if (nextHandle_ == std::numeric_limits<ShaderAPITextureHandle_t>::max())
		throw std::overflow_error("The Vulkan texture handle range is exhausted");
	const auto handle = nextHandle_;
	textures_.emplace(handle, std::move(texture));
	++nextHandle_;
	return handle;
}

ShaderAPITextureHandle_t VulkanTextureRegistry::Create2D(VkExtent2D extent, uint32_t mipLevels, ImageFormat format, int vtfFlags)
{
	auto texture = std::make_unique<VulkanTexture>(device_);
	texture->Create2D(extent, mipLevels, format, vtfFlags);
	return Add(std::move(texture));
}

ShaderAPITextureHandle_t VulkanTextureRegistry::CreateVtf(IVTFTexture &vtf, int frame)
{
	auto texture = std::make_unique<VulkanTexture>(device_);
	texture->Upload2D(vtf, frame);
	return Add(std::move(texture));
}

void VulkanTextureRegistry::Delete(ShaderAPITextureHandle_t handle)
{
	if (textures_.erase(handle))
	{
		for (auto &standard : standard_)
		{
			if (standard == handle)
				standard = INVALID_SHADERAPI_TEXTURE_HANDLE;
		}
	}
}

VulkanTexture &VulkanTextureRegistry::Get(ShaderAPITextureHandle_t handle) const
{
	const auto texture = textures_.find(handle);
	if (texture == textures_.end())
		throw std::out_of_range("Unknown Vulkan texture handle");
	return *texture->second;
}

void VulkanTextureRegistry::SetStandard(StandardTextureId_t id, ShaderAPITextureHandle_t handle)
{
	const auto slot = static_cast<size_t>(id);
	if (slot >= standard_.size())
		throw std::out_of_range("Unknown Source standard texture");
	if (handle != INVALID_SHADERAPI_TEXTURE_HANDLE)
		Get(handle);
	standard_[slot] = handle;
}

MaterialTextures VulkanTextureRegistry::Resolve(const DynamicMaterialState &state, const ShadowState &snapshot) const
{
	MaterialTextures textures{};
	for (size_t slot = 0; slot < textures.size(); ++slot)
	{
		const auto &sampler = snapshot.samplers[slot];
		if (!sampler.enabled)
			continue;
		const auto &binding = state.textures[slot];
		using Kind = MaterialTextureBinding::Kind;
		ShaderAPITextureHandle_t handle = INVALID_SHADERAPI_TEXTURE_HANDLE;
		switch (binding.kind)
		{
		case Kind::Handle:
			handle = binding.id;
			break;
		case Kind::Standard:
			handle = standard_.at(static_cast<size_t>(binding.id));
			break;
		case Kind::Unbound:
			throw std::logic_error("An enabled Vulkan material sampler has no texture binding");
		}
		textures[slot] = {&Get(handle), sampler.srgbRead};
	}
	return textures;
}
} // namespace sourcevk
