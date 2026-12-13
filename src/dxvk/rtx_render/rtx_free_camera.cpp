/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#include <algorithm>
#include <cmath>

#include "rtx_free_camera.h"
#include "rtx_camera.h"
#include "rtx_imgui.h"
#include "rtx_option_layer.h"
#include "rtx_options.h"
#include "rtx_overlay_window.h"
#include "rtx_postFx.h"
#include "../imgui/dxvk_imgui.h"
#include "../../util/util_env.h"
#include "../../util/util_global_time.h"
#include "../../util/util_string.h"

namespace dxvk {

  namespace {
    // A longer frame, such as a loading hitch, moves the camera no further than this.
    constexpr double kMaxStepSeconds = 0.1;
    constexpr double kFastFactor = 4.0;
    constexpr double kSlowFactor = 0.25;
    constexpr double kWheelFactor = 1.2;
    constexpr double kMinSpeedFactor = 0.001;
    constexpr double kMaxSpeedFactor = 1000.0;
    constexpr float kMaxBlendBackSeconds = 3.f;
    constexpr std::chrono::milliseconds kHudMessageDuration { 2500 };
    // After this many menu frames without a rendered view, the game shows a menu or a loading screen.
    constexpr uint32_t kMaxFramesWithoutView = 10;

    RemixGui::ComboWithKey<RtFreeCamera::WorldUp> worldUpCombo {
      "World Up Direction",
      RemixGui::ComboWithKey<RtFreeCamera::WorldUp>::ComboEntries { {
        { RtFreeCamera::WorldUp::GameSettings, "From the Game Settings" },
        { RtFreeCamera::WorldUp::Y, "Y" },
        { RtFreeCamera::WorldUp::Z, "Z" },
      } }
    };

    bool isZUp() {
      return RtFreeCamera::worldUp() == RtFreeCamera::WorldUp::GameSettings
        ? RtxOptions::zUp()
        : RtFreeCamera::worldUp() == RtFreeCamera::WorldUp::Z;
    }

    bool hasStartOffset() {
      return RtCamera::freeCameraPosition() != Vector3(0.f) || RtCamera::freeCameraYaw() != 0.f || RtCamera::freeCameraPitch() != 0.f;
    }

    // The bridge holds back the game's input by itself. Other games need an option that is read when they start.
    bool canHoldGameInput() {
      return env::isRemixBridgeActive() || GameOverlay::holdsNativeGameInput();
    }

    std::string describeSwitchKey() {
      const VirtualKeys& keys = RtFreeCamera::keySwitchControls();
      if (keys.size() == 1 && keys[0].val == VK_MBUTTON) {
        return "the middle mouse button";
      }
      return buildKeyBindDescriptorStringForDisplay(keys);
    }
  }

