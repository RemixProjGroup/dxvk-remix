#pragma once

#include <string>
#include <vector>

#include "rtx_zone.h"

#include "../../lssusd/usd_include_begin.h"
#include <pxr/usd/usd/stage.h>
#include "../../lssusd/usd_include_end.h"

namespace dxvk {
  namespace zones {

    // The section of a mod's USD that holds its free-standing zones.
    inline constexpr const char* kZonesSectionPath = "/RootNode/zones";

    // Reads the zones under /RootNode/zones (documentation/RemixZones.md, "In the mod's USD file"). A zone is any
    // active prim there with a remix:zone:shape attribute. Prims without one are folders and are searched below.
    // source names the mod file in messages and in the menu.
    std::vector<Zone> readZones(const pxr::UsdStageRefPtr& stage, const std::string& source);

  }  // namespace zones
}  // namespace dxvk
