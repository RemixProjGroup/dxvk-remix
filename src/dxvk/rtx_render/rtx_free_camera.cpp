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

#include "rtx_free_camera.h"
#include "rtx_camera.h"
#include "rtx_imgui.h"
#include "rtx_option_layer.h"
#include "rtx_options.h"
#include "../imgui/dxvk_imgui.h"
#include "../../util/util_global_time.h"

namespace dxvk {

  namespace {
    // A longer frame, such as a loading hitch, moves the camera no further than this.
    constexpr double kMaxStepSeconds = 0.1;
    constexpr double kFastFactor = 4.0;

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
  }

  void RtFreeCamera::readInput() {
    if (!m_active || RtCamera::lockFreeCamera()) {
      m_input = {};
      return;
    }

    const ImGuiIO& io = ImGui::GetIO();

    // Held keys replace the last state. A combination with Ctrl or Alt belongs to the menu.
    const bool keysAvailable = !io.WantTextInput && !io.KeyCtrl && !io.KeyAlt;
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
    m_input.fast = held(Keys::keyMoveFaster()) > 0.0;

    if (keysAvailable && ImGUI::checkHotkeyState(keyJumpToGameCamera())) {
      m_jumpToGameCamera = true;
    }

    // Mouse movement adds up, so none is lost when menu frames and rendered frames do not alternate.
    if (!io.WantCaptureMouse && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      m_input.mouseRight += io.MouseDelta.x;
      m_input.mouseDown += tiltSign * io.MouseDelta.y;
    }
  }

  free_camera::CameraMotion RtFreeCamera::takeMotion() {
    const double seconds = std::clamp(static_cast<double>(GlobalTime::get().realDeltaTime()), 0.0, kMaxStepSeconds);
    const double distance = seconds * RtxOptions::sceneScale() * RtCamera::freeCameraSpeed() * (m_input.fast ? kFastFactor : 1.0);
    const double keyAngle = seconds * free_camera::kPi * RtCamera::freeCameraTurningSpeed();
    const double mouseAngle = mouseSensitivity() * free_camera::kDegreesToRadians;

    free_camera::CameraMotion motion;
    motion.moveRight = m_input.move.x * distance;
    motion.moveUp = m_input.move.y * distance;
    motion.moveForward = m_input.move.z * distance;
    motion.turnRight = m_input.turnRight * keyAngle + m_input.mouseRight * mouseAngle;
    motion.tiltUp = m_input.tiltUp * keyAngle - m_input.mouseDown * mouseAngle;

    // Without a new menu frame there is no new input.
    m_input = {};
    return motion;
  }

  void RtFreeCamera::start(const Matrix4d& gameViewToWorld, const free_camera::ViewConvention& convention) {
    m_pose = free_camera::poseFromViewToWorld(gameViewToWorld, convention);
    m_startUp = Vector3d { gameViewToWorld[1].xyz() };
    free_camera::turnLevel(m_pose, 0.0, 0.0, getWorldUp(), convention);
    m_input = {};
  }

  Vector3d RtFreeCamera::getWorldUp() const {
    return free_camera::worldUpFor(isZUp(), m_startUp);
  }

  RtFreeCamera::View RtFreeCamera::update(const Matrix4d& gameViewToWorld, bool isLHS) {
    View view;
    if (!RtCamera::enableFreeCamera()) {
      m_active = false;
      m_jumpToGameCamera = false;
      m_input = {};
      return view;
    }

    // The convention follows the game's matrix in every frame, so the free view always fits the projection.
    const free_camera::ViewConvention convention = free_camera::readConvention(gameViewToWorld, isLHS);

    if (!m_active) {
      m_active = true;
      start(gameViewToWorld, convention);
      if (hasStartOffset()) {
        free_camera::applyStartOffset(m_pose, Vector3d { RtCamera::freeCameraPosition() }, RtCamera::freeCameraYaw(),
                                      RtCamera::freeCameraPitch(), getWorldUp(), convention);
        view.cut = true;
      }
    } else if (m_jumpToGameCamera) {
      start(gameViewToWorld, convention);
      view.cut = true;
    }
    m_jumpToGameCamera = false;

    free_camera::moveLevel(m_pose, takeMotion(), getWorldUp(), convention);

    view.active = true;
    view.viewToWorld = free_camera::viewToWorldFromPose(m_pose, convention);
    return view;
  }

  void RtFreeCamera::shiftOrigin(const Vector3& offset) {
    m_pose.position += Vector3d { offset };
  }

  void RtFreeCamera::showImguiSettings() {
    if (!RemixGui::CollapsingHeader("Free Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
      return;
    }
    ImGui::Indent();

    RemixGui::Checkbox("Free Camera On", &RtCamera::enableFreeCameraObject());
    RemixGui::Checkbox("Lock the Camera in Place", &RtCamera::lockFreeCameraObject());

    if (!m_active) {
      ImGui::TextWrapped("You see the game's own camera.");
    } else if (RtCamera::lockFreeCamera()) {
      ImGui::TextWrapped("The free camera is on and locked in place.");
    } else {
      ImGui::TextWrapped("You are flying the free camera. Hold the left mouse button and move the mouse to look around.");
    }

    ImGui::BeginDisabled(!m_active);
    if (ImGui::Button("Jump to Game Camera")) {
      m_jumpToGameCamera = true;
    }
    ImGui::EndDisabled();

    RemixGui::DragFloat("Movement Speed", &RtCamera::freeCameraSpeedObject(), 0.1f, 0.f, 5000.0f, "%.3f");
    RemixGui::DragFloat("Turning Speed With the Mouse", &mouseSensitivityObject(), 0.001f, 0.f, 2.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    RemixGui::DragFloat("Turning Speed With Keys", &RtCamera::freeCameraTurningSpeedObject(), 0.01f, 0.f, 3.0f, "%.3f");
    RemixGui::Checkbox("Invert Looking Up and Down", &RtCamera::freeCameraInvertYObject());
    worldUpCombo.getKey(&worldUpObject());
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

    if (RemixGui::CollapsingHeader("Free Camera Keys")) {
      using Keys = RtxOptions::FreeCam;
      RemixGui::InputKeyBind("Move Forward", &Keys::keyMoveForwardObject());
      RemixGui::InputKeyBind("Move Back", &Keys::keyMoveBackObject());
      RemixGui::InputKeyBind("Move Left", &Keys::keyMoveLeftObject());
      RemixGui::InputKeyBind("Move Right", &Keys::keyMoveRightObject());
      RemixGui::InputKeyBind("Move Up", &Keys::keyMoveUpObject());
      RemixGui::InputKeyBind("Move Down", &Keys::keyMoveDownObject());
      RemixGui::InputKeyBind("Move Faster (Hold)", &Keys::keyMoveFasterObject());
      RemixGui::InputKeyBind("Look Up", &Keys::keyPitchDownObject());
      RemixGui::InputKeyBind("Look Down", &Keys::keyPitchUpObject());
      RemixGui::InputKeyBind("Look Left", &Keys::keyYawLeftObject());
      RemixGui::InputKeyBind("Look Right", &Keys::keyYawRightObject());
      RemixGui::InputKeyBind("Jump to the Game's Camera", &keyJumpToGameCameraObject());
    }

    ImGui::Unindent();
  }

}
