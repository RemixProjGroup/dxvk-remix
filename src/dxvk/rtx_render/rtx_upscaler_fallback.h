#pragma once

#include <string>

// The decision behind RtxOptions::replaceUnsupportedUpscaler and RtxOptions::replaceFailedUpscaler:
// which upscaler replaces an unsupported or failed DLSS or a failed XeSS, and when a fallback FSR that cannot start is
// replaced in turn.
// It has no runtime dependencies, so the unit test (tests/rtx/unit/test_upscaler_fallback.cpp) includes it as is.

namespace dxvk {

  class UpscalerFallback {
  public:
    // The selected upscaler, reduced to what the decision needs.
    enum class Selected { DLSS, FSR, XeSS, TAAU, Other };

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

    // Why DLSS or XeSS was replaced after it was selected and tried.
    struct Failure {
      // DLSS or XeSS.
      Selected upscaler;
      // The name the user knows it by, such as "DLSS Ray Reconstruction".
      const char* featureName;
      // False when the feature could not start. True when it started and stopped working later.
      bool hadStarted;
      bool videoMemoryLow;
    };

    // Called once or more per frame with the selected upscaler, which changes only in a later frame after a replacement.
    Action update(Selected selected, const Device& device) {
      trackFailure(selected);

      if (selected == Selected::FSR) {
        if (m_state == State::FsrReplaced) {
          return Action::Keep;
        }

        if (device.fsrCanUpscale) {
          return Action::Keep;
        }

        if (m_state == State::FsrFallback) {
          m_state = State::FsrReplaced;
          m_failureReplacement = device.xessSupported ? Selected::XeSS : Selected::TAAU;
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

    // Called whenever the selected DLSS or XeSS fails, and returns what replaces it.
    // The replacement is only selected from the next frame.
    Action updateFailed(const Failure& failure, Device device) {
      device.dlssSupported = false;
      Action action = update(failure.upscaler, device);

      // Only TAA-U comes after XeSS.
      if (failure.upscaler == Selected::XeSS) {
        action = Action::UseTAAU;
      }

      // The first failure is the cause, and the ones after it follow from it.
      // This includes the failure of an XeSS that replaces a failed DLSS.
      if (m_failureState == FailureState::None) {
        m_failure = failure;
      }
      m_failureState = FailureState::Replacing;
      m_replacedUpscaler = failure.upscaler;

      if (action == Action::UseFSR) {
        m_failureReplacement = Selected::FSR;
      } else if (action == Action::UseXeSS) {
        m_failureReplacement = Selected::XeSS;
      } else {
        m_failureReplacement = Selected::TAAU;
      }

      return action;
    }

    bool fsrChosenAsFallback() const { return m_state == State::FsrFallback; }

    // Returns true from a failure until its replacement is selected.
    bool replacingFailure() const { return m_failureState == FailureState::Replacing; }

    // Returns true from a failure of DLSS until its replacement is selected.
    bool replacingFailedDlss() const { return replacingFailure() && m_replacedUpscaler == Selected::DLSS; }

    // Returns the failure that the selected upscaler is the replacement for.
    // Returns nullptr when the selected upscaler was not picked because of a failure.
    const Failure* replacedFailure() const {
      return m_failureState == FailureState::Replaced ? &m_failure : nullptr;
    }

  private:
    enum class State {
      None,
      // FSR is the upscaler because this class picked it in place of DLSS.
      FsrFallback,
      // The fallback FSR could not start and its replacement is set but not yet selected.
      FsrReplaced
    };

    enum class FailureState {
      None,
      // The replacement is set but not yet selected.
      Replacing,
      // The replacement is selected.
      Replaced
    };

    // Ends a failure when the user selects another upscaler than its replacement.
    // The upscaler that failed is such a choice too, because it starts again.
    void trackFailure(Selected selected) {
      if (m_failureState == FailureState::None) {
        return;
      }

      if (selected == m_failureReplacement) {
        m_failureState = FailureState::Replaced;
        return;
      }

      const bool replacementPending =
        (selected == m_replacedUpscaler && m_failureState == FailureState::Replacing) ||
        (selected == Selected::FSR && m_state == State::FsrReplaced);
      if (!replacementPending) {
        m_failureState = FailureState::None;
      }
    }

    State m_state = State::None;
    FailureState m_failureState = FailureState::None;
    // The upscaler that failed last, which stays selected until its replacement is.
    Selected m_replacedUpscaler = Selected::Other;
    Selected m_failureReplacement = Selected::Other;
    Failure m_failure {};
  };

  // Returns one sentence for the log and the menu that says what failed and what runs instead.
  inline std::string describeUpscalerFailure(const UpscalerFallback::Failure& failure, const char* replacementName) {
    return std::string(failure.featureName) + (failure.hadStarted ? " stopped working" : " could not start")
      + ", so Remix uses " + replacementName + " instead.";
  }

  // Returns the likely cause as a sentence.
  // Returns an empty string when it is not known.
  inline std::string describeUpscalerFailureCause(const UpscalerFallback::Failure& failure) {
    return failure.videoMemoryLow ? "The likely cause is that video memory was full or nearly full." : "";
  }

  // Returns the sentence for the menu that says how to use the failed feature again.
  inline std::string describeUpscalerRetry(const UpscalerFallback::Failure& failure) {
    return failure.upscaler == UpscalerFallback::Selected::XeSS
      ? "To try XeSS again, select it as the Upscaler Type in the Graphics Settings Menu or restart the game."
      : "To try DLSS again, change the DLSS Preset in the Graphics Settings Menu or restart the game.";
  }

}
