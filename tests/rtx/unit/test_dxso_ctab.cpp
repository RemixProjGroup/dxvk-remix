#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "../../../src/dxso/dxso_ctab.h"

namespace {
  template<typename T>
  void write(std::vector<char>& data, size_t offset, T value) {
    std::memcpy(data.data() + offset, &value, sizeof(value));
  }

  std::vector<char> makeTable(uint16_t matrixClass, bool nested) {
    std::vector<char> data(128, 0);
    write<uint32_t>(data, 0, 28);
    write<uint32_t>(data, 12, 1);
    write<uint32_t>(data, 16, 28);
    write<uint32_t>(data, 28, 96);
    write<uint16_t>(data, 32, 2);
    write<uint16_t>(data, 34, 12);
    write<uint16_t>(data, 36, 4);
    write<uint32_t>(data, 40, 48);
    std::memcpy(data.data() + 96, "camera", 7);

    const size_t matrixOffset = nested ? 72 : 48;
    if (nested) {
      write<uint16_t>(data, 48, 5);
      write<uint16_t>(data, 58, 1);
      write<uint32_t>(data, 60, 64);
      write<uint32_t>(data, 64, 104);
      write<uint32_t>(data, 68, 72);
      std::memcpy(data.data() + 104, "transform", 10);
    }
    write<uint16_t>(data, matrixOffset, matrixClass);
    write<uint16_t>(data, matrixOffset + 2, 3);
    write<uint16_t>(data, matrixOffset + 4, 4);
    write<uint16_t>(data, matrixOffset + 6, 4);
    return data;
  }

  void testLayout(uint16_t matrixClass, bool nested) {
    const std::vector<char> data = makeTable(matrixClass, nested);
    dxvk::DxsoReader reader(data.data());
    dxvk::DxsoCtab table(reader, uint32_t(data.size() / 4 + 1));
    const size_t expectedCount = nested ? 3 : 1;
    if (table.m_constantData.size() != expectedCount) {
      throw std::runtime_error("Unexpected number of CTAB constants.");
    }
    for (size_t i = nested ? 1 : 0; i < expectedCount; ++i) {
      const auto& constant = table.m_constantData[i];
      if (!constant.isMatrix() || constant.transposed != (matrixClass == 3) || constant.registerIndex != 12 || constant.registerCount != 4) {
        throw std::runtime_error("Incorrect matrix layout or register range: " + constant.name);
      }
    }
    if (nested && (table.m_constantData[0].transposed || table.m_constantData[0].isMatrix())) {
      throw std::runtime_error("A struct must not be treated as a matrix.");
    }
  }
}

int main() {
  try {
    for (uint16_t matrixClass : { 2, 3 }) {
      testLayout(matrixClass, false);
      testLayout(matrixClass, true);
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "CTAB row-major and column-major matrix tests passed." << std::endl;
  return 0;
}
