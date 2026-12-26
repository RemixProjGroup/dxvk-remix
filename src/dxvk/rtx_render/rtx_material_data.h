/*
* Copyright (c) 2021-2026, NVIDIA CORPORATION. All rights reserved.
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

#include <algorithm>
#include <bitset>
#include <cmath>
#include <string_view>

#include "../../lssusd/mdl_helpers.h"

#include "../../lssusd/usd_include_begin.h"
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/tokens.h>
#include <pxr/usd/usd/prim.h>
#include "../../lssusd/usd_include_end.h"

// Note: These material ranges and defaults should be kept in sync with the MDL ranges to prevent mismatching between how data is clamped.

// clang-format off
#define LIST_TEXTURE_TRANSFORM_CONSTANTS(X) \
  X(TextureScrollRate,  texture_scroll_rate,  float,   -65504.f,         65504.f,         0.f) \
  X(TextureScrollAngle, texture_scroll_angle, float,   -65504.f,         65504.f,         0.f) \
  X(TextureScale,       texture_scale,        Vector2, Vector2(-65504.f), Vector2(65504.f), Vector2(1.f)) \
  X(TextureOffset,      texture_offset,       Vector2, Vector2(-65504.f), Vector2(65504.f), Vector2(0.f)) \
  X(TextureRotation,    texture_rotation,     float,   -65504.f,         65504.f,         0.f)

#define LIST_OPAQUE_MATERIAL_TEXTURES(X) \
  /*Parameter Name,                          USD Token String,                     Type,       UNUSED...   Default Value */ \
  X(AlbedoOpacityTexture,                    diffuse_texture,                      TextureRef, void, void, {}) \
  X(NormalTexture,                           normalmap_texture,                    TextureRef, void, void, {}) \
  X(TangentTexture,                          tangent_texture,                      TextureRef, void, void, {}) \
  X(HeightTexture,                           height_texture,                       TextureRef, void, void, {}) \
  X(RoughnessTexture,                        reflectionroughness_texture,          TextureRef, void, void, {}) \
  X(MetallicTexture,                         metallic_texture,                     TextureRef, void, void, {}) \
  X(EmissiveColorTexture,                    emissive_mask_texture,                TextureRef, void, void, {}) \
  X(SubsurfaceTransmittanceTexture,          subsurface_transmittance_texture,     TextureRef, void, void, {}) \
  X(SubsurfaceThicknessTexture,              subsurface_thickness_texture,         TextureRef, void, void, {}) \
  X(SubsurfaceSingleScatteringAlbedoTexture, subsurface_single_scattering_texture, TextureRef, void, void, {}) \
  X(SubsurfaceRadiusTexture,                 subsurface_radius_texture,            TextureRef, void, void, {}) \
  X(SecondaryTexture,                        secondary_texture,                    TextureRef, void, void, {}) \
  /* OpenPBR coat weight map: a channel of it (CoatWeightTextureChannel) multiplies the coat weight where the        */ \
  /* energy-conserving BSDF shades the material. An empty texture adds nothing to the hash.                           */ \
  X(CoatWeightTexture,                       clear_coat_weight_texture,            TextureRef, void, void, {}) \
  /* Specular occlusion map: its red channel (linear, [0, 1]) multiplies SpecularOcclusionConstant per pixel while   */ \
  /* rtx.specularOcclusion.enable is on. An empty texture adds nothing to the hash.                                  */ \
  X(SpecularOcclusionTexture,                specular_occlusion_texture,           TextureRef, void, void, {})


