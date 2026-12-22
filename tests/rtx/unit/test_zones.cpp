// Checks the zone maths (src/dxvk/rtx_render/rtx_zone.h) and a zone's fog as a NUMOS fog volume (rtx_zone_fog.h):
// - box and ellipsoid weights: 1 inside, the smoothstep across the soft edge, 0 outside, also for a rotated zone;
// - the edge fade's lower clamp keeps a hard edge finite;
// - a zone with no extent has no inside;
// - a free-standing zone stays at the same place in the world while the game's render origin jumps;
// - "Only in world" counts a zone only while __world.id matches;
// - the order zones are applied in keeps equal priorities in list order;
// - the fog volume carries the render-space centre, the shape, the mode and clamped values.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_zone_fog.h"

namespace {
  using namespace dxvk;

  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  bool approx(double a, double b, double tolerance = 1e-5) {
    return std::abs(a - b) <= tolerance;
  }

  Zone boxZone(const Vector3d& center, const Vector3d& half, float edgeFade) {
    Zone zone;
    zone.shape = ZoneShape::Box;
    zone.center = center;
    zone.halfAxes[0] = Vector3d(half.x, 0.0, 0.0);
    zone.halfAxes[1] = Vector3d(0.0, half.y, 0.0);
    zone.halfAxes[2] = Vector3d(0.0, 0.0, half.z);
    zone.edgeFade = edgeFade;
    return zone;
  }

  void box() {
    const Vector3d c(10.0, 20.0, 30.0);
    const Zone zone = boxZone(c, Vector3d(2.0, 3.0, 4.0), 0.5f);
    check(approx(zones::weightAt(zone, c, c), 1.0), "box: full at the centre");
    check(approx(zones::weightAt(zone, c, c + Vector3d(2.0 * 0.4, 0.0, 0.0)), 1.0), "box: full inside the soft edge");
    check(approx(zones::weightAt(zone, c, c + Vector3d(0.0, 3.0 * 0.75, 0.0)), 0.5), "box: half in the middle of the soft edge");
    check(approx(zones::weightAt(zone, c, c + Vector3d(0.0, 0.0, 4.0)), 0.0), "box: 0 on the surface");
    check(approx(zones::weightAt(zone, c, c + Vector3d(0.0, 0.0, 4.5)), 0.0), "box: 0 outside");
    // A corner direction: the largest coordinate decides, so (0.7, 0.7, 0.7) of the size is still inside.
    check(approx(zones::weightAt(zone, c, c + Vector3d(2.0 * 0.45, 3.0 * 0.45, 4.0 * 0.45)), 1.0), "box: the largest coordinate decides");
    // smoothstep at a quarter: 1 - (3 t^2 - 2 t^3) with t = 0.25.
    const double t = 0.25;
    check(approx(zones::weightAt(zone, c, c + Vector3d(2.0 * 0.625, 0.0, 0.0)), 1.0 - t * t * (3.0 - 2.0 * t)), "box: the soft edge is a smoothstep");
  }

  void ellipsoid() {
    Zone zone = boxZone(Vector3d(0.0, 0.0, 0.0), Vector3d(5.0, 5.0, 5.0), 0.2f);
    zone.shape = ZoneShape::Ellipsoid;
    const Vector3d c = zone.center;
    check(approx(zones::weightAt(zone, c, Vector3d(3.0, 0.0, 0.0)), 1.0), "sphere: full inside");
    check(approx(zones::weightAt(zone, c, Vector3d(0.0, 4.5, 0.0)), 0.5), "sphere: half in the middle of the soft edge");
    // The same point along a diagonal: the length decides, not the largest coordinate.
    const double s = 4.5 / std::sqrt(3.0);
    check(approx(zones::weightAt(zone, c, Vector3d(s, s, s)), 0.5), "sphere: the length decides");
    check(approx(zones::weightAt(zone, c, Vector3d(4.0, 4.0, 0.0)), 0.0), "sphere: a box corner is outside");

    // A flat ellipsoid: 10 wide, 1 high.
    zone.halfAxes[0] = Vector3d(10.0, 0.0, 0.0);
    zone.halfAxes[1] = Vector3d(0.0, 1.0, 0.0);
    check(approx(zones::weightAt(zone, c, Vector3d(7.0, 0.0, 0.0)), 1.0), "ellipsoid: full along the long axis");
    check(approx(zones::weightAt(zone, c, Vector3d(0.0, 1.5, 0.0)), 0.0), "ellipsoid: outside along the short axis");
  }

