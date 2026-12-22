#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include "rtx_option.h"
#include "rtx_zone.h"

namespace numos {
  struct FogVolume;
}

namespace dxvk {

  struct AssetReplacer;

  // Keeps the zones of the loaded mods (documentation/RemixZones.md) and works out each frame which of them count,
  // where they sit in render space and how far inside the camera is. Owned by SceneManager.
  class ZoneManager {
    friend class ImGUI;
  public:
    RTX_OPTION("rtx.zones", bool, enable, false,
               "Turns on zones: places a mod marks out in its USD (/RootNode/zones), a box or an ellipsoid with a soft edge, "
               "that change what Remix does there. A zone can add fog, keep fog out or replace the fog in its place, "
               "which needs the NUMOS sky (rtx.skyMode 1) with the v3 haze. Zones cost GPU time only where they are in view.");
    RTX_OPTION_FLAG("rtx.zones", bool, showOutlines, false, RtxOptionFlags::NoSave,
                    "Draws the outline of every zone over the picture, with a second outline where its soft edge ends. "
                    "Blue: adds fog. Orange: keeps fog out. Green: replaces the fog. White: no fog. Grey: the zone does not count now. "
                    "For placing and checking zones. Not saved.");

    // One zone as it stands this frame.
    struct Entry {
      Zone zone;
      bool inWorld = false;          // "Only in world" allows it now
      bool active = false;           // counts this frame: rtx.zones.enable, its own switches and "Only in world"
      Vector3d renderCenter { 0.0, 0.0, 0.0 };
      float cameraWeight = 0.0f;     // how far inside the camera is: 1 inside, 0 outside, between in the soft edge
    };

    // What NUMOS reported for the fog volumes of the last frame (numos::FrameOutputs).
    struct FogStats {
      uint32_t offered = 0;
      uint32_t inView = 0;
      uint32_t used = 0;
      uint32_t blocksOverCap = 0;
    };

    // Takes up the mods' zones when they changed, then updates every zone for this frame.
    // origin is the game's render origin (rtx.worldOrigin), or null when it publishes none.
    // cameraPosition is in render space.
    void update(AssetReplacer& replacer, const Vector3d* origin, const Vector3& cameraPosition);

    // Appends the fog of the zones that count this frame, lowest priority first, in render space.
    void appendFogVolumes(std::vector<numos::FogVolume>& out) const;

    // Stores what NUMOS did with the fog volumes, and logs once when a block of its grid had more than it can hold.
    void setFogStats(const FogStats& stats);

    const std::vector<Entry>& entries() const { return m_entries; }

  private:
    static std::string switchKey(const Zone& zone) { return zone.source + "|" + zone.primPath; }

    std::vector<Entry> m_entries;  // in the order zones are applied (zones::appliedBefore)
    std::unordered_set<std::string> m_switchedOff;  // zones turned off in the menu, by switchKey
    uint64_t m_generation = ~0ull;
    bool m_hasWorldId = false;
    std::string m_worldId;
    FogStats m_fogStats;
    bool m_capWarned = false;
  };

}  // namespace dxvk
