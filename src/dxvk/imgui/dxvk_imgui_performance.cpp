// The "Performance Overlay and Ray Views" section of the developer menu (documentation/PerformanceTools.md).

#include <algorithm>

#include "imgui.h"
#include "dxvk_imgui.h"
#include "dxvk_context.h"
#include "dxvk_device.h"
#include "dxvk_objects.h"
#include "rtx_render/rtx_perf_log.h"
#include "rtx_render/rtx_imgui.h"
#include "rtx_render/rtx_options.h"

namespace dxvk {

  void ImGUI::showRayViewLegend() {
    if (RtxRayViews::view() == RayView::Off || hidesInterface()) {
      return;
    }
    // Laid out for 1080p, like the user menu.
    const float outputScale = std::max(1.0f, ImGui::GetMainViewport()->Size.y / 1080.0f);
    const float fontSize = 18.0f * outputScale;
    const float menuWidth = RtxOptions::showUI() == UIType::Advanced ? m_windowWidth : 0.0f;
    m_device->getCommon()->metaRayViews().drawLegend(getUserMenuFont(fontSize), fontSize, m_windowOnRight ? 0.0f : menuWidth,
                                                     m_windowOnRight ? menuWidth : 0.0f);
  }

  void ImGUI::showPerformanceTools(const Rc<DxvkContext>& ctx) {
    if (!RemixGui::CollapsingHeader("Performance Overlay and Ray Views", ImGuiTreeNodeFlags_CollapsingHeader)) {
      return;
    }
    ImGui::Indent();
    ImGui::TextWrapped("Shows how fast the game runs, and where the picture is expensive and why.");

    RemixGui::Separator();
    m_device->getCommon()->metaRayViews().showImguiSettings();

    if (RemixGui::CollapsingHeader("Slow Frames", ImGuiTreeNodeFlags_CollapsingHeader)) {
      ImGui::Indent();
      RemixGui::Checkbox("Explain Slow Frames in the Log", &RtxPerfLog::detailedLoggingObject());
      ImGui::TextWrapped("Writes to the log what each frame that took much longer than the others was spent on: rendering, "
                         "building shaders, waiting, or the game's own work. Every 300 frames it also writes a summary.");
      ImGui::Unindent();
    }

    ImGui::Unindent();
  }

}
