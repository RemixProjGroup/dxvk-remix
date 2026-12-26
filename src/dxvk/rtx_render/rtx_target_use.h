#pragma once

// Which render targets a game draws into without anything reading them, one frame late, so their draws can be left out
// (rtx.worldSpaceCapture.skipUnreadTargets, documentation/WorldSpaceShaderCapture.md, "Render targets nothing reads").
// Pure logic without runtime types, so it can be unit tested (tests/rtx/unit/test_target_use.cpp).
//
// A target is a colour or depth image the game renders into, named by an id the caller never reuses. The caller reports,
// in draw order, the full clears and the writes of each target and every use that needs its contents. A target's draws
// may be left out while:
// - it was cleared in full before it was first drawn in each of the last Settings::steadyFrames frames it was drawn in,
//   so its contents are made anew every frame and leaving out one frame's draws leaves nothing stale behind, and it was
//   cleared in full in this frame before the draw;
// - nothing has needed its contents for Settings::keepFrames frames, this one included.
// The depth buffer a draw writes needs only the second condition (depthUnusedBy).
// A use that appears again finds the target cleared in that one frame, and drawn again from the next.
//
// A depth buffer is often shared by passes into colour targets of several sizes, each clearing only its own corner of it
// first. depthUnusedBy tells apart the depth written by the draws into one colour target (the writer): a depth test by a
// draw into a target no larger than a corner cleared since those writes cannot see them. So the depth a scene writes is
// unused when the next frame's smaller passes clear their corner before testing, and the scene pass clears it all.

#include <cstdint>
#include <iterator>
#include <unordered_map>

namespace dxvk::target_use {

  // Why a target's contents are needed.
  enum class Use : uint8_t {
    RasterSample,   // a draw that is drawn as raster samples it
    RayTraced,      // a ray traced draw's material takes it, or is worked out from it
    Bake,           // a ray traced draw that is baked or measured by rendering it again with its textures
    Copy,           // a copy or a resolve reads it (StretchRect)
    Readback,       // the game reads it back (GetRenderTargetData, a lock)
    DepthTest,      // a drawn draw tests depth or stencil against writes made since its last full clear
    Count
  };

  inline const char* useName(Use use) {
    switch (use) {
    case Use::RasterSample: return "sampled by a raster draw";
    case Use::RayTraced:    return "used by a ray traced material";
    case Use::Bake:         return "baked or measured from a ray traced draw";
    case Use::Copy:         return "copied";
    case Use::Readback:     return "read back by the game";
    case Use::DepthTest:    return "depth tested by a drawn draw";
    default:                return "unknown";
    }
  }

  struct Settings {
    uint32_t steadyFrames = 8;
    uint32_t keepFrames = 60;
    // Targets not touched for this many frames are forgotten.
    uint32_t forgetFrames = 600;
  };

  class Tracker {
  public:
    explicit Tracker(const Settings& settings = Settings()) : m_settings(settings) { }

    // Starts a frame. Frames count up by one.
    void beginFrame() {
      ++m_frame;
      for (auto it = m_targets.begin(); it != m_targets.end();) {
        State& s = it->second;
        if (s.wrote) {
          s.steady = s.broken ? 0 : s.steady + 1;
        }
        s.cleared = false;
        s.wrote = false;
        s.broken = false;
        const auto writers = m_depthWriters.find(it->first);
        if (writers != m_depthWriters.end()) {
          // Writers cleared away and not used lately say nothing any more.
          for (auto w = writers->second.begin(); w != writers->second.end();) {
            const bool stale = !w->second.live && (!w->second.used || m_frame - w->second.lastUsed >= m_settings.keepFrames);
            w = stale ? writers->second.erase(w) : std::next(w);
          }
        }
        if (m_frame - s.lastTouched > m_settings.forgetFrames) {
          m_depthWriters.erase(it->first);
          it = m_targets.erase(it);
        } else {
          ++it;
        }
      }
    }

    // The whole target was cleared: what was drawn into it before cannot be seen any more.
    void clear(uint64_t id) {
      State& s = touch(id);
      s.cleared = true;
      s.dirty = false;
      const auto writers = m_depthWriters.find(id);
      if (writers != m_depthWriters.end()) {
        for (auto& [writer, w] : writers->second) {
          w.live = false;
        }
      }
    }

    // A depth buffer was cleared in its corner of width by height from its origin, but not in full. Call
    // write(id) as well.
    void clearDepthCorner(uint64_t id, uint32_t width, uint32_t height) {
      const auto writers = m_depthWriters.find(id);
      if (writers == m_depthWriters.end()) {
        return;
      }
      for (auto& [writer, w] : writers->second) {
        if (!w.live) {
          continue;
        }
        // Two corners from one origin: keep the one that holds the other, else the larger one. Either is cleared.
        const bool holds = width >= w.cornerWidth && height >= w.cornerHeight;
        const bool held = width <= w.cornerWidth && height <= w.cornerHeight;
        if (holds || (!held && uint64_t(width) * height > uint64_t(w.cornerWidth) * w.cornerHeight)) {
          w.cornerWidth = width;
          w.cornerHeight = height;
        }
      }
    }

