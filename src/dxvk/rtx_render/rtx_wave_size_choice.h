#pragma once

#include <cstdint>

// The decision behind rtx.rayQueryWaveSize: which subgroup (wave) size a compute pipeline asks the driver for.
// It has no runtime dependencies, so the unit test (tests/rtx/unit/test_wave_size_choice.cpp) includes it as is.

namespace dxvk {

  class WaveSizeChoice {
  public:
    // What the device allows. AMD GPUs run compute shaders at 32 or 64 threads per wave.
    struct Device {
      // True when the subgroupSizeControl feature is enabled and it covers compute shaders.
      bool canRequire;
      uint32_t minSize;
      uint32_t maxSize;
      uint32_t maxWavesPerWorkgroup;
    };

    // The smallest size the shaders work at. restir_gi_final_shading sizes its shared arrays for it
    // (RESTIR_GI_BOILING_FILTER_MIN_LANE_COUNT).
    static constexpr uint32_t kMinShaderSize = 32u;

    // Returns the size to require, or 0 to leave the choice to the driver.
    // A size the device does not offer is never required, because the pipeline would be invalid.
    // workgroupInvocations is the thread count of the workgroup, or 0 when it is unknown.
    static constexpr uint32_t select(uint32_t requested, const Device& device, uint32_t workgroupInvocations) {
      const bool isPowerOfTwo = requested != 0u && (requested & (requested - 1u)) == 0u;
      if (!device.canRequire || !isPowerOfTwo || requested < kMinShaderSize
       || requested < device.minSize || requested > device.maxSize) {
        return 0u;
      }
      // A device with one size has nothing to choose.
      if (device.minSize == device.maxSize) {
        return 0u;
      }
      if (workgroupInvocations > uint64_t(requested) * device.maxWavesPerWorkgroup) {
        return 0u;
      }
      return requested;
    }
  };

}
