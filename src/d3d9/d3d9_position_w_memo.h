#pragma once

// Recognises draws whose constants keep the position's w fixed the way an earlier draw's did (evaluatePositionW).
// See documentation/WorldSpaceShaderCapture.md, "Fixed and changing hidden sets".
// Pure logic without runtime types, so it can be unit tested (tests/rtx/unit/test_output_constants.cpp).

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "../dxso/dxso_output_constants.h"

namespace dxvk {

  // The memo of one vertex shader. evaluatePositionW tells a constant that is 0, one that is 1 and any other apart, and
  // takes the branches the bool constants select. Draws that agree in these get the same answer from it, so an answer is
  // kept by that pattern.
  class PositionWMemo {
  public:
    explicit PositionWMemo(const DxsoPositionW& w)
      : m_reads(listPositionWReads(w))
      , m_words((m_reads.registers.size() + 7) / 8 + (m_reads.branches.size() + 63) / 64)
      , m_key(m_words) { }

    // Returns true when remember was called for a draw with this draw's pattern.
    // constant and boolConstant return the draw's values, as for evaluatePositionW.
    template<typename Constant, typename BoolConstant>
    bool knows(Constant&& constant, BoolConstant&& boolConstant) {
      std::fill(m_key.begin(), m_key.end(), 0);
      for (size_t i = 0; i < m_reads.registers.size(); ++i) {
        const DxsoPositionWReads::Register& read = m_reads.registers[i];
        const auto value = constant(read.index);
        uint64_t kinds = 0;
        for (uint32_t c = 0; c < 4; ++c) {
          if ((read.components >> c) & 1u) {
            kinds |= uint64_t(value[c] == 0.f ? 1 : value[c] == 1.f ? 2 : 3) << (c * 2);
          }
        }
        m_key[i / 8] |= kinds << ((i % 8) * 8);
      }
      const size_t firstBranch = (m_reads.registers.size() + 7) / 8;
      for (size_t i = 0; i < m_reads.branches.size(); ++i) {
        m_key[firstBranch + i / 64] |= uint64_t(boolConstant(m_reads.branches[i]) ? 1 : 0) << (i % 64);
      }
      for (size_t pattern = 0; pattern < m_count; ++pattern) {
        if (std::equal(m_key.begin(), m_key.end(), m_patterns.begin() + pattern * m_words)) {
          return true;
        }
      }
      return false;
    }

    // Keeps the pattern of the last draw knows was asked about. The oldest pattern makes room when there are too many.
    void remember() {
      if (m_count < kMaxPatterns) {
        m_patterns.insert(m_patterns.end(), m_key.begin(), m_key.end());
        ++m_count;
        return;
      }
      std::copy(m_key.begin(), m_key.end(), m_patterns.begin() + m_next * m_words);
      m_next = (m_next + 1) % kMaxPatterns;
    }

    // Writes what positionWInputs writes, and returns what it returns.
    template<typename Constant, typename BoolConstant>
    bool inputs(Constant&& constant, BoolConstant&& boolConstant, std::vector<uint32_t>& out) const {
      out.clear();
      if (!m_reads.inputs.listed) {
        return false;
      }
      appendPositionWInputs(m_reads.inputs, constant, boolConstant, out);
      return true;
    }

  private:
    static constexpr size_t kMaxPatterns = 32;

    DxsoPositionWReads m_reads;
    size_t m_words;
    std::vector<uint64_t> m_key;
    // m_count patterns of m_words each.
    std::vector<uint64_t> m_patterns;
    size_t m_count = 0;
    size_t m_next = 0;
  };

}
