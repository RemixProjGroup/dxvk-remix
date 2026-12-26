// Checks how the game's report of its own sky light and fog is read (src/dxvk/rtx_render/rtx_game_sky_light.h):
// - the direction becomes a unit vector and the color is kept;
// - a text that describes no light gives nothing;
// - negative color parts count as 0;
// - a text that describes no fog gives nothing;
// - the fog of water needs the height of the water's surface too;
// - the stops are limited, and any other text counts as 0.

#include <cmath>
#include <cstdio>

#include "../../../src/dxvk/rtx_render/rtx_game_sky_light.h"

namespace {
  using namespace dxvk;

  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  bool isNear(float a, float b) {
    return std::fabs(a - b) <= 1e-5f;
  }

  void lights() {
    const auto light = parseGameSkyLight("0 3 4 1 0.5 0.25");
    check(light.has_value(), "six numbers are a light");
    check(light && isNear(light->toward.x, 0.0f) && isNear(light->toward.y, 0.6f) && isNear(light->toward.z, 0.8f), "the direction has the length 1");
    check(light && isNear(light->color.x, 1.0f) && isNear(light->color.y, 0.5f) && isNear(light->color.z, 0.25f), "the color is kept");

    const auto partly = parseGameSkyLight("0 0 1 0.5 -1 0.5");
    check(partly && isNear(partly->color.y, 0.0f), "a negative color part counts as 0");

    check(!parseGameSkyLight(""), "an empty text gives nothing");
    check(!parseGameSkyLight("0 0 1 1 1"), "five numbers give nothing");
    check(!parseGameSkyLight("0 0 0 1 1 1"), "a direction without a length gives nothing");
    check(!parseGameSkyLight("0 0 1 0 0 0"), "a black light gives nothing");
    check(!parseGameSkyLight("up 0 1 1 1 1"), "words give nothing");
  }

  void fogs() {
    const auto fog = parseGameSkyFog("100 5000 0.5 1 0.5 -1");
    check(fog && isNear(fog->start, 100.0f) && isNear(fog->end, 5000.0f) && isNear(fog->power, 0.5f), "the distances and the power are read");
    check(fog && isNear(fog->color.x, 1.0f) && isNear(fog->color.y, 0.5f) && isNear(fog->color.z, 0.0f), "the fog's color is read, without negative parts");
    check(parseGameSkyFog("0 5000 1 0 0 0").has_value(), "black fog is fog");
    check(!parseGameSkyFog(""), "an empty text is no fog");
    check(!parseGameSkyFog("0 5000 1 1 1"), "five numbers are no fog");
    check(!parseGameSkyFog("0 0 1 1 1 1") && !parseGameSkyFog("500 100 1 1 1 1"), "an end that is not behind the start is no fog");
    check(!parseGameSkyFog("0 5000 0 1 1 1"), "a power of 0 is no fog");
  }

  void waters() {
    const auto water = parseGameWaterFog("-2500 5500 1 0.25 0.5 0.125 1183.5");
    check(water && isNear(water->fog.start, -2500.0f) && isNear(water->fog.end, 5500.0f), "water fog may start behind the camera");
    check(water && isNear(water->fog.color.y, 0.5f) && isNear(water->surfaceHeight, 1183.5f), "the water's color and surface are read");
    check(!parseGameWaterFog("-2500 5500 1 0.25 0.5 0.125"), "water without a surface is none");
    check(!parseGameWaterFog("500 100 1 1 1 1 0") && !parseGameWaterFog(""), "a text without a fog is no water");
  }

  void stops() {
    check(isNear(parseGameSkyStops("-2.5"), -2.5f), "stops are read");
    check(isNear(parseGameSkyStops("40"), 16.0f) && isNear(parseGameSkyStops("-40"), -16.0f), "stops are limited");
    check(isNear(parseGameSkyStops("dark"), 0.0f) && isNear(parseGameSkyStops(""), 0.0f), "other texts count as 0");
  }
}

int main() {
  lights();
  fogs();
  waters();
  stops();
  if (g_failures == 0) {
    std::printf("test_game_sky_light: all checks passed\n");
  }
  return g_failures == 0 ? 0 : 1;
}