  void RtFreeCamera::readInput(const WindowInput& window) {
    // The game gets its input back while it draws no scene, so its own menus stay usable.
    const bool isViewed = m_framesWithoutView < kMaxFramesWithoutView;
    m_framesWithoutView += isViewed ? 1 : 0;
    const bool available = m_state == State::Flying && RtCamera::enableFreeCamera() && !RtCamera::lockFreeCamera() &&
                           isViewed && !window.paused;
    const ImGuiIO& io = ImGui::GetIO();

    // A combination with Ctrl or Alt belongs to the menu.
    const bool keysAvailable = available && window.gameInForeground && !io.WantTextInput && !io.KeyCtrl && !io.KeyAlt;
    const bool mouseOverMenu = window.menuOpen && io.WantCaptureMouse;

    if (keysAvailable && !mouseOverMenu && ImGUI::checkHotkeyState(keySwitchControls())) {
      switchControls();
    }

    const bool controlsCamera = available && !m_playsGame;
    m_holdsMouse = controlsCamera && window.gameInForeground && !window.menuOpen;
    // The menu holds back the game's input itself while it is open.
    m_holdsGameInput = controlsCamera && !window.menuOpen && holdGameInput();

    if (!controlsCamera || !window.gameInForeground) {
      m_input = {};
      return;
    }

    // Held keys replace the last state.
    const auto held = [keysAvailable](const VirtualKeys& keys) {
      return keysAvailable && ImGUI::checkHotkeyState(keys, true) ? 1.0 : 0.0;
    };
    const double tiltSign = RtCamera::freeCameraInvertY() ? -1.0 : 1.0;
    using Keys = RtxOptions::FreeCam;
    m_input.move.x = held(Keys::keyMoveRight()) - held(Keys::keyMoveLeft());
    m_input.move.y = held(Keys::keyMoveUp()) - held(Keys::keyMoveDown());
    m_input.move.z = held(Keys::keyMoveForward()) - held(Keys::keyMoveBack());
    m_input.turnRight = held(Keys::keyYawRight()) - held(Keys::keyYawLeft());
    // The default keys place "pitch down" above "pitch up", as on a flight stick, so it raises the view.
    m_input.tiltUp = tiltSign * (held(Keys::keyPitchDown()) - held(Keys::keyPitchUp()));
    m_input.rollRight = held(keyRollRight()) - held(keyRollLeft());
    m_input.speed = (held(Keys::keyMoveFaster()) > 0.0 ? kFastFactor : 1.0) * (held(keyMoveSlower()) > 0.0 ? kSlowFactor : 1.0);

    if (keysAvailable && ImGUI::checkHotkeyState(keyJumpToGameCamera())) {
      m_jumpToGameCamera = true;
    }
    if (keysAvailable && ImGUI::checkHotkeyState(keyLevelHorizon())) {
      free_camera::levelHorizon(m_pose, getWorldUp(), m_convention);
    }

    // Mouse movement adds up, so none is lost when menu frames and rendered frames do not alternate.
    if (m_holdsMouse && window.hasRawMouse) {
      m_input.mouseRight += window.rawMouseRight;
      m_input.mouseDown += tiltSign * window.rawMouseDown;
    } else if (m_holdsMouse || (!mouseOverMenu && ImGui::IsMouseDown(ImGuiMouseButton_Left))) {
      m_input.mouseRight += io.MouseDelta.x;
      m_input.mouseDown += tiltSign * io.MouseDelta.y;
    }

    if (io.MouseWheel != 0.f && !mouseOverMenu) {
      m_speedFactor = std::clamp(m_speedFactor * std::pow(kWheelFactor, double(io.MouseWheel)), kMinSpeedFactor, kMaxSpeedFactor);
      setHudMessage(str::format("Speed x ", std::round(m_speedFactor * 100.0) / 100.0), "");
    }
  }

  void RtFreeCamera::switchControls() {
    m_playsGame = !m_playsGame;
    showControlsMessage();
  }

  void RtFreeCamera::showControlsMessage() {
    if (m_playsGame) {
      setHudMessage("You are playing the game",
                    str::format("The camera stays where it is. Press ", describeSwitchKey(), " to move the camera."));
    } else {
      setHudMessage("You are moving the camera",
                    str::format("Press ", describeSwitchKey(), " to play the game.",
                                holdGameInput() && canHoldGameInput() ? "" : "\nThe game also gets your keys and mouse."));
    }
  }

  void RtFreeCamera::setHudMessage(const std::string& text, const std::string& subText) {
    m_hudText = text;
    m_hudSubText = subText;
    m_hudMessageEnd = std::chrono::steady_clock::now() + kHudMessageDuration;
  }

  bool RtFreeCamera::getHudMessage(std::string& text, std::string& subText) const {
    if (m_state == State::Off || std::chrono::steady_clock::now() >= m_hudMessageEnd) {
      return false;
    }
    text = m_hudText;
    subText = m_hudSubText;
    return true;
  }

  Vector3d RtFreeCamera::getWorldUp() const {
    return free_camera::worldUpFor(isZUp(), m_startUp);
  }

  double RtFreeCamera::getFieldOfView() const {
    return m_fieldOfView.value_or(m_gameFieldOfView);
  }

  double RtFreeCamera::getProjectionScale() const {
    // A projection without perspective has no field of view to change.
    return m_fieldOfView.has_value() && m_gameFieldOfView > 1e-3
      ? free_camera::projectionScaleFor(m_gameFieldOfView, *m_fieldOfView)
      : 1.0;
  }

  void RtFreeCamera::stopMotion() {
    m_input = {};
    m_moveRight = {};
    m_moveUp = {};
    m_moveForward = {};
    m_turnRight = {};
    m_tiltUp = {};
    m_rollRight = {};
  }

