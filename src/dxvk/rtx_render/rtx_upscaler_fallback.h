#pragma once

// The decision behind RtxOptions::replaceUnsupportedUpscaler: which upscaler replaces an unsupported DLSS,
// and when a fallback FSR that cannot start is replaced in turn.
// It has no runtime dependencies, so the unit test (tests/rtx/unit/test_upscaler_fallback.cpp) includes it as is.

namespace dxvk {

  class UpscalerFallback {
  public:
    // The selected upscaler, reduced to what the decision needs.
    enum class Selected { DLSS, FSR, Other };

    enum class Action {
      Keep,
      UseFSR,
      UseXeSS,
      UseTAAU,
      // FSR stays, because the user picked it, but it cannot start, so nothing upscales the image.
      KeepUserFsrThatCannotStart
    };

    struct Device {
      bool dlssSupported;
      // True when the FSR DLLs are present and FSR has not reported that it cannot upscale.
      // Before the FSR pass has tried to create its context, this only proves that the DLLs are present.
      bool fsrCanUpscale;
      bool xessSupported;
    };

    // Called once or more per frame with the selected upscaler, which changes only in a later frame after a replacement.
    Action update(Selected selected, const Device& device) {
      if (selected == Selected::FSR) {
        if (m_state == State::FsrReplaced) {
          return Action::Keep;
        }

        if (device.fsrCanUpscale) {
          return Action::Keep;
        }

        if (m_state == State::FsrFallback) {
          m_state = State::FsrReplaced;
          return device.xessSupported ? Action::UseXeSS : Action::UseTAAU;
        }

        return Action::KeepUserFsrThatCannotStart;
      }

      // Any other upscaler, whoever set it, ends the fallback, so a later FSR is the user's choice.
      m_state = State::None;

      if (selected != Selected::DLSS || device.dlssSupported) {
        return Action::Keep;
      }

      if (device.fsrCanUpscale) {
        m_state = State::FsrFallback;
        return Action::UseFSR;
      }

      return device.xessSupported ? Action::UseXeSS : Action::UseTAAU;
    }

    bool fsrChosenAsFallback() const { return m_state == State::FsrFallback; }

  private:
    enum class State {
      None,
      // FSR is the upscaler because this class picked it in place of DLSS.
      FsrFallback,
      // The fallback FSR could not start and its replacement is set but not yet selected.
      FsrReplaced
    };

    State m_state = State::None;
  };

}
