#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace dxvk {

  // Notices an object whose reference count keeps growing, which usually means that somebody takes references
  // without releasing them. The runtime and the bridge client both use it, so it has no dependencies.
  class ReferenceAlarm {
  public:
    static constexpr uint32_t kFirstAlarm = 1000;

    // Call with the count after every added reference. Any thread.
    // Returns true when the count reaches kFirstAlarm for the first time, and then each time it has doubled.
    bool note(uint32_t references) {
      uint32_t next = m_next.load(std::memory_order_relaxed);
      while (references >= next) {
        const uint32_t following = std::max(next, references) <= UINT32_MAX / 2 ? std::max(next, references) * 2 : UINT32_MAX;
        if (following == next) {
          return false;
        }
        if (m_next.compare_exchange_weak(next, following, std::memory_order_relaxed)) {
          return true;
        }
      }
      return false;
    }

  private:
    std::atomic<uint32_t> m_next = { kFirstAlarm };
  };

}