  void RtFreeCamera::jumpTo(const Matrix4d& gameViewToWorld) {
    m_pose = free_camera::poseFromViewToWorld(gameViewToWorld, m_convention);
    m_startUp = Vector3d { gameViewToWorld[1].xyz() };
    free_camera::levelHorizon(m_pose, getWorldUp(), m_convention);
    stopMotion();
  }

  void RtFreeCamera::start(const Matrix4d& gameViewToWorld) {
    m_state = State::Flying;
    jumpTo(gameViewToWorld);
    m_jumpToGameCamera = false;
    m_playsGame = false;
    m_speedFactor = 1.0;
    m_fieldOfView.reset();
    m_hasOwnFocus = false;
    m_heldFocus = 0;
    if (!RtCamera::lockFreeCamera()) {
      showControlsMessage();
    }
  }

  void RtFreeCamera::stop() {
    m_state = State::Off;
    m_holdsMouse = false;
    m_holdsGameInput = false;
    stopMotion();
  }

  void RtFreeCamera::fly(double seconds) {
    if (keepHorizonLevel() && !m_wasLevel) {
      free_camera::levelHorizon(m_pose, getWorldUp(), m_convention);
    }
    m_wasLevel = keepHorizonLevel();

    if (RtCamera::lockFreeCamera()) {
      stopMotion();
      return;
    }

    const double speed = RtxOptions::sceneScale() * RtCamera::freeCameraSpeed() * m_speedFactor * m_input.speed;
    const double keyTurnSpeed = free_camera::kPi * RtCamera::freeCameraTurningSpeed();
    // A zoomed view turns slower, so the picture moves at about the same speed.
    const double mouseTurn = mouseSensitivity() * free_camera::kDegreesToRadians / std::max(getProjectionScale(), 1.0);
    const double moveSmoothing = movementSmoothing();
    const double lookSmoothing = turnSmoothing();

    free_camera::CameraMotion motion;
    motion.moveRight = m_moveRight.advance(m_input.move.x * speed, seconds, moveSmoothing);
    motion.moveUp = m_moveUp.advance(m_input.move.y * speed, seconds, moveSmoothing);
    motion.moveForward = m_moveForward.advance(m_input.move.z * speed, seconds, moveSmoothing);
    motion.turnRight = m_turnRight.advance(m_input.mouseRight * mouseTurn, m_input.turnRight * keyTurnSpeed, seconds, lookSmoothing);
    motion.tiltUp = m_tiltUp.advance(-m_input.mouseDown * mouseTurn, m_input.tiltUp * keyTurnSpeed, seconds, lookSmoothing);
    motion.rollRight = m_rollRight.advance(0.0, 0.5 * m_input.rollRight * keyTurnSpeed, seconds, lookSmoothing);

    // Without a new menu frame there is no new input.
    m_input = {};

    const free_camera::MoveRules rules { keepHorizonLevel(), moveForwardLevel() };
    free_camera::moveCamera(m_pose, motion, rules, getWorldUp(), m_convention);
  }

