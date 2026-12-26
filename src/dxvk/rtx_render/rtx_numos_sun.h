#pragma once

#include <algorithm>
#include <cmath>

#include "../../util/util_vector.h"

namespace dxvk {

  // A sun placed in NUMOS's sky by its angles, as rtx.atmosphere.sunElevation and sunRotation hold them.
  struct NumosSunAngles {
    float elevationDeg = 0.0f;
    float rotationDeg = 0.0f;
  };

  // The NUMOS sun angles of an engine-space direction towards the sun. The direction goes into NUMOS's Y-up frame as
  // NUMOS's own engineToYUp moves engine vectors (y and z swapped for a Z-up engine, then y negated with
  // rtx.atmosphere.flipUpAxis), and the angles invert NUMOS's sun direction (cos e sin a, sin e, cos e cos a).
  // Returns false for a zero or non-finite direction.
  inline bool numosSunAngles(const Vector3& towardSun, bool zUp, bool flipUpAxis, NumosSunAngles& angles) {
    Vector3 yUp = zUp ? Vector3(towardSun.x, towardSun.z, towardSun.y) : towardSun;
    if (flipUpAxis) {
      yUp.y = -yUp.y;
    }
    const float length = std::sqrt(yUp.x * yUp.x + yUp.y * yUp.y + yUp.z * yUp.z);
    if (!(length > 1e-8f) || !std::isfinite(length)) {
      return false;
    }
    constexpr float kDegrees = 180.0f / 3.14159265358979f;
    angles.elevationDeg = std::asin(std::clamp(yUp.y / length, -1.0f, 1.0f)) * kDegrees;
    float rotation = std::atan2(yUp.x, yUp.z) * kDegrees;
    angles.rotationDeg = rotation < 0.0f ? rotation + 360.0f : rotation;
    return true;
  }

}
