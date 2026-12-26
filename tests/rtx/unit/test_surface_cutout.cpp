/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/

// Checks the texture cutout fields of the surface record (documentation/OpacityCutout.md, "Surface record"). The
// decoders below do what the Slang Surface properties in surface.h do.

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_materials.h"

namespace dxvk {

  Logger Logger::s_instance("test_surface_cutout.log");

  namespace {

    using PackedSurface = std::array<unsigned char, kSurfaceGPUSize>;

    // Byte offsets of the record words the cutout uses: data0b.z, data13.z and data15.w.
    constexpr size_t kBufferFlagsOffset = 12;
    constexpr size_t kTextureFlagsOffset = 16 * 13 + 8;
    // The byte that holds the index stride and the additive blend flag.
    constexpr size_t kIndexStrideOffset = 43;
    constexpr size_t kLastDwordOffset = kSurfaceGPUSize - 4;

    void require(bool condition, const char* pMessage) {
      if (!condition) {
        throw DxvkError(pMessage);
      }
    }

    RtSurface makeSurface() {
      RtSurface surface;
      surface.positionBufferIndex = 1;
      surface.associatedGeometryHash = 0;
      surface.clipPlane = Vector4(0.f);
      return surface;
    }

    RtSurface makeCutSurface() {
      RtSurface surface = makeSurface();
      surface.texcoord1DwordOffset = 2;
      surface.cutoutTermsDefined = true;
      surface.cutoutTermsDwordOffset = -1;
      surface.cutoutMaskTextureIndex = 1234;
      surface.cutoutSamplerIndex = 5;
      surface.cutoutChannel = 3;
      return surface;
    }

    PackedSurface pack(const RtSurface& surface) {
      PackedSurface packed {};
      size_t offset = 0;
      surface.writeGPUData(packed.data(), offset);
      return packed;
    }

    uint32_t bufferFlags(const PackedSurface& packed) {
      uint16_t flags = 0;
      std::memcpy(&flags, packed.data() + kBufferFlagsOffset, sizeof(flags));
      return flags;
    }

    uint32_t textureFlags(const PackedSurface& packed) {
      uint32_t flags = 0;
      std::memcpy(&flags, packed.data() + kTextureFlagsOffset, sizeof(flags));
      return flags;
    }

    uint32_t lastDword(const PackedSurface& packed) {
      uint32_t value = 0;
      std::memcpy(&value, packed.data() + kLastDwordOffset, sizeof(value));
      return value;
    }

    int termsOffset(uint32_t flags) {
      return int32_t(flags << (28u - SURFACE_CUTOUT_TERMS_OFFSET_SHIFT)) >> 28;
    }

    uint32_t samplerIndex(uint32_t flags) {
      return ((flags >> SURFACE_CUTOUT_SAMPLER_LOW_SHIFT) & 0x3FFu) | ((flags & SURFACE_CUTOUT_SAMPLER_HIGH_BIT) != 0 ? 0x400u : 0u);
    }

    void testNoCutout() {
      const PackedSurface packed = pack(makeSurface());
      require((bufferFlags(packed) & 0xFF00u) == 0, "A surface without a cutout sets no cutout buffer flags.");
      require((textureFlags(packed) & 0xFFF90000u) == 0, "A surface without a cutout sets no cutout texture flags.");
      require(lastDword(packed) == 0xFFFFu, "A surface without a cutout keeps the high half of the last dword zero.");

      // A mask alone, without the second set and the terms, is no cutout.
      RtSurface maskOnly = makeSurface();
      maskOnly.cutoutMaskTextureIndex = 7;
      require(!maskOnly.hasCutout(), "A mask without its coordinates and terms is no cutout.");
      require((bufferFlags(pack(maskOnly)) & SURFACE_CUTOUT_FLAG) == 0, "A mask without its coordinates and terms is not packed.");
    }

    void testCutoutFields() {
      RtSurface surface = makeCutSurface();
      PackedSurface packed = pack(surface);
      const uint32_t flags = bufferFlags(packed);
      require((flags & SURFACE_CUTOUT_FLAG) != 0, "The cutout flag is set.");
      require((flags & SURFACE_CUTOUT_NEGATE_FLAG) == 0, "The negate flag stays clear.");
      require((flags & SURFACE_CUTOUT_OPAQUE_FLAG) == 0, "The opaque flag stays clear.");
      require(termsOffset(flags) == -1, "A negative terms offset decodes.");
      require(((flags >> SURFACE_TEXCOORD1_DWORD_OFFSET_SHIFT) & SURFACE_TEXCOORD1_DWORD_OFFSET_MAX) == 2,
              "The second set's offset is kept beside the cutout bits.");
      require(((textureFlags(packed) >> SURFACE_CUTOUT_CHANNEL_SHIFT) & 0x3u) == 3, "The channel decodes.");
      require(samplerIndex(textureFlags(packed)) == 5, "A small sampler index decodes.");
      require(lastDword(packed) == ((1234u << 16) | 0xFFFFu), "The mask index fills the high half of the last dword.");

      surface.cutoutNegate = true;
      surface.cutoutOpaque = true;
      packed = pack(surface);
      require((bufferFlags(packed) & SURFACE_CUTOUT_NEGATE_FLAG) != 0, "The negate flag is set.");
      require((bufferFlags(packed) & SURFACE_CUTOUT_OPAQUE_FLAG) != 0, "The opaque flag is set.");
    }

