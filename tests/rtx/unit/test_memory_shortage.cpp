// When refused allocations are tried again, and when they may go to system memory (src/dxvk/dxvk_memory_shortage.h).

#include "../../../src/dxvk/dxvk_memory_shortage.h"

#include <iostream>

namespace {
  using dxvk::DxvkMemoryDemand;
  using dxvk::DxvkMemoryShortage;

  constexpr uint64_t kMiB = uint64_t(1) << 20;
  int g_failures = 0;

  void check(bool condition, const char* what) {
    if (!condition) {
      std::cerr << "FAILED: " << what << std::endl;
      ++g_failures;
    }
  }

  // Asks for one object of this size every frame, against a video memory that never has room.
  // Returns how many of the frames made an attempt, and in appearedAt when system memory took the object.
  uint32_t runFrames(DxvkMemoryShortage& shortage, DxvkMemoryDemand demand, double seconds, double frameTime, double& appearedAt) {
    uint32_t attempts = 0;
    appearedAt = -1.0;
    for (double now = 0.0; now < seconds; now += frameTime) {
      if (!shortage.mayTry(demand, 4 * kMiB, now)) {
        continue;
      }
      ++attempts;
      const bool isServed = shortage.mayUseSystemMemory(demand, now);
      shortage.noteFailure(4 * kMiB, now, false);
      if (isServed) {
        appearedAt = now;
        break;
      }
    }
    return attempts;
  }
}

int main() {
  double appearedAt = 0.0;

  {
    DxvkMemoryShortage shortage;
    check(!shortage.isActive(0.0), "nothing failed yet");
    check(shortage.mayTry(DxvkMemoryDemand::Optional, kMiB, 0.0), "the first attempt is always made");
    check(!shortage.mayUseSystemMemory(DxvkMemoryDemand::MayWait, 0.0), "the first attempt waits for video memory");
    check(shortage.mayUseSystemMemory(DxvkMemoryDemand::Required, 0.0), "a required object never waits");
  }

  // An optional object is tried a few times in 20 seconds, not every frame, at any frame rate.
  for (const double frameTime : { 1.0 / 240.0, 1.0 / 60.0, 1.0 / 10.0 }) {
    DxvkMemoryShortage shortage;
    const uint32_t attempts = runFrames(shortage, DxvkMemoryDemand::Optional, 20.0, frameTime, appearedAt);
    check(attempts >= 8 && attempts <= 16, "an optional object is tried a few times, not every frame");
    check(appearedAt < 0.0, "an optional object never goes to system memory");
  }

  // An object that may wait appears after the wait, at any frame rate.
  for (const double frameTime : { 1.0 / 240.0, 1.0 / 60.0, 1.0 / 5.0 }) {
    DxvkMemoryShortage shortage;
    const uint32_t attempts = runFrames(shortage, DxvkMemoryDemand::MayWait, 20.0, frameTime, appearedAt);
    check(appearedAt >= DxvkMemoryShortage::kLongestWait && appearedAt <= DxvkMemoryShortage::kLongestWait + 2.0 * frameTime,
          "a waiting object appears as soon as the wait is over");
    check(attempts <= 6, "a waiting object is tried a few times");
  }

  {
    DxvkMemoryShortage shortage;
    shortage.noteFailure(8 * kMiB, 10.0, false);
    check(!shortage.mayTry(DxvkMemoryDemand::Optional, 8 * kMiB, 10.05), "the same size waits during the pause");
    check(!shortage.mayTry(DxvkMemoryDemand::Optional, 64 * kMiB, 10.05), "a larger size waits during the pause");
    check(shortage.mayTry(DxvkMemoryDemand::Optional, kMiB, 10.05), "a smaller size may still fit");
    check(shortage.mayTry(DxvkMemoryDemand::Required, 64 * kMiB, 10.05), "a required object is always tried");
    check(shortage.mayTry(DxvkMemoryDemand::Optional, 8 * kMiB, 10.11), "the pause ends");

    shortage.noteSuccess(kMiB);
    check(shortage.isActive(10.2), "a smaller success does not end the shortage");
    shortage.noteFailure(8 * kMiB, 10.2, false);
    check(!shortage.mayTry(DxvkMemoryDemand::Optional, 8 * kMiB, 10.25), "the next failure starts a new pause");
    shortage.noteSuccess(8 * kMiB);
    check(shortage.mayTry(DxvkMemoryDemand::Optional, 64 * kMiB, 10.25), "a success of the refused size ends the pause");
    check(shortage.isActive(10.9), "a success alone does not end the shortage");
    check(!shortage.isActive(10.2 + DxvkMemoryShortage::kLongestWait), "it ends when nothing failed for a while after it");
    shortage.noteFailure(8 * kMiB, 12.0, false);
    check(!shortage.mayTry(DxvkMemoryDemand::Optional, 8 * kMiB, 12.05), "the first pause is short again");
    check(shortage.mayTry(DxvkMemoryDemand::Optional, 8 * kMiB, 12.0 + 1.1 * DxvkMemoryShortage::kFirstPause), "and ends soon");
    check(!shortage.mayUseSystemMemory(DxvkMemoryDemand::MayWait, 12.5), "the next shortage starts a new wait");
  }

  // Objects come and go in every frame, so an allocation succeeds between two failures of an object that waits.
  for (const double frameTime : { 1.0 / 240.0, 1.0 / 60.0, 1.0 / 5.0 }) {
    DxvkMemoryShortage shortage;
    double servedAt = -1.0;
    for (double now = 0.0; now < 20.0 && servedAt < 0.0; now += frameTime) {
      shortage.noteSuccess(4 * kMiB);
      check(shortage.mayTry(DxvkMemoryDemand::MayWait, 4 * kMiB, now), "a success lets the waiting object try again");
      if (shortage.mayUseSystemMemory(DxvkMemoryDemand::MayWait, now)) {
        servedAt = now;
      }
      shortage.noteFailure(4 * kMiB, now, false);
    }
    check(servedAt >= DxvkMemoryShortage::kLongestWait && servedAt <= DxvkMemoryShortage::kLongestWait + 2.0 * frameTime,
          "the successes of others do not prolong the wait");
  }

  {
    DxvkMemoryShortage shortage;
    shortage.noteFailure(kMiB, 0.0, false);
    check(!shortage.isActive(DxvkMemoryShortage::kForgetAfter + 0.1), "an old failure is forgotten");
    shortage.noteFailure(kMiB, 100.0, false);
    check(!shortage.mayUseSystemMemory(DxvkMemoryDemand::MayWait, 100.5), "a new shortage starts a new wait");
  }

  {
    DxvkMemoryShortage shortage;
    shortage.noteFailure(kMiB, 0.0, false);
    shortage.noteFailure(kMiB, 1.2, true);
    check(!shortage.mayTry(DxvkMemoryDemand::MayWait, kMiB, 1.25), "with system memory full too, a waiting object keeps the pause");
    check(shortage.mayTry(DxvkMemoryDemand::MayWait, kMiB, 1.45), "and is tried again after it");
  }

  if (g_failures == 0) {
    std::cout << "All memory shortage tests passed" << std::endl;
  }
  return g_failures == 0 ? 0 : 1;
}
