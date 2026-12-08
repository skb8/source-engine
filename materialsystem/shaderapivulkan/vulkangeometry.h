#ifndef SOURCE_SHADERAPIVULKAN_VULKANGEOMETRY_H
#define SOURCE_SHADERAPIVULKAN_VULKANGEOMETRY_H

#include "vulkandevice.h"

#include <algorithm>
#include <functional>

#include "materialsystem/imesh.h"

namespace sourcevk
{
class GeometryAllocation;

class GeometryStream
{
public:
	GeometryStream(VulkanDevice &device, VkBufferUsageFlagBits use, bool dynamic, size_t capacity);

	bool Dynamic() const { return dynamic_; }
	size_t Capacity() const { return bytes_.size(); }
	size_t Written() const { return written_; }
	bool Locked() const { return locked_; }
	const unsigned char *Data() const { return bytes_.data(); }

	void Reserve(size_t bytes);
	unsigned char *Lock(size_t offset, size_t size, bool readOnly);
	void Unlock(size_t size);
	void Clear();
	void ReleaseAllocation() { gpu_.reset(); }
	VkBuffer Bind();

private:
	VulkanDevice &device_;
	VkBufferUsageFlagBits use_;
	bool dynamic_;
	std::vector<unsigned char> bytes_;
	std::shared_ptr<GeometryAllocation> gpu_;
	size_t written_ = 0;
	size_t lockStart_ = 0;
	size_t lockSize_ = 0;
	bool locked_ = false;
	bool readOnly_ = false;
};

class VulkanVertexBuffer final : public IVertexBuffer
{
public:
	VulkanVertexBuffer(VulkanDevice &device, VertexFormat_t format, int count, bool dynamic);

	int VertexCount() const override;
	VertexFormat_t GetVertexFormat() const override { return format_; }
	bool IsDynamic() const override { return stream_.Dynamic(); }
	void BeginCastBuffer(VertexFormat_t format) override;
	void EndCastBuffer() override;
	int GetRoomRemaining() const override;
	bool Lock(int count, bool append, VertexDesc_t &desc) override;
	void Unlock(int count, VertexDesc_t &desc) override;
	void Spew(int count, const VertexDesc_t &desc) override;
	void ValidateData(int count, const VertexDesc_t &desc) override;

	void Reset(int count);
	void ReleaseAllocation() { stream_.ReleaseAllocation(); }
	void Modify(int first, int count, bool readOnly, VertexDesc_t &desc);
	void EndModify(int count);
	void Bind(VkCommandBuffer commands, uint32_t binding, VkDeviceSize offset);
	int WrittenVertices() const;
	size_t Stride() const { return stride_; }
	const unsigned char *Data() const { return stream_.Data(); }

private:
	void Describe(unsigned char *vertices, size_t offset, VertexDesc_t &desc) const;

	VertexFormat_t format_;
	size_t stride_;
	bool castActive_ = true;
	GeometryStream stream_;
};

class VulkanIndexBuffer final : public IIndexBuffer
{
public:
	VulkanIndexBuffer(VulkanDevice &device, MaterialIndexFormat_t format, int count, bool dynamic);

	int IndexCount() const override;
	MaterialIndexFormat_t IndexFormat() const override { return format_; }
	bool IsDynamic() const override { return stream_.Dynamic(); }
	void BeginCastBuffer(MaterialIndexFormat_t format) override;
	void EndCastBuffer() override;
	int GetRoomRemaining() const override;
	bool Lock(int count, bool append, IndexDesc_t &desc) override;
	void Unlock(int count, IndexDesc_t &desc) override;
	void ModifyBegin(bool readOnly, int first, int count, IndexDesc_t &desc) override;
	void ModifyEnd(IndexDesc_t &desc) override;
	void Spew(int count, const IndexDesc_t &desc) override;
	void ValidateData(int count, const IndexDesc_t &desc) override;

	void Reset(int count);
	void ReleaseAllocation() { stream_.ReleaseAllocation(); }
	void Bind(VkCommandBuffer commands, VkDeviceSize offset);
	int WrittenIndices() const;
	uint32_t IndexAt(int index) const;

private:
	void Describe(unsigned char *indices, size_t offset, IndexDesc_t &desc) const;

	MaterialIndexFormat_t format_;
	size_t stride_;
	bool castActive_ = true;
	GeometryStream stream_;
	int modifyCount_ = 0;
};

class VulkanMesh final : public IMesh
{
public:
	using DrawCallback = std::function<void(VulkanMesh &, const CPrimList *, int)>;

