// Results kept for parts of a buffer (util_memoization.h).

#include <iostream>
#include <stdexcept>
#include <string>

#include "../../../src/util/util_memoization.h"

namespace {
  using namespace dxvk;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  // Asks for a part and tells whether its result had to be computed.
  bool computes(MemoryRegionMemoizer<size_t>& memoizer, size_t start, size_t size) {
    bool computed = false;
    const size_t result = memoizer.memoize(start, size, [&](size_t offset, size_t length) {
      computed = true;
      return offset * 1000 + length;
    });
    require(result == start * 1000 + size, "A part has its own result.");
    return computed;
  }

  void testNeighbours() {
    MemoryRegionMemoizer<size_t> memoizer;
    for (size_t part = 0; part < 20; ++part) {
      require(computes(memoizer, 5000 + part * 100, 100), "A new part is computed.");
    }
    require(computes(memoizer, 4900, 100), "A part in front of the others is new.");
    for (size_t part = 0; part < 20; ++part) {
      require(!computes(memoizer, 5000 + part * 100, 100), "A new part keeps the parts behind it.");
    }
  }

  void testOverlap() {
    MemoryRegionMemoizer<size_t> memoizer;
    computes(memoizer, 0, 100);
    computes(memoizer, 100, 100);
    computes(memoizer, 200, 100);
    require(computes(memoizer, 150, 100), "A part of another size or place is computed.");
    require(!computes(memoizer, 0, 100), "A part that ends in front of a new one is kept.");
    require(computes(memoizer, 100, 100), "A part that reaches into a new one is dropped.");
    require(computes(memoizer, 200, 100), "A part that starts in a new one is dropped.");
  }

  void testInvalidate() {
    MemoryRegionMemoizer<size_t> memoizer;
    computes(memoizer, 0, 100);
    computes(memoizer, 100, 100);
    computes(memoizer, 200, 100);
    memoizer.invalidate(120, 10);
    require(!computes(memoizer, 0, 100) && !computes(memoizer, 200, 100), "Writes keep the parts they do not touch.");
    require(computes(memoizer, 100, 100), "Writes drop the part they touch.");
    memoizer.invalidateAll();
    require(computes(memoizer, 0, 100), "All parts can be dropped at once.");
  }
}

int main() {
  try {
    testNeighbours();
    testOverlap();
    testInvalidate();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return -1;
  }
  std::cout << "All memory region memoizer tests passed." << std::endl;
  return 0;
}
