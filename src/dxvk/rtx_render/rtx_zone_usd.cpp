#include "rtx_zone_usd.h"

#include <cmath>
#include <unordered_set>

#include "../../util/log/log.h"
#include "../../util/util_string.h"

#include "../../lssusd/usd_include_begin.h"
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include "../../lssusd/usd_include_end.h"

namespace dxvk {
  namespace zones {

    namespace {

      const pxr::TfToken kShape("remix:zone:shape");
      const pxr::TfToken kEdgeFade("remix:zone:edgeFade");
      const pxr::TfToken kPriority("remix:zone:priority");
      const pxr::TfToken kEnabled("remix:zone:enabled");
      const pxr::TfToken kWorld("remix:zone:world");
      const pxr::TfToken kFogEnabled("remix:zone:fog:enabled");
      const pxr::TfToken kFogMode("remix:zone:fog:mode");
      const pxr::TfToken kFogVisibility("remix:zone:fog:visibilityMeters");
      const pxr::TfToken kFogRemoveShare("remix:zone:fog:removeShare");
      const pxr::TfToken kFogColor("remix:zone:fog:color");
      const pxr::TfToken kFogAnisotropy("remix:zone:fog:anisotropy");
      const pxr::TfToken kFogGlow("remix:zone:fog:glow");
      const pxr::TfToken kFogRoomLight("remix:zone:fog:roomLight");
      const pxr::TfToken kFogDaylight("remix:zone:fog:daylight");

      // Reads an authored attribute value of type T into out.
      // Returns false, leaving out unchanged, when the attribute is missing, has no value or has another type.
      template<typename T>
      bool readValue(const pxr::UsdPrim& prim, const pxr::TfToken& name, T& out) {
        const pxr::UsdAttribute attr = prim.GetAttribute(name);
        if (!attr.IsValid() || !attr.HasValue()) {
          return false;
        }
        return attr.Get<T>(&out);
      }

      // Reads a token attribute, also accepting a string for hand-written files.
      bool readText(const pxr::UsdPrim& prim, const pxr::TfToken& name, std::string& out) {
        pxr::TfToken token;
        if (readValue(prim, name, token)) {
          out = token.GetString();
          return true;
        }
        return readValue(prim, name, out);
      }

      void readColor(const pxr::UsdPrim& prim, const pxr::TfToken& name, Vector3& out) {
        pxr::GfVec3f value;
        if (readValue(prim, name, value)) {
          out = Vector3(value[0], value[1], value[2]);
        }
      }

