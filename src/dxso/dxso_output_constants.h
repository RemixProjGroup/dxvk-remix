#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "dxso_decoder.h"

namespace dxvk {

  // A set of float constant registers c0 to c255, one bit each.
  using DxsoConstantMask = std::array<uint64_t, 4>;

  // The float constants each output of a vertex shader can depend on. See documentation/WorldSpaceShaderCapture.md,
  // "Constants that reach the captured outputs".
  struct DxsoOutputConstants {
    struct Output {
      DxsoSemantic semantic;
      DxsoConstantMask registers = {};
    };

    // False when the shader could not be analysed. Every register then counts for every output.
    bool valid = false;
    std::vector<Output> outputs;

    // Adds the registers that reach the output with this semantic to mask.
    // Returns false when the shader writes no such output.
    bool addOutput(DxsoUsage usage, uint32_t usageIndex, DxsoConstantMask& mask) const;
  };

  DxsoOutputConstants analyzeOutputConstants(const DxsoProgramInfo& info, DxsoCodeIter iter);

}
