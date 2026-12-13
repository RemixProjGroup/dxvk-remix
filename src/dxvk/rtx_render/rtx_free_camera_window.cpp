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
// The camera window (documentation/FreeCamera.md, "The camera window").

#include <algorithm>
#include <cmath>

#include "rtx_free_camera.h"
#include "rtx_camera.h"
#include "rtx_camera_files.h"
#include "rtx_imgui.h"
#include "rtx_option_layer.h"
#include "rtx_options.h"
#include "rtx_postFx.h"
#include "rtx_screenshot.h"
#include "../../util/util_string.h"

namespace dxvk {

  namespace {
    constexpr const char* kWindowTitle = "Camera###Remix Camera Window";
    // Sizes are in multiples of the font size.
    constexpr ImVec2 kWindowSize { 30.f, 36.f };
    constexpr ImVec2 kWindowMinSize { 20.f, 12.f };
    constexpr float kWindowMargin = 2.f;
    constexpr float kWidgetWidthRatio = 0.45f;
    const ImVec4 kWarningColor { 1.f, 0.75f, 0.3f, 1.f };

    RemixGui::ComboWithKey<RtFreeCamera::WorldUp> worldUpCombo {
      "World Up Direction",
      RemixGui::ComboWithKey<RtFreeCamera::WorldUp>::ComboEntries { {
        { RtFreeCamera::WorldUp::GameSettings, "From the Game Settings" },
        { RtFreeCamera::WorldUp::Y, "Y" },
        { RtFreeCamera::WorldUp::Z, "Z" },
      } }
    };

    // Something that a key does, and the option with its keys.
    struct KeyFunction {
      const char* label;
      RtxOption<VirtualKeys>* keys;
    };

    // Whether pressing all keys of a combination presses the other combination as well.
    bool includesKeys(const VirtualKeys& pressed, const VirtualKeys& other) {
      return !other.empty() && std::all_of(other.begin(), other.end(), [&pressed](const VirtualKey& key) {
        return std::find(pressed.begin(), pressed.end(), key) != pressed.end();
      });
    }

    void showKeyClash(const std::string& keys, const char* function) {
      ImGui::PushStyleColor(ImGuiCol_Text, kWarningColor);
      ImGui::TextWrapped("%s", str::format("Careful: ", keys, " is also the key for \"", function, "\". Both happen when you press it.").c_str());
      ImGui::PopStyleColor();
    }
  }

  std::string RtFreeCamera::describeState() const {
    if (m_state == State::Off) {
      return RtCamera::enableFreeCamera()
        ? "The free camera starts as soon as the game shows a 3D scene."
        : "You see the game's own camera.";
    }
    if (m_state == State::BlendingBack) {
      return "The view is gliding back to the game's camera.";
    }
    if (m_pathEditor.isPlaying()) {
      return m_playsGame
        ? "The camera moves along its path while you play the game."
        : str::format("The camera moves along its path. Press ", describeKeys(keyPlayPath()), " to stop it.");
    }
    if (m_pathEditor.isRecording()) {
      return str::format("Your movement is being recorded as a path. Press ", describeKeys(keyRecordPath()), " to stop.");
    }
    if (RtCamera::lockFreeCamera()) {
      return m_isWindowOpen
        ? "The camera is locked in place. Close this window to play the game."
        : "The camera is locked in place. The keyboard and mouse play the game.";
    }
    if (m_glide.has_value()) {
      return "The camera is gliding to a saved position.";
    }
    if (m_playsGame) {
      return "You are playing the game. The camera stays where it is.";
    }
    return m_isWindowOpen
      ? "You are moving the camera. Hold the right mouse button outside of this window to look around, or close the "
        "window to look around without it."
      : "You are moving the camera.";
  }

  bool RtFreeCamera::showMenuSection() const {
    ImGui::TextWrapped("%s", describeState().c_str());
    const bool opensWindow = ImGui::Button("Open Camera Window");
    RemixGui::SetTooltipToLastWidgetOnHover(
      str::format("Opens a small window with all controls of the free camera and hides this menu. ",
                  describeKeys(keyToggleWindow()), " does the same.").c_str());
    return opensWindow;
  }

