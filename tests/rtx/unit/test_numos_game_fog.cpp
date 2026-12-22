// Checks the game fog mapping of the v3 haze (src/dxvk/rtx_render/rtx_numos_game_fog.h):
// - each fixed-function fog mode maps to the haze visibility whose exponential fog covers half the surface
//   colour at the same distance as the game's fog, in the game's units;
// - fog off, and values that describe no fog, give no visibility;
// - the colour converts from gamma to linear;
// - the smoother fades the fog in and out in extinction, and a cut takes the target at once.

#include <cmath>
#include <cstdio>

#include "../../../src/dxvk/rtx_render/rtx_numos_game_fog.h"

namespace {
  using namespace dxvk::numos_game_fog;

  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  bool near(float a, float b, float relative) {
    return std::fabs(a - b) <= relative * std::fabs(b);
  }

  // The haze's transmittance at distance d for visibility v (Koschmieder: contrast 2 % at v).
  float hazeTransmittance(float v, float d) {
    return std::exp(-kLn50 / v * d);
  }

  void modes() {
    // Linear fog from 1000 to 9000 units: half at 5000.
    const float linear = visibilityWorldUnits(uint32_t(Mode::Linear), 1.0f / 8000.0f, 9000.0f, 0.0f);
    check(near(hazeTransmittance(linear, 5000.0f), 0.5f, 1e-4f), "linear fog: half at the fog's middle");
    check(near(linear, 5000.0f * kLn50 / kLn2, 1e-5f), "linear fog: V = d50 ln 50 / ln 2");

    // Exponential fog, density 0.001 per unit: the game's fog factor exp(-0.001 d) is the haze's.
    const float e = visibilityWorldUnits(uint32_t(Mode::Exp), 0.0f, 0.0f, 0.001f);
    check(near(hazeTransmittance(e, 1000.0f), std::exp(-1.0f), 1e-4f), "exp fog: the same curve as the game's");

    // Exp2 fog: half where (density d)^2 = ln 2.
    const float density = 0.0005f;
    const float e2 = visibilityWorldUnits(uint32_t(Mode::Exp2), 0.0f, 0.0f, density);
    const float half = std::sqrt(kLn2) / density;
    check(near(hazeTransmittance(e2, half), 0.5f, 1e-4f), "exp2 fog: half at the same distance");

    // A linear fog that is half opaque at the camera stays finite and dense.
    const float wall = visibilityWorldUnits(uint32_t(Mode::Linear), 1.0f / 100000.0f, 1000.0f, 0.0f);
    check(wall > 0.0f && wall < 1000.0f * kLn50 / kLn2 * 1e-2f, "linear fog half opaque at the camera: dense, finite");
  }

  void noFog() {
    check(visibilityWorldUnits(uint32_t(Mode::None), 1.0f, 1000.0f, 0.1f) == 0.0f, "fog off gives no fog");
    check(visibilityWorldUnits(uint32_t(Mode::Linear), 0.0f, 1000.0f, 0.0f) == 0.0f, "linear fog with scale 0");
    check(visibilityWorldUnits(uint32_t(Mode::Linear), -1.0f, 1000.0f, 0.0f) == 0.0f, "linear fog with end < start");
    check(visibilityWorldUnits(uint32_t(Mode::Linear), INFINITY, 1000.0f, 0.0f) == 0.0f, "linear fog with start == end");
    check(visibilityWorldUnits(uint32_t(Mode::Linear), 0.001f, 0.0f, 0.0f) == 0.0f, "linear fog ending at the camera");
    check(visibilityWorldUnits(uint32_t(Mode::Exp), 0.0f, 0.0f, 0.0f) == 0.0f, "exp fog with density 0");
    check(visibilityWorldUnits(uint32_t(Mode::Exp2), 0.0f, 0.0f, -1.0f) == 0.0f, "exp2 fog with a negative density");
    check(visibilityWorldUnits(7u, 1.0f, 1000.0f, 0.1f) == 0.0f, "an unknown mode gives no fog");
  }

  void colour() {
    check(srgbToLinear(0.0f) == 0.0f && srgbToLinear(1.0f) == 1.0f, "colour ends map to themselves");
    check(near(srgbToLinear(0.5f), 0.21404f, 1e-3f), "colour 0.5 in gamma is 0.214 linear");
    check(srgbToLinear(2.0f) == 1.0f && srgbToLinear(-1.0f) == 0.0f, "colour is clamped to 0-1");
  }

  void smoothing() {
    const float grey[3] = { 0.5f, 0.5f, 0.5f };
    const float red[3] = { 1.0f, 0.0f, 0.0f };
    Smoother s;
    s.update(1000.0f, grey, 1.0f / 60.0f, 0.25f, false);
    check(near(s.visibility(), 1000.0f, 1e-6f) && s.color[0] == 0.5f, "the first frame takes the fog as is");

    // One half-life later the extinction is halfway to the new fog's.
    for (int i = 0; i < 15; ++i) {
      s.update(250.0f, red, 1.0f / 60.0f, 0.25f, false);
    }
    check(near(1.0f / s.visibility(), 0.5f * (1.0f / 1000.0f + 1.0f / 250.0f), 1e-3f), "half-life in extinction");
    check(near(s.color[1], 0.25f, 1e-3f), "the colour follows at the same rate");

    // A fog that goes away fades out with its last colour, and ends as no fog.
    const float lastGreen = s.color[1];
    for (int i = 0; i < 600; ++i) {
      s.update(0.0f, grey, 1.0f / 60.0f, 0.25f, false);
    }
    check(s.visibility() == 0.0f, "a fog that is gone fades to no fog");
    check(s.color[1] == lastGreen, "a fading fog keeps its last colour");

    // A cut takes the new fog at once.
    s.update(500.0f, grey, 1.0f / 60.0f, 0.25f, true);
    check(near(s.visibility(), 500.0f, 1e-6f) && s.color[0] == 0.5f, "a cut takes the target at once");
  }
}

int main() {
  modes();
  noFog();
  colour();
  smoothing();
  if (g_failures == 0) {
    std::printf("test_numos_game_fog: all passed\n");
  }
  return g_failures == 0 ? 0 : 1;
}
