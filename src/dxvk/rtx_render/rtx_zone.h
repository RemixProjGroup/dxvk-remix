#pragma once

// Zones (documentation/RemixZones.md): authored places, a box or an ellipsoid with a soft edge, a priority and a
// name, that control what other systems do there. This header holds the zone itself and its maths, with no Remix
// state, so tests/rtx/unit/test_zones.cpp checks them offline. ZoneManager (rtx_zone_manager.h) keeps the list.
//
// Zones come from a mod's USD (/RootNode/zones). Their one effect is fog in the place: a NUMOS v3 haze fog volume
// (rtx_zone_fog.h).
//
// Coordinates. A free-standing zone is authored in the game's world coordinates. Rendering happens in render space,
// the space of what the game sends: for a game that renders around a moving origin (rtx.worldOrigin.enable,
// __mcrtx.world_origin.*), render position = world position - origin. So the origin is subtracted from the zone's
// centre each frame, in double precision, before anything else uses it (docs/LargeWorldPrecision.md, section 3).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include "../../util/util_vector.h"

namespace dxvk {

  enum class ZoneShape : uint32_t {
    Box = 0,
    Ellipsoid = 1,  // a sphere is an ellipsoid with equal sides
  };

  // What a zone does to the fog. The same order as numos::FogVolume::Blend.
  enum class ZoneFogMode : uint32_t {
    Add = 0,      // adds its fog to the fog around it
    Remove = 1,   // keeps a share of the fog out ("Keep fog out")
    Replace = 2,  // replaces the fog with its own
  };

  // "In this place": the zone's fog (remix:zone:fog:*).
  struct ZoneFog {
    bool enabled = false;
    ZoneFogMode mode = ZoneFogMode::Add;
    float visibilityMeters = 60.0f;  // Add and Replace: how far one sees through it (2 % contrast)
    float removeShare = 1.0f;        // Remove: the share of the fog kept out, 0 to 1
    Vector3 color { 0.9f, 0.9f, 0.9f };  // how much of each colour it scatters (dark values give smoke)
    float anisotropy = 0.3f;         // forward glow toward lamps and the sun, -0.95 to 0.95
    Vector3 glow { 0.0f, 0.0f, 0.0f };       // light the fog gives off, radiance per metre of its fog
    Vector3 roomLight { 0.0f, 0.0f, 0.0f };  // even light in the fog, standing in for light bounced around a room
    bool daylightNone = false;       // "Daylight: None". Read from the mod but not used by the fog yet.
  };

  struct Zone {
    std::string name;      // the prim's name: unique in a mod, shown in the menu
    std::string primPath;  // where it was authored, for the menu and messages
    std::string source;    // the mod file it came from
    ZoneShape shape = ZoneShape::Box;
    // The shape: its centre and three half axes (size and rotation). Free-standing zones: world coordinates.
    Vector3d center { 0.0, 0.0, 0.0 };
    Vector3d halfAxes[3] = { Vector3d { 0.5, 0.0, 0.0 }, Vector3d { 0.0, 0.5, 0.0 }, Vector3d { 0.0, 0.0, 0.5 } };
    // Authored at fixed world coordinates: the world origin is subtracted (see the top of this file).
    bool freeStanding = true;
    float edgeFade = 0.3f;   // the soft edge's width, as a share of the size, 0 to 1
    int32_t priority = 0;    // higher is applied later and wins where zones overlap
    bool enabled = true;
    std::string world;       // "Only in world": counts only while the game value __world.id equals it. Empty: always
    ZoneFog fog;
  };

  namespace zones {

    // The game value that names the world or cell the game shows (set by a game plugin; documentation/RemixZones.md).
    inline constexpr const char* kWorldIdGameValue = "__world.id";

    // A zone with "Only in world" set counts only while the game reports that world. Without a world set it always
    // counts. worldId is the game value __world.id, or null while nobody has set it: a zone tied to a world then does
    // not count, since the game has not said which world is showing.
    inline bool countsInWorld(const std::string& zoneWorld, const std::string* worldId) {
      return zoneWorld.empty() || (worldId != nullptr && *worldId == zoneWorld);
    }

    // The zone's centre in render space this frame: the world origin subtracted from a free-standing zone, in double.
    // origin is the game's render origin (render position + origin = world position), or null when it publishes none.
    inline Vector3d renderCenter(const Zone& zone, const Vector3d* origin) {
      if (zone.freeStanding && origin != nullptr) {
        return zone.center - *origin;
      }
      return zone.center;
    }

    // The point taken into the zone's unit shape: q with p = centre + halfAxes * q. False for a zone with no extent.
    inline bool toUnit(const Zone& zone, const Vector3d& center, const Vector3d& p, Vector3d& q) {
      const Vector3d& a = zone.halfAxes[0];
      const Vector3d& b = zone.halfAxes[1];
      const Vector3d& c = zone.halfAxes[2];
      const double det = dot(a, cross(b, c));
      if (!(std::abs(det) > 1e-18)) {
        return false;
      }
      // Rows of the inverse of the matrix whose columns are a, b, c.
      const Vector3d d = p - center;
      q = Vector3d(dot(cross(b, c), d), dot(cross(c, a), d), dot(cross(a, b), d)) * (1.0 / det);
      return true;
    }

    // How far out a unit-shape point lies: 1 on the zone's surface. Box: the largest coordinate; ellipsoid: the length.
    inline double unitRadius(ZoneShape shape, const Vector3d& q) {
      return shape == ZoneShape::Box ? std::max(std::abs(q.x), std::max(std::abs(q.y), std::abs(q.z))) : length(q);
    }

    // 1 inside, fading to 0 across the soft edge, 0 outside: the same formula NUMOS's haze uses for a fog volume
    // (hazeVolumeWeight), so the "inside" number and the fog's edge line up exactly.
    inline float weightAt(const Zone& zone, const Vector3d& center, const Vector3d& p) {
      Vector3d q;
      if (!toUnit(zone, center, p, q)) {
        return 0.0f;
      }
      const double r = unitRadius(zone.shape, q);
      const double soft = std::clamp(double(zone.edgeFade), 1e-3, 1.0);
      const double t = std::clamp((r - (1.0 - soft)) / soft, 0.0, 1.0);
      return float(1.0 - t * t * (3.0 - 2.0 * t));
    }

    // The order zones are applied in: lowest priority first; equal priorities keep their list order.
    inline bool appliedBefore(const Zone& a, const Zone& b) {
      return a.priority < b.priority;
    }

  }  // namespace zones

}  // namespace dxvk
