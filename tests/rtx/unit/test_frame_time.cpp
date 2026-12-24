// Checks how a slow frame is cut into parts for the [SpikeRest] line (dxvk_frame_time.h in src/dxvk):
// - the time without work counts up to the moment it is read, also while the render thread is still waiting;
// - a scope inside another one is taken out of the outer one, and a timed part inside a timed part counts once;
// - waits inside a timed part are kept apart from the rest;
// - the game's thread only counts while the render thread has no work, and other threads never count;
// - the parts always add up to the frame, also when a scope was open across the end of a frame;
// - the sentence names the largest share.

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

#include "../../../src/dxvk/dxvk_frame_time.h"

namespace {
  using namespace dxvk::perf;

  constexpr uint64_t kMs = 1000000;

  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  bool near(double a, double b) {
    return std::abs(a - b) < 1e-6;
  }

  double spent(const FrameTimeSplit& split, FramePart part, Spent what) {
    return split.spentMs[uint32_t(part)][uint32_t(what)];
  }

  double part(const FrameTimeSplit& split, FramePart which) {
    return split.partMs[uint32_t(which)];
  }

  void checkAddsUp(const FrameTimeSplit& split, double frameMs, const char* what) {
    double frame = 0.0;
    bool ok = true;
    for (uint32_t p = 0; p < kFramePartCount; ++p) {
      double sum = split.otherMs[p];
      for (uint32_t s = 0; s < kSpentCount; ++s) {
        sum += split.spentMs[p][s];
        ok &= split.spentMs[p][s] >= 0.0;
      }
      ok &= split.otherMs[p] >= -1e-9 && near(sum, split.partMs[p]);
      frame += split.partMs[p];
    }
    check(ok && near(frame, frameMs), what);
  }

  void setThread(FrameThread thread) {
    t_frameThread = FrameThreadState();
    t_frameThread.thread = thread;
  }

  void testNoWorkClock() {
    NoWorkClock clock;
    check(clock.read(50) == 0, "no time without work before the first wait");
    clock.begin(100);
    check(clock.read(100) == 0 && clock.read(130) == 30, "an open wait counts up to now");
    clock.begin(120);
    check(clock.read(130) == 30, "a second begin changes nothing");
    clock.end(150);
    check(clock.read(150) == 50 && clock.read(900) == 50, "the total stays while the thread works");
    clock.end(170);
    check(clock.read(900) == 50, "a second end changes nothing");
    clock.begin(1000);
    clock.end(1007);
    check(clock.read(2000) == 57, "waits add up");
  }

  // A frame of 100 ms: 40 ms without work, 30 ms in a timed part and 30 ms in the rest.
  void testFrame() {
    const uint64_t t0 = 1000 * kMs;
    const auto at = [&](uint64_t ms) { return t0 + ms * kMs; };
    const FrameTimeTotals before = FrameTimeTotals::read(t0);

    setThread(FrameThread::Render);
    g_renderNoWork.begin(at(0));

    // The game waits for 25 ms before the render thread gets work, and for 5 ms after that.
    setThread(FrameThread::Game);
    {
      SpentScope calls { Spent::Calls, at(10) };
      SpentScope present { Spent::Present, at(12) };
      present.end(at(37));
      calls.end(at(38));
    }

    // A loader thread waits as well, and nothing waits for it.
    setThread(FrameThread::Other);
    SpentScope loader { Spent::Lock, at(0) };
    loader.end(at(40));

    g_renderNoWork.end(at(40));
    setThread(FrameThread::Game);
    SpentScope lateWait { Spent::Gpu, at(41) };
    lateWait.end(at(46));

    setThread(FrameThread::Render);
    SpentScope draws { Spent::Draws, at(45) };
    SpentScope shaders { Spent::Shaders, at(46) };
    shaders.end(at(56));
    TimedPart flush { at(56) };
    flush.end(at(58));
    draws.end(at(60));

    TimedPart inject { at(70) };
    TimedPart nested { at(71) };
    SpentScope backPressure { Spent::Gpu, at(72) };
    backPressure.end(at(80));
    nested.end(at(81));
    inject.end(at(98));

    const FrameTimeSplit split = splitFrameTime(100.0, before, FrameTimeTotals::read(at(100)));
    checkAddsUp(split, 100.0, "the parts add up to the frame");
    check(near(part(split, FramePart::NoWork), 40.0), "time without work");
    check(near(part(split, FramePart::Timed), 30.0), "timed parts, each counted once");
    check(near(part(split, FramePart::Rest), 30.0), "the rest");
    check(near(spent(split, FramePart::NoWork, Spent::Present), 25.0), "the game's wait");
    check(near(spent(split, FramePart::NoWork, Spent::Calls), 3.0), "the call without the wait inside it");
    check(near(spent(split, FramePart::NoWork, Spent::Gpu), 0.0), "a wait of the game while the render thread works");
    check(near(spent(split, FramePart::NoWork, Spent::Lock), 0.0), "a wait of another thread");
    check(near(split.otherMs[uint32_t(FramePart::NoWork)], 12.0), "time outside the runtime");
    check(near(spent(split, FramePart::Rest, Spent::Shaders), 10.0), "shaders in the rest");
    check(near(spent(split, FramePart::Rest, Spent::Draws), 3.0), "draws without the shaders and the timed part");
    check(near(split.otherMs[uint32_t(FramePart::Rest)], 17.0), "the rest of the rest");
    check(near(spent(split, FramePart::Timed, Spent::Gpu), 8.0), "a wait inside a timed part");
    check(std::strstr(largestShare(split), "waiting for a present") != nullptr, "the largest share");
  }

