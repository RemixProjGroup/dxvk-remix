#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace dxvk {

  // Vertices a shader hides. Some vertex shaders hide vertices by writing a clip position that does not come from the
  // transform, such as a fixed point in front of the near plane. The world-space replay would store that point as a
  // world position. The replay therefore scales the matrix that places the draw by kHiddenTagScale, so every vertex
  // the transform places comes out with clip w equal to the scale, and its position, x, y and z over w, is unchanged.
  // A vertex whose w differs did not come from the transform alone, and the capture writes kHiddenVertexMarker as its
  // position. The marker is a NaN in x, which makes the ray tracing geometry treat every triangle using the vertex as
  // inactive. See documentation/WorldSpaceShaderCapture.md, "Vertices a shader hides".

  // A power of two, so scaling the matrix and dividing by w round nothing.
  constexpr float kHiddenTagScale = 2.f;

  // The relative difference of w from the scale above which a vertex counts as hidden. A skinned vertex's bone
  // weights can sum to slightly more or less than one, which scales its w by the same amount.
  constexpr float kHiddenTagTolerance = 1e-3f;

  // The bits the capture writes into each position component of a hidden vertex: a quiet NaN that differs from the
  // capture check's marker.
  constexpr uint32_t kHiddenVertexMarker = 0x7fc0deadu;

  // True when a replayed vertex with clip w did not come from the transform scaled by tagW. A NaN w counts as placed,
  // as the comparison in the capture shader does.
  inline bool isHiddenClipW(float w, float tagW) {
    return tagW > 0.f && std::abs(w - tagW) > kHiddenTagTolerance * tagW;
  }

  // A set of float constant registers c0 to c255, one bit each.
  using CaptureRegisterMask = std::array<uint64_t, 4>;

  // Whether a replayed draw is tagged. Only a shader whose position output reads float constants other than the ones
  // the replay replaces can compute a position without the transform, such as a hide test against a region. The
  // others are left untagged, since a tagged draw's geometry may be rebuilt instead of refit.
  inline bool hiddenTagWanted(bool positionAnalyzed, const CaptureRegisterMask& positionRegisters,
                              const CaptureRegisterMask& replacedRegisters) {
    if (!positionAnalyzed) {
      return true;
    }
    for (size_t i = 0; i < positionRegisters.size(); ++i) {
      if (positionRegisters[i] & ~replacedRegisters[i]) {
        return true;
      }
    }
    return false;
  }

}
