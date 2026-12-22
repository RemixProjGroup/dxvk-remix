// Checks the zone reader for a mod's USD (src/dxvk/rtx_render/rtx_zone_usd.cpp):
// - zones in folders below /RootNode/zones are found, in authored order;
// - the transform relative to /RootNode gives the centre and the rotated, scaled half axes;
// - every remix:zone:* attribute is read, and missing ones keep their defaults;
// - a prim without remix:zone:shape is a folder, an unknown shape or a flat zone is skipped, and a repeated name is
//   skipped;
// - a stage without the section gives no zones;
// - AssetReplacements keeps the zones of a walk and bumps the zone generation.

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

#include "rtx_render/rtx_asset_replacer.h"
#include "rtx_render/rtx_mod_usd.h"
#include "rtx_render/rtx_zone_usd.h"
#include "../../../src/util/log/log.h"

#include "../../../src/lssusd/usd_include_begin.h"
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/xform.h>
#include "../../../src/lssusd/usd_include_end.h"

namespace dxvk {
  Logger Logger::s_instance("test_zones_usd.log");
}

namespace {
  using namespace dxvk;

  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  bool approx(double a, double b, double tolerance = 1e-4) {
    return std::abs(a - b) <= tolerance;
  }

  template<typename T>
  void set(const pxr::UsdPrim& prim, const char* name, const pxr::SdfValueTypeName& type, const T& value) {
    prim.CreateAttribute(pxr::TfToken(name), type).Set(value);
  }

  pxr::UsdPrim zonePrim(const pxr::UsdStageRefPtr& stage, const char* path, const char* shape) {
    const pxr::UsdPrim prim = pxr::UsdGeomXform::Define(stage, pxr::SdfPath(path)).GetPrim();
    set(prim, "remix:zone:shape", pxr::SdfValueTypeNames->Token, pxr::TfToken(shape));
    return prim;
  }

