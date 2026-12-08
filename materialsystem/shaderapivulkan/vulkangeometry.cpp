#include "vulkangeometry.h"

#include "vulkanupload.h"
#include "vulkanvertex.h"
#include "../vertexdesc.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace sourcevk
{
class GeometryAllocation
{
public:
	explicit GeometryAllocation(VmaAllocator allocator) : allocator_(allocator) {}
	~GeometryAllocation() { vmaDestroyBuffer(allocator_, buffer, allocation_); }

	void Upload(VulkanDevice &device, const unsigned char *data, size_t size,
		VkBufferUsageFlagBits usage, bool dynamic)
	{
		VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		info.size = size;
		info.usage = usage;
		VmaAllocationCreateInfo memory{};
		memory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		if (dynamic)
		{
			memory.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
			VmaAllocationInfo mapping;
			Check(vmaCreateBuffer(allocator_, &info, &memory, &buffer, &allocation_, &mapping),
				"vmaCreateBuffer (dynamic mesh)");
			std::memcpy(mapping.pMappedData, data, size);
			Check(vmaFlushAllocation(allocator_, allocation_, 0, VK_WHOLE_SIZE), "vmaFlushAllocation (dynamic mesh)");
			return;
		}

		info.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		Check(vmaCreateBuffer(allocator_, &info, &memory, &buffer, &allocation_, nullptr), "vmaCreateBuffer (static mesh)");
		StagingBuffer staging(allocator_);
		std::memcpy(staging.Create(size), data, size);
		staging.Flush();
		VulkanUpload upload(device);
		const VkCommandBuffer cmd = upload.Begin();
		const VkBufferCopy copy{0, 0, size};
		vkCmdCopyBuffer(cmd, staging.Buffer(), buffer, 1, &copy);

		const bool vertex = usage == VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
		VkBufferMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
		barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		barrier.dstStageMask = vertex ? VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT : VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT;
		barrier.dstAccessMask = vertex ? VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT : VK_ACCESS_2_INDEX_READ_BIT;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.buffer = buffer;
		barrier.size = VK_WHOLE_SIZE;
		VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
		dependency.bufferMemoryBarrierCount = 1;
		dependency.pBufferMemoryBarriers = &barrier;
		vkCmdPipelineBarrier2(cmd, &dependency);
		upload.SubmitAndWait();
	}

	VkBuffer buffer = VK_NULL_HANDLE;
	uint64_t lastFrame = 0;

private:
	VmaAllocator allocator_;
	VmaAllocation allocation_ = VK_NULL_HANDLE;
};

namespace
{
size_t BufferBytes(int count, size_t stride)
{
	if (count < 0 || !stride || static_cast<size_t>(count) > UINT32_MAX / stride)
		throw std::invalid_argument("Invalid Source geometry buffer size");
	return static_cast<size_t>(count) * stride;
}

size_t IndexStride(MaterialIndexFormat_t format)
{
	if (format == MATERIAL_INDEX_FORMAT_16BIT)
		return sizeof(uint16_t);
	if (format == MATERIAL_INDEX_FORMAT_32BIT)
		return sizeof(uint32_t);
	throw std::invalid_argument("Invalid Source index format");
}

size_t VertexStride(VertexFormat_t format)
{
	const auto stride = DescribeVertexInput(format, 0).binding.stride;
	if (stride == 0)
		throw std::invalid_argument("Empty Source vertex format");
	return stride;
}
} // namespace

GeometryStream::GeometryStream(VulkanDevice &device, VkBufferUsageFlagBits use, bool dynamic, size_t capacity)
	: device_(device), use_(use), dynamic_(dynamic), bytes_(capacity)
{
}

void GeometryStream::Reserve(size_t bytes)
{
	if (locked_)
		throw std::logic_error("Cannot resize a locked geometry stream");
	if (bytes > Capacity())
		bytes_.resize(bytes);
}

unsigned char *GeometryStream::Lock(size_t offset, size_t size, bool readOnly)
{
	if (locked_ || offset > Capacity() || size > Capacity() - offset ||
		(readOnly && (offset > written_ || size > written_ - offset)))
		return nullptr;
	locked_ = true;
	readOnly_ = readOnly;
	lockStart_ = offset;
	lockSize_ = size;
	return bytes_.data() + offset;
}

void GeometryStream::Unlock(size_t size)
{
	if (!locked_ || size > lockSize_)
		throw std::logic_error("Invalid geometry stream unlock");
	if (!readOnly_ && size)
	{
		written_ = std::max(written_, lockStart_ + size);
		gpu_.reset();
	}
	locked_ = false;
}

void GeometryStream::Clear()
{
	if (locked_)
		throw std::logic_error("Cannot clear a locked geometry stream");
	written_ = 0;
	gpu_.reset();
}

VkBuffer GeometryStream::Bind()
{
	if (!written_ || locked_ || !device_.FrameOpen())
		throw std::logic_error("Geometry must be filled and unlocked before binding inside a frame");
	if (!gpu_)
	{
		auto allocation = std::make_shared<GeometryAllocation>(device_.Allocator());
		allocation->Upload(device_, bytes_.data(), written_, use_, dynamic_);
		gpu_ = std::move(allocation);
	}
	const uint64_t frame = device_.FrameSubmissionValue();
	if (gpu_->lastFrame != frame)
	{
		device_.Retain(gpu_);
		gpu_->lastFrame = frame;
	}
	return gpu_->buffer;
}

VulkanVertexBuffer::VulkanVertexBuffer(VulkanDevice &device, VertexFormat_t format, int count, bool dynamic)
	: format_(format), stride_(VertexStride(format)), stream_(device, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
		dynamic, BufferBytes(count, stride_))
{
}

int VulkanVertexBuffer::VertexCount() const { return static_cast<int>(stream_.Capacity() / stride_); }
int VulkanVertexBuffer::WrittenVertices() const { return static_cast<int>(stream_.Written() / stride_); }

void VulkanVertexBuffer::BeginCastBuffer(VertexFormat_t format)
{
	if (!IsDynamic() || stream_.Locked())
		throw std::logic_error("Only unlocked dynamic vertex buffers can be cast");
	const size_t newStride = VertexStride(format);
	if (format != format_)
		stream_.Clear();
	format_ = format;
	stride_ = newStride;
	castActive_ = true;
}

void VulkanVertexBuffer::EndCastBuffer()
{
	if (stream_.Locked())
		throw std::logic_error("Cannot end a locked vertex buffer cast");
	castActive_ = false;
}

int VulkanVertexBuffer::GetRoomRemaining() const
{
	return VertexCount() - (IsDynamic() ? WrittenVertices() : 0);
}

void VulkanVertexBuffer::Describe(unsigned char *vertices, size_t offset, VertexDesc_t &desc) const
{
	desc = {};
	ComputeVertexDesc(vertices, format_, desc);
	desc.m_nOffset = static_cast<unsigned int>(offset);
	desc.m_nFirstVertex = 0; // Vulkan binds the byte offset directly.
}

bool VulkanVertexBuffer::Lock(int count, bool append, VertexDesc_t &desc)
{
	if (count <= 0 || count > VertexCount() || !castActive_ || stream_.Locked())
		return false;
	if (IsDynamic() && !append)
		stream_.Clear();
	const size_t offset = IsDynamic() ? stream_.Written() : 0;
	auto *destination = stream_.Lock(offset, BufferBytes(count, stride_), false);
	if (!destination)
		return false;
	Describe(destination, offset, desc);
	return true;
}

void VulkanVertexBuffer::Unlock(int count, VertexDesc_t &)
{
	stream_.Unlock(BufferBytes(count, stride_));
}

void VulkanVertexBuffer::Spew(int count, const VertexDesc_t &desc)
{
	std::fprintf(stderr, "%d Source vertices, stride %d, offset %u\n", count, desc.m_ActualVertexSize, desc.m_nOffset);
}

void VulkanVertexBuffer::ValidateData(int count, const VertexDesc_t &desc)
{
	if (count < 0 || desc.m_ActualVertexSize != static_cast<int>(stride_) ||
		desc.m_nOffset > stream_.Capacity() || BufferBytes(count, stride_) > stream_.Capacity() - desc.m_nOffset)
		throw std::out_of_range("Invalid Vulkan vertex data range");
}

void VulkanVertexBuffer::Reset(int count)
{
	stream_.Reserve(BufferBytes(count, stride_));
	stream_.Clear();
}

void VulkanVertexBuffer::Modify(int first, int count, bool readOnly, VertexDesc_t &desc)
{
	const size_t offset = BufferBytes(first, stride_);
	const size_t size = BufferBytes(count, stride_);
	if (offset > stream_.Written() || size > stream_.Written() - offset)
		throw std::out_of_range("Vertex modification exceeds the Vulkan stream");
	auto *data = stream_.Lock(offset, size, readOnly);
	if (!data)
		throw std::logic_error("The Vulkan vertex stream is already locked");
	Describe(data, offset, desc);
}

void VulkanVertexBuffer::EndModify(int count) { stream_.Unlock(BufferBytes(count, stride_)); }

void VulkanVertexBuffer::Bind(VkCommandBuffer commands, uint32_t binding, VkDeviceSize offset)
{
	if (offset >= stream_.Written())
		throw std::out_of_range("Vulkan vertex binding offset exceeds initialized data");
	const VkBuffer buffer = stream_.Bind();
	vkCmdBindVertexBuffers(commands, binding, 1, &buffer, &offset);
}

VulkanIndexBuffer::VulkanIndexBuffer(VulkanDevice &device, MaterialIndexFormat_t format, int count, bool dynamic)
	: format_(format), stride_(IndexStride(format)), stream_(device, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
		dynamic, BufferBytes(count, stride_))
{
}

int VulkanIndexBuffer::IndexCount() const { return static_cast<int>(stream_.Capacity() / stride_); }
int VulkanIndexBuffer::WrittenIndices() const { return static_cast<int>(stream_.Written() / stride_); }

void VulkanIndexBuffer::BeginCastBuffer(MaterialIndexFormat_t format)
{
	if (!IsDynamic() || stream_.Locked())
		throw std::logic_error("Only unlocked dynamic index buffers can be cast");
	const size_t newStride = IndexStride(format);
	if (format != format_)
		stream_.Clear();
	format_ = format;
	stride_ = newStride;
	castActive_ = true;
}

void VulkanIndexBuffer::EndCastBuffer()
{
	if (stream_.Locked())
		throw std::logic_error("Cannot end a locked index buffer cast");
	castActive_ = false;
}

int VulkanIndexBuffer::GetRoomRemaining() const
{
	return IndexCount() - (IsDynamic() ? WrittenIndices() : 0);
}

void VulkanIndexBuffer::Describe(unsigned char *indices, size_t offset, IndexDesc_t &desc) const
{
	desc = {reinterpret_cast<unsigned short *>(indices), static_cast<unsigned int>(offset),
		static_cast<unsigned int>(offset / stride_), 1};
}

bool VulkanIndexBuffer::Lock(int count, bool append, IndexDesc_t &desc)
{
	if (count <= 0 || count > IndexCount() || !castActive_ || stream_.Locked())
		return false;
	if (IsDynamic() && !append)
		stream_.Clear();
	const size_t offset = IsDynamic() ? stream_.Written() : 0;
	auto *destination = stream_.Lock(offset, BufferBytes(count, stride_), false);
	if (!destination)
		return false;
	Describe(destination, offset, desc);
	return true;
}

void VulkanIndexBuffer::Unlock(int count, IndexDesc_t &)
{
	stream_.Unlock(BufferBytes(count, stride_));
}

void VulkanIndexBuffer::ModifyBegin(bool readOnly, int first, int count, IndexDesc_t &desc)
{
	const size_t offset = BufferBytes(first, stride_);
	const size_t size = BufferBytes(count, stride_);
	if (offset > stream_.Written() || size > stream_.Written() - offset)
		throw std::out_of_range("Index modification exceeds the Vulkan stream");
	auto *data = stream_.Lock(offset, size, readOnly);
	if (!data)
		throw std::logic_error("The Vulkan index stream is already locked");
	Describe(data, offset, desc);
	modifyCount_ = count;
}

void VulkanIndexBuffer::ModifyEnd(IndexDesc_t &desc)
{
	Unlock(modifyCount_, desc);
	modifyCount_ = 0;
}

void VulkanIndexBuffer::Spew(int count, const IndexDesc_t &desc)
{
	std::fprintf(stderr, "%d Source indices, stride %zu, offset %u\n", count, stride_, desc.m_nOffset);
}

void VulkanIndexBuffer::ValidateData(int count, const IndexDesc_t &desc)
{
	if (count < 0 || desc.m_nOffset > stream_.Capacity() || BufferBytes(count, stride_) > stream_.Capacity() - desc.m_nOffset)
		throw std::out_of_range("Invalid Vulkan index data range");
}

void VulkanIndexBuffer::Reset(int count)
{
	stream_.Reserve(BufferBytes(count, stride_));
	stream_.Clear();
}

void VulkanIndexBuffer::Bind(VkCommandBuffer commands, VkDeviceSize offset)
{
	if (offset % stride_ || offset >= stream_.Written())
		throw std::out_of_range("Invalid Vulkan index binding offset");
	const VkBuffer buffer = stream_.Bind();
	const VkIndexType type = format_ == MATERIAL_INDEX_FORMAT_16BIT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
	vkCmdBindIndexBuffer(commands, buffer, offset, type);
}

uint32_t VulkanIndexBuffer::IndexAt(int index) const
{
	if (index < 0 || index >= WrittenIndices())
		throw std::out_of_range("Vulkan index read exceeds initialized data");
	uint32_t result = 0;
	std::memcpy(&result, stream_.Data() + index * stride_, stride_);
	return result;
}

VulkanMesh::VulkanMesh(VulkanDevice &device, VertexFormat_t format, IMaterial *material, const DrawCallback &draw)
	: vertices_(device, format, 0, false), indices_(device, MATERIAL_INDEX_FORMAT_16BIT, 0, false),
	  draw_(draw), material_(material)
{
}

void VulkanMesh::Draw(int first, int count)
{
	if (first == -1)
		first = 0;
	if (!count)
		count = (HasIndices() ? indices_.WrittenIndices() : vertices_.WrittenVertices()) - first;
	CPrimList range(first, count);
	Draw(&range, 1);
}

void VulkanMesh::Draw(CPrimList *primitives, int count)
{
	if (count < 0 || (count && !primitives))
		throw std::invalid_argument("Invalid Vulkan primitive list");
	const int drawCount = HasIndices() ? indices_.WrittenIndices() : vertices_.WrittenVertices();
	for (int i = 0; i < count; ++i)
	{
		const auto &range = primitives[i];
		if (range.m_FirstIndex < 0 || range.m_NumIndices < 0 || range.m_FirstIndex > drawCount ||
			range.m_NumIndices > drawCount - range.m_FirstIndex)
			throw std::out_of_range("Vulkan draw exceeds initialized mesh data");
	}
	if (count)
	{
		if (!draw_)
			throw std::logic_error("Vulkan mesh has no active renderer");
		draw_(*this, primitives, count);
	}
}

void VulkanMesh::CopyToMeshBuilder(int firstVertex, int vertexCount, int firstIndex, int indexCount,
	int indexOffset, CMeshBuilder &builder)
{
	if (firstVertex < 0 || vertexCount < 0 || firstVertex > vertices_.WrittenVertices() ||
		vertexCount > vertices_.WrittenVertices() - firstVertex || firstIndex < 0 ||
		indexCount < 0 || firstIndex > indices_.WrittenIndices() || indexCount > indices_.WrittenIndices() - firstIndex)
		throw std::out_of_range("Invalid Source mesh copy range");
	if (vertexCount)
	{
		const auto stride = vertices_.Stride();
		if (builder.m_ActualVertexSize != static_cast<int>(stride))
			throw std::invalid_argument("Source mesh copy requires equal vertex strides");
		std::memcpy(const_cast<float *>(builder.Position()), vertices_.Data() + firstVertex * stride, vertexCount * stride);
		builder.AdvanceVertices(vertexCount);
	}
	for (int i = 0; i < indexCount; ++i)
	{
		const int64_t index = static_cast<int64_t>(indices_.IndexAt(firstIndex + i)) + indexOffset;
		if (index < 0 || index > UINT16_MAX)
			throw std::out_of_range("Source mesh copy exceeds 16-bit index range");
		builder.Index(static_cast<unsigned short>(index));
		builder.AdvanceIndex();
	}
}

void VulkanMesh::Spew(int vertices, int indices, const MeshDesc_t &desc)
{
	vertices_.Spew(vertices, desc);
	indices_.Spew(indices, desc);
}

void VulkanMesh::ValidateData(int vertices, int indices, const MeshDesc_t &desc)
{
	vertices_.ValidateData(vertices, desc);
	indices_.ValidateData(indices, desc);
}

void VulkanMesh::LockMesh(int vertices, int indices, MeshDesc_t &desc)
{
	desc = {};
	vertices_.Reset(vertices);
	if (indices >= 0)
		indices_.Reset(indices);
	if (vertices > 0 && !vertices_.Lock(vertices, false, desc))
		throw std::logic_error("Unable to lock the Vulkan mesh vertices");
	if (indices > 0 && !indices_.Lock(indices, false, desc))
	{
		if (desc.m_ActualVertexSize)
			vertices_.Unlock(0, desc);
		throw std::logic_error("Unable to lock the Vulkan mesh indices");
	}
}

void VulkanMesh::UnlockMesh(int vertices, int indices, MeshDesc_t &desc)
{
	if (desc.m_ActualVertexSize)
		vertices_.Unlock(vertices, desc);
	if (desc.m_nIndexSize)
		indices_.Unlock(indices, desc);
}

void VulkanMesh::ModifyBegin(int firstVertex, int vertexCount, int firstIndex, int indexCount, MeshDesc_t &desc)
{
	ModifyBeginEx(false, firstVertex, vertexCount, firstIndex, indexCount, desc);
}

void VulkanMesh::ModifyBeginEx(bool readOnly, int firstVertex, int vertexCount, int firstIndex,
	int indexCount, MeshDesc_t &desc)
{
	desc = {};
	if (vertexCount == -1)
		vertexCount = vertices_.WrittenVertices() - firstVertex;
	if (indexCount == -1)
		indexCount = indices_.WrittenIndices() - firstIndex;
	if (vertexCount < 0 || indexCount < 0)
		throw std::out_of_range("Invalid Vulkan mesh modification counts");
	if (vertexCount > 0)
		vertices_.Modify(firstVertex, vertexCount, readOnly, desc);
	try
	{
		if (indexCount > 0)
			indices_.ModifyBegin(readOnly, firstIndex, indexCount, desc);
	}
	catch (...)
	{
		if (vertexCount > 0)
			vertices_.EndModify(0);
		throw;
	}
	modifyVertexCount_ = vertexCount;
}

void VulkanMesh::ModifyEnd(MeshDesc_t &desc)
{
	if (modifyVertexCount_ > 0)
		vertices_.EndModify(modifyVertexCount_);
	if (desc.m_nIndexSize)
		indices_.ModifyEnd(desc);
	modifyVertexCount_ = 0;
}

void VulkanMesh::Bind(VkCommandBuffer commands)
{
	vertices_.Bind(commands, 0, 0);
	if (HasIndices())
		indices_.Bind(commands, 0);
}

void VulkanMesh::MarkAsDrawn()
{
	// Bind retains allocations in the active frame. Standalone MarkAsDrawn has no GPU use to retire.
}

unsigned VulkanMesh::ComputeMemoryUsed()
{
	const size_t bytes = vertices_.VertexCount() * vertices_.Stride() + indices_.IndexCount() * sizeof(uint16_t);
	return static_cast<unsigned>(std::min(bytes, static_cast<size_t>(UINT32_MAX)));
}
} // namespace sourcevk
