#pragma once

// The legacy material protocol (rtx.fnvProtocol.enable, documentation/LegacyMaterialProtocol.md): per-draw material
// hints a game wrapper writes into D3D9 render states that the D3D9 spec leaves unused. The values and their meanings
// are those of the New Vegas RTX runtime, so a wrapper written for it needs no change.
//
//   RS  42  The draw's instance categories in InstanceCategories bit order, ORed into the draw's categories. Bit 31
//           (keep the draw on the per-draw path) is read through rtx.d3d9v2.perDrawRenderState*, not here.
//   RS 149  Bits 0-3: diffuse stage, 4-7: normal stage, 8-11: glow stage, 12-15: height stage, 0xF for none.
//           Bit 16: the normal map is an RGB tangent-space map. Bit 17: the normal map's alpha is a gloss or specular
//           mask, read per rtx.fnvProtocol.normalAlphaMode. Bit 18: bits 24-31 are the metallic constant, 0-255.
//   RS 169  IEEE float bits of the Blinn-Phong glossiness exponent.
//   RS 177  D3DCOLOR tint of the glow map.
//
// 0 (the D3D9 default) and 0xFEFEFEFE both mean absent, for every state. A draw without RS 149, or whose diffuse stage
// holds no 2D texture, keeps the standard legacy material. The D3D9 frontend reads the device state and the textures
// (D3D9Rtx::applyLegacyMaterialProtocol); everything below is plain arithmetic on the values, so it can be tested
// without a device.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "rtx_materials.h"
#include "rtx_option.h"
#include "rtx_scene_types.h"

namespace dxvk {

// rtx.fnvProtocol.normalAlphaMode, glossRoughnessMin and glossRoughnessMax are shared with terrain layers and live in
// LegacyMaterialProtocolOptions (material_args.h).
struct LegacyMaterialProtocolReader {
  friend class ImGUI;

  RTX_OPTION_ARGS("rtx.fnvProtocol", bool, enable, false,
             "Reads the material hints a game wrapper writes into the D3D9 render states 42, 149, 169 and 177 "
             "(documentation/LegacyMaterialProtocol.md): extra categories for the draw, which texture stages hold "
             "the diffuse, normal, glow and height maps, a glossiness and a glow tint. A gloss map in the normal "
             "map's alpha follows rtx.fnvProtocol.normalAlphaMode, with rtx.fnvProtocol.glossRoughnessMin as the "
             "lowest roughness. Draws that do not set render state 149 keep the standard legacy material. "
             "Off: the render states are not read.",
             args.flags = RtxOptionFlags::InvalidatesDrawcallTranslation);
  RTX_OPTION("rtx.fnvProtocol", float, glowEmissiveIntensity, 1.f,
             "The emissive intensity of glow maps named by render state 149, times the brightest channel of the glow "
             "tint (render state 177). rtx.emissiveIntensity still applies. 0 turns those glow maps off.");
  RTX_OPTION("rtx.fnvProtocol", float, heightDisplaceIn, 0.05f,
             "The parallax depth (displace_in) of height maps named by render state 149. 0 turns parallax off for them.");
};

namespace legacy_material_protocol {

  constexpr uint32_t kRsCategories = 42;
  constexpr uint32_t kRsModifier = 149;
  constexpr uint32_t kRsGloss = 169;
  constexpr uint32_t kRsEmittance = 177;

  constexpr uint32_t kAbsent = 0xFEFEFEFEu;
  constexpr uint32_t kStageNone = 0xFu;
  constexpr uint32_t kDiffuseShift = 0;
  constexpr uint32_t kNormalShift = 4;
  constexpr uint32_t kGlowShift = 8;
  constexpr uint32_t kHeightShift = 12;
  constexpr uint32_t kNormalRgbTangentSpace = 1u << 16;
  constexpr uint32_t kNormalAlphaMask = 1u << 17;
  constexpr uint32_t kMetallicPresent = 1u << 18;
  constexpr uint32_t kMetallicShift = 24;

  // A render state's value with both "absent" encodings read as 0.
  inline uint32_t readState(uint32_t value) {
    return value == kAbsent ? 0u : value;
  }

  // The instance category bits of render state 42. Bits past the last category (bit 31 included) are dropped.
  inline uint32_t categoryBits(uint32_t rs42) {
    return readState(rs42) & ((1u << uint32_t(InstanceCategories::Count)) - 1u);
  }

  // The texture stage named at shift in render state 149, or kStageNone.
  inline uint32_t stage(uint32_t modifier, uint32_t shift) {
    return (modifier >> shift) & 0xFu;
  }

  // The perceptual roughness of a Blinn-Phong exponent: GGX alpha = sqrt(2 / (n + 2)), roughness = sqrt(alpha).
  // -1 (keep the default) when the state is absent or the exponent is negative or not finite.
  inline float glossToRoughness(uint32_t rs169) {
    const uint32_t bits = readState(rs169);
    if (bits == 0) {
      return -1.f;
    }
    float gloss;
    std::memcpy(&gloss, &bits, sizeof(gloss));
    if (!std::isfinite(gloss) || gloss < 0.f) {
      return -1.f;
    }
    return std::sqrt(std::sqrt(2.f / (gloss + 2.f)));
  }

