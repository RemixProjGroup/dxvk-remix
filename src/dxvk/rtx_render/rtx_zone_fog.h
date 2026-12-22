#pragma once

// A zone's fog as a NUMOS v3 haze fog volume (numos::FogVolume), in render space. Kept apart from rtx_zone.h so
// NUMOS's types stay out of the headers that store zones. Checked offline by tests/rtx/unit/test_zones.cpp.

#include <algorithm>

#include "numos/renderer.h"

#include "rtx_zone.h"

namespace dxvk {
  namespace zones {

    // renderCenter: the zone's centre in render space this frame (zones::renderCenter).
    inline numos::FogVolume toFogVolume(const Zone& zone, const Vector3d& renderCenter) {
      const auto toNumos = [](const Vector3d& v) {
        return numos::Vector3(float(v.x), float(v.y), float(v.z));
      };
      const auto toNumosF = [](const Vector3& v) {
        return numos::Vector3(v.x, v.y, v.z);
      };
      numos::FogVolume v;
      v.center = toNumos(renderCenter);
      v.halfAxisX = toNumos(zone.halfAxes[0]);
      v.halfAxisY = toNumos(zone.halfAxes[1]);
      v.halfAxisZ = toNumos(zone.halfAxes[2]);
      v.shape = zone.shape == ZoneShape::Box ? numos::FogVolume::Box : numos::FogVolume::Ellipsoid;
      switch (zone.fog.mode) {
      case ZoneFogMode::Add: v.blend = numos::FogVolume::Add; break;
      case ZoneFogMode::Remove: v.blend = numos::FogVolume::Subtract; break;
      case ZoneFogMode::Replace: v.blend = numos::FogVolume::Replace; break;
      }
      v.softness = std::clamp(zone.edgeFade, 0.0f, 1.0f);
      v.visibilityMeters = std::max(zone.fog.visibilityMeters, 0.01f);
      v.subtractShare = std::clamp(zone.fog.removeShare, 0.0f, 1.0f);
      v.albedo = toNumosF(zone.fog.color);
      v.anisotropy = std::clamp(zone.fog.anisotropy, -0.95f, 0.95f);
      v.emission = toNumosF(zone.fog.glow);
      v.ambient = toNumosF(zone.fog.roomLight);
      return v;
    }

  }  // namespace zones
}  // namespace dxvk
