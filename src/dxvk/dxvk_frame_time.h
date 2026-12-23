#pragma once

// Where the time of a frame goes that no timed part of the runtime covers: the [SpikeRest] line of
// rtx.profile.detailedLogging. The render thread's time is cut into the timed parts, the rest and the time without
// work. The game's thread explains the time without work, so its waits only count while the render thread has none.
// Every hook checks g_perfDetailed first, so the cost while logging is off is one relaxed load.
// Free of device types, for the unit test.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <utility>

namespace dxvk::perf {

  // Mirrors rtx.profile.detailedLogging (set by RtxPerfLog every frame).
  inline std::atomic<bool> g_perfDetailed { false };

  inline uint64_t nowNs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
  }

  // What a thread spent time on.
  enum class Spent : uint32_t {
    Gpu,      // waiting for the graphics card
    Present,  // waiting for a present, the display or the frame rate limit
    Lock,     // waiting for a lock that another thread held
    Shaders,  // building shaders
    Draws,    // taking the game's draws into the ray traced scene
    Objects,  // creating and changing objects of the ray traced scene
    Calls,    // the runtime's own work inside the game's calls
    Count
  };
  inline constexpr uint32_t kSpentCount = uint32_t(Spent::Count);
  inline constexpr const char* kSpentNames[kSpentCount] = {
    "gpuWait", "presentWait", "lockWait", "shaders", "draws", "objects", "calls"
  };

  // Which part of the frame the time belongs to.
  enum class FramePart : uint32_t {
    Rest,    // the render thread, outside the timed parts
    Timed,   // the render thread, inside a timed part
    NoWork,  // the game's thread, while the render thread has no work
    Count
  };
  inline constexpr uint32_t kFramePartCount = uint32_t(FramePart::Count);

  // Counts the time the render thread waits for commands. Only the render thread calls begin and end, any thread reads.
  class NoWorkClock {
  public:
    void begin(uint64_t now) {
      const uint64_t state = m_state.load(std::memory_order_relaxed);
      if ((state & 1) == 0) {
        m_state.store(((now - (state >> 1)) << 1) | 1, std::memory_order_release);
      }
    }

    void end(uint64_t now) {
      const uint64_t state = m_state.load(std::memory_order_relaxed);
      if ((state & 1) != 0) {
        m_state.store((now - (state >> 1)) << 1, std::memory_order_release);
      }
    }

    // The nanoseconds without work up to now.
    uint64_t read(uint64_t now) const {
      const uint64_t state = m_state.load(std::memory_order_acquire);
      const uint64_t value = state >> 1;
      if ((state & 1) == 0) {
        return value;
      }
      return now > value ? now - value : 0;
    }

  private:
    // Bit 0 says whether the thread is waiting. The other bits hold the total while it works, and the current time
    // minus the total while it waits, so one load is enough for a reader.
    std::atomic<uint64_t> m_state { 0 };
  };

  inline NoWorkClock g_renderNoWork;
  inline std::atomic<uint64_t> g_timedPartsNs { 0 };
  inline std::atomic<uint64_t> g_spentNs[kFramePartCount][kSpentCount] = {};

  enum class FrameThread : uint8_t { Other, Render, Game };

  // What the scopes below keep per thread.
  struct FrameThreadState {
    FrameThread thread = FrameThread::Other;
    bool inTimedPart = false;
    uint64_t innerNs = 0;  // time already booked by scopes inside the open one
  };
  inline thread_local FrameThreadState t_frameThread;

  inline void markRenderThread() {
    t_frameThread.thread = FrameThread::Render;
  }

  // The thread that presents is the game's thread. Other threads can wait without holding up a frame, so they do not count.
  inline void markGameThread() {
    if (t_frameThread.thread == FrameThread::Other) {
      t_frameThread.thread = FrameThread::Game;
    }
  }

  // Books the time until the end of the scope, without what scopes inside it book themselves.
  class SpentScope {
  public:
    explicit SpentScope(Spent spent)
    : SpentScope(spent, g_perfDetailed.load(std::memory_order_relaxed) ? nowNs() : 0) { }

    // Starts at a time the caller already read. Zero books nothing.
    SpentScope(Spent spent, uint64_t now)
    : m_spent(spent)
    , m_active(now != 0 && t_frameThread.thread != FrameThread::Other) {
      if (m_active) {
        m_start = clock(now);
        m_outerNs = std::exchange(t_frameThread.innerNs, 0);
      }
    }

    ~SpentScope() {
      if (m_active) {
        end(nowNs());
      }
    }

    void end(uint64_t now) {
      if (!m_active) {
        return;
      }
      m_active = false;
      const uint64_t stop = clock(now);
      const uint64_t whole = stop > m_start ? stop - m_start : 0;
      const uint64_t inner = std::exchange(t_frameThread.innerNs, m_outerNs + whole);
      const FramePart part = t_frameThread.thread == FrameThread::Game ? FramePart::NoWork
                           : t_frameThread.inTimedPart ? FramePart::Timed : FramePart::Rest;
      g_spentNs[uint32_t(part)][uint32_t(m_spent)].fetch_add(whole > inner ? whole - inner : 0, std::memory_order_relaxed);
    }

    SpentScope(const SpentScope&) = delete;
    SpentScope& operator=(const SpentScope&) = delete;

  private:
    // On the game's thread, time only passes while the render thread has no work.
    static uint64_t clock(uint64_t now) {
      return t_frameThread.thread == FrameThread::Game ? g_renderNoWork.read(now) : now;
    }

    Spent m_spent;
    bool m_active;
    uint64_t m_start = 0;
    uint64_t m_outerNs = 0;
  };

  // A part of the frame on the render thread that the [Spike] line names. A timed part inside another one counts once.
  class TimedPart {
  public:
    TimedPart()
    : TimedPart(g_perfDetailed.load(std::memory_order_relaxed) ? nowNs() : 0) { }

    // Starts at a time the caller already read. Zero books nothing.
    explicit TimedPart(uint64_t now)
    : m_active(now != 0 && t_frameThread.thread == FrameThread::Render && !t_frameThread.inTimedPart)
    , m_start(now) {
      if (m_active) {
        t_frameThread.inTimedPart = true;
        m_outerNs = std::exchange(t_frameThread.innerNs, 0);
      }
    }

    ~TimedPart() {
      end();
    }

    void end() {
      if (m_active) {
        end(nowNs());
      }
    }

    void end(uint64_t now) {
      if (!m_active) {
        return;
      }
      m_active = false;
      const uint64_t whole = now - m_start;
      t_frameThread.inTimedPart = false;
      t_frameThread.innerNs = m_outerNs + whole;
      g_timedPartsNs.fetch_add(whole, std::memory_order_relaxed);
    }

    TimedPart(const TimedPart&) = delete;
    TimedPart& operator=(const TimedPart&) = delete;

  private:
    bool m_active;
    uint64_t m_start;
    uint64_t m_outerNs = 0;
  };

  // Takes a lock and books the wait only when another thread holds it.
  template<typename Mutex>
  void lockAndBook(Mutex& mutex, Spent spent = Spent::Lock) {
    if (mutex.try_lock()) {
      return;
    }
    const SpentScope scope { spent };
    mutex.lock();
  }

  // The running totals. A frame is the difference between two of them.
  struct FrameTimeTotals {
    uint64_t noWorkNs = 0;
    uint64_t timedNs = 0;
    uint64_t spentNs[kFramePartCount][kSpentCount] = {};

    static FrameTimeTotals read(uint64_t now) {
      FrameTimeTotals totals;
      totals.noWorkNs = g_renderNoWork.read(now);
      totals.timedNs = g_timedPartsNs.load(std::memory_order_relaxed);
      for (uint32_t p = 0; p < kFramePartCount; ++p) {
        for (uint32_t s = 0; s < kSpentCount; ++s) {
          totals.spentNs[p][s] = g_spentNs[p][s].load(std::memory_order_relaxed);
        }
      }
      return totals;
    }
  };

  // One frame cut into parts, in milliseconds: partMs adds up to the frame, and spentMs with otherMs to each part.
  struct FrameTimeSplit {
    double partMs[kFramePartCount] = {};
    double spentMs[kFramePartCount][kSpentCount] = {};
    double otherMs[kFramePartCount] = {};
  };

  inline FrameTimeSplit splitFrameTime(double frameMs, const FrameTimeTotals& before, const FrameTimeTotals& after) {
    const auto delta = [](uint64_t from, uint64_t to) { return to > from ? double(to - from) / 1e6 : 0.0; };

    FrameTimeSplit split;
    double& timed = split.partMs[uint32_t(FramePart::Timed)];
    double& noWork = split.partMs[uint32_t(FramePart::NoWork)];
    noWork = std::min(delta(before.noWorkNs, after.noWorkNs), frameMs);
    timed = std::min(delta(before.timedNs, after.timedNs), frameMs - noWork);
    split.partMs[uint32_t(FramePart::Rest)] = frameMs - noWork - timed;

    for (uint32_t p = 0; p < kFramePartCount; ++p) {
      double sum = 0.0;
      for (uint32_t s = 0; s < kSpentCount; ++s) {
        split.spentMs[p][s] = delta(before.spentNs[p][s], after.spentNs[p][s]);
        sum += split.spentMs[p][s];
      }
      // A scope that was open across the frame's end is booked in the next frame, which can then hold too much.
      if (sum > split.partMs[p]) {
        for (uint32_t s = 0; s < kSpentCount; ++s) {
          split.spentMs[p][s] *= split.partMs[p] / sum;
        }
        sum = split.partMs[p];
      }
      split.otherMs[p] = split.partMs[p] - sum;
    }
    return split;
  }

  // What the largest share of the frame went to, in plain words.
  inline const char* largestShare(const FrameTimeSplit& split) {
    static constexpr const char* kSpentText[kSpentCount] = {
      "waiting for the graphics card",
      "waiting for a present: the graphics card or the display still had earlier frames, or a frame rate limit held this one back",
      "waiting for a lock that another thread held",
      "building shaders",
      "taking the game's draws into the ray traced scene",
      "creating and changing objects of the ray traced scene",
      "the runtime's own work inside the game's calls",
    };
    static constexpr const char* kOtherText[kFramePartCount] = {
      "the game's other commands on the render thread, such as its own drawing and uploads",
      "the timed parts, which the [Spike] line of this frame names",
      "outside the runtime: the game's own work, a file it loads, or a bridge that passes its calls on",
    };

    const char* text = kOtherText[0];
    double largest = -1.0;
    const auto consider = [&](double ms, const char* candidate) {
      if (ms > largest) {
        largest = ms;
        text = candidate;
      }
    };
    for (uint32_t p = 0; p < kFramePartCount; ++p) {
      consider(split.otherMs[p], kOtherText[p]);
    }
    for (uint32_t s = 0; s < kSpentCount; ++s) {
      double ms = 0.0;
      for (uint32_t p = 0; p < kFramePartCount; ++p) {
        ms += split.spentMs[p][s];
      }
      consider(ms, kSpentText[s]);
    }
    return text;
  }

}