  void rotated() {
    // A box 4 long and 1 wide, turned 45 degrees about Z.
    const double r = std::sqrt(0.5);
    Zone zone = boxZone(Vector3d(100.0, 0.0, 0.0), Vector3d(1.0, 1.0, 1.0), 0.1f);
    zone.halfAxes[0] = Vector3d(4.0 * r, 4.0 * r, 0.0);
    zone.halfAxes[1] = Vector3d(-r, r, 0.0);
    const Vector3d c = zone.center;
    check(approx(zones::weightAt(zone, c, c + Vector3d(3.0 * r, 3.0 * r, 0.0)), 1.0), "rotated: inside along the turned long axis");
    check(approx(zones::weightAt(zone, c, c + Vector3d(3.0, 0.0, 0.0)), 0.0), "rotated: outside along the world X axis");
    Vector3d q;
    check(zones::toUnit(zone, c, c + zone.halfAxes[1], q) && approx(q.x, 0.0) && approx(q.y, 1.0) && approx(q.z, 0.0),
          "rotated: a half axis maps to the unit axis");
  }

  void edges() {
    // edgeFade 0 is clamped to 1e-3: a hard but finite edge.
    const Zone zone = boxZone(Vector3d(0.0, 0.0, 0.0), Vector3d(1.0, 1.0, 1.0), 0.0f);
    check(approx(zones::weightAt(zone, zone.center, Vector3d(0.99, 0.0, 0.0)), 1.0), "hard edge: full just inside");
    check(approx(zones::weightAt(zone, zone.center, Vector3d(1.001, 0.0, 0.0)), 0.0), "hard edge: 0 just outside");
    const float mid = zones::weightAt(zone, zone.center, Vector3d(0.9995, 0.0, 0.0));
    check(std::isfinite(mid) && approx(mid, 0.5, 1e-3), "hard edge: finite and halfway in its thin edge");

    // edgeFade 1: the weight falls from the centre on.
    const Zone soft = boxZone(Vector3d(0.0, 0.0, 0.0), Vector3d(1.0, 1.0, 1.0), 1.0f);
    check(approx(zones::weightAt(soft, soft.center, Vector3d(0.5, 0.0, 0.0)), 0.5), "full fade: half at half the size");

    // No extent: never inside.
    Zone flat = boxZone(Vector3d(0.0, 0.0, 0.0), Vector3d(1.0, 1.0, 0.0), 0.3f);
    check(zones::weightAt(flat, flat.center, flat.center) == 0.0f, "flat zone: no inside");
  }

  void origin() {
    // A free-standing zone far out in a large world; the game renders around an origin that jumps.
    Zone zone = boxZone(Vector3d(100000.0, 5.0, 200000.0), Vector3d(50.0, 50.0, 50.0), 0.3f);
    const Vector3d cameraWorld(100040.0, 5.0, 200010.0);
    const Vector3d origins[] = { Vector3d(0.0, 0.0, 0.0), Vector3d(99000.0, 0.0, 199000.0), Vector3d(100512.0, -64.0, 200256.0) };
    const float expected = zones::weightAt(zone, zone.center, cameraWorld);
    check(expected > 0.0f && expected < 1.0f, "origin: the camera stands in the soft edge");
    for (const Vector3d& o : origins) {
      const Vector3d center = zones::renderCenter(zone, &o);
      const Vector3d cameraRender = cameraWorld - o;
      check(approx(zones::weightAt(zone, center, cameraRender), expected, 1e-6), "origin: same weight for every origin");
      check(approx(center.x + o.x, zone.center.x) && approx(center.z + o.z, zone.center.z), "origin: render centre + origin is the world centre");
      // The fog volume, in float, lands within float precision of the render-space centre.
      const numos::FogVolume v = zones::toFogVolume(zone, center);
      check(approx(v.center.x, center.x, 1e-2) && approx(v.center.z, center.z, 1e-2), "origin: fog volume at the render centre");
    }
    check(approx(zones::renderCenter(zone, nullptr).x, zone.center.x), "origin: none published, nothing subtracted");
    zone.freeStanding = false;
    const Vector3d o(5000.0, 0.0, 0.0);
    check(approx(zones::renderCenter(zone, &o).x, zone.center.x), "origin: an attached zone is in render space already");
  }

