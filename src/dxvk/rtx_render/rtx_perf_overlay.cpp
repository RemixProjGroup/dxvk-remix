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
#include <cstdio>
#include <iterator>

#include "rtx_perf_overlay.h"
#include "rtx_imgui.h"
#include "rtx_option_layer.h"
#include "../dxvk_device.h"
#include "../imgui/dxvk_imgui.h"
#include "../imgui/imgui.h"

namespace dxvk {

  namespace {
    constexpr double kNumbersSeconds = 0.5;
    constexpr size_t kGraphColumns = 200;
    constexpr size_t kShownPasses = 7;
    // The width of the overlay and the height of its graph, in font sizes.
    constexpr float kWidthInFonts = 21.0f;
    constexpr float kGraphHeightInFonts = 3.5f;

    constexpr ImU32 kFrameColor = IM_COL32(110, 200, 120, 255);
    constexpr ImU32 kSlowestColor = IM_COL32(255, 150, 50, 255);
    constexpr ImU32 kGraphBackground = IM_COL32(255, 255, 255, 20);
    constexpr ImU32 kGraphText = IM_COL32(255, 255, 255, 150);

    // Returns the top of the graph: the first round number above the slowest frame, so the graph rarely changes its scale.
    float graphTopMs(float slowestMs) {
      constexpr float kTops[] = { 10.0f, 20.0f, 35.0f, 50.0f, 75.0f, 100.0f, 150.0f, 250.0f, 500.0f, 1000.0f, 2500.0f };
      for (float top : kTops) {
        if (slowestMs <= top) {
          return top;
        }
      }
      return slowestMs;
    }

    RemixGui::ComboWithKey<PerfOverlayCorner>& cornerCombo() {
      static RemixGui::ComboWithKey<PerfOverlayCorner> s_combo {
        "Corner",
        RemixGui::ComboWithKey<PerfOverlayCorner>::ComboEntries { {
          { PerfOverlayCorner::TopLeft, "Top Left" },
          { PerfOverlayCorner::TopRight, "Top Right" },
          { PerfOverlayCorner::BottomLeft, "Bottom Left" },
          { PerfOverlayCorner::BottomRight, "Bottom Right" },
        } }
      };
      return s_combo;
    }
  }

  RtxPerfOverlay::RtxPerfOverlay(DxvkDevice* device)
    : CommonDeviceObject(device) {
  }

