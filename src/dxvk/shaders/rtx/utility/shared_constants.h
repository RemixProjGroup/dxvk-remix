/*
* Copyright (c) 2022-2024, NVIDIA CORPORATION. All rights reserved.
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
#ifndef SHARED_CONSTANTS_H
#define SHARED_CONSTANTS_H

// contains constants shared between shader and host code

static const uint8_t surfaceMaterialTypeOpaque = uint8_t(0u);
static const uint8_t surfaceMaterialTypeTranslucent = uint8_t(1u);
static const uint8_t surfaceMaterialTypeRayPortal = uint8_t(2u);
static const uint8_t surfaceMaterialTypeMask = uint8_t(0x3u);

#define COMMON_MATERIAL_FLAG_TYPE_MASK surfaceMaterialTypeMask
#define COMMON_MATERIAL_FLAG_TYPE_OFFSET(X) (2 + X)

// NOTE: Each material memory structure contains a set of flags.  The first 2 bits in that flag identify the material type (opaque, etc).
//       We must ensure all other material flags are written to byte addresses after these first two bits.  Use the COMMON_MATERIAL_FLAG_TYPE_OFFSET(x) 
//       macro, and ensure there is enough storage in the flags to represent desired bits accordingly.

// maximum value for thin film thickness in nanometers
#define OPAQUE_SURFACE_MATERIAL_THIN_FILM_MAX_THICKNESS (1500.0f)

// 1 compiles the BSDF layer code (the clear coat) into a kernel. A kernel with a `layers` twin compiles it out
// (OPAQUE_MATERIAL_BSDF_LAYERS=0, its //!twin line) and its twin carries it. Every other kernel carries it.
// See docs/ShaderVariants.md, "Twins".
#ifndef OPAQUE_MATERIAL_BSDF_LAYERS
#define OPAQUE_MATERIAL_BSDF_LAYERS 1
#endif

// 1 compiles the albedo mixed from several textures (SURFACE_MATERIAL_EXTENSION_FLAG_SHADER_LAYERS) into a kernel. A kernel
// with a `paints` twin compiles it out (OPAQUE_MATERIAL_SHADER_LAYERS=0) and its twin carries it. Every other kernel that
// creates a material at a ray hit carries it. See docs/ShaderVariants.md, "Twins", and documentation/ShaderLayers.md.
#ifndef OPAQUE_MATERIAL_SHADER_LAYERS
#define OPAQUE_MATERIAL_SHADER_LAYERS 1
#endif

// 1 compiles the texture cutout test (documentation/OpacityCutout.md) into a kernel. A kernel can compile it out with 0.
#ifndef SURFACE_OPACITY_CUTOUT
#define SURFACE_OPACITY_CUTOUT 1
#endif

// 1 compiles the optional SCCR relief code of the G-buffer into a kernel: the shell march (rtx.displacement.shell.enable)
// and the wall projection (rtx.displacement.wallProjection). A kernel with a `relief` twin compiles it out
// (OPAQUE_MATERIAL_RELIEF_EXTRAS=0) and its twin carries it. Every other kernel with displacement carries it.
#ifndef OPAQUE_MATERIAL_RELIEF_EXTRAS
#define OPAQUE_MATERIAL_RELIEF_EXTRAS 1
#endif

// 1 compiles the particles and other unordered surfaces along indirect rays (rtx.enableUnorderedResolveInIndirectRays)
// into an indirect kernel. A kernel with an `unordered` twin compiles them out (INDIRECT_UNORDERED_RESOLVE=0) and its twin
// carries them. Every other kernel carries them.
#ifndef INDIRECT_UNORDERED_RESOLVE
#define INDIRECT_UNORDERED_RESOLVE 1
#endif

// The base reflectivity at and above which the grazing reflectance stays 1 when it follows the base reflectivity.
// The standard dielectric F0 is 0.04; 0.039 absorbs the 16-bit float rounding of the stored base reflectivity.
#define GRAZING_FOLLOWS_BASE_REFLECTIVITY_REFERENCE 0.039f
// Specular occlusion estimators (OpaqueMaterialArgs::specularOcclusionMode). 0 is off.
#define SPECULAR_OCCLUSION_ESTIMATOR_CONE 1
#define SPECULAR_OCCLUSION_ESTIMATOR_LAGARDE 2
// Energy-conserving opaque BSDF modes (OpaqueMaterialArgs::energyConservingBsdfMode).
#define ENERGY_CONSERVING_BSDF_MODE_LEGACY 0
#define ENERGY_CONSERVING_BSDF_MODE_OPT_IN 1
#define ENERGY_CONSERVING_BSDF_MODE_ALL 2
// The largest measurement distance of a thin-opaque material's Lambert transmission model, where the energy-conserving
// BSDF gives it thin-walled transmission. Above it the Hanrahan single-scattering model applies
// (documentation/FoliageSystem.md, "Thin-walled transmission").
#define THIN_WALLED_MAX_MEASUREMENT_DISTANCE 0.05f
// bits for flags field in OpaqueSurfaceMaterial
#define OPAQUE_SURFACE_MATERIAL_FLAG_USE_THIN_FILM_LAYER (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(0))
#define OPAQUE_SURFACE_MATERIAL_FLAG_ALPHA_IS_THIN_FILM_THICKNESS (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(1))
#define OPAQUE_SURFACE_MATERIAL_FLAG_IGNORE_ALPHA_CHANNEL (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(2))
#define OPAQUE_SURFACE_MATERIAL_FLAG_IS_RAYTRACED_RENDER_TARGET (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(3))
#define OPAQUE_SURFACE_MATERIAL_FLAG_HAS_DISPLACEMENT (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(4))
#define OPAQUE_SURFACE_MATERIAL_FLAG_IS_HAIR_CARD (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(5))
// Set when the albedo or emissive texture has an sRGB format, so the sampler already linearizes it and the
// shader skips its own gammaToLinear(). Constants stay gamma-encoded. See opaque_surface_material_interaction.slangh.
#define OPAQUE_SURFACE_MATERIAL_FLAG_ALBEDO_TEXTURE_IS_SRGB (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(6))
#define OPAQUE_SURFACE_MATERIAL_FLAG_EMISSIVE_TEXTURE_IS_SRGB (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(7))
// Marks a particle material whose sprites see open sky, such as precipitation after the shelter probe.
// The opacity lighting approximation adds a sky-ambient term for it, since the froxel grid has no skylight.
#define OPAQUE_SURFACE_MATERIAL_FLAG_SKY_LIT_PARTICLE (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(8))
// NV-DXVK start: Preserve legacy material provenance through material and G-buffer flags.
#define OPAQUE_SURFACE_MATERIAL_FLAG_USE_LEGACY_DEFAULTS (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(9))
#define OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_USE_LEGACY_DEFAULTS (1 << 2)
// NV-DXVK end
// NV-DXVK start: textures imported from a host keep the host's own encoding.
// The normal texture holds tangent-space X and Y as unsigned values with Z
// rebuilt, rather than Remix's octahedral encoding.
#define OPAQUE_SURFACE_MATERIAL_FLAG_NORMAL_TANGENT_XY (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(10))
// The roughness texture holds smoothness: roughness = 1 - sample, floored at
// the material's roughnessFloor.
#define OPAQUE_SURFACE_MATERIAL_FLAG_ROUGHNESS_FROM_SMOOTHNESS (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(11))
// With ROUGHNESS_FROM_SMOOTHNESS: smoothness is in green rather than red.
#define OPAQUE_SURFACE_MATERIAL_FLAG_SMOOTHNESS_IN_GREEN (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(12))
// With SMOOTHNESS_IN_GREEN: the roughness texture's red channel is a specular
// level (spec/gloss content) and drives a per-pixel metalness from the
// material's specularMetalParams/specularMetalTint. Last free flag bit.
#define OPAQUE_SURFACE_MATERIAL_FLAG_METALLIC_FROM_SPECULAR (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(13))
// NV-DXVK end


#define OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_HAS_HEIGHT_TEXTURE (1 << 0)
#define OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_USE_THIN_FILM_LAYER (1 << 1)
// The base reflectivity holds a material F0 that applies to light-source highlights only. Sampled reflections use at
// most the standard dielectric F0 (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_DIELECTRIC_SPECULAR_DIRECT_ONLY).
#define OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_DIRECT_ONLY_SPECULAR (1 << 3)
// The material is shaded by the energy-conserving BSDF with its OpenPBR inputs (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_OPEN_PBR):
// it opts in under ENERGY_CONSERVING_BSDF_MODE_OPT_IN, and its base diffuse roughness replaces the derived one.
// Set only in the layers kernels (OPAQUE_MATERIAL_BSDF_LAYERS).
#define OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_OPEN_PBR (1 << 4)
// The interaction has BSDF layers: a clear coat (OpaqueSurfaceMaterialInteraction::coatData0 and coatData1, weight in
// the low byte), an OpenPBR fuzz (fuzzData, weight in the low byte), an F82 metal tint or a thin-film IOR (metalTintData),
// or several. The legacy BSDF shades the coat as dev's
// clear coat (documentation/ClearCoatMaterial.md) and ignores the fuzz; the energy-conserving BSDF shades the OpenPBR
// coat and fuzz (documentation/EnergyConservingBsdf.md, "Coat", "Fuzz"). The G-buffer keeps only this bit, and its
// decode reads the layer words from the surface's material. Set only in the layers kernels.
#define OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_HAS_LAYERS (1 << 5)
// flags overlap with type field when in gbuffer, which occupies last 2 bits.
#define OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_MASK 0x3F
// With HAS_LAYERS: the coat lobe is integrated by a split PSR ray (GeometryFlags::splitPSRCoat), so this surface keeps
// the coat's attenuation of the base but not its lobe. Set on the interaction only, outside the G-buffer bits
// (FLAG_MASK), by Integrate Direct's read of a split pixel's secondary surface.
#define OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_COAT_LOBE_IN_PSR (1 << 6)


// Bits for the flags word of a surface material extension entry (SubsurfaceMaterial layout,
// OpaqueSurfaceMaterial::subsurfaceMaterialIndex). They take no opaque material flag bits.
// The entry carries an albedo tint (SubsurfaceMaterial::albedoTint, a gamma-space RGB multiplier on the albedo texture).
#define SURFACE_MATERIAL_EXTENSION_FLAG_ALBEDO_TINT (1 << 0)
// The entry exists only for the tint or the layers below, so subsurface reads treat it as absent.
#define SURFACE_MATERIAL_EXTENSION_FLAG_NO_SUBSURFACE (1 << 1)
// rtx.subsurface.transmittanceFollowsAlbedo: the diffusion-profile transmittance texture, or the thin-opaque
// single-scattering albedo texture, is the albedo texture. TINT multiplies it by albedoTint like the albedo.
// SRGB means its view is sRGB, so the shader skips gammaToLinear.
#define SURFACE_MATERIAL_EXTENSION_FLAG_TRANSMITTANCE_TINT (1 << 2)
#define SURFACE_MATERIAL_EXTENSION_FLAG_TRANSMITTANCE_SRGB (1 << 3)
// The entry carries a detail normal map read with the second texture coordinate set (SubsurfaceMaterial::detailNormal*).
// TANGENT_XY means it holds tangent-space X and Y, as OPAQUE_SURFACE_MATERIAL_FLAG_NORMAL_TANGENT_XY does for the base.
#define SURFACE_MATERIAL_EXTENSION_FLAG_DETAIL_NORMAL (1 << 4)
#define SURFACE_MATERIAL_EXTENSION_FLAG_DETAIL_NORMAL_TANGENT_XY (1 << 5)
// The entry carries a masked layer read with the second texture coordinate set (SubsurfaceMaterial::layer*).
// The two bits at SURFACE_MATERIAL_EXTENSION_LAYER_MASK_CHANNEL_SHIFT pick the mask texture's channel.
#define SURFACE_MATERIAL_EXTENSION_FLAG_MASKED_LAYER (1 << 6)
#define SURFACE_MATERIAL_EXTENSION_LAYER_MASK_CHANNEL_SHIFT 7
// The entry carries a clear coat (SubsurfaceMaterial::clearCoat) and a pearlescent tint (SubsurfaceMaterial::pearlescent*).
#define SURFACE_MATERIAL_EXTENSION_FLAG_CLEAR_COAT (1 << 9)
#define SURFACE_MATERIAL_EXTENSION_FLAG_GRAZING_TINT (1 << 10)
// The detail normal's strength is weighted by a vertex colour channel, and the masked layer's mask is thresholded by one
// (SubsurfaceMaterial::layerMaskEdgeWidth, SubsurfaceMaterial::vertexWeightChannels).
#define SURFACE_MATERIAL_EXTENSION_FLAG_DETAIL_NORMAL_VERTEX_WEIGHT (1 << 11)
#define SURFACE_MATERIAL_EXTENSION_FLAG_LAYER_MASK_VERTEX_THRESHOLD (1 << 12)
#define SURFACE_MATERIAL_EXTENSION_FLAGS_SECONDARY_TEXCOORD_LAYERS \
  (SURFACE_MATERIAL_EXTENSION_FLAG_DETAIL_NORMAL | SURFACE_MATERIAL_EXTENSION_FLAG_MASKED_LAYER)
// The entry has a BSDF entry ("entry B") at its index + 1. Bit 15 is free.
// See documentation/SurfaceMaterialExtension.md.
#define SURFACE_MATERIAL_EXTENSION_FLAG_BSDF_ENTRY (1 << 13)
// The entry's albedo is mixed from several textures at the hit (rtx.worldSpaceCapture.shaderLayers). The layer entries
// follow the entry and its BSDF entry (shader_layers_record.h, documentation/ShaderLayers.md).
#define SURFACE_MATERIAL_EXTENSION_FLAG_SHADER_LAYERS (1 << 14)

// Bits for word 0 of a BSDF entry. Bits 6 and 7 are reserved for the energy-conserving BSDF's inputs.
// The entry carries the OpenPBR coat inputs of a coated material (documentation/EnergyConservingBsdf.md, "Coat"):
// words 2-3 (coatData0) are the coat weight and perceptual roughness (the same two bytes as the extension entry's
// SubsurfaceMaterial::clearCoat) and the coat colour R and G, words 4-5 (coatData1) the coat colour B, the coat IOR
// ((ior - 1) / 2) and the coat darkening, unorm8 each; the top byte is the fuzz roughness (FUZZ). Written only where the
// energy-conserving BSDF shades the material and an input differs from its default (white, 1.5, 0); a coat without
// it uses those defaults.
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT (1 << 0)
#define SURFACE_MATERIAL_BSDF_ENTRY_COAT_WORD 2
// The entry carries the OpenPBR fuzz of a material (documentation/EnergyConservingBsdf.md, "Fuzz"): words 6-7 (fuzzData)
// are the fuzz weight and the fuzz colour R, G, B, unorm8 each, and the top byte of word 5 is the fuzz roughness. Written
// only where the energy-conserving BSDF shades the material and the fuzz weight is above 0. Independent of the coat.
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAG_FUZZ (1 << 1)
#define SURFACE_MATERIAL_BSDF_ENTRY_FUZZ_WORD 6
#define SURFACE_MATERIAL_BSDF_ENTRY_FUZZ_ROUGHNESS_WORD 5
// The coat weight per pixel (documentation/EnergyConservingBsdf.md, "Coat weight sources"), for a coated material where the
// energy-conserving BSDF shades it: with COAT_WEIGHT_TEXTURE the weight is multiplied by a channel of a texture (word 1,
// the texture index; word 9, the channel 0-3 for R G B A), with COAT_ROUGHNESS_RAMP by a ramp over the base perceptual
// roughness (word 8: lower bound in the low byte, upper in the high byte, unorm8; bsdf_coat_ramp.h). Either one makes
// the G-buffer keep the pixel's coat weight in the layer images (PrimaryLayers / SecondaryLayers).
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT_WEIGHT_TEXTURE (1 << 2)
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT_ROUGHNESS_RAMP (1 << 3)
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAGS_COAT_PER_PIXEL \
  (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT_WEIGHT_TEXTURE | SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT_ROUGHNESS_RAMP)
// The F82-tint metal Fresnel (OpenPBR specular_color on the metal part, documentation/EnergyConservingBsdf.md, "Metal
// tint"): the metal tint R, G, B in words 10 and 11 (metalTintData, unorm8 each, linear). The pixel's metalness is not
// stored here: the G-buffer keeps it in the layer images' third channel.
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAG_METAL_TINT (1 << 4)
// An authored thin-film IOR (OpenPBR thin_film_ior) in the high byte of word 11: (ior - 1) / 2, 0 = BSDF_THIN_FILM_DEFAULT_IOR.
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAG_THIN_FILM_IOR (1 << 5)
#define SURFACE_MATERIAL_BSDF_ENTRY_METAL_TINT_WORD 10
#define SURFACE_MATERIAL_BSDF_ENTRY_WEIGHT_TEXTURE_WORD 1
#define SURFACE_MATERIAL_BSDF_ENTRY_RAMP_WORD 8
#define SURFACE_MATERIAL_BSDF_ENTRY_WEIGHT_CHANNEL_WORD 9
// Bit 8 and words 16 to 25 are reserved for the layer list of the deferred layered materials.
// The entry carries its opaque material's dielectric F0 in words 26 to 28, as f16 linear RGB
// (remixapi_MaterialInfoDielectricSpecularEXT).
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAG_DIELECTRIC_SPECULAR (1 << 9)
// With DIELECTRIC_SPECULAR: the F0 lights highlights from light sources only, and reflections of the surroundings use
// at most the standard dielectric F0 (OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_DIRECT_ONLY_SPECULAR).
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAG_DIELECTRIC_SPECULAR_DIRECT_ONLY (1 << 10)
#define SURFACE_MATERIAL_BSDF_ENTRY_DIELECTRIC_SPECULAR_WORD 26
// Word 30 holds the opaque material's specular occlusion constant (low byte) and its strength (high byte), 8 bits each
// (remixapi_MaterialInfoSpecularOcclusionEXT, rtx.specularOcclusion.enable). Word 29 holds its optional texture index
// (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_SPECULAR_OCCLUSION_TEXTURE), whose red channel multiplies the constant per pixel.
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAG_SPECULAR_OCCLUSION (1 << 11)
#define SURFACE_MATERIAL_BSDF_ENTRY_SPECULAR_OCCLUSION_TEXTURE_WORD 29
#define SURFACE_MATERIAL_BSDF_ENTRY_SPECULAR_OCCLUSION_WORD 30
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAG_SPECULAR_OCCLUSION_TEXTURE (1 << 13)
// The opaque material is shaded by the energy-conserving BSDF with its OpenPBR inputs: the low byte of word 31 is its
// base diffuse roughness (unorm8), and its specular inputs arrive as the dielectric F0 (..._FLAG_DIELECTRIC_SPECULAR).
// Written only while rtx.opaqueMaterial.energyConservingBsdf.mode lets that BSDF shade the material.
#define SURFACE_MATERIAL_BSDF_ENTRY_FLAG_OPEN_PBR (1 << 12)
#define SURFACE_MATERIAL_BSDF_ENTRY_OPEN_PBR_WORD 31

// Note: Bits for flags field in TranslucentSurfaceMaterial and TranslucentSurfaceMaterialInteraction
// If set, then the texture bound to transmittanceOrDiffuseTextureIndex is an albedo map for the diffuse layer
#define TRANSLUCENT_SURFACE_MATERIAL_FLAG_USE_DIFFUSE_LAYER (1 << COMMON_MATERIAL_FLAG_TYPE_OFFSET(0))

#endif // ifndef SHARED_CONSTANTS_H
