// Checks which NUMOS passes the runtime compiles for which settings (src/dxvk/rtx_render/rtx_numos_features.h):
// - at the default settings every feature is off and needs no pass, with either haze renderer;
// - each option turns on its own feature alone, and every pass that feature needs is one the sky can do without;
// - every pass marked as a feature's is needed by some setting;
// - with the fog light table, the noise volume and the interval together, each frame's lit medium variant is covered,
//   also while the table is not ready;
// - switching a feature off leaves no pass of it needed and changes nothing else;
// - the sky composite takes the variant that reads the haze lookups an option asks for, and the plain one otherwise;
// - while that variant compiles, only a compiled variant with both hazes draws in its place;
// - the Low quality level takes the fast cloud march variants.

#include <cstdio>
#include <cstring>
#include <set>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_numos_features.h"

namespace {
  using namespace dxvk::numos_features;
  using numos::PassId;

  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  std::set<PassId> neededPasses(const numos::Settings& s) {
    std::set<PassId> passes;
    for (uint32_t i = 0; i < kFeatureCount; ++i) {
      forEachPass(Feature(i), s, [&](PassId pass) { passes.insert(pass); });
    }
    return passes;
  }

  uint32_t featuresOn(const numos::Settings& s) {
    uint32_t mask = 0;
    for (uint32_t i = 0; i < kFeatureCount; ++i) {
      mask |= isOn(Feature(i), s) ? 1u << i : 0u;
    }
    return mask;
  }

  numos::Settings hazeV3() {
    numos::Settings s;
    s.hazeMode = 1;
    return s;
  }

  // The settings that turn on one feature, with the features it needs.
  numos::Settings withFeature(Feature feature) {
    numos::Settings s = hazeV3();
    switch (feature) {
    case Feature::FogLightTable:      s.hazeFogLightTable = true; break;
    case Feature::FogLightTableCheck: s.hazeFogLightTable = true; s.hazeFogLightTableCheck = true; break;
    case Feature::RollNoise:          s.hazeRollNoiseTexture = true; break;
    case Feature::SkyVisibilityCells: s.hazeSkyVisibilityCellPixels = 12; break;
    case Feature::SkyCellFilter:      s.hazeSkyVisibilityCellPixels = 12; s.hazeSkyVisibilityCellFilter = true; break;
    case Feature::SunShadowMap:       s.hazeSunShadowMap = 1; break;
    case Feature::FarSunInterval:     s.hazeFarSunInterval = 2; break;
    case Feature::LitMediumInterval:  s.hazeLitMediumInterval = 2; break;
    case Feature::FarLutInterval:     s.aerialPerspectiveFarLutInterval = 2; break;
    case Feature::SkyFogLut:          s.hazeSkyFogLut = true; break;
    case Feature::SkyFogLutCheck:     s.hazeSkyFogLut = true; s.hazeSkyFogLutCheck = true; break;
    case Feature::CloudFogShortcut:   s.hazeCloudFogShortcut = true; break;
    case Feature::CloudHalfMarch:     s.cloudMarchRate = 4; break;
    case Feature::Count:              break;
    }
    return s;
  }

  void defaults() {
    for (int mode = 0; mode <= 2; ++mode) {
      for (int quality = 0; quality <= 2; ++quality) {
        numos::Settings s;
        s.hazeMode = mode;
        s.qualityLevel = quality;
        check(featuresOn(s) == 0 && neededPasses(s).empty(), "the default settings need no feature pass");
      }
    }
  }

