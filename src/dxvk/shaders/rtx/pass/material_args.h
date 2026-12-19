/*
* Copyright (c) 2021-2023, NVIDIA CORPORATION. All rights reserved.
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
#pragma once

// Note:
// Modifiers - Options which modify incoming material parameterizations (applied on top of existing assets).
// Overrides - Options which directly override material information globally.
// These would be split into their own structs, but to minimize how much padding is needed they are combined for the time being.

struct OpaqueMaterialArgs {
  float albedoScale = 1.f;
  float albedoBias = 0.f;
  float roughnessScale = 1.f;
  float roughnessBias = 0.f;
  float metallicScale = 1.f;
  float metallicBias = 0.f;
  float normalIntensity = 1.f;
  float layeredWaterNormalMotionX = 0.f;
  float layeredWaterNormalMotionY = 0.f;
  float layeredWaterNormalMotionScale = 1.f;
  float layeredWaterNormalLodBias = 0.f;
  uint layeredWaterNormalEnable = 0;
  uint enableThinFilmOverride = 0;
  // Note: This thickness value is normalized on 0-1, predivided by the thinFilmMaxThickness on the CPU.
  float thinFilmNormalizedThicknessOverride = 0.0;
  // NV-DXVK start: Legacy Fresnel controls reuse the existing constant-buffer padding.
  float legacySpecularLevel = 1.f;
  float legacyFresnelGrazing = 1.f;
  // NV-DXVK end
  uint grazingFollowsBaseReflectivity = 0;
  // 0: specular occlusion off. Else the estimator (SPECULAR_OCCLUSION_ESTIMATOR_*, shared_constants.h).
  uint specularOcclusionMode = 0;
  float specularOcclusionStrength = 1.f;
  // ENERGY_CONSERVING_BSDF_MODE_* (shared_constants.h).
  uint energyConservingBsdfMode = 0;
  // The energy-conserving BSDF's diffuse roughness as a fraction of the perceptual specular roughness.
  float energyConservingBsdfDiffuseRoughnessScale = 0.f;
  // rtx.hexTiling: the cells per repeat of the texture (0 turns the effect off), and the packed HEX_TILING_SETTINGS_*
  // (hex_tiling.h).
  float hexTilingCellsPerUnit = 0.f;
  uint hexTilingSettings = 0;
  // rtx.opaqueMaterial.energyConservingBsdf.enableSplitCoatPsr (documentation/EnergyConservingBsdf.md, "Split coat PSR").
  // Cleared on frames without the layers kernels, since only they write the split flag bits.
  uint enableSplitCoatPsr = 0;
  // Gloss band of the metal-from-specular texels (OPAQUE_SURFACE_MATERIAL_FLAG_METALLIC_FROM_SPECULAR): no metal at or
  // below the low value, full metal at or above the high value. Off when the high value is not above the low one.
  float specularMetalGlossLow = 0.f;
  float specularMetalGlossHigh = 0.f;
  uint pad0 = 0;
  uint pad1 = 0;
};

struct TranslucentMaterialArgs {
  float transmittanceColorScale = 1.f;
  float transmittanceColorBias = 0.f;
  float normalIntensity = 1.f;
  uint enableDiffuseLayerOverride = 0;
  vec2 animatedWaterPrimaryNormalMotion = vec2(0.f, 0.f);
  vec2 animatedWaterSecondaryNormalMotion = vec2(0.f, 0.f);
  float animatedWaterSecondaryNormalLodBias = 0.f;
  uint animatedWaterEnable = 0;
  // UV scale of the secondary animated-water sample relative to the primary one.
  float animatedWaterSecondaryNormalScale = 1.f;
  uint pad1 = 0;
};

#ifdef __cplusplus
// We're packing these into a constant buffer (see: raytrace_args.h), so need to remain aligned
static_assert((sizeof(OpaqueMaterialArgs) & 15) == 0);
static_assert((sizeof(TranslucentMaterialArgs) & 15) == 0);

#include "../../../rtx_render/rtx_option.h"
#include "../util/util_macro.h"
#include <algorithm>
#include "../shaders/rtx/utility/shared_constants.h"
#include "rtx/utility/hex_tiling.h"

namespace dxvk {

struct SpecularOcclusionOptions {
  friend class ImGUI;

  RTX_OPTION_ARGS("rtx.specularOcclusion", bool, enable, false,
             "Specular occlusion: reduces the reflection of materials that declare an occlusion value "
             "(remixapi_MaterialInfoSpecularOcclusionEXT, or the USD inputs specular_occlusion_constant and "
             "specular_occlusion_strength), for the small relief a normal map stands for (gaps between wood chips, "
             "pores, cracks), which the path tracer cannot see. The reduction grows toward grazing view angles and "
             "on smoother surfaces, and multiplies the material's F0, so it applies to every path (lights, sampled "
             "reflections, RTXDI, ReSTIR GI, the denoiser guides). The occluded energy is lost.\n"
             "Turning it on also turns on rtx.opaqueMaterial.grazingFollowsBaseReflectivity, so the grazing "
             "reflectance drops with the F0.\n"
             "Materials without an occlusion value are unchanged. Off: the image is unchanged.",
             // Decides whether a material's extension entry carries the occlusion, so a change rebuilds every instance
             // (retained API instances are not re-read otherwise).
             args.flags = RtxOptionFlags::InvalidatesDrawcallTranslation);
  RTX_OPTION("rtx.specularOcclusion", float, strength, 1.f,
             "A global multiplier on every material's specular occlusion strength, 0 to 1.");
  RTX_OPTION("rtx.specularOcclusion", int, estimator, 0,
             "The specular occlusion estimator. 0: Cone-cone intersection (Oat and Sander 2007, Jimenez and others "
             "2016), strong at grazing angles. 1: Lagarde and de Rousiers 2014, close to the occlusion value itself "
             "on rough surfaces at every angle.");

public:
  // The shader's mode: 0 off, else the estimator plus one.
  static uint32_t shaderMode() {
    return enable() ? uint32_t(std::clamp(estimator(), 0, 1)) + 1u : 0u;
  }
};

enum class EnergyConservingBsdfMode : int {
  Legacy = 0,
  OptIn = 1,
  All = 2,
};

static_assert(static_cast<int>(EnergyConservingBsdfMode::Legacy) == ENERGY_CONSERVING_BSDF_MODE_LEGACY &&
              static_cast<int>(EnergyConservingBsdfMode::OptIn) == ENERGY_CONSERVING_BSDF_MODE_OPT_IN &&
              static_cast<int>(EnergyConservingBsdfMode::All) == ENERGY_CONSERVING_BSDF_MODE_ALL,
              "The mode values are the shader's ENERGY_CONSERVING_BSDF_MODE_* values.");

struct EnergyConservingBsdfOptions {
  friend class ImGUI;

  RTX_OPTION_ARGS("rtx.opaqueMaterial.energyConservingBsdf", EnergyConservingBsdfMode, mode, EnergyConservingBsdfMode::All,
             "Which opaque materials use the energy-conserving BSDF. 0: Legacy (none), 1: Opt-in materials only "
             "(materials with the USD input bsdf_model 1), 2: All opaque materials. A material's OpenPBR inputs "
             "(specular weight, colour and IOR, base diffuse roughness, coat, fuzz) apply only where this BSDF shades it.\n"
             "The energy-conserving BSDF adds back the light a rough specular lobe loses to multiple scattering "
             "between microfacets, so rough metals keep their brightness, and gives the diffuse lobe only the light "
             "the specular lobe does not reflect, so a material with a raised F0 no longer reflects more light than "
             "it receives. Lambert diffuse replaces the legacy rough diffuse term. Materials keep their parameters. "
             "Rough metals get brighter, glossy non-metals with a raised F0 get darker in the diffuse, standard "
             "materials change little.",
             // The mode decides which material entries carry the OpenPBR inputs, so a change rebuilds every instance
             // (retained API instances are not re-read otherwise).
             args.flags = RtxOptionFlags::InvalidatesDrawcallTranslation);
  RTX_OPTION("rtx.opaqueMaterial.energyConservingBsdf", float, diffuseRoughnessScale, 0.0f,
             "The diffuse roughness of the energy-conserving BSDF as a fraction of the material's perceptual specular "
             "roughness, 0 to 1. 0 is Lambert diffuse. Higher values flatten rough surfaces toward the light and "
             "brighten them at grazing angles (energy-preserving Oren-Nayar), closer to the legacy diffuse term's "
             "look on rough materials. Only used while rtx.opaqueMaterial.energyConservingBsdf.mode is not Legacy.");
  RTX_OPTION("rtx.opaqueMaterial.energyConservingBsdf", bool, enableSplitCoatPsr, false,
             "Gives reflection PSR to OpenPBR coats where only one of the two specular lobes is a mirror: a mirror "
             "coat over a rough or diffuse base (wet surfaces, clear lacquer), and a rough coat over a mirror base. The "
             "mirror lobe is followed as a PSR ray and the rest of the material is kept as a second surface, like the "
             "two sides of glass, and each frame one of the two is lit. Mirror reflections in such coats get the "
             "primary-surface quality of PSR mirrors, while the rest of the material accumulates more slowly in the "
             "denoiser. Pixels where the mirror lobe carries less than a quarter of the reflected light are not split. "
             "Needs rtx.enablePSRR and the PSR prepare pass (not with NRC). Off, these pixels take no PSR. "
             "Only used while rtx.opaqueMaterial.energyConservingBsdf.mode is not Legacy.");

public:
  static void fillShaderParams(OpaqueMaterialArgs& args) {
    args.enableSplitCoatPsr = enableSplitCoatPsr();
    args.energyConservingBsdfMode = static_cast<uint32_t>(mode());
    args.energyConservingBsdfDiffuseRoughnessScale = std::clamp(diffuseRoughnessScale(), 0.0f, 1.0f);
  }
};

struct HexTilingOptions {
  friend class ImGUI;

  RTX_OPTION("rtx.hexTiling", bool, enable, true,
             "Hides the visible repetition of the textures in rtx.hexTilingTextures (\"Hide Texture Repetition\" in the texture "
             "list of the Game Setup tab). Nothing changes until a texture is in that list, or a mod or plugin puts objects "
             "in the Hex Tiling category. Turn this off to compare.");
  RTX_OPTION("rtx.hexTiling", float, cellSize, 0.5f,
             "The size of the patches a texture is broken into, in repeats of the texture, 0.1 to 10. Smaller patches hide the "
             "repetition better but cut through large shapes in the texture. Larger ones keep big shapes whole and "
             "repeat more visibly.");
  RTX_OPTION("rtx.hexTiling", float, blendSharpness, 16.0f,
             "How quickly one patch fades into the next, 1 to 64. Low values give wide, soft borders where the texture looks "
             "washed out, high values give narrow borders that can show as lines.");
  RTX_OPTION("rtx.hexTiling", float, heightInfluence, 32.0f,
             "How strongly the height map decides which patch shows at a border, 0 to 63. The higher one wins, so stones and "
             "twigs at a border mostly stay whole instead of looking half see-through. 0 ignores the height map. It has "
             "no effect on materials without one.");
  RTX_OPTION("rtx.hexTiling", bool, enableRotation, false,
             "Also turns every patch by a random angle, which hides the repetition best. Use it only when the textures have "
             "no direction, such as gravel or dirt. Wood grain, ripples and painted-in shadows would point every way.");
  RTX_OPTION("rtx.hexTiling", bool, blendPrimarySurfaces, true,
             "Mixes the patches smoothly on what the camera sees directly and in mirrors, with up to two more reads of each "
             "texture near the patch borders. Off, one patch is picked at random per pixel and frame, which is slightly "
             "faster but leaves noise at the patch borders that the denoiser has to remove. Light bounces always pick "
             "one at random.");

public:
  static void fillShaderParams(OpaqueMaterialArgs& args) {
    args.hexTilingCellsPerUnit = enable() ? 1.0f / std::clamp(cellSize(), 0.1f, 10.0f) : 0.0f;
    args.hexTilingSettings =
      static_cast<uint32_t>(std::clamp(blendSharpness(), 1.0f, 64.0f) * HEX_TILING_SETTINGS_SHARPNESS_SCALE) |
      (static_cast<uint32_t>(std::clamp(heightInfluence(), 0.0f, 63.0f) * HEX_TILING_SETTINGS_HEIGHT_SCALE) << HEX_TILING_SETTINGS_HEIGHT_SHIFT) |
      (enableRotation() ? HEX_TILING_SETTINGS_ROTATION : 0u) |
      (blendPrimarySurfaces() ? HEX_TILING_SETTINGS_BLEND_PRIMARY : 0u);
  }
};

struct OpaqueMaterialOptions {
  friend class ImGUI;

  // Modifiers

  RTX_OPTION("rtx.opaqueMaterial", float, albedoScale, 1.0f, "A scale factor to apply to all albedo values in the opaque material. Should only be used for debugging or development.");
  RTX_OPTION("rtx.opaqueMaterial", float, albedoBias, 0.0f, "A bias factor to add to all albedo values in the opaque material. Should only be used for debugging or development.");
  RTX_OPTION("rtx.opaqueMaterial", float, roughnessScale, 1.0f, "A scale factor to apply to all roughness values in the opaque material. Should only be used for debugging or development.");
  RTX_OPTION("rtx.opaqueMaterial", float, roughnessBias, 0.0f, "A bias factor to add to all roughness values in the opaque material. Should only be used for debugging or development.");
  RTX_OPTION("rtx.opaqueMaterial", float, metallicScale, 1.0f, "A scale factor to apply to all metallic values in the opaque material. Should only be used for debugging or development.");
  RTX_OPTION("rtx.opaqueMaterial", float, metallicBias, 0.0f, "A bias factor to add to all metallic values in the opaque material. Should only be used for debugging or development.");
  RTX_OPTION("rtx.opaqueMaterial", float, normalIntensity, 1.0f, "An arbitrary strength scale factor to apply when decoding normals in the opaque material. Should only be used for debugging or development.");
  RTX_OPTION("rtx.opaqueMaterial", Vector2, layeredWaterNormalMotion, Vector2(-0.25f, -0.3f),
             "A vector describing the motion in the U and V axes across a texture to apply for layered water.\n"
             "Only takes effect when layered water normals are enabled (and an object is properly classified as animated water).");
  // Todo: This option is somewhat redundant and could be collapsed down into the water normal motion directly.
  RTX_OPTION("rtx.opaqueMaterial", float, layeredWaterNormalMotionScale, 9.0f,
             "A scale factor applied to the layered water normal motion vector.\n"
             "Only takes effect when layered water normals are enabled (and an object is properly classified as animated water).");
  RTX_OPTION("rtx.opaqueMaterial", float, layeredWaterNormalLodBias, 5.0f,
             "The LoD bias to use when sampling from the normal map on layered water for the second layer of detail.\n"
             "This value typically should be greater than 0 to allow for a more blurry mip to be selected as this allows for a low frequency variation of normals to be applied to the higher frequency variation from the typical normal map.\n"
             "Only takes effect when layered water normals are enabled (and an object is properly classified as animated water).");
  RTX_OPTION("rtx.opaqueMaterial", bool, layeredWaterNormalEnable, true,
             "A flag indicating if layered water normal should be enabled or disabled.\n"
             "Note that objects must be properly classified as animated water to be rendered with this mode.");

  // Overrides

  RTX_OPTION("rtx.opaqueMaterial", bool, ignoreAlphaChannelOverride, false, "A flag to ignore the alpha channel of the colormap on the opaque material. Should only be used for debugging or development.");
  RTX_OPTION("rtx.opaqueMaterial", bool, enableThinFilmOverride, false, "A flag to force the thin-film layer on the opaque material to be enabled. Should only be used for debugging or development.");
  RTX_OPTION("rtx.opaqueMaterial", float, thinFilmThicknessOverride, 0.0f,
             "The thin-film layer's thickness in nanometers for the opaque material when the thin-film override is enabled.\n"
             "Should be any value larger than 0, typically within the wavelength of light, but must be less than or equal to OPAQUE_SURFACE_MATERIAL_THIN_FILM_MAX_THICKNESS (" STRINGIFY(OPAQUE_SURFACE_MATERIAL_THIN_FILM_MAX_THICKNESS) " nm).\n"
             "Should only be used for debugging or development.");
  RTX_OPTION("rtx.opaqueMaterial", bool, grazingFollowsBaseReflectivity, false,
             "Scales the grazing-angle Fresnel reflectance of opaque materials by their base reflectivity (F0): 1 at the standard non-metal F0 of 0.04 and above, proportionally less below it, and none at an F0 of zero.\n"
             "Without it every non-metal reflects its surroundings fully at grazing angles whatever its F0, so a dark rough ground seen from standing height gets a grey sky sheen even when the content gives it almost no specular.\n"
             "Materials with an F0 of 0.04 or more, and metals with a bright base color, are unchanged. Near-black metals lose part of their grazing reflection.\n"
             "Also applies to the specular albedo given to the denoisers. Leave rtx.legacyMaterial.fresnelGrazing at 1 when this is on, as both multiply.");
  RTX_OPTION("rtx.opaqueMaterial", float, specularMetalGlossLow, 0.0f,
             "Spec/gloss materials whose metalness comes from the specular level of their map (remixapi_MaterialInfoOpaqueSpecGlossEXT): the gloss (map green, 0 to 1) at or below which a metal texel turns into a non-metal.\n"
             "Spec/gloss content often paints dirt, grime and wear on metal only into the gloss channel and keeps the specular level of the clean metal there. Rendered as rough metal with the clean metal's reflectance, such texels show as bright grey blotches that catch the sky instead of dull grime. "
             "Between this value and rtx.opaqueMaterial.specularMetalGlossHigh the texel blends from metal to a non-metal that keeps the texture's base colour and the standard non-metal F0 of 0.04.\n"
             "Off while specularMetalGlossHigh is not above this value. Also turns uniformly rough metals into non-metals, so keep the band below the gloss of the content's intended rough metals.");
  RTX_OPTION("rtx.opaqueMaterial", float, specularMetalGlossHigh, 0.0f,
             "The gloss (spec/gloss map green, 0 to 1) at or above which a metal-from-specular texel stays fully metal. See rtx.opaqueMaterial.specularMetalGlossLow. 0 turns the gloss band off.");

public:
  static void fillShaderParams(OpaqueMaterialArgs& args) {
    args.albedoScale = albedoScale();
    args.albedoBias = albedoBias();
    args.roughnessScale = roughnessScale();
    args.roughnessBias = roughnessBias();
    args.metallicScale = metallicScale();
    args.metallicBias = metallicBias();
    args.normalIntensity = normalIntensity();
    args.layeredWaterNormalMotionX = layeredWaterNormalMotion().x;
    args.layeredWaterNormalMotionY = layeredWaterNormalMotion().y;
    args.layeredWaterNormalMotionScale = layeredWaterNormalMotionScale();
    args.layeredWaterNormalLodBias = layeredWaterNormalLodBias();
    args.layeredWaterNormalEnable = layeredWaterNormalEnable();
    args.enableThinFilmOverride = enableThinFilmOverride();
    // Note: GPU expects the thin film thickness override to be normalized on the maximum range.
    args.thinFilmNormalizedThicknessOverride = std::clamp(thinFilmThicknessOverride() / OPAQUE_SURFACE_MATERIAL_THIN_FILM_MAX_THICKNESS, 0.0f, 1.0f);
    // Specular occlusion multiplies F0 and needs the grazing reflectance to follow it.
    args.specularOcclusionMode = SpecularOcclusionOptions::shaderMode();
    args.specularOcclusionStrength = std::clamp(SpecularOcclusionOptions::strength(), 0.f, 1.f);
    args.grazingFollowsBaseReflectivity = grazingFollowsBaseReflectivity() || args.specularOcclusionMode != 0;
    args.specularMetalGlossLow = std::clamp(specularMetalGlossLow(), 0.f, 1.f);
    args.specularMetalGlossHigh = std::clamp(specularMetalGlossHigh(), 0.f, 1.f);
    EnergyConservingBsdfOptions::fillShaderParams(args);
    HexTilingOptions::fillShaderParams(args);
  }
};

struct TranslucentMaterialOptions {
  friend class ImGUI;

  // Modifiers

  RTX_OPTION("rtx.translucentMaterial", float, transmittanceColorScale, 1.0f, "A scale factor to apply to all transmittance color values in the translucent material. Should only be used for debugging or development.");
  RTX_OPTION("rtx.translucentMaterial", float, transmittanceColorBias, 0.0f, "A bias factor to add to all transmittance color values in the opaque material. Should only be used for debugging or development.");
  RTX_OPTION("rtx.translucentMaterial", float, normalIntensity, 1.0f, "An arbitrary strength scale factor to apply when decoding normals in the translucent material. Should only be used for debugging or development.");
  RTX_OPTION("rtx.translucentMaterial", float, refractiveIndexScale, 1.0f, "A scale factor to apply to the index of refraction for all translucent materials. The scale is clamped to [0.0, 3.0]. Should only be used for look development.");

  // Animated Water
  RTX_OPTION("rtx.translucentMaterial", Vector2, animatedWaterPrimaryNormalMotion, Vector2(0.05f, 0.05f),
             "Velocity in UV space for the primary texture coordinate.\n"
             "This relies on Remix animation time, which will not respect any time warping performed by the game (so pause, slow mo, etc will not change animation speed).");
  RTX_OPTION("rtx.translucentMaterial", Vector2, animatedWaterSecondaryNormalMotion, Vector2(-0.03f, -0.06f),
             "Velocity in UV space for the secondary texture coordinate.\n"
             "This relies on Remix animation time, which will not respect any time warping performed by the game (so pause, slow mo, etc will not change animation speed).");
  RTX_OPTION("rtx.translucentMaterial", float, animatedWaterSecondaryNormalLodBias, 1.0f,
             "LoD bias to use when taking the second normal map sample.\n"
             "Values greater than 0 will cause the secondary normal map to be blurred, resulting in lower frequency waves.");
  RTX_OPTION("rtx.translucentMaterial", float, animatedWaterSecondaryNormalScale, 1.0f,
             "The UV scale of the second normal map sample of animated water relative to the first. 1 uses the same "
             "tiling for both. Below 1 the second sample is a broader wave layer, above 1 a finer one. Lets hosts whose "
             "water has several normal layers at different scales match them. Only applies to materials without sprite "
             "sheets.");
  RTX_OPTION("rtx.translucentMaterial", bool, animatedWaterEnable, true,
             "If enabled, draw calls in the AnimatedWater category and a translucent material will have their primary texcoordinates animated, and will also take a second sample from the normal map.\n"
             "Note that objects must be properly categorized as animated water to be rendered with this mode.");
  // Overrides

  RTX_OPTION("rtx.translucentMaterial", bool, enableDiffuseLayerOverride, false, "A flag to force the diffuse layer on the translucent material to be enabled. Should only be used for debugging or development.");

public:
  static void fillShaderParams(TranslucentMaterialArgs& args) {
    args.transmittanceColorScale = transmittanceColorScale();
    args.transmittanceColorBias = transmittanceColorBias();
    args.normalIntensity = normalIntensity();
    args.animatedWaterPrimaryNormalMotion = animatedWaterPrimaryNormalMotion();
    args.animatedWaterSecondaryNormalMotion = animatedWaterSecondaryNormalMotion();
    args.animatedWaterSecondaryNormalLodBias = animatedWaterSecondaryNormalLodBias();
    args.animatedWaterSecondaryNormalScale = std::clamp(animatedWaterSecondaryNormalScale(), 1.0f / 64.0f, 64.0f);
    args.animatedWaterEnable = animatedWaterEnable();
    args.enableDiffuseLayerOverride = enableDiffuseLayerOverride();
  }
};

} // namespace dxvk
#endif