  void RtxPerfOverlay::processHotkeys() {
    if (ImGUI::checkHotkeyState(hotkey())) {
      RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::User);
      enable.setDeferred(!enable());
    }
  }

  void RtxPerfOverlay::showImguiSettings() {
    RemixGui::Checkbox("Show Performance Overlay", &enableObject());
    if (hotkey().empty()) {
      ImGui::TextWrapped("No key shows or hides it yet. Type one below, for example ALT,F.");
    } else {
      ImGui::TextWrapped("%s shows or hides it at any time.", buildKeyBindDescriptorStringForDisplay(hotkey()).c_str());
    }
    ImGui::BeginDisabled(!enable());
    RemixGui::Checkbox("Also List the Most Expensive Passes", &showPassesObject());
    cornerCombo().getKey(&cornerObject());
    RemixGui::SliderFloat("Size##perfOverlay", &scaleObject(), 0.5f, 3.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::EndDisabled();
    RemixGui::InputKeyBind("Overlay Key", &hotkeyObject());
  }

  void RtxPerfOverlay::restart(std::chrono::steady_clock::time_point now) {
    m_numbersStart = now;
    m_numbersFrames = 0;
    m_gpuIdleStart = m_device->getStatCounters().getCtr(DxvkStatCounter::GpuIdleTicks);
    m_numbers = Numbers();
    m_history.clear();
    m_generatedFrames.store(0, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(m_passMutex);
    m_passTimes.clear();
  }

  bool RtxPerfOverlay::onFrame() {
    // The render thread raises the frame ID at a time of its own, so the ID only shows a longer pause.
    // Neighbouring frames can see the same ID or skip one, and a present that failed skips another.
    constexpr uint32_t kMaxFrameIdStep = 3;
    const uint32_t frameId = m_device->getCurrentFrameId();
    const auto now = std::chrono::steady_clock::now();
    const bool wasOff = m_lastFrameId == UINT32_MAX || frameId - m_lastFrameId > kMaxFrameIdStep;
    m_lastFrameId = frameId;
    if (wasOff) {
      m_lastFrame = now;
      restart(now);
      return true;
    }

    m_history.add(std::chrono::duration<float, std::milli>(now - m_lastFrame).count());
    m_lastFrame = now;
    m_numbersFrames++;

    const double seconds = std::chrono::duration<double>(now - m_numbersStart).count();
    if (seconds < kNumbersSeconds) {
      return false;
    }

    const uint64_t gpuIdle = m_device->getStatCounters().getCtr(DxvkStatCounter::GpuIdleTicks); // In microseconds.
    const double idleShare = std::min(double(gpuIdle - m_gpuIdleStart) * 1e-6 / seconds, 1.0);
    // The frames are only generated while the swap chain presents them, which takes a moment after switching it on.
    const bool generates = m_device->getCommon()->metaFrameGenerationStatus().update().state == FrameGenerationStatus::State::Active;
    const uint32_t generated = m_generatedFrames.exchange(0, std::memory_order_relaxed) * (generates ? 1 : 0);
    m_numbers.renderedFps = float(m_numbersFrames / seconds);
    m_numbers.shownFps = generated ? float((m_numbersFrames + generated) / seconds) : 0.0f;
    m_numbers.frameMs = float(seconds * 1000.0 / m_numbersFrames);
    m_numbers.gpuBusy = float(1.0 - idleShare);
    m_numbers.gpuMs = m_numbers.frameMs * m_numbers.gpuBusy;
    m_numbersStart = now;
    m_numbersFrames = 0;
    m_gpuIdleStart = gpuIdle;
    return true;
  }

  void RtxPerfOverlay::setVideoMemory(float usedMiB, float freeMiB) {
    m_numbers.usedGiB = usedMiB / 1024.0f;
    m_numbers.freeGiB = freeMiB / 1024.0f;
  }

  void RtxPerfOverlay::onGpuSample(const char* const* labels, const double* ms, uint32_t count) {
    std::lock_guard<std::mutex> lock(m_passMutex);
    m_passTimes.add(labels, ms, count);
  }

  void RtxPerfOverlay::onFramesGenerated(uint32_t count) {
    m_generatedFrames.fetch_add(count, std::memory_order_relaxed);
  }

  void RtxPerfOverlay::draw(ImFont* font, float fontSize, float leftInset, float rightInset) const {
    if (font != nullptr) {
      ImGui::PushFont(font);
    }
    const float fontScale = fontSize / ImGui::GetFontSize();
    const float margin = fontSize * 0.6f;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const PerfOverlayCorner place = corner();
    const bool right = place == PerfOverlayCorner::TopRight || place == PerfOverlayCorner::BottomRight;
    const bool bottom = place == PerfOverlayCorner::BottomLeft || place == PerfOverlayCorner::BottomRight;
    const ImVec2 position(viewport->Pos.x + (right ? viewport->Size.x - rightInset - margin : leftInset + margin),
                          viewport->Pos.y + (bottom ? viewport->Size.y - margin : margin));
    ImGui::SetNextWindowPos(position, ImGuiCond_Always, ImVec2(right ? 1.0f : 0.0f, bottom ? 1.0f : 0.0f));
    ImGui::SetNextWindowSize(ImVec2(fontSize * kWidthInFonts, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.7f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(margin, margin));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(fontSize * 0.5f, fontSize * 0.2f));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##perfOverlay", nullptr, kFlags)) {
      ImGui::SetWindowFontScale(fontScale);
      if (m_numbers.frameMs <= 0.0f) {
        ImGui::TextUnformatted("Measuring...");
      } else if (m_numbers.shownFps > 0.0f) {
        ImGui::Text("%.0f frames per second rendered", m_numbers.renderedFps);
        ImGui::Text("%.0f shown, with the generated frames", m_numbers.shownFps);
      } else {
        ImGui::Text("%.0f frames per second", m_numbers.renderedFps);
      }
      ImGui::Text("%.1f ms per frame", m_numbers.frameMs);
      drawGraph();
      ImGui::PushStyleColor(ImGuiCol_Text, kSlowestColor);
      ImGui::Text("Slowest in 10 seconds: %.1f ms", m_history.slowestMs());
      ImGui::PopStyleColor();
      ImGui::Text("Graphics card: %.1f ms, %.0f%% busy", m_numbers.gpuMs, m_numbers.gpuBusy * 100.0f);
      if (m_numbers.usedGiB + m_numbers.freeGiB > 0.0f) {
        ImGui::Text("Video memory: %.1f GB used, %.1f GB free", m_numbers.usedGiB, m_numbers.freeGiB);
      }
      if (showPasses()) {
        drawPasses();
      }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    if (font != nullptr) {
      ImGui::PopFont();
    }
  }

  void RtxPerfOverlay::drawGraph() const {
    const std::vector<float> columns = m_history.columns(kGraphColumns);
    const float slowestMs = m_history.slowestMs();
    const float topMs = graphTopMs(slowestMs);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * kGraphHeightInFonts);
    const float columnWidth = size.x / float(columns.size());
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), kGraphBackground);
    for (size_t i = 0; i < columns.size(); ++i) {
      if (columns[i] <= 0.0f) {
        continue;
      }
      const float left = origin.x + columnWidth * float(i);
      const float top = origin.y + size.y * (1.0f - columns[i] / topMs);
      drawList->AddRectFilled(ImVec2(left, top), ImVec2(left + columnWidth, origin.y + size.y),
                              columns[i] == slowestMs ? kSlowestColor : kFrameColor);
    }
    char topText[16];
    std::snprintf(topText, sizeof(topText), "%.0f ms", topMs);
    drawList->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.8f, ImVec2(origin.x + 2.0f, origin.y), kGraphText, topText);
    ImGui::Dummy(size);
  }

  void RtxPerfOverlay::drawPasses() const {
    std::vector<PerfOverlayPassTimes::Pass> passes;
    float restMs = 0.0f;
    {
      std::lock_guard<std::mutex> lock(m_passMutex);
      passes = m_passTimes.mostExpensive(kShownPasses, restMs);
    }
    ImGui::Dummy(ImVec2(0.0f, ImGui::GetFontSize() * 0.2f));
    if (!m_device->adapter()->deviceProperties().limits.timestampComputeAndGraphics) {
      ImGui::TextWrapped("This graphics card cannot time the parts of a frame.");
      return;
    }
    if (passes.empty()) {
      ImGui::TextUnformatted("Waiting for the first measured frame");
      return;
    }
    ImGui::TextUnformatted("Most expensive on the graphics card:");
    const auto showLine = [](const char* name, float ms) {
      ImGui::TextUnformatted(name);
      ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetFontSize() * 5.0f);
      ImGui::Text("%5.1f ms", ms);
    };
    for (const PerfOverlayPassTimes::Pass& pass : passes) {
      showLine(pass.name.c_str(), pass.ms);
    }
    if (restMs > 0.0f) {
      showLine("Everything else", restMs);
    }
  }

}