  void world() {
    const std::string interior = "SanctuaryHillsHouse01";
    const std::string exterior = "Commonwealth";
    check(zones::countsInWorld("", nullptr), "world: no world set counts without __world.id");
    check(zones::countsInWorld("", &exterior), "world: no world set counts everywhere");
    check(!zones::countsInWorld(interior, nullptr), "world: a zone tied to a world waits for __world.id");
    check(!zones::countsInWorld(interior, &exterior), "world: skipped while __world.id differs");
    check(zones::countsInWorld(interior, &interior), "world: counts while __world.id matches");
  }

  void order() {
    std::vector<Zone> list(4);
    list[0].name = "a"; list[0].priority = 2;
    list[1].name = "b"; list[1].priority = 0;
    list[2].name = "c"; list[2].priority = 2;
    list[3].name = "d"; list[3].priority = -1;
    std::stable_sort(list.begin(), list.end(), zones::appliedBefore);
    check(list[0].name == "d" && list[1].name == "b" && list[2].name == "a" && list[3].name == "c",
          "order: lowest priority first, equal priorities in list order");
  }

  void fogVolume() {
    Zone zone = boxZone(Vector3d(1.0, 2.0, 3.0), Vector3d(4.0, 5.0, 6.0), 1.7f);
    zone.shape = ZoneShape::Ellipsoid;
    zone.fog.enabled = true;
    zone.fog.mode = ZoneFogMode::Remove;
    zone.fog.removeShare = 1.5f;
    zone.fog.visibilityMeters = -3.0f;
    zone.fog.anisotropy = 2.0f;
    zone.fog.color = Vector3(0.1f, 0.2f, 0.3f);
    zone.fog.glow = Vector3(1.0f, 0.5f, 0.0f);
    zone.fog.roomLight = Vector3(0.0f, 0.25f, 0.5f);
    const numos::FogVolume v = zones::toFogVolume(zone, Vector3d(7.0, 8.0, 9.0));
    check(v.center.x == 7.0f && v.center.y == 8.0f && v.center.z == 9.0f, "fog: the render-space centre");
    check(v.halfAxisX.x == 4.0f && v.halfAxisY.y == 5.0f && v.halfAxisZ.z == 6.0f, "fog: the half axes");
    check(v.shape == numos::FogVolume::Ellipsoid, "fog: the shape");
    check(v.blend == numos::FogVolume::Subtract, "fog: keep fog out is NUMOS's Subtract");
    check(v.softness == 1.0f && v.subtractShare == 1.0f, "fog: edge fade and share clamped to 1");
    check(v.visibilityMeters > 0.0f, "fog: visibility stays positive");
    check(approx(v.anisotropy, 0.95f), "fog: anisotropy clamped");
    check(v.albedo.y == 0.2f && v.emission.x == 1.0f && v.ambient.z == 0.5f, "fog: colour, glow and room light");
    zone.fog.mode = ZoneFogMode::Replace;
    check(zones::toFogVolume(zone, zone.center).blend == numos::FogVolume::Replace, "fog: replace");
    zone.fog.mode = ZoneFogMode::Add;
    check(zones::toFogVolume(zone, zone.center).blend == numos::FogVolume::Add, "fog: add");
  }
}

int main() {
  box();
  ellipsoid();
  rotated();
  edges();
  origin();
  world();
  order();
  fogVolume();
  if (g_failures != 0) {
    std::printf("test_zones: %d check(s) failed\n", g_failures);
    return 1;
  }
  std::printf("test_zones: all checks passed\n");
  return 0;
}
