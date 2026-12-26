#pragma once

#include <cmath>
#include <cstdint>

namespace dxvk {

  // The depth self-check's comparison of one sampled pixel. See documentation/DepthSelfCheck.md.
  struct DepthCheckCounts {
    uint32_t samples = 0;
    // Neither the game's depth buffer nor the path tracer has a surface at the pixel.
    uint32_t bothEmpty = 0;
    // The game drew a surface that the path tracer does not have: a missing object.
    uint32_t gameOnly = 0;
    // The path tracer has a surface where the game's depth buffer is empty: an extra or misplaced object.
    uint32_t pathTracedOnly = 0;
    uint32_t bothHit = 0;
    // Of bothHit, the pixels whose two view depths differ by more than the tolerance.
    uint32_t disagree = 0;
  };

  // The view depth of a D3D depth buffer value, for a projection that writes view z to clip w and z * zScale + zOffset
  // to clip z.
  inline float depthBufferToViewZ(float depth, float zScale, float zOffset) {
    return zOffset / (depth - zScale);
  }

  // Adds one sampled pixel and returns the ratio of the path-traced view depth to the game's when both have a surface.
  // Returns 0 otherwise.
  // gameDepth is the game's depth buffer value (1 is empty), pathTracedViewZ the path tracer's first-hit view depth
  // (missViewZ or above, or not finite, is empty).
  inline float addDepthCheckSample(DepthCheckCounts& counts, float gameDepth, float pathTracedViewZ, float missViewZ,
                                   float zScale, float zOffset, float tolerance) {
    ++counts.samples;
    const bool gameHit = std::isfinite(gameDepth) && gameDepth < 1.f - 1e-6f;
    const float traced = std::abs(pathTracedViewZ);
    const bool tracedHit = std::isfinite(traced) && traced < 0.999f * missViewZ;
    if (!gameHit && !tracedHit) {
      ++counts.bothEmpty;
      return 0.f;
    }
    if (!tracedHit) {
      ++counts.gameOnly;
      return 0.f;
    }
    if (!gameHit) {
      ++counts.pathTracedOnly;
      return 0.f;
    }
    ++counts.bothHit;
    const float gameViewZ = std::abs(depthBufferToViewZ(gameDepth, zScale, zOffset));
    if (!std::isfinite(gameViewZ) || gameViewZ <= 0.f) {
      ++counts.disagree;
      return 0.f;
    }
    const float ratio = traced / gameViewZ;
    if (std::abs(ratio - 1.f) > tolerance) {
      ++counts.disagree;
    }
    return ratio;
  }

}
