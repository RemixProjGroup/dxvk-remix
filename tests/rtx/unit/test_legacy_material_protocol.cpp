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

#include <cmath>
#include <cstring>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_legacy_material_protocol.h"

// The decoding of the legacy material protocol's render states and the material it gives, without a device.
namespace dxvk {
  Logger Logger::s_instance("test_legacy_material_protocol.log");

  namespace {
    namespace protocol = legacy_material_protocol;

    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    bool approx(float a, float b) {
      return std::fabs(a - b) < 1e-5f;
    }

    uint32_t floatBits(float value) {
      uint32_t bits;
      std::memcpy(&bits, &value, sizeof(bits));
      return bits;
    }

    void testStates() {
      require(protocol::readState(protocol::kAbsent) == 0, "0xFEFEFEFE must read as absent.");
      require(protocol::readState(0x1234) == 0x1234, "A set state must read as its value.");

      // The wrapper's categories with its per-draw bit: Ignore (3), Particle (10) and DecalStatic (12).
      const uint32_t rs42 = (1u << 31) | (1u << 3) | (1u << 10) | (1u << 12);
      require(protocol::categoryBits(rs42) == ((1u << 3) | (1u << 10) | (1u << 12)), "Bit 31 must not become a category.");
      require(protocol::categoryBits(protocol::kAbsent) == 0, "An absent state must add no categories.");
      require(protocol::categoryBits(1u << uint32_t(InstanceCategories::Count)) == 0, "Bits past the last category must be dropped.");

      // The wrapper's lit, normal-mapped example: diffuse at stage 0, normal at stage 1, RGB normals, gloss in alpha.
      const uint32_t modifier = 0x0003FF10u;
      require(protocol::stage(modifier, protocol::kDiffuseShift) == 0, "Diffuse stage.");
      require(protocol::stage(modifier, protocol::kNormalShift) == 1, "Normal stage.");
      require(protocol::stage(modifier, protocol::kGlowShift) == protocol::kStageNone, "No glow stage.");
      require(protocol::stage(modifier, protocol::kHeightShift) == protocol::kStageNone, "No height stage.");
      require((modifier & protocol::kNormalRgbTangentSpace) != 0 && (modifier & protocol::kNormalAlphaMask) != 0, "Normal bits.");

      require(protocol::metallic(modifier) == 0.f, "Without bit 18 the metallic constant is 0.");
      require(approx(protocol::metallic(protocol::kMetallicPresent | (255u << protocol::kMetallicShift)), 1.f), "Metallic 255.");
      require(approx(protocol::metallic(protocol::kMetallicPresent | (51u << protocol::kMetallicShift)), 0.2f), "Metallic 51.");

      require(protocol::glossToRoughness(0) < 0.f && protocol::glossToRoughness(protocol::kAbsent) < 0.f, "Absent gloss.");
      require(protocol::glossToRoughness(floatBits(-1.f)) < 0.f, "Negative gloss is ignored.");
      require(protocol::glossToRoughness(floatBits(NAN)) < 0.f, "NaN gloss is ignored.");
      require(approx(protocol::glossToRoughness(floatBits(30.f)), 0.5f), "Exponent 30 is perceptual roughness 0.5.");
      require(protocol::glossToRoughness(floatBits(200.f)) < protocol::glossToRoughness(floatBits(10.f)), "Higher gloss is smoother.");

      require(protocol::glowTintScale(0) == 1.f && protocol::glowTintScale(protocol::kAbsent) == 1.f, "Absent tint is white.");
      require(protocol::glowTintScale(0xFF000000u) == 0.f, "A black tint turns the glow off.");
      require(approx(protocol::glowTintScale(0xFF336680u), 128.f / 255.f), "The tint scales by its brightest channel.");

      require(!protocol::d3d9FormatHasGlossAlpha(0x31545844u), "DXT1 has no gloss alpha.");
      require(protocol::d3d9FormatHasGlossAlpha(0x35545844u), "DXT5 has gloss alpha.");
      require(protocol::d3d9FormatHasGlossAlpha(21), "A8R8G8B8 has gloss alpha.");
      require(!protocol::d3d9FormatHasGlossAlpha(22), "X8R8G8B8 has no gloss alpha.");
    }