  void eachFeature() {
    std::set<PassId> covered;
    for (uint32_t i = 0; i < kFeatureCount; ++i) {
      const Feature feature = Feature(i);
      numos::Settings s = withFeature(feature);
      check(isOn(feature, s), "the option turns its feature on");
      std::vector<PassId> passes;
      forEachPass(feature, s, [&](PassId pass) { passes.push_back(pass); });
      check(!passes.empty() || compositeHaze(s) != CompositeHaze::Plain, "a feature that is on needs a pass or a composite variant");
      check(!needsCompositeVariant(feature) || compositeHaze(s) != CompositeHaze::Plain,
            "a feature of the composite takes one of its variants");
      for (PassId pass : passes) {
        check(isFeaturePass(pass), "a pass a feature needs is one the sky does not wait for");
        check(needsPass(pass, s), "needsPass follows the feature");
      }
      check(std::strncmp(optionName(feature), "rtx.atmosphere.", 15) == 0 && numos::findSetting(optionName(feature)) != nullptr,
            "a feature names a setting that exists");

      const uint32_t before = featuresOn(s);
      switchOff(feature, s);
      check(!isOn(feature, s), "switchOff turns the feature off");
      bool needed = false;
      forEachPass(feature, s, [&](PassId) { needed = true; });
      check(!needed, "a feature that is off needs no pass");
      // A check runs only with what it checks, and the cell filter only with the cells.
      const uint32_t dependent = feature == Feature::FogLightTable ? 1u << uint32_t(Feature::FogLightTableCheck)
                               : feature == Feature::SkyFogLut ? 1u << uint32_t(Feature::SkyFogLutCheck)
                               : feature == Feature::SkyVisibilityCells ? 1u << uint32_t(Feature::SkyCellFilter) : 0u;
      check((featuresOn(s) & ~dependent) == (before & ~(1u << i) & ~dependent), "switchOff leaves the other features alone");
    }

    // Every combination of the settings, for the passes that depend on several of them.
    for (uint32_t mask = 0; mask < (1u << kFeatureCount); ++mask) {
      numos::Settings s = hazeV3();
      s.hazeFogLightTable = (mask & 1u) != 0u;
      s.hazeFogLightTableCheck = (mask & 2u) != 0u;
      s.hazeRollNoiseTexture = (mask & 4u) != 0u;
      s.hazeSkyVisibilityCellPixels = (mask & 8u) != 0u ? 12 : 0;
      s.hazeSkyVisibilityCellFilter = (mask & 16u) != 0u;
      s.hazeSunShadowMap = (mask & 32u) != 0u ? 2 : 0;
      s.hazeFarSunInterval = (mask & 64u) != 0u ? 4 : 1;
      s.hazeLitMediumInterval = (mask & 128u) != 0u ? 2 : 1;
      s.aerialPerspectiveFarLutInterval = (mask & 256u) != 0u ? 4 : 1;
      s.hazeSkyFogLut = (mask & 512u) != 0u;
      s.hazeSkyFogLutCheck = (mask & 1024u) != 0u;
      s.cloudMarchHalfAuto = (mask & 2048u) != 0u;
      s.hazeCloudFogShortcut = (mask & 4096u) != 0u;
      s.cloudPerformancePreset = (mask & 1u) != 0u ? 1 : 0;
      const std::set<PassId> passes = neededPasses(s);
      covered.insert(passes.begin(), passes.end());
      for (PassId pass : passes) {
        if (!isFeaturePass(pass)) {
          check(false, "a needed pass is a feature pass, in every combination");
        }
      }
    }
    for (uint32_t pass = 0; pass < uint32_t(PassId::Count); ++pass) {
      check(isFeaturePass(PassId(pass)) == (covered.count(PassId(pass)) != 0), "every feature pass is needed by some setting");
    }
  }

  void litMediumVariants() {
    // The variant NUMOS dispatches (Renderer::Impl::dispatchHazeV3), with the table built and not yet built.
    const PassId variants[2][2][2] = {
      { { PassId::haze_v3_lit_medium, PassId::haze_v3_lit_medium_interval },
        { PassId::haze_v3_lit_medium_roll, PassId::haze_v3_lit_medium_roll_interval } },
      { { PassId::haze_v3_lit_medium_table, PassId::haze_v3_lit_medium_table_interval },
        { PassId::haze_v3_lit_medium_table_roll, PassId::haze_v3_lit_medium_table_roll_interval } },
    };
    for (int table = 0; table < 2; ++table) {
      for (int roll = 0; roll < 2; ++roll) {
        for (int interval = 0; interval < 2; ++interval) {
          numos::Settings s = hazeV3();
          s.hazeFogLightTable = table != 0;
          s.hazeRollNoiseTexture = roll != 0;
          s.hazeLitMediumInterval = interval != 0 ? 2 : 1;
          for (int built = 0; built <= table; ++built) {
            const PassId pass = variants[built][roll][interval];
            check(!isFeaturePass(pass) || needsPass(pass, s), "the lit medium variant of the frame is compiled");
          }
        }
      }
    }
  }

