// The "Performance Overlay and Ray Views" section of the developer menu (documentation/PerformanceTools.md).

#include <algorithm>

#include "imgui.h"
#include "dxvk_imgui.h"
#include "dxvk_context.h"
#include "dxvk_device.h"
#include "dxvk_objects.h"
#include "rtx_render/rtx_imgui.h"
#include "rtx_render/rtx_options.h"

namespace dxvk {

  void ImGUI::showPerformanceTools(const Rc<DxvkContext>& ctx) {
    if (!RemixGui::CollapsingHeader("Performance Overlay and Ray Views", ImGuiTreeNodeFlags_CollapsingHeader)) {
      return;
    }
    ImGui::Indent();
    ImGui::TextWrapped("Shows how fast the game runs, and where the picture is expensive and why.");
    RtxPerfOverlay::showImguiSettings();

    RemixGui::Separator();

    ImGui::Unindent();
  }

  void ImGUI::showPerfOverlay() {
    if (!RtxPerfOverlay::enable()) {
      return;
    }
    RtxPerfOverlay& overlay = m_device->getCommon()->metaPerfOverlay();
    if (overlay.onFrame() && !RtxOptions::Automation::disableDisplayMemoryStatistics()) {
      const VideoMemoryUsage usage = getVideoMemoryUsage();
      overlay.setVideoMemory(usage.usedMiB, usage.freeMiB);
    }
    if (hidesInterface()) {
      return;
    }
    // Laid out for 1080p, like the user menu.
    const float outputScale = std::max(1.0f, ImGui::GetMainViewport()->Size.y / 1080.0f);
    const float fontSize = 18.0f * outputScale * RtxPerfOverlay::scale();
    const float menuWidth = RtxOptions::showUI() == UIType::Advanced ? m_windowWidth : 0.0f;
    overlay.draw(getUserMenuFont(fontSize), fontSize, m_windowOnRight ? 0.0f : menuWidth, m_windowOnRight ? menuWidth : 0.0f);
  }

}
