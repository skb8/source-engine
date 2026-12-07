#ifndef SOURCE_SHADERAPIVULKAN_VULKANSHADOW_H
#define SOURCE_SHADERAPIVULKAN_VULKANSHADOW_H

#include <vulkan/vulkan.h>

#include <array>
#include <string>

#include "materialsystem/imesh.h"
#include "shaderapi/ishadershadow.h"

namespace sourcevk
{
struct ShaderSelection
{
	std::string name;
	int staticCombo = 0;
};

struct SamplerState
{
	bool enabled = false;
	bool srgbRead = false;
	bool shadowDepthFiltering = false;
};

struct TextureOperation
{
	ShaderTexOp_t operation = SHADER_TEXOP_DISABLE;
	ShaderTexArg_t first = SHADER_TEXARG_TEXTURE;
	ShaderTexArg_t second = SHADER_TEXARG_PREVIOUSSTAGE;
};

struct TextureStageState
{
	std::array<TextureOperation, 2> operations;
	ShaderTexGenParam_t texGenMode = SHADER_TEXGENPARAM_OBJECT_LINEAR;
	float overbright = 1.0f;
	bool texGen = false;
	bool alpha = false;
};

struct ShadowState
{
	VkPipelineDepthStencilStateCreateInfo DepthStencilState() const;
	VkPipelineRasterizationStateCreateInfo RasterizationState(VkFrontFace frontFace) const;
	VkPipelineColorBlendAttachmentState ColorBlendAttachment() const;

	VertexFormat_t vertexFormat = VERTEX_FORMAT_UNKNOWN;
	MorphFormat_t morphFormat = 0;
	ShaderSelection vertexShader;
	ShaderSelection pixelShader;

	VkCompareOp depthCompare = VK_COMPARE_OP_LESS_OR_EQUAL;
	VkStencilOpState stencil = {
		VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, ~0u, ~0u, 0
	};
	VkPipelineColorBlendAttachmentState blend = {
		VK_FALSE,
		VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD,
		VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD,
		VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT
	};
	VkCompareOp alphaCompare = VK_COMPARE_OP_GREATER_OR_EQUAL;
	float alphaReference = 0.7f;
	VkPolygonMode polygonMode = VK_POLYGON_MODE_FILL;
	PolygonOffsetMode_t polygonOffset = SHADER_POLYOFFSET_DISABLE;
	bool depthTest = true;
	bool depthWrites = true;
	bool stencilTest = false;
	bool alphaTest = false;
	bool culling = true;
	bool separateAlpha = false;
	bool alphaToCoverage = false;
	bool srgbWrite = false;

	std::array<SamplerState, SHADER_SAMPLER15 + 1> samplers;
	ShaderFogMode_t fog = SHADER_FOGMODE_DISABLED;
	bool disableFogGammaCorrection = false;

	// Fixed-function state is retained independently of the programmable shader selection.
	std::array<TextureStageState, VERTEX_MAX_TEXTURE_COORDINATES> textureStages;
	unsigned int drawFlags = SHADER_DRAW_POSITION;
	int customTextureStages = 0;
	ShaderMaterialSource_t materialSource = SHADER_MATERIALSOURCE_MATERIAL;
	bool customPixelPipe = false;
	bool lighting = false;
	bool specular = false;
	bool vertexBlend = false;
	bool constantColor = false;
	bool alphaPipe = false;
	bool constantAlpha = false;
	bool vertexAlpha = false;
};

class VulkanShaderShadow final : public IShaderShadow
{
public:
	const ShadowState &State() const { return state_; }
	void SetDefaultState() override { state_ = {}; }

	void DepthFunc(ShaderDepthFunc_t func) override;
	void EnableDepthWrites(bool enabled) override { state_.depthWrites = enabled; }
	void EnableDepthTest(bool enabled) override { state_.depthTest = enabled; }
	void EnablePolyOffset(PolygonOffsetMode_t mode) override { state_.polygonOffset = mode; }