  void legacyHaze() {
    numos::Settings s;
    for (uint32_t i = 0; i < kFeatureCount; ++i) {
      s = withFeature(Feature(i));
      s.hazeMode = 0;
      const bool applies = Feature(i) == Feature::FarLutInterval || Feature(i) == Feature::CloudHalfMarch;
      check(isOn(Feature(i), s) == applies, "Legacy haze compiles no pass of the v3 haze's features");
    }
  }

  void compositeVariants() {
    check(compositeHaze(numos::Settings()) == CompositeHaze::Legacy, "the default settings take the Legacy composite");
    numos::Settings reference;
    reference.hazeMode = 2;
    check(compositeHaze(reference) == CompositeHaze::Plain, "the haze reference takes the plain composite");
    check(compositeHaze(hazeV3()) == CompositeHaze::Plain, "v3 haze without lookups takes the plain composite");
    for (uint32_t mask = 0; mask < 16u; ++mask) {
      numos::Settings s = hazeV3();
      s.hazeFogLightTable = (mask & 1u) != 0u;
      s.hazeRollNoiseTexture = (mask & 2u) != 0u;
      s.hazeSkyFogLut = (mask & 4u) != 0u;
      s.hazeCloudFogShortcut = (mask & 8u) != 0u;
      check(compositeHaze(s) == ((mask & 8u) != 0u ? CompositeHaze::LookupsCloudFog
                                 : mask != 0u ? CompositeHaze::Lookups : CompositeHaze::Plain),
            "the composite variant follows the lookups");
      s.hazeMode = 0;
      check(compositeHaze(s) == CompositeHaze::Legacy, "Legacy haze reads no lookups");
    }
  }

  void compositeStandIns() {
    constexpr uint32_t kCount = uint32_t(CompositeHaze::Count);
    for (uint32_t mask = 0; mask < (1u << kCount); ++mask) {
      bool ready[kCount];
      bool hasFullVariant = false;
      for (uint32_t i = 0; i < kCount; ++i) {
        ready[i] = (mask & (1u << i)) != 0u;
        hasFullVariant = hasFullVariant || (ready[i] && CompositeHaze(i) != CompositeHaze::Legacy);
      }
      for (uint32_t i = 0; i < kCount; ++i) {
        const CompositeHaze wanted = CompositeHaze(i);
        const CompositeHaze drawn = compositeStandIn(wanted, ready);
        if (ready[i]) {
          check(drawn == wanted, "a compiled variant draws itself");
        } else if (hasFullVariant) {
          check(drawn != CompositeHaze::Count && drawn != CompositeHaze::Legacy && ready[uint32_t(drawn)],
                "a compiled variant with both hazes stands in");
        } else {
          check(drawn == CompositeHaze::Count, "the Legacy variant stands in for nothing");
        }
      }
    }
  }

  void cloudVariants() {
    numos::Settings s;
    check(!usesFastCloudMarch(s), "the default clouds take the full march");
    s.qualityLevel = 2;
    check(usesFastCloudMarch(s), "the Low quality level takes the fast march");
    s.cloudMarchRate = 4;
    check(needsPass(PassId::cloud_render_march_half_fast, s) && !needsPass(PassId::cloud_render_march_half, s),
          "the half march follows the fast march");
    s.qualityLevel = 0;
    check(needsPass(PassId::cloud_render_march_half, s) && !needsPass(PassId::cloud_render_march_half_fast, s),
          "the half march at full quality");
    s.cloudMarchRate = 1;
    s.cloudMarchHalfAuto = true;
    check(!isOn(Feature::CloudHalfMarch, s), "a fixed march rate leaves Auto's half march off");
  }
}

int main() {
  defaults();
  eachFeature();
  litMediumVariants();
  legacyHaze();
  compositeVariants();
  compositeStandIns();
  cloudVariants();
  if (g_failures != 0) {
    std::printf("%d checks failed\n", g_failures);
    return 1;
  }
  std::printf("numos features: all checks passed\n");
  return 0;
}
