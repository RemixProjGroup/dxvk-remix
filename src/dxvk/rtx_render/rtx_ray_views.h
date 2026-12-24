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
#pragma once

#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "rtx_common_object.h"
#include "rtx_option.h"
#include "rtx_resources.h"
#include "rtx_utils.h"
#include "rtx_ray_scene_boxes.h"

struct ImFont;

namespace dxvk {

  class RtxContext;

  enum class RayView : int {
    Off = 0,
    RayCost,
    CutoutStops,
    TreeKind,
    Count
  };

  // Replaces the picture with colors that show what the camera ray of each pixel meets, so that an expensive area and
  // its reason can be seen in the game (documentation/PerformanceTools.md, "The ray views").
  // A compute pass of its own traces the camera rays again after the picture is finished. The path tracing shaders do
  // not know about it, and a frame without a view has no pass and no resource of it.
  class RtxRayViews : public CommonDeviceObject {
  public:
    RTX_OPTION_ARGS("rtx.rayViews", RayView, view, RayView::Off,
                    "Replaces the picture with colors that show where rays are expensive and why. "
                    "documentation/PerformanceTools.md explains how to read each view.\n"
                    "0: Off.\n"
                    "1: Ray cost, how long the graphics card works on the ray of each pixel. It needs a card that can read "
                    "its clock in a shader (VK_KHR_shader_clock).\n"
                    "2: Cutout stops, how often a ray has to stop at a cutout to look for a hole in its texture. Blue "
                    "cutouts have an opacity micromap, orange ones have none.\n"
                    "3: Kind of tree, how the acceleration structures hold each mesh: merged with others, on its own, "
                    "repeated, or moving.",
                    args.minValue = RayView::Off, args.maxValue = RayView(int(RayView::Count) - 1),
                    args.flags = RtxOptionFlags::NoSave);
    RTX_OPTION_ARGS("rtx.rayViews", bool, bounce, false,
                    "Lets the ray views follow each camera ray for one more bounce, in a random direction that stays the same "
                    "for each pixel. The views then include what reflected and indirect light rays meet.",
                    args.flags = RtxOptionFlags::NoSave);
    RTX_OPTION_ARGS("rtx.rayViews", uint32_t, boxListFrame, 0,
                    "Writes the list of boxes in the ray tracing scene once, in this frame of the session or the first ray "
                    "traced one after it. It is the file that the menu's Write the Boxes to a File makes, "
                    "remix-ray-boxes-<time>.csv in the log folder. For test runs without anybody at the menu. 0 = off.",
                    args.flags = RtxOptionFlags::NoSave);

    explicit RtxRayViews(DxvkDevice* device);

    // Draws the chosen view over the final output, on the render thread. Returns whether it drew one.
    // Without a view it only releases the resources of an earlier one.
    bool dispatch(RtxContext& ctx, const Resources::RaytracingOutput& rtOutput, bool linearOutput);

    // Draws the choice of the view and its explanation, and the box count.
    void showImguiSettings();
    // Draws the colors of the chosen view and their meaning over the picture, scaling font to fontSize pixels.
    // The insets keep it clear of a menu at the left or right edge of the picture.
    void drawLegend(ImFont* font, float fontSize, float leftInset, float rightInset);

  private:
    struct Results {
      RayView view = RayView::Off; // Off until the first statistics of the view arrive.
      // Ray cost
      float averageCycles = 0.0f;
      float fullCycles = 0.0f;     // The end of the heat scale.
      // Cutout stops, averages over all rays
      float stops = 0.0f;
      float stopsWithoutMicromap = 0.0f;
      float raysWithoutMicromap = 0.0f; // The share of rays that stopped at a cutout without a micromap.
      // Kind of tree, the share of the picture
      float kindShare[size_t(RayTreeKind::Count)] = {};
    };

    bool isSupported(RayView wanted) const;
    // Uploads what the view needs to know about the tree of each surface.
    void uploadSurfaceTrees(RtxContext& ctx);
    void createResources();
    void releaseResources();
    // Reads the statistics that the frame kMaxFramesInFlight ago left in the current slot.
    void readStatistics(uint32_t frameId, RayView current);
    void explain(RayView shown, bool withAdvice);
    Results results();
    // Counts the boxes on the way of the camera's rays, and writes them to a file, if somebody asked for it.
    void serveBoxRequests();
    void showBoxCount();

    // Written by the render thread.
    Rc<DxvkBuffer> m_statistics;
    Rc<DxvkBuffer> m_statisticsReadback;
    Rc<DxvkBuffer> m_surfaceTrees;
    std::vector<uint32_t> m_surfaceTreeData;
    uint32_t m_slotFrame[kMaxFramesInFlight] = {};
    RayView m_slotView[kMaxFramesInFlight] = {};
    float m_fullCycles = 0.0f;

    // Set by the menu, cleared by the render thread.
    std::atomic<bool> m_boxCountRequested = false;
    std::atomic<bool> m_boxListRequested = false;
    std::optional<uint32_t> m_lastBoxListFrame; // the value of boxListFrame at the last look
    bool m_isBoxListPending = false; // the list for m_lastBoxListFrame is still to be written

    std::mutex m_resultsMutex;
    Results m_results;
    std::optional<RaySceneOverlap> m_boxCount;
    std::string m_boxListMessage; // where the last list went
  };

}
