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
#include <cstdio>

#include "rtx_camera_path_editor.h"
#include "rtx_camera_files.h"
#include "rtx_free_camera.h"
#include "rtx_imgui.h"
#include "../imgui/imgui_internal.h"
#include "../../util/log/log.h"
#include "../../util/util_string.h"

namespace dxvk {

  using namespace free_camera;

  namespace {
    constexpr double kDegree = free_camera::kDegreesToRadians;
    constexpr const wchar_t* kFileExtension = L".campath";
    constexpr const char* kFileSuffix = ".campath";
    constexpr double kRecordInterval = 0.1;
    constexpr double kMaxRecordSeconds = 600.0;
    // How far a recorded path may be from the recorded movement.
    constexpr double kRecordedDistanceMeters = 0.02;
    constexpr double kRecordedAngle = 0.25 * kDegree;
    // A larger step to the first view of a path is a cut.
    constexpr double kJumpMeters = 2.0;
    constexpr double kJumpAngle = 20.0 * kDegree;

    constexpr float kMaxPathSeconds = 3600.f;
    constexpr double kShortestTimeline = 5.0;
    constexpr double kShortestVisibleTime = 0.1;
    constexpr double kWheelZoom = 1.25;
    // Sizes are in multiples of the font size.
    constexpr float kTimelineHeight = 4.f;
    constexpr float kRulerHeight = 1.6f;
    constexpr float kKeySize = 0.45f;
    constexpr float kTickDistance = 4.5f;

    constexpr size_t kPreviewPointsPerSegment = 32;
    constexpr size_t kMaxPreviewPoints = 8000;
    constexpr double kPreviewNearMeters = 0.05;
    constexpr double kPreviewCameraMeters = 0.25;

    constexpr ImU32 kPathColor = IM_COL32(90, 200, 255, 220);
    constexpr ImU32 kKeyColor = IM_COL32(255, 255, 255, 230);
    constexpr ImU32 kSelectedColor = IM_COL32(255, 190, 70, 255);
    constexpr ImU32 kPlayheadColor = IM_COL32(255, 90, 90, 255);
    constexpr ImU32 kShadowColor = IM_COL32(0, 0, 0, 140);

    RemixGui::ComboWithKey<Arrival> arrivalCombo {
      "The Camera Comes Here",
      RemixGui::ComboWithKey<Arrival>::ComboEntries { {
        { Arrival::Smooth, "On a Smooth Curve" },
        { Arrival::Straight, "In a Straight Line" },
        { Arrival::Cut, "With a Cut" },
      } }
    };

    double lengthOf(const Vector3d& v) {
      return std::sqrt(dot(v, v));
    }

    bool isJump(const CameraShot& from, const CameraShot& to, double meter) {
      const Vector3d turn = rotationVectorOf(conjugate(from.pose.orientation) * to.pose.orientation);
      return lengthOf(to.pose.position - from.pose.position) > kJumpMeters * meter || lengthOf(turn) > kJumpAngle;
    }

    // Returns a round distance in seconds between two marks of the ruler that is not shorter than the given one.
    double tickStepFor(double seconds) {
      for (const double step : { 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0, 300.0, 600.0 }) {
        if (step >= seconds) {
          return step;
        }
      }
      return 1800.0;
    }

    void drawKey(ImDrawList* drawList, const ImVec2& center, float size, Arrival arrival, bool isSelected) {
      const ImU32 color = isSelected ? kSelectedColor : kKeyColor;
      if (arrival == Arrival::Cut) {
        drawList->AddRectFilled(ImVec2(center.x - 0.7f * size, center.y - size), ImVec2(center.x + 0.7f * size, center.y + size), color);
      } else {
        drawList->AddNgonFilled(center, size * 1.2f, color, 4);
      }
    }
  }

  void CameraPathEditor::rebuild() {
    m_sampler = CameraPathSampler { m_path, m_worldUp, m_convention };
    m_passTimes.resize(m_path.keys.size());
    for (size_t i = 0; i < m_passTimes.size(); i++) {
      m_passTimes[i] = m_sampler.getPassTime(i);
    }
    if (m_selectedKey.has_value() && *m_selectedKey >= m_path.keys.size()) {
      m_selectedKey.reset();
    }
    m_playhead = std::clamp(m_playhead, m_sampler.getStart(), m_sampler.getEnd());

    m_previewPoints.clear();
    const size_t segments = m_path.keys.empty() ? 0 : m_path.keys.size() - 1;
    const size_t pointsPerSegment = std::clamp(kMaxPreviewPoints / std::max(segments, size_t(1)), size_t(1), kPreviewPointsPerSegment);
    for (size_t i = 0; i < m_path.keys.size(); i++) {
      const bool isCut = i == 0 || m_path.keys[i].arrival == Arrival::Cut;
      for (size_t point = 1; !isCut && point < pointsPerSegment; point++) {
        const double part = double(point) / double(pointsPerSegment);
        m_previewPoints.push_back({ m_sampler.at(m_passTimes[i - 1] + part * (m_passTimes[i] - m_passTimes[i - 1])).pose.position, false });
      }
      m_previewPoints.push_back({ m_path.keys[i].shot.pose.position, isCut });
    }
  }

