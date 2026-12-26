#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

#include "../../util/thread.h"

namespace dxvk {

  // Whether shaders are still compiling, from the number of pipelines that are queued or being created.
  // Has no part of a device, so tests/rtx/unit/test_shader_status.cpp covers it.
  class ShaderStatusTracker {
  public:
    // Nothing may compile for this long before the state is Ready: a frame that finds one variant ready can ask for the next.
    static constexpr uint64_t kReadyAfterMs = 1000;
    // Pipelines that load from a cache take a few milliseconds. Only longer work ends the Ready state.
    static constexpr uint64_t kCompilingAfterMs = 100;

    // Returns true when the state changed.
    bool update(uint64_t nowMs, uint32_t pending) {
      const bool busy = pending > 0;
      if (!m_started || busy != m_busy) {
        m_started = true;
        m_busy = busy;
        m_sinceMs = nowMs;
      }
      const bool ready = busy ? m_ready && nowMs - m_sinceMs < kCompilingAfterMs
                              : m_ready || nowMs - m_sinceMs >= kReadyAfterMs;
      const bool changed = ready != m_ready;
      m_ready = ready;
      return changed;
    }

    // False from the start until the first compiles are done.
    bool ready() const { return m_ready; }

  private:
    bool m_started = false;
    bool m_busy = false;
    bool m_ready = false;
    uint64_t m_sinceMs = 0;
  };

  // Tells programs outside the runtime whether shaders are still compiling (rtx.automation.writeShaderStatus).
  // Keeps one line in shader-status.txt in the log folder: "compiling <pipelines left>" or "ready". The file goes away
  // with the device. A thread of its own writes it, since a frame that waits for a pipeline cannot.
  class ShaderStatusFile {
  public:
    // pending: the number of pipelines queued or being created, called on the thread.
    explicit ShaderStatusFile(std::function<uint32_t()> pending);
    ~ShaderStatusFile();

    ShaderStatusFile(const ShaderStatusFile&) = delete;
    ShaderStatusFile& operator=(const ShaderStatusFile&) = delete;

  private:
    void run();
    // Returns false when the file could not be written, for example while another program reads it.
    bool write(const std::string& line) const;

    const std::function<uint32_t()> m_pending;
    const std::filesystem::path m_path;
    dxvk::mutex m_mutex;
    dxvk::condition_variable m_wake;
    bool m_stop = false;
    dxvk::thread m_thread;
  };

}