  // The metallic constant of render state 149: bits 24-31 over 255 with bit 18, else 0.
  inline float metallic(uint32_t modifier) {
    return (modifier & kMetallicPresent) ? float((modifier >> kMetallicShift) & 0xFFu) / 255.f : 0.f;
  }

  // The glow tint of render state 177 as a scale on the glow map: its brightest channel. The tint's hue is not carried
  // (documentation/LegacyMaterialProtocol.md). 1 when the state is absent.
  inline float glowTintScale(uint32_t rs177) {
    const uint32_t color = readState(rs177);
    if (color == 0) {
      return 1.f;
    }
    const uint32_t peak = std::max({ (color >> 16) & 0xFFu, (color >> 8) & 0xFFu, color & 0xFFu });
    return float(peak) / 255.f;
  }

  // D3D9 formats whose alpha channel can hold a gloss map. 1-bit and 2-bit alpha count as none.
  inline bool d3d9FormatHasGlossAlpha(uint32_t d3dFormat) {
    // D3DFORMAT values from d3d9types.h, as numbers so this header needs no D3D9 headers.
    constexpr uint32_t kA8R8G8B8 = 21, kA4R4G4B4 = 26, kA8 = 28, kA8R3G3B2 = 29, kA8B8G8R8 = 32,
                       kA16B16G16R16 = 36, kA8L8 = 51, kA4L4 = 52, kA16B16G16R16F = 113, kA32B32G32R32F = 116;
    constexpr uint32_t kDXT2 = 0x32545844u, kDXT3 = 0x33545844u, kDXT4 = 0x34545844u, kDXT5 = 0x35545844u;
    switch (d3dFormat) {
    case kA8R8G8B8: case kA4R4G4B4: case kA8: case kA8R3G3B2: case kA8B8G8R8: case kA16B16G16R16:
    case kA8L8: case kA4L4: case kA16B16G16R16F: case kA32B32G32R32F:
    case kDXT2: case kDXT3: case kDXT4: case kDXT5:
      return true;
    default:
      return false;
    }
  }

  // The textures the frontend found at the stages render state 149 names. normalAlphaInRed is a view of the normal
  // map whose red channel reads its alpha, set only when the normal map's format has a gloss alpha.
  struct Textures {
    TextureRef normal;
    TextureRef normalAlphaInRed;
    TextureRef glow;
    TextureRef height;
  };

  struct Settings {
    int normalAlphaMode = 0;
    float glossRoughnessMin = 0.f;
    float glowEmissiveIntensity = 1.f;
    float heightDisplaceIn = 0.05f;
  };

  // Writes the protocol's material onto a draw's legacy material. The normal, roughness and height maps and the
  // roughness and metallic constants come from the protocol alone; the glow map replaces the emissive map only when
  // the protocol names one, so rtx.glowTextures still apply to draws without.
  inline void apply(uint32_t modifier, uint32_t rs169, uint32_t rs177, const Textures& textures, const Settings& settings,
                    LegacyMaterialData& material) {
    material.normalTexture = textures.normal;
    material.roughnessTexture = TextureRef();
    material.roughnessEncoding = 0;
    material.specularMetalStrength = 0.f;
    material.roughnessConstant = glossToRoughness(rs169);
    material.metallicConstant = metallic(modifier);

    // Gloss in the normal map's alpha: the alpha-in-red view as a smoothness map, roughness = max(1 - a, floor). The
    // floor is the material's roughness constant (SceneManager, ROUGHNESS_FROM_SMOOTHNESS). Mode 0 (specular mask)
    // has no smoothness encoding, so the alpha is ignored and the glossiness constant stands.
    if (textures.normal.isValid() && (modifier & kNormalAlphaMask) && settings.normalAlphaMode == 1 &&
        textures.normalAlphaInRed.isValid()) {
      material.roughnessTexture = textures.normalAlphaInRed;
      material.roughnessEncoding = static_cast<uint8_t>(HostTextureEncoding::SmoothnessInRed);
      material.roughnessConstant = std::clamp(settings.glossRoughnessMin, 0.f, 1.f);
    }

    if (textures.glow.isValid() && settings.glowEmissiveIntensity > 0.f) {
      material.emissiveTexture = textures.glow;
      material.emissiveIntensity = settings.glowEmissiveIntensity * glowTintScale(rs177);
      material.hasShaderEmission = false;
    }

    material.heightTexture = TextureRef();
    material.displaceIn = 0.f;
    if (textures.height.isValid() && settings.heightDisplaceIn > 0.f) {
      material.heightTexture = textures.height;
      material.displaceIn = settings.heightDisplaceIn;
    }
  }

} // namespace legacy_material_protocol
} // namespace dxvk