#define LIST_OPAQUE_MATERIAL_CONSTANTS(X) \
  /*Parameter Name,                   USD Token String,                       Type,           Min Value,                  Max Value,                 Default Value */ \
  X(AnisotropyConstant,               anisotropy,                             float,          0.f,                        1.f,                       0.f) \
  /* Note: Maximum clamped to float 16 max due to GPU encoding requirements. */ \
  X(EmissiveIntensity,                emissive_intensity,                     float,          0.f,                        65504.0f,                  40.f) \
  X(AlbedoConstant,                   diffuse_color_constant,                 Vector3,        Vector3(0.f),               Vector3(1.f),              Vector3(0.2f, 0.2f, 0.2f)) \
  X(OpacityConstant,                  opacity_constant,                       float,          0.f,                        1.f,                       1.f) \
  X(RoughnessConstant,                reflection_roughness_constant,          float,          0.f,                        1.f,                       .5f) \
  X(MetallicConstant,                 metallic_constant,                      float,          0.f,                        1.f,                       0.f) \
  X(EmissiveColorConstant,            emissive_color_constant,                Vector3,        Vector3(0.f),               Vector3(1.f),              Vector3(1.0f, 0.1f, 0.1f)) \
  X(EnableEmission,                   enable_emission,                        bool,           false,                      true,                      false) \
  /* Animates only the emissive texture with the sprite sheet; the other textures keep the whole UV range. */ \
  X(EnableEmissionAnimatedOnly,       enable_emission_animated_only,          bool,           false,                      true,                      false) \
  X(SkyLitParticle,                   sky_lit_particle,                       bool,           false,                      true,                      false) \
  X(SpriteSheetRows,                  sprite_sheet_rows,                      uint8_t,        0,                          255,                       0) \
  X(SpriteSheetCols,                  sprite_sheet_cols,                      uint8_t,        0,                          255,                       0) \
  X(SpriteSheetFPS,                   sprite_sheet_fps,                       uint8_t,        0,                          255,                       0) \
  X(EnableThinFilm,                   enable_thin_film,                       bool,           false,                      true,                      false) \
  X(AlphaIsThinFilmThickness,         thin_film_thickness_from_albedo_alpha,  bool,           false,                      true,                      false) \
  /* Note: Thickness cannot be 0 so should be kept above this minimum small value (though in practice it'll likely be   */ \
  /* quantized to 0 with values this small anyways, but it's good to be careful about it for potential future changes). */ \
  /* Note: Max thickness constant be less than the float 16 max due to float 16 usage on the GPU.                       */ \
  X(ThinFilmThicknessConstant,        thin_film_thickness_constant,           float,          .001f,                      OPAQUE_SURFACE_MATERIAL_THIN_FILM_MAX_THICKNESS, 200.f) \
  X(UseLegacyAlphaState,              use_legacy_alpha_state,                 bool,           false,                      true,                      true) \
  X(BlendEnabled,                     blend_enabled,                          bool,           false,                      true,                      false) \
  X(BlendType,                        blend_type,                             BlendType,      BlendType::kMinValue,       BlendType::kMaxValue,      BlendType::kAlpha) \
  X(InvertedBlend,                    inverted_blend,                         bool,           false,                      true,                      false) \
  X(AlphaTestType,                    alpha_test_type,                        AlphaTestType,  AlphaTestType::kMinValue,   AlphaTestType::kMaxValue,  AlphaTestType::kAlways) \
  X(AlphaTestReferenceValue,          alpha_test_reference_value,             uint8_t,        0,                          255,                       0) \
  /* Note: Maximum clamped to float 16 max due to GPU encoding requirements. */ \
  X(DisplaceIn,                       displace_in,                            float,          0.f,                        65504.0f,                  0.05f) \
  X(DisplaceOut,                      displace_out,                           float,          0.f,                        65504.0f,                  0.0f) \
  X(SubsurfaceTransmittanceColor,     subsurface_transmittance_color,         Vector3,        Vector3(0.f),               Vector3(1.f),              Vector3(0.5f, 0.5f, 0.5f)) \
  X(SubsurfaceMeasurementDistance,    subsurface_measurement_distance,        float,          0.f,                        65504.0f,                  0.f) \
  X(SubsurfaceSingleScatteringAlbedo, subsurface_single_scattering_albedo,    Vector3,        Vector3(0.f),               Vector3(1.f),              Vector3(0.5f, 0.5f, 0.5f)) \
  X(SubsurfaceVolumetricAnisotropy,   subsurface_volumetric_anisotropy,       float,          -1.f,                       1.f,                       0.f) \
  X(SubsurfaceDiffusionProfile,       subsurface_diffusion_profile,           bool,           false,                      true,                      false) \
  X(SubsurfaceRadius,                 subsurface_radius,                      Vector3,        Vector3(0.f),               Vector3(65504.f),          Vector3(0.5f, 0.5f, 0.5f)) \
  X(SubsurfaceRadiusScale,            subsurface_radius_scale,                float,          0.f,                        65504.0f,                  1.f) \
  X(SubsurfaceMaxSampleRadius,        subsurface_max_sample_radius,           float,          0.f,                        65504.0f,                  16.f) \
  /* Sampler State */ \
  X(FilterMode,                       filter_mode,                            uint8_t,        lss::Mdl::Filter::Nearest,  lss::Mdl::Filter::Linear,  lss::Mdl::Filter::Linear)  \
  X(WrapModeU,                        wrap_mode_u,                            uint8_t,        lss::Mdl::WrapMode::Clamp,  lss::Mdl::WrapMode::Clip,  lss::Mdl::WrapMode::Repeat) \
  X(WrapModeV,                        wrap_mode_v,                            uint8_t,        lss::Mdl::WrapMode::Clamp,  lss::Mdl::WrapMode::Clip,  lss::Mdl::WrapMode::Repeat) \
  X(EnableDLSSControlMask,            enable_dlss_control_mask,               bool,           false,                      true,                       true) \
  X(DLSSControlMaskIntensity,         dlss_control_mask_intensity,            float,          0.f,                        1.f,                        1.f) \
  X(DLSSControlMaskToneStrength,      dlss_control_mask_tone_strength,        float,          0.f,                        1.f,                        0.3f) \
  X(DLSSControlMaskStructuralStrength, dlss_control_mask_structural_strength, float,          0.f,                        1.f,                        0.7f) \
  /* Specular/gloss source maps (remixapi_MaterialInfoOpaqueSpecGlossEXT). RoughnessEncoding is a HostTextureEncoding       */ \
  /* used when the roughness texture carries none. SpecularMetalParams = (spec low, spec high, albedo luminance max).       */ \
  X(RoughnessEncoding,                roughness_encoding,                     uint8_t,        0,                          3,                          0) \
  X(SpecularMetalStrength,            specular_metal_strength,                float,          0.f,                        1.f,                        0.f) \
  X(SpecularMetalParams,              specular_metal_params,                  Vector3,        Vector3(0.f),               Vector3(1.f),               Vector3(0.35f, 0.65f, 1.f)) \
  X(SpecularMetalTint,                specular_metal_tint,                    Vector3,        Vector3(0.f),               Vector3(1.f),               Vector3(0.f)) \
  /* Gamma-space RGB multiplier on the sampled albedo texture (remixapi_MaterialInfoOpaqueAlbedoTintEXT). */ \
  X(AlbedoTint,                       albedo_tint,                            Vector3,        Vector3(0.f),               Vector3(16.f),              Vector3(1.f)) \
  LIST_TEXTURE_TRANSFORM_CONSTANTS(X) \
  /* Dielectric F0, linear RGB (remixapi_MaterialInfoDielectricSpecularEXT). 0 = the standard 0.04. */ \
  X(DielectricSpecular,               dielectric_specular,                    Vector3,        Vector3(0.f),               Vector3(1.f),               Vector3(0.f)) \
  /* The dielectric F0 lights highlights only (REMIXAPI_DIELECTRIC_SPECULAR_FLAG_DIRECT_ONLY). */ \
  X(DielectricSpecularDirectOnly,     dielectric_specular_direct_only,        bool,           false,                      true,                       false) \
  /* Specular occlusion (remixapi_MaterialInfoSpecularOcclusionEXT, rtx.specularOcclusion.enable): the share of open */ \
  /* directions above the surface (1 = none occluded) and how strongly it applies. 1 and 1 = no occlusion.            */ \
  X(SpecularOcclusionConstant,        specular_occlusion_constant,            float,          0.f,                        1.f,                        1.f) \
  X(SpecularOcclusionStrength,        specular_occlusion_strength,            float,          0.f,                        1.f,                        1.f) \
  /* OpenPBR inputs (rtx.opaqueMaterial.energyConservingBsdf.mode). BsdfModel 1 opts the material in to the           */ \
  /* energy-conserving BSDF. The others apply only where that BSDF shades the material: the dielectric F0 becomes    */ \
  /* specular_weight * specular_color * ((ior - 1) / (ior + 1))^2, and base_diffuse_roughness is the EON diffuse      */ \
  /* roughness (0 = Lambert). The defaults are the legacy look (F0 0.04).                                             */ \
  X(BsdfModel,                        bsdf_model,                             int,            0,                          1,                          0) \
  X(SpecularWeight,                   specular_weight,                        float,          0.f,                        1.f,                        1.f) \
  X(SpecularColor,                    specular_color,                         Vector3,        Vector3(0.f),               Vector3(1.f),               Vector3(1.f)) \
  X(SpecularIor,                      specular_ior,                           float,          1.f,                        3.f,                        1.5f) \
  X(DiffuseRoughness,                 base_diffuse_roughness,                 float,          0.f,                        1.f,                        0.f) \
  /* OpenPBR coat inputs, for a material with a clear coat (clear_coat_weight, remixapi_MaterialInfoOpaqueClearCoatEXT) */ \
  /* where the energy-conserving BSDF shades it: the coat's colour, IOR and darkening. The defaults (white, 1.5, 0)     */ \
  /* give the same coat as dev's clear coat struct alone, not OpenPBR's (1.6, 1). The legacy coat ignores them.          */ \
  X(CoatColor,                        clear_coat_color,                       Vector3,        Vector3(0.f),               Vector3(1.f),               Vector3(1.f)) \
  X(CoatIor,                          clear_coat_ior,                         float,          1.f,                        3.f,                        1.5f) \
  X(CoatDarkening,                    clear_coat_darkening,                   float,          0.f,                        1.f,                        0.f) \
  /* Coat weight sources (documentation/EnergyConservingBsdf.md, "Coat weight sources"), where the energy-conserving  */ \
  /* BSDF shades a coated material: the channel (0-3, R G B A) of CoatWeightTexture, and a ramp over the base         */ \
  /* perceptual roughness: the coat is full at and below the min, gone at and above the max, smooth in between.       */ \
  /* min >= max (the default 0, 0) is no ramp. The legacy coat ignores them.                                           */ \
  X(CoatWeightTextureChannel,         clear_coat_weight_texture_channel,      int,            0,                          3,                          0) \
  X(CoatRoughnessRampMin,             clear_coat_roughness_ramp_min,          float,          0.f,                        1.f,                        0.f) \
  X(CoatRoughnessRampMax,             clear_coat_roughness_ramp_max,          float,          0.f,                        1.f,                        0.f) \
  /* OpenPBR fuzz (documentation/EnergyConservingBsdf.md, "Fuzz"): a sheen layer of fibres over the coat and base, for */ \
  /* cloth, velvet and dust, where the energy-conserving BSDF shades the material. fuzz_weight 0 (the default) is no    */ \
  /* fuzz. fuzz_color is linear. The legacy BSDF ignores them.                                                            */ \
  X(FuzzWeight,                       fuzz_weight,                            float,          0.f,                        1.f,                        0.f) \
  X(FuzzColor,                        fuzz_color,                             Vector3,        Vector3(0.f),               Vector3(1.f),               Vector3(1.f)) \
  X(FuzzRoughness,                    fuzz_roughness,                         float,          0.f,                        1.f,                        0.5f) \
  /* The OpenPBR thin film's IOR (documentation/EnergyConservingBsdf.md, "Thin film"), for a material with a thin film  */ \
  /* where the energy-conserving BSDF shades it. The legacy thin film keeps its fixed IOR.                               */ \
  X(ThinFilmIor,                      thin_film_ior,                          float,          1.f,                        3.f,                        1.5f)

