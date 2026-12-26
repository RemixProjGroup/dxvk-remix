#include "rtx_game_sky_light.h"

#include "rtx_fork_game_state.h"
#include "rtx_numos_weather.h"
#include "rtx_options.h"

namespace dxvk {

  namespace {
    // Reads a key of the original sky. Returns false while NUMOS draws the sky or the game's sky values are off.
    bool tryGetOriginalSky(const char* key, std::string& text) {
      return RtxOptions::skyMode() == SkyMode::SkyboxRasterization && NumosWeather::gameSky() &&
             fork_game_state::GameStateStore::get().tryGet(key, text);
    }
  }

  std::optional<GameSkyLight> originalSkyLight() {
    std::string text;
    return tryGetOriginalSky("__sky.originalLight", text) ? parseGameSkyLight(text) : std::nullopt;
  }

  std::optional<GameSkyFog> originalSkyFog() {
    std::string text;
    return tryGetOriginalSky("__sky.originalFog", text) ? parseGameSkyFog(text) : std::nullopt;
  }

  std::optional<GameWaterFog> gameWaterFog() {
    std::string text;
    return NumosWeather::gameSky() && fork_game_state::GameStateStore::get().tryGet("__water.fog", text)
      ? parseGameWaterFog(text)
      : std::nullopt;
  }

  float originalSkyBrightness() {
    std::string text;
    return RtxOptions::skyBrightness() * (tryGetOriginalSky("__sky.originalStops", text) ? std::exp2(parseGameSkyStops(text)) : 1.0f);
  }

  float originalSkyExposureBias() {
    std::string text;
    return tryGetOriginalSky("__sky.originalExposureBias", text) ? parseGameSkyStops(text) : 0.0f;
  }

}
