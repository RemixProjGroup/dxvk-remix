// Checks the pixel list of the split SHaRC query (src/dxvk/shaders/rtx/pass/integrate/integrate_indirect_split.h) and the
// choice whether a frame splits it (src/dxvk/rtx_render/rtx_split_sharc_query_choice.h):
// - a pixel keeps its coordinates in an entry;
// - the groups that the cache pass counts one entry at a time are those the list needs, and fit the list's launch;
// - the threads of the launch take every entry once, and a group takes consecutive entries;
// - the list has room for every pixel;
// - every frame that cannot split says why.

#include <cstdio>
#include <vector>

#include "rtx/pass/integrate/integrate_indirect_split.h"
#include "../../../src/dxvk/rtx_render/rtx_split_sharc_query_choice.h"

namespace dxvk {
  // The shared headers use the logger.
  Logger Logger::s_instance("test_indirect_split.log");
}

namespace {
  using dxvk::SplitSharcQueryChoice;

  int g_failures = 0;

  void check(bool condition, const char* what, uint32_t value = 0) {
    if (!condition) {
      std::printf("FAIL: %s (%u)\n", what, value);
      ++g_failures;
    }
  }

  void checkPixelPacking() {
    const uint32_t coordinates[] = { 0u, 1u, 15u, 1919u, 2559u, 3839u, 7679u, 32768u, 65535u };
    for (const uint32_t x : coordinates) {
      for (const uint32_t y : coordinates) {
        const uint32_t entry = indirectSplitPackPixel(x, y);
        check(indirectSplitPixelX(entry) == x, "x survives packing", x);
        check(indirectSplitPixelY(entry) == y, "y survives packing", y);
      }
    }
  }

  void checkLaunch(const uint32_t entryCount) {
    uint32_t countedGroups = 0;
    for (uint32_t entry = 0; entry < entryCount; entry++) {
      countedGroups += indirectSplitEntryStartsGroup(entry) ? 1u : 0u;
    }
    const uint32_t groups = indirectSplitGroupCount(entryCount);
    check(countedGroups == groups, "the cache pass counts the groups the list needs", entryCount);

    // The launch has the counted groups along x and one along y.
    std::vector<uint32_t> taken(entryCount, 0u);
    uint32_t idleThreads = 0;
    for (uint32_t group = 0; group < groups; group++) {
      for (uint32_t y = 0; y < INDIRECT_SPLIT_GROUP_SIZE_Y; y++) {
        for (uint32_t x = 0; x < INDIRECT_SPLIT_GROUP_SIZE_X; x++) {
          const uint32_t entry = indirectSplitEntryIndex(group * INDIRECT_SPLIT_GROUP_SIZE_X + x, y);
          check(entry == group * INDIRECT_SPLIT_GROUP_SIZE + y * INDIRECT_SPLIT_GROUP_SIZE_X + x, "a group takes consecutive entries", entry);
          if (entry < entryCount) {
            taken[entry]++;
          } else {
            idleThreads++;
          }
        }
      }
    }
    for (uint32_t entry = 0; entry < entryCount; entry++) {
      check(taken[entry] == 1u, "every entry is taken once", entry);
    }
    check(idleThreads < INDIRECT_SPLIT_GROUP_SIZE, "less than one group of idle threads", idleThreads);
  }

  void checkListSize() {
    check(INDIRECT_SPLIT_LIST_COUNT < INDIRECT_SPLIT_LIST_HEADER_SIZE, "the count is in the header");
    check(INDIRECT_SPLIT_LIST_GROUPS_Y == INDIRECT_SPLIT_LIST_GROUPS_X + 1u && INDIRECT_SPLIT_LIST_GROUPS_Z == INDIRECT_SPLIT_LIST_GROUPS_X + 2u,
          "the header starts like VkDispatchIndirectCommand");
    const uint32_t pixels = 2560u * 1440u;
    check(INDIRECT_SPLIT_LIST_HEADER_SIZE + (pixels - 1u) < indirectSplitListSize(pixels), "the last pixel fits in the list");
  }

  void checkChoice() {
    using Result = SplitSharcQueryChoice::Result;
    const SplitSharcQueryChoice::Frame plain = { true, true, false, false, 2560u, 1440u, 65535u, INDIRECT_SPLIT_GROUP_SIZE };
    check(SplitSharcQueryChoice::select(plain) == Result::Split, "a plain frame splits");

    SplitSharcQueryChoice::Frame frame = plain;
    frame.enabled = false;
    check(SplitSharcQueryChoice::select(frame) == Result::Off, "the option is off");
    frame = plain;
    frame.compute = false;
    check(SplitSharcQueryChoice::select(frame) == Result::RayPipeline, "the ray tracing pipeline does not split");
    frame = plain;
    frame.debugView = true;
    check(SplitSharcQueryChoice::select(frame) == Result::DebugView, "a debug view does not split");
    frame = plain;
    frame.softwareOmmCounters = true;
    check(SplitSharcQueryChoice::select(frame) == Result::SoftwareOmmCounters, "the counters do not split");

    frame = plain;
    frame.width = 3840u;
    frame.height = 2160u;
    check(SplitSharcQueryChoice::select(frame) == Result::Split, "3840x2160 splits with 65535 groups");
    frame.width = 4096u;
    check(SplitSharcQueryChoice::select(frame) == Result::TooManyPixels, "4096x2160 needs more than 65535 groups");
    frame.maxGroupsX = 0xffffffffu;
    check(SplitSharcQueryChoice::select(frame) == Result::Split, "4096x2160 splits with enough groups");
    frame.width = 0x10001u;
    check(SplitSharcQueryChoice::select(frame) == Result::TooManyPixels, "a coordinate over 16 bits does not split");

    for (uint32_t i = 0; i <= uint32_t(Result::NoMemory); i++) {
      check(SplitSharcQueryChoice::describe(Result(i))[0] != '?', "every result has a description", i);
    }
  }
}

int main() {
  checkPixelPacking();
  const uint32_t entryCounts[] = { 0u, 1u, 127u, 128u, 129u, 255u, 256u, 1000u, 65536u, 100003u };
  for (const uint32_t entryCount : entryCounts) {
    checkLaunch(entryCount);
  }
  checkListSize();
  checkChoice();

  if (g_failures == 0) {
    std::printf("All split SHaRC query checks passed\n");
  }
  return g_failures == 0 ? 0 : 1;
}
