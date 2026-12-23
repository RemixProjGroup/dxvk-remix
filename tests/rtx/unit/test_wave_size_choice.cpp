// Checks which subgroup size a ray query compute pipeline asks for (src/dxvk/rtx_render/rtx_wave_size_choice.h):
// - 0, a size the GPU does not offer and a size that is no power of two leave the choice to the driver;
// - a size smaller than the shaders allow is never required, also when the GPU offers it;
// - a GPU with one size, or without size control, never gets a request;
// - a workgroup that needs more waves than the GPU allows never gets a request.

#include <cstdio>

#include "../../../src/dxvk/rtx_render/rtx_wave_size_choice.h"

namespace {
  using dxvk::WaveSizeChoice;

  int g_failures = 0;

  void check(uint32_t actual, uint32_t expected, const char* what) {
    if (actual != expected) {
      std::printf("FAIL: %s: %u instead of %u\n", what, actual, expected);
      ++g_failures;
    }
  }
}

int main() {
  constexpr WaveSizeChoice::Device amd = { true, 32, 64, 0xffffffffu };
  constexpr WaveSizeChoice::Device nvidia = { true, 32, 32, 128 };
  constexpr WaveSizeChoice::Device intel = { true, 8, 32, 64 };
  constexpr WaveSizeChoice::Device noControl = { false, 32, 64, 0xffffffffu };
  constexpr WaveSizeChoice::Device fewWaves = { true, 32, 64, 2 };

  check(WaveSizeChoice::select(0, amd, 128), 0, "the default asks for nothing");
  check(WaveSizeChoice::select(32, amd, 128), 32, "32 on AMD");
  check(WaveSizeChoice::select(64, amd, 128), 64, "64 on AMD");
  check(WaveSizeChoice::select(16, amd, 128), 0, "below the smallest size");
  check(WaveSizeChoice::select(128, amd, 128), 0, "above the largest size");
  check(WaveSizeChoice::select(48, amd, 128), 0, "no power of two");
  check(WaveSizeChoice::select(32, nvidia, 128), 0, "one size only");
  check(WaveSizeChoice::select(32, intel, 128), 32, "32 on Intel");
  check(WaveSizeChoice::select(64, intel, 128), 0, "64 on Intel");
  check(WaveSizeChoice::select(16, intel, 128), 0, "smaller than the shaders allow");
  check(WaveSizeChoice::select(32, noControl, 128), 0, "no size control");
  check(WaveSizeChoice::select(32, fewWaves, 64), 32, "just enough waves");
  check(WaveSizeChoice::select(32, fewWaves, 128), 0, "too many waves");
  check(WaveSizeChoice::select(64, fewWaves, 128), 64, "enough waves at the larger size");
  check(WaveSizeChoice::select(32, amd, 0), 32, "an unknown workgroup size");

  if (g_failures == 0) {
    std::printf("All wave size checks passed\n");
  }
  return g_failures == 0 ? 0 : 1;
}