#define LIST_OPAQUE_MATERIAL_PARAMS(X)\
  LIST_OPAQUE_MATERIAL_TEXTURES(X) \
  LIST_OPAQUE_MATERIAL_CONSTANTS(X)


#define LIST_TRANSLUCENT_MATERIAL_TEXTURES(X) \
  /*Parameter Name,       USD Token String,       Type,       UNUSED...   Default Value */ \
  X(NormalTexture,        normalmap_texture,      TextureRef, void, void, {}) \
  X(TransmittanceTexture, transmittance_texture,  TextureRef, void, void, {}) \
  X(EmissiveColorTexture, emissive_mask_texture,  TextureRef, void, void, {})

#define LIST_TRANSLUCENT_MATERIAL_CONSTANTS(X) \
  /* Note: IoR values less than 1 are physically impossible for typical translucent materials. */ \
  /* Note: 3 chosen due to virtually no physical materials having an IoR greater to this, and because this */ \
  /* is currently the maximum IoR value the GPU supports encoding of as well.                              */ \
  /*Parameter Name,                   USD Token String,                   Type,     Min Value,                  Max Value,                 Default Value */ \
  X(RefractiveIndex,                  ior_constant,                       float,    1.f,                        3.f,                       1.3f) \
  X(TransmittanceColor,               transmittance_color,                Vector3,  Vector3(0.f),               Vector3(1.f),              Vector3(0.97f, 0.97f, 0.97f)) \
  X(TransmittanceMeasurementDistance, transmittance_measurement_distance, float,    .001f,                      65504.0f,                  1.f) \
  X(EnableEmission,                   enable_emission,                    bool,     false,                      true,                      false) \
  X(EnableEmissionAnimatedOnly,       enable_emission_animated_only,      bool,     false,                      true,                      false) \
  /* Note: Maximum clamped to float 16 max due to GPU encoding requirements. */ \
  X(EmissiveIntensity,                emissive_intensity,                 float,    0.f,                        65504.0f,                  40.f) \
  X(EmissiveColorConstant,            emissive_color_constant,            Vector3,  Vector3(0.f),               Vector3(1.f),              Vector3(1.0f, 0.1f, 0.1f)) \
  X(SpriteSheetRows,                  sprite_sheet_rows,                  uint8_t,  0,                          255,                       0) \
  X(SpriteSheetCols,                  sprite_sheet_cols,                  uint8_t,  0,                          255,                       0) \
  X(SpriteSheetFPS,                   sprite_sheet_fps,                   uint8_t,  0,                          255,                       0) \
  X(EnableThinWalled,                 thin_walled,                        bool,     false,                      true,                      false) \
  /* Note: 0.001 to be safe around the minimum of float16 values, as well as due to the fact that we cut off */ \
  /* 2 bits of the value in some cases.                                                                      */ \
  /* Note: Maximum clamped to float 16 max due to GPU encoding requirements. */ \
  X(ThinWallThickness,                thin_wall_thickness,                float,    .001f,                      65504.0f,                  .001f) \
  X(EnableDiffuseLayer,               use_diffuse_layer,                  bool,     false,                      true,                      false) \
  /* Sampler State */ \
  X(FilterMode,                       filter_mode,                        uint8_t,  lss::Mdl::Filter::Nearest,  lss::Mdl::Filter::Linear,  lss::Mdl::Filter::Linear)  \
  X(WrapModeU,                        wrap_mode_u,                        uint8_t,  lss::Mdl::WrapMode::Clamp,  lss::Mdl::WrapMode::Clip,  lss::Mdl::WrapMode::Repeat) \
  X(WrapModeV,                        wrap_mode_v,                        uint8_t,  lss::Mdl::WrapMode::Clamp,  lss::Mdl::WrapMode::Clip,  lss::Mdl::WrapMode::Repeat) \
  LIST_TEXTURE_TRANSFORM_CONSTANTS(X)