      // False when a number that reaches the fog is nan or inf: one such value would spread through the haze.
      bool isFinite(const Zone& zone) {
        const auto finite = [](const auto& v) {
          return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        const ZoneFog& fog = zone.fog;
        return finite(zone.center) && finite(zone.halfAxes[0]) && finite(zone.halfAxes[1]) && finite(zone.halfAxes[2]) &&
          std::isfinite(zone.edgeFade) && std::isfinite(fog.visibilityMeters) && std::isfinite(fog.removeShare) &&
          finite(fog.color) && std::isfinite(fog.anisotropy) && finite(fog.glow) && finite(fog.roomLight);
      }

      bool readZone(const pxr::UsdPrim& prim, const pxr::UsdPrim& rootNode, pxr::UsdGeomXformCache& xformCache,
                    const std::string& source, Zone& zone) {
        const std::string path = prim.GetPath().GetString();
        std::string shape;
        readText(prim, kShape, shape);
        if (shape == "box") {
          zone.shape = ZoneShape::Box;
        } else if (shape == "ellipsoid") {
          zone.shape = ZoneShape::Ellipsoid;
        } else {
          Logger::warn(str::format("Zones: ", path, " has the unknown shape \"", shape, "\" (box or ellipsoid) and was not loaded."));
          return false;
        }

        zone.name = prim.GetName().GetString();
        zone.primPath = path;
        zone.source = source;

        // The zone is the unit cube or sphere of size 1 under its transform, taken relative to /RootNode so it is
        // in the game's world coordinates. USD matrices transform row vectors: rows 0 to 2 are the images of the
        // three axes and row 3 is the position.
        bool resetsXformStack = false;
        const pxr::GfMatrix4d m = xformCache.ComputeRelativeTransform(prim, rootNode, &resetsXformStack);
        for (int axis = 0; axis < 3; ++axis) {
          zone.halfAxes[axis] = Vector3d(m[axis][0], m[axis][1], m[axis][2]) * 0.5;
        }
        zone.center = Vector3d(m[3][0], m[3][1], m[3][2]);
        zone.freeStanding = true;

        Vector3d q;
        if (!toUnit(zone, zone.center, zone.center, q)) {
          Logger::warn(str::format("Zones: ", path, " has no size (its transform scales it flat) and was not loaded."));
          return false;
        }

        readValue(prim, kEdgeFade, zone.edgeFade);
        zone.edgeFade = std::clamp(zone.edgeFade, 0.0f, 1.0f);
        int priority = 0;
        if (readValue(prim, kPriority, priority)) {
          zone.priority = priority;
        }
        readValue(prim, kEnabled, zone.enabled);
        readValue(prim, kWorld, zone.world);

        ZoneFog& fog = zone.fog;
        readValue(prim, kFogEnabled, fog.enabled);
        std::string mode;
        if (readText(prim, kFogMode, mode)) {
          if (mode == "add") {
            fog.mode = ZoneFogMode::Add;
          } else if (mode == "remove") {
            fog.mode = ZoneFogMode::Remove;
          } else if (mode == "replace") {
            fog.mode = ZoneFogMode::Replace;
          } else {
            Logger::warn(str::format("Zones: ", path, " has the unknown fog mode \"", mode, "\" (add, remove or replace). Its fog is off."));
            fog.enabled = false;
          }
        }
        readValue(prim, kFogVisibility, fog.visibilityMeters);
        readValue(prim, kFogRemoveShare, fog.removeShare);
        readColor(prim, kFogColor, fog.color);
        readValue(prim, kFogAnisotropy, fog.anisotropy);
        readColor(prim, kFogGlow, fog.glow);
        readColor(prim, kFogRoomLight, fog.roomLight);
        std::string daylight;
        if (readText(prim, kFogDaylight, daylight)) {
          fog.daylightNone = daylight == "none";
        }
        if (!isFinite(zone)) {
          Logger::warn(str::format("Zones: ", path, " has a value that is not a finite number and was not loaded."));
          return false;
        }
        return true;
      }

    }  // namespace

    std::vector<Zone> readZones(const pxr::UsdStageRefPtr& stage, const std::string& source) {
      std::vector<Zone> result;
      if (!stage) {
        return result;
      }
      const pxr::UsdPrim section = stage->GetPrimAtPath(pxr::SdfPath(kZonesSectionPath));
      if (!section.IsValid()) {
        return result;
      }
      const pxr::UsdPrim rootNode = section.GetParent();
      pxr::UsdGeomXformCache xformCache;
      std::unordered_set<std::string> names;

      // Depth first in authored order, so the list keeps the file's order (the order equal priorities apply in).
      std::vector<pxr::UsdPrim> pending;
      const auto pushChildren = [&pending](const pxr::UsdPrim& prim) {
        const size_t start = pending.size();
        for (const pxr::UsdPrim& child : prim.GetFilteredChildren(pxr::UsdPrimIsActive)) {
          pending.push_back(child);
        }
        std::reverse(pending.begin() + start, pending.end());
      };
      pushChildren(section);
      while (!pending.empty()) {
        const pxr::UsdPrim prim = pending.back();
        pending.pop_back();
        if (!prim.HasAttribute(kShape)) {
          pushChildren(prim);
          continue;
        }
        Zone zone;
        if (!readZone(prim, rootNode, xformCache, source, zone)) {
          continue;
        }
        if (!names.insert(zone.name).second) {
          Logger::warn(str::format("Zones: ", zone.primPath, " has the same name as another zone in ", source,
                                   ". Zones are told apart by name, so it was not loaded."));
          continue;
        }
        result.push_back(std::move(zone));
      }
      if (!result.empty()) {
        Logger::info(str::format("Zones: ", result.size(), " zone(s) under ", kZonesSectionPath, " in ", source, "."));
      }
      return result;
    }

  }  // namespace zones
}  // namespace dxvk