	void EnableStencil(bool enabled) override { state_.stencilTest = enabled; }
	void StencilFunc(ShaderStencilFunc_t func) override;
	void StencilPassOp(ShaderStencilOp_t op) override;
	void StencilFailOp(ShaderStencilOp_t op) override;
	void StencilDepthFailOp(ShaderStencilOp_t op) override;
	void StencilReference(int reference) override { state_.stencil.reference = static_cast<uint32_t>(reference); }
	void StencilMask(int mask) override { state_.stencil.compareMask = static_cast<uint32_t>(mask); }
	void StencilWriteMask(int mask) override { state_.stencil.writeMask = static_cast<uint32_t>(mask); }

	void EnableColorWrites(bool enabled) override;
	void EnableAlphaWrites(bool enabled) override;
	void EnableBlending(bool enabled) override { state_.blend.blendEnable = enabled; }
	void BlendFunc(ShaderBlendFactor_t source, ShaderBlendFactor_t destination) override;
	void EnableAlphaTest(bool enabled) override { state_.alphaTest = enabled; }
	void AlphaFunc(ShaderAlphaFunc_t func, float reference) override;
	void PolyMode(ShaderPolyModeFace_t face, ShaderPolyMode_t mode) override;
	void EnableCulling(bool enabled) override { state_.culling = enabled; }
	void EnableConstantColor(bool enabled) override { state_.constantColor = enabled; }
	void VertexShaderVertexFormat(unsigned int flags, int texCoordCount, int *texCoordDimensions, int userDataSize) override;
	void SetVertexShader(const char *name, int staticCombo) override;
	void SetPixelShader(const char *name, int staticCombo) override;

	void EnableLighting(bool enabled) override { state_.lighting = enabled; }
	void EnableSpecular(bool enabled) override { state_.specular = enabled; }
	void EnableSRGBWrite(bool enabled) override { state_.srgbWrite = enabled; }
	void EnableSRGBRead(Sampler_t sampler, bool enabled) override { state_.samplers.at(sampler).srgbRead = enabled; }
	void EnableVertexBlend(bool enabled) override { state_.vertexBlend = enabled; }
	void OverbrightValue(TextureStage_t stage, float value) override { state_.textureStages.at(stage).overbright = value; }
	void EnableTexture(Sampler_t sampler, bool enabled) override { state_.samplers.at(sampler).enabled = enabled; }
	void EnableTexGen(TextureStage_t stage, bool enabled) override { state_.textureStages.at(stage).texGen = enabled; }
	void TexGen(TextureStage_t stage, ShaderTexGenParam_t mode) override { state_.textureStages.at(stage).texGenMode = mode; }

	void EnableCustomPixelPipe(bool enabled) override { state_.customPixelPipe = enabled; }
	void CustomTextureStages(int stages) override { state_.customTextureStages = stages; }
	void CustomTextureOperation(TextureStage_t stage, ShaderTexChannel_t channel, ShaderTexOp_t op,
		ShaderTexArg_t first, ShaderTexArg_t second) override;
	void DrawFlags(unsigned int flags) override { state_.drawFlags = flags; }

	void EnableAlphaPipe(bool enabled) override { state_.alphaPipe = enabled; }
	void EnableConstantAlpha(bool enabled) override { state_.constantAlpha = enabled; }
	void EnableVertexAlpha(bool enabled) override { state_.vertexAlpha = enabled; }
	void EnableTextureAlpha(TextureStage_t stage, bool enabled) override { state_.textureStages.at(stage).alpha = enabled; }

	void EnableBlendingSeparateAlpha(bool enabled) override { state_.separateAlpha = enabled; }
	void BlendFuncSeparateAlpha(ShaderBlendFactor_t source, ShaderBlendFactor_t destination) override;
	void FogMode(ShaderFogMode_t mode) override { state_.fog = mode; }
	void SetDiffuseMaterialSource(ShaderMaterialSource_t source) override { state_.materialSource = source; }
	void SetMorphFormat(MorphFormat_t flags) override { state_.morphFormat = flags; }
	void DisableFogGammaCorrection(bool disabled) override { state_.disableFogGammaCorrection = disabled; }
	void EnableAlphaToCoverage(bool enabled) override { state_.alphaToCoverage = enabled; }
	void SetShadowDepthFiltering(Sampler_t stage) override { state_.samplers.at(stage).shadowDepthFiltering = true; }
	void BlendOp(ShaderBlendOp_t op) override;
	void BlendOpSeparateAlpha(ShaderBlendOp_t op) override;

private:
	ShadowState state_;
};
} // namespace sourcevk

#endif
