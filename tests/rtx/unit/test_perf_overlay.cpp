// Checks the numbers behind the performance overlay (src/dxvk/rtx_render/rtx_perf_overlay_data.h):
// - the history covers 10 seconds, and older frames leave it;
// - every graph column holds the longest frame that touches it, so one slow frame stays visible;
// - the pass times are averaged over the newest measured frames and grouped under plain names;
// - time in which the GPU waits is no pass.

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "../../../src/dxvk/rtx_render/rtx_perf_overlay_data.h"

namespace {
  using dxvk::PerfOverlayFrameHistory;
  using dxvk::PerfOverlayPassTimes;

  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  bool near(float a, float b) {
    return std::abs(a - b) < 0.001f;
  }
}

int main() {
  {
    PerfOverlayFrameHistory history;
    check(history.empty() && history.slowestMs() == 0.0f, "an empty history has no slowest frame");
    history.add(20.0f);
    const std::vector<float> columns = history.columns(100);
    check(columns.size() == 100 && columns.back() == 20.0f && columns.front() == 0.0f, "columns before the first frame are empty");
    check(history.columns(0).empty(), "a graph without columns is empty");
  }

  // 200 columns over 10 s are 50 ms each, so the slow frame covers 2 or 3 of them, 1 s before the end.
  {
    PerfOverlayFrameHistory history;
    for (int i = 0; i < 1200; ++i) {
      history.add(i == 1100 ? 100.0f : 10.0f);
    }
    check(history.slowestMs() == 100.0f, "the slowest frame of the last 10 s is found");
    const std::vector<float> columns = history.columns(200);
    int slow = 0;
    int empty = 0;
    for (float column : columns) {
      slow += column == 100.0f ? 1 : 0;
      empty += column == 0.0f ? 1 : 0;
    }
    check(slow >= 2 && slow <= 3 && empty == 0, "a slow frame is as wide as the time it took");
    check(columns.back() == 10.0f && columns[178] == 100.0f, "a slow frame is where it happened");

    for (int i = 0; i < 1000; ++i) {
      history.add(10.0f);
    }
    check(history.slowestMs() == 10.0f, "a slow frame leaves after 10 s");
  }

  // A load that takes longer than the whole span.
  {
    PerfOverlayFrameHistory history;
    history.add(16.0f);
    history.add(30000.0f);
    const std::vector<float> columns = history.columns(50);
    check(columns.front() == 30000.0f && columns.back() == 30000.0f, "one very long frame fills the graph");
  }

  {
    PerfOverlayPassTimes passes;
    float rest = -1.0f;
    check(passes.mostExpensive(3, rest).empty() && rest == 0.0f, "nothing is listed before the first sample");

    const char* labels[] = { "RTXDIInitialSampling", "DirectIntegration", "GBuffer", "PresentGateGap", "TerrainBake", "ToneMapping" };
    const double first[] = { 1.0, 2.0, 4.0, 50.0, 0.5, 0.25 };
    const double second[] = { 3.0, 4.0, 2.0, 50.0, 1.5, 0.75 };
    passes.add(labels, first, 6);
    passes.add(labels, second, 6);
    const std::vector<PerfOverlayPassTimes::Pass> top = passes.mostExpensive(2, rest);
    check(top.size() == 2, "only as many passes as asked for are listed");
    check(top[0].name == "Direct light" && near(top[0].ms, 5.0f), "stages with the same plain name are added up and averaged");
    check(top[1].name == "Visible surfaces" && near(top[1].ms, 3.0f), "the list is sorted by time");
    check(near(rest, 1.5f), "the rest holds the other passes without the waiting time");

    for (size_t i = 0; i < PerfOverlayPassTimes::kSamples; ++i) {
      passes.add(labels, first, 6);
    }
    check(near(passes.mostExpensive(1, rest)[0].ms, 4.0f), "old samples leave the average");
  }

  check(PerfOverlayPassTimes::plainName("TerrainBake") == "Terrain bake", "an unknown label is split into words");
  check(PerfOverlayPassTimes::plainName("GBufferDecals") == "Visible surfaces", "a sub-pass has the name of its pass");
  check(PerfOverlayPassTimes::plainName("SceneSetup") == "Scene preparation", "scene work has one name");

  if (g_failures != 0) {
    std::printf("%d checks failed\n", g_failures);
    return EXIT_FAILURE;
  }
  std::printf("all checks passed\n");
  return EXIT_SUCCESS;
}