#define LIST_TRANSLUCENT_MATERIAL_PARAMS(X)\
  LIST_TRANSLUCENT_MATERIAL_TEXTURES(X) \
  LIST_TRANSLUCENT_MATERIAL_CONSTANTS(X)


#define LIST_PORTAL_MATERIAL_TEXTURES(X) \
  /*Parameter Name, USD Token String,       Type,       UNUSED...   Default Value */ \
  X(MaskTexture,    emissive_mask_texture,  TextureRef, void, void, {}) \
  X(MaskTexture2,   unused_in_usd_so_dont,  TextureRef, void, void, {})

#define LIST_PORTAL_MATERIAL_CONSTANTS(X) \
  /*Parameter Name,     USD Token String,   Type,     Min Value,                  Max Value,                 Default Value */ \
  X(RayPortalIndex,     portal_index,       uint8_t,  0,                          255,                       0) \
  X(SpriteSheetRows,    sprite_sheet_rows,  uint8_t,  0,                          255,                       0) \
  X(SpriteSheetCols,    sprite_sheet_cols,  uint8_t,  0,                          255,                       0) \
  X(SpriteSheetFPS,     sprite_sheet_fps,   uint8_t,  0,                          255,                       0) \
  X(RotationSpeed,      rotation_speed,     float,    0.f,                        65504.0f,                  0.f) \
  X(EnableEmission,     enable_emission,    bool,     false,                      true,                      false) \
  X(EmissiveIntensity,  emissive_intensity, float,    0.f,                        65504.0f,                  40.f) \
    /* Sampler State */ \
  X(FilterMode,         filter_mode,        uint8_t,  lss::Mdl::Filter::Nearest,  lss::Mdl::Filter::Linear,  lss::Mdl::Filter::Linear) \
  X(WrapModeU,          wrap_mode_u,        uint8_t,  lss::Mdl::WrapMode::Clamp,  lss::Mdl::WrapMode::Clip,  lss::Mdl::WrapMode::Repeat) \
  X(WrapModeV,          wrap_mode_v,        uint8_t,  lss::Mdl::WrapMode::Clamp,  lss::Mdl::WrapMode::Clip,  lss::Mdl::WrapMode::Repeat)


#define LIST_PORTAL_MATERIAL_PARAMS(X)\
  LIST_PORTAL_MATERIAL_TEXTURES(X) \
  LIST_PORTAL_MATERIAL_CONSTANTS(X)
// clang-format on

// Texture transform constants enter a material's hash only with a non-default value.
// The hash is the default API material key, so materials without a transform keep their keys.
constexpr bool isHashedOnlyWhenSet(std::string_view name) {
  return name == "TextureScrollRate" || name == "TextureScrollAngle" || name == "TextureScale" ||
         name == "TextureOffset" || name == "TextureRotation" ||
         name == "DielectricSpecular" || name == "DielectricSpecularDirectOnly" ||
         name == "SpecularOcclusionConstant" || name == "SpecularOcclusionStrength" ||
         name == "BsdfModel" || name == "SpecularWeight" || name == "SpecularColor" || name == "SpecularIor" ||
         name == "DiffuseRoughness" || name == "CoatColor" || name == "CoatIor" || name == "CoatDarkening" ||
         name == "CoatWeightTextureChannel" || name == "CoatRoughnessRampMin" || name == "CoatRoughnessRampMax" ||
         name == "FuzzWeight" || name == "FuzzColor" || name == "FuzzRoughness" || name == "ThinFilmIor";
}

#define WRITE_CTOR_ARGS(name, usd_attr, type, minVal, maxVal, defaultVal) \
      const type& name,

#define WRITE_CTOR_INIT(name, usd_attr, type, minVal, maxVal, defaultVal) \
      m_##name{name},

#define WRITE_CONSTANT_MEMBER_FUNC(name, usd_attr, type, minVal, maxVal, defaultVal) \
      type& get##name() { return m_##name; } \
      const type& get##name() const { return m_##name; } \
      void set##name(const type value) { m_##name = value; m_dirty.set(size_t(DirtyFlags::k_##name)); finishEdit(); } \
      static pxr::TfToken get##name##Token() { return pxr::TfToken("inputs:"#usd_attr); }

#define WRITE_TEXTURE_MEMBER_FUNC(name, usd_attr, type, minVal, maxVal, defaultVal) \
      type& get##name() { return m_##name; } \
      const type& get##name() const { return m_##name; } \
      void set##name(const type value) { m_##name = value; m_dirty.set(size_t(DirtyFlags::k_##name)); finishEdit(); } \
      static pxr::TfToken get##name##Token() { return pxr::TfToken("inputs:"#usd_attr); }

