// The Zones section of the developer menu and the zone outlines drawn over the picture (documentation/RemixZones.md,
// "Checking zones in the game").

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

#include "imgui.h"
#include "dxvk_imgui.h"
#include "dxvk_device.h"
#include "dxvk_context.h"
#include "dxvk_objects.h"
#include "rtx_render/rtx_camera.h"
#include "rtx_render/rtx_imgui.h"
#include "rtx_render/rtx_scene_manager.h"
#include "rtx_render/rtx_zone_manager.h"

#include "numos/renderer.h"

#include "../../util/util_matrix.h"
#include "../../util/util_string.h"

namespace dxvk {
  namespace {

    constexpr ImU32 kColorInactive = IM_COL32(150, 150, 150, 160);
    constexpr ImU32 kColorNoFog = IM_COL32(235, 235, 235, 220);

    ImU32 zoneColor(const ZoneManager::Entry& entry) {
      if (!entry.active) {
        return kColorInactive;
      }
      if (!entry.zone.fog.enabled) {
        return kColorNoFog;
      }
      switch (entry.zone.fog.mode) {
      case ZoneFogMode::Add: return IM_COL32(90, 170, 255, 230);
      case ZoneFogMode::Remove: return IM_COL32(255, 160, 60, 230);
      case ZoneFogMode::Replace: return IM_COL32(90, 220, 120, 230);
      }
      return kColorNoFog;
    }

    const char* fogModeName(const Zone& zone) {
      if (!zone.fog.enabled) {
        return "No fog";
      }
      switch (zone.fog.mode) {
      case ZoneFogMode::Add: return "Adds fog";
      case ZoneFogMode::Remove: return "Keeps fog out";
      case ZoneFogMode::Replace: return "Replaces the fog";
      }
      return "";
    }

    // Draws render-space lines on the screen, cut where they pass behind the camera.
    class OutlinePainter {
    public:
      OutlinePainter(ImDrawList* drawList, const Matrix4d& worldToProjection, const ImVec2& origin, const ImVec2& size)
        : m_drawList(drawList), m_worldToProjection(worldToProjection), m_origin(origin), m_size(size) { }

      void line(const Vector3d& a, const Vector3d& b, ImU32 color, float thickness) {
        Vector4d ca = m_worldToProjection * Vector4d(a.x, a.y, a.z, 1.0);
        Vector4d cb = m_worldToProjection * Vector4d(b.x, b.y, b.z, 1.0);

        // Clips against a plane just in front of the camera, in clip space, so a line through the camera keeps the
        // part in front of it.
        constexpr double kNearW = 1e-4;
        if (ca.w < kNearW && cb.w < kNearW) {
          return;
        }
        if (ca.w < kNearW || cb.w < kNearW) {
          const double t = (kNearW - ca.w) / (cb.w - ca.w);
          const Vector4d cut = ca + (cb - ca) * t;
          if (ca.w < kNearW) {
            ca = cut;
          } else {
            cb = cut;
          }
        }
        m_drawList->AddLine(toScreen(ca), toScreen(cb), color, thickness);
      }

      bool point(const Vector3d& p, ImVec2& out) const {
        const Vector4d c = m_worldToProjection * Vector4d(p.x, p.y, p.z, 1.0);
        if (c.w < 1e-4) {
          return false;
        }
        out = toScreen(c);
        return true;
      }

    private:
      ImVec2 toScreen(const Vector4d& clip) const {
        const double x = clip.x / clip.w;
        const double y = clip.y / clip.w;
        return ImVec2(m_origin.x + float((x * 0.5 + 0.5) * m_size.x), m_origin.y + float((0.5 - y * 0.5) * m_size.y));
      }

      ImDrawList* m_drawList;
      Matrix4d m_worldToProjection;
      ImVec2 m_origin;
      ImVec2 m_size;
    };

    // Draws the zone's shape scaled by `scale` around its centre: a box's 12 edges, or an ellipsoid's three rings.
    void drawShape(OutlinePainter& painter, const ZoneManager::Entry& entry, double scale, ImU32 color, float thickness) {
      const Zone& zone = entry.zone;
      const Vector3d& c = entry.renderCenter;
      const Vector3d a = zone.halfAxes[0] * scale;
      const Vector3d b = zone.halfAxes[1] * scale;
      const Vector3d d = zone.halfAxes[2] * scale;
      if (zone.shape == ZoneShape::Box) {
        std::array<Vector3d, 8> corners;
        for (int i = 0; i < 8; ++i) {
          corners[i] = c + a * ((i & 1) ? 1.0 : -1.0) + b * ((i & 2) ? 1.0 : -1.0) + d * ((i & 4) ? 1.0 : -1.0);
        }
        for (int i = 0; i < 8; ++i) {
          for (int bit = 1; bit < 8; bit <<= 1) {
            if ((i & bit) == 0) {
              painter.line(corners[i], corners[i | bit], color, thickness);
            }
          }
        }
        return;
      }
      constexpr int kSegments = 48;
      const Vector3d rings[3][2] = { { a, b }, { b, d }, { d, a } };
      for (const auto& ring : rings) {
        Vector3d previous = c + ring[0];
        for (int s = 1; s <= kSegments; ++s) {
          const double angle = 2.0 * 3.14159265358979323846 * double(s) / double(kSegments);
          const Vector3d next = c + ring[0] * std::cos(angle) + ring[1] * std::sin(angle);
          painter.line(previous, next, color, thickness);
          previous = next;
        }
      }
    }

  }  // namespace

