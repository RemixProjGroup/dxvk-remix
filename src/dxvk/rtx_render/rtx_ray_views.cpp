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

#include "rtx_ray_views.h"
#include "rtx_context.h"
#include "rtx_debug_view.h"
#include "rtx_imgui.h"
#include "rtx_shader_manager.h"
#include "../dxvk_device.h"
#include "../dxvk_scoped_annotation.h"
#include "../imgui/imgui.h"
#include "rtx/pass/common_binding_indices.h"
#include "rtx/pass/ray_views/ray_view_args.h"

#include <rtx_shaders/ray_view_cost.h>

namespace dxvk {

  namespace {

    // The pipelines are not prewarmed, so nobody waits for them who does not open a view.
    class RayViewShader : public ManagedShader {
      SHADER_SOURCE(RayViewShader, VK_SHADER_STAGE_COMPUTE_BIT, ray_view_cost)

      // The rays read the opacity of the cutouts from the surfaces' textures.
      BINDLESS_ENABLED()

      PUSH_CONSTANTS(RayViewArgs)

      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        RW_TEXTURE2D(RAY_VIEW_BINDING_OUTPUT)
        RW_STRUCTURED_BUFFER(RAY_VIEW_BINDING_STATISTICS)
      END_PARAMETER()
    };

    constexpr VkDeviceSize kStatisticsBytes = RAY_VIEW_STATISTICS_SLOTS * sizeof(uint32_t);
    // The end of the heat scale until the first statistics arrive.
    constexpr float kFirstFullCycles = 20000.0f;
    // The share of the rays that the heat scale covers. The rest is as bright as its end.
    constexpr double kScaleShare = 0.98;
    // The width of the legend, in font sizes.
    constexpr float kLegendWidthInFonts = 34.0f;

    static_assert(std::size(kRayViewHeatColors) == RAY_VIEW_HEAT_COLORS);
    static_assert(sizeof(RayViewArgs::colors) >= sizeof(kRayViewHeatColors));

    ImU32 toImColor(uint32_t color) {
      return color | IM_COL32_A_MASK;
    }

    RemixGui::ComboWithKey<RayView>& viewCombo() {
      static RemixGui::ComboWithKey<RayView> s_combo {
        "Ray View",
        RemixGui::ComboWithKey<RayView>::ComboEntries { {
          { RayView::Off, "Off" },
          { RayView::RayCost, "Ray Cost" },
        } }
      };
      return s_combo;
    }

    const char* viewTitle(RayView view) {
      switch (view) {
      case RayView::RayCost: return "Ray cost";
      default: return "";
      }
    }

