#pragma once

#include <algorithm>
#include <cstdint>

namespace dxvk {

  // Limits a wait that comes back every frame to a little more than it usually takes.
  // The limit grows with every wait that reaches it, so a wait that has become longer is granted within a few frames,
  // while a single late answer costs a few milliseconds.
  // documentation/FrameRateLimit.md, "A late answer from Reflex", describes its use.
  class WaitLimit {
  public:
    // The longest the next wait may take. leastMs is a time the wait may always take, such as a frame rate limit's interval.
    float limitMs(float leastMs = 0.f) const {
      constexpr float kFirstMs = 500.f;
      return m_usualMs < 0.f ? kFirstMs : std::max(1.5f * m_usualMs, leastMs) + 2.f;
    }

    // Notes how long the wait took, and whether it ended at its limit.
    void waited(float ms, bool atLimit) {
      constexpr float kWeight = 0.1f;
      m_usualMs = m_usualMs < 0.f ? ms : m_usualMs + (ms - m_usualMs) * kWeight;
      ++m_waits;
      m_atLimit += atLimit ? 1 : 0;
    }

    float usualMs() const {
      return std::max(m_usualMs, 0.f);
    }
    uint32_t waits() const {
      return m_waits;
    }
    uint32_t atLimit() const {
      return m_atLimit;
    }
    // Starts the two counts over.
    void restartCounts() {
      m_waits = 0;
      m_atLimit = 0;
    }

  private:
    float m_usualMs = -1.f;
    uint32_t m_waits = 0;
    uint32_t m_atLimit = 0;
  };

}
