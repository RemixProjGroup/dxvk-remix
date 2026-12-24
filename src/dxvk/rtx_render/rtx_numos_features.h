#pragma once

// The NUMOS passes and sky composite variants that run only while a setting asks for them, by the feature they belong
// to. RtxNumos compiles a feature's passes only while its setting is on, and leaves the setting off in a frame until
// they are compiled, so a host that uses none of them compiles none of them.
// Plain functions with no Remix types, so tests/rtx/unit/test_numos_features.cpp checks them offline.

#include <cstdint>

#include "numos/settings.h"
#include "numos/shaders.h"

namespace dxvk {
  namespace numos_features {

    // In the order RtxNumos goes through them: the passes of a later feature depend on which earlier ones are on.
    enum class Feature : uint32_t {
      FogLightTable,
      FogLightTableCheck,
      RollNoise,
      SkyVisibilityCells,
      SkyCellFilter,
      SunShadowMap,
      FarSunInterval,
      LitMediumInterval,
      FarLutInterval,
      SkyFogLut,
      SkyFogLutCheck,
      CloudFogShortcut,
      CloudHalfMarch,
      Count
    };

    constexpr uint32_t kFeatureCount = uint32_t(Feature::Count);

    // Whether NUMOS renders the clouds with its fast march variants: the Fast cloud preset, which the Low quality level
    // turns on by itself.
    inline bool usesFastCloudMarch(const numos::Settings& s) {
      return s.cloudPerformancePreset == 1 || s.qualityLevel >= 2;
    }

    // Whether the settings ask for the feature. NUMOS may still leave it out of a frame, for example the haze's shadow
    // features while the scene casts no shadows on the haze.
    inline bool isOn(Feature feature, const numos::Settings& s) {
      const bool hazeV3 = s.hazeMode != 0;
      switch (feature) {
      case Feature::FogLightTable:      return hazeV3 && s.hazeFogLightTable;
      case Feature::FogLightTableCheck: return isOn(Feature::FogLightTable, s) && s.hazeFogLightTableCheck;
      case Feature::RollNoise:          return hazeV3 && s.hazeRollNoiseTexture;
      case Feature::SkyVisibilityCells: return hazeV3 && (s.hazeSkyVisibilityCellPixels > 0 || s.hazeSkyVisibilitySlices > 0);
      case Feature::SkyCellFilter:      return isOn(Feature::SkyVisibilityCells, s) && s.hazeSkyVisibilityCellFilter;
      case Feature::SunShadowMap:       return hazeV3 && s.hazeSunShadowMap > 0;
      case Feature::FarSunInterval:     return hazeV3 && s.hazeFarSunInterval > 1;
      case Feature::LitMediumInterval:  return hazeV3 && s.hazeLitMediumInterval > 1;
      case Feature::FarLutInterval:     return s.aerialPerspectiveFarLutInterval > 1;
      case Feature::SkyFogLut:          return hazeV3 && s.hazeSkyFogLut;
      case Feature::SkyFogLutCheck:     return isOn(Feature::SkyFogLut, s) && s.hazeSkyFogLutCheck;
      case Feature::CloudFogShortcut:   return hazeV3 && s.hazeCloudFogShortcut;
      case Feature::CloudHalfMarch:     return s.cloudMarchRate == 4 || (s.cloudMarchRate == 0 && s.cloudMarchHalfAuto);
      case Feature::Count:              break;
      }
      return false;
    }

    // Sets the feature's settings to their values without it, which NUMOS renders at the full cost.
    inline void switchOff(Feature feature, numos::Settings& s) {
      switch (feature) {
      case Feature::FogLightTable:      s.hazeFogLightTable = false; break;
      case Feature::FogLightTableCheck: s.hazeFogLightTableCheck = false; break;
      case Feature::RollNoise:          s.hazeRollNoiseTexture = false; break;
      case Feature::SkyVisibilityCells: s.hazeSkyVisibilityCellPixels = 0; s.hazeSkyVisibilitySlices = 0; break;
      case Feature::SkyCellFilter:      s.hazeSkyVisibilityCellFilter = false; break;
      case Feature::SunShadowMap:       s.hazeSunShadowMap = 0; break;
      case Feature::FarSunInterval:     s.hazeFarSunInterval = 1; break;
      case Feature::LitMediumInterval:  s.hazeLitMediumInterval = 1; break;
      case Feature::FarLutInterval:     s.aerialPerspectiveFarLutInterval = 1; break;
      case Feature::SkyFogLut:          s.hazeSkyFogLut = false; break;
      case Feature::SkyFogLutCheck:     s.hazeSkyFogLutCheck = false; break;
      case Feature::CloudFogShortcut:   s.hazeCloudFogShortcut = false; break;
      case Feature::CloudHalfMarch:     s.cloudMarchRate = 0; s.cloudMarchHalfAuto = false; break;
      case Feature::Count:              break;
      }
    }

