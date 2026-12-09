// Checks the upscaler fallback decision (src/dxvk/rtx_render/rtx_upscaler_fallback.h):
// - an unsupported DLSS is replaced with FSR, then XeSS, then TAA-U;
// - a fallback FSR that cannot start is replaced with XeSS, then TAA-U, once;
// - an FSR the user picked stays when it cannot start;
// - any other upscaler ends the fallback.

#include <cstdio>
#include <cstdlib>

#include "../../../src/dxvk/rtx_render/rtx_upscaler_fallback.h"

namespace {
  using dxvk::UpscalerFallback;
  using Selected = UpscalerFallback::Selected;
  using Action = UpscalerFallback::Action;

  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  UpscalerFallback::Device device(bool dlss, bool fsr, bool xess) {
    UpscalerFallback::Device d {};
    d.dlssSupported = dlss;
    d.fsrCanUpscale = fsr;
    d.xessSupported = xess;
    return d;
  }
}

int main() {
  // A supported DLSS and any other upscaler stay.
  {
    UpscalerFallback f;
    check(f.update(Selected::DLSS, device(true, true, true)) == Action::Keep, "a supported DLSS stays");
    check(f.update(Selected::Other, device(false, false, false)) == Action::Keep, "XeSS, TAA-U or native stay");
  }

  // An unsupported DLSS is replaced with the first supported of FSR, XeSS and TAA-U.
  {
    UpscalerFallback f;
    check(f.update(Selected::DLSS, device(false, true, true)) == Action::UseFSR, "DLSS falls back to FSR first");
    check(f.fsrChosenAsFallback(), "FSR picked in place of DLSS is a fallback");
    check(UpscalerFallback().update(Selected::DLSS, device(false, false, true)) == Action::UseXeSS, "DLSS falls back to XeSS without FSR");
    check(UpscalerFallback().update(Selected::DLSS, device(false, false, false)) == Action::UseTAAU, "DLSS falls back to TAA-U last");
  }

  // A fallback FSR that cannot start moves on to XeSS, then TAA-U, and only once while the replacement is pending.
  {
    UpscalerFallback f;
    f.update(Selected::DLSS, device(false, true, true));
    check(f.update(Selected::FSR, device(false, true, true)) == Action::Keep, "a fallback FSR that starts stays");
    check(f.update(Selected::FSR, device(false, false, true)) == Action::UseXeSS, "a fallback FSR that cannot start moves on to XeSS");
    check(f.update(Selected::FSR, device(false, false, true)) == Action::Keep, "a second call in the same frame does not warn or replace again");
    check(f.update(Selected::Other, device(false, false, true)) == Action::Keep, "XeSS stays");

    UpscalerFallback g;
    g.update(Selected::DLSS, device(false, true, false));
    check(g.update(Selected::FSR, device(false, false, false)) == Action::UseTAAU, "a fallback FSR moves on to TAA-U without XeSS");
  }

  // An FSR the user picked stays when it cannot start.
  {
    UpscalerFallback f;
    check(f.update(Selected::FSR, device(false, false, true)) == Action::KeepUserFsrThatCannotStart, "a user FSR stays");
    check(!f.fsrChosenAsFallback(), "a user FSR is not a fallback");
  }

  // Selecting another upscaler ends the fallback, so a later FSR is the user's.
  {
    UpscalerFallback f;
    f.update(Selected::DLSS, device(false, true, true));
    f.update(Selected::Other, device(false, true, true));
    check(!f.fsrChosenAsFallback(), "another upscaler ends the fallback");
    check(f.update(Selected::FSR, device(false, false, true)) == Action::KeepUserFsrThatCannotStart, "a later FSR is the user's");
  }

  if (g_failures != 0) {
    std::printf("%d failures\n", g_failures);
    return EXIT_FAILURE;
  }
  std::printf("test_upscaler_fallback: all checks passed\n");
  return EXIT_SUCCESS;
}
