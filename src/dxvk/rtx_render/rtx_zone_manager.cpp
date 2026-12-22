#include "rtx_zone_manager.h"

#include <algorithm>

#include "rtx_asset_replacer.h"
#include "rtx_fork_game_state.h"
#include "rtx_zone_fog.h"

#include "../../util/log/log.h"
#include "../../util/util_string.h"

namespace dxvk {

  void ZoneManager::update(AssetReplacer& replacer, const Vector3d* origin, const Vector3& cameraPosition) {
    const uint64_t generation = AssetReplacements::zoneGeneration();
    if (generation != m_generation) {
      m_generation = generation;
      std::vector<Zone> zoneList;
      replacer.getZones(zoneList);
      // A stable sort keeps the mods' order among equal priorities.
      std::stable_sort(zoneList.begin(), zoneList.end(), zones::appliedBefore);
      m_entries.clear();
      m_entries.reserve(zoneList.size());
      for (Zone& zone : zoneList) {
        Entry entry;
        entry.zone = std::move(zone);
        m_entries.push_back(std::move(entry));
      }
      m_capWarned = false;
    }

    m_hasWorldId = fork_game_state::GameStateStore::get().tryGet(zones::kWorldIdGameValue, m_worldId);
    const std::string* worldId = m_hasWorldId ? &m_worldId : nullptr;
    const Vector3d camera(cameraPosition.x, cameraPosition.y, cameraPosition.z);
    const bool enabled = enable();
    for (Entry& entry : m_entries) {
      const Zone& zone = entry.zone;
      entry.inWorld = zones::countsInWorld(zone.world, worldId);
      entry.active = enabled && zone.enabled && entry.inWorld && m_switchedOff.count(switchKey(zone)) == 0;
      entry.renderCenter = zones::renderCenter(zone, origin);
      entry.cameraWeight = entry.active ? zones::weightAt(zone, entry.renderCenter, camera) : 0.0f;
    }
  }

  void ZoneManager::appendFogVolumes(std::vector<numos::FogVolume>& out) const {
    for (const Entry& entry : m_entries) {
      if (entry.active && entry.zone.fog.enabled) {
        out.push_back(zones::toFogVolume(entry.zone, entry.renderCenter));
      }
    }
  }

  void ZoneManager::setFogStats(const FogStats& stats) {
    m_fogStats = stats;
    if (stats.blocksOverCap != 0 && !m_capWarned) {
      m_capWarned = true;
      Logger::warn(str::format("Zones: more than ", numos::kFogVolumeBlockCap, " zones with fog overlap in ", stats.blocksOverCap,
                               " places on screen. There only the ", numos::kFogVolumeBlockCap,
                               " with the highest priority add their fog. Spread the zones out or merge some."));
    }
  }

}  // namespace dxvk