    void testMaterial() {
      protocol::Textures textures;
      textures.normal = TextureRef::keyProbe(1);
      textures.normalAlphaInRed = TextureRef::keyProbe(2);
      textures.glow = TextureRef::keyProbe(3);
      textures.height = TextureRef::keyProbe(4);
      protocol::Settings settings;
      settings.normalAlphaMode = 1;
      settings.glossRoughnessMin = 0.1f;
      settings.glowEmissiveIntensity = 2.f;
      settings.heightDisplaceIn = 0.03f;
      const uint32_t modifier = 0x0007C410u | (128u << protocol::kMetallicShift);
      const uint32_t emittance = 0xFF808080u;

      LegacyMaterialData gloss;
      protocol::apply(modifier, floatBits(30.f), emittance, textures, settings, gloss);
      require(gloss.roughnessTexture.getUniqueKey() == 2, "Gloss mode reads the alpha-in-red view.");
      require(gloss.roughnessEncoding == uint8_t(HostTextureEncoding::SmoothnessInRed), "The gloss view is a smoothness map.");
      require(approx(gloss.roughnessConstant, 0.1f), "glossRoughnessMin is the roughness floor.");
      require(approx(gloss.metallicConstant, 128.f / 255.f), "Metallic from bits 24-31.");
      require(gloss.emissiveTexture.getUniqueKey() == 3 && approx(gloss.emissiveIntensity, 2.f * 128.f / 255.f), "Glow map.");
      require(gloss.heightTexture.getUniqueKey() == 4 && approx(gloss.displaceIn, 0.03f), "Height map.");

      const OpaqueMaterialData opaque = gloss.as<OpaqueMaterialData>();
      require(approx(opaque.getRoughnessConstant(), 0.1f), "The floor reaches the opaque material.");
      require(approx(opaque.getMetallicConstant(), 128.f / 255.f), "The metallic constant reaches the opaque material.");
      require(opaque.getHeightTexture().getUniqueKey() == 4 && approx(opaque.getDisplaceIn(), 0.03f), "Height reaches it.");
      require(opaque.getDisplaceOut() == 0.f, "Protocol height maps only displace inward.");
      require(opaque.getEnableEmission() && opaque.getEmissiveColorTexture().getUniqueKey() == 3, "Emission reaches it.");

      // Mode 0 ignores the alpha, so the glossiness constant stands.
      settings.normalAlphaMode = 0;
      LegacyMaterialData mask;
      protocol::apply(modifier, floatBits(30.f), emittance, textures, settings, mask);
      require(!mask.roughnessTexture.isValid(), "Mode 0 has no roughness map.");
      require(approx(mask.roughnessConstant, 0.5f), "Mode 0 keeps the glossiness roughness.");
      require(gloss.computeIdentityHash() != mask.computeIdentityHash(), "The modes must be different materials.");

      // A normal map without gloss alpha keeps the glossiness constant in gloss mode too.
      settings.normalAlphaMode = 1;
      textures.normalAlphaInRed = TextureRef();
      LegacyMaterialData noAlpha;
      protocol::apply(modifier, floatBits(30.f), emittance, textures, settings, noAlpha);
      require(!noAlpha.roughnessTexture.isValid() && approx(noAlpha.roughnessConstant, 0.5f), "No alpha, no gloss map.");

      // Without bit 17 the alpha is not read, and without glossiness the default roughness stands.
      // The frontend passes no glow or height texture when their stages are 0xF.
      LegacyMaterialData plain;
      const protocol::Textures withGlowAndHeight = textures;
      textures.normalAlphaInRed = TextureRef::keyProbe(2);
      textures.glow = TextureRef();
      textures.height = TextureRef();
      protocol::apply(0x0001FF10u, 0, 0, textures, settings, plain);
      require(!plain.roughnessTexture.isValid() && plain.roughnessConstant < 0.f, "No gloss bit, no gloss map.");
      require(plain.metallicConstant == 0.f, "Protocol draws without bit 18 are not metallic.");
      require(!plain.emissiveTexture.isValid() && !plain.heightTexture.isValid(), "No glow or height stage, no maps.");
      const OpaqueMaterialData plainOpaque = plain.as<OpaqueMaterialData>();
      require(approx(plainOpaque.getRoughnessConstant(), LegacyMaterialDefaults::roughnessConstant()), "Default roughness.");

      // Intensity 0 turns protocol glow and height maps off.
      textures = withGlowAndHeight;
      settings.glowEmissiveIntensity = 0.f;
      settings.heightDisplaceIn = 0.f;
      LegacyMaterialData off;
      protocol::apply(modifier, 0, emittance, textures, settings, off);
      require(!off.emissiveTexture.isValid() && !off.heightTexture.isValid(), "Zero intensity and depth turn the maps off.");

      // A draw that does not use the protocol keeps every default.
      const LegacyMaterialData untouched;
      const OpaqueMaterialData untouchedOpaque = untouched.as<OpaqueMaterialData>();
      require(approx(untouchedOpaque.getMetallicConstant(), LegacyMaterialDefaults::metallicConstant()), "Default metallic.");
      require(!untouchedOpaque.getHeightTexture().isValid(), "No height map by default.");
    }
  }
}

int main() {
  try {
    // The tests read the options at their code defaults, without config files.
    dxvk::RtxOptionImpl::setInitialized(true);

    dxvk::testStates();
    dxvk::testMaterial();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
