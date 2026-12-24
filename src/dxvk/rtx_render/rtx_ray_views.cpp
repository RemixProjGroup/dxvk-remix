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
#include <ctime>
#include <filesystem>
#include <iterator>

#include "rtx_ray_views.h"
#include "rtx_context.h"
#include "rtx_debug_view.h"
#include "rtx_imgui.h"
#include "rtx_shader_manager.h"
#include "../dxvk_device.h"
#include "../dxvk_scoped_annotation.h"
#include "../imgui/imgui.h"
#include "../../util/util_filesys.h"
#include "../../util/util_string.h"
#include "rtx/pass/common_binding_indices.h"
#include "rtx/pass/ray_views/ray_view_args.h"

#include <rtx_shaders/ray_view_cost.h>
#include <rtx_shaders/ray_view_cutouts.h>
#include <rtx_shaders/ray_view_trees.h>

namespace dxvk {

  namespace {

    // The pipelines are not prewarmed, so nobody waits for them who does not open a view.
    class RayViewShader : public ManagedShader {
    public:
      // The rays read the opacity of the cutouts from the surfaces' textures.
      BINDLESS_ENABLED()

      PUSH_CONSTANTS(RayViewArgs)

      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        RW_TEXTURE2D(RAY_VIEW_BINDING_OUTPUT)
        RW_STRUCTURED_BUFFER(RAY_VIEW_BINDING_STATISTICS)
        STRUCTURED_BUFFER(RAY_VIEW_BINDING_SURFACE_TREES)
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
    static_assert(sizeof(RayViewArgs::colors) >= sizeof(kRayViewCutoutColors));
    static_assert(std::size(kRayViewTreeColors) == size_t(RayTreeKind::Count));
    static_assert(sizeof(RayViewArgs::colors) >= sizeof(kRayViewTreeColors));

    Rc<DxvkShader> viewShader(RayView view) {
      switch (view) {
      case RayView::CutoutStops: return GET_SHADER_VARIANT(VK_SHADER_STAGE_COMPUTE_BIT, RayViewShader, ray_view_cutouts);
      case RayView::TreeKind: return GET_SHADER_VARIANT(VK_SHADER_STAGE_COMPUTE_BIT, RayViewShader, ray_view_trees);
      default: return GET_SHADER_VARIANT(VK_SHADER_STAGE_COMPUTE_BIT, RayViewShader, ray_view_cost);
      }
    }

    ImU32 toImColor(uint32_t color) {
      return color | IM_COL32_A_MASK;
    }

    RemixGui::ComboWithKey<RayView>& viewCombo() {
      static RemixGui::ComboWithKey<RayView> s_combo {
        "Ray View",
        RemixGui::ComboWithKey<RayView>::ComboEntries { {
          { RayView::Off, "Off" },
          { RayView::RayCost, "Ray Cost" },
          { RayView::CutoutStops, "Cutout Stops" },
          { RayView::TreeKind, "Kind of Tree" },
        } }
      };
      return s_combo;
    }

    const char* viewTitle(RayView view) {
      switch (view) {
      case RayView::RayCost: return "Ray cost";
      case RayView::CutoutStops: return "Cutout stops";
      case RayView::TreeKind: return "Kind of tree";
      default: return "";
      }
    }

    // Draws a color scale with a text under each end.
    void drawScale(const uint32_t* colors, size_t count, const char* low, const char* high) {
      const ImVec2 origin = ImGui::GetCursorScreenPos();
      const ImVec2 size(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize());
      const float segment = size.x / float(count - 1);
      ImDrawList* drawList = ImGui::GetWindowDrawList();
      for (size_t i = 0; i + 1 < count; ++i) {
        const ImU32 left = toImColor(colors[i]);
        const ImU32 right = toImColor(colors[i + 1]);
        drawList->AddRectFilledMultiColor(ImVec2(origin.x + segment * float(i), origin.y),
                                          ImVec2(origin.x + segment * float(i + 1), origin.y + size.y), left, right, right, left);
      }
      ImGui::Dummy(size);
      ImGui::TextUnformatted(low);
      ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + size.x - ImGui::CalcTextSize(high).x));
      ImGui::TextUnformatted(high);
    }