  // A wait of the game that began in one frame ends in the next.
  void testAcrossFrames() {
    const uint64_t t0 = 5000 * kMs;
    const auto at = [&](uint64_t ms) { return t0 + ms * kMs; };
    const FrameTimeTotals start = FrameTimeTotals::read(t0);
    g_renderNoWork.begin(at(0));
    setThread(FrameThread::Game);
    SpentScope wait { Spent::Present, at(0) };
    const FrameTimeTotals middle = FrameTimeTotals::read(at(30));
    g_renderNoWork.end(at(40));
    wait.end(at(40));
    const FrameTimeTotals stop = FrameTimeTotals::read(at(60));

    const FrameTimeSplit first = splitFrameTime(30.0, start, middle);
    const FrameTimeSplit second = splitFrameTime(30.0, middle, stop);
    checkAddsUp(first, 30.0, "the first frame adds up");
    checkAddsUp(second, 30.0, "the second frame adds up");
    check(near(part(second, FramePart::NoWork), 10.0) && near(spent(second, FramePart::NoWork, Spent::Present), 10.0),
          "a wait never exceeds the time without work of its frame");
  }

  void testSentences() {
    FrameTimeSplit split;
    split.otherMs[uint32_t(FramePart::NoWork)] = 50.0;
    split.otherMs[uint32_t(FramePart::Timed)] = 20.0;
    check(std::strstr(largestShare(split), "outside the runtime") != nullptr, "the game's own work");
    split.spentMs[uint32_t(FramePart::Rest)][uint32_t(Spent::Shaders)] = 30.0;
    split.spentMs[uint32_t(FramePart::Timed)][uint32_t(Spent::Shaders)] = 30.0;
    check(std::strcmp(largestShare(split), "building shaders") == 0, "one reason is added up over the parts");
    split.otherMs[uint32_t(FramePart::Timed)] = 70.0;
    check(std::strstr(largestShare(split), "[Spike]") != nullptr, "the timed parts");
  }

  // Any thread may free it, unlike std::mutex.
  struct TestMutex {
    std::atomic<bool> held { false };
    bool try_lock() {
      return !held.exchange(true);
    }
    void lock() {
      while (!try_lock()) {
        std::this_thread::yield();
      }
    }
    void unlock() {
      held = false;
    }
  };

  void testLock() {
    TestMutex mutex;
    setThread(FrameThread::Render);
    const auto lockWait = [] { return g_spentNs[uint32_t(FramePart::Rest)][uint32_t(Spent::Lock)].load(); };

    g_perfDetailed = true;
    const uint64_t before = lockWait();
    lockAndBook(mutex);
    check(lockWait() == before, "a free lock books nothing");

    std::atomic<bool> waiting { false };
    std::thread holder([&] {
      while (!waiting) {
        std::this_thread::yield();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      mutex.unlock();
    });
    waiting = true;
    lockAndBook(mutex);
    holder.join();
    mutex.unlock();
    check(lockWait() - before > 5 * kMs, "a held lock books the wait");

    g_perfDetailed = false;
    const FrameTimeTotals off = FrameTimeTotals::read(nowNs());
    {
      const TimedPart timed;
      const SpentScope spentHere { Spent::Shaders };
    }
    const FrameTimeTotals still = FrameTimeTotals::read(nowNs());
    check(std::memcmp(&off, &still, sizeof(off)) == 0, "nothing is booked while logging is off");
  }
}

int main() {
  testNoWorkClock();
  testFrame();
  testAcrossFrames();
  testSentences();
  testLock();
  if (g_failures != 0) {
    std::printf("%d checks failed\n", g_failures);
    return 1;
  }
  std::printf("All frame time checks passed\n");
  return 0;
}
