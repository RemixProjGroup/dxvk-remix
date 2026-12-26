#pragma once

#include <cstdint>

namespace dxvk {

  // An acceleration structure refit must keep each triangle's active or inactive state. Geometry whose captures can
  // hide a different set of vertices each time (RasterGeometry::hiddenSetMayChange) is refit only when the key of what
  // decides its hidden vertices (RasterGeometry::hiddenSetKey) is known and equals the key of the positions last written
  // into the structure. Otherwise it is rebuilt. See documentation/WorldSpaceShaderCapture.md, "Vertices a shader hides".
  inline bool blasRefitAllowed(bool hiddenSetMayChange, uint64_t hiddenSetKey = 0, uint64_t writtenHiddenSetKey = 0) {
    return !hiddenSetMayChange || (hiddenSetKey != 0 && hiddenSetKey == writtenHiddenSetKey);
  }

  // Tells geometry whose vertices keep changing apart from geometry that changed once
  // (rtx.opacityMicromap.changingGeometryFrames).
  class ChangeHistory {
  public:
    // Takes one frame's news and returns whether the geometry keeps changing. It does from its limit-th change on,
    // while no two changes are limit frames apart, and until limit frames have passed since the last one.
    bool update(bool changed, uint32_t frame, uint32_t limit) {
      const bool paused = m_count == 0 || frame - m_lastChange >= limit;
      if (paused) {
        m_count = 0;
      }
      if (changed) {
        m_count += m_count < limit ? 1 : 0;
        m_lastChange = frame;
      }
      return changing(limit);
    }

    // The last answer of update.
    bool changing(uint32_t limit) const { return limit != 0 && m_count >= limit; }

  private:
    uint32_t m_count = 0;
    uint32_t m_lastChange = 0;
  };

}
