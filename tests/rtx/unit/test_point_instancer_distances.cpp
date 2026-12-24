// The culling distances of a point instancer: its own attributes against the rtx.pointInstancer options.

#include <iostream>
#include <stdexcept>
#include <string>

#include "../../../src/dxvk/rtx_render/rtx_point_instancer_distances.h"

using namespace dxvk;

namespace {

  constexpr bool kFromHost = true;
  constexpr bool kFromUsd = false;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  PointInstancerCullingOptions makeOptions() {
    PointInstancerCullingOptions options;
    options.cullingRadius = 5000.f;
    options.fadeStartRadius = 1000.f;
    return options;
  }

  PointInstancerDistances makeDistances(float cullingRadius, float fadeStartRadius) {
    PointInstancerDistances distances;
    distances.cullingRadius = cullingRadius;
    distances.fadeStartRadius = fadeStartRadius;
    return distances;
  }

  void testWithoutOwnDistances() {
    PointInstancerCullingOptions options = makeOptions();
    const PointInstancerCulling usd = calcPointInstancerCulling({}, kFromUsd, options);
    require(usd.isCullable && usd.cullingRadius == 5000.f && usd.fadeStartRadius == 1000.f, "The options decide without attributes.");

    require(!calcPointInstancerCulling({}, kFromHost, options).isCullable, "The host's copies are not culled by default.");
    options.cullHostInstancers = true;
    require(calcPointInstancerCulling({}, kFromHost, options).isCullable, "cullHostInstancers culls the host's copies.");
  }

  void testOwnDistances() {
    const PointInstancerCullingOptions options = makeOptions();
    const PointInstancerCulling both = calcPointInstancerCulling(makeDistances(300.f, 200.f), kFromUsd, options);
    require(both.isCullable && both.cullingRadius == 300.f && both.fadeStartRadius == 200.f, "The attributes replace both options.");

    const PointInstancerCulling radiusOnly = calcPointInstancerCulling(makeDistances(20000.f, -1.f), kFromUsd, options);
    require(radiusOnly.cullingRadius == 20000.f && radiusOnly.fadeStartRadius == 1000.f, "A missing fade distance comes from the option.");

    const PointInstancerCulling fadeOnly = calcPointInstancerCulling(makeDistances(-1.f, 0.f), kFromUsd, options);
    require(fadeOnly.cullingRadius == 5000.f && fadeOnly.fadeStartRadius == 0.f, "A fade distance of 0 turns the fade off.");

    require(calcPointInstancerCulling(makeDistances(300.f, -1.f), kFromHost, options).isCullable,
            "An own radius counts for the host's copies too.");
  }

  void testNeverCulled() {
    PointInstancerCullingOptions options = makeOptions();
    require(!calcPointInstancerCulling(makeDistances(0.f, -1.f), kFromUsd, options).isCullable, "A radius of 0 is never culled.");
    options.cullHostInstancers = true;
    require(!calcPointInstancerCulling(makeDistances(0.f, -1.f), kFromHost, options).isCullable,
            "A radius of 0 wins over cullHostInstancers.");
    options.enable = false;
    require(!calcPointInstancerCulling(makeDistances(300.f, -1.f), kFromUsd, options).isCullable,
            "Without the culling an own radius does nothing.");
  }

} // namespace

int main() {
  try {
    testWithoutOwnDistances();
    testOwnDistances();
    testNeverCulled();
  } catch (const std::exception& e) {
    std::cerr << "FAILED: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "All point instancer distance tests passed." << std::endl;
  return 0;
}