  void CameraPathEditor::useCamera(const Camera& camera) {
    const Vector3d upChange = camera.worldUp - m_worldUp;
    if (dot(upChange, upChange) > 0.0 || camera.convention.mirror != m_convention.mirror || camera.convention.forwardSign != m_convention.forwardSign) {
      m_worldUp = camera.worldUp;
      m_convention = camera.convention;
      rebuild();
    }
  }

  void CameraPathEditor::movePlayhead(double time) {
    m_isPlaying = false;
    m_playhead = std::clamp(time, m_sampler.getStart(), m_sampler.getEnd());
    m_goesToPlayhead = true;
  }

  template<typename Change>
  void CameraPathEditor::changeAtOnce(const Change& change) {
    if (m_pathBeforeEdit.has_value()) {
      m_history.store(*m_pathBeforeEdit);
      m_pathBeforeEdit.reset();
    }
    m_history.store(m_path);
    change();
    m_isSaved = false;
    rebuild();
  }

  void CameraPathEditor::setPath(const CameraPath& path) {
    changeAtOnce([&] { m_path = path; });
    m_isPlaying = false;
    m_goesToPlayhead = false;
    m_selectedKey.reset();
    m_visibleTimes.reset();
    m_playhead = m_sampler.getStart();
  }

  std::optional<CameraPathEditor::Step> CameraPathEditor::advance(double seconds, const Camera& camera) {
    useCamera(camera);
    if (m_sampler.isEmpty()) {
      m_isPlaying = false;
      m_goesToPlayhead = false;
      return std::nullopt;
    }

    if (m_goesToPlayhead || (m_isPlaying && m_startsPlaying)) {
      m_goesToPlayhead = false;
      m_startsPlaying = false;
      const CameraShot shot = m_sampler.at(m_playhead);
      return Step { shot, isJump(camera.shot, shot, camera.meter) };
    }
    if (!m_isPlaying) {
      return std::nullopt;
    }

    bool cut = false;
    const double start = m_sampler.getStart();
    const double end = m_sampler.getEnd();
    double time = m_playhead + seconds * m_playbackSpeed;
    if (time >= end && m_path.loops && end > start) {
      time = start + std::fmod(time - start, end - start);
      cut = !m_sampler.isClosed() || m_sampler.hasCutBetween(m_playhead, end) || m_sampler.hasCutBetween(start, time);
    } else {
      time = std::min(time, end);
      cut = m_sampler.hasCutBetween(m_playhead, time);
      m_isPlaying = time < end;
    }
    m_playhead = time;
    return Step { m_sampler.at(time), cut };
  }

  void CameraPathEditor::togglePlay(const Camera& camera) {
    if (m_isPlaying || m_sampler.isEmpty()) {
      m_isPlaying = false;
      return;
    }
    if (m_isRecording) {
      finishRecording(camera);
    }
    if (m_playhead >= m_sampler.getEnd()) {
      m_playhead = m_sampler.getStart();
    }
    m_isPlaying = true;
    m_startsPlaying = true;
  }

  void CameraPathEditor::toggleRecording(const Camera& camera) {
    if (m_isRecording) {
      finishRecording(camera);
      return;
    }
    m_isPlaying = false;
    m_goesToPlayhead = false;
    m_isRecording = true;
    m_recordedSeconds = 0.0;
    m_recordedKeys.clear();
    PathKey key;
    key.shot = camera.shot;
    m_recordedKeys.push_back(key);
  }

  void CameraPathEditor::record(double seconds, const Camera& camera) {
    if (!m_isRecording) {
      return;
    }
    m_recordedSeconds += seconds;
    if (m_recordedSeconds >= m_recordedKeys.back().time + kRecordInterval) {
      PathKey key;
      key.time = m_recordedSeconds;
      key.shot = camera.shot;
      m_recordedKeys.push_back(key);
    }
    if (m_recordedSeconds >= kMaxRecordSeconds) {
      finishRecording(camera);
    }
  }