    // The option a log line names.
    inline const char* optionName(Feature feature) {
      switch (feature) {
      case Feature::FogLightTable:      return "rtx.atmosphere.hazeFogLightTable";
      case Feature::FogLightTableCheck: return "rtx.atmosphere.hazeFogLightTableCheck";
      case Feature::RollNoise:          return "rtx.atmosphere.hazeRollNoiseTexture";
      case Feature::SkyVisibilityCells: return "rtx.atmosphere.hazeSkyVisibilityCellPixels";
      case Feature::SkyCellFilter:      return "rtx.atmosphere.hazeSkyVisibilityCellFilter";
      case Feature::SunShadowMap:       return "rtx.atmosphere.hazeSunShadowMap";
      case Feature::FarSunInterval:     return "rtx.atmosphere.hazeFarSunInterval";
      case Feature::LitMediumInterval:  return "rtx.atmosphere.hazeLitMediumInterval";
      case Feature::FarLutInterval:     return "rtx.atmosphere.aerialPerspectiveFarLutInterval";
      case Feature::SkyFogLut:          return "rtx.atmosphere.hazeSkyFogLut";
      case Feature::SkyFogLutCheck:     return "rtx.atmosphere.hazeSkyFogLutCheck";
      case Feature::CloudFogShortcut:   return "rtx.atmosphere.hazeCloudFogShortcut";
      case Feature::CloudHalfMarch:     return "rtx.atmosphere.cloudMarchRate";
      case Feature::Count:              break;
      }
      return "";
    }

    // Calls visit(pass) for every pass the feature needs with these settings, none while it is off. The lit medium has
    // one variant per combination of the fog light table, the noise volume and the interval. NUMOS builds the table in a
    // frame of its own and does without it in some weather, so the variants without the table are needed beside it.
    template <typename Visit>
    void forEachPass(Feature feature, const numos::Settings& s, Visit&& visit) {
      using numos::PassId;
      if (!isOn(feature, s)) {
        return;
      }
      const bool table = isOn(Feature::FogLightTable, s);
      const bool rollNoise = isOn(Feature::RollNoise, s);
      const bool fastMarch = usesFastCloudMarch(s);
      switch (feature) {
      case Feature::FogLightTable:
        visit(PassId::haze_v3_fog_light_table);
        visit(PassId::haze_v3_lit_medium_table);
        break;
      case Feature::FogLightTableCheck:
        visit(PassId::haze_v3_fog_light_table_check);
        break;
      case Feature::RollNoise:
        visit(PassId::haze_v3_roll_noise_bake);
        visit(PassId::haze_v3_lit_medium_roll);
        if (table) {
          visit(PassId::haze_v3_lit_medium_table_roll);
        }
        break;
      case Feature::SkyVisibilityCells:
        visit(PassId::haze_v3_sky_visibility);
        visit(PassId::aerial_perspective_froxel_filter_sky_upsample);
        break;
      case Feature::SkyCellFilter:
        visit(PassId::haze_v3_sky_cell_filter);
        break;
      case Feature::SunShadowMap:
        visit(PassId::haze_v3_sun_map);
        visit(PassId::aerial_perspective_froxel_lighting_traced_sunmap);
        break;
      case Feature::FarSunInterval:
        visit(PassId::haze_v3_far_sun_interval);
        break;
      case Feature::LitMediumInterval:
        visit(rollNoise ? PassId::haze_v3_lit_medium_roll_interval : PassId::haze_v3_lit_medium_interval);
        if (table) {
          visit(rollNoise ? PassId::haze_v3_lit_medium_table_roll_interval : PassId::haze_v3_lit_medium_table_interval);
        }
        break;
      case Feature::FarLutInterval:
        visit(PassId::aerial_perspective_far_interval);
        break;
      case Feature::SkyFogLut:
        visit(PassId::haze_v3_sky_fog_lut);
        break;
      case Feature::SkyFogLutCheck:
        visit(PassId::haze_v3_sky_fog_check);
        break;
      case Feature::CloudFogShortcut:
        // Only the composite holds it (compositeHaze).
        break;
      case Feature::CloudHalfMarch:
        visit(fastMarch ? PassId::cloud_render_march_half_fast : PassId::cloud_render_march_half);
        visit(PassId::cloud_render_rebuild_half);
        visit(fastMarch ? PassId::cloud_render_fallback_half_fast : PassId::cloud_render_fallback_half);
        break;
      case Feature::Count:
        break;
      }
    }

