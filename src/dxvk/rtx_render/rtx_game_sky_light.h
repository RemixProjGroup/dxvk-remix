#pragma once

// The light and the fog a game reports for its own sky, used while rtx.skyMode shows the game's original sky, and the fog
// of the water around the camera, used under both skies.
// docs/RemixSkyAPI.md, "The game's original sky" and "Under water", describes the keys.

#include <algorithm>
#include <cmath>
#include <optional>
#include <sstream>
#include <string>

#include "../../util/util_vector.h"

namespace dxvk {

  struct GameSkyLight {
    // A unit vector toward the sun or the moon, in render space.
    Vector3 toward;
    // What a white surface that faces the light reflects, as linear color. 1 is the white of the sky's picture.
    Vector3 color;
  };

  // Fog that starts at a distance and is complete at another one, both in render space. In between, its share is the
  // share of the way to the power of `power`.
  struct GameSkyFog {
    float start;
    float end;
    float power;
    // Linear color. 1 is the white of the sky's picture.
    Vector3 color;
  };

  // The fog of the water the camera is in. Its color is one of the exposed picture.
  struct GameWaterFog {
    GameSkyFog fog;
    // The height of the water's surface along the up axis, in render space.
    float surfaceHeight;
  };

  // Reads "x y z r g b".
  // Returns nothing for a text without six numbers, for a direction without a length and for a light that gives nothing.
  inline std::optional<GameSkyLight> parseGameSkyLight(const std::string& text) {
    std::istringstream fields(text);
    GameSkyLight light;
    if (!(fields >> light.toward.x >> light.toward.y >> light.toward.z >> light.color.x >> light.color.y >> light.color.z)) {
      return std::nullopt;
    }
    const float size = length(light.toward);
    const float brightest = std::max({ light.color.x, light.color.y, light.color.z });
    if (!std::isfinite(size) || size < 1e-6f || !std::isfinite(brightest) || brightest <= 0.0f) {
      return std::nullopt;
    }
    light.toward = light.toward / size;
    light.color = Vector3(std::max(light.color.x, 0.0f), std::max(light.color.y, 0.0f), std::max(light.color.z, 0.0f));
    return light;
  }

  // Reads "start end power r g b".
  // Returns nothing for a text without six numbers, for an end that is not behind the start and for a power that is not positive.
  inline std::optional<GameSkyFog> parseGameSkyFog(const std::string& text) {
    std::istringstream fields(text);
    GameSkyFog fog;
    if (!(fields >> fog.start >> fog.end >> fog.power >> fog.color.x >> fog.color.y >> fog.color.z)) {
      return std::nullopt;
    }
    const float sum = fog.start + fog.end + fog.power + fog.color.x + fog.color.y + fog.color.z;
    if (!std::isfinite(sum) || fog.end <= fog.start || fog.power <= 0.0f) {
      return std::nullopt;
    }
    fog.color = Vector3(std::max(fog.color.x, 0.0f), std::max(fog.color.y, 0.0f), std::max(fog.color.z, 0.0f));
    return fog;
  }

  // Reads "start end power r g b height".
  // Returns nothing for a text without seven numbers and for a text whose first six describe no fog.
  inline std::optional<GameWaterFog> parseGameWaterFog(const std::string& text) {
    const std::optional<GameSkyFog> fog = parseGameSkyFog(text);
    std::istringstream fields(text);
    float skipped;
    for (int i = 0; i < 6; ++i) {
      fields >> skipped;
    }
    float surfaceHeight;
    if (!fog.has_value() || !(fields >> surfaceHeight) || !std::isfinite(surfaceHeight)) {
      return std::nullopt;
    }
    return GameWaterFog { *fog, surfaceHeight };
  }

  // Reads a number of stops, limited to +-16. Returns 0 for any other text.
  inline float parseGameSkyStops(const std::string& text) {
    std::istringstream fields(text);
    float stops = 0.0f;
    return fields >> stops && std::isfinite(stops) ? std::clamp(stops, -16.0f, 16.0f) : 0.0f;
  }

  // The sun or moon the game reports for its original sky. Returns nothing while NUMOS draws the sky.
  std::optional<GameSkyLight> originalSkyLight();

  // The fog the game reports for the air under its original sky. Returns nothing while NUMOS draws the sky.
  std::optional<GameSkyFog> originalSkyFog();

  // The fog of the water the camera is in. Returns nothing while the camera is in the air.
  std::optional<GameWaterFog> gameWaterFog();

  // The factor on the original sky, its light and its fog: rtx.skyBrightness and the stops the game reports.
  float originalSkyBrightness();

  // The exposure bias in stops the game reports for the picture under its original sky. 0 while NUMOS draws the sky.
  float originalSkyExposureBias();

}