    // A draw into the colour target writer writes depth or stencil into the depth buffer id. Call write(id) as well.
    void writeDepth(uint64_t id, uint64_t writer) {
      touch(id);
      DepthWriter& w = m_depthWriters[id][writer];
      w.live = true;
      w.cornerWidth = 0;
      w.cornerHeight = 0;
    }

    // A drawn draw into a colour target of width by height tests depth or stencil against the depth buffer id: a use of
    // the writes of each writer it can see. Call depthTest(id) as well. Returns whether it sees the writes of watched.
    bool depthTestBy(uint64_t id, uint32_t width, uint32_t height, uint64_t watched = 0) {
      const auto writers = m_depthWriters.find(id);
      if (writers == m_depthWriters.end()) {
        return false;
      }
      bool seen = false;
      for (auto& [writer, w] : writers->second) {
        if (w.live && (width > w.cornerWidth || height > w.cornerHeight)) {
          w.used = true;
          w.lastUsed = m_frame;
          seen = seen || writer == watched;
        }
      }
      return seen;
    }

    // True when the depth written by draws into the colour target writer may be left out now: nothing has seen it for
    // Settings::keepFrames frames. A read of the whole depth buffer (sampled, copied, read back) sees every writer.
    bool depthUnusedBy(uint64_t id, uint64_t writer) const {
      const auto writers = m_depthWriters.find(id);
      if (writers == m_depthWriters.end()) {
        return true;
      }
      const auto found = writers->second.find(writer);
      if (found == writers->second.end()) {
        return true;
      }
      const DepthWriter& w = found->second;
      return !w.used || m_frame - w.lastUsed >= m_settings.keepFrames;
    }

    // A draw writes the target, whether it is drawn or left out.
    void write(uint64_t id) {
      State& s = touch(id);
      s.broken = s.broken || !s.cleared;
      s.wrote = true;
      s.dirty = true;
    }

    // Something needs the target's contents.
    void use(uint64_t id, Use why) {
      State& s = touch(id);
      s.used = true;
      s.lastUsed = m_frame;
      s.lastUse = why;
      // A depth test is a use of only what the testing draw can see (depthTestBy); any other read sees every writer.
      const auto writers = m_depthWriters.find(id);
      if (why != Use::DepthTest && writers != m_depthWriters.end()) {
        for (auto& [writer, w] : writers->second) {
          if (w.live) {
            w.used = true;
            w.lastUsed = m_frame;
          }
        }
      }
    }

    // A drawn draw tests depth or stencil against the target: a use only of what was drawn since the last full clear.
    void depthTest(uint64_t id) {
      const auto found = m_targets.find(id);
      if (found != m_targets.end() && found->second.dirty) {
        use(id, Use::DepthTest);
      }
    }

    // True when a draw into the target may be left out now.
    bool unread(uint64_t id) const {
      const auto found = m_targets.find(id);
      if (found == m_targets.end()) {
        return false;
      }
      const State& s = found->second;
      return s.cleared && !s.broken && s.steady >= m_settings.steadyFrames &&
             (!s.used || m_frame - s.lastUsed >= m_settings.keepFrames);
    }

    // For logs: the last use of a target, and how many frames ago it was. False when it was never used.
    bool lastUse(uint64_t id, Use& why, uint32_t& framesAgo) const {
      const auto found = m_targets.find(id);
      if (found == m_targets.end() || !found->second.used) {
        return false;
      }
      why = found->second.lastUse;
      framesAgo = m_frame - found->second.lastUsed;
      return true;
    }

    size_t size() const {
      return m_targets.size();
    }

    void reset() {
      m_targets.clear();
      m_depthWriters.clear();
    }

  private:
    struct State {
      uint32_t steady = 0;      // frames in a row it was cleared in full before it was drawn
      uint32_t lastUsed = 0;
      uint32_t lastTouched = 0;
      Use lastUse = Use::Count;
      bool used = false;
      bool cleared = false;     // cleared in full this frame
      bool wrote = false;       // written this frame
      bool broken = false;      // written this frame before a full clear
      bool dirty = false;       // written since its last full clear
    };

    // The depth written into a depth buffer by the draws into one colour target.
    struct DepthWriter {
      bool live = false;          // written since the depth buffer's last full clear
      bool used = false;
      uint32_t lastUsed = 0;
      uint32_t cornerWidth = 0;   // a corner of the depth buffer cleared since those writes
      uint32_t cornerHeight = 0;
    };

    State& touch(uint64_t id) {
      State& s = m_targets[id];
      s.lastTouched = m_frame;
      return s;
    }

    Settings m_settings;
    uint32_t m_frame = 0;
    std::unordered_map<uint64_t, State> m_targets;
    // Depth buffer -> colour target -> its draws' writes.
    std::unordered_map<uint64_t, std::unordered_map<uint64_t, DepthWriter>> m_depthWriters;
  };

}
