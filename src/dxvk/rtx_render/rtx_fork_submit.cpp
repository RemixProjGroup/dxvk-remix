// The fork_hooks functions of the SceneManager::submitExternalDraw path (see rtx_fork_hooks.h).

#include "rtx_fork_hooks.h"

#include "rtx_asset_replacer.h"   // AssetReplacer, AssetReplacement
#include "rtx_options.h"          // RtxOptions::*, fast_unordered_set, InstanceCategories
#include "rtx_scene_manager.h"    // SceneManager

namespace dxvk {
namespace fork_hooks {

  // Returns the USD mesh or light replacement bucket keyed on the API mesh handle hash, as the D3D9 draw path does.
  // The caller then calls drawReplacements and returns.
  // Returns null when there is no replacement.
  std::shared_ptr<const ReplacementBucket> externalDrawMeshReplacement(
      AssetReplacer& replacer, XXH64_hash_t meshHash) {
    // A host key, then its aliases, are looked up before the handle.
    if (!replacer.assetResolver().empty()) {
      if (const AssetResolver::AssetKey* key = replacer.assetResolver().meshKey(meshHash)) {
        return AssetResolver::resolve(key, meshHash, [&](uint64_t k) { return replacer.getReplacementsForMesh(k); });
      }
    }
    return replacer.getReplacementsForMesh(meshHash);
  }

  // Points the caller's material at its USD replacement (getReplacementMaterial) if there is one.
  std::shared_ptr<MaterialData> externalDrawMaterialReplacement(
      AssetReplacer& replacer, const MaterialData*& material) {
    // Replacement materials are handed out by shared_ptr, so a hot reload cannot free one under a live draw.
    // The owner goes back to the caller, so `material` stays valid for the rest of the submesh iteration.
    // A host key, then its aliases, are looked up before the material's content hash.
    std::shared_ptr<MaterialData> pReplacementMaterial;
    const AssetResolver::AssetKey* key = nullptr;
    if (!replacer.assetResolver().empty()) {
      key = replacer.assetResolver().materialKey(material->getHash());
    }
    pReplacementMaterial = AssetResolver::resolve(key, material->getHash(),
                                                  [&](uint64_t k) { return replacer.getReplacementMaterial(k); });
    if (pReplacementMaterial != nullptr) {
      material = pReplacementMaterial.get();
    }
    return pReplacementMaterial;
  }

  // Applies the texture-based instance categories to an API draw. The primary texture hash from the material goes to
  // outTextureHash (object picking and light conversion use it too) and is looked up in every texture category set.
  void externalDrawTextureCategories(
      const MaterialData* material,
      SceneDraw& drawCall,
      XXH64_hash_t& outTextureHash) {
    if (material->getType() == MaterialDataType::Opaque) {
      const auto& opaqueMat = material->getOpaqueMaterialData();
      if (opaqueMat.getAlbedoOpacityTexture().isValid()) {
        outTextureHash = opaqueMat.getAlbedoOpacityTexture().getImageHash();
      }
    } else if (material->getType() == MaterialDataType::Translucent) {
      const auto& translucentMat = material->getTranslucentMaterialData();
      if (translucentMat.getTransmittanceTexture().isValid()) {
        outTextureHash = translucentMat.getTransmittanceTexture().getImageHash();
      }
    }

    if (outTextureHash != 0 && outTextureHash != kEmptyHash) {
      auto applyCategory = [&](const fast_unordered_set& hashSet, InstanceCategories cat) {
        if (hashSet.find(outTextureHash) != hashSet.end()) {
          drawCall.setCategory(cat, true);
        }
      };

      applyCategory(RtxOptions::worldSpaceUiTextures(), InstanceCategories::WorldUI);
      applyCategory(RtxOptions::worldSpaceUiBackgroundTextures(), InstanceCategories::WorldMatte);
      applyCategory(RtxOptions::skyBoxTextures(), InstanceCategories::Sky);
      applyCategory(RtxOptions::ignoreTextures(), InstanceCategories::Ignore);
      applyCategory(RtxOptions::ignoreLights(), InstanceCategories::IgnoreLights);
      applyCategory(RtxOptions::antiCullingTextures(), InstanceCategories::IgnoreAntiCulling);
      applyCategory(RtxOptions::motionBlurMaskOutTextures(), InstanceCategories::IgnoreMotionBlur);
      applyCategory(RtxOptions::opacityMicromapIgnoreTextures(), InstanceCategories::IgnoreOpacityMicromap);
      applyCategory(RtxOptions::ignoreAlphaOnTextures(), InstanceCategories::IgnoreAlphaChannel);
      applyCategory(RtxOptions::ignoreBakedLightingTextures(), InstanceCategories::IgnoreBakedLighting);
      applyCategory(RtxOptions::hideInstanceTextures(), InstanceCategories::Hidden);
      applyCategory(RtxOptions::particleTextures(), InstanceCategories::Particle);
      applyCategory(RtxOptions::particleEmitterTextures(), InstanceCategories::ParticleEmitter);
      applyCategory(RtxOptions::hairCardTextures(), InstanceCategories::HairCards);
      applyCategory(RtxOptions::beamTextures(), InstanceCategories::Beam);
      applyCategory(RtxOptions::decalTextures(), InstanceCategories::DecalStatic);
      applyCategory(RtxOptions::dynamicDecalTextures(), InstanceCategories::DecalDynamic);
      applyCategory(RtxOptions::singleOffsetDecalTextures(), InstanceCategories::DecalSingleOffset);
      applyCategory(RtxOptions::nonOffsetDecalTextures(), InstanceCategories::DecalNoOffset);
      applyCategory(RtxOptions::terrainTextures(), InstanceCategories::Terrain);
      applyCategory(RtxOptions::animatedWaterTextures(), InstanceCategories::AnimatedWater);
      applyCategory(RtxOptions::playerModelTextures(), InstanceCategories::ThirdPersonPlayerModel);
      applyCategory(RtxOptions::playerModelBodyTextures(), InstanceCategories::ThirdPersonPlayerBody);
      applyCategory(RtxOptions::hexTilingTextures(), InstanceCategories::HexTiling);
      applyCategory(RtxOptions::smoothNormalsTextures(), InstanceCategories::SmoothNormals);
    }
  }

} // namespace fork_hooks
} // namespace dxvk