  void CameraPathEditor::finishRecording(const Camera& camera) {
    m_isRecording = false;
    if (m_recordedSeconds >= m_recordedKeys.back().time + kMinKeyGap) {
      PathKey key;
      key.time = m_recordedSeconds;
      key.shot = camera.shot;
      m_recordedKeys.push_back(key);
    }
    if (m_recordedKeys.size() < 2) {
      return;
    }
    ThinningLimits limits;
    limits.distance = kRecordedDistanceMeters * camera.meter;
    limits.angle = kRecordedAngle;
    CameraPath path;
    path.name = m_path.name;
    path.keys = thinKeys(m_recordedKeys, limits, camera.worldUp, camera.convention);
    m_recordedKeys.clear();
    useCamera(camera);
    setPath(path);
  }

  std::string CameraPathEditor::addKey(const Camera& camera) {
    useCamera(camera);
    if (m_isRecording) {
      return "No key was added, because your movement is being recorded.";
    }
    PathKey key;
    key.shot = camera.shot;
    key.time = timeForNewKey(m_path, m_sampler.getKeyTime(m_playhead), RtFreeCamera::secondsBetweenKeys());
    changeAtOnce([&] { m_selectedKey = insertKey(m_path, key); });
    m_isPlaying = false;
    m_goesToPlayhead = false;
    m_playhead = m_passTimes[*m_selectedKey];
    return str::format("Key ", *m_selectedKey + 1, " of ", m_path.keys.size(), " added at ", std::round(m_playhead * 100.0) / 100.0, " seconds.");
  }

  void CameraPathEditor::stop(const Camera& camera) {
    m_isPlaying = false;
    m_goesToPlayhead = false;
    if (m_isRecording) {
      finishRecording(camera);
    }
  }

  void CameraPathEditor::show(const Camera& camera) {
    useCamera(camera);
    const CameraPath pathAtStart = m_path;

    if (m_path.keys.empty()) {
      ImGui::TextWrapped("A path moves the camera through your keys. Move the camera to where the path starts and press "
                         "\"Add a Key Here\". Then move on and add more keys. Or record your movement.");
    }
    ImGui::BeginDisabled(m_isRecording);
    showTimeline();
    ImGui::EndDisabled();
    showPlayback(camera);
    ImGui::BeginDisabled(m_isRecording);
    showKeyButtons(camera);
    showSelectedKey();
    showPathSettings();
    showFiles(camera);
    ImGui::EndDisabled();

    // Everything that the user does until the mouse button or the text field is let go is one step to undo.
    if (m_isChanged) {
      m_isChanged = false;
      m_isSaved = false;
      if (!m_pathBeforeEdit.has_value()) {
        m_pathBeforeEdit = pathAtStart;
      }
      rebuild();
    }
    if (m_pathBeforeEdit.has_value() && !ImGui::IsAnyItemActive()) {
      m_history.store(*m_pathBeforeEdit);
      m_pathBeforeEdit.reset();
    }
  }

