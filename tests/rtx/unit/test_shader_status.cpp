// When shaders count as compiled (rtx_shader_status.h), for rtx.automation.writeShaderStatus.

#include <iostream>
#include <stdexcept>
#include <string>

#include "../../../src/dxvk/rtx_render/rtx_shader_status.h"

namespace {
  using dxvk::ShaderStatusTracker;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  void testStart() {
    ShaderStatusTracker tracker;
    require(!tracker.ready(), "a new device is not ready");
    require(!tracker.update(0, 152) && !tracker.ready(), "queued pipelines are not ready");
    require(!tracker.update(40000, 3) && !tracker.ready(), "a long compile is not ready");
    require(!tracker.update(40050, 0) && !tracker.ready(), "the end of the queue is not ready yet");
    require(!tracker.update(41000, 0), "just before the quiet time ends");
    require(tracker.update(41050, 0) && tracker.ready(), "ready after the quiet time");
    require(!tracker.update(41100, 0), "the change is told once");
  }

  void testNothingToCompile() {
    ShaderStatusTracker tracker;
    require(!tracker.update(5000, 0) && !tracker.ready(), "the quiet time counts from the first look");
    require(tracker.update(6000, 0), "ready without a compile");
  }

  void testGapsWhileCompiling() {
    ShaderStatusTracker tracker;
    uint64_t now = 0;
    for (; now < 20000; now += 1500) {
      tracker.update(now, 5);
      tracker.update(now + 600, 0);
      require(!tracker.update(now + 1400, 0), "a gap below the quiet time does not count as ready");
    }
    require(!tracker.ready(), "still compiling after the gaps");
  }

  void testLaterCompiles() {
    ShaderStatusTracker tracker;
    tracker.update(0, 0);
    require(tracker.update(1000, 0), "ready");
    require(!tracker.update(2000, 1) && tracker.ready(), "a pipeline has just been asked for");
    require(!tracker.update(2050, 0) && tracker.ready(), "a pipeline from the cache does not end it");
    require(!tracker.update(3000, 1) && !tracker.update(3050, 1), "short of a real compile");
    require(tracker.update(3100, 1) && !tracker.ready(), "a real compile ends it");
    require(!tracker.update(3150, 0) && !tracker.update(4100, 0), "quiet, not long enough");
    require(tracker.update(4150, 0) && tracker.ready(), "ready again");
  }
}

int main() {
  try {
    testStart();
    testNothingToCompile();
    testGapsWhileCompiling();
    testLaterCompiles();
  } catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return -1;
  }
  std::cout << "shader status tests passed" << std::endl;
  return 0;
}