  RtFreeCamera::View RtFreeCamera::update(const Matrix4d& gameViewToWorld, bool isLHS, float gameFieldOfView) {
    m_framesWithoutView = 0;

    View view;
    const bool enabled = RtCamera::enableFreeCamera();
    if (!enabled && m_state == State::Off) {
      return view;
    }

    const double seconds = std::clamp(double(GlobalTime::get().realDeltaTime()), 0.0, kMaxStepSeconds);
    const Vector3d gamePosition { gameViewToWorld[3].xyz() };
    // The convention follows the game's matrix in every frame, so the free view always fits the projection.
    m_convention = free_camera::readConvention(gameViewToWorld, isLHS);
    m_gameFieldOfView = gameFieldOfView;

    if (enabled && m_state == State::Off) {
      start(gameViewToWorld);
      if (hasStartOffset()) {
        free_camera::applyStartOffset(m_pose, Vector3d { RtCamera::freeCameraPosition() }, RtCamera::freeCameraYaw(),
                                      RtCamera::freeCameraPitch(), getWorldUp(), m_convention);
        view.cut = true;
      }
    } else if (enabled && m_state == State::BlendingBack) {
      // The camera flies on from where the blend is.
      m_state = State::Flying;
      m_wasLevel = false;
    } else if (!enabled && m_state == State::Flying) {
      if (blendBackSeconds() <= 0.f) {
        stop();
        view.cut = true;
        return view;
      }
      m_state = State::BlendingBack;
      m_blendStart = m_pose;
      m_blendStartFieldOfView = getFieldOfView();
      m_blendSeconds = std::min(blendBackSeconds(), kMaxBlendBackSeconds);
      m_blendTime = 0.0;
      stopMotion();
    } else if (followGameCamera()) {
      m_pose.position += gamePosition - m_lastGamePosition;
    }
    m_lastGamePosition = gamePosition;

    if (m_state == State::BlendingBack) {
      if (m_blendTime >= m_blendSeconds) {
        // The last frame already showed the game's view.
        stop();
        return view;
      }
      m_blendTime += seconds;
      const double part = free_camera::easeInOut(m_blendTime / m_blendSeconds);
      m_pose = free_camera::blendPose(m_blendStart, free_camera::poseFromViewToWorld(gameViewToWorld, m_convention), part);
      if (m_fieldOfView.has_value()) {
        m_fieldOfView = m_blendStartFieldOfView + part * (m_gameFieldOfView - m_blendStartFieldOfView);
      }
    } else {
      if (m_jumpToGameCamera) {
        jumpTo(gameViewToWorld);
        view.cut = true;
      }
      fly(seconds);
    }
    m_jumpToGameCamera = false;

    view.active = true;
    view.viewToWorld = free_camera::viewToWorldFromPose(m_pose, m_convention);
    view.fieldOfView = static_cast<float>(getFieldOfView());
    view.projectionScale = getProjectionScale();
    return view;
  }

  void RtFreeCamera::shiftOrigin(const Vector3& offset) {
    const Vector3d shift { offset };
    m_pose.position += shift;
    m_blendStart.position += shift;
    m_lastGamePosition += shift;
  }

  std::optional<DofLens> RtFreeCamera::getDofLens() const {
    if (m_state == State::Off || !m_hasOwnFocus) {
      return std::nullopt;
    }
    DofLens lens;
    lens.focusDistance = m_focusMeters * RtxOptions::getMeterToWorldUnitScale();
    lens.focalLength = static_cast<float>(free_camera::focalLengthOf(getFieldOfView()));
    lens.fNumber = m_fNumber;
    lens.heldFocus = m_heldFocus;
    return lens;
  }

  void RtFreeCamera::showLensSettings() {
    if (!RemixGui::CollapsingHeader("Lens", ImGuiTreeNodeFlags_DefaultOpen)) {
      return;
    }
    ImGui::Indent();
    ImGui::TextWrapped("These settings last until the free camera is turned off.");
    ImGui::BeginDisabled(m_state != State::Flying);

    float degrees = static_cast<float>(getFieldOfView() / free_camera::kDegreesToRadians);
    const std::string format = str::format("%.0f degrees (", std::lround(free_camera::focalLengthOf(getFieldOfView())), " mm)");
    if (RemixGui::SliderFloat("Field of View", &degrees,
                              static_cast<float>(free_camera::kMinFieldOfView / free_camera::kDegreesToRadians),
                              static_cast<float>(free_camera::kMaxFieldOfView / free_camera::kDegreesToRadians),
                              format.c_str(), ImGuiSliderFlags_AlwaysClamp)) {
      m_fieldOfView = degrees * free_camera::kDegreesToRadians;
    }
    RemixGui::SetTooltipToLastWidgetOnHover("The height of the view as an angle. Beside it is the matching lens of a full-frame camera.");
    ImGui::BeginDisabled(!m_fieldOfView.has_value());
    if (ImGui::Button("Use the Game's Field of View")) {
      m_fieldOfView.reset();
    }
    ImGui::EndDisabled();

    RemixGui::Checkbox("Blur the Background (Depth of Field)", &DxvkPostFx::dofEnableObject());

    ImGui::BeginDisabled(!DxvkPostFx::enable() || !DxvkPostFx::dofEnable());
    if (RemixGui::Checkbox("Focus This Camera by Hand", &m_hasOwnFocus) && m_hasOwnFocus) {
      m_focusMeters = DxvkPostFx::focusDistance() / std::max(RtxOptions::getMeterToWorldUnitScale(), 1e-4f);
      m_fNumber = DxvkPostFx::fNumber();
      m_heldFocus = 0;
    }
    RemixGui::SetTooltipToLastWidgetOnHover("Off, the depth of field settings of the post-processing section apply.");
    if (ImGui::Button("Focus on the Center of the Screen")) {
      if (!m_hasOwnFocus) {
        m_fNumber = DxvkPostFx::fNumber();
      }
      m_hasOwnFocus = true;
      m_heldFocus = ++m_focusMeasurements;
    }
    if (m_hasOwnFocus) {
      if (m_heldFocus) {
        ImGui::TextWrapped("The focus stays at the distance that the center of the screen had.");
      }
      if (RemixGui::DragFloat("Focus Distance (meters)", &m_focusMeters, 0.05f, 0.05f, 10000.f, "%.2f",
                              ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic)) {
        m_heldFocus = 0;
      }
      RemixGui::DragFloat("Aperture (f-number)", &m_fNumber, 0.05f, 1.f, 22.f, "f/%.1f", ImGuiSliderFlags_AlwaysClamp);
    }
    ImGui::EndDisabled();

    ImGui::EndDisabled();
    ImGui::Unindent();
  }

