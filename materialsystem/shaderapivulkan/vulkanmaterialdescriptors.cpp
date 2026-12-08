#include "vulkanmaterialdescriptors.h"
#include "vulkantexture.h"

#include <functional>
#include <stdexcept>
#include <unordered_map>

namespace sourcevk
{
namespace
{
constexpr uint32_t TextureCount = std::tuple_size<MaterialTextures>::value;
constexpr uint32_t SetsPerPage = 32;
constexpr uint32_t VertexConstantsBinding = 2;
constexpr uint32_t PixelConstantsBinding = 3;

constexpr uint32_t TextureBinding(uint32_t sampler)
{
	// Preserve the base shader ABI. Bind later Source sampler slots after the register blocks.
	return sampler == 0 ? 0 : (sampler + 1) * 2;
}

struct DescriptorKey
{
	VkBuffer vertex;
	VkBuffer pixel;
	std::array<VkImageView, TextureCount> views{};
	std::array<VkSampler, TextureCount> samplers{};

	bool operator==(const DescriptorKey &other) const
	{
		return vertex == other.vertex && pixel == other.pixel && views == other.views && samplers == other.samplers;
	}
};

struct DescriptorHash
{
	size_t operator()(const DescriptorKey &key) const
	{
		size_t hash = std::hash<VkBuffer>{}(key.vertex);
		const auto add = [&hash](size_t value)
		{
			hash ^= value + 0x9e3779b9 + (hash << 6) + (hash >> 2);
		};
		add(std::hash<VkBuffer>{}(key.pixel));
		for (uint32_t slot = 0; slot < TextureCount; ++slot)
		{
			if (key.views[slot])
			{
				add(slot);
				add(std::hash<VkImageView>{}(key.views[slot]));
				add(std::hash<VkSampler>{}(key.samplers[slot]));
			}
		}
		return hash;
	}
};
} // namespace

VkDescriptorSetLayout CreateMaterialDescriptorLayout(VkDevice device)
{
	std::array<VkDescriptorSetLayoutBinding, TextureCount * 2 + 2> bindings{};
	bindings[VertexConstantsBinding] = {VertexConstantsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
		1, VK_SHADER_STAGE_VERTEX_BIT, nullptr};
	bindings[PixelConstantsBinding] = {PixelConstantsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
		1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	for (uint32_t slot = 0; slot < TextureCount; ++slot)
	{
		const uint32_t binding = TextureBinding(slot);
		bindings[binding] = {binding, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
		bindings[binding + 1] = {binding + 1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	}

	VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	info.bindingCount = static_cast<uint32_t>(bindings.size());
	info.pBindings = bindings.data();
	VkDescriptorSetLayout layout = VK_NULL_HANDLE;
	Check(vkCreateDescriptorSetLayout(device, &info, nullptr, &layout), "vkCreateDescriptorSetLayout (materials)");
	return layout;
}

struct FrameMaterialDescriptors::Storage
{
	struct Entry
	{
		VkDescriptorSet set = VK_NULL_HANDLE;
		std::array<std::shared_ptr<void>, TextureCount> textures;
	};

	struct Page
	{
		explicit Page(VkDevice device) : device(device)
		{
			const VkDescriptorPoolSize sizes[] = {
				{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, SetsPerPage * 2},
				{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, SetsPerPage * TextureCount},
				{VK_DESCRIPTOR_TYPE_SAMPLER, SetsPerPage * TextureCount},
			};
			VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
			info.maxSets = SetsPerPage;
			info.poolSizeCount = static_cast<uint32_t>(std::size(sizes));
			info.pPoolSizes = sizes;
			Check(vkCreateDescriptorPool(device, &info, nullptr, &pool), "vkCreateDescriptorPool (materials)");
		}

		~Page() { vkDestroyDescriptorPool(device, pool, nullptr); }

		VkDevice device;
		VkDescriptorPool pool = VK_NULL_HANDLE;
	};

	std::unordered_map<DescriptorKey, Entry, DescriptorHash> entries;
	std::vector<std::unique_ptr<Page>> pages;
};

FrameMaterialDescriptors::FrameMaterialDescriptors(VkDevice device, VkDescriptorSetLayout layout)
	: device_(device), layout_(layout), storage_(std::make_unique<Storage>())
{
}

FrameMaterialDescriptors::~FrameMaterialDescriptors() = default;

VkDescriptorSet FrameMaterialDescriptors::Get(VkBuffer vertexConstants, VkBuffer pixelConstants,
	const MaterialTextures &textures)
{
	DescriptorKey key{vertexConstants, pixelConstants};
	for (uint32_t slot = 0; slot < TextureCount; ++slot)
	{
		const auto &binding = textures[slot];
		if (!binding.texture)
			continue;
		if (binding.texture->device_.Device() != device_)
			throw std::invalid_argument("Vulkan material references a texture from another device");
		key.views[slot] = binding.texture->View(binding.srgbRead);
		key.samplers[slot] = binding.texture->Sampler();
		if (!key.views[slot] || !key.samplers[slot])
			throw std::invalid_argument("Vulkan material references an uninitialized texture");
	}
	auto &entries = storage_->entries;
	auto &pages = storage_->pages;
	const auto cached = entries.find(key);
	if (cached != entries.end())
		return cached->second.set;
	const size_t page = entries.size() / SetsPerPage;
	if (page == pages.size())
		pages.push_back(std::make_unique<Storage::Page>(device_));
	auto entry = entries.try_emplace(key).first;
	VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	alloc.descriptorPool = pages[page]->pool;
	alloc.descriptorSetCount = 1;
	alloc.pSetLayouts = &layout_;
	const VkResult result = vkAllocateDescriptorSets(device_, &alloc, &entry->second.set);
	if (result != VK_SUCCESS)
	{
		entries.erase(entry);
		Check(result, "vkAllocateDescriptorSets (materials)");
	}

	const auto set = entry->second.set;
	const VkDescriptorBufferInfo vertex{vertexConstants, 0, sizeof(VertexRegisters)};
	const VkDescriptorBufferInfo pixel{pixelConstants, 0, sizeof(PixelRegisters)};
	std::array<VkWriteDescriptorSet, TextureCount * 2 + 2> writes{};
	writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, VertexConstantsBinding, 0, 1,
		VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &vertex, nullptr};
	writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, PixelConstantsBinding, 0, 1,
		VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &pixel, nullptr};
	uint32_t count = 2;
	std::array<VkDescriptorImageInfo, TextureCount * 2> images{};
	for (uint32_t slot = 0; slot < TextureCount; ++slot)
	{
		if (!textures[slot].texture)
			continue;
		entry->second.textures[slot] = textures[slot].texture->AllocationOwner();
		const uint32_t binding = TextureBinding(slot);
		auto &image = images[slot * 2];
		auto &sampler = images[slot * 2 + 1];
		image = {VK_NULL_HANDLE, key.views[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		sampler = {key.samplers[slot], VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
		writes[count++] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, binding, 0, 1,
			VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &image, nullptr, nullptr};
		writes[count++] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, binding + 1, 0, 1,
			VK_DESCRIPTOR_TYPE_SAMPLER, &sampler, nullptr, nullptr};
	}
	vkUpdateDescriptorSets(device_, count, writes.data(), 0, nullptr);
	return set;
}

void FrameMaterialDescriptors::Reset()
{
	const size_t usedPages = (storage_->entries.size() + SetsPerPage - 1) / SetsPerPage;
	for (size_t page = 0; page < usedPages; ++page)
		Check(vkResetDescriptorPool(device_, storage_->pages[page]->pool, 0), "vkResetDescriptorPool (materials)");
	storage_->entries.clear();
}
} // namespace sourcevk
