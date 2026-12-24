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
#include "rtx_camera_files.h"
#include "rtx_options.h"
#include "rtx_overlay_window.h"
#include "rtx_postFx.h"
#include "rtx_screenshot.h"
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
    // How many times as fast or as long the speed and the lens get in a second with a held gamepad button.
    constexpr double kSpeedRate = 2.5;
    constexpr double kZoomRate = 1.6;
    constexpr double kMinSpeedFactor = 0.001;
    constexpr double kMaxSpeedFactor = 1000.0;
    constexpr const char* kSavedPositionsFile = "Saved Positions.txt";
    constexpr std::chrono::milliseconds kHudMessageDuration { 2500 };
    // After this many menu frames without a rendered view, the game shows a menu or a loading screen.
    constexpr uint32_t kMaxFramesWithoutView = 10;

    bool isZUp() {
      return RtFreeCamera::worldUp() == RtFreeCamera::WorldUp::GameSettings
        ? RtxOptions::zUp()
        : RtFreeCamera::worldUp() == RtFreeCamera::WorldUp::Z;
    }
  }

  bool RtFreeCamera::hasStartOffset() {
    return RtCamera::freeCameraPosition() != Vector3(0.f) || RtCamera::freeCameraYaw() != 0.f || RtCamera::freeCameraPitch() != 0.f;
  }

  bool RtFreeCamera::canHoldGameInput() {
    // The bridge holds back the game's input by itself. Other games need an option that is read when they start.
    return env::isRemixBridgeActive() || GameOverlay::holdsNativeGameInput();
  }

  std::string RtFreeCamera::describeKeys(const VirtualKeys& keys) {
    if (keys.size() == 1 && keys[0].val == VK_MBUTTON) {
      return "the middle mouse button";
    }
    return buildKeyBindDescriptorStringForDisplay(keys);
  }

  bool RtFreeCamera::includesKeys(const VirtualKeys& pressed, const VirtualKeys& other) {
    return !other.empty() && std::all_of(other.begin(), other.end(), [&pressed](const VirtualKey& key) {
      return std::find(pressed.begin(), pressed.end(), key) != pressed.end();
    });
  }

  bool RtFreeCamera::isKeyPressed(const VirtualKeys& keys, bool isHeld) {
    if (!ImGUI::checkHotkeyState(keys, isHeld)) {
      return false;
    }
    // A screenshot shows the view that the user sees, so its key does not move the camera as well.
    for (const VirtualKeys& screenshotKeys : { RtxScreenshot::hotkey(), RtxScreenshot::copyHotkey() }) {
      if ((includesKeys(keys, screenshotKeys) || includesKeys(screenshotKeys, keys)) &&
          ImGUI::checkHotkeyState(screenshotKeys, true)) {
        return false;
      }
    }
    return true;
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
    const bool mouseOverMenu = (window.menuOpen || m_isWindowOpen) && !m_isLooking && io.WantCaptureMouse;

    if (keysAvailable && !mouseOverMenu && isKeyPressed(keySwitchControls())) {
      switchControls();
    }

    const bool controlsCamera = available && !m_playsGame;
    const bool showsCursor = window.menuOpen || m_isWindowOpen;

    // While the cursor is shown, the right mouse button turns the camera from where it is pressed until its release.
    if (!controlsCamera || !window.gameInForeground || !showsCursor || !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
      m_isLooking = false;
    } else if (!mouseOverMenu && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      m_isLooking = true;
      // A text field stops taking the keys.
      ImGui::SetWindowFocus(nullptr);
    }
    m_holdsMouse = controlsCamera && window.gameInForeground && (!showsCursor || m_isLooking);
    // The menu alone holds back the game's input with its own setting.
    m_holdsGameInput = controlsCamera && holdGameInput() && (m_isWindowOpen || !window.menuOpen);

    if (!controlsCamera || !window.gameInForeground) {
      m_input = {};
      return;
    }

    // Held keys replace the last state.
    const auto held = [keysAvailable](const VirtualKeys& keys) {
      return keysAvailable && isKeyPressed(keys, true) ? 1.0 : 0.0;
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
    m_input.zoomIn = 0.0;
    m_input.speedUp = 0.0;
    m_input.speed = (held(Keys::keyMoveFaster()) > 0.0 ? kFastFactor : 1.0) * (held(keyMoveSlower()) > 0.0 ? kSlowFactor : 1.0);

    if (useGamepad()) {
      addGamepadInput();
    }

    if (keysAvailable && isKeyPressed(keyJumpToGameCamera())) {
      m_jumpToGameCamera = true;
    }
    if (keysAvailable && isKeyPressed(keyLevelHorizon())) {
      free_camera::levelHorizon(m_pose, getWorldUp(), m_convention);
    }
    if (keysAvailable && isKeyPressed(keyHideInterface())) {
      if (m_isInterfaceHidden) {
        showInterface();
      } else {
        hideInterface();
      }
    }
    if (keysAvailable && isKeyPressed(keyPlayPath())) {
      if (m_pathEditor.isEmpty()) {
        setHudMessage("The camera path has no keys yet", str::format("Press ", describeKeys(keyAddPathKey()), " to add one."));
      }
      m_pathEditor.togglePlay(getCameraForPath());
    }
    if (keysAvailable && isKeyPressed(keyAddPathKey())) {
      setHudMessage(m_pathEditor.addKey(getCameraForPath()), "");
    }
    if (keysAvailable && isKeyPressed(keyRecordPath())) {
      m_pathEditor.toggleRecording(getCameraForPath());
      if (!m_pathEditor.isRecording()) {
        setHudMessage("Your movement is now a camera path", str::format("Press ", describeKeys(keyPlayPath()), " to play it."));
      }
    }

    // Mouse movement adds up, so none is lost when menu frames and rendered frames do not alternate.
    if (m_holdsMouse && window.hasRawMouse) {
      m_input.mouseRight += window.rawMouseRight;
      m_input.mouseDown += tiltSign * window.rawMouseDown;
    } else if (m_holdsMouse) {
      m_input.mouseRight += io.MouseDelta.x;
      m_input.mouseDown += tiltSign * io.MouseDelta.y;
    }

    if (io.MouseWheel != 0.f && !mouseOverMenu) {
      m_speedFactor = std::clamp(m_speedFactor * std::pow(kWheelFactor, double(io.MouseWheel)), kMinSpeedFactor, kMaxSpeedFactor);
      showSpeedMessage();
    }
  }

  void RtFreeCamera::showSpeedMessage() {
    setHudMessage(str::format("Speed x ", std::round(m_speedFactor * 100.0) / 100.0), "");
  }

  void RtFreeCamera::addGamepadInput() {
    const CameraGamepad::State pad = m_gamepad.read();
    const double tiltSign = RtCamera::freeCameraInvertY() ? -1.0 : 1.0;
    const auto add = [](double& value, double amount) {
      value = std::clamp(value + amount, -1.0, 1.0);
    };
    add(m_input.move.x, pad.leftStick.x);
    add(m_input.move.y, pad.rightTrigger - pad.leftTrigger);
    add(m_input.move.z, pad.leftStick.y);
    // As with the mouse, a zoomed view turns slower.
    const double turnScale = 1.0 / std::max(getProjectionScale(), 1.0);
    add(m_input.turnRight, turnScale * pad.rightStick.x);
    add(m_input.tiltUp, turnScale * tiltSign * pad.rightStick.y);
    add(m_input.rollRight, pad.shoulders);
    m_input.zoomIn = pad.dpadX;
    m_input.speedUp = pad.dpadY;
  }

  void RtFreeCamera::switchControls() {
    m_playsGame = !m_playsGame;
    if (m_playsGame) {
      // The window would keep the cursor and the game's input.
      m_reopensWindow = m_isWindowOpen;
      m_isWindowOpen = false;
    } else if (m_reopensWindow) {
      openWindow();
    }
    showControlsMessage();
  }

  void RtFreeCamera::hideInterface() {
    setHudMessage("Remix is hidden", str::format("Press ", describeKeys(keyHideInterface()), " to bring it back."));
    m_isInterfaceHidden = true;
    m_reopensAfterHiding = m_isWindowOpen;
    m_isWindowOpen = false;
  }

  void RtFreeCamera::showInterface() {
    m_isInterfaceHidden = false;
    if (m_reopensAfterHiding && m_playsGame) {
      m_reopensWindow = true;
    } else if (m_reopensAfterHiding) {
      openWindow();
    }
    m_reopensAfterHiding = false;
  }

  void RtFreeCamera::openWindow() {
    m_isInterfaceHidden = false;
    m_reopensAfterHiding = false;
    m_isWindowOpen = true;
    m_playsGame = false;
    m_reopensWindow = false;
  }

  void RtFreeCamera::closeWindow() {
    m_isWindowOpen = false;
    m_reopensWindow = false;
    if (m_state == State::Flying && !RtCamera::lockFreeCamera()) {
      showControlsMessage();
    }
  }

  void RtFreeCamera::showControlsMessage() {
    if (m_playsGame) {
      setHudMessage("You are playing the game",
                    str::format("The camera stays where it is. Press ", describeKeys(keySwitchControls()), " to move the camera."));
    } else {
      setHudMessage("You are moving the camera",
                    str::format("Press ", describeKeys(keySwitchControls()), " to play the game, or ",
                                describeKeys(keyToggleWindow()), " to open or close the camera window.",
                                holdGameInput() && canHoldGameInput() ? "" : "\nThe game also gets your keys and mouse."));
    }
  }

  void RtFreeCamera::setHudMessage(const std::string& text, const std::string& subText) {
    if (m_isInterfaceHidden) {
      return;
    }
    m_hudText = text;
    m_hudSubText = subText;
    m_hudMessageEnd = std::chrono::steady_clock::now() + kHudMessageDuration;
  }

  bool RtFreeCamera::getHudMessage(std::string& text, std::string& subText) const {
    if (m_state == State::Off) {
      return false;
    }
    if (m_pathEditor.isRecording() && !m_isInterfaceHidden) {
      text = str::format("Recording your movement: ", static_cast<int>(m_pathEditor.getRecordedSeconds()), " seconds");
      subText = str::format("Press ", describeKeys(keyRecordPath()), " to stop.");
      return true;
    }
    if (std::chrono::steady_clock::now() >= m_hudMessageEnd) {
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

  void RtFreeCamera::setFieldOfView(double fieldOfView) {
    const double from = getFieldOfView();
    const double to = std::clamp(fieldOfView, free_camera::kMinFieldOfView, free_camera::kMaxFieldOfView);
    if (m_keepsSubjectSize) {
      const double distance = free_camera::sameSizeDistance(m_subjectMeters, from, to);
      m_pose.position += ((m_subjectMeters - distance) * RtxOptions::getMeterToWorldUnitScale()) * free_camera::axesOf(m_pose, m_convention).forward;
      m_subjectMeters = static_cast<float>(distance);
    }
    m_fieldOfView = to;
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

  free_camera::WorldInfo RtFreeCamera::getWorldInfo() const {
    return free_camera::WorldInfo { isZUp(), m_convention.mirror, RtxOptions::sceneScale() };
  }

  free_camera::CameraLens RtFreeCamera::getLens() const {
    free_camera::CameraLens lens;
    lens.fieldOfView = getFieldOfView();
    // A distance that was measured at the center of the screen is only known to the GPU.
    lens.hasFocus = m_hasOwnFocus && !m_heldFocus;
    lens.focusMeters = m_focusMeters;
    lens.fNumber = m_fNumber;
    return lens;
  }

  void RtFreeCamera::setLens(const free_camera::CameraLens& lens) {
    m_fieldOfView = std::clamp(lens.fieldOfView, free_camera::kMinFieldOfView, free_camera::kMaxFieldOfView);
    if (lens.hasFocus) {
      m_hasOwnFocus = true;
      m_heldFocus = 0;
      m_focusMeters = static_cast<float>(lens.focusMeters);
      m_fNumber = static_cast<float>(lens.fNumber);
    }
  }

  free_camera::CameraShot RtFreeCamera::getShot() const {
    free_camera::CameraShot shot { m_pose, getLens() };
    shot.pose.position += m_worldOrigin;
    return shot;
  }

  void RtFreeCamera::setShot(const free_camera::CameraShot& shot) {
    m_pose = shot.pose;
    m_pose.position -= m_worldOrigin;
    m_isPlacedByGameCamera = false;
    setLens(shot.lens);
  }

  CameraPathEditor::Camera RtFreeCamera::getCameraForPath() const {
    return CameraPathEditor::Camera {
      getShot(), getWorldUp(), m_convention, getWorldInfo(), RtxOptions::getMeterToWorldUnitScale(), m_state == State::Flying };
  }

  void RtFreeCamera::goTo(const free_camera::CameraShot& shot, double glideSeconds) {
    stopMotion();
    m_pathEditor.stop(getCameraForPath());
    m_glide = Glide { getShot(), shot, glideSeconds, 0.0 };
  }

  bool RtFreeCamera::advanceGlide(double seconds) {
    const bool isJump = m_glide->seconds <= 0.0;
    if (!isJump && dot(m_input.move, m_input.move) > 0.0) {
      // The user takes over.
      m_glide.reset();
      return false;
    }
    m_glide->time += seconds;
    const double part = isJump ? 1.0 : std::min(m_glide->time / m_glide->seconds, 1.0);
    setShot(free_camera::blendShot(m_glide->start, m_glide->end, free_camera::easeInOut(part)));
    if (part >= 1.0) {
      m_glide.reset();
    }
    // The mouse does not turn the view afterwards.
    stopMotion();
    return isJump;
  }

  void RtFreeCamera::loadSavedPositions() {
    m_hasLoadedPositions = true;
    m_positionsProblem.clear();
    std::string text;
    if (!camera_files::exists(kSavedPositionsFile)) {
      return;
    }
    free_camera::WorldInfo world;
    m_positionsProblem = camera_files::read(kSavedPositionsFile, text)
      ? free_camera::readSavedPositions(text, m_savedPositions, world)
      : "The file cannot be opened.";
    if (!m_positionsProblem.empty()) {
      Logger::warn(str::format("[Free camera] ", kSavedPositionsFile, ": ", m_positionsProblem));
      m_positionsProblem = str::format("The saved positions in ", camera_files::resolveFolder(), "\\", kSavedPositionsFile,
                                       " could not be read. ", m_positionsProblem, " Saving a position replaces the file.");
    }
  }

  void RtFreeCamera::storeSavedPositions() {
    m_positionsProblem.clear();
    if (!camera_files::write(kSavedPositionsFile, free_camera::writeSavedPositions(m_savedPositions, getWorldInfo()))) {
      m_positionsProblem = str::format("The positions could not be written to ", camera_files::resolveFolder(),
                                       ". They last until the game closes.");
    }
  }

  void RtFreeCamera::jumpTo(const Matrix4d& gameViewToWorld) {
    m_pose = free_camera::poseFromViewToWorld(gameViewToWorld, m_convention);
    m_isPlacedByGameCamera = true;
    m_startUp = Vector3d { gameViewToWorld[1].xyz() };
    free_camera::levelHorizon(m_pose, getWorldUp(), m_convention);
    stopMotion();
  }

  void RtFreeCamera::start(const Matrix4d& gameViewToWorld) {
    m_state = State::Flying;
    jumpTo(gameViewToWorld);
    m_jumpToGameCamera = false;
    m_glide.reset();
    m_playsGame = false;
    m_reopensWindow = false;
    m_speedFactor = 1.0;
    m_fieldOfView.reset();
    m_keepsSubjectSize = false;
    m_hasOwnFocus = false;
    m_heldFocus = 0;
    if (!RtCamera::lockFreeCamera()) {
      showControlsMessage();
    }
  }

  void RtFreeCamera::stop() {
    m_pathEditor.stop(getCameraForPath());
    m_state = State::Off;
    m_holdsMouse = false;
    m_isLooking = false;
    m_holdsGameInput = false;
    m_reopensWindow = false;
    m_isInterfaceHidden = false;
    m_reopensAfterHiding = false;
    m_glide.reset();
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

    if (m_input.speedUp != 0.0) {
      m_speedFactor = std::clamp(m_speedFactor * std::pow(kSpeedRate, m_input.speedUp * seconds), kMinSpeedFactor, kMaxSpeedFactor);
      showSpeedMessage();
    }
    if (m_input.zoomIn != 0.0) {
      setFieldOfView(free_camera::fieldOfViewOf(free_camera::focalLengthOf(getFieldOfView()) * std::pow(kZoomRate, m_input.zoomIn * seconds)));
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
    m_isPlacedByGameCamera = false;

    View view;
    const bool enabled = RtCamera::enableFreeCamera();
    if (!enabled && m_state == State::Off) {
      return view;
    }

    const double seconds = std::clamp(double(GlobalTime::get().realDeltaTime()), 0.0, kMaxStepSeconds);
    // A recording takes the view that the last frame showed, whose place in the world is settled.
    if (enabled && m_state == State::Flying) {
      m_pathEditor.record(m_lastStepSeconds, getCameraForPath());
    }
    m_lastStepSeconds = seconds;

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
      m_glide.reset();
      m_pathEditor.stop(getCameraForPath());
      m_blendStart = m_pose;
      m_blendStartFieldOfView = getFieldOfView();
      m_blendSeconds = std::min(blendBackSeconds(), kMaxBlendBackSeconds);
      m_blendTime = 0.0;
      stopMotion();
    } else if (followGameCamera()) {
      m_pose.position += m_gameMovement.movedTo(gamePosition);
      m_isPlacedByGameCamera = true;
    }
    m_gameMovement.lastPosition = gamePosition;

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
        // A recording ends at the place before the jump.
        m_pathEditor.stop(getCameraForPath());
        jumpTo(gameViewToWorld);
        m_glide.reset();
        view.cut = true;
      }
      if (m_glide.has_value()) {
        view.cut |= advanceGlide(seconds);
      } else if (const std::optional<CameraPathEditor::Step> step = m_pathEditor.advance(seconds, getCameraForPath())) {
        setShot(step->shot);
        view.cut |= step->cut;
        // The keys and the mouse do not disturb the path.
        stopMotion();
      } else {
        fly(seconds);
      }
    }
    m_jumpToGameCamera = false;

    view.active = true;
    view.viewToWorld = free_camera::viewToWorldFromPose(m_pose, m_convention);
    view.fieldOfView = static_cast<float>(getFieldOfView());
    view.projectionScale = getProjectionScale();
    return view;
  }

  void RtFreeCamera::shiftOrigin(const Vector3d& shift, bool gameCameraMoved) {
    if (!gameCameraMoved || !m_isPlacedByGameCamera) {
      m_pose.position += shift;
    }
    m_blendStart.position += shift;
    if (!gameCameraMoved) {
      m_gameMovement.lastPosition += shift;
    }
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

}
