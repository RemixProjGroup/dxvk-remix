// The "Performance Overlay and Ray Views" section of the developer menu (documentation/PerformanceTools.md).

#include "imgui.h"
#include "dxvk_imgui.h"
#include "dxvk_context.h"
#include "dxvk_device.h"
#include "dxvk_objects.h"
#include "rtx_render/rtx_imgui.h"

namespace dxvk {

  void ImGUI::showPerformanceTools(const Rc<DxvkContext>& ctx) {
    if (!RemixGui::CollapsingHeader("Performance Overlay and Ray Views", ImGuiTreeNodeFlags_CollapsingHeader)) {
      return;
    }
    ImGui::Indent();
    ImGui::TextWrapped("Shows how fast the game runs, and where the picture is expensive and why.");

    RemixGui::Separator();

    ImGui::Unindent();
  }

}
