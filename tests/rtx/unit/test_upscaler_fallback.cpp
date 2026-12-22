// Checks the upscaler fallback decision (src/dxvk/rtx_render/rtx_upscaler_fallback.h):
// - an unsupported DLSS is replaced with FSR, then XeSS, then TAA-U;
// - a fallback FSR that cannot start is replaced with XeSS, then TAA-U, once;
// - an FSR the user picked stays when it cannot start;
// - any other upscaler ends the fallback;
// - a DLSS that fails on a device that supports it is replaced in the same order, reported once,
//   and named as the reason only while its replacement is the selected upscaler.

#include <cstdio>
#include <cstdlib>
#include <string>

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

  constexpr UpscalerFallback::Failure kRayReconstructionFailure { "DLSS Ray Reconstruction", false, true };
  constexpr UpscalerFallback::Failure kDlssFailure { "DLSS", true, false };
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

  // A failed DLSS is replaced although the device supports it, with the first of FSR, XeSS and TAA-U that works.
  {
    UpscalerFallback f;
    f.update(Selected::DLSS, device(true, false, false));
    check(f.updateFailed(kDlssFailure, device(true, true, true)) == Action::UseFSR, "a failed DLSS falls back to FSR first");
    check(f.fsrChosenAsFallback(), "FSR picked for a failed DLSS is a fallback");
    check(UpscalerFallback().updateFailed(kDlssFailure, device(true, false, true)) == Action::UseXeSS, "a failed DLSS falls back to XeSS without FSR");
    check(UpscalerFallback().updateFailed(kDlssFailure, device(true, false, false)) == Action::UseTAAU, "a failed DLSS falls back to TAA-U last");
  }

  // The failure is reported once, and is the reason only once the replacement is selected.
  {
    UpscalerFallback f;
    check(!f.replacingFailure() && f.replacedFailure() == nullptr, "nothing failed yet");
    f.updateFailed(kRayReconstructionFailure, device(true, true, true));
    check(f.replacingFailure(), "the replacement is pending after a failure");
    check(f.replacedFailure() == nullptr, "a pending replacement is not the selected upscaler yet");
    check(f.updateFailed(kDlssFailure, device(true, true, true)) == Action::UseFSR, "a second failure before the switch picks the same replacement");
    check(f.replacingFailure(), "a second failure before the switch is not a new one");

    check(f.update(Selected::FSR, device(false, true, false)) == Action::Keep, "the replacement stays");
    check(!f.replacingFailure(), "the replacement is no longer pending");
    const UpscalerFallback::Failure* failure = f.replacedFailure();
    check(failure != nullptr && std::string(failure->featureName) == "DLSS Ray Reconstruction", "the first failure is the reason");
  }

  // Selecting DLSS again makes it start again, so its next failure is a new one.
  {
    UpscalerFallback f;
    f.updateFailed(kDlssFailure, device(true, false, false));
    f.update(Selected::TAAU, device(false, false, false));
    check(f.replacedFailure() != nullptr, "TAA-U replaces the failed DLSS");
    check(f.update(Selected::DLSS, device(true, false, false)) == Action::Keep, "DLSS stays when the user selects it again");
    check(!f.replacingFailure() && f.replacedFailure() == nullptr, "selecting DLSS again ends the failure");
    f.updateFailed(kRayReconstructionFailure, device(true, false, false));
    check(f.replacingFailure(), "a failure after that is a new one");
  }

  // Selecting another upscaler ends the failure, so it is not named as the reason for the user's own choice.
  {
    UpscalerFallback f;
    f.updateFailed(kDlssFailure, device(true, true, true));
    f.update(Selected::FSR, device(false, true, false));
    f.update(Selected::XeSS, device(false, false, false));
    check(f.replacedFailure() == nullptr, "the user's XeSS is not a replacement");
    f.update(Selected::FSR, device(false, true, false));
    check(f.replacedFailure() == nullptr, "a later FSR is not a replacement");
  }

  // The failure stays the reason when the fallback FSR cannot start and is replaced in turn.
  {
    UpscalerFallback f;
    f.updateFailed(kDlssFailure, device(true, true, true));
    f.update(Selected::FSR, device(false, true, false));
    check(f.update(Selected::FSR, device(false, false, true)) == Action::UseXeSS, "a fallback FSR for a failed DLSS moves on to XeSS");
    check(f.update(Selected::FSR, device(false, false, true)) == Action::Keep, "a second call in the same frame does not replace again");
    check(f.replacedFailure() != nullptr, "the failure stays while XeSS is pending");
    f.update(Selected::XeSS, device(false, false, false));
    check(f.replacedFailure() != nullptr, "XeSS replaces the failed DLSS");
  }

  // The sentences name the feature, what happened and what runs instead.
  {
    check(describeUpscalerFailure(kRayReconstructionFailure, "FSR") == "DLSS Ray Reconstruction could not start, so Remix uses FSR instead.",
          "a failed start is described");
    check(describeUpscalerFailure(kDlssFailure, "TAA-U") == "DLSS stopped working, so Remix uses TAA-U instead.",
          "a later failure is described");
    check(describeUpscalerFailureCause(kRayReconstructionFailure).find("video memory") != std::string::npos, "low video memory is named as the cause");
    check(describeUpscalerFailureCause(kDlssFailure).empty(), "an unknown cause is left out");
  }

  if (g_failures != 0) {
    std::printf("%d failures\n", g_failures);
    return EXIT_FAILURE;
  }
  std::printf("test_upscaler_fallback: all checks passed\n");
  return EXIT_SUCCESS;
}