  void RtFreeCamera::showKeySettings() {
    if (!RemixGui::CollapsingHeader("Free Camera Keys")) {
      return;
    }
    ImGui::Indent();
    using Keys = RtxOptions::FreeCam;
    RemixGui::InputKeyBind("Move Forward", &Keys::keyMoveForwardObject());
    RemixGui::InputKeyBind("Move Back", &Keys::keyMoveBackObject());
    RemixGui::InputKeyBind("Move Left", &Keys::keyMoveLeftObject());
    RemixGui::InputKeyBind("Move Right", &Keys::keyMoveRightObject());
    RemixGui::InputKeyBind("Move Up", &Keys::keyMoveUpObject());
    RemixGui::InputKeyBind("Move Down", &Keys::keyMoveDownObject());
    RemixGui::InputKeyBind("Move Faster (Hold)", &Keys::keyMoveFasterObject());
    RemixGui::InputKeyBind("Move Slower (Hold)", &keyMoveSlowerObject());
    RemixGui::InputKeyBind("Look Up", &Keys::keyPitchDownObject());
    RemixGui::InputKeyBind("Look Down", &Keys::keyPitchUpObject());
    RemixGui::InputKeyBind("Look Left", &Keys::keyYawLeftObject());
    RemixGui::InputKeyBind("Look Right", &Keys::keyYawRightObject());
    RemixGui::InputKeyBind("Lean Left", &keyRollLeftObject());
    RemixGui::InputKeyBind("Lean Right", &keyRollRightObject());
    RemixGui::InputKeyBind("Level the Horizon", &keyLevelHorizonObject());
    RemixGui::InputKeyBind("Jump to the Game's Camera", &keyJumpToGameCameraObject());
    RemixGui::InputKeyBind("Switch Between Camera and Game", &keySwitchControlsObject());
    ImGui::Unindent();
  }

