// The buffers captured vertices go into (src/d3d9/d3d9_capture_pool.h).

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "../../../src/d3d9/d3d9_capture_pool.h"

namespace {
  using namespace dxvk::capture_reuse;

  using Buffer = std::shared_ptr<int>;
  using Pool = BufferPool<Buffer, 4>;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  // Takes a buffer as the runtime does and counts the new ones.
  Buffer capture(Pool& pool, size_t sizeClass, uint32_t frame, uint32_t& created) {
    if (std::optional<Buffer> buffer = pool.take(sizeClass, frame, [](const Buffer& candidate) { return candidate.use_count() == 1; })) {
      require(buffer->use_count() == 2, "A buffer that is handed out had no other user.");
      return *buffer;
    }
    ++created;
    Buffer buffer = std::make_shared<int>(0);
    pool.add(sizeClass, frame, buffer);
    return buffer;
  }

  // Objects captured in every frame, each read for some frames, beside objects that keep their vertices.
  void testSteadyFrames() {
    Pool pool;
    std::vector<Buffer> kept;
    std::vector<std::vector<Buffer>> inFlight(5);
    uint32_t created = 0;
    for (uint32_t i = 0; i < 3000; ++i) {
      kept.push_back(capture(pool, i % 3, 0, created));
    }
    require(created == 3000, "Nothing is free in the first frame.");
    for (uint32_t frame = 1; frame < 200; ++frame) {
      if (frame == 30) {
        created = 0;
      }
      std::vector<Buffer>& captures = inFlight[frame % inFlight.size()];
      captures.clear();
      for (uint32_t i = 0; i < 150; ++i) {
        captures.push_back(capture(pool, i % 3, frame, created));
      }
      // An object that stops moving keeps its last capture.
      if (frame % 10 == 0) {
        kept.push_back(captures.back());
      }
      pool.freeUnused(frame);
    }
    require(created <= 30, "A steady number of captures needs no new buffers but for the ones that are kept.");
    require(pool.size() <= 150 * (Pool::kReadFrames + 2), "The pool holds the buffers of a few frames.");
  }

  void testKeptBuffers() {
    Pool pool;
    uint32_t created = 0;
    const Buffer kept = capture(pool, 0, 0, created);
    capture(pool, 0, 0, created);
    require(created == 2, "A buffer in use is not handed out again.");
    capture(pool, 0, Pool::kReadFrames, created);
    require(created == 3, "A buffer handed out lately may still be read.");
    capture(pool, 0, Pool::kReadFrames + 1, created);
    require(created == 3 && kept.use_count() == 1, "A kept buffer leaves the pool, and the free one behind it is taken.");
  }

  void testSizes() {
    Pool pool;
    uint32_t created = 0;
    capture(pool, 0, 0, created);
    capture(pool, 1, 1, created);
    require(created == 2, "Every size has its own buffers.");
    capture(pool, 0, 2, created);
    capture(pool, 1, 2, created);
    require(created == 2 && pool.size() == 2, "Free buffers of each size are taken again.");
  }

  void testUnused() {
    Pool pool;
    uint32_t created = 0;
    {
      std::vector<Buffer> burst;
      for (uint32_t i = 0; i < 100; ++i) {
        burst.push_back(capture(pool, 2, 0, created));
      }
    }
    pool.freeUnused(Pool::kUnusedFrames);
    require(pool.size() == 100, "Buffers wait a while for the next capture.");
    pool.freeUnused(Pool::kUnusedFrames + 1);
    require(pool.size() == 100 - Pool::kFreedPerFrame, "Unused buffers are freed a few at a time.");
    for (uint32_t frame = 2; frame < 40; ++frame) {
      pool.freeUnused(Pool::kUnusedFrames + frame);
    }
    require(pool.size() == 0, "All unused buffers are freed in the end.");
  }
}

int main() {
  try {
    testSteadyFrames();
    testKeptBuffers();
    testSizes();
    testUnused();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return -1;
  }
  std::cout << "All capture pool tests passed." << std::endl;
  return 0;
}
