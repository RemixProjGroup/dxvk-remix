// The limit of a wait that comes back every frame (util_wait_limit.h).

#include <iostream>
#include <stdexcept>

#include "../../../src/util/util_wait_limit.h"

namespace {
  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  // Waits for something that takes ms, and returns how long the wait took.
  float wait(dxvk::WaitLimit& limit, float ms, float leastMs = 0.f) {
    const float most = limit.limitMs(leastMs);
    const float took = ms < most ? ms : most;
    limit.waited(took, ms >= most);
    return took;
  }
}

int main() {
  try {
    dxvk::WaitLimit limit;
    require(wait(limit, 40.f) == 40.f, "The first wait has no usual time to go by.");
    for (int i = 0; i < 100; ++i) {
      wait(limit, i % 2 == 0 ? 2.f : 4.f);
    }
    require(limit.atLimit() == 0, "Waits near the usual time were cut.");
    require(wait(limit, 49.f) < 7.f, "A late answer held the frame.");
    require(limit.atLimit() == 1 && limit.waits() == 102, "The cut wait was not counted.");

    limit.restartCounts();
    int cut = 0;
    while (wait(limit, 12.f) < 12.f) {
      ++cut;
    }
    require(cut > 0 && cut < 15, "A wait that has become longer has to be granted within a few frames.");
    require(limit.atLimit() == uint32_t(cut), "The counts did not start over.");

    dxvk::WaitLimit capped;
    wait(capped, 0.f);
    require(wait(capped, 16.6f, 16.7f) == 16.6f, "A wait within a frame rate limit's interval was cut.");
    require(wait(capped, 60.f, 16.7f) < 19.f, "A late answer under a frame rate limit held the frame.");
    std::cout << "Wait limit tests passed." << std::endl;
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  return 0;
}
