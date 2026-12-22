#pragma once

#include <cstdint>

#include "rtx_option.h"

namespace dxvk {

  class DxvkDevice;
  class DxvkShader;

  enum class RayQueryWaveSize : int {
    DriverChoice = 0,
    Wave32 = 32,
    Wave64 = 64,
  };

  // Picks the subgroup (wave) size of the compute pipelines that trace rays with ray queries.
  class RtxWaveSize {
  public:
    // Returns the size to require for the compute shader's pipeline, or 0 to leave the choice to the driver.
    static uint32_t requiredSize(const DxvkDevice& device, const DxvkShader& shader);

    static void showImguiSettings();

    RTX_OPTION("rtx", RayQueryWaveSize, rayQueryWaveSize, RayQueryWaveSize::DriverChoice,
               "How many threads the GPU runs together in the compute shaders that trace rays. 0: the driver chooses, 32 or 64: always this size.\n"
               "It only changes something on GPUs that offer more than one size, such as AMD Radeon. There, 32 can make indirect lighting faster, because neighboring rays often need different work.\n"
               "The picture stays the same. A size the GPU does not offer is ignored. Takes effect after a restart.");
  };

}