  void ImGUI::showZoneOutlines(const Rc<DxvkContext>& ctx) {
    if (!ZoneManager::showOutlines()) {
      return;
    }
    SceneManager& scene = ctx->getCommonObjects()->getSceneManager();
    const ZoneManager& zoneManager = scene.getZoneManager();
    if (zoneManager.entries().empty()) {
      return;
    }
    const RtCamera& camera = scene.getCamera();
    const Matrix4d worldToProjection = camera.getViewToProjection(/*freecam=*/true) * camera.getWorldToView(/*freecam=*/true);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    OutlinePainter painter(ImGui::GetBackgroundDrawList(), worldToProjection, viewport->Pos, viewport->Size);

    for (const ZoneManager::Entry& entry : zoneManager.entries()) {
      const ImU32 color = zoneColor(entry);
      drawShape(painter, entry, 1.0, color, 2.0f);
      // The inner outline: where the soft edge ends and the zone is at full strength.
      const double inner = 1.0 - std::clamp(double(entry.zone.edgeFade), 0.0, 1.0);
      if (inner > 0.02 && inner < 0.98) {
        drawShape(painter, entry, inner, (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 110), 1.0f);
      }
      ImVec2 label;
      if (painter.point(entry.renderCenter, label)) {
        ImGui::GetBackgroundDrawList()->AddText(label, color, entry.zone.name.c_str());
      }
    }
  }

  void ImGUI::showZonesSection(const Rc<DxvkContext>& ctx) {
    ZoneManager& zoneManager = ctx->getCommonObjects()->getSceneManager().getZoneManager();

    RemixGui::Checkbox("Use Zones", &ZoneManager::enableObject());
    RemixGui::Checkbox("Show Zone Outlines", &ZoneManager::showOutlinesObject());

    const auto& entries = zoneManager.entries();
    if (entries.empty()) {
      ImGui::TextWrapped("The loaded mods have no zones. A mod adds them under /RootNode/zones in its USD file.");
      return;
    }

    if (zoneManager.m_hasWorldId) {
      ImGui::TextWrapped("The game shows the world \"%s\".", zoneManager.m_worldId.c_str());
    } else {
      ImGui::TextWrapped("The game has not said which world it shows (__world.id), so zones tied to a world do not count.");
    }

    const ZoneManager::FogStats& fog = zoneManager.m_fogStats;
    if (ZoneManager::enable()) {
      ImGui::TextWrapped("Fog: %u zone(s) with fog, %u in view, %u used this frame.", fog.offered, fog.inView, fog.used);
      if (fog.blocksOverCap != 0) {
        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f),
                           "In %u places on screen more than %u zones with fog overlap. There only the %u with the highest priority count.",
                           fog.blocksOverCap, numos::kFogVolumeBlockCap, numos::kFogVolumeBlockCap);
      }
    } else {
      ImGui::TextWrapped("Zones are off, so none of them counts.");
    }

    constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit |
                                            ImGuiTableFlags_ScrollY;
    const float height = std::min(ImGui::GetTextLineHeightWithSpacing() * (float(entries.size()) + 1.5f), 400.0f);
    if (!ImGui::BeginTable("##zones", 7, kTableFlags, ImVec2(0.0f, height))) {
      return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("On");
    ImGui::TableSetupColumn("Zone");
    ImGui::TableSetupColumn("Mod");
    ImGui::TableSetupColumn("Priority");
    ImGui::TableSetupColumn("Fog");
    ImGui::TableSetupColumn("Now");
    ImGui::TableSetupColumn("Camera inside");
    ImGui::TableHeadersRow();

    for (size_t i = 0; i < entries.size(); ++i) {
      const ZoneManager::Entry& entry = entries[i];
      const Zone& zone = entry.zone;
      const std::string key = ZoneManager::switchKey(zone);
      ImGui::TableNextRow();

      ImGui::TableNextColumn();
      bool on = zoneManager.m_switchedOff.count(key) == 0;
      if (ImGui::Checkbox(str::format("##zoneOn", i).c_str(), &on)) {
        if (on) {
          zoneManager.m_switchedOff.erase(key);
        } else {
          zoneManager.m_switchedOff.insert(key);
        }
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Turns this zone off for this session only, to compare the place with and without it.");
      }

      ImGui::TableNextColumn();
      ImGui::TextUnformatted(zone.name.c_str());
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", zone.primPath.c_str());
      }
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(zone.source.c_str());
      ImGui::TableNextColumn();
      ImGui::Text("%d", zone.priority);
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(fogModeName(zone));

      ImGui::TableNextColumn();
      if (entry.active) {
        ImGui::TextUnformatted("Counts");
      } else if (!ZoneManager::enable()) {
        ImGui::TextUnformatted("Zones are off");
      } else if (!on) {
        ImGui::TextUnformatted("Turned off here");
      } else if (!zone.enabled) {
        ImGui::TextUnformatted("Off in the mod");
      } else {
        ImGui::Text("Only in world \"%s\"", zone.world.c_str());
      }

      ImGui::TableNextColumn();
      if (entry.active) {
        ImGui::Text("%.2f", entry.cameraWeight);
      } else {
        ImGui::TextUnformatted("-");
      }
    }
    ImGui::EndTable();
  }

}  // namespace dxvk
