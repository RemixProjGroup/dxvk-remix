#pragma once

#include <cstdint>

// The decision behind rtx.integrateIndirect.splitSharcQuery: whether a frame runs the SHARC query as a cache pass and
// a query over the pixels it left (rtx/pass/integrate/integrate_indirect_split.h).
// It has no runtime dependencies, so the unit test (tests/rtx/unit/test_indirect_split.cpp) includes it as is.

namespace dxvk {

  class SplitSharcQueryChoice {
  public:
    // Split, or why the frame runs the query as one dispatch.
    enum class Result : uint32_t {
      Split = 0,
      Off,
      RayPipeline,
      DebugView,
      SoftwareOmmCounters,
      TooManyPixels,
      // The remaining reasons are found after select() returned Split.
      Compiling,
      NoMemory,
    };

    struct Frame {
      // rtx.integrateIndirect.splitSharcQuery.
      bool enabled;
      // The query runs as a compute shader.
      bool compute;
      // The debug views draw every pixel's path, and only the query kernel draws them.
      bool debugView;
      // rtx.alphaBake.softwareOmmCounters. It counts traversal steps, and a listed path traces its first segment twice.
      bool softwareOmmCounters;
      uint32_t width;
      uint32_t height;
      // The most groups that the device dispatches along x, and the threads of a group of the query kernel.
      uint32_t maxGroupsX;
      uint32_t groupSize;
    };

    static constexpr Result select(const Frame& frame) {
      if (!frame.enabled) {
        return Result::Off;
      }
      if (!frame.compute) {
        return Result::RayPipeline;
      }
      if (frame.debugView) {
        return Result::DebugView;
      }
      if (frame.softwareOmmCounters) {
        return Result::SoftwareOmmCounters;
      }
      // An entry holds each coordinate in 16 bits, and the list may name every pixel.
      if (frame.width > 0x10000u || frame.height > 0x10000u ||
          uint64_t(frame.width) * frame.height > uint64_t(frame.maxGroupsX) * frame.groupSize) {
        return Result::TooManyPixels;
      }
      return Result::Split;
    }

    // The reason in plain words, for the log and the developer menu.
    static constexpr const char* describe(Result result) {
      switch (result) {
      case Result::Split: return "split";
      case Result::Off: return "off";
      case Result::RayPipeline: return "the query runs as a ray tracing pipeline";
      case Result::DebugView: return "a debug view is on";
      case Result::SoftwareOmmCounters: return "software opacity micromap counters are on";
      case Result::TooManyPixels: return "too many pixels for one indirect dispatch";
      case Result::Compiling: return "the cache pass is still compiling";
      case Result::NoMemory: return "no memory for the pixel list";
      }
      return "?";
    }
  };

}