    const char* treeKindText(RayTreeKind kind) {
      switch (kind) {
      case RayTreeKind::Merged: return "Merged: several meshes share one tree";
      case RayTreeKind::Own: return "Own: one mesh has a tree for itself";
      case RayTreeKind::Repeated: return "Repeated: one tree is placed several times";
      case RayTreeKind::Moving: return "Moving: skinned, changing or moving meshes";
      default: return "";
      }
    }

    // Draws a color and the text next to it.
    void drawColorEntry(uint32_t color, const char* text) {
      const ImVec2 origin = ImGui::GetCursorScreenPos();
      const float size = ImGui::GetFontSize();
      ImGui::GetWindowDrawList()->AddRectFilled(origin, ImVec2(origin.x + size, origin.y + size), toImColor(color));
      ImGui::Dummy(ImVec2(size, size));
      ImGui::SameLine();
      ImGui::TextUnformatted(text);
    }

    void drawStopsScale(uint32_t color, const char* what) {
      const uint32_t colors[] = { rayViewColorScaled(color, RAY_VIEW_FEWEST_STOPS_BRIGHTNESS), color };
      char most[32];
      std::snprintf(most, sizeof(most), "%u or more", kRayViewFullStops);
      drawScale(colors, std::size(colors), what, most);
    }

  }

  // Says why the picture may be all orange, or what to do about the orange places.
  static void explainMissingMicromaps(bool withAdvice) {
    const SoftOmmSettings settings = RtxOptions::getSoftwareOmmSettings();
    if (!settings.opacityMicromapEnabled) {
      ImGui::TextWrapped("Micromaps are switched off, so all cutouts are orange. Switch on Opacity Micromap under Pathtracing to have them made.");
    } else if (!settings.extensionSupported && !softOmmActive(settings)) {
      ImGui::TextWrapped("This graphics card or its driver has no micromaps of its own, so all cutouts are orange. Remix can make "
                         "its own: switch on Software Micromaps Without the Extension under Pathtracing, Opacity Micromap.");
    } else if (withAdvice) {
      ImGui::TextWrapped("Remix makes the micromaps while you play, so wait a few seconds first. If a mesh stays orange, "
                         "documentation/PerformanceTools.md lists the reasons and what helps.");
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

  void RtxRayViews::uploadSurfaceTrees(RtxContext& ctx) {
    m_device->getCommon()->getSceneManager().getAccelManager().describeSurfaceTrees(m_surfaceTreeData);
    if (m_surfaceTreeData.empty()) {
      m_surfaceTreeData.push_back(0);
    }
    const VkDeviceSize size = m_surfaceTreeData.size() * sizeof(uint32_t);
    if (m_surfaceTrees == nullptr || m_surfaceTrees->info().size < size) {
      DxvkBufferCreateInfo info = {};
      // Some room to grow, because the number of surfaces changes with the view.
      info.size = size + size / 4;
      info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      info.stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
      info.access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
      m_surfaceTrees = m_device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, "Ray View Surface Trees");
    }
    ctx.writeToBuffer(m_surfaceTrees, 0, size, m_surfaceTreeData.data());
  }

  void RtxRayViews::releaseResources() {
    if (m_statistics == nullptr) {
      return;
    }
    m_surfaceTrees = nullptr;
    m_surfaceTreeData = std::vector<uint32_t>();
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
    } else if (current == RayView::CutoutStops) {
      const float perRay = 1.0f / float(std::max(values[RAY_VIEW_CUTOUTS_RAYS], 1u));
      results.stopsWithoutMicromap = float(values[RAY_VIEW_CUTOUTS_STOPS_WITHOUT_MICROMAP]) * perRay;
      results.stops = float(values[RAY_VIEW_CUTOUTS_STOPS_WITH_MICROMAP]) * perRay + results.stopsWithoutMicromap;
      results.raysWithoutMicromap = float(values[RAY_VIEW_CUTOUTS_RAYS_WITHOUT_MICROMAP]) * perRay;
    } else if (current == RayView::TreeKind) {
      // The pixels without a surface come after those of the kinds.
      uint32_t rays = values[RAY_VIEW_TREE_KINDS];
      for (size_t kind = 0; kind < std::size(results.kindShare); ++kind) {
        rays += values[kind];
      }
      for (size_t kind = 0; kind < std::size(results.kindShare); ++kind) {
        results.kindShare[kind] = float(values[kind]) / float(std::max(rays, 1u));
      }
    }
    std::lock_guard<std::mutex> lock(m_resultsMutex);
    m_results = results;
  }

  bool RtxRayViews::dispatch(RtxContext& ctx, const Resources::RaytracingOutput& rtOutput, bool linearOutput) {
    serveBoxRequests();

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
    if (current == RayView::RayCost) {
      args.inverseScaleEnd = 1.0f / (m_fullCycles > 0.0f ? m_fullCycles : kFirstFullCycles);
      std::copy(std::begin(kRayViewHeatColors), std::end(kRayViewHeatColors), &args.colors[0].x);
    } else if (current == RayView::CutoutStops) {
      // The first stop is at the dark end.
      args.inverseScaleEnd = 1.0f / float(kRayViewFullStops - 1);
      std::copy(std::begin(kRayViewCutoutColors), std::end(kRayViewCutoutColors), &args.colors[0].x);
      uploadSurfaceTrees(ctx);
    } else if (current == RayView::TreeKind) {
      std::copy(std::begin(kRayViewTreeColors), std::end(kRayViewTreeColors), &args.colors[0].x);
      uploadSurfaceTrees(ctx);
    }

    ctx.clearBuffer(m_statistics, 0, kStatisticsBytes, 0u);
    ctx.setPushConstantBank(DxvkPushConstantBank::RTX);
    ctx.bindCommonRayTracingResources(rtOutput);
    ctx.bindResourceView(RAY_VIEW_BINDING_OUTPUT, output.view, nullptr);
    ctx.bindResourceBuffer(RAY_VIEW_BINDING_STATISTICS, DxvkBufferSlice(m_statistics));
    ctx.bindResourceBuffer(RAY_VIEW_BINDING_SURFACE_TREES, m_surfaceTrees != nullptr ? DxvkBufferSlice(m_surfaceTrees) : DxvkBufferSlice());
    ctx.bindShader(VK_SHADER_STAGE_COMPUTE_BIT, viewShader(current));
    ctx.pushConstants(0, sizeof(args), &args);
    const VkExtent3D workgroups = util::computeBlockCount(extent, VkExtent3D { 8, 8, 1 });
    ctx.dispatch(workgroups.width, workgroups.height, workgroups.depth);

    const uint32_t slot = frameId % kMaxFramesInFlight;
    ctx.copyBuffer(m_statisticsReadback, slot * kStatisticsBytes, m_statistics, 0, kStatisticsBytes);
    ctx.emitMemoryBarrier(0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    m_slotFrame[slot] = frameId;
    m_slotView[slot] = current;

    // Without the bindings, nothing keeps the buffers alive after the view is switched off.
    ctx.bindResourceBuffer(RAY_VIEW_BINDING_STATISTICS, DxvkBufferSlice());
    ctx.bindResourceBuffer(RAY_VIEW_BINDING_SURFACE_TREES, DxvkBufferSlice());
    return true;
  }

  // Writes the boxes to a new file in the log folder and returns a sentence that says where it is.
  static std::string writeBoxList(const RaySceneBoxes& boxes, const RaySceneCamera& camera) {
    const std::time_t now = std::time(nullptr);
    std::tm local {};
    localtime_s(&local, &now);
    char name[64];
    std::strftime(name, sizeof(name), "remix-ray-boxes-%Y%m%d-%H%M%S.csv", &local);
    const std::filesystem::path path = util::RtxFileSys::path(util::RtxFileSys::Logs) / name;
    const std::string pathText = str::fromws(path.wstring().c_str());

    const std::string csv = raySceneBoxesToCsv(boxes, camera);
    FILE* file = ::_wfopen(path.wstring().c_str(), L"wb");
    const bool isWritten = file != nullptr && std::fwrite(csv.data(), 1, csv.size(), file) == csv.size();
    const bool isClosed = file != nullptr && std::fclose(file) == 0;
    if (!isWritten || !isClosed) {
      Logger::warn(str::format("[RayBoxes] could not write ", pathText));
      return "The file could not be written: " + pathText;
    }
    Logger::info(str::format("[RayBoxes] wrote ", boxes.trees.size(), " boxes and ", boxes.mergedMeshes.size(), " meshes in merged trees to ", pathText));
    return str::format("Wrote ", boxes.trees.size(), " boxes to ", pathText);
  }

  void RtxRayViews::serveBoxRequests() {
    const uint32_t listFrame = boxListFrame();
    const uint32_t currentFrame = m_device->getCurrentFrameId();
    if (m_lastBoxListFrame != listFrame) {
      // A frame from the config file is served as soon as there is a scene.
      // One that is set later has to lie ahead, because dragging the value in the menu passes many frames.
      m_isBoxListPending = listFrame != 0 && (!m_lastBoxListFrame.has_value() || listFrame > currentFrame);
      m_lastBoxListFrame = listFrame;
    }
    const bool isListFrame = m_isBoxListPending && currentFrame >= listFrame;
    const bool wantsList = m_boxListRequested.exchange(false, std::memory_order_relaxed) || isListFrame;
    if (!m_boxCountRequested.exchange(false, std::memory_order_relaxed) && !wantsList) {
      return;
    }
    if (isListFrame) {
      m_isBoxListPending = false;
    }
    RaySceneBoxes boxes;
    RaySceneCamera camera;
    const RaySceneOverlap overlap = m_device->getCommon()->getSceneManager().getAccelManager().measureBoxesOnRays(nullptr, boxes, camera);
    Logger::info(str::format("[RayBoxes] boxes on the way of a camera ray: average ", overlap.average, ", 95 % of rays at most ",
                             overlap.nearlyAll, ", most ", overlap.most, " | camera inside ", overlap.aroundCamera, " of ", overlap.boxes,
                             " boxes, ", overlap.unknownBoxes, " more of unknown size"));
    const std::string listMessage = wantsList ? writeBoxList(boxes, camera) : std::string();
    std::lock_guard<std::mutex> lock(m_resultsMutex);
    m_boxCount = overlap;
    m_boxListMessage = listMessage;
  }

  void RtxRayViews::showBoxCount() {
    ImGui::TextWrapped("Every tree has a box around it, and so has every place where a repeated tree stands. A ray has to look into "
                       "each box on its way, so it is fastest where few boxes lie behind each other.");
    if (ImGui::Button("Count the Boxes")) {
      m_boxCountRequested.store(true, std::memory_order_relaxed);
    }
    ImGui::SameLine();
    if (ImGui::Button("Write the Boxes to a File")) {
      m_boxListRequested.store(true, std::memory_order_relaxed);
    }
    RemixGui::SetTooltipToLastWidgetOnHover("Counts the boxes and writes each one to a table in the log folder: its place and size, its kind, "
                                            "its number of triangles and the hash of its mesh. The game may stop for a moment.");

    std::optional<RaySceneOverlap> count;
    std::string listMessage;
    {
      std::lock_guard<std::mutex> lock(m_resultsMutex);
      count = m_boxCount;
      listMessage = m_boxListMessage;
    }
    if (!listMessage.empty()) {
      ImGui::TextWrapped("%s", listMessage.c_str());
    }
    if (!count.has_value()) {
      return;
    }
    ImGui::TextWrapped("On the way of a ray: %.1f boxes on average, %u or fewer for 95 %% of the rays, and %u at most.",
                       count->average, count->nearlyAll, count->most);
    ImGui::TextWrapped("The camera is inside %u boxes. Every ray has to look into those.", count->aroundCamera);
    for (size_t group = 0; group < RaySceneOverlap::kGroups; ++group) {
      static constexpr const char* kGroupNames[RaySceneOverlap::kGroups] = { "Merged", "Own", "Repeated", "Moving", "Effects" };
      if (count->boxesInGroup[group] != 0) {
        ImGui::Text("%s: %u boxes, %.1f on the way of a ray", kGroupNames[group], count->boxesInGroup[group], count->averageInGroup[group]);
      }
    }
    if (count->unknownBoxes != 0) {
      ImGui::TextWrapped("%u more trees came without the size of their mesh and are not counted. In D3D9 games, Always Calculate "
                         "AABB gives every mesh one.", count->unknownBoxes);
    }

    // The picture as the camera saw it, from no box to the most boxes.
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 cell(width / float(RaySceneOverlap::kColumns), width / float(RaySceneOverlap::kColumns));
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    for (uint32_t ray = 0; ray < RaySceneOverlap::kRays; ++ray) {
      const ImVec2 corner(origin.x + cell.x * float(ray % RaySceneOverlap::kColumns), origin.y + cell.y * float(ray / RaySceneOverlap::kColumns));
      const float amount = float(count->boxesOfRay[ray]) / float(std::max(count->most, 1u));
      drawList->AddRectFilled(corner, ImVec2(corner.x + cell.x, corner.y + cell.y), toImColor(rayViewHeatColor(amount)));
    }
    ImGui::Dummy(ImVec2(width, cell.y * float(RaySceneOverlap::kRows)));
    char mostText[32];
    std::snprintf(mostText, sizeof(mostText), "%u boxes", count->most);
    drawScale(kRayViewHeatColors, std::size(kRayViewHeatColors), "0 boxes", mostText);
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
      drawScale(kRayViewHeatColors, std::size(kRayViewHeatColors), "Cheap", fullText);
      ImGui::TextWrapped("The brighter a place, the longer the graphics card works to find what the ray hits there.");
      if (measured) {
        ImGui::Text("Average: %.0f cycles for each ray", current.averageCycles);
      }
      if (withAdvice) {
        ImGui::TextWrapped("Leaves, fences, hair and smoke are often the bright places. Cycles only compare on the same graphics card.");
      }
    } else if (shown == RayView::CutoutStops) {
      drawStopsScale(kRayViewCutoutColors[0], "Stops at cutouts with a micromap: 1");
      drawStopsScale(kRayViewCutoutColors[1], "Stops at cutouts without a micromap: 1");
      ImGui::TextWrapped("A ray has to stop at a cutout, such as leaves or a fence, to look for a hole in its texture. "
                         "Every stop costs time. A micromap stores where the holes are, so most rays pass without a stop.");
      if (measured) {
        ImGui::Text("Average: %.2f stops for each ray, %.2f of them without a micromap", current.stops, current.stopsWithoutMicromap);
        ImGui::Text("%.1f %% of the picture stops at a cutout without a micromap", current.raysWithoutMicromap * 100.0f);
      }
      explainMissingMicromaps(withAdvice);
    } else if (shown == RayView::TreeKind) {
      for (size_t kind = 0; kind < size_t(RayTreeKind::Count); ++kind) {
        drawColorEntry(kRayViewTreeColors[kind], treeKindText(RayTreeKind(kind)));
        if (measured) {
          ImGui::SameLine(0.0f, 0.0f);
          ImGui::Text(", %.0f %% of the picture", current.kindShare[kind] * 100.0f);
        }
      }
      ImGui::TextWrapped("Rays find a mesh through a search tree. The color shows how the tree of each mesh is made, and a "
                         "different shade is a different tree.");
      if (withAdvice) {
        ImGui::TextWrapped("The trees of moving meshes are updated in every frame, and rays often need longer in them. If something "
                           "that stands still has that color, the game or a mod sends its vertices again all the time.");
      }
    }
  }

  void RtxRayViews::showImguiSettings() {
    viewCombo().getKey(&viewObject());
    const RayView shown = view();
    if (shown == RayView::Off) {
      ImGui::TextWrapped("A ray view replaces the picture with colors that show where rays are expensive and why. It costs "
                         "frame rate while it is on, and nothing while it is off.");
    } else {
      if (shown != RayView::TreeKind) {
        RemixGui::Checkbox("Follow the Rays for One Bounce", &bounceObject());
      }
      explain(shown, true);
      if (m_device->getCommon()->metaDebugView().isActive()) {
        ImGui::TextWrapped("The Debug View is on and covers this view. Switch it off to see this one.");
      }
    }

    if (RemixGui::CollapsingHeader("Boxes on the Way of a Ray", ImGuiTreeNodeFlags_CollapsingHeader)) {
      ImGui::Indent();
      showBoxCount();
      RemixGui::DragInt("Write the File at Frame", &boxListFrameObject(), 1.0f, 0, 1000000);
      RemixGui::SetTooltipToLastWidgetOnHover("For test runs without anybody at the menu: writes the file once, in this frame of the session. 0 = never.");
      ImGui::Unindent();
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