	VulkanMesh(VulkanDevice &device, VertexFormat_t format, IMaterial *material, const DrawCallback &draw);

	int VertexCount() const override { return vertices_.VertexCount(); }
	VertexFormat_t GetVertexFormat() const override { return vertices_.GetVertexFormat(); }
	int IndexCount() const override { return indices_.IndexCount(); }
	MaterialIndexFormat_t IndexFormat() const override { return indices_.IndexFormat(); }
	bool IsDynamic() const override { return false; }
	void BeginCastBuffer(VertexFormat_t format) override { vertices_.BeginCastBuffer(format); }
	void BeginCastBuffer(MaterialIndexFormat_t format) override { indices_.BeginCastBuffer(format); }
	void EndCastBuffer() override { vertices_.EndCastBuffer(); }
	int GetRoomRemaining() const override { return std::min(vertices_.GetRoomRemaining(), indices_.GetRoomRemaining()); }
	bool Lock(int count, bool append, VertexDesc_t &desc) override { return vertices_.Lock(count, append, desc); }
	bool Lock(int count, bool append, IndexDesc_t &desc) override { return indices_.Lock(count, append, desc); }
	void Unlock(int count, VertexDesc_t &desc) override { vertices_.Unlock(count, desc); }
	void Unlock(int count, IndexDesc_t &desc) override { indices_.Unlock(count, desc); }
	void ModifyBegin(bool readOnly, int first, int count, IndexDesc_t &desc) override { indices_.ModifyBegin(readOnly, first, count, desc); }
	void ModifyEnd(IndexDesc_t &desc) override { indices_.ModifyEnd(desc); }
	void Spew(int count, const VertexDesc_t &desc) override { vertices_.Spew(count, desc); }
	void Spew(int count, const IndexDesc_t &desc) override { indices_.Spew(count, desc); }
	void ValidateData(int count, const VertexDesc_t &desc) override { vertices_.ValidateData(count, desc); }
	void ValidateData(int count, const IndexDesc_t &desc) override { indices_.ValidateData(count, desc); }

	void SetPrimitiveType(MaterialPrimitiveType_t type) override { primitive_ = type; }
	void Draw(int first, int count) override;
	void Draw(CPrimList *primitives, int count) override;
	void SetColorMesh(IMesh *mesh, int offset) override { colorMesh_ = mesh; colorOffset_ = offset; }
	void CopyToMeshBuilder(int firstVertex, int vertexCount, int firstIndex, int indexCount,
		int indexOffset, CMeshBuilder &builder) override;
	void Spew(int vertices, int indices, const MeshDesc_t &desc) override;
	void ValidateData(int vertices, int indices, const MeshDesc_t &desc) override;
	void LockMesh(int vertices, int indices, MeshDesc_t &desc) override;
	void UnlockMesh(int vertices, int indices, MeshDesc_t &desc) override;
	void ModifyBegin(int firstVertex, int vertexCount, int firstIndex, int indexCount, MeshDesc_t &desc) override;
	void ModifyBeginEx(bool readOnly, int firstVertex, int vertexCount, int firstIndex, int indexCount, MeshDesc_t &desc) override;
	void ModifyEnd(MeshDesc_t &desc) override;
	void SetFlexMesh(IMesh *mesh, int offset) override { flexMesh_ = mesh; flexOffset_ = offset; }
	void DisableFlexMesh() override { SetFlexMesh(nullptr, 0); }
	void MarkAsDrawn() override;
	unsigned ComputeMemoryUsed() override;

	void Bind(VkCommandBuffer commands);
	void ReleaseAllocations() { vertices_.ReleaseAllocation(); indices_.ReleaseAllocation(); }
	bool HasIndices() const { return indices_.WrittenIndices() != 0; }
	MaterialPrimitiveType_t Primitive() const { return primitive_; }
	IMaterial *Material() const { return material_; }
	IMesh *ColorMesh() const { return colorMesh_; }
	int ColorOffset() const { return colorOffset_; }
	IMesh *FlexMesh() const { return flexMesh_; }
	int FlexOffset() const { return flexOffset_; }

private:
	VulkanVertexBuffer vertices_;
	VulkanIndexBuffer indices_;
	const DrawCallback &draw_;
	IMaterial *material_;
	IMesh *colorMesh_ = nullptr;
	IMesh *flexMesh_ = nullptr;
	int colorOffset_ = 0;
	int flexOffset_ = 0;
	int modifyVertexCount_ = 0;
	MaterialPrimitiveType_t primitive_ = MATERIAL_TRIANGLES;
};
} // namespace sourcevk

#endif
