#ifndef SOURCE_SHADERAPIVULKAN_VULKANHARDWARECONFIG_H
#define SOURCE_SHADERAPIVULKAN_VULKANHARDWARECONFIG_H

#include "../IHardwareConfigInternal.h"
#include "vulkandevice.h"

namespace sourcevk
{
class VulkanShaderDevice;

class VulkanHardwareConfig final : public IHardwareConfigInternal
{
public:
	// This is the Source material profile, independent of the Vulkan API version.
	static constexpr int ShaderLevel = 90;

	explicit VulkanHardwareConfig(const VulkanShaderDevice &device) : device_(device) {}
	void SetAdapter(const VulkanAdapter &adapter);
	void Reset();

	bool HasDestAlphaBuffer() const override;
	bool HasStencilBuffer() const override { return StencilBufferBits() > 0; }
	int GetFrameBufferColorDepth() const override;
	int GetSamplerCount() const override;
	bool HasSetDeviceGammaRamp() const override;
	bool SupportsCompressedTextures() const override { return adapter_.supportsBCTextures; }
	VertexCompressionType_t SupportsCompressedVertices() const override { return VERTEX_COMPRESSION_NONE; }
	bool SupportsVertexAndPixelShaders() const override { return true; }
	bool SupportsPixelShaders_1_4() const override { return false; }
	bool SupportsStaticControlFlow() const override { return false; }
	bool SupportsPixelShaders_2_0() const override { return true; }
	bool SupportsVertexShaders_2_0() const override { return true; }
	int MaximumAnisotropicLevel() const override { return static_cast<int>(adapter_.maxSamplerAnisotropy); }
	int MaxTextureWidth() const override { return static_cast<int>(adapter_.properties.limits.maxImageDimension2D); }
	int MaxTextureHeight() const override { return MaxTextureWidth(); }
	int TextureMemorySize() const override;
	bool SupportsOverbright() const override { return true; }
	bool SupportsCubeMaps() const override { return false; }
	bool SupportsMipmappedCubemaps() const override { return SupportsCubeMaps(); }
	bool SupportsNonPow2Textures() const override { return true; }
	int GetTextureStageCount() const override { return 0; }
	int NumVertexShaderConstants() const override;
	int NumPixelShaderConstants() const override;
	int MaxNumLights() const override { return 0; }
	bool SupportsHardwareLighting() const override { return MaxNumLights() > 0; }
	int MaxBlendMatrices() const override { return 0; }
	int MaxBlendMatrixIndices() const override { return 0; }
	int MaxTextureAspectRatio() const override { return MaxTextureWidth(); }
	int MaxVertexShaderBlendMatrices() const override { return 0; }
	int MaxUserClipPlanes() const override { return 0; }
	bool UseFastClipping() const override { return false; }
	int GetDXSupportLevel() const override { return ShaderLevel; }
	const char *GetShaderDLLName() const override { return "DEFAULT"; }
	bool ReadPixelsFromFrontBuffer() const override { return false; }
	bool PreferDynamicTextures() const override { return false; }
	bool SupportsHDR() const override { return GetHardwareHDRType() != HDR_TYPE_NONE; }
	bool HasProjectedBumpEnv() const override { return false; }
	bool SupportsSpheremapping() const override { return false; }
	bool NeedsAAClamp() const override { return false; }
	bool NeedsATICentroidHack() const override { return false; }
	bool SupportsColorOnSecondStream() const override { return false; }
	bool SupportsStaticPlusDynamicLighting() const override { return false; }
	bool PreferReducedFillrate() const override { return false; }
	int GetMaxDXSupportLevel() const override { return ShaderLevel; }
	bool SpecifiesFogColorInLinearSpace() const override { return true; }
	bool SupportsSRGB() const override { return true; }
	bool FakeSRGBWrite() const override { return false; }
	bool CanDoSRGBReadFromRTs() const override { return false; }
	bool SupportsGLMixedSizeTargets() const override { return false; }
	bool IsAAEnabled() const override;
	int GetVertexTextureCount() const override { return 0; }
	int GetMaxVertexTextureDimension() const override { return 0; }
	int MaxTextureDepth() const override { return 1; }
	HDRType_t GetHDRType() const override { return hdrEnabled_ ? GetHardwareHDRType() : HDR_TYPE_NONE; }
	HDRType_t GetHardwareHDRType() const override { return HDR_TYPE_NONE; }
	bool SupportsPixelShaders_2_b() const override { return true; }
	bool SupportsStreamOffset() const override { return !overrideStreamOffset_ || streamOffsetEnabled_; }
	int StencilBufferBits() const override;
	int MaxViewports() const override { return 1; }
	void OverrideStreamOffsetSupport(bool enabled, bool supported) override;
	int GetShadowFilterMode() const override { return 0; }
	int NeedsShaderSRGBConversion() const override { return 0; }
	bool UsesSRGBCorrectBlending() const override;
	bool SupportsShaderModel_3_0() const override { return false; }
	bool HasFastVertexTextures() const override { return false; }
	int MaxHWMorphBatchCount() const override { return 0; }
	bool ActuallySupportsPixelShaders_2_b() const override { return SupportsPixelShaders_2_b(); }
	bool SupportsHDRMode(HDRType_t mode) const override;
	bool GetHDREnabled() const override { return hdrEnabled_; }
	void SetHDREnabled(bool enable) override { hdrEnabled_ = enable && SupportsHDR(); }
	bool SupportsBorderColor() const override { return false; }
	bool SupportsFetch4() const override { return false; }
	bool CanStretchRectFromTextures() const override { return false; }
	const char *GetHWSpecificShaderDLLName() const override { return nullptr; }

private:
	const VulkanShaderDevice &device_;
	VulkanAdapter adapter_{};
	bool overrideStreamOffset_ = false;
	bool streamOffsetEnabled_ = true;
	bool hdrEnabled_ = false;
};
} // namespace sourcevk

#endif