#define WRITE_CONSTANT_DESERIALIZER(name, usd_attr, type, minVal, maxVal, defaultVal) \
      if(shader.HasAttribute(get##name##Token())) { \
        static_assert(size_t(DirtyFlags::k_##name) < kMaxMaterialParams); \
        target.m_dirty.set(size_t(DirtyFlags::k_##name)); \
        pxr::VtValue val; \
        shader.GetAttribute(get##name##Token()).Get(&val); \
        if(!val.IsEmpty()) \
          target.m_##name = val.UncheckedGet<type>(); \
      }

#define WRITE_TEXTURE_DESERIALIZER(name, usd_attr, type, minVal, maxVal, defaultVal) \
      if(shader.HasAttribute(get##name##Token())) { \
        static_assert(size_t(DirtyFlags::k_##name) < kMaxMaterialParams); \
        target.m_dirty.set(size_t(DirtyFlags::k_##name)); \
        target.m_##name = TextureRef(getTexture(shader, get##name##Token())); \
      }

#define WRITE_PARAMETER_MERGE(name, usd_attr, type, minVal, maxVal, defaultVal) \
      if(!m_dirty.test(size_t(DirtyFlags::k_##name))) { \
        m_##name = input.m_##name; \
      }

#define WRITE_CONSTANT_RANGES(name, usd_attr, type, minVal, maxVal, defaultVal) \
      type Min##name = minVal; \
      type Max##name = maxVal;

#define WRITE_CONSTANT_SANITIZATION(name, usd_attr, type, minVal, maxVal, defaultVal) \
      m_##name = clamp(m_##name, ranges.Min##name, ranges.Max##name);

#define WRITE_TEXTURE_HASH(name, usd_attr, type, minVal, maxVal, defaultVal) \
      h += m_##name.getImageHash();

// Constants added after material keys were published fold in only when they differ from their default, so the keys of
// materials that do not use them stay the same (see rtx_asset_resolver.cpp).
#define WRITE_CONSTANT_HASH(name, usd_attr, type, minVal, maxVal, defaultVal) \
      if (!isHashedOnlyWhenSet(#name) || m_##name != defaultVal) { \
        h = XXH64(&m_##name, sizeof(m_##name), h); \
      }

#define WRITE_PARAMETER_MEMBERS(name, usd_attr, type, minVal, maxVal, defaultVal) \
      type m_##name = defaultVal;

// The most parameters one material type can have. Each one has a bit in the material's dirty set (m_dirty).
constexpr size_t kMaxMaterialParams = 128;

#define WRITE_DIRTY_FLAGS(name, usd_attr, type, minVal, maxVal, defaultVal) \
      k_##name,


#define REMIX_MATERIAL(name, X_CONSTANTS, X_TEXTURES, X_PARAMS, LAYERS)                              \
struct name##Data {                                                                                  \
  /* Instantiates a material with all parameters set to default values */                            \
  name##Data() = default;                                                                            \
  /* Instantiates a material, must explicitly set all parameters */                                  \
  name##Data(                                                                                        \
    X_PARAMS(WRITE_CTOR_ARGS)                                                                        \
    uint64_t dirtyFlags = 0                                                                          \
  )                                                                                                  \
    : X_PARAMS(WRITE_CTOR_INIT)                                                                      \
    m_dirty {dirtyFlags}                                                                             \
  {                                                                                                  \
    sanitizeData();                                                                                  \
    /* Note: Called after data is sanitized to have the hashed value reflect the adjusted values. */ \
    updateCachedHash();                                                                              \
  }                                                                                                  \
                                                                                                     \
  X_CONSTANTS(WRITE_CONSTANT_MEMBER_FUNC)                                                            \
  X_TEXTURES(WRITE_TEXTURE_MEMBER_FUNC)                                                              \
                                                                                                     \
  template<typename F>                                                                               \
  static name##Data deserialize(const F& getTexture, const pxr::UsdPrim& shader) {                   \
    name##Data target;                                                                               \
    X_CONSTANTS(WRITE_CONSTANT_DESERIALIZER)                                                         \
    X_TEXTURES(WRITE_TEXTURE_DESERIALIZER)                                                           \
    target.m_layers = LAYERS::deserialize(getTexture, shader);                                       \
    target.sanitizeData();                                                                           \
    /* Note: Called after data is sanitized to have the hashed value reflect the adjusted values. */ \
    target.updateCachedHash();                                                                       \
    return target;                                                                                   \
  }                                                                                                  \
                                                                                                     \
  void merge(const name##Data& input)  {                                                             \
    X_PARAMS(WRITE_PARAMETER_MERGE)                                                                  \
    if (!m_layers.isSet()) {                                                                         \
      m_layers = input.m_layers;                                                                     \
    }                                                                                                \
    updateCachedHash();                                                                              \
  }                                                                                                  \
                                                                                                     \
  /* Setters called between beginEdits and endEdits leave the range checks and the hash to endEdits. */\
  void beginEdits() {                                                                                \
    m_editing = true;                                                                                \
  }                                                                                                  \
                                                                                                     \
  void endEdits() {                                                                                  \
    m_editing = false;                                                                               \
    finishEdit();                                                                                    \
  }                                                                                                  \
                                                                                                     \
  const LAYERS& getLayers() const {                                                                  \
    return m_layers;                                                                                 \
  }                                                                                                  \
                                                                                                     \
  /* Gives the layers' textures to refreshes that keep the image hash. Other changes use setLayers. */ \
  LAYERS& getLayers() {                                                                              \
    return m_layers;                                                                                 \
  }                                                                                                  \
                                                                                                     \
  void setLayers(const LAYERS& layers) {                                                             \
    m_layers = layers;                                                                               \
    updateCachedHash();                                                                              \
  }                                                                                                  \
                                                                                                     \
  const XXH64_hash_t getHash() const {                                                               \
    return m_cachedHash;                                                                             \
  }                                                                                                  \
                                                                                                     \
  void setSamplerOverride(const Rc<DxvkSampler>& sampler) {                                          \
    m_samplerOverride = sampler;                                                                     \
  }                                                                                                  \
                                                                                                     \
  const Rc<DxvkSampler>& getSamplerOverride() const {                                                \
    return m_samplerOverride;                                                                        \
  }                                                                                                  \
                                                                                                     \
  void setIgnoreAlphaChannel(const bool ignoreAlphaChannel) {                                        \
    m_ignoreAlphaChannelOverride = ignoreAlphaChannel;                                               \
  }                                                                                                  \
                                                                                                     \
  const bool getIgnoreAlphaChannel() const {                                                         \
    return m_ignoreAlphaChannelOverride;                                                             \
  }                                                                                                  \
                                                                                                     \
private:                                                                                             \
                                                                                                     \
  struct Ranges {                                                                                    \
    X_CONSTANTS(WRITE_CONSTANT_RANGES)                                                               \
  };                                                                                                 \
                                                                                                     \
  void finishEdit() {                                                                                \
    if (!m_editing) {                                                                                \
      sanitizeData();                                                                                \
      updateCachedHash();                                                                            \
    }                                                                                                \
  }                                                                                                  \
                                                                                                     \
  /* Note: Ensures the data falls within the desired valid ranges in */                              \
  /*       case its source was malformed (e.g. manual USD editing).  */                              \
  void sanitizeData() {                                                                              \
    constexpr Ranges ranges = {};                                                                    \
    X_CONSTANTS(WRITE_CONSTANT_SANITIZATION)                                                         \
    /* This matches the behavior of materials in toolkit */                                          \
    if (m_dirty.test(size_t(DirtyFlags::k_EnableEmission))) {                                        \
      m_dirty.set(size_t(DirtyFlags::k_EmissiveIntensity));                                          \
    }                                                                                                \
  }                                                                                                  \
                                                                                                     \
  void updateCachedHash() {                                                                          \
    XXH64_hash_t h = 0;                                                                              \
    X_TEXTURES(WRITE_TEXTURE_HASH)                                                                   \
    X_CONSTANTS(WRITE_CONSTANT_HASH)                                                                 \
    if (m_layers.isSet()) {                                                                          \
      h = m_layers.hash(h);                                                                          \
    }                                                                                                \
    m_cachedHash = h;                                                                                \
  }                                                                                                  \
                                                                                                     \
  X_PARAMS(WRITE_PARAMETER_MEMBERS)                                                                  \
                                                                                                     \
  enum class DirtyFlags : uint64_t {                                                                 \
    X_PARAMS(WRITE_DIRTY_FLAGS)                                                                      \
  };                                                                                                 \
                                                                                                     \
  std::bitset<kMaxMaterialParams> m_dirty {};                                                        \
  LAYERS m_layers {};                                                                                \
  XXH64_hash_t m_cachedHash { 0 };                                                                   \
  Rc<DxvkSampler> m_samplerOverride = nullptr;                                                       \
  bool m_ignoreAlphaChannelOverride = false;                                                         \
  bool m_editing = false;                                                                            \
};

namespace dxvk {
  // Reads a scalar input of a USD shader into target, casting from any numeric type. An input that is not authored, or
  // that does not cast, leaves target unchanged.
  inline void readUsdInput(const pxr::UsdPrim& shader, const char* name, float& target) {
    pxr::VtValue value;
    if (shader.GetAttribute(pxr::TfToken(name)).Get(&value) && value.CanCast<float>()) {
      target = value.Cast<float>().UncheckedGet<float>();
    }
  }

  // Reads a three-component input of a USD shader (color3f, float3 or their double forms) into target.
  inline void readUsdInput(const pxr::UsdPrim& shader, const char* name, Vector3& target) {
    pxr::VtValue value;
    if (shader.GetAttribute(pxr::TfToken(name)).Get(&value) && value.CanCast<pxr::GfVec3f>()) {
      const pxr::GfVec3f v = value.Cast<pxr::GfVec3f>().UncheckedGet<pxr::GfVec3f>();
      target = Vector3(v[0], v[1], v[2]);
    }
  }

  // Reads a two-component input of a USD shader (float2, texCoord2f or their double and half forms) into target.
  inline void readUsdInput(const pxr::UsdPrim& shader, const char* name, Vector2& target) {
    pxr::VtValue value;
    if (shader.GetAttribute(pxr::TfToken(name)).Get(&value) && value.CanCast<pxr::GfVec2f>()) {
      const pxr::GfVec2f v = value.Cast<pxr::GfVec2f>().UncheckedGet<pxr::GfVec2f>();
      target = Vector2(v[0], v[1]);
    }
  }

  // Reads a channel input of a USD shader (int, or any other numeric type) into target. A negative value reads as 0;
  // the caller clamps the top of the range.
  inline void readUsdInput(const pxr::UsdPrim& shader, const char* name, uint32_t& target) {
    pxr::VtValue value;
    if (shader.GetAttribute(pxr::TfToken(name)).Get(&value) && value.CanCast<int>()) {
      target = uint32_t(std::max(value.Cast<int>().UncheckedGet<int>(), 0));
    }
  }

  // Reads a switch input of a USD shader (bool, or a number where non-zero is on) into target.
  inline void readUsdInput(const pxr::UsdPrim& shader, const char* name, bool& target) {
    pxr::VtValue value;
    if (shader.GetAttribute(pxr::TfToken(name)).Get(&value) && value.CanCast<bool>()) {
      target = value.Cast<bool>().UncheckedGet<bool>();
    }
  }

  // Layers of a material beyond its USD constants and textures, set by the Remix API or by USD inputs that only some
  // material types read. A material without them hashes as before. merge keeps a material's own layers and takes the
  // input's when it has none.
  struct NoMaterialLayers {
    template<typename F>
    static NoMaterialLayers deserialize(const F&, const pxr::UsdPrim&) {
      return {};
    }

    bool isSet() const {
      return false;
    }

    XXH64_hash_t hash(XXH64_hash_t h) const {
      return h;
    }
  };

  // The opaque material's layers: the detail normal and the masked layer read with the second texture coordinate set
  // (remixapi_MaterialInfoOpaqueDetailLayersEXT, documentation/SecondaryTexcoordLayers.md), and the clear coat and the
  // pearlescent tint (remixapi_MaterialInfoOpaqueClearCoatEXT, documentation/ClearCoatMaterial.md). All of them can also
  // come from USD inputs of an opaque shader, read by deserialize.
  struct OpaqueMaterialLayers {
    // Reads the layer inputs of a USD shader. An input the shader does not author keeps its default, so a shader with
    // none of them has no layers. The names are the Remix API fields in USD spelling (documentation/SecondaryTexcoordLayers.md,
    // "From USD"). getTexture is the material's texture loader, as for its other textures.
    template<typename F>
    static OpaqueMaterialLayers deserialize(const F& getTexture, const pxr::UsdPrim& shader) {
      OpaqueMaterialLayers layers;
      const auto readTexture = [&](const char* name, TextureRef& target) {
        const pxr::TfToken token(name);
        if (shader.HasAttribute(token)) {
          target = TextureRef(getTexture(shader, token));
        }
      };

      // remixapi_MaterialInfoOpaqueDetailLayersEXT
      readTexture("inputs:detail_normal_texture", layers.detailNormalTexture);
      readUsdInput(shader, "inputs:detail_normal_strength", layers.detailNormalStrength);
      readUsdInput(shader, "inputs:detail_normal_texcoord_scale", layers.detailNormalTexcoordScale);
      readTexture("inputs:layer_mask_texture", layers.layerMaskTexture);
      readUsdInput(shader, "inputs:layer_mask_channel", layers.layerMaskChannel);
      readUsdInput(shader, "inputs:layer_mask_strength", layers.layerMaskStrength);
      readUsdInput(shader, "inputs:layer_albedo", layers.layerAlbedo);
      readUsdInput(shader, "inputs:layer_roughness", layers.layerRoughness);
      readUsdInput(shader, "inputs:layer_metallic", layers.layerMetallic);
      readUsdInput(shader, "inputs:layer_texcoord_scale", layers.layerTexcoordScale);
      // As with the API struct: the detail normal needs its texture, and a (0, 0) scale reads as (1, 1).
      if (!layers.detailNormalTexture.isValid()) {
        layers.detailNormalStrength = 0.f;
      }
      const auto toScale = [](const Vector2& scale) {
        return (scale.x == 0.f && scale.y == 0.f) ? Vector2(1.f) : scale;
      };
      layers.detailNormalTexcoordScale = toScale(layers.detailNormalTexcoordScale);
      layers.layerTexcoordScale = toScale(layers.layerTexcoordScale);

      // remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT: one switch per flag.
      bool detailNormalVertexWeight = false;
      bool layerMaskVertexThreshold = false;
      readUsdInput(shader, "inputs:detail_normal_vertex_weight", detailNormalVertexWeight);
      readUsdInput(shader, "inputs:layer_mask_vertex_threshold", layerMaskVertexThreshold);
      layers.vertexWeightFlags = (detailNormalVertexWeight ? kVertexWeightDetailNormal : 0u) |
                                 (layerMaskVertexThreshold ? kVertexWeightLayerMaskThreshold : 0u);
      readUsdInput(shader, "inputs:detail_normal_vertex_weight_channel", layers.detailNormalWeightChannel);
      readUsdInput(shader, "inputs:layer_mask_vertex_threshold_channel", layers.layerMaskWeightChannel);
      readUsdInput(shader, "inputs:layer_mask_edge_width", layers.layerMaskEdgeWidth);

      // remixapi_MaterialInfoOpaqueClearCoatEXT
      readUsdInput(shader, "inputs:clear_coat_weight", layers.clearCoatWeight);
      readUsdInput(shader, "inputs:clear_coat_roughness", layers.clearCoatRoughness);
      readUsdInput(shader, "inputs:pearlescent_color", layers.pearlescentColor);
      readUsdInput(shader, "inputs:pearlescent_weight", layers.pearlescentWeight);
      readUsdInput(shader, "inputs:pearlescent_exponent", layers.pearlescentExponent);
      layers.sanitize();
      return layers;
    }

    TextureRef detailNormalTexture;
    float detailNormalStrength = 0.f;
    Vector2 detailNormalTexcoordScale = Vector2(1.f);

    TextureRef layerMaskTexture;
    // 0: red, 1: green, 2: blue, 3: alpha.
    uint32_t layerMaskChannel = 0;
    float layerMaskStrength = 0.f;
    // Gamma-encoded.
    Vector3 layerAlbedo = Vector3(0.f);
    float layerRoughness = 0.5f;
    float layerMetallic = 0.f;
    Vector2 layerTexcoordScale = Vector2(1.f);

    float clearCoatWeight = 0.f;
    // Perceptual.
    float clearCoatRoughness = 0.05f;
    // Gamma-encoded.
    Vector3 pearlescentColor = Vector3(0.f);
    float pearlescentWeight = 0.f;
    float pearlescentExponent = 3.f;

    // The vertex colour weights of the detail layers (remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT).
    static constexpr uint32_t kVertexWeightDetailNormal = 1 << 0;
    static constexpr uint32_t kVertexWeightLayerMaskThreshold = 1 << 1;
    uint32_t vertexWeightFlags = 0;
    // 0: red, 1: green, 2: blue, 3: alpha.
    uint32_t detailNormalWeightChannel = 0;
    uint32_t layerMaskWeightChannel = 0;
    // The width of the layer mask's fade around the threshold, 0..1. 0 is a hard step.
    float layerMaskEdgeWidth = 0.f;

    bool hasDetailNormal() const {
      return detailNormalStrength > 0.f;
    }

    bool hasMaskedLayer() const {
      return layerMaskStrength > 0.f;
    }

    bool hasDetailNormalVertexWeight() const {
      return hasDetailNormal() && (vertexWeightFlags & kVertexWeightDetailNormal);
    }

    bool hasLayerMaskVertexThreshold() const {
      return hasMaskedLayer() && (vertexWeightFlags & kVertexWeightLayerMaskThreshold);
    }

    bool hasClearCoat() const {
      return clearCoatWeight > 0.f;
    }

    bool hasPearlescent() const {
      return pearlescentWeight > 0.f;
    }

    bool isSet() const {
      return hasDetailNormal() || hasMaskedLayer() || hasClearCoat() || hasPearlescent();
    }

    // Clamps the values to the ranges the GPU encoding holds.
    // A non-finite value becomes 0.
    void sanitize() {
      const auto unit = [](float v) {
        return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f;
      };
      const auto scale = [](float v) {
        return std::isfinite(v) ? std::clamp(v, -65504.f, 65504.f) : 0.f;
      };
      detailNormalStrength = unit(detailNormalStrength);
      detailNormalTexcoordScale = Vector2(scale(detailNormalTexcoordScale.x), scale(detailNormalTexcoordScale.y));
      layerMaskChannel = std::min(layerMaskChannel, 3u);
      layerMaskStrength = unit(layerMaskStrength);
      layerAlbedo = Vector3(unit(layerAlbedo.x), unit(layerAlbedo.y), unit(layerAlbedo.z));
      layerRoughness = unit(layerRoughness);
      layerMetallic = unit(layerMetallic);
      layerTexcoordScale = Vector2(scale(layerTexcoordScale.x), scale(layerTexcoordScale.y));
      clearCoatWeight = unit(clearCoatWeight);
      clearCoatRoughness = unit(clearCoatRoughness);
      pearlescentColor = Vector3(unit(pearlescentColor.x), unit(pearlescentColor.y), unit(pearlescentColor.z));
      pearlescentWeight = unit(pearlescentWeight);
      pearlescentExponent = std::isfinite(pearlescentExponent) ? std::clamp(pearlescentExponent, 0.1f, 32.f) : 3.f;
      vertexWeightFlags &= kVertexWeightDetailNormal | kVertexWeightLayerMaskThreshold;
      detailNormalWeightChannel = std::min(detailNormalWeightChannel, 3u);
      layerMaskWeightChannel = std::min(layerMaskWeightChannel, 3u);
      layerMaskEdgeWidth = unit(layerMaskEdgeWidth);
    }

    XXH64_hash_t hash(XXH64_hash_t h) const {
      struct HashStruct {
        float detailNormalStrength;
        Vector2 detailNormalTexcoordScale;
        uint32_t layerMaskChannel;
        float layerMaskStrength;
        Vector3 layerAlbedo;
        float layerRoughness;
        float layerMetallic;
        Vector2 layerTexcoordScale;
        float clearCoatWeight;
        float clearCoatRoughness;
        Vector3 pearlescentColor;
        float pearlescentWeight;
        float pearlescentExponent;
      };
      const HashStruct hashData {
        detailNormalStrength, detailNormalTexcoordScale, layerMaskChannel, layerMaskStrength,
        layerAlbedo, layerRoughness, layerMetallic, layerTexcoordScale,
        clearCoatWeight, clearCoatRoughness, pearlescentColor, pearlescentWeight, pearlescentExponent
      };
      h = XXH64(&hashData, sizeof(hashData), h);

      // A material without vertex weights hashes only the values above.
      if (vertexWeightFlags) {
        struct WeightHashStruct {
          uint32_t vertexWeightFlags;
          uint32_t detailNormalWeightChannel;
          uint32_t layerMaskWeightChannel;
          float layerMaskEdgeWidth;
        };
        const WeightHashStruct weightHashData { vertexWeightFlags, detailNormalWeightChannel, layerMaskWeightChannel, layerMaskEdgeWidth };
        h = XXH64(&weightHashData, sizeof(weightHashData), h);
      }

      h += detailNormalTexture.getImageHash();
      h += layerMaskTexture.getImageHash() * 3;
      return h;
    }
  };

  REMIX_MATERIAL(OpaqueMaterial, LIST_OPAQUE_MATERIAL_CONSTANTS, LIST_OPAQUE_MATERIAL_TEXTURES, LIST_OPAQUE_MATERIAL_PARAMS, OpaqueMaterialLayers)
  REMIX_MATERIAL(TranslucentMaterial, LIST_TRANSLUCENT_MATERIAL_CONSTANTS, LIST_TRANSLUCENT_MATERIAL_TEXTURES, LIST_TRANSLUCENT_MATERIAL_PARAMS, NoMaterialLayers)
  REMIX_MATERIAL(RayPortalMaterial, LIST_PORTAL_MATERIAL_CONSTANTS, LIST_PORTAL_MATERIAL_TEXTURES, LIST_PORTAL_MATERIAL_PARAMS, NoMaterialLayers)
}

#undef LIST_TEXTURE_TRANSFORM_CONSTANTS
#undef LIST_OPAQUE_MATERIAL_TEXTURES
#undef LIST_OPAQUE_MATERIAL_CONSTANTS
#undef LIST_OPAQUE_MATERIAL_PARAMS
#undef LIST_TRANSLUCENT_MATERIAL_TEXTURES
#undef LIST_TRANSLUCENT_MATERIAL_CONSTANTS
#undef LIST_TRANSLUCENT_MATERIAL_PARAMS
#undef LIST_PORTAL_MATERIAL_TEXTURES
#undef LIST_PORTAL_MATERIAL_CONSTANTS
#undef LIST_PORTAL_MATERIAL_PARAMS

#undef WRITE_CTOR_ARGS
#undef WRITE_CTOR_INIT
#undef WRITE_MEMBER_FUNC
#undef WRITE_CONSTANT_DESERIALIZER
#undef WRITE_TEXTURE_DESERIALIZER
#undef WRITE_PARAMETER_MERGE
#undef WRITE_CONSTANT_RANGES
#undef WRITE_CONSTANT_SANITIZATION
#undef WRITE_TEXTURE_HASH
#undef WRITE_CONSTANT_HASH
#undef WRITE_PARAMETER_MEMBERS
#undef WRITE_DIRTY_FLAGS

#undef REMIX_MATERIAL
