#pragma once

#include "dxso_common.h"

#include "dxso_reader.h"

namespace dxvk {

  /**
    * \brief DXSO CTAB
    *
    * Stores meta information about the shader constant table
    */
  class DxsoCtab {

  public:
    DxsoCtab() = default;

    DxsoCtab(DxsoReader& reader, uint32_t commentTokenCount);

    inline static const uint32_t ctabHeaderSize = 0x1c;

    uint32_t m_size = 0;
    uint32_t m_creator;
    uint32_t m_version;
    uint32_t m_constants;
    uint32_t m_constantInfo;
    uint32_t m_flags;
    uint32_t m_target;

    struct Constant {
      std::string name;
      // D3DXREGISTER_SET: 0 bool, 1 int4, 2 float4, 3 sampler.
      uint32_t registerSet;
      uint32_t registerIndex;
      uint32_t registerCount;
      // Each register holds a column of the row-vector matrix.
      bool transposed = false;
      // Named by its first register by tracePositionMatrices, not declared by the shader's constant table.
      bool traced = false;
      bool matrix = false;

      bool isMatrix() const {
        return registerSet == 2 && (matrix || traced) && registerCount >= 3 && registerCount <= 4;
      }
    };

    std::vector<Constant> m_constantData;

  private:
    void addStructMembers(const char* pStart, size_t dataSize, uint32_t typeOffset, const Constant& parent,
                          const std::string& prefix, uint32_t depth = 0);
  };

}