  void CameraPathEditor::showTimeline() {
    const float em = ImGui::GetFontSize();
    const ImVec2 size { std::max(ImGui::GetContentRegionAvail().x, 10.f * em), kTimelineHeight * em };
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##Timeline", size);
    ImGui::SetItemUsingMouseWheel();
    const bool isActive = ImGui::IsItemActive();
    const bool isHovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();

    if (!isActive) {
      m_isDraggingKey = false;
      m_shownTimes = m_visibleTimes.value_or(std::pair { 0.0, std::max(1.05 * m_sampler.getEnd(), kShortestTimeline) });
    }
    const float margin = em;
    const float width = size.x - 2.f * margin;
    const auto xOf = [&](double time) {
      return origin.x + margin + static_cast<float>((time - m_shownTimes.first) / (m_shownTimes.second - m_shownTimes.first)) * width;
    };
    const auto timeOf = [&](float x) {
      return m_shownTimes.first + double(x - origin.x - margin) / double(width) * (m_shownTimes.second - m_shownTimes.first);
    };
    const float keyY = origin.y + 0.5f * (kRulerHeight * em + size.y);
    const float keySize = kKeySize * em;

    if (isHovered && !isActive && io.MouseWheel != 0.f) {
      const double visible = m_shownTimes.second - m_shownTimes.first;
      if (io.KeyShift) {
        const double shift = std::max(-0.1 * double(io.MouseWheel) * visible, -m_shownTimes.first);
        m_visibleTimes = { m_shownTimes.first + shift, m_shownTimes.second + shift };
      } else {
        const double center = timeOf(io.MousePos.x);
        const double zoom = std::max(std::pow(kWheelZoom, -double(io.MouseWheel)), kShortestVisibleTime / visible);
        const double start = std::max(center - (center - m_shownTimes.first) * zoom, 0.0);
        m_visibleTimes = { start, start + std::min(visible * zoom, 2.0 * kMaxPathSeconds) };
      }
      m_shownTimes = *m_visibleTimes;
    }

    // The key under the cursor.
    std::optional<size_t> hoveredKey;
    if (isHovered && io.MousePos.y > origin.y + kRulerHeight * em) {
      float nearest = 1.5f * keySize;
      for (size_t i = 0; i < m_passTimes.size(); i++) {
        const float distance = std::abs(xOf(m_passTimes[i]) - io.MousePos.x);
        if (distance <= nearest) {
          nearest = distance;
          hoveredKey = i;
        }
      }
    }

    if (ImGui::IsItemActivated()) {
      m_isDraggingKey = hoveredKey.has_value();
      if (hoveredKey.has_value()) {
        m_selectedKey = hoveredKey;
      }
    }
    if (isActive && !m_isDraggingKey && !m_path.keys.empty()) {
      const double time = std::clamp(timeOf(io.MousePos.x), m_sampler.getStart(), m_sampler.getEnd());
      if (time != m_playhead || m_isPlaying) {
        movePlayhead(time);
      }
    } else if (isActive && m_isDraggingKey && m_selectedKey.has_value() && !m_path.constantSpeed && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
      const double before = m_path.keys[*m_selectedKey].time;
      moveKey(m_path, *m_selectedKey, std::min(timeOf(io.MousePos.x), double(kMaxPathSeconds)), io.KeyShift);
      m_isChanged |= m_path.keys[*m_selectedKey].time != before;
    }
    if (isHovered && hoveredKey.has_value() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      movePlayhead(m_passTimes[*hoveredKey]);
    }
    if (isHovered && !isActive) {
      if (hoveredKey.has_value()) {
        const PathKey& key = m_path.keys[*hoveredKey];
        ImGui::SetTooltip("%s", str::format("Key ", *hoveredKey + 1, key.name.empty() ? "" : " \"" + key.name + "\"", ", ",
                                            std::round(m_passTimes[*hoveredKey] * 100.0) / 100.0, " seconds. Double-click to go there.\n",
                                            m_path.constantSpeed ? "\"Move at One Speed\" sets the times, so keys cannot be dragged."
                                                                 : "Drag to change its time. Hold Shift to move all later keys along.").c_str());
      } else {
        ImGui::SetTooltip("Drag to move the camera along the path.\nMouse wheel: show more or less time. Shift + mouse wheel: earlier or later.");
      }
    }

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImVec2 end { origin.x + size.x, origin.y + size.y };
    const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 tickColor = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    drawList->AddRectFilled(origin, end, ImGui::GetColorU32(ImGuiCol_FrameBg), ImGui::GetStyle().FrameRounding);
    drawList->PushClipRect(origin, end, true);

    const double visible = m_shownTimes.second - m_shownTimes.first;
    const double tickStep = tickStepFor(visible * kTickDistance * em / width);
    for (double tick = std::ceil(m_shownTimes.first / tickStep); tick * tickStep <= m_shownTimes.second; tick += 1.0) {
      char text[32];
      const double time = tick * tickStep;
      std::snprintf(text, sizeof(text), tickStep < 0.1 ? "%.2f s" : tickStep < 1.0 ? "%.1f s" : "%.0f s", time);
      const float x = xOf(time);
      drawList->AddLine(ImVec2(x, origin.y), ImVec2(x, end.y), tickColor, 1.f);
      drawList->AddText(ImVec2(x + 0.2f * em, origin.y + 0.1f * em), textColor, text);
    }
    for (size_t i = 1; i < m_passTimes.size(); i++) {
      if (m_path.keys[i].arrival != Arrival::Cut) {
        drawList->AddLine(ImVec2(xOf(m_passTimes[i - 1]), keyY), ImVec2(xOf(m_passTimes[i]), keyY), kPathColor, 0.15f * em);
      }
    }
    for (size_t i = 0; i < m_passTimes.size(); i++) {
      drawKey(drawList, ImVec2(xOf(m_passTimes[i]), keyY), hoveredKey == i ? 1.25f * keySize : keySize, i > 0 ? m_path.keys[i].arrival : Arrival::Smooth,
              m_selectedKey == i);
    }
    if (!m_path.keys.empty()) {
      const float x = xOf(m_playhead);
      drawList->AddLine(ImVec2(x, origin.y), ImVec2(x, end.y), kPlayheadColor, std::max(0.12f * em, 1.f));
      drawList->AddTriangleFilled(ImVec2(x - 0.4f * em, origin.y), ImVec2(x + 0.4f * em, origin.y), ImVec2(x, origin.y + 0.6f * em), kPlayheadColor);
    }
    drawList->PopClipRect();
  }

