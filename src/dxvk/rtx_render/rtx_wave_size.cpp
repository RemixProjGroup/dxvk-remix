#include "rtx_wave_size.h"

#include "rtx_imgui.h"
#include "rtx_wave_size_choice.h"
#include "../dxvk_device.h"
#include "../dxvk_shader.h"

namespace dxvk {

  uint32_t RtxWaveSize::requiredSize(const DxvkDevice& device, const DxvkShader& shader) {
    const uint32_t requested = static_cast<uint32_t>(rayQueryWaveSize());
    if (requested == 0u || !shader.flags().test(DxvkShaderFlag::UsesRayQuery)) {
      return 0u;
    }

    const auto& limits = device.properties().extSubgroupSizeControl;
    WaveSizeChoice::Device choice;
    choice.canRequire = device.features().extSubgroupSizeControl.subgroupSizeControl
      && (limits.requiredSubgroupSizeStages & VK_SHADER_STAGE_COMPUTE_BIT) != 0;
    choice.minSize = limits.minSubgroupSize;
    choice.maxSize = limits.maxSubgroupSize;
    choice.maxWavesPerWorkgroup = limits.maxComputeWorkgroupSubgroups;

    const uint32_t size = WaveSizeChoice::select(requested, choice, shader.workgroupInvocations());
    const uint32_t driverDefault = device.properties().coreSubgroup.subgroupSize;

    ONCE(Logger::info(str::format("[WaveSize] rtx.rayQueryWaveSize = ", requested, ": ",
      size != 0u ? "required for compute shaders with ray queries" : "ignored, the driver chooses",
      " (GPU sizes ", choice.minSize, " to ", choice.maxSize, ", driver default ",
      driverDefault, choice.canRequire ? ")" : ", no size control)")));
    return size;
  }

  void RtxWaveSize::showImguiSettings() {
    static RemixGui::ComboWithKey<RayQueryWaveSize> waveSizeCombo {
      "Ray Query Wave Size (restart required)",
      RemixGui::ComboWithKey<RayQueryWaveSize>::ComboEntries { {
        { RayQueryWaveSize::DriverChoice, "Driver's Choice" },
        { RayQueryWaveSize::Wave32, "32 Threads" },
        { RayQueryWaveSize::Wave64, "64 Threads" },
      } }
    };
    waveSizeCombo.getKey(&rayQueryWaveSizeObject());
  }

}