  void reader() {
    const pxr::UsdStageRefPtr stage = pxr::UsdStage::CreateInMemory();
    // /RootNode's own transform is not part of a zone's place: zones are in the game's world coordinates.
    pxr::UsdGeomXform root = pxr::UsdGeomXform::Define(stage, pxr::SdfPath("/RootNode"));
    root.AddTranslateOp().Set(pxr::GfVec3d(1000.0, 0.0, 0.0));
    pxr::UsdGeomXform::Define(stage, pxr::SdfPath("/RootNode/zones"));
    pxr::UsdGeomXform folder = pxr::UsdGeomXform::Define(stage, pxr::SdfPath("/RootNode/zones/Valley"));
    folder.AddTranslateOp().Set(pxr::GfVec3d(0.0, 0.0, 100.0));

    // A box 20 x 10 x 4, turned 90 degrees about Z, at (500, 0, 100) through the folder.
    const pxr::UsdPrim fog = zonePrim(stage, "/RootNode/zones/Valley/ValleyFog", "box");
    pxr::UsdGeomXform fogXform(fog);
    fogXform.AddTranslateOp().Set(pxr::GfVec3d(500.0, 0.0, 0.0));
    fogXform.AddRotateZOp().Set(90.0f);
    fogXform.AddScaleOp().Set(pxr::GfVec3f(20.0f, 10.0f, 4.0f));
    set(fog, "remix:zone:edgeFade", pxr::SdfValueTypeNames->Float, 0.5f);
    set(fog, "remix:zone:priority", pxr::SdfValueTypeNames->Int, 3);
    set(fog, "remix:zone:world", pxr::SdfValueTypeNames->String, std::string("Commonwealth"));
    set(fog, "remix:zone:fog:enabled", pxr::SdfValueTypeNames->Bool, true);
    set(fog, "remix:zone:fog:mode", pxr::SdfValueTypeNames->Token, pxr::TfToken("replace"));
    set(fog, "remix:zone:fog:visibilityMeters", pxr::SdfValueTypeNames->Float, 25.0f);
    set(fog, "remix:zone:fog:color", pxr::SdfValueTypeNames->Color3f, pxr::GfVec3f(0.2f, 0.3f, 0.4f));
    set(fog, "remix:zone:fog:anisotropy", pxr::SdfValueTypeNames->Float, -0.2f);
    set(fog, "remix:zone:fog:glow", pxr::SdfValueTypeNames->Color3f, pxr::GfVec3f(1.0f, 0.0f, 0.0f));
    set(fog, "remix:zone:fog:roomLight", pxr::SdfValueTypeNames->Color3f, pxr::GfVec3f(0.0f, 0.5f, 0.0f));
    set(fog, "remix:zone:fog:daylight", pxr::SdfValueTypeNames->Token, pxr::TfToken("none"));

    // A sphere with every attribute left out, after the folder.
    const pxr::UsdPrim room = zonePrim(stage, "/RootNode/zones/Room", "ellipsoid");
    pxr::UsdGeomXform(room).AddScaleOp().Set(pxr::GfVec3f(6.0f, 6.0f, 6.0f));
    set(room, "remix:zone:fog:mode", pxr::SdfValueTypeNames->Token, pxr::TfToken("remove"));
    set(room, "remix:zone:fog:removeShare", pxr::SdfValueTypeNames->Float, 0.75f);
    set(room, "remix:zone:enabled", pxr::SdfValueTypeNames->Bool, false);

    // Skipped: an unknown shape, a flat zone, and a second zone named Room.
    zonePrim(stage, "/RootNode/zones/Odd", "cylinder");
    pxr::UsdGeomXform(zonePrim(stage, "/RootNode/zones/Flat", "box")).AddScaleOp().Set(pxr::GfVec3f(1.0f, 1.0f, 0.0f));
    zonePrim(stage, "/RootNode/zones/Later/Room", "box");
    // Skipped too: a place or a fog value that is not a finite number.
    pxr::UsdGeomXform(zonePrim(stage, "/RootNode/zones/NanPlace", "box")).AddTranslateOp()
      .Set(pxr::GfVec3d(std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0));
    set(zonePrim(stage, "/RootNode/zones/InfFog", "box"), "remix:zone:fog:visibilityMeters", pxr::SdfValueTypeNames->Float,
        std::numeric_limits<float>::infinity());
    // An empty folder and an inactive zone.
    pxr::UsdGeomXform::Define(stage, pxr::SdfPath("/RootNode/zones/Empty"));
    zonePrim(stage, "/RootNode/zones/Inactive", "box").SetActive(false);

    const std::vector<Zone> list = zones::readZones(stage, "test.usda");
    check(list.size() == 2, "reader: two zones");
    if (list.size() != 2) {
      return;
    }
    const Zone& a = list[0];
    check(a.name == "ValleyFog" && a.primPath == "/RootNode/zones/Valley/ValleyFog" && a.source == "test.usda", "reader: name, path, source");
    check(a.shape == ZoneShape::Box && a.freeStanding, "reader: box, free-standing");
    check(approx(a.center.x, 500.0) && approx(a.center.y, 0.0) && approx(a.center.z, 100.0), "reader: centre relative to /RootNode");
    // Rotated 90 degrees about Z: the X half axis (10 long) points along +Y, the Y half axis (5 long) along -X.
    check(approx(a.halfAxes[0].x, 0.0) && approx(a.halfAxes[0].y, 10.0), "reader: X half axis turned and scaled");
    check(approx(a.halfAxes[1].x, -5.0) && approx(a.halfAxes[1].y, 0.0), "reader: Y half axis turned and scaled");
    check(approx(a.halfAxes[2].z, 2.0), "reader: Z half axis scaled");
    check(a.edgeFade == 0.5f && a.priority == 3 && a.enabled && a.world == "Commonwealth", "reader: shape attributes");
    check(a.fog.enabled && a.fog.mode == ZoneFogMode::Replace && a.fog.visibilityMeters == 25.0f, "reader: fog mode and visibility");
    check(a.fog.color.z == 0.4f && a.fog.anisotropy == -0.2f && a.fog.glow.x == 1.0f && a.fog.roomLight.y == 0.5f, "reader: fog colours");
    check(a.fog.daylightNone, "reader: daylight none");

    const Zone& b = list[1];
    check(b.name == "Room" && b.shape == ZoneShape::Ellipsoid, "reader: the sphere comes second");
    check(approx(b.halfAxes[0].x, 3.0) && approx(b.halfAxes[1].y, 3.0) && approx(b.halfAxes[2].z, 3.0), "reader: sphere radius 3");
    check(!b.enabled && b.edgeFade == 0.3f && b.priority == 0 && b.world.empty(), "reader: defaults kept");
    check(!b.fog.enabled && b.fog.mode == ZoneFogMode::Remove && b.fog.removeShare == 0.75f, "reader: fog off by default");

    // Storage: a walk installs the zones and bumps the generation; clear removes them.
    AssetReplacements live;
    AssetReplacements scratch;
    const uint64_t before = AssetReplacements::zoneGeneration();
    scratch.setZones(std::vector<Zone>(list));
    AssetChanges changes;
    live.mergeFrom(std::move(scratch), changes);
    std::vector<Zone> out;
    live.appendZones(out);
    check(out.size() == 2 && AssetReplacements::zoneGeneration() != before, "storage: merged and generation bumped");
    AssetReplacements noWalk;
    live.mergeFrom(std::move(noWalk), changes);
    out.clear();
    live.appendZones(out);
    check(out.size() == 2, "storage: a walk without the zones section keeps them");
    live.clear();
    out.clear();
    live.appendZones(out);
    check(out.empty(), "storage: clear removes them");
  }

  void noSection() {
    const pxr::UsdStageRefPtr stage = pxr::UsdStage::CreateInMemory();
    pxr::UsdGeomXform::Define(stage, pxr::SdfPath("/RootNode/meshes"));
    check(zones::readZones(stage, "empty.usda").empty(), "no section: no zones");
    check(zones::readZones(pxr::UsdStageRefPtr(), "none").empty(), "no stage: no zones");
  }
}

int main() {
  dxvk::UsdMod::loadUsdPlugins();
  reader();
  noSection();
  if (g_failures != 0) {
    std::printf("test_zones_usd: %d check(s) failed\n", g_failures);
    return 1;
  }
  std::printf("test_zones_usd: all checks passed\n");
  return 0;
}