  void CameraPathEditor::showPlayback(const Camera& camera) {
    if (m_isRecording) {
      ImGui::TextWrapped("Your movement is being recorded: %.1f seconds.", m_recordedSeconds);
    } else if (!m_path.keys.empty()) {
      ImGui::TextWrapped("%s at %.2f of %.2f seconds.", m_isPlaying ? "Playing" : "Stopped", m_playhead - m_sampler.getStart(),
                         m_sampler.getEnd() - m_sampler.getStart());
    }

    ImGui::BeginDisabled(!camera.isFlying || m_isRecording || m_path.keys.empty());
    if (ImGui::Button("Go to Start")) {
      movePlayhead(m_sampler.getStart());
    }
    ImGui::SameLine();
    if (ImGui::Button(m_isPlaying ? "Stop###Play" : "Play###Play")) {
      togglePlay(camera);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!camera.isFlying);
    if (ImGui::Button(m_isRecording ? "Stop Recording###Record" : "Record My Movement as a Path###Record")) {
      toggleRecording(camera);
    }
    ImGui::EndDisabled();
    RemixGui::SetTooltipToLastWidgetOnHover("Turns the way you move the camera into keys. It replaces the path that is open, and Undo brings that back. "
                                            "This is no video recording.");
    if (!camera.isFlying) {
      ImGui::TextWrapped("Start the free camera to play a path or to add keys.");
    }
    RemixGui::SliderFloat("Playback Speed", &m_playbackSpeed, 0.1f, 4.f, "%.2f x", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
  }

  void CameraPathEditor::showKeyButtons(const Camera& camera) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool hasKeys = !io.WantTextInput && io.KeyCtrl && !io.KeyAlt && !m_isRecording;
    const bool isEditing = m_pathBeforeEdit.has_value();

    ImGui::BeginDisabled(!camera.isFlying);
    if (ImGui::Button("Add a Key Here")) {
      addKey(camera);
    }
    ImGui::EndDisabled();
    RemixGui::SetTooltipToLastWidgetOnHover("Adds the camera's view to the path. With the red marker at the end, the path gets longer. "
                                            "With the marker in the middle, the key goes there.");
    ImGui::SameLine();
    ImGui::BeginDisabled(isEditing || !m_history.canUndo());
    if (ImGui::Button("Undo") || (hasKeys && !isEditing && m_history.canUndo() && ImGui::IsKeyPressed(ImGuiKey_Z))) {
      m_history.undo(m_path);
      m_isSaved = false;
      rebuild();
    }
    ImGui::EndDisabled();
    RemixGui::SetTooltipToLastWidgetOnHover("Takes back the last change to the path. Ctrl + Z does the same while this tab is open.");
    ImGui::SameLine();
    ImGui::BeginDisabled(isEditing || !m_history.canRedo());
    if (ImGui::Button("Redo") || (hasKeys && !isEditing && m_history.canRedo() && ImGui::IsKeyPressed(ImGuiKey_Y))) {
      m_history.redo(m_path);
      m_isSaved = false;
      rebuild();
    }
    ImGui::EndDisabled();
    RemixGui::SetTooltipToLastWidgetOnHover("Makes the change again that you took back. Ctrl + Y does the same while this tab is open.");
    if (m_visibleTimes.has_value()) {
      ImGui::SameLine();
      if (ImGui::Button("Show the Whole Path")) {
        m_visibleTimes.reset();
      }
    }

    if (!m_selectedKey.has_value()) {
      return;
    }
    ImGui::BeginDisabled(!camera.isFlying);
    if (ImGui::Button("Go to This Key")) {
      movePlayhead(m_passTimes[*m_selectedKey]);
    }
    ImGui::SameLine();
    if (ImGui::Button("Set to Current View")) {
      m_path.keys[*m_selectedKey].shot = camera.shot;
      m_isChanged = true;
    }
    ImGui::EndDisabled();
    RemixGui::SetTooltipToLastWidgetOnHover("Gives the selected key the place, view direction and lens that the camera has now.");
    ImGui::SameLine();
    if (ImGui::Button("Delete Key") || (!io.WantTextInput && !io.KeyCtrl && !io.KeyAlt && !m_isRecording && ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Delete))) {
      const size_t index = *m_selectedKey;
      changeAtOnce([&] {
        m_path.keys.erase(m_path.keys.begin() + index);
        m_selectedKey.reset();
      });
    }
  }

  void CameraPathEditor::showSelectedKey() {
    if (!m_selectedKey.has_value()) {
      if (!m_path.keys.empty()) {
        ImGui::TextWrapped("Click a key in the timeline to change it.");
      }
      return;
    }
    const size_t index = *m_selectedKey;
    if (!RemixGui::CollapsingHeader(str::format("Key ", index + 1, " of ", m_path.keys.size(), "###Selected Key").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
      return;
    }
    PathKey& key = m_path.keys[index];
    ImGui::PushID("Selected Key");

    m_isChanged |= RemixGui::EditText("Name", "Name of the key", key.name);

    ImGui::BeginDisabled(m_path.constantSpeed);
    float time = static_cast<float>(m_passTimes.size() > index && m_path.constantSpeed ? m_passTimes[index] : key.time);
    if (RemixGui::DragFloat("Time (seconds)", &time, 0.02f, 0.f, kMaxPathSeconds, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
      moveKey(m_path, index, time, ImGui::GetIO().KeyShift);
      m_isChanged = true;
    }
    ImGui::EndDisabled();

    if (index > 0) {
      m_isChanged |= arrivalCombo.getKey(&key.arrival);
      if (key.arrival == Arrival::Cut) {
        ImGui::TextWrapped("The camera waits at the key before and then jumps here.");
      }
    }

    // At one speed, only the ends of the path can slow down.
    const bool isEnd = index == 0 || index + 1 == m_path.keys.size() || key.arrival == Arrival::Cut || m_path.keys[index + 1].arrival == Arrival::Cut;
    ImGui::BeginDisabled(m_path.constantSpeed && !isEnd);
    float ease = static_cast<float>(100.0 * key.ease);
    if (RemixGui::SliderFloat("Slow Down Here", &ease, 0.f, 100.f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp)) {
      key.ease = 0.01 * ease;
      m_isChanged = true;
    }
    ImGui::EndDisabled();
    RemixGui::SetTooltipToLastWidgetOnHover("0 passes the key at full speed. 100 comes to rest there.");

    float degrees = static_cast<float>(key.shot.lens.fieldOfView / kDegree);
    const std::string format = str::format("%.1f degrees (", std::lround(focalLengthOf(key.shot.lens.fieldOfView)), " mm)");
    if (RemixGui::SliderFloat("Field of View", &degrees, static_cast<float>(kMinFieldOfView / kDegree),
                              static_cast<float>(kMaxFieldOfView / kDegree), format.c_str(), ImGuiSliderFlags_AlwaysClamp)) {
      key.shot.lens.fieldOfView = degrees * kDegree;
      m_isChanged = true;
    }
    double position[3] = { key.shot.pose.position.x, key.shot.pose.position.y, key.shot.pose.position.z };
    if (ImGui::InputScalarN("Position", ImGuiDataType_Double, position, 3, nullptr, nullptr, "%.2f") &&
        std::all_of(std::begin(position), std::end(position), [](double value) { return std::abs(value) <= camera_text::kMaxNumber; })) {
      key.shot.pose.position = Vector3d { position[0], position[1], position[2] };
      m_isChanged = true;
    }
    if (key.shot.lens.hasFocus) {
      ImGui::TextWrapped("The focus is at %.2f meters with f/%.1f. The focus moves between keys that both have one.", key.shot.lens.focusMeters, key.shot.lens.fNumber);
    }
    ImGui::PopID();
  }

  void CameraPathEditor::showPathSettings() {
    if (!RemixGui::CollapsingHeader("Path Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
      return;
    }
    ImGui::PushID("Path Settings");
    RemixGui::DragFloat("Seconds Between New Keys", &RtFreeCamera::secondsBetweenKeysObject(), 0.05f, 0.1f, 60.f, "%.1f", ImGuiSliderFlags_AlwaysClamp);

    ImGui::BeginDisabled(m_path.keys.size() < 2);
    float length = static_cast<float>(m_sampler.getEnd() - m_sampler.getStart());
    if (RemixGui::DragFloat("Length (seconds)", &length, 0.05f, 0.1f, kMaxPathSeconds, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
      setPathLength(m_path, length);
      m_isChanged = true;
    }
    ImGui::EndDisabled();
    RemixGui::SetTooltipToLastWidgetOnHover("Makes the whole path faster or slower.");

    m_isChanged |= RemixGui::Checkbox("Move at One Speed", &m_path.constantSpeed);
    RemixGui::SetTooltipToLastWidgetOnHover("The camera moves at the same speed along the whole path. The times of the keys then follow from their places.");
    if (!m_path.keys.empty()) {
      const auto showRest = [this](const char* label, PathKey& key) {
        bool isAtRest = key.ease >= 1.0;
        if (RemixGui::Checkbox(label, &isAtRest)) {
          key.ease = isAtRest ? 1.0 : 0.0;
          m_isChanged = true;
        }
      };
      showRest("Start Slowly", m_path.keys.front());
      showRest("End Slowly", m_path.keys.back());
    }
    m_isChanged |= RemixGui::Checkbox("Repeat", &m_path.loops);
    if (m_path.loops && m_path.keys.size() > 2) {
      ImGui::TextWrapped(m_sampler.isClosed() ? "The path ends where it starts, so it repeats without a jump."
                                              : "The camera jumps from the end to the start. Give the last key the same view as the first one for a round trip without a jump.");
      if (!m_sampler.isClosed() && m_path.keys.back().arrival != Arrival::Cut && ImGui::Button("Add a Key That Closes the Round Trip")) {
        PathKey key = m_path.keys.front();
        key.arrival = Arrival::Smooth;
        key.name.clear();
        key.time = m_path.keys.back().time + RtFreeCamera::secondsBetweenKeys();
        m_path.keys.push_back(key);
        m_isChanged = true;
      }
    }
    RemixGui::Checkbox("Show the Path in the World", &RtFreeCamera::showPathInWorldObject());
    RemixGui::SetTooltipToLastWidgetOnHover("Draws the path over the picture while this window is open and the path does not play. Screenshots never show it.");
    ImGui::PopID();
  }

  void CameraPathEditor::save(const Camera& camera) {
    const std::string name = camera_files::cleanName(m_fileName);
    if (name.empty()) {
      m_fileMessage = "Type a name for the file first.";
      return;
    }
    m_path.name = name;
    if (camera_files::write(name + kFileSuffix, writeCameraPath(m_path, camera.world))) {
      m_isSaved = true;
      m_fileName = name;
      m_fileMessage = str::format("Saved as \"", name, "\".");
    } else {
      m_fileMessage = str::format("The path could not be saved in ", camera_files::resolveFolder(), ".");
    }
    m_hasListedFiles = false;
  }

  void CameraPathEditor::open(const Camera& camera, const std::string& name) {
    std::string text;
    CameraPath path;
    WorldInfo world = camera.world;
    std::string problem = "The file cannot be opened.";
    if (camera_files::read(name + kFileSuffix, text)) {
      problem = readCameraPath(text, path, world);
    }
    if (!problem.empty()) {
      m_fileMessage = str::format("\"", name, "\" was not opened. ", problem);
      Logger::warn(str::format("[Free camera] ", m_fileMessage));
      return;
    }
    path.name = name;
    setPath(path);
    m_isSaved = true;
    m_fileName = name;
    m_fileMessage = str::format("\"", name, "\" is open.");
    if (world.zUp != camera.world.zUp || world.mirror != camera.world.mirror) {
      m_fileMessage += " It was saved in a game with other directions, so the view may be tilted or mirrored.";
    } else if (std::abs(world.sceneScale / camera.world.sceneScale - 1.0) > 0.01) {
      m_fileMessage += " It was saved with another scene scale, so it may be too large or too small for this game.";
    }
  }

  void CameraPathEditor::showFiles(const Camera& camera) {
    if (!RemixGui::CollapsingHeader("Files", ImGuiTreeNodeFlags_DefaultOpen)) {
      return;
    }
    ImGui::PushID("Files");
    if (!m_hasListedFiles) {
      m_files = camera_files::list(kFileExtension);
      m_hasListedFiles = true;
    }

    RemixGui::EditText("##File Name", "Name of the path", m_fileName);
    ImGui::SameLine();
    const bool replaces = std::find(m_files.begin(), m_files.end(), camera_files::cleanName(m_fileName)) != m_files.end();
    ImGui::BeginDisabled(m_path.keys.empty() || m_fileName.empty());
    if (ImGui::Button(replaces ? "Replace File###Save" : "Save###Save")) {
      save(camera);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_path.keys.empty());
    if (ImGui::Button("New Path")) {
      setPath(CameraPath {});
      m_isSaved = true;
      m_fileName.clear();
      m_fileMessage = "Undo brings the last path back.";
    }
    ImGui::EndDisabled();
    if (!m_isSaved && !m_path.keys.empty()) {
      ImGui::TextWrapped("The path has changes that are not saved. They are lost when the game closes.");
    }
    if (!m_fileMessage.empty()) {
      ImGui::TextWrapped("%s", m_fileMessage.c_str());
    }

    // Opening a path keeps the last one for Undo, so it needs no question first.
    std::optional<std::string> opened;
    for (const std::string& name : m_files) {
      ImGui::PushID(name.c_str());
      if (ImGui::Button("Open")) {
        opened = name;
      }
      ImGui::SameLine();
      ImGui::TextUnformatted(name.c_str());
      ImGui::PopID();
    }
    if (opened.has_value()) {
      open(camera, *opened);
    }
    if (ImGui::Button("Look for New Files")) {
      m_hasListedFiles = false;
    }
    RemixGui::SetTooltipToLastWidgetOnHover(str::format("Paths are in ", camera_files::resolveFolder(), ".").c_str());
    ImGui::PopID();
  }

  void CameraPathEditor::showInWorld(const Camera& camera) const {
    if (m_path.keys.empty() || m_isPlaying || m_isRecording) {
      return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize();
    ImDrawList* drawList = ImGui::GetBackgroundDrawList();
    const double meter = std::max(camera.meter, 1e-6);
    const ScreenProjection projection { camera.shot.pose, camera.convention, camera.shot.lens.fieldOfView,
                                        double(viewport->Size.x) / std::max(double(viewport->Size.y), 1.0), kPreviewNearMeters * meter };
    const auto drawLine = [&](const Vector3d& start, const Vector3d& end, ImU32 color, float thickness) {
      ScreenProjection::Line line;
      // Far outside of the screen, the numbers are too large to draw.
      constexpr double kFarOutside = 20.0;
      if (!projection.project(start, end, line) ||
          std::max({ std::abs(line.startX), std::abs(line.startY), std::abs(line.endX), std::abs(line.endY) }) > kFarOutside) {
        return;
      }
      const auto toScreen = [&](double x, double y) {
        return ImVec2(viewport->Pos.x + static_cast<float>(x) * viewport->Size.x, viewport->Pos.y + static_cast<float>(y) * viewport->Size.y);
      };
      const ImVec2 a = toScreen(line.startX, line.startY);
      const ImVec2 b = toScreen(line.endX, line.endY);
      drawList->AddLine(a, b, kShadowColor, thickness + 0.15f * em);
      drawList->AddLine(a, b, color, thickness);
    };

    for (size_t i = 1; i < m_previewPoints.size(); i++) {
      if (!m_previewPoints[i].second) {
        drawLine(m_previewPoints[i - 1].first, m_previewPoints[i].first, kPathColor, 0.12f * em);
      }
    }

    // A small camera shows where each key looks.
    const auto drawCamera = [&](const CameraShot& shot, ImU32 color) {
      const CameraAxes axes = axesOf(shot.pose, camera.convention);
      const double depth = kPreviewCameraMeters * meter;
      const double halfHeight = std::min(std::tan(0.5 * shot.lens.fieldOfView), 1.5) * depth;
      const Vector3d up = halfHeight * axes.up;
      const Vector3d right = (halfHeight * 16.0 / 9.0) * axes.right;
      const Vector3d center = shot.pose.position + depth * axes.forward;
      const Vector3d corners[] = { center + up - right, center + up + right, center - up + right, center - up - right };
      for (size_t i = 0; i < 4; i++) {
        drawLine(shot.pose.position, corners[i], color, 0.08f * em);
        drawLine(corners[i], corners[(i + 1) % 4], color, 0.08f * em);
      }
      // The mark shows which side is up.
      drawLine(center + up, center + 1.4 * up, color, 0.08f * em);
    };
    for (size_t i = 0; i < m_path.keys.size(); i++) {
      drawCamera(m_path.keys[i].shot, m_selectedKey == i ? kSelectedColor : kKeyColor);
    }
    drawCamera(m_sampler.at(m_playhead), kPlayheadColor);
  }

}