  RtFreeCamera::MenuRequest RtFreeCamera::showWindow(bool isMenuOpen, RtxScreenshot& screenshot) {
    RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::User);

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + kWindowMargin * em, viewport->Pos.y + kWindowMargin * em), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(kWindowSize.x * em, kWindowSize.y * em), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(
      ImVec2(kWindowMinSize.x * em, kWindowMinSize.y * em),
      ImVec2(std::max(viewport->Size.x, kWindowMinSize.x * em), std::max(viewport->Size.y, kWindowMinSize.y * em)));

    if (m_state == State::Flying && showPathInWorld()) {
      m_pathEditor.showInWorld(getCameraForPath());
    }

    MenuRequest request = MenuRequest::None;
    bool staysOpen = true;
    if (ImGui::Begin(kWindowTitle, &staysOpen)) {
      ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * kWidgetWidthRatio);
      request = showWindowHeader(isMenuOpen, screenshot);

      if (ImGui::BeginTabBar("Camera Tabs")) {
        const auto showTab = [this](const char* name, void (RtFreeCamera::*showContent)()) {
          if (ImGui::BeginTabItem(name)) {
            // Only the tab's content scrolls.
            if (ImGui::BeginChild(name)) {
              ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * kWidgetWidthRatio);
              (this->*showContent)();
              ImGui::PopItemWidth();
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
          }
        };
        showTab("Move", &RtFreeCamera::showMoveTab);
        showTab("Lens", &RtFreeCamera::showLensTab);
        showTab("Path", &RtFreeCamera::showPathTab);
        showTab("View", &RtFreeCamera::showViewTab);
        ImGui::EndTabBar();
      }
      ImGui::PopItemWidth();
    }
    ImGui::End();

    if (!staysOpen) {
      closeWindow();
    }
    return request;
  }

  RtFreeCamera::MenuRequest RtFreeCamera::showWindowHeader(bool isMenuOpen, RtxScreenshot& screenshot) {
    MenuRequest request = MenuRequest::None;
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 buttonSize { (ImGui::GetContentRegionAvail().x - 2.f * style.ItemSpacing.x) / 3.f, 0.f };

    if (ImGui::Button(RtCamera::enableFreeCamera() ? "Stop Free Camera" : "Start Free Camera", buttonSize)) {
      RtCamera::enableFreeCamera.setDeferred(!RtCamera::enableFreeCamera());
    }
    ImGui::SameLine();
    if (ImGui::Button(isMenuOpen ? "Hide Remix Menu" : "Show Remix Menu", buttonSize)) {
      request = isMenuOpen ? MenuRequest::Hide : MenuRequest::Show;
    }
    ImGui::SameLine();
    if (ImGui::Button("Close", buttonSize)) {
      closeWindow();
    }
    RemixGui::SetTooltipToLastWidgetOnHover(
      str::format("Closes this window. The free camera stays on. ", describeKeys(keyToggleWindow()),
                  " opens the window again.").c_str());

    ImGui::TextWrapped("%s", describeState().c_str());

    const bool isFlying = m_state == State::Flying;
    ImGui::BeginDisabled(!isFlying || RtCamera::lockFreeCamera());
    if (ImGui::Button("Play the Game", buttonSize)) {
      switchControls();
      request = isMenuOpen ? MenuRequest::Hide : MenuRequest::None;
    }
    ImGui::EndDisabled();
    RemixGui::SetTooltipToLastWidgetOnHover(
      str::format("Closes this window and gives the keyboard and mouse to the game, while the camera stays where it is. ",
                  "Press ", describeKeys(keySwitchControls()), " to come back.").c_str());
    ImGui::SameLine();
    RemixGui::Checkbox("Lock the Camera in Place", &RtCamera::lockFreeCameraObject());

    screenshot.showButtons();
    return request;
  }

  void RtFreeCamera::showMoveTab() {
    const bool isFlying = m_state == State::Flying;

    ImGui::BeginDisabled(!isFlying);
    if (ImGui::Button("Jump to Game Camera")) {
      m_jumpToGameCamera = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Level the Horizon")) {
      free_camera::levelHorizon(m_pose, getWorldUp(), m_convention);
    }
    {
      const Vector3d worldUp = getWorldUp();
      const double roll = free_camera::rollOf(free_camera::axesOf(m_pose, m_convention), worldUp, m_convention);
      float degrees = static_cast<float>(roll / free_camera::kDegreesToRadians);
      if (RemixGui::SliderFloat("Lean", &degrees, -180.f, 180.f, "%.1f degrees", ImGuiSliderFlags_AlwaysClamp)) {
        free_camera::turnLevel(m_pose, 0.0, 0.0, degrees * free_camera::kDegreesToRadians - roll, worldUp, m_convention);
      }
    }
    ImGui::EndDisabled();

    if (RemixGui::CollapsingHeader("Saved Positions", ImGuiTreeNodeFlags_DefaultOpen)) {
      showSavedPositions();
    }

    if (RemixGui::CollapsingHeader("Speed", ImGuiTreeNodeFlags_DefaultOpen)) {
      RemixGui::DragFloat("Movement Speed", &RtCamera::freeCameraSpeedObject(), 0.1f, 0.f, 5000.0f, "%.3f");
      if (isFlying && m_speedFactor != 1.0) {
        ImGui::TextWrapped("The mouse wheel changed the speed to %.2f times this value.", m_speedFactor);
        if (ImGui::Button("Reset the Mouse Wheel's Change")) {
          m_speedFactor = 1.0;
        }
      }
      RemixGui::SliderFloat("Movement Smoothing (seconds)", &movementSmoothingObject(), 0.f, 2.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Turning Speed With the Mouse", &mouseSensitivityObject(), 0.001f, 0.f, 2.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Turning Speed With Keys", &RtCamera::freeCameraTurningSpeedObject(), 0.01f, 0.f, 3.0f, "%.3f");
      RemixGui::SliderFloat("Turn Smoothing (seconds)", &turnSmoothingObject(), 0.f, 2.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    }

    if (RemixGui::CollapsingHeader("How the Camera Moves", ImGuiTreeNodeFlags_DefaultOpen)) {
      RemixGui::Checkbox("Keep the Horizon Level", &keepHorizonLevelObject());
      RemixGui::Checkbox("Stay at the Same Height When Moving Forward", &moveForwardLevelObject());
      RemixGui::Checkbox("Follow the Game Camera's Movement", &followGameCameraObject());
      RemixGui::Checkbox("Invert Looking Up and Down", &RtCamera::freeCameraInvertYObject());
      worldUpCombo.getKey(&worldUpObject());
    }

    if (RemixGui::CollapsingHeader("Start and Stop")) {
      RemixGui::SliderFloat("Glide Back to the Game Camera (seconds)", &blendBackSecondsObject(), 0.f, kMaxBlendBackSeconds, "%.1f", ImGuiSliderFlags_AlwaysClamp);
      if (hasStartOffset()) {
        ImGui::TextWrapped("The saved settings hold a start offset, so the free camera starts away from the game's camera.");
        if (ImGui::Button("Clear the Saved Start Offset")) {
          RtCamera::freeCameraPosition.setDeferred(Vector3(0.f));
          RtCamera::freeCameraYaw.setDeferred(0.f);
          RtCamera::freeCameraPitch.setDeferred(0.f);
        }
      } else {
        ImGui::TextWrapped("The free camera starts where the game's camera is.");
      }
    }

    if (RemixGui::CollapsingHeader("Game Input")) {
      showGameInputSettings();
    }
    if (RemixGui::CollapsingHeader("Keys")) {
      showKeySettings();
    }
  }

  void RtFreeCamera::showSavedPositions() {
    if (!m_hasLoadedPositions) {
      loadSavedPositions();
    }
    const bool isFlying = m_state == State::Flying;

    RemixGui::EditText("##New Position", "Name of the new position", m_newPositionName);
    ImGui::SameLine();
    ImGui::BeginDisabled(!isFlying);
    if (ImGui::Button("Save This Position")) {
      m_savedPositions.push_back({ m_newPositionName.empty() ? str::format("Position ", m_savedPositions.size() + 1) : m_newPositionName, getShot() });
      m_newPositionName.clear();
      storeSavedPositions();
    }
    ImGui::EndDisabled();
    RemixGui::SetTooltipToLastWidgetOnHover(
      str::format("Keeps where the camera is, where it looks and its lens, in ", camera_files::resolveFolder(), ".").c_str());
    if (isFlying && m_hasOwnFocus && m_heldFocus) {
      ImGui::TextWrapped("The focus on the center of the screen is not saved with a position. Set the focus distance by hand to keep it.");
    }

    if (m_savedPositions.empty()) {
      ImGui::TextWrapped("There are no saved positions yet.");
    } else {
      RemixGui::SliderFloat("Glide Time (seconds)", &glideSecondsObject(), 0.f, kMaxGlideSeconds, "%.1f",
                            ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
      if (!isFlying) {
        ImGui::TextWrapped("Start the free camera to go to a position.");
      }
    }

    std::optional<size_t> deleted;
    for (size_t i = 0; i < m_savedPositions.size(); i++) {
      ImGui::PushID(static_cast<int>(i));
      RemixGui::EditText("##Name", "Name", m_savedPositions[i].name);
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        storeSavedPositions();
      }
      ImGui::BeginDisabled(!isFlying);
      ImGui::SameLine();
      if (ImGui::Button("Jump")) {
        goTo(m_savedPositions[i].shot, 0.0);
      }
      RemixGui::SetTooltipToLastWidgetOnHover("Moves the camera there at once.");
      ImGui::SameLine();
      if (ImGui::Button("Glide")) {
        goTo(m_savedPositions[i].shot, glideSeconds());
      }
      RemixGui::SetTooltipToLastWidgetOnHover("Moves the camera there in a straight line over the glide time. Moving the camera with the keys stops the glide.");
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Delete")) {
        deleted = i;
      }
      ImGui::PopID();
    }
    if (deleted.has_value()) {
      m_deletedPosition = { *deleted, m_savedPositions[*deleted] };
      m_savedPositions.erase(m_savedPositions.begin() + *deleted);
      storeSavedPositions();
    }

    if (m_deletedPosition.has_value() &&
        ImGui::Button(str::format("Bring Back \"", m_deletedPosition->second.name, "\"###Bring Back").c_str())) {
      const size_t index = std::min(m_deletedPosition->first, m_savedPositions.size());
      m_savedPositions.insert(m_savedPositions.begin() + index, m_deletedPosition->second);
      m_deletedPosition.reset();
      storeSavedPositions();
    }
    if (!m_positionsProblem.empty()) {
      ImGui::TextWrapped("%s", m_positionsProblem.c_str());
    }
  }

  void RtFreeCamera::showGameInputSettings() {
    RemixGui::Checkbox("Hold Back Game Input While Moving the Camera", &holdGameInputObject());
    if (!holdGameInput()) {
      ImGui::TextWrapped("The game also gets your keys and mouse while you move the camera.");
    } else if (!canHoldGameInput()) {
      ImGui::TextWrapped("Remix cannot hold back input in this game at the moment, so your keys and mouse move the camera "
                         "and the player. Show the Remix menu, turn on \"Hold Game Input in Native Hosts (restart)\" under "
                         "\"Developer Options\" in \"Dev Settings\" and restart the game. A few games read the mouse and "
                         "keyboard in a way that cannot be held back.");
    } else {
      ImGui::TextWrapped("The game gets no keys and mouse while you move the camera.");
    }
  }

  void RtFreeCamera::showLensTab() {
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
  }

  void RtFreeCamera::showPathTab() {
    m_pathEditor.show(getCameraForPath());
  }

  void RtFreeCamera::showViewTab() {
    RemixGui::Checkbox("Hide the First-Person Weapon and Hands", &hideViewModelObject());
    RemixGui::Checkbox("Remix Logic Uses the Free Camera", &RtCamera::useFreeCameraForComponentsObject());
  }

  void RtFreeCamera::showKeySettings() {
    using Keys = RtxOptions::FreeCam;
    const KeyFunction cameraKeys[] = {
      { "Move Forward", &Keys::keyMoveForwardObject() },
      { "Move Back", &Keys::keyMoveBackObject() },
      { "Move Left", &Keys::keyMoveLeftObject() },
      { "Move Right", &Keys::keyMoveRightObject() },
      { "Move Up", &Keys::keyMoveUpObject() },
      { "Move Down", &Keys::keyMoveDownObject() },
      { "Move Faster (Hold)", &Keys::keyMoveFasterObject() },
      { "Move Slower (Hold)", &keyMoveSlowerObject() },
      { "Look Up", &Keys::keyPitchDownObject() },
      { "Look Down", &Keys::keyPitchUpObject() },
      { "Look Left", &Keys::keyYawLeftObject() },
      { "Look Right", &Keys::keyYawRightObject() },
      { "Lean Left", &keyRollLeftObject() },
      { "Lean Right", &keyRollRightObject() },
      { "Level the Horizon", &keyLevelHorizonObject() },
      { "Jump to the Game's Camera", &keyJumpToGameCameraObject() },
      { "Switch Between Camera and Game", &keySwitchControlsObject() },
      { "Open or Close This Window", &keyToggleWindowObject() },
      { "Play or Stop the Path", &keyPlayPathObject() },
      { "Add a Key to the Path", &keyAddPathKeyObject() },
      { "Start or Stop Recording a Path", &keyRecordPathObject() },
    };
    const KeyFunction otherKeys[] = {
      { "Take Screenshot", &RtxScreenshot::hotkeyObject() },
      { "Copy Screenshot to Clipboard", &RtxScreenshot::copyHotkeyObject() },
      { "Open or Close the Remix Menu", &RtxOptions::remixMenuKeyBindsObject() },
      { "Show or Hide the Performance Display", &RtxOptions::dxvkHudToggleKeyBindsObject() },
      { "Capture the Scene", &RtxOptions::captureHotKeyObject() },
    };

    for (const KeyFunction& function : cameraKeys) {
      RemixGui::InputKeyBind(function.label, function.keys);
      const VirtualKeys& keys = function.keys->get();
      for (const KeyFunction& other : cameraKeys) {
        if (other.keys != function.keys && includesKeys(keys, other.keys->get()) && includesKeys(other.keys->get(), keys)) {
          showKeyClash(describeKeys(other.keys->get()), other.label);
        }
      }
      for (const KeyFunction& other : otherKeys) {
        if (includesKeys(keys, other.keys->get())) {
          showKeyClash(describeKeys(other.keys->get()), other.label);
        }
      }
    }

    ImGui::Separator();
    RtxScreenshot::showKeySettings();
  }

}