    // The haze code the sky composite is compiled with (composite.comp.slang's sky provider variants).
    enum class CompositeHaze : uint32_t {
      Plain,            // Legacy and v3 without lookups
      Legacy,           // Legacy alone
      Lookups,          // reads the fog light table, the stored rolling fog noise and the sky fog table while NUMOS has them
      LookupsCloudFog,  // the same, with the cloud fog shortcut
      Count
    };

    // The variant that draws what the settings ask for.
    inline CompositeHaze compositeHaze(const numos::Settings& s) {
      if (s.hazeMode == 0) {
        return CompositeHaze::Legacy;
      }
      if (isOn(Feature::CloudFogShortcut, s)) {
        return CompositeHaze::LookupsCloudFog;
      }
      const bool lookups = isOn(Feature::FogLightTable, s) || isOn(Feature::RollNoise, s) || isOn(Feature::SkyFogLut, s);
      return lookups ? CompositeHaze::Lookups : CompositeHaze::Plain;
    }

    // The variant that draws while the wanted one compiles, given which ones are compiled. Every variant but the Legacy
    // one holds both hazes, so each of them can stand in for any other.
    // Returns Count when none can.
    inline CompositeHaze compositeStandIn(CompositeHaze wanted, const bool (&ready)[uint32_t(CompositeHaze::Count)]) {
      if (ready[uint32_t(wanted)]) {
        return wanted;
      }
      for (const CompositeHaze haze : { CompositeHaze::Plain, CompositeHaze::Lookups, CompositeHaze::LookupsCloudFog }) {
        if (ready[uint32_t(haze)]) {
          return haze;
        }
      }
      return CompositeHaze::Count;
    }

    // Whether the feature does nothing until the composite runs its variant.
    inline bool needsCompositeVariant(Feature feature) {
      return feature == Feature::SkyFogLut || feature == Feature::CloudFogShortcut;
    }

    // Whether the pass belongs to a feature, on or off.
    inline bool isFeaturePass(numos::PassId pass) {
      using numos::PassId;
      switch (pass) {
      case PassId::haze_v3_fog_light_table:
      case PassId::haze_v3_fog_light_table_check:
      case PassId::haze_v3_roll_noise_bake:
      case PassId::haze_v3_lit_medium_table:
      case PassId::haze_v3_lit_medium_roll:
      case PassId::haze_v3_lit_medium_table_roll:
      case PassId::haze_v3_lit_medium_interval:
      case PassId::haze_v3_lit_medium_roll_interval:
      case PassId::haze_v3_lit_medium_table_interval:
      case PassId::haze_v3_lit_medium_table_roll_interval:
      case PassId::haze_v3_sky_visibility:
      case PassId::haze_v3_sky_cell_filter:
      case PassId::haze_v3_sun_map:
      case PassId::haze_v3_far_sun_interval:
      case PassId::haze_v3_sky_fog_lut:
      case PassId::haze_v3_sky_fog_check:
      case PassId::aerial_perspective_far_interval:
      case PassId::aerial_perspective_froxel_filter_sky_upsample:
      case PassId::aerial_perspective_froxel_lighting_traced_sunmap:
      case PassId::cloud_render_march_half:
      case PassId::cloud_render_march_half_fast:
      case PassId::cloud_render_rebuild_half:
      case PassId::cloud_render_fallback_half:
      case PassId::cloud_render_fallback_half_fast:
        return true;
      default:
        return false;
      }
    }

    // Whether the settings need the pass of a feature.
    inline bool needsPass(numos::PassId pass, const numos::Settings& s) {
      bool needed = false;
      for (uint32_t i = 0; i < kFeatureCount; ++i) {
        forEachPass(Feature(i), s, [&](numos::PassId p) { needed = needed || p == pass; });
      }
      return needed;
    }

  }
}
