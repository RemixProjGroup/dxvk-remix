#pragma once

// The game's fixed-function fog as a fog for NUMOS's v3 haze (rtx.numos.gameFogInHaze, RtxNumos::beginFrame).
// Plain functions with no Remix types, so tests/rtx/unit/test_numos_game_fog.cpp checks them offline.
//
// The haze's fog is an exponential medium: transmittance exp(-sigma d), visibility V = ln(50) / sigma (contrast
// down to 2 %). A fixed-function fog is matched at the distance where it covers half the surface colour, d50:
//   linear  f = (end - d) * scale (scale = 1 / (end - start))  ->  d50 = end - 0.5 / scale
//   exp     f = exp(-density d)                                 ->  d50 = ln 2 / density
//   exp2    f = exp(-(density d)^2)                             ->  d50 = sqrt(ln 2) / density
// so V = d50 ln 50 / ln 2 (about 5.64 d50). Distances stay in the game's world units; NUMOS converts them with
// its haze scale like every other host length. The colour is the fog colour (gamma) in linear light.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dxvk {
  namespace numos_game_fog {

    // D3DFOGMODE values (frontend::FogMode takes the same).
    enum class Mode : uint32_t { None = 0, Exp = 1, Exp2 = 2, Linear = 3 };

    constexpr float kLn2 = 0.69314718f;
    constexpr float kLn50 = 3.91202301f;

    // The haze visibility in world units that matches the fog, 0 for none (fog off, or values that describe no fog).
    inline float visibilityWorldUnits(uint32_t mode, float scale, float end, float density) {
      float d50 = 0.0f;
      switch (Mode(mode)) {
      case Mode::Linear:
        if (!(scale > 0.0f) || !std::isfinite(scale) || !(end > 0.0f) || !std::isfinite(end)) {
          return 0.0f;
        }
        // A fog that starts past the camera still reaches half at end - 0.5 / scale; one that is half
        // opaque already at the camera (a start far behind it) is held at a tiny but finite distance.
        d50 = std::max(end - 0.5f / scale, end * 1e-3f);
        break;
      case Mode::Exp:
        d50 = density > 0.0f ? kLn2 / density : 0.0f;
        break;
      case Mode::Exp2:
        d50 = density > 0.0f ? std::sqrt(kLn2) / density : 0.0f;
        break;
      default:
        return 0.0f;
      }
      if (!(d50 > 0.0f) || !std::isfinite(d50)) {
        return 0.0f;
      }
      return d50 * (kLn50 / kLn2);
    }

    inline float srgbToLinear(float c) {
      c = std::min(std::max(c, 0.0f), 1.0f);
      return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }

    // The fog smoothed over time in extinction (1 / visibility), so a fog that comes or goes fades instead of
    // popping, and colour with it. A cut (camera cut, new world) takes the target as is.
    struct Smoother {
      float extinction = 0.0f;  // 1 / world units
      float color[3] = { 1.0f, 1.0f, 1.0f };
      bool valid = false;

      void update(float visibility, const float targetColor[3], float deltaSeconds, float halfLifeSeconds, bool cut) {
        const float target = visibility > 0.0f ? 1.0f / visibility : 0.0f;
        const bool hasColor = visibility > 0.0f;
        if (!valid || cut || !(halfLifeSeconds > 0.0f)) {
          extinction = target;
          if (hasColor) {
            for (int i = 0; i < 3; ++i) color[i] = targetColor[i];
          }
          valid = true;
          return;
        }
        const float k = 1.0f - std::exp2(-std::max(deltaSeconds, 0.0f) / halfLifeSeconds);
        extinction += (target - extinction) * k;
        if (hasColor) {
          for (int i = 0; i < 3; ++i) color[i] += (targetColor[i] - color[i]) * k;
        }
      }

      // The smoothed visibility in world units, 0 once the fog has faded to nothing (thinner than 1e-6 per unit).
      float visibility() const {
        return extinction > 1e-6f ? 1.0f / extinction : 0.0f;
      }
    };

  }
}