  void RtFreeCamera::showImguiSettings() {
    if (!RemixGui::CollapsingHeader("Free Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
      return;
    }
    ImGui::Indent();
    const bool isFlying = m_state == State::Flying;

    RemixGui::Checkbox("Free Camera On", &RtCamera::enableFreeCameraObject());
    RemixGui::Checkbox("Lock the Camera in Place", &RtCamera::lockFreeCameraObject());

    if (m_state == State::Off) {
      ImGui::TextWrapped("You see the game's own camera.");
    } else if (m_state == State::BlendingBack) {
      ImGui::TextWrapped("The view is gliding back to the game's camera.");
    } else if (RtCamera::lockFreeCamera()) {
      ImGui::TextWrapped("The camera is locked in place. The keyboard and mouse play the game.");
    } else if (m_playsGame) {
      ImGui::TextWrapped("You are playing the game. The camera stays where it is.");
    } else {
      ImGui::TextWrapped("You are moving the camera. Close this menu to look around with the mouse, or hold the left "
                         "mouse button outside of it.");
    }

    ImGui::BeginDisabled(!isFlying || RtCamera::lockFreeCamera());
    if (ImGui::Button(m_playsGame ? "Move the Camera" : "Play the Game")) {
      switchControls();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!isFlying);
    if (ImGui::Button("Jump to Game Camera")) {
      m_jumpToGameCamera = true;
    }
    ImGui::EndDisabled();

    RemixGui::Checkbox("Hold Back Game Input While Moving the Camera", &holdGameInputObject());
    if (!holdGameInput()) {
      ImGui::TextWrapped("The game also gets your keys and mouse while you move the camera.");
    } else if (!canHoldGameInput()) {
      ImGui::TextWrapped("Remix cannot hold back input in this game at the moment, so your keys and mouse move the camera "
                         "and the player. Turn on \"Hold Game Input in Native Hosts (restart)\" under \"Developer Options\" on this "
                         "page and restart the game. A few games read the mouse and keyboard in a way that cannot be held back.");
    }

    RemixGui::Checkbox("Keep the Horizon Level", &keepHorizonLevelObject());
    RemixGui::Checkbox("Stay at the Same Height When Moving Forward", &moveForwardLevelObject());
    ImGui::BeginDisabled(!isFlying);
    {
      const Vector3d worldUp = getWorldUp();
      const double roll = free_camera::rollOf(free_camera::axesOf(m_pose, m_convention), worldUp, m_convention);
      float degrees = static_cast<float>(roll / free_camera::kDegreesToRadians);
      if (RemixGui::SliderFloat("Lean", &degrees, -180.f, 180.f, "%.1f degrees", ImGuiSliderFlags_AlwaysClamp)) {
        free_camera::turnLevel(m_pose, 0.0, 0.0, degrees * free_camera::kDegreesToRadians - roll, worldUp, m_convention);
      }
      if (ImGui::Button("Level the Horizon Now")) {
        free_camera::levelHorizon(m_pose, worldUp, m_convention);
      }
    }
    ImGui::EndDisabled();

    RemixGui::DragFloat("Movement Speed", &RtCamera::freeCameraSpeedObject(), 0.1f, 0.f, 5000.0f, "%.3f");
    if (isFlying && m_speedFactor != 1.0) {
      ImGui::TextWrapped("The mouse wheel changed the speed to %.2f times this value.", m_speedFactor);
      if (ImGui::Button("Reset the Mouse Wheel's Change")) {
        m_speedFactor = 1.0;
      }
    }
    RemixGui::DragFloat("Turning Speed With the Mouse", &mouseSensitivityObject(), 0.001f, 0.f, 2.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    RemixGui::DragFloat("Turning Speed With Keys", &RtCamera::freeCameraTurningSpeedObject(), 0.01f, 0.f, 3.0f, "%.3f");
    RemixGui::SliderFloat("Movement Smoothing (seconds)", &movementSmoothingObject(), 0.f, 2.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    RemixGui::SliderFloat("Turn Smoothing (seconds)", &turnSmoothingObject(), 0.f, 2.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    RemixGui::Checkbox("Invert Looking Up and Down", &RtCamera::freeCameraInvertYObject());
    worldUpCombo.getKey(&worldUpObject());

    RemixGui::Checkbox("Follow the Game Camera's Movement", &followGameCameraObject());
    RemixGui::Checkbox("Hide the First-Person Weapon and Hands", &hideViewModelObject());
    RemixGui::SliderFloat("Glide Back to the Game Camera (seconds)", &blendBackSecondsObject(), 0.f, kMaxBlendBackSeconds, "%.1f", ImGuiSliderFlags_AlwaysClamp);
    RemixGui::Checkbox("Remix Logic Uses the Free Camera", &RtCamera::useFreeCameraForComponentsObject());

    if (hasStartOffset()) {
      ImGui::TextWrapped("The saved settings hold a start offset, so the free camera starts away from the game's camera.");
      if (ImGui::Button("Clear the Saved Start Offset")) {
        RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::User);
        RtCamera::freeCameraPosition.setDeferred(Vector3(0.f));
        RtCamera::freeCameraYaw.setDeferred(0.f);
        RtCamera::freeCameraPitch.setDeferred(0.f);
      }
    }

    showLensSettings();
    showKeySettings();

    ImGui::Unindent();
  }

}