    void testFieldLimits() {
      RtSurface surface = makeCutSurface();
      for (int offset = SURFACE_CUTOUT_TERMS_OFFSET_MIN; offset <= SURFACE_CUTOUT_TERMS_OFFSET_MAX; ++offset) {
        surface.cutoutTermsDwordOffset = int8_t(offset);
        require(termsOffset(bufferFlags(pack(surface))) == offset, "Every terms offset in range decodes.");
      }

      // The texture stage and texgen bits (0-15 and 17-18) do not change with the sampler.
      const uint32_t stageBits = 0xFFFFu | (0x3u << 17);
      surface.cutoutSamplerIndex = 0;
      const uint32_t baseline = textureFlags(pack(surface)) & stageBits;
      for (uint32_t sampler : { 0u, 1u, 0x3FFu, 0x400u, 0x401u, uint32_t(SURFACE_CUTOUT_SAMPLER_MAX) }) {
        surface.cutoutSamplerIndex = uint16_t(sampler);
        const uint32_t flags = textureFlags(pack(surface));
        require(samplerIndex(flags) == sampler, "Every sampler index up to 2047 decodes.");
        require((flags & stageBits) == baseline, "The sampler index leaves the texture stage bits alone.");
      }

      surface.cutoutMaskTextureIndex = 0xFFFEu;
      require(lastDword(pack(surface)) >> 16 == 0xFFFEu, "The largest mask index fits.");
      surface.cutoutMaskTextureIndex = RtSurface::kNoCutoutMask;
      require(!surface.hasCutout(), "The no-mask value is no cutout.");
    }

    // An opaque draw made alpha tested for its cutout is written as opaque again when it loses the cutout.
    void testLostCutoutStaysOpaque() {
      RtSurface surface = makeCutSurface();
      surface.alphaState.isFullyOpaque = false;
      surface.alphaState.isBlendingDisabled = true;
      surface.alphaState.alphaTestType = AlphaTestType::kAlways;
      surface.cutoutOpaque = true;
      require(!surface.gpuAlphaState().isFullyOpaque, "A cut opaque draw is not fully opaque.");
      require((rtSurfaceCoreAlphaDword(surface) & CORE_MATERIAL_ALPHA_FULLY_OPAQUE) == 0,
              "The core record of a cut opaque draw is not fully opaque.");

      surface.cutoutMaskTextureIndex = RtSurface::kNoCutoutMask;
      require(surface.gpuAlphaState().isFullyOpaque, "A cut opaque draw without its mask is fully opaque.");
      require((rtSurfaceCoreAlphaDword(surface) & CORE_MATERIAL_ALPHA_FULLY_OPAQUE) != 0,
              "The core record of a cut opaque draw without its mask is fully opaque.");

      surface = makeCutSurface();
      surface.alphaState.isFullyOpaque = false;
      surface.cutoutOpaque = true;
      surface.cutoutTermsDefined = false;
      require(surface.gpuAlphaState().isFullyOpaque, "A cut opaque draw without its terms is fully opaque.");

      surface.cutoutOpaque = false;
      require(!surface.gpuAlphaState().isFullyOpaque, "A translucent draw stays translucent without a cutout.");
    }

    void testCutoutApplies() {
      OpacityCutoutDesc cutout;
      RtSurface::AlphaState alphaState;
      require(!cutout.appliesTo(alphaState), "A cutout without a mask image does not apply.");
    }

    void testAdditiveBlendSharesIndexStride() {
      RtSurface surface = makeSurface();
      surface.firstIndex = 0xFFFFFFu;
      surface.indexStride = 4;
      surface.isAdditiveBlend = true;
      require(pack(surface)[kIndexStrideOffset] == 4, "Without an emissive blend the additive flag stays clear.");

      surface.alphaState.emissiveBlend = true;
      require(pack(surface)[kIndexStrideOffset] == (4u | SURFACE_ADDITIVE_BLEND_FLAG), "The additive flag keeps the index stride.");

      surface.isAdditiveBlend = false;
      require(pack(surface)[kIndexStrideOffset] == 4, "An emissive blend alone does not set the additive flag.");
    }

  }

}

int main() {
  try {
    dxvk::testNoCutout();
    dxvk::testCutoutFields();
    dxvk::testFieldLimits();
    dxvk::testLostCutoutStaysOpaque();
    dxvk::testCutoutApplies();
    dxvk::testAdditiveBlendSharesIndexStride();
  } catch (const dxvk::DxvkError& error) {
    std::cerr << "TEST FAILED: " << error.message() << std::endl;
    return -1;
  } catch (const std::exception& error) {
    std::cerr << "TEST FAILED with exception: " << error.what() << std::endl;
    return -1;
  }

  std::cout << "Surface cutout tests passed." << std::endl;
  return 0;
}
