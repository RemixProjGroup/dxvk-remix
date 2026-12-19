/*
* Copyright (c) 2022, NVIDIA CORPORATION. All rights reserved.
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

#include "rtx_materials.h"

#include "rtx_options.h"
#include "../util/util_struct_hash.h"

namespace dxvk {

XXH64_hash_t LegacyMaterialData::computeIdentityHash() const {
  // Only fields consumed by determineMaterialData(), mergeLegacyMaterial(), and
  // InstanceManager surface alpha/blend setup. Fixed-function material colours, color-source
  // intermediates, texture slots, and alphaTestEnabled are excluded.
  struct LegacyMaterialIdentityHashData {
    XXH64_hash_t colorTextureHash0;
    XXH64_hash_t colorTextureHash1;
    XXH64_hash_t samplerHash0;
    XXH64_hash_t samplerHash1;
    XXH64_hash_t normalTextureHash;
    XXH64_hash_t roughnessTextureHash;
    XXH64_hash_t emissiveTextureHash;
    XXH64_hash_t heightTextureHash;
    float emissiveIntensity;
    float roughnessConstant;
    float metallicConstant;
    float displaceIn;
    std::array<float,3> shaderEmissionColor;
    uint32_t hasShaderEmission;
    uint32_t alphaTestCompareOp;
    uint32_t tFactor;
    uint32_t blendEnableBlending;
    uint32_t blendColorSrcFactor;
    uint32_t blendColorDstFactor;
    uint32_t blendColorBlendOp;
    uint32_t blendAlphaSrcFactor;
    uint32_t blendAlphaDstFactor;
    uint32_t blendAlphaBlendOp;
    uint32_t blendWriteMask;
    uint8_t alphaTestReferenceValue;
    uint8_t textureColorArg1Source;
    uint8_t textureColorArg2Source;
    uint8_t textureColorOperation;
    uint8_t textureAlphaArg1Source;
    uint8_t textureAlphaArg2Source;
    uint8_t textureAlphaOperation;
    uint8_t isTextureFactorBlend;
    uint8_t isVertexColorBakedLighting;
    uint8_t roughnessEncoding;
    uint8_t specularMetalStrength;
    uint8_t padding[5];
  };

  LegacyMaterialIdentityHashData data{};
  data.colorTextureHash0 = colorTextures[0].getImageHash();
  data.colorTextureHash1 = colorTextures[1].getImageHash();
  data.samplerHash0 = samplers[0].ptr() != nullptr ? samplers[0]->info().calculateHash() : kEmptyHash;
  data.samplerHash1 = samplers[1].ptr() != nullptr ? samplers[1]->info().calculateHash() : kEmptyHash;
  data.normalTextureHash = normalTexture.getImageHash();
  data.roughnessTextureHash = roughnessTexture.getImageHash();
  data.emissiveTextureHash = emissiveTexture.getImageHash();
  data.heightTextureHash = heightTexture.getImageHash();
  data.emissiveIntensity = emissiveIntensity;
  data.roughnessConstant = roughnessConstant;
  data.metallicConstant = metallicConstant;
  data.displaceIn = displaceIn;
  data.shaderEmissionColor = { shaderEmissionColor.x,shaderEmissionColor.y,shaderEmissionColor.z };
  data.hasShaderEmission = hasShaderEmission;
  data.alphaTestCompareOp = static_cast<uint32_t>(alphaTestCompareOp);
  data.tFactor = tFactor;
  data.blendEnableBlending = static_cast<uint32_t>(blendMode.enableBlending);
  data.blendColorSrcFactor = static_cast<uint32_t>(blendMode.colorSrcFactor);
  data.blendColorDstFactor = static_cast<uint32_t>(blendMode.colorDstFactor);
  data.blendColorBlendOp = static_cast<uint32_t>(blendMode.colorBlendOp);
  data.blendAlphaSrcFactor = static_cast<uint32_t>(blendMode.alphaSrcFactor);
  data.blendAlphaDstFactor = static_cast<uint32_t>(blendMode.alphaDstFactor);
  data.blendAlphaBlendOp = static_cast<uint32_t>(blendMode.alphaBlendOp);
  data.blendWriteMask = static_cast<uint32_t>(blendMode.writeMask);
  data.alphaTestReferenceValue = alphaTestReferenceValue;
  data.textureColorArg1Source = static_cast<uint8_t>(textureColorArg1Source);
  data.textureColorArg2Source = static_cast<uint8_t>(textureColorArg2Source);
  data.textureColorOperation = static_cast<uint8_t>(textureColorOperation);
  data.textureAlphaArg1Source = static_cast<uint8_t>(textureAlphaArg1Source);
  data.textureAlphaArg2Source = static_cast<uint8_t>(textureAlphaArg2Source);
  data.textureAlphaOperation = static_cast<uint8_t>(textureAlphaOperation);
  data.isTextureFactorBlend = isTextureFactorBlend ? 1u : 0u;
  data.isVertexColorBakedLighting = isVertexColorBakedLighting ? 1u : 0u;
  data.roughnessEncoding = roughnessEncoding;
  data.specularMetalStrength = static_cast<uint8_t>(std::clamp(specularMetalStrength, 0.f, 1.f) * 255.f + 0.5f);

  return hashStructByMemory<LegacyMaterialIdentityHashData,
      &LegacyMaterialIdentityHashData::colorTextureHash0,
      &LegacyMaterialIdentityHashData::colorTextureHash1,
      &LegacyMaterialIdentityHashData::samplerHash0,
      &LegacyMaterialIdentityHashData::samplerHash1,
      &LegacyMaterialIdentityHashData::normalTextureHash,
      &LegacyMaterialIdentityHashData::roughnessTextureHash,
      &LegacyMaterialIdentityHashData::emissiveTextureHash,
      &LegacyMaterialIdentityHashData::heightTextureHash,
      &LegacyMaterialIdentityHashData::emissiveIntensity,
      &LegacyMaterialIdentityHashData::roughnessConstant,
      &LegacyMaterialIdentityHashData::metallicConstant,
      &LegacyMaterialIdentityHashData::displaceIn,
      &LegacyMaterialIdentityHashData::shaderEmissionColor,
      &LegacyMaterialIdentityHashData::hasShaderEmission,
      &LegacyMaterialIdentityHashData::alphaTestCompareOp,
      &LegacyMaterialIdentityHashData::tFactor,
      &LegacyMaterialIdentityHashData::blendEnableBlending,
      &LegacyMaterialIdentityHashData::blendColorSrcFactor,
      &LegacyMaterialIdentityHashData::blendColorDstFactor,
      &LegacyMaterialIdentityHashData::blendColorBlendOp,
      &LegacyMaterialIdentityHashData::blendAlphaSrcFactor,
      &LegacyMaterialIdentityHashData::blendAlphaDstFactor,
      &LegacyMaterialIdentityHashData::blendAlphaBlendOp,
      &LegacyMaterialIdentityHashData::blendWriteMask,
      &LegacyMaterialIdentityHashData::alphaTestReferenceValue,
      &LegacyMaterialIdentityHashData::textureColorArg1Source,
      &LegacyMaterialIdentityHashData::textureColorArg2Source,
      &LegacyMaterialIdentityHashData::textureColorOperation,
      &LegacyMaterialIdentityHashData::textureAlphaArg1Source,
      &LegacyMaterialIdentityHashData::textureAlphaArg2Source,
      &LegacyMaterialIdentityHashData::textureAlphaOperation,
      &LegacyMaterialIdentityHashData::isTextureFactorBlend,
      &LegacyMaterialIdentityHashData::isVertexColorBakedLighting,
      &LegacyMaterialIdentityHashData::roughnessEncoding,
      &LegacyMaterialIdentityHashData::specularMetalStrength,
      &LegacyMaterialIdentityHashData::padding>(data);
}

// The option values the material records read, captured once per GPU-write batch.
// Every option getter locks the global option mutex, which would serialize a multi-threaded write of
// tens of thousands of records. Option values only change between frames, so the captured values are
// the ones every record in the batch would read.
namespace {
  struct MaterialWriteGlobals {
    bool active = false;
    bool diffuseLayerOverride = false;
    float emissiveIntensity = 0.f;
    float displacementFactor = 0.f;
    float displacementInFactor = 0.f;
    float displacementOutFactor = 0.f;
  } g_materialWriteGlobals;
}

void beginMaterialGpuWriteBatch() {
  MaterialWriteGlobals& g = g_materialWriteGlobals;
  g.active = false;
  g.diffuseLayerOverride = TranslucentMaterialOptions::enableDiffuseLayerOverride();
  g.emissiveIntensity = RtxOptions::emissiveIntensity();
  g.displacementFactor = RtxOptions::Displacement::displacementFactor();
  g.displacementInFactor = g.displacementFactor * RtxOptions::Displacement::displacementInFactor();
  g.displacementOutFactor = g.displacementFactor * RtxOptions::Displacement::displacementOutFactor();
  g.active = true;
}

void endMaterialGpuWriteBatch() {
  g_materialWriteGlobals.active = false;
}

bool getEnableDiffuseLayerOverrideHack() {
  if (g_materialWriteGlobals.active) {
    return g_materialWriteGlobals.diffuseLayerOverride;
  }
  return TranslucentMaterialOptions::enableDiffuseLayerOverride();
}

float getEmissiveIntensity() {
  if (g_materialWriteGlobals.active) {
    return g_materialWriteGlobals.emissiveIntensity;
  }
  return RtxOptions::emissiveIntensity();
}

float getDisplacementFactor() {
  if (g_materialWriteGlobals.active) {
    return g_materialWriteGlobals.displacementFactor;
  }
  return RtxOptions::Displacement::displacementFactor();
}

float getDisplacementInFactor() {
  if (g_materialWriteGlobals.active) {
    return g_materialWriteGlobals.displacementInFactor;
  }
  return RtxOptions::Displacement::displacementFactor() * RtxOptions::Displacement::displacementInFactor();
}

float getDisplacementOutFactor() {
  if (g_materialWriteGlobals.active) {
    return g_materialWriteGlobals.displacementOutFactor;
  }
  return RtxOptions::Displacement::displacementFactor() * RtxOptions::Displacement::displacementOutFactor();
}

dxvk::OpaqueMaterialData LegacyMaterialData::createDefault() {
  struct Defaults {
    float anisotropy;
    float emissiveIntensity;
    Vector3 albedoConstant;
    float opacityConstant;
    float roughnessConstant;
    float metallicConstant;
    Vector3 emissiveColorConstant;
    bool enableEmissive;
    bool enableThinFilm;
    bool alphaIsThinFilmThickness;
    float thinFilmThicknessConstant;

    bool operator==(const Defaults& r) const {
      return anisotropy == r.anisotropy && emissiveIntensity == r.emissiveIntensity && albedoConstant == r.albedoConstant &&
             opacityConstant == r.opacityConstant && roughnessConstant == r.roughnessConstant &&
             metallicConstant == r.metallicConstant && emissiveColorConstant == r.emissiveColorConstant &&
             enableEmissive == r.enableEmissive && enableThinFilm == r.enableThinFilm &&
             alphaIsThinFilmThickness == r.alphaIsThinFilmThickness && thinFilmThicknessConstant == r.thinFilmThicknessConstant;
    }
  };

  const Defaults current {
    LegacyMaterialDefaults::anisotropy(),
    LegacyMaterialDefaults::emissiveIntensity(),
    LegacyMaterialDefaults::albedoConstant(),
    LegacyMaterialDefaults::opacityConstant(),
    LegacyMaterialDefaults::roughnessConstant(),
    LegacyMaterialDefaults::metallicConstant(),
    LegacyMaterialDefaults::emissiveColorConstant(),
    LegacyMaterialDefaults::enableEmissive(),
    LegacyMaterialDefaults::enableThinFilm(),
    LegacyMaterialDefaults::alphaIsThinFilmThickness(),
    LegacyMaterialDefaults::thinFilmThicknessConstant()
  };

  // Every setter re-sanitizes and rehashes the whole material, and legacy draws ask for these defaults once per draw.
  // The material is rebuilt only when one of the options it reads changes.
  struct Cache {
    bool valid = false;
    Defaults key {};
    OpaqueMaterialData material;
  };
  thread_local Cache cache;
  if (cache.valid && cache.key == current) {
    return cache.material;
  }

  OpaqueMaterialData opaqueMat;
  opaqueMat.setAnisotropyConstant(current.anisotropy);
  opaqueMat.setEmissiveIntensity(current.emissiveIntensity);
  opaqueMat.setAlbedoConstant(current.albedoConstant);
  opaqueMat.setOpacityConstant(current.opacityConstant);
  opaqueMat.setRoughnessConstant(current.roughnessConstant);
  opaqueMat.setMetallicConstant(current.metallicConstant);
  opaqueMat.setEmissiveColorConstant(current.emissiveColorConstant);
  opaqueMat.setEnableEmission(current.enableEmissive);
  opaqueMat.setEnableThinFilm(current.enableThinFilm);
  opaqueMat.setAlphaIsThinFilmThickness(current.alphaIsThinFilmThickness);
  opaqueMat.setThinFilmThicknessConstant(current.thinFilmThicknessConstant);
  cache.valid = true;
  cache.key = current;
  cache.material = opaqueMat;
  return opaqueMat;
}

template<> OpaqueMaterialData LegacyMaterialData::as() const {
  // Legacy materials have parameters that can directly carry over onto the opaque material.
  const OpaqueMaterialData defaultLegacyOpaqueMaterial = createDefault();
  // Copy off the defaults, and make dynamic adjustments for the remaining params from this legacy material
  OpaqueMaterialData opaqueMat(defaultLegacyOpaqueMaterial);
  if (LegacyMaterialDefaults::useAlbedoTextureIfPresent()) {
    opaqueMat.setAlbedoOpacityTexture(getColorTexture());
  }
  if (getColorTexture2().isValid()) {
    opaqueMat.setSecondaryTexture(getColorTexture2());
  }
  if (normalTexture.isValid()) {
    opaqueMat.setNormalTexture(normalTexture);
  }
  if (roughnessTexture.isValid()) {
    opaqueMat.setRoughnessTexture(roughnessTexture);
    opaqueMat.setRoughnessEncoding(roughnessEncoding);
    if (specularMetalStrength > 0.f) {
      opaqueMat.setSpecularMetalStrength(specularMetalStrength);
    }
  }
  if ((emissiveTexture.isValid() || hasShaderEmission) && emissiveIntensity > 0.f) {
    opaqueMat.setEmissiveColorTexture(emissiveTexture);
    opaqueMat.setEnableEmission(true);
    opaqueMat.setEmissiveIntensity(emissiveIntensity);
    if (hasShaderEmission) { opaqueMat.setEmissiveColorConstant(shaderEmissionColor); }
  }
  if (roughnessConstant >= 0.f) {
    opaqueMat.setRoughnessConstant(roughnessConstant);
  }
  if (metallicConstant >= 0.f) {
    opaqueMat.setMetallicConstant(metallicConstant);
  }
  if (heightTexture.isValid() && displaceIn > 0.f) {
    opaqueMat.setHeightTexture(heightTexture);
    opaqueMat.setDisplaceIn(displaceIn);
    opaqueMat.setDisplaceOut(0.f);
  }
  // Indicate that we have an exact sampler to use on this material, directly from game
  if (getSampler().ptr()) {
    opaqueMat.setSamplerOverride(getSampler());
  }
  // Ignore colormap alpha of legacy texture if tagged as 'ignoreAlphaOnTextures' 
  bool ignoreAlphaChannel = LegacyMaterialDefaults::ignoreAlphaChannel();
  if (!ignoreAlphaChannel) {
    ignoreAlphaChannel = lookupHash(RtxOptions::ignoreAlphaOnTextures(), getHash());
  }
  opaqueMat.setIgnoreAlphaChannel(ignoreAlphaChannel);
  return opaqueMat;
}

template<> TranslucentMaterialData LegacyMaterialData::as() const {
  TranslucentMaterialData transluscentMat;
  if (getSampler().ptr()) {
    transluscentMat.setSamplerOverride(getSampler());
  }
  return transluscentMat;
}

template<> RayPortalMaterialData LegacyMaterialData::as() const {
  RayPortalMaterialData portalMat;
  portalMat.getMaskTexture() = getColorTexture();
  portalMat.getMaskTexture2() = getColorTexture2();
  portalMat.setEnableEmission(true);
  portalMat.setEmissiveIntensity(1.f);
  portalMat.setSpriteSheetCols(1);
  portalMat.setSpriteSheetRows(1);
  if (getSampler().ptr()) {
    portalMat.setSamplerOverride(getSampler());
  }
  return portalMat;
}


MaterialData MaterialData::fromLegacy(const LegacyMaterialData& legacyMaterial) {
  MaterialData material(legacyMaterial.as<OpaqueMaterialData>());
  material.m_usesLegacyDefaults = true;
  return material;
}

} // namespace dxvk