    void drawHeatBar(const char* cheap, const char* expensive) {
      const ImVec2 origin = ImGui::GetCursorScreenPos();
      const ImVec2 size(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize());
      const float segment = size.x / float(RAY_VIEW_HEAT_COLORS - 1);
      ImDrawList* drawList = ImGui::GetWindowDrawList();
      for (uint32_t i = 0; i + 1 < RAY_VIEW_HEAT_COLORS; ++i) {
        const ImU32 left = toImColor(kRayViewHeatColors[i]);
        const ImU32 right = toImColor(kRayViewHeatColors[i + 1]);
        drawList->AddRectFilledMultiColor(ImVec2(origin.x + segment * float(i), origin.y),
                                          ImVec2(origin.x + segment * float(i + 1), origin.y + size.y), left, right, right, left);
      }
      ImGui::Dummy(size);
      ImGui::TextUnformatted(cheap);
      ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + size.x - ImGui::CalcTextSize(expensive).x));
      ImGui::TextUnformatted(expensive);
    }

  }

  RtxRayViews::RtxRayViews(DxvkDevice* device)
    : CommonDeviceObject(device) {
  }

  bool RtxRayViews::isSupported(RayView wanted) const {
    return wanted != RayView::RayCost || m_device->features().khrShaderClock.shaderSubgroupClock;
  }

  void RtxRayViews::createResources() {
    if (m_statistics != nullptr) {
      return;
    }
    DxvkBufferCreateInfo info = {};
    info.size = kStatisticsBytes;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    info.access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    m_statistics = m_device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, "Ray View Statistics");

    info.size = kStatisticsBytes * kMaxFramesInFlight;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT;
    info.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;
    m_statisticsReadback = m_device->createBuffer(info, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                                  DxvkMemoryStats::Category::RTXBuffer, "Ray View Statistics Readback");
    std::fill(std::begin(m_slotView), std::end(m_slotView), RayView::Off);
  }

  void RtxRayViews::releaseResources() {
    if (m_statistics == nullptr) {
      return;
    }
    m_statistics = nullptr;
    m_statisticsReadback = nullptr;
    m_fullCycles = 0.0f;
    std::lock_guard<std::mutex> lock(m_resultsMutex);
    m_results = Results();
  }

  void RtxRayViews::readStatistics(uint32_t frameId, RayView current) {
    const uint32_t slot = frameId % kMaxFramesInFlight;
    if (m_slotView[slot] != current || m_slotFrame[slot] + kMaxFramesInFlight != frameId) {
      return;
    }
    const uint32_t* values = static_cast<const uint32_t*>(m_statisticsReadback->mapPtr(slot * kStatisticsBytes));
    Results results;
    results.view = current;
    if (current == RayView::RayCost) {
      const RayCostHistogram histogram(values, RAY_VIEW_STATISTICS_SLOTS, RAY_VIEW_COST_BUCKETS_PER_OCTAVE);
      m_fullCycles = rayCostScaleEnd(m_fullCycles, histogram.percentile(kScaleShare));
      results.averageCycles = histogram.average();
      results.fullCycles = m_fullCycles;
    }
    std::lock_guard<std::mutex> lock(m_resultsMutex);
    m_results = results;
  }

  bool RtxRayViews::dispatch(RtxContext& ctx, const Resources::RaytracingOutput& rtOutput, bool linearOutput) {
    const RayView current = view();
    if (current == RayView::Off || !isSupported(current)) {
      releaseResources();
      return false;
    }

    ScopedGpuProfileZone(&ctx, "Ray View");
    createResources();
    const uint32_t frameId = m_device->getCurrentFrameId();
    readStatistics(frameId, current);

    const Resources::Resource& output = rtOutput.m_finalOutput.resource(Resources::AccessType::ReadWrite);
    const VkExtent3D extent = output.view->imageInfo().extent;

    RayViewArgs args = {};
    args.outputSize = uvec2 { extent.width, extent.height };
    args.flags = (bounce() ? RAY_VIEW_FLAG_BOUNCE : 0u) | (linearOutput ? RAY_VIEW_FLAG_LINEAR_OUTPUT : 0u);
    args.inverseFullCost = 1.0f / (m_fullCycles > 0.0f ? m_fullCycles : kFirstFullCycles);
    std::copy(std::begin(kRayViewHeatColors), std::end(kRayViewHeatColors), &args.colors[0].x);

    ctx.clearBuffer(m_statistics, 0, kStatisticsBytes, 0u);
    ctx.setPushConstantBank(DxvkPushConstantBank::RTX);
    ctx.bindCommonRayTracingResources(rtOutput);
    ctx.bindResourceView(RAY_VIEW_BINDING_OUTPUT, output.view, nullptr);
    ctx.bindResourceBuffer(RAY_VIEW_BINDING_STATISTICS, DxvkBufferSlice(m_statistics));
    ctx.bindShader(VK_SHADER_STAGE_COMPUTE_BIT, RayViewShader::getShader());
    ctx.pushConstants(0, sizeof(args), &args);
    const VkExtent3D workgroups = util::computeBlockCount(extent, VkExtent3D { 8, 8, 1 });
    ctx.dispatch(workgroups.width, workgroups.height, workgroups.depth);

    const uint32_t slot = frameId % kMaxFramesInFlight;
    ctx.copyBuffer(m_statisticsReadback, slot * kStatisticsBytes, m_statistics, 0, kStatisticsBytes);
    ctx.emitMemoryBarrier(0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    m_slotFrame[slot] = frameId;
    m_slotView[slot] = current;
    return true;
  }

  RtxRayViews::Results RtxRayViews::results() {
    std::lock_guard<std::mutex> lock(m_resultsMutex);
    return m_results;
  }

  void RtxRayViews::explain(RayView shown, bool withAdvice) {
    if (!isSupported(shown)) {
      ImGui::TextWrapped("This graphics card or its driver cannot time single rays, so this view stays empty. The other views work.");
      return;
    }
    const Results current = results();
    const bool measured = current.view == shown;
    if (shown == RayView::RayCost) {
      char fullText[64] = "Expensive";
      if (measured && current.fullCycles > 0.0f) {
        std::snprintf(fullText, sizeof(fullText), "Expensive: %.0f cycles or more", current.fullCycles);
      }
      drawHeatBar("Cheap", fullText);
      ImGui::TextWrapped("The brighter a place, the longer the graphics card works to find what the ray hits there.");
      if (measured) {
        ImGui::Text("Average: %.0f cycles for each ray", current.averageCycles);
      }
      if (withAdvice) {
        ImGui::TextWrapped("Leaves, fences, hair and smoke are often the bright places. Cycles only compare on the same graphics card.");
      }
    }
  }

  void RtxRayViews::showImguiSettings() {
    viewCombo().getKey(&viewObject());
    const RayView shown = view();
    if (shown == RayView::Off) {
      ImGui::TextWrapped("A ray view replaces the picture with colors that show where rays are expensive and why. It costs "
                         "frame rate while it is on, and nothing while it is off.");
      return;
    }
    RemixGui::Checkbox("Follow the Rays for One Bounce", &bounceObject());
    explain(shown, true);
    if (m_device->getCommon()->metaDebugView().isActive()) {
      ImGui::TextWrapped("The Debug View is on and covers this view. Switch it off to see this one.");
    }
  }

  void RtxRayViews::drawLegend(ImFont* font, float fontSize, float leftInset, float rightInset) {
    const RayView shown = view();
    if (shown == RayView::Off) {
      return;
    }
    if (font != nullptr) {
      ImGui::PushFont(font);
    }
    const float fontScale = fontSize / ImGui::GetFontSize();
    const float margin = fontSize * 0.6f;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 position(viewport->Pos.x + (leftInset + viewport->Size.x - rightInset) * 0.5f, viewport->Pos.y + viewport->Size.y - margin);
    ImGui::SetNextWindowPos(position, ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowSize(ImVec2(fontSize * kLegendWidthInFonts, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(margin, margin));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(fontSize * 0.5f, fontSize * 0.2f));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##rayViewLegend", nullptr, kFlags)) {
      ImGui::SetWindowFontScale(fontScale);
      ImGui::TextUnformatted(viewTitle(shown));
      explain(shown, false);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    if (font != nullptr) {
      ImGui::PopFont();
    }
  }

}
