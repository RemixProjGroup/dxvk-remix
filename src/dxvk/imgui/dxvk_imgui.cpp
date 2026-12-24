/*
* Copyright (c) 2021-2026, NVIDIA CORPORATION. All rights reserved.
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

#include <array>
#include <cassert>
#include <cstdio>
#include <ctime>
#include <map>
#include <mutex>
#include <tuple>
#include <string>
#include <sstream>
#include <iomanip>
#include <optional>
#include <filesystem>
#include <nvapi.h>
#include <InterMd.ttf.h>
#include <InterBd.ttf.h>
#include <RobotoMonoRg.ttf.h>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_dxvk.hpp"
#include "imgui_impl_win32.h"
#include "implot.h"
#include "imgui_remix_exports.h"
#include "dxvk_imgui.h"
#include "rtx_fault_notice.h"
#include "rtx_render/rtx_imgui.h"
#include "dxvk_device.h"
#include "dxvk_memory_fault_injection.h"
#include "rtx_render/graph/rtx_graph_gui.h"
#include "rtx_render/rtx_utils.h"
#include "../../util/util_env.h"
#include "rtx_render/rtx_shader_manager.h"
#include "rtx_render/rtx_camera.h"
#include "rtx_render/rtx_context.h"
#include "rtx_render/rtx_geometry_utils.h"
#include "rtx_render/rtx_pathtracer_integrate_direct.h"
#include "rtx_render/rtx_pathtracer_gbuffer.h"
#include "rtx_render/rtx_hash_collision_detection.h"
#include "rtx_render/rtx_options.h"
#include "rtx_render/rtx_pipeline_stats.h"
#include "rtx_render/rtx_gpu_breadcrumbs.h"
#include "rtx_render/rtx_stress.h"
#include "rtx_render/rtx_fork_api_recorder.h"
#include "rtx_render/rtx_scene_interface.h"
#include "rtx_render/rtx_terrain_baker.h"
#include "rtx_render/rtx_neural_radiance_cache.h"
#include "rtx_render/rtx_nsight_capture.h"
#include "rtx_render/rtx_ray_reconstruction.h"
#include "rtx_render/rtx_xess.h"
#include "rtx_render/rtx_rtxdi_rayquery.h"
#include "rtx_render/rtx_restir_gi_rayquery.h"
#include "rtx_render/rtx_debug_view.h"
#include "rtx_render/rtx_composite.h"
#include "rtx_render/rtx_sparse_rendering.h"
#include "dxvk_image.h"
#include "../util/rc/util_rc_ptr.h"
#include "../util/util_math.h"
#include "../util/util_global_time.h"
#include "../util/util_stress.h"
#include "rtx_render/rtx_opacity_micromap_manager.h"
#include "rtx_render/rtx_bridge_message_channel.h"
#include "dxvk_imgui_about.h"
#include "dxvk_imgui_first_use_guide.h"
#include "dxvk_imgui_splash.h"
#include "dxvk_imgui_capture.h"
#include "rtx_render/rtx_option_layer_gui.h"
#include "rtx_render/rtx_mod_usd.h"
#include "rtx_render/rtx_option_manager.h"
#include "dxvk_scoped_annotation.h"
#include "dxvk_memory_tracker.h"
#include "rtx_render/rtx_particle_system.h"
#include "rtx_render/rtx_point_instancer_system.h"
#include "rtx_render/rtx_overlay_window.h"
#include "rtx_render/rtx_fork_hooks.h"
#include "rtx_render/rtx_fork_shadow_rays.h"
#include "rtx_render/rtx_fork_frame_features.h"
#include "rtx_render/rtx_fork_variant_tables.h"
#include "rtx_render/rtx_fork_camera_origin.h"
#include "rtx_render/rtx_fork_d3d9_alpha.h"
#include "rtx_render/rtx_frontend_ui.h"
#include "rtx_render/rtx_host_settings.h"
#include "rtx_render/rtx_vram_budget.h"
#include "rtx_render/rtx_allocation_trace.h"
#include "rtx_render/rtx_session_log.h"
#include "rtx_render/rtx_numos_ui.h"
#include "rtx_render/rtx_sky_ui.h"
#include "../rtx_render/rtx_sharc.h"
#include "../rtx_render/rtx_pt_performance.h"
#include "../dxvk_instance.h"


namespace dxvk {
  extern size_t g_streamedTextures_budgetBytes;
  extern size_t g_streamedTextures_usedBytes;
}


extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
extern ImGuiKey ImGui_ImplWin32_VirtualKeyToImGuiKey(WPARAM wParam);

namespace ImGui {
  // Note: Implementation of text separators adapted from:
  // https://github.com/ocornut/imgui/issues/1643

  void CenteredSeparator(float width = 0) {
    ImGuiWindow* window = GetCurrentWindow();
    if (window->SkipItems)
      return;
    ImGuiContext& g = *GImGui;

    // Horizontal Separator
    float x1, x2;
    if (window->DC.CurrentColumns == NULL && (width == 0)) {
      // Span whole window
      x1 = window->DC.CursorPos.x;
      // Note: Account for padding on the Window
      x2 = window->Pos.x + window->Size.x - window->WindowPadding.x;
    } else {
      // Start at the cursor
      x1 = window->DC.CursorPos.x;
      if (width != 0) {
        x2 = x1 + width;
      } else {
        x2 = window->ClipRect.Max.x;
        // Pad right side of columns (except the last one)
        if (window->DC.CurrentColumns && (window->DC.CurrentColumns->Current < window->DC.CurrentColumns->Count - 1))
          x2 -= g.Style.ItemSpacing.x;
      }
    }
    float y1 = window->DC.CursorPos.y + int(window->DC.CurrLineSize.y / 2.0f);
    float y2 = y1 + 1.0f;

    window->DC.CursorPos.x += width; //+ g.Style.ItemSpacing.x;

    const ImRect bb(ImVec2(x1, y1), ImVec2(x2, y2));
    ItemSize(ImVec2(0.0f, 0.0f)); // NB: we don't provide our width so that it doesn't get feed back into AutoFit, we don't provide height to not alter layout.
    if (!ItemAdd(bb, NULL)) {
      return;
    }

    window->DrawList->AddLine(bb.Min, ImVec2(bb.Max.x, bb.Min.y), GetColorU32(ImGuiCol_Border));
  }

  // Create a centered separator right after the current item.
  // Eg.: 
  // ImGui::PreSeparator(10);
  // ImGui::Text("Section VI");
  // ImGui::SameLineSeparator();
  void SameLineSeparator(float width = 0) {
    ImGui::SameLine();
    CenteredSeparator(width);
  }

  // Create a centered separator which can be immediately followed by a item
  void PreSeparator(float width) {
    ImGuiWindow* window = GetCurrentWindow();
    if (window->DC.CurrLineSize.y == 0)
      window->DC.CurrLineSize.y = ImGui::GetTextLineHeight();
    CenteredSeparator(width);
    ImGui::SameLine();
  }

  // The value for width is arbitrary. But it looks nice.
  void TextSeparator(const char* text, float pre_width = 10.0f) {
    ImGui::PreSeparator(pre_width);
    ImGui::Text(text);
    ImGui::SameLineSeparator();
  }
}

namespace dxvk {
  struct ImGuiTexture {
    Rc<DxvkImageView> imageView = VK_NULL_HANDLE;
    ImTextureID texID = VK_NULL_HANDLE;
    uint32_t textureFeatureFlags = 0;
    // The texture's key in g_imguiKeptTextures, or 0 while the application has the texture.
    uint64_t keptKey = 0;
  };
  std::unordered_map<XXH64_hash_t, ImGuiTexture> g_imguiTextureMap;
  // The textures that the application released and rtx.keepTexturesForTagging keeps, oldest first.
  std::map<uint64_t, XXH64_hash_t> g_imguiKeptTextures;
  uint64_t g_imguiLastKeptKey = 0;
  // The texture IDs of textures that left the list. Only the render thread may remove them, since it may be drawing one.
  std::vector<ImTextureID> g_imguiRemovedTextureIds;
  // Textures are added and released on the game's thread (and on the thread of a Remix API texture import), while the
  // menu reads the list on the render thread. Recursive, because a menu loop may release a texture while it reads.
  // Protects the lists above.
  std::recursive_mutex g_imguiTextureMapMutex;

  namespace {
    void removeListedTexture(const XXH64_hash_t hash) {
      const auto it = g_imguiTextureMap.find(hash);
      if (it == g_imguiTextureMap.end()) {
        return;
      }
      if (it->second.texID != VK_NULL_HANDLE) {
        g_imguiRemovedTextureIds.push_back(it->second.texID);
      }
      if (it->second.keptKey) {
        g_imguiKeptTextures.erase(it->second.keptKey);
      }
      g_imguiTextureMap.erase(it);
    }

    // Lets go of the textures that nothing lists any more. Runs on the render thread, between two frames of the menu.
    void releaseUnlistedTextures(const uint32_t frame) {
      const std::lock_guard<std::recursive_mutex> lock(g_imguiTextureMapMutex);

      // Kept textures go once the option is off, and the oldest go a few at a time while video memory is nearly full.
      constexpr uint32_t kHighPressure = 2;
      constexpr uint32_t kIntervalFrames = 30;
      constexpr size_t kMostPerInterval = 8;
      const bool keep = RtxOptions::keepTexturesForTagging();
      if (!keep || (vram_budget::level() >= kHighPressure && frame % kIntervalFrames == 0)) {
        for (size_t left = keep ? kMostPerInterval : g_imguiKeptTextures.size(); left > 0 && !g_imguiKeptTextures.empty(); --left) {
          removeListedTexture(g_imguiKeptTextures.begin()->second);
        }
      }

      for (const ImTextureID id : g_imguiRemovedTextureIds) {
        ImGui_ImplDxvk::RemoveTexture(id);
      }
      g_imguiRemovedTextureIds.clear();
    }

    void showKeptTextures() {
      size_t count = 0;
      VkDeviceSize bytes = 0;
      ImGUI::visitKeptTextures([&](const DxvkImage& image) {
        count++;
        bytes += image.memSize();
      });
      if (count) {
        ImGui::TextWrapped("Released textures kept: %zu (%llu MB)", count, static_cast<unsigned long long>(bytes >> 20));
      }
    }
  }

  fast_unordered_cache<FogState> g_imguiFogMap;
  XXH64_hash_t g_usedFogStateHash;
  std::mutex g_imguiFogMapMutex; // protects g_imguiFogMap

  struct RtxTextureOption {
    const char* uniqueId;
    const char* displayName;
    RtxOption<fast_unordered_set>* textureSetOption;
    uint32_t featureFlagMask = ImGUI::kTextureFlagsDefault;
    bool bufferToggle;
  };

  std::vector<RtxTextureOption> rtxTextureOptions = {
    {"uitextures", "UI Texture", &RtxOptions::uiTexturesObject()},
    {"worldspaceuitextures", "World Space UI Texture", &RtxOptions::worldSpaceUiTexturesObject()},
    {"worldspaceuibackgroundtextures", "World Space UI Background Texture", &RtxOptions::worldSpaceUiBackgroundTexturesObject()},
    {"skytextures", "Sky Texture", &RtxOptions::skyBoxTexturesObject()},
    {"ignoretextures", "Ignore Texture (optional)", &RtxOptions::ignoreTexturesObject()},
    {"hidetextures", "Hide Texture Instance (optional)", &RtxOptions::hideInstanceTexturesObject()},
    {"lightmaptextures","Lightmap Textures (optional)", &RtxOptions::lightmapTexturesObject()},
    {"ignorelights", "Ignore Lights (optional)", &RtxOptions::ignoreLightsObject()},
    {"particletextures", "Particle Texture (optional)", &RtxOptions::particleTexturesObject()},
    {"haircardtextures", "Hair Cards Texture (optional)", &RtxOptions::hairCardTexturesObject()},
    {"hextilingtextures", "Hide Texture Repetition (optional)", &RtxOptions::hexTilingTexturesObject()},
    {"beamtextures", "Beam Texture (optional)", &RtxOptions::beamTexturesObject()},
    {"lightconvertertextures", "Add Light to Textures (optional)", &RtxOptions::lightConverterObject()},
    {"decaltextures", "Decal Texture (optional)", &RtxOptions::decalTexturesObject()},
    {"terraintextures", "Terrain Texture", &RtxOptions::terrainTexturesObject()},
    {"watertextures", "Water Texture (optional)", &RtxOptions::animatedWaterTexturesObject()},
    {"antiCullingTextures", "Anti-Culling Texture (optional)", &RtxOptions::antiCullingTexturesObject()},
    {"motionBlurMaskOutTextures", "Motion Blur Mask-Out Textures (optional)", &RtxOptions::motionBlurMaskOutTexturesObject()},
    {"playermodeltextures", "Player Model Texture (optional)", &RtxOptions::playerModelTexturesObject()},
    {"playermodelbodytextures", "Player Model Body Texture (optional)", &RtxOptions::playerModelBodyTexturesObject()},
    {"opacitymicromapignoretextures", "Opacity Micromap Ignore Texture (optional)", &RtxOptions::opacityMicromapIgnoreTexturesObject()},
    {"ignorebakedlightingtextures","Ignore Baked Lighting Textures (optional)", &RtxOptions::ignoreBakedLightingTexturesObject()},
    {"ignorealphaontextures","Ignore Alpha Channel of Textures (optional)", &RtxOptions::ignoreAlphaOnTexturesObject()},
    {"raytracedRenderTargetTextures","Raytraced Render Target Textures (optional)", &RtxOptions::raytracedRenderTargetTexturesObject(), ImGUI::kTextureFlagsRenderTarget},
    {"particleemittertextures","Particle Emitters (optional)", &RtxOptions::particleEmitterTexturesObject()},
    {"glowtextures", "Glow Texture, bright parts emit (optional)", &RtxOptions::glowTexturesObject()},
    {"smoothnormalstextures","Smooth Normals (optional)", &RtxOptions::smoothNormalsTexturesObject()}
  };

  RemixGui::ComboWithKey<EnergyConservingBsdfMode> energyConservingBsdfModeCombo {
    "Energy-Conserving BSDF",
    RemixGui::ComboWithKey<EnergyConservingBsdfMode>::ComboEntries { {
        {EnergyConservingBsdfMode::Legacy, "Legacy"},
        {EnergyConservingBsdfMode::OptIn, "Opt-in Materials Only"},
        {EnergyConservingBsdfMode::All, "All Opaque Materials"}
    } }
  };

  RemixGui::ComboWithKey<RenderPassGBufferRaytraceMode> renderPassGBufferRaytraceModeCombo {
    "GBuffer Raytracing Mode",
    RemixGui::ComboWithKey<RenderPassGBufferRaytraceMode>::ComboEntries { {
        {RenderPassGBufferRaytraceMode::RayQuery, "RayQuery (CS)"},
        {RenderPassGBufferRaytraceMode::RayQueryRayGen, "RayQuery (RGS)"},
        {RenderPassGBufferRaytraceMode::TraceRay, "TraceRay (RGS)"}
    } }
  };

  RemixGui::ComboWithKey<RenderPassIntegrateDirectRaytraceMode> renderPassIntegrateDirectRaytraceModeCombo {
    "Integrate Direct Raytracing Mode",
    RemixGui::ComboWithKey<RenderPassIntegrateDirectRaytraceMode>::ComboEntries { {
        {RenderPassIntegrateDirectRaytraceMode::RayQuery, "RayQuery (CS)"},
        {RenderPassIntegrateDirectRaytraceMode::RayQueryRayGen, "RayQuery (RGS)"}
    } }
  };

  RemixGui::ComboWithKey<RenderPassIntegrateIndirectRaytraceMode> renderPassIntegrateIndirectRaytraceModeCombo {
    "Integrate Indirect Raytracing Mode",
    RemixGui::ComboWithKey<RenderPassIntegrateIndirectRaytraceMode>::ComboEntries { {
        {RenderPassIntegrateIndirectRaytraceMode::RayQuery, "RayQuery (CS)"},
        {RenderPassIntegrateIndirectRaytraceMode::RayQueryRayGen, "RayQuery (RGS)"},
        {RenderPassIntegrateIndirectRaytraceMode::TraceRay, "TraceRay (RGS)"}
    } }
  };

  RemixGui::ComboWithKey<PtPerformanceFirstHit> ptPerformanceFirstHitCombo {
    "First Hit",
    RemixGui::ComboWithKey<PtPerformanceFirstHit>::ComboEntries { {
        {PtPerformanceFirstHit::Trace, "Trace"},
        {PtPerformanceFirstHit::Raster, "Raster"},
        {PtPerformanceFirstHit::Auto, "Auto"}
    } }
  };

  RemixGui::ComboWithKey<CameraAnimationMode> cameraAnimationModeCombo {
    "Camera Animation Mode",
    RemixGui::ComboWithKey<CameraAnimationMode>::ComboEntries { {
        {CameraAnimationMode::CameraShake_LeftRight, "CameraShake Left-Right"},
        {CameraAnimationMode::CameraShake_FrontBack, "CameraShake Front-Back"},
        {CameraAnimationMode::CameraShake_Yaw, "CameraShake Yaw"},
        {CameraAnimationMode::CameraShake_Pitch, "CameraShake Pitch"},
        {CameraAnimationMode::YawRotation, "Camera Yaw Rotation"}
    } }
  };

  RemixGui::ComboWithKey<int> textureQualityCombo {
    "Texture Quality",
    RemixGui::ComboWithKey<int>::ComboEntries { {
        {0, "High"},
        {1, "Low"},
    } }
  };

  RemixGui::ComboWithKey<ViewDistanceMode> viewDistanceModeCombo {
    "View Distance Mode",
    RemixGui::ComboWithKey<ViewDistanceMode>::ComboEntries { {
        {ViewDistanceMode::None, "None"},
        {ViewDistanceMode::HardCutoff, "Hard Cutoff"},
        {ViewDistanceMode::CoherentNoise, "Coherent Noise"},
    } }
  };

  RemixGui::ComboWithKey<ViewDistanceFunction> viewDistanceFunctionCombo {
    "View Distance Function",
    RemixGui::ComboWithKey<ViewDistanceFunction>::ComboEntries { {
        {ViewDistanceFunction::Euclidean, "Euclidean"},
        {ViewDistanceFunction::PlanarEuclidean, "Planar Euclidean"},
    } }
  };

  static auto fusedWorldViewModeCombo = RemixGui::ComboWithKey<FusedWorldViewMode>(
  "Fused World-View Mode",
  RemixGui::ComboWithKey<FusedWorldViewMode>::ComboEntries { {
      {FusedWorldViewMode::None, "None"},
      {FusedWorldViewMode::View, "In View Transform"},
      {FusedWorldViewMode::World, "In World Transform"},
  } });

  // NV-DXVK start: Sky detection controls live with the sky setup page (rtx_sky_ui.cpp).
  // NV-DXVK end

  static auto upscalerNoDLSSCombo = RemixGui::ComboWithKey<UpscalerType>(
    "Upscaler Type",
    { {
      {UpscalerType::None, "None"},
      {UpscalerType::NIS, "NIS"},
      {UpscalerType::TAAU, "TAA-U"},
      {UpscalerType::XeSS, "XeSS"},
      {UpscalerType::FSR, "FSR"},
  } });

  static auto upscalerDLSSCombo = RemixGui::ComboWithKey<UpscalerType>(
    "Upscaler Type",
    { {
      {UpscalerType::None, "None"},
      {UpscalerType::DLSS, "DLSS"},
      {UpscalerType::NIS, "NIS"},
      {UpscalerType::TAAU, "TAA-U"},
      {UpscalerType::XeSS, "XeSS"},
      {UpscalerType::FSR, "FSR"},
  } });

  RemixGui::ComboWithKey<DLSSProfile> dlssProfileCombo{
    "DLSS Mode",
    RemixGui::ComboWithKey<DLSSProfile>::ComboEntries{ {
        {DLSSProfile::UltraPerf, "Ultra Performance"},
        {DLSSProfile::MaxPerf, "Performance"},
        {DLSSProfile::Balanced, "Balanced"},
        {DLSSProfile::MaxQuality, "Quality"},
        {DLSSProfile::FullResolution, "Full Resolution"},
        {DLSSProfile::Auto, "Auto"},
    } }
  };

  // Note: named 'dlssRenderPresetCombo' to avoid colliding with the user-menu 'dlssPresetCombo'
  // (the combined On/Off/Custom preset).
  RemixGui::ComboWithKey<DxvkDLSS::DLSSPreset> dlssRenderPresetCombo{
    "DLSS SR Preset",
    RemixGui::ComboWithKey<DxvkDLSS::DLSSPreset>::ComboEntries{ {
        {DxvkDLSS::DLSSPreset::Default, "Default", "Let DLSS pick the best preset per quality mode."},
        {DxvkDLSS::DLSSPreset::J, "J", "Similar to preset K, but may show slightly less ghosting at the cost of extra flickering. Preset K is generally recommended over J."},
        {DxvkDLSS::DLSSPreset::K, "K", "Transformer-based default for DLAA/Balanced/Quality modes. Best image quality at a higher performance cost."},
        {DxvkDLSS::DLSSPreset::L, "L", "Default for Ultra Performance mode."},
        {DxvkDLSS::DLSSPreset::M, "M", "Default for Performance mode."},
    } }
  };

  RemixGui::ComboWithKey<XeSSPreset> xessPresetCombo{
    "XeSS Preset",
    RemixGui::ComboWithKey<XeSSPreset>::ComboEntries{ {
        {XeSSPreset::UltraPerf, "Ultra Performance"},
        {XeSSPreset::Performance, "Performance"},
        {XeSSPreset::Balanced, "Balanced"},
        {XeSSPreset::Quality, "Quality"},
        {XeSSPreset::UltraQuality, "Ultra Quality"},
        {XeSSPreset::UltraQualityPlus, "Ultra Quality Plus"},
        {XeSSPreset::NativeAA, "Native Anti-Aliasing"},
        {XeSSPreset::Custom, "Custom"},
    } }
  };

  RemixGui::ComboWithKey<RussianRouletteMode> secondPlusBounceRussianRouletteModeCombo {
    "2nd+ Bounce Russian Roulette Mode",
    RemixGui::ComboWithKey<RussianRouletteMode>::ComboEntries { {
        {RussianRouletteMode::ThroughputBased, "Throughput Based"},
        {RussianRouletteMode::SpecularBased, "Specular Based"}
    } }
  };

  RemixGui::ComboWithKey<IntegrateIndirectMode> integrateIndirectModeCombo {
    "Integrate Indirect Illumination Mode",
    RemixGui::ComboWithKey<IntegrateIndirectMode>::ComboEntries { {
        {IntegrateIndirectMode::ImportanceSampled, "Importance Sampled",  
          "Importance Sampled. Importance sampled mode uses typical GI sampling and it is not recommended for general use as it provides the noisiest output.\n"
          "It serves as a reference integration mode for validation of other indirect integration modes." },
        {IntegrateIndirectMode::ReSTIRGI, "ReSTIR GI", 
          "ReSTIR GI provides improved indirect path sampling over \"Importance Sampled\" mode with better indirect diffuse and specular GI quality at increased performance cost."},
        {IntegrateIndirectMode::NeuralRadianceCache, "RTX Neural Radiance Cache", 
          "RTX Neural Radiance Cache (NRC). NRC is an AI based world space radiance cache. It is live trained by the path tracer\n"
          "and allows paths to terminate early by looking up the cached value and saving performance.\n"
          "NRC supports infinite bounces and often provides results closer to that of reference than ReSTIR GI\n"
          "while increasing performance in scenarios where ray paths have 2 or more bounces on average."},
        {IntegrateIndirectMode::Sharc, "SHARC",
          "Spatially Hashed Radiance Cache (SHARC). A world space cache of irradiance held in a hash grid,\n"
          "filled by a sparse update pass that traces one path per screen tile and read by the full resolution\n"
          "indirect pass, which terminates a path into a cell once that cell has converged."}
    } }
  };

  RemixGui::ComboWithKey<DxvkRayReconstruction::RayReconstructionPreset> rayReconstructionPresetCombo {
    "DLSS RR Preset",
    { {
      { DxvkRayReconstruction::RayReconstructionPreset::Default, "Default", "Let DLSS pick the best preset per quality mode." },
      { DxvkRayReconstruction::RayReconstructionPreset::D,       "D",       "Transformer model." },
      { DxvkRayReconstruction::RayReconstructionPreset::E,       "E",       "Latest transformer model." },
      { DxvkRayReconstruction::RayReconstructionPreset::F,       "F",       "Default RR2 model." },
    } }
  };

  // The same presets plus the CNN ones, which only nvngx_dlssd.dll versions before 310.4 accept.
  RemixGui::ComboWithKey<DxvkRayReconstruction::RayReconstructionPreset> rayReconstructionPresetWithCnnCombo {
    "DLSS RR Preset",
    { {
      { DxvkRayReconstruction::RayReconstructionPreset::Default, "Default", "Let DLSS pick the best preset per quality mode." },
      { DxvkRayReconstruction::RayReconstructionPreset::A,       "A (CNN)", "CNN model. It costs less than the transformer models on older and mobile GPUs.\nNeeds nvngx_dlssd.dll older than version 310.4 in the runtime folder (.trex)." },
      { DxvkRayReconstruction::RayReconstructionPreset::B,       "B (CNN)", "CNN model. It costs less than the transformer models on older and mobile GPUs.\nNeeds nvngx_dlssd.dll older than version 310.4 in the runtime folder (.trex)." },
      { DxvkRayReconstruction::RayReconstructionPreset::C,       "C (CNN)", "CNN model. It costs less than the transformer models on older and mobile GPUs.\nNeeds nvngx_dlssd.dll older than version 310.4 in the runtime folder (.trex)." },
      { DxvkRayReconstruction::RayReconstructionPreset::D,       "D",       "Transformer model." },
      { DxvkRayReconstruction::RayReconstructionPreset::E,       "E",       "Latest transformer model." },
      { DxvkRayReconstruction::RayReconstructionPreset::F,       "F",       "Default RR2 model." },
    } }
  };

  // Shows the CNN presets when the loaded nvngx_dlssd.dll accepts them, when one is selected, or when asked to.
  // Explains the fallback when a CNN preset is selected but the DLL does not accept it.
  void showRayReconstructionPresetCombo(DxvkDevice* device, bool alwaysShowCnnPresets) {
    const NGXContext& ngxContext = device->getCommon()->metaNGXContext();
    const bool cnnPresetsAvailable = ngxContext.rayReconstructionSupportsCnnPresets();
    const bool cnnPresetSelected = DxvkRayReconstruction::isCnnPreset(DxvkRayReconstruction::preset());

    if (alwaysShowCnnPresets || cnnPresetsAvailable || cnnPresetSelected) {
      rayReconstructionPresetWithCnnCombo.getKey(&DxvkRayReconstruction::presetObject());
    } else {
      rayReconstructionPresetCombo.getKey(&DxvkRayReconstruction::presetObject());
    }

    if (cnnPresetSelected && !cnnPresetsAvailable) {
      ImGui::TextWrapped("CNN presets need nvngx_dlssd.dll older than version 310.4 in the runtime folder (.trex). "
                         "Version %s is in use, so the Default preset runs instead.",
                         ngxContext.getRayReconstructionLibraryVersion().c_str());
    }
  }

  RemixGui::ComboWithKey<int> dlfgMfgModeCombo {
    "DLSS Frame Generation Mode",
    RemixGui::ComboWithKey<int>::ComboEntries { {
        {1, "2x"},
        {2, "3x"},
        {3, "4x"},
        {4, "5x"},
        {5, "6x"},
    } }
  };

  RemixGui::ComboWithKey<ReflexMode> reflexModeCombo{
    "Reflex",
    RemixGui::ComboWithKey<ReflexMode>::ComboEntries{ {
        {ReflexMode::None, "Disabled"},
        {ReflexMode::LowLatency, "Enabled"},
        {ReflexMode::LowLatencyBoost, "Enabled + Boost"},
    } }
  };

#ifdef REMIX_DEVELOPMENT
  RemixGui::ComboWithKey<dxvk::RtxFramePassStage>::ComboEntries aliasingPassComboEntries = { {
      { RtxFramePassStage::FrameBegin, "FrameBegin" },
      { RtxFramePassStage::Volumetrics, "Volumetrics" },
      { RtxFramePassStage::SparseRendering, "SparseRendering" },
      { RtxFramePassStage::VolumeIntegrateRestirInitial, "VolumeIntegrateRestirInitial" },
      { RtxFramePassStage::VolumeIntegrateRestirVisible, "VolumeIntegrateRestirVisible" },
      { RtxFramePassStage::VolumeIntegrateRestirTemporal, "VolumeIntegrateRestirTemporal" },
      { RtxFramePassStage::VolumeIntegrateRestirSpatialResampling, "VolumeIntegrateRestirSpatialResampling" },
      { RtxFramePassStage::VolumeIntegrateRaytracing, "VolumeIntegrateRaytracing" },
      { RtxFramePassStage::GBufferPrimaryRays, "GBufferPrimaryRays" },
      { RtxFramePassStage::ReflectionPSR, "ReflectionPSR" },
      { RtxFramePassStage::TransmissionPSR, "TransmissionPSR" },
      { RtxFramePassStage::RTXDI_InitialTemporalReuse, "RTXDI_InitialTemporalReuse" },
      { RtxFramePassStage::RTXDI_SpatialReuse, "RTXDI_SpatialReuse" },
      { RtxFramePassStage::NEE_Cache, "NEE_Cache" },
      { RtxFramePassStage::DirectIntegration, "DirectIntegration" },
      { RtxFramePassStage::RTXDI_ComputeGradients, "RTXDI_ComputeGradients" },
      { RtxFramePassStage::IndirectIntegration, "IndirectIntegration" },
      { RtxFramePassStage::NEE_Integration, "NEE_Integration" },
      { RtxFramePassStage::NRC, "NRC" },
      { RtxFramePassStage::RTXDI_FilterGradients, "RTXDI_FilterGradients" },
      { RtxFramePassStage::RTXDI_ComputeConfidence, "RTXDI_ComputeConfidence" },
      { RtxFramePassStage::ReSTIR_GI_TemporalReuse, "ReSTIR_GI_TemporalReuse" },
      { RtxFramePassStage::ReSTIR_GI_SpatialReuse, "ReSTIR_GI_SpatialReuse" },
      { RtxFramePassStage::ReSTIR_GI_FinalShading, "ReSTIR_GI_FinalShading" },
      { RtxFramePassStage::Demodulate, "Demodulate" },
      { RtxFramePassStage::NRD, "NRD" },
      { RtxFramePassStage::CompositionAlphaBlend, "CompositionAlphaBlend" },
      { RtxFramePassStage::Composition, "Composition" },
      { RtxFramePassStage::DLSS, "DLSS" },
      { RtxFramePassStage::DLSSRR, "DLSSRR" },
      { RtxFramePassStage::DLSSNR, "DLSSNR" },
      { RtxFramePassStage::NIS, "NIS" },
      { RtxFramePassStage::XeSS, "XeSS" },
      { RtxFramePassStage::FSR, "FSR" },
      { RtxFramePassStage::TAA, "TAA" },
      { RtxFramePassStage::DustParticles, "DustParticles" },
      { RtxFramePassStage::RasterParticles, "RasterParticles" },
      { RtxFramePassStage::Bloom, "Bloom" },
      { RtxFramePassStage::PostFX, "PostFX" },
      { RtxFramePassStage::AutoExposure_Histogram, "AutoExposure_Histogram" },
      { RtxFramePassStage::AutoExposure_Exposure, "AutoExposure_Exposure" },
      { RtxFramePassStage::ToneMapping, "ToneMapping" },
      { RtxFramePassStage::FrameEnd, "FrameEnd" },
  } };

  static auto aliasingBeginPassCombo = RemixGui::ComboWithKey<dxvk::RtxFramePassStage>(
    "Aliasing Begin Pass", RemixGui::ComboWithKey<dxvk::RtxFramePassStage>::ComboEntries{ aliasingPassComboEntries });

  static auto aliasingEndPassCombo = RemixGui::ComboWithKey<dxvk::RtxFramePassStage>(
    "Aliasing End Pass", RemixGui::ComboWithKey<dxvk::RtxFramePassStage>::ComboEntries { aliasingPassComboEntries });

  static auto aliasingExtentCombo = RemixGui::ComboWithKey<RtxTextureExtentType>(
    "Aliasing Extent Type",
    { {
      { RtxTextureExtentType::DownScaledExtent, "DownScaledExtent" },
      { RtxTextureExtentType::TargetExtent, "TargetExtent" },
      { RtxTextureExtentType::Custom, "Custom" },
  } } );

  static auto aliasingFormatCombo = RemixGui::ComboWithKey<RtxTextureFormatCompatibilityCategory>(
     "Aliasing Format",
     { {
      { RtxTextureFormatCompatibilityCategory::Color_Format_8_Bits, "8 Bits Color Texture" },
      { RtxTextureFormatCompatibilityCategory::Color_Format_16_Bits, "16 Bits Color Texture" },
      { RtxTextureFormatCompatibilityCategory::Color_Format_32_Bits, "32 Bits Color Texture" },
      { RtxTextureFormatCompatibilityCategory::Color_Format_64_Bits, "64 Bits Color Texture" },
      { RtxTextureFormatCompatibilityCategory::Color_Format_128_Bits, "128 Bits Color Texture" },
      { RtxTextureFormatCompatibilityCategory::Color_Format_256_Bits, "256 Bits Color Texture" },
      // All other formats
      { RtxTextureFormatCompatibilityCategory::InvalidFormatCompatibilityCategory, "Not Listed Format" },
     } }
  );

  static auto aliasingImageTypeCombo = RemixGui::ComboWithKey<VkImageType>(
     "Aliasing Image Type",
     { {
      { VK_IMAGE_TYPE_1D, "VK_IMAGE_TYPE_1D" },
      { VK_IMAGE_TYPE_2D, "VK_IMAGE_TYPE_2D" },
      { VK_IMAGE_TYPE_3D, "VK_IMAGE_TYPE_3D" },
     } }
  );

  static auto aliasingImageViewTypeCombo = RemixGui::ComboWithKey<VkImageViewType>(
     "Aliasing Image View Type",
     { {
      { VK_IMAGE_VIEW_TYPE_1D, "VK_IMAGE_VIEW_TYPE_1D" },
      { VK_IMAGE_VIEW_TYPE_1D_ARRAY, "VK_IMAGE_VIEW_TYPE_1D_ARRAY" },
      { VK_IMAGE_VIEW_TYPE_2D, "VK_IMAGE_VIEW_TYPE_2D" },
      { VK_IMAGE_VIEW_TYPE_2D_ARRAY, "VK_IMAGE_VIEW_TYPE_2D_ARRAY" },
      { VK_IMAGE_VIEW_TYPE_3D, "VK_IMAGE_VIEW_TYPE_3D" },
      { VK_IMAGE_VIEW_TYPE_CUBE, "VK_IMAGE_VIEW_TYPE_CUBE" },
      { VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, "VK_IMAGE_VIEW_TYPE_CUBE_ARRAY" },
     } }
  );
#endif

  enum class TerrainMode {
    None,
    TerrainBaker,
    AsDecals,
  };
  static auto terrainModeCombo = RemixGui::ComboWithKey<TerrainMode>(
    "Mode##terrain",
    {
      {        TerrainMode::None,              "None"},
      {TerrainMode::TerrainBaker,     "Terrain Baker"},
      {    TerrainMode::AsDecals, "Terrain-as-Decals"},
  });

  static auto themeCombo = RemixGui::ComboWithKey<ImGUI::Theme>(
    "Mode##theme",
    {
      {ImGUI::Theme::Toolkit,  "Default Theme"},
      {ImGUI::Theme::Legacy,   "Legacy Theme"},
      {ImGUI::Theme::Nvidia,   "NVIDIA Theme"},
      {ImGUI::Theme::RemixPlus, "Remix Plus Theme"},
  });

  // Styles 
  constexpr ImGuiSliderFlags sliderFlags = ImGuiSliderFlags_AlwaysClamp;
  constexpr ImGuiTreeNodeFlags collapsingHeaderClosedFlags = ImGuiTreeNodeFlags_CollapsingHeader;
  constexpr ImGuiTreeNodeFlags collapsingHeaderFlags = collapsingHeaderClosedFlags | ImGuiTreeNodeFlags_DefaultOpen;
  constexpr ImGuiWindowFlags windowFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_AlwaysVerticalScrollbar;
  constexpr ImGuiWindowFlags popupWindowFlags = ImGuiWindowFlags_NoSavedSettings;

  RemixGui::ComboWithKey<UpscalerType>& getUpscalerCombo(DxvkDLSS& dlss, DxvkRayReconstruction& rayReconstruction) {
    if (dlss.supportsDLSS()) {
      return upscalerDLSSCombo;
    } else {
      // Drop DLSS item if unsupported.
      return upscalerNoDLSSCombo;
    }
  }

  bool ImGUI::showRayReconstructionEnable(bool supportsRR) {
    // Only show DLSS-RR option if "showRayReconstructionOption" is set to true.
    bool changed = false;
    bool rayReconstruction = RtxOptions::enableRayReconstruction();
    if (RtxOptions::showRayReconstructionOption()) {
      ImGui::BeginDisabled(!supportsRR);
      changed = RemixGui::Checkbox("Ray Reconstruction", &RtxOptions::enableRayReconstructionObject());

      if (RtxOptions::enableRayReconstruction()) {
        showRayReconstructionPresetCombo(m_device, false);
      }
      ImGui::EndDisabled();
    }

    // Disable DLSS-RR if it's unsupported.
    if (!supportsRR && RtxOptions::enableRayReconstruction()) {
      RtxOptions::enableRayReconstruction.setDeferred(false);
      changed = true;
    }
    return changed;
  }

  ImGUI::ImGUI(DxvkDevice* device)
  : m_device (device)
  , m_gameHwnd   (nullptr)
  , m_about  (new ImGuiAbout)
  , m_firstUseGuide (new ImGuiFirstUseGuide)
  , m_splash  (new ImGuiSplash)
  , m_graphGUI  (new RtxGraphGUI) {
    // Set up constant state
    m_rsState.polygonMode       = VK_POLYGON_MODE_FILL;
    m_rsState.cullMode          = VK_CULL_MODE_BACK_BIT;
    m_rsState.frontFace         = VK_FRONT_FACE_CLOCKWISE;
    m_rsState.depthClipEnable   = VK_FALSE;
    m_rsState.depthBiasEnable   = VK_FALSE;
    m_rsState.conservativeMode  = VK_CONSERVATIVE_RASTERIZATION_MODE_DISABLED_EXT;
    m_rsState.sampleCount       = VK_SAMPLE_COUNT_1_BIT;

    m_blendMode.enableBlending  = VK_TRUE;
    m_blendMode.colorSrcFactor  = VK_BLEND_FACTOR_ONE;
    m_blendMode.colorDstFactor  = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    m_blendMode.colorBlendOp    = VK_BLEND_OP_ADD;
    m_blendMode.alphaSrcFactor  = VK_BLEND_FACTOR_ONE;
    m_blendMode.alphaDstFactor  = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    m_blendMode.alphaBlendOp    = VK_BLEND_OP_ADD;
    m_blendMode.writeMask       = VK_COLOR_COMPONENT_R_BIT
                                | VK_COLOR_COMPONENT_G_BIT
                                | VK_COLOR_COMPONENT_B_BIT
                                | VK_COLOR_COMPONENT_A_BIT;
    
    // the size of the pool is oversized, but it's copied from imgui demo itself.
    VkDescriptorPoolSize pool_sizes[] =
    {
      { VK_DESCRIPTOR_TYPE_SAMPLER, 1000 },
      { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1000 },
      { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000 },
      { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000 },
      { VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1000 },
      { VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1000 },
      { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000 },
      { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000 },
      { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1000 },
      { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1000 },
      { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1000 }
    };

    VkDescriptorPoolCreateInfo pool_info = {};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    // ImGUI is currently using a single set per texture, and so we want this to be a big number 
    //  to support displaying texture lists in games that use a lot of textures.
    // See: 'ImGui_ImplDxvk::AddTexture(...)' for more details about how this system works.
    pool_info.maxSets = 10000;
    pool_info.poolSizeCount = std::size(pool_sizes);
    pool_info.pPoolSizes = pool_sizes;

    if (!NeuralRadianceCache::checkIsSupported(device)) {
      // Remove unsupported option
      integrateIndirectModeCombo.removeComboEntry(IntegrateIndirectMode::NeuralRadianceCache);
    }

    if (!RtxSharc::checkIsSupported(device)) {
      // Remove unsupported option
      integrateIndirectModeCombo.removeComboEntry(IntegrateIndirectMode::Sharc);
    }

    m_device->vkd()->vkCreateDescriptorPool(m_device->handle(), &pool_info, nullptr, &m_imguiPool);

    // Initialize the core structures of ImGui and ImPlot
    m_context = ImGui::CreateContext();
    m_plotContext = ImPlot::CreateContext();

    ImGui::SetCurrentContext(m_context);
    ImPlot::SetCurrentContext(m_plotContext);

    // Setup custom style
    setupStyle();

    // Enable keyboard nav
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    m_capture = new ImGuiCapture(this);

    if (RtxOptions::useNewGuiInputMethod()) {
      m_overlayWin = new GameOverlay("RemixGuiInputSink", this);
    }
  }

  ImGUI::~ImGUI() {
    {
      const std::lock_guard<std::recursive_mutex> lock(g_imguiTextureMapMutex);
      g_imguiTextureMap.clear();
      g_imguiKeptTextures.clear();
      g_imguiRemovedTextureIds.clear();
    }

    ImGui::SetCurrentContext(m_context);
    ImPlot::SetCurrentContext(m_plotContext);

    if(m_init) {
      ImGui_ImplWin32_Shutdown();
    }

    //add the destroy the imgui created structures
    if(m_imguiPool != VK_NULL_HANDLE)
      m_device->vkd()->vkDestroyDescriptorPool(m_device->handle(), m_imguiPool, nullptr);

    if (m_init) {
      // FontView and FontImage will be released by m_fontTextureView and m_fontTexture later
      ImGuiIO& io = ImGui::GetIO();
      ImGui_ImplDxvk::Data* bd = (ImGui_ImplDxvk::Data*) io.BackendRendererUserData;
      bd->FontView = VK_NULL_HANDLE;
      bd->FontImage = VK_NULL_HANDLE;

      ImGui_ImplDxvk::Shutdown();
      m_init = false;
    }

    // Destroy the ImGui and ImPlot context
    ImPlot::DestroyContext(m_plotContext);
    ImGui::DestroyContext(m_context);
  }
  
  void ImGUI::AddTexture(const XXH64_hash_t hash, const Rc<DxvkImageView>& imageView, uint32_t textureFeatureFlags) {
    const std::lock_guard<std::recursive_mutex> lock(g_imguiTextureMapMutex);
    const auto listed = g_imguiTextureMap.find(hash);
    if (listed != g_imguiTextureMap.end() && listed->second.keptKey) {
      // The application has the texture again, so its image takes the place of the kept one.
      removeListedTexture(hash);
    }
    if (g_imguiTextureMap.find(hash) == g_imguiTextureMap.end()) {
      ImGuiTexture texture;
      texture.imageView = imageView; // Hold a refcount
      texture.texID = VK_NULL_HANDLE;
      texture.textureFeatureFlags = textureFeatureFlags;
      g_imguiTextureMap[hash] = texture;
    }
  }

  void ImGUI::ReleaseTexture(const XXH64_hash_t hash) {
    const std::lock_guard<std::recursive_mutex> lock(g_imguiTextureMapMutex);
    if (!RtxOptions::keepTexturesForTagging()) {
      removeListedTexture(hash);
      return;
    }
    const auto listed = g_imguiTextureMap.find(hash);
    if (listed != g_imguiTextureMap.end() && !listed->second.keptKey) {
      listed->second.keptKey = ++g_imguiLastKeptKey;
      g_imguiKeptTextures[listed->second.keptKey] = hash;
    }
  }

  void ImGUI::visitKeptTextures(const std::function<void(const DxvkImage&)>& visit) {
    const std::lock_guard<std::recursive_mutex> lock(g_imguiTextureMapMutex);
    for (const auto& [key, hash] : g_imguiKeptTextures) {
      visit(*g_imguiTextureMap.at(hash).imageView->image());
    }
  }

  void ImGUI::SetFogStates(const fast_unordered_cache<FogState>& fogStates, XXH64_hash_t usedFogHash) {
    const std::lock_guard<std::mutex> lock(g_imguiFogMapMutex);
    g_imguiFogMap = fogStates;
    g_usedFogStateHash = usedFogHash;
  }

  void ImGUI::wndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    fork_hooks::imguiContextPin(m_context, m_plotContext);
    if (m_overlayWin.ptr() != nullptr) {
      m_overlayWin->gameWndProcHandler(hWnd, msg, wParam, lParam);
    } else {
      // Note this is the old method for grabbing keyboard/mouse inputs which relies on hooking
      //  the wndproc from the original game, and sending that data across the x86 -> x64 bridge.  
      //  We see compatibilities in older applications with this approach that are tricky to resolve.
      //  Favour the new approach `useNewGuiInputMethod` when possible.
      ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam);
    }
  }

  ImGUI::VideoMemoryUsage ImGUI::getVideoMemoryUsage() const {
    // Gather runtime vidmem stats
    VkDeviceSize vidmemSize = 0;
    VkDeviceSize vidmemUsedSize = 0;

    DxvkAdapterMemoryInfo memHeapInfo = m_device->adapter()->getMemoryHeapInfo();
    DxvkMemoryAllocator& memoryManager = m_device->getCommon()->memoryManager();
    const VkPhysicalDeviceMemoryProperties& memoryProperties = memoryManager.getMemoryProperties();

    for (uint32_t i = 0; i < memoryProperties.memoryHeapCount; i++) {
      if (memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
        vidmemSize += memHeapInfo.heaps[i].memoryBudget;
        vidmemUsedSize += memHeapInfo.heaps[i].memoryAllocated;
      }
    }

    // Calculate video memory information

    constexpr float bytesPerMebibyte = 1024.f * 1024.f;
    const VkDeviceSize vidmemFreeSize = vidmemSize - std::min(vidmemUsedSize, vidmemSize);
    const float freeVidMemRatio = (float)std::min((double) vidmemFreeSize / (double) vidmemSize, 1.0);

    VideoMemoryUsage usage;
    usage.totalMiB = (float)((double) vidmemSize / bytesPerMebibyte);
    usage.usedMiB = (float)((double) vidmemUsedSize / bytesPerMebibyte);
    usage.freeMiB = (float)((double) vidmemFreeSize / bytesPerMebibyte);

    // Note: Map the range [0.1, 0.6] to [0, 1] and clamp outside it to bias and clamp the green->red color transition more.
    const float remappedFreeVidMemRatio = std::max(std::min(freeVidMemRatio + 0.4f, 1.0f) - 0.5f, 0.0f) * 2.0f;
    usage.barColor = ImVec4{ 1.0f, 1.0f, 1.0f, 1.0f };

    ImGui::ColorConvertHSVtoRGB(
      remappedFreeVidMemRatio * 0.32f, 0.717f, 0.704f,
      usage.barColor.x, usage.barColor.y, usage.barColor.z);
    return usage;
  }

  void ImGUI::showMemoryStats() const {
    if (RtxOptions::Automation::disableDisplayMemoryStatistics()) {
      return;
    }

    const VideoMemoryUsage usage = getVideoMemoryUsage();

#ifdef REMIX_DEVELOPMENT
    ImGui::Text("Video Memory Usage: %.f MiB / %.f MiB (%.f MiB free)", usage.usedMiB, usage.totalMiB, usage.freeMiB);
#else
    // Note: Simplify for end users, free memory is usually not as important to list and can just be observed visually with the graph.
    ImGui::Text("Video Memory Usage: %.f MiB / %.f MiB", usage.usedMiB, usage.totalMiB);
#endif

    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, usage.barColor);
    ImGui::ProgressBar(usage.usedMiB / usage.totalMiB);
    ImGui::PopStyleColor();

    ImGui::TextWrapped("%s dynamically uses available VRAM to maximize texture quality.", productName().c_str());

    ImGui::Dummy(ImVec2 { 4, 0 });
  }

  void ImGUI::showMemoryReport() const {
    RtxMemoryReport& report = m_device->getCommon()->metaMemoryReport();
    const RtxMemoryReport::Figures figures = report.figures();
    const auto mb = [] (uint64_t bytes) { return (unsigned long long) ((bytes + (1u << 19)) >> 20); };

    ImGui::Text("Video memory: %llu of %llu MB in use, %llu MB of that is free inside Remix's memory blocks",
                mb(figures.videoMemoryUsedBytes), mb(figures.videoMemoryBudgetBytes), mb(figures.unusedBlockBytes));
    ImGui::Text("System memory: this process uses %llu MB, %llu MB are free",
                mb(figures.processSystemMemoryBytes), mb(figures.availableSystemMemoryBytes));

    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable("##memoryContents", 5, flags)) {
      const char* kHeaders[] = { "Content", "Video Memory", "Unused, Kept for Later", "In System Memory for Lack of Room", "Left Out for Lack of Room" };
      for (const char* header : kHeaders) {
        ImGui::TableSetupColumn(header);
      }
      ImGui::TableHeadersRow();
      for (uint32_t c = DxvkMemoryStats::Category::First; c <= DxvkMemoryStats::Category::Last; c++) {
        const RtxMemoryReport::Content& content = figures.contents[c];
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted(RtxMemoryReport::contentName(DxvkMemoryStats::Category(c)));
        ImGui::TableNextColumn(); ImGui::Text("%llu MB", mb(content.videoMemoryBytes));
        ImGui::TableNextColumn(); ImGui::Text("%llu MB", mb(content.keptBytes));
        ImGui::TableNextColumn(); ImGui::Text("%llu MB", mb(content.displacedBytes));
        ImGui::TableNextColumn(); ImGui::Text("%llu times", (unsigned long long) content.refusedCount);
      }
      ImGui::EndTable();
    }

    if (!figures.isComplete) {
      ImGui::TextUnformatted("Counting what is still in use...");
    }
    const auto showAmount = [&] (const char* what, const RtxMemoryReport::Amount& amount) {
      ImGui::BulletText("%s: %u (%llu MB)", what, amount.count, mb(amount.bytes));
    };
    ImGui::TextUnformatted("Released by the game, but still taking memory:");
    showAmount("Textures", figures.releasedImages);
    ImGui::Indent();
    showAmount("Named by API materials", figures.releasedImagesInMaterials);
    showAmount("Kept for tagging (Preserve discarded textures)", figures.releasedImagesForTagging);
    ImGui::Unindent();
    showAmount("D3D11 textures that only an import token keeps", figures.releasedImportTextures);
    ImGui::TextUnformatted("Made through the Remix API and unused for 5 minutes:");
    showAmount("Meshes", figures.unusedMeshes);
    ImGui::BulletText("Materials: %u", figures.unusedMaterials.count);
    showAmount("Textures", figures.unusedTextures);
    if (figures.keepsOutOfView) {
      ImGui::Text("Kept for a quick return because it is only out of view: %llu MB. It goes first when memory runs short.", mb(figures.outOfViewBytes));
      ImGui::BulletText("Went so far: %llu objects, of which %llu (%llu MB) were needed again within a minute", (unsigned long long) figures.outOfView.drops,
                        (unsigned long long) figures.outOfView.returns, mb(figures.outOfView.returnedBytes));
    }
    ImGui::Text("Derived textures dropped: %llu, of which made again soon after: %llu",
                (unsigned long long) figures.droppedCount, (unsigned long long) figures.returnedCount);
    if (ImGui::Button("Write to Log##memoryReport")) {
      report.requestLog();
    }
  }

  void ImGUI::showAllocatorChunks() const {
    DxvkMemoryAllocator& allocator = m_device->getCommon()->memoryManager();
    const VkPhysicalDeviceMemoryProperties& props = allocator.getMemoryProperties();
    const DxvkMemoryAllocator::AllocTotals totals = allocator.getAllocTotals();
    const auto mib = [] (VkDeviceSize bytes) { return (unsigned long long) (bytes >> 20); };

    ImGui::Text("vkAllocateMemory: %llu calls, %.1f ms in total, longest %.2f ms",
                (unsigned long long) totals.calls, totals.totalMs, totals.maxMs);
    ImGui::Text("Chunks made %llu, freed %llu", (unsigned long long) totals.chunksMade, (unsigned long long) totals.chunksFreed);

    // Each row is one chunk class of one memory type. Memory outside chunks is dedicated allocations.
    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##allocatorChunks", 10, flags)) {
      return;
    }
    const char* kHeaders[] = { "Type", "Class", "Chunks", "Empty", "Draining", "Chunk MiB", "Used MiB", "Free MiB", "Free % of Used", "Largest Free MiB" };
    for (const char* header : kHeaders) {
      ImGui::TableSetupColumn(header);
    }
    ImGui::TableHeadersRow();

    for (uint32_t typeId = 0; typeId < props.memoryTypeCount; typeId++) {
      const DxvkMemoryAllocator::ChunkUsage usage = allocator.getChunkUsageOfType(typeId);
      if (usage.chunkCount == 0) {
        continue;
      }
      const VkMemoryPropertyFlags typeFlags = props.memoryTypes[typeId].propertyFlags;
      const char* kind = (typeFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
        ? ((typeFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ? "device, mapped" : "device")
        : "system";
      for (uint32_t p = 0; p < uint32_t(DxvkMemoryAllocator::ChunkPool::Count); p++) {
        const DxvkMemoryAllocator::PoolUsage& pool = usage.pools[p];
        if (pool.chunkCount == 0) {
          continue;
        }
        const VkDeviceSize used = pool.chunkBytes - pool.freeBytes;
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::Text("%u (%s)", typeId, kind);
        ImGui::TableNextColumn(); ImGui::TextUnformatted(DxvkMemoryAllocator::chunkPoolName(DxvkMemoryAllocator::ChunkPool(p)));
        ImGui::TableNextColumn(); ImGui::Text("%u", pool.chunkCount);
        ImGui::TableNextColumn(); ImGui::Text("%u", pool.emptyChunkCount);
        ImGui::TableNextColumn(); ImGui::Text("%u", pool.drainingCount);
        ImGui::TableNextColumn(); ImGui::Text("%llu", mib(pool.chunkBytes));
        ImGui::TableNextColumn(); ImGui::Text("%llu", mib(used));
        ImGui::TableNextColumn(); ImGui::Text("%llu", mib(pool.freeBytes));
        ImGui::TableNextColumn(); ImGui::Text("%.1f", used ? 100.0 * double(pool.freeBytes) / double(used) : 0.0);
        ImGui::TableNextColumn(); ImGui::Text("%llu", mib(pool.largestFreeSlice));
      }
    }
    ImGui::EndTable();
  }

  void ImGUI::switchMenu(UIType type, bool force) {
    UIType oldType = RtxOptions::showUI();
    if (oldType == type && !force) {
      return;
    }
    
    if (type == UIType::None) {
      onCloseMenus();
    } else {
      onOpenMenus();
    }

    {
      // Target user layer for UI state changes (this is a user preference)
      RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::User);
      RtxOptions::showUI.setDeferred(type);
    }
  }
  
  void ImGUI::showMaterialOptions() {
    if (RemixGui::CollapsingHeader("Material Options (optional)", collapsingHeaderClosedFlags)) {
      ImGui::Indent();

      if (RemixGui::CollapsingHeader("Legacy Material Defaults", collapsingHeaderFlags)) {
        ImGui::Indent();

        RemixGui::Checkbox("Use Albedo/Opacity Texture (if present)", &LegacyMaterialDefaults::useAlbedoTextureIfPresentObject());
        RemixGui::Checkbox("Ignore Texture Alpha Channel", &LegacyMaterialDefaults::ignoreAlphaChannelObject());
        RemixGui::ColorEdit3("Albedo", &LegacyMaterialDefaults::albedoConstantObject());
        RemixGui::DragFloat("Opacity", &LegacyMaterialDefaults::opacityConstantObject(), 0.01f, 0.f, 1.f);
        RemixGui::ColorEdit3("Emissive Color", &LegacyMaterialDefaults::emissiveColorConstantObject());
        RemixGui::DragFloat("Emissive Intensity", &LegacyMaterialDefaults::emissiveIntensityObject(), 0.01f, 0.01f, FLT_MAX, "%.3f", sliderFlags);
        RemixGui::DragFloat("Roughness", &LegacyMaterialDefaults::roughnessConstantObject(), 0.01f, 0.02f, 1.f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Metallic", &LegacyMaterialDefaults::metallicConstantObject(), 0.01f, 0.0f, 1.f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Anisotropy", &LegacyMaterialDefaults::anisotropyObject(), 0.01f, -1.0f, 1.f, "%.3f", sliderFlags);

        // NV-DXVK start: Fresnel defaults apply only to legacy materials.
        RemixGui::SliderFloat("Specular Level", &LegacyMaterialDefaults::specularLevelObject(), 0.0f, 1.f, "%.3f", sliderFlags);
        RemixGui::SliderFloat("Fresnel Grazing (f90)", &LegacyMaterialDefaults::fresnelGrazingObject(), 0.0f, 1.f, "%.3f", sliderFlags);
        RemixGui::Checkbox("Apply to API and Replacement Materials", &LegacyMaterialDefaults::applyToApiMaterialsObject());
        // NV-DXVK end

        ImGui::Unindent();
      }

      if (RemixGui::CollapsingHeader("PBR Material Modifiers", collapsingHeaderFlags)) {
        ImGui::Indent();

        if (RemixGui::CollapsingHeader("Opaque", collapsingHeaderFlags)) {
          ImGui::Indent();

          RemixGui::SliderFloat("Albedo Scale", &OpaqueMaterialOptions::albedoScaleObject(), 0.0f, 1.f, "%.3f", sliderFlags);
          RemixGui::SliderFloat("Albedo Bias", &OpaqueMaterialOptions::albedoBiasObject(), -1.0f, 1.f, "%.3f", sliderFlags);
          RemixGui::SliderFloat("Metallic Scale", &OpaqueMaterialOptions::metallicScaleObject(), 0.0f, 1.f, "%.3f", sliderFlags);
          RemixGui::SliderFloat("Metallic Bias", &OpaqueMaterialOptions::metallicBiasObject(), -1.0f, 1.f, "%.3f", sliderFlags);
          RemixGui::SliderFloat("Roughness Scale", &OpaqueMaterialOptions::roughnessScaleObject(), 0.0f, 1.f, "%.3f", sliderFlags);
          RemixGui::SliderFloat("Roughness Bias", &OpaqueMaterialOptions::roughnessBiasObject(), -1.0f, 1.f, "%.3f", sliderFlags);
          RemixGui::DragFloat("Hair Cards Mip Bias", &RtxOptions::hairCardMipBiasObject(), 0.25f, -32.0f, 16.0f, "%.2f", sliderFlags);
          RemixGui::DragFloat("Hair Cards Roughness Scale", &RtxOptions::hairCardRoughnessScaleObject(), 0.01f, 0.0f, 4.0f, "%.3f", sliderFlags);
          RemixGui::SliderFloat("Normal Strength##1", &OpaqueMaterialOptions::normalIntensityObject(), -10.0f, 10.f, "%.3f", sliderFlags);

          RemixGui::Checkbox("Enable dual-layer animated water normal for Opaque", &OpaqueMaterialOptions::layeredWaterNormalEnableObject());

          if (OpaqueMaterialOptions::layeredWaterNormalEnable()) {
            ImGui::TextWrapped("Animated water with Opaque material is dependent on the original draw call animating using a texture transform.");
            RemixGui::SliderFloat2("Layered Motion Direction", &OpaqueMaterialOptions::layeredWaterNormalMotionObject(), -1.0f, 1.0f, "%.3f", sliderFlags);
            RemixGui::SliderFloat("Layered Motion Scale", &OpaqueMaterialOptions::layeredWaterNormalMotionScaleObject(), -10.0f, 10.0f, "%.3f", sliderFlags);
            RemixGui::SliderFloat("LOD bias", &OpaqueMaterialOptions::layeredWaterNormalLodBiasObject(), 0.0f, 16.0f, "%.3f", sliderFlags);
          }

          RemixGui::Checkbox("Hide Texture Repetition", &HexTilingOptions::enableObject());

          if (HexTilingOptions::enable()) {
            ImGui::Indent();
            ImGui::TextWrapped("Applies to the textures tagged \"Hide Texture Repetition\" in Step 1: Categorize Textures of the Game Setup tab. "
                               "Good for ground, rock and dirt. Bricks, planks and tiles would look broken.");
            RemixGui::DragFloat("Patch Size (texture repeats)", &HexTilingOptions::cellSizeObject(), 0.01f, 0.1f, 10.0f, "%.2f", sliderFlags);
            RemixGui::DragFloat("Patch Border Sharpness", &HexTilingOptions::blendSharpnessObject(), 0.1f, 1.0f, 64.0f, "%.1f", sliderFlags);
            RemixGui::DragFloat("Height Map Decides Borders", &HexTilingOptions::heightInfluenceObject(), 0.1f, 0.0f, 63.0f, "%.1f", sliderFlags);
            RemixGui::Checkbox("Turn Patches Randomly", &HexTilingOptions::enableRotationObject());
            RemixGui::Checkbox("Smooth Patch Borders (less noise)", &HexTilingOptions::blendPrimarySurfacesObject());
            ImGui::Unindent();
          }

          ImGui::Unindent();
        }

        if (RemixGui::CollapsingHeader("Translucent", collapsingHeaderFlags)) {
          ImGui::Indent();

          RemixGui::SliderFloat("Transmit. Color Scale", &TranslucentMaterialOptions::transmittanceColorScaleObject(), 0.0f, 1.f, "%.3f", sliderFlags);
          RemixGui::SliderFloat("Transmit. Color Bias", &TranslucentMaterialOptions::transmittanceColorBiasObject(), -1.0f, 1.f, "%.3f", sliderFlags);
          RemixGui::SliderFloat("Normal Strength##2", &TranslucentMaterialOptions::normalIntensityObject(), -10.0f, 10.f, "%.3f", sliderFlags);
          RemixGui::DragFloat("IOR Scale", &TranslucentMaterialOptions::refractiveIndexScaleObject(), 0.01f, 0.1f, 3.0f);

          RemixGui::Checkbox("Enable dual-layer animated water normal for Translucent", &TranslucentMaterialOptions::animatedWaterEnableObject());
          if (TranslucentMaterialOptions::animatedWaterEnable()) {
            ImGui::TextWrapped("Animated water with Translucent materials will animate using Remix animation time.");

            RemixGui::SliderFloat2("Primary Texcoord Velocity", &TranslucentMaterialOptions::animatedWaterPrimaryNormalMotionObject(), -0.5f, 0.5f, "%.3f", sliderFlags);
            RemixGui::SliderFloat2("Secondary Normal Texcoord Velocity", &TranslucentMaterialOptions::animatedWaterSecondaryNormalMotionObject(), -0.5f, 0.5f, "%.3f", sliderFlags);
            RemixGui::SliderFloat("Secondary Normal LOD bias", &TranslucentMaterialOptions::animatedWaterSecondaryNormalLodBiasObject(), 0.0f, 16.0f, "%.3f", sliderFlags);
            RemixGui::SliderFloat("Secondary Normal UV Scale", &TranslucentMaterialOptions::animatedWaterSecondaryNormalScaleObject(), 0.05f, 8.0f, "%.3f", sliderFlags);
          }
          ImGui::Unindent();
        }

        ImGui::Unindent();
      }

      if (RemixGui::CollapsingHeader("PBR Material Overrides", collapsingHeaderClosedFlags)) {
        ImGui::Indent();

        if (RemixGui::CollapsingHeader("Opaque", collapsingHeaderFlags)) {
          ImGui::Indent();

          RemixGui::Checkbox("Enable Thin-Film Layer", &OpaqueMaterialOptions::enableThinFilmOverrideObject());

          if (OpaqueMaterialOptions::enableThinFilmOverride()) {
            RemixGui::SliderFloat("Thin Film Thickness", &OpaqueMaterialOptions::thinFilmThicknessOverrideObject(), 0.0f, OPAQUE_SURFACE_MATERIAL_THIN_FILM_MAX_THICKNESS, "%.1f nm", sliderFlags);
          }

          ImGui::Unindent();
        }

        if (RemixGui::CollapsingHeader("Translucent", collapsingHeaderFlags)) {
          ImGui::Indent();

          RemixGui::Checkbox("Enable Diffuse Layer", &TranslucentMaterialOptions::enableDiffuseLayerOverrideObject());

          ImGui::Unindent();
        }

        ImGui::Unindent();
      }

      ImGui::Unindent();
    }
  }

  void ImGUI::processHotkeys() {
    auto& io = ImGui::GetIO();

    if (checkHotkeyState(RtxOptions::remixMenuKeyBinds())) {
      if(RtxOptions::defaultToAdvancedUI()) {
        switchMenu(RtxOptions::showUI() != UIType::None ? UIType::None : UIType::Advanced);
      } else {
        switchMenu(RtxOptions::showUI() != UIType::None ? UIType::None : UIType::Basic);
      }
    } else if (m_escClosesMenu && ImGui::IsKeyPressed(ImGui::GetKeyIndex(ImGuiKey_Escape), false)) {
      // ESC on the first-use guide counts as "Never Show This Again".
      if (RtxOptions::showUI() == UIType::FirstUseGuide) {
        ImGuiFirstUseGuide::neverShowAgain();
      }
      switchMenu(UIType::None);
    }

    if (checkHotkeyState(RtxOptions::dxvkHudToggleKeyBinds())) {
      RtxOptions::showDxvkHud.setDeferred(!RtxOptions::showDxvkHud());
    }

    m_device->getCommon()->metaScreenshot().processHotkeys();

    // Toggle ImGUI mouse cursor. Alt-Del
    if (io.KeyAlt && ImGui::IsKeyPressed(ImGui::GetKeyIndex(ImGuiKey_Delete))) {
      RtxOptions::showUICursor.setDeferred(!RtxOptions::showUICursor());
    }

    // Toggle input blocking. Alt-Backspace
    if (io.KeyAlt && ImGui::IsKeyPressed(ImGui::GetKeyIndex(ImGuiKey_Backspace))) {
      RtxOptions::blockInputToGameInUI.setDeferred(!RtxOptions::blockInputToGameInUI());
    }
  }

  void ImGUI::hideSystemCursor() {
    for (; m_uiCursorShows > 0; --m_uiCursorShows) {
      ShowCursor(FALSE);
    }
    // ShowCursor reports the display count only by changing it. The UI hides until the count is below zero, then gives
    // back the extra hides, so the count settles at -1 while it stays hidden, or at the game's own lower value.
    int count = 0;
    do {
      count = ShowCursor(FALSE);
      ++m_uiCursorHides;
    } while (count >= 0);
    while (count < -1 && m_uiCursorHides > 0) {
      count = ShowCursor(TRUE);
      --m_uiCursorHides;
    }
  }

  void ImGUI::showSystemCursor() {
    for (; m_uiCursorHides > 0; --m_uiCursorHides) {
      ShowCursor(TRUE);
    }
    // The same settling as in hideSystemCursor, with the count held at 0 or the game's own higher value.
    int count = 0;
    do {
      count = ShowCursor(TRUE);
      ++m_uiCursorShows;
    } while (count < 0);
    while (count > 0 && m_uiCursorShows > 0) {
      count = ShowCursor(FALSE);
      --m_uiCursorShows;
    }
  }

  void ImGUI::restoreSystemCursor() {
    // Only the UI's own ShowCursor calls are undone, so a game that hides its cursor keeps it hidden.
    for (; m_uiCursorHides > 0; --m_uiCursorHides) {
      ShowCursor(TRUE);
    }
    for (; m_uiCursorShows > 0; --m_uiCursorShows) {
      ShowCursor(FALSE);
    }
  }

  void ImGUI::update(const Rc<DxvkContext>& ctx) {
    processHotkeys();
    RtFreeCamera& freeCamera = ctx->getCommonObjects()->getSceneManager().getCameraManager().getFreeCamera();
    updateFreeCameraInput(freeCamera);
    updateQuickActions(ctx);

    m_splash->update(m_largeFont);

    m_about->update(ctx);
    
    m_capture->update(ctx);

    showDebugVisualizations(ctx);

    // On first frame, check if the first-use guide should be shown (overrides loaded showUI).
    {
      static bool s_firstUseChecked = false;
      if (!s_firstUseChecked) {
        s_firstUseChecked = true;
        if (ImGuiFirstUseGuide::shouldShow()) {
          switchMenu(UIType::FirstUseGuide);
        }
      }
    }

    if (!hidesInterface()) {
      freeCamera.showGuides();
    }

    const auto showUI = hidesInterface() ? UIType::None : RtxOptions::showUI();
    if (showUI == UIType::Advanced) {
      showMainMenu(ctx);

      // Uncomment to see the ImGUI demo, good reference!  Also, need to undefine IMGUI_DISABLE_DEMO_WINDOWS (in "imconfig.h")
      //ImGui::ShowDemoWindow();
    } else if (showUI == UIType::Basic) {
      showUserMenu(ctx);
    } else if (showUI == UIType::FirstUseGuide) {
      if (m_firstUseGuide->show(m_boldFont)) {
        switchMenu(UIType::None);
      }
    }
    
    // The graphics settings menu and the first use guide cover the game, so the camera window waits behind them.
    const bool showsCameraWindow = freeCamera.isWindowOpen() && (showUI == UIType::None || showUI == UIType::Advanced);
    if (showsCameraWindow) {
      switch (freeCamera.showWindow(showUI == UIType::Advanced, m_device->getCommon()->metaScreenshot())) {
      case RtFreeCamera::MenuRequest::Show: switchMenu(UIType::Advanced); break;
      case RtFreeCamera::MenuRequest::Hide: switchMenu(UIType::None); break;
      case RtFreeCamera::MenuRequest::None: break;
      }
    }

    // Render any blocked edit popup warnings
    RemixGui::RenderRtxOptionBlockedEditPopup();

    // Note: Only display the latency stats window when the Advanced UI is active as the Basic UI acts as a modal which blocks other
    // windows from being interacted with.
    if (showUI == UIType::Advanced && m_reflexLatencyStatsOpen) {
      showReflexLatencyStats();
    }

    // The Weather Presets window stays open while the user moves around the developer menu.
    if (showUI == UIType::Advanced) {
      showWeatherPresetWindow(ctx.ptr());
    }

    if (freeCamera.holdsMouse()) {
      ImGui::GetIO().MouseDrawCursor = false;
      hideSystemCursor();
    } else if (showUI == UIType::None && !showsCameraWindow) {
      ImGui::CloseCurrentPopup();
      ImGui::GetIO().MouseDrawCursor = false;
      restoreSystemCursor();
    } else {
      // The software cursor replaces the system cursor only over the game window, so the process's other windows, such
      // as a tool's control panel, keep their cursor.
      POINT position {};
      const HWND hovered = GetCursorPos(&position) ? WindowFromPoint(position) : nullptr;
      const bool overGame = hovered != nullptr && (hovered == m_gameHwnd || GetAncestor(hovered, GA_ROOT) == m_gameHwnd);
      if (RtxOptions::showUICursor() && overGame) {
        ImGui::GetIO().MouseDrawCursor = true;
        hideSystemCursor();
      } else if (RtxOptions::showUICursor()) {
        ImGui::GetIO().MouseDrawCursor = false;
        restoreSystemCursor();
      } else {
        ImGui::GetIO().MouseDrawCursor = false;
        showSystemCursor();
      }
    }

    showShaderPrewarmScreen(ctx);
    updateGameInputHold(freeCamera);

    showHudMessages(ctx);
    showZoneOutlines(ctx);

    // The notice draws in the user menu's font, at the size the menu would pick for this output.
    const float noticeScale = std::max(1.0f, ImGui::GetMainViewport()->Size.y / 1080.0f);
    if (!hidesInterface()) {
      FaultNotice::showToast(getUserMenuFont((largeUiMode() ? 24.0f : 18.0f) * noticeScale), showUI != UIType::None);
    }

#ifdef REMIX_DEVELOPMENT
    // Show visual indicator when crash hotkeys are armed (one option arms both CPU and GPU crash hotkeys)
    if (RtxOptions::enableCrashHotkey()) {
      const auto crashHotkeyStr = buildKeyBindDescriptorStringForDisplay(RtxOptions::crashHotkey());
      const auto gpuCrashHotkeyStr = buildKeyBindDescriptorStringForDisplay(RtxOptions::gpuCrashHotkey());
      const auto warningText = str::format("!! CRASH HOTKEYS ARMED (", crashHotkeyStr, " = CPU crash, ", gpuCrashHotkeyStr, " = GPU crash) !!");
      const ImVec2 textSize = ImGui::CalcTextSize(warningText.c_str());
      const ImGuiViewport* viewport = ImGui::GetMainViewport();
      const ImVec2 textPos(viewport->Size.x - textSize.x - 10.0f, 10.0f);
      ImGui::GetForegroundDrawList()->AddText(textPos, IM_COL32(255, 50, 50, 255), warningText.c_str());
    }
#endif

    ImGui::Render();
  }

  void ImGUI::openCameraWindow(RtFreeCamera& freeCamera) {
    freeCamera.openWindow();
    switchMenu(UIType::None);
  }

  void ImGUI::updateFreeCameraInput(RtFreeCamera& freeCamera) {
    if (RtFreeCamera::isKeyPressed(RtFreeCamera::keyToggleWindow())) {
      if (freeCamera.isWindowOpen()) {
        freeCamera.closeWindow();
      } else {
        openCameraWindow(freeCamera);
      }
    }

    RtFreeCamera::WindowInput window;
    window.menuOpen = RtxOptions::showUI() != UIType::None;
    // Opening a menu shows everything again.
    if (freeCamera.isInterfaceHidden() && window.menuOpen && !m_wasMenuOpen) {
      freeCamera.showInterface();
    }
    m_wasMenuOpen = window.menuOpen;
    window.paused = m_prewarmScreenActive;
    if (m_overlayWin.ptr() != nullptr) {
      window.gameInForeground = m_overlayWin->isOurForeground();
      window.hasRawMouse = m_overlayWin->takeRawMouseMovement(window.rawMouseRight, window.rawMouseDown);
    } else {
      window.gameInForeground = GetForegroundWindow() == m_gameHwnd;
    }
    freeCamera.readInput(window);

    if (m_hidesInterface.exchange(freeCamera.isInterfaceHidden(), std::memory_order_relaxed) != freeCamera.isInterfaceHidden()) {
      if (freeCamera.isInterfaceHidden()) {
        m_menuBeforeHiding = RtxOptions::showUI();
        switchMenu(UIType::None);
      } else if (!window.menuOpen) {
        switchMenu(m_menuBeforeHiding);
      }
    }

    // The cursor itself turns the camera when there is no raw input, so it is left alone then.
    if (freeCamera.holdsMouse() && !freeCamera.isLooking() && window.hasRawMouse) {
      keepCursorInWindow();
    }

    // The cursor comes back where the right mouse button was pressed.
    if (freeCamera.isLooking() && !m_lookCursor.has_value()) {
      POINT cursor {};
      if (GetCursorPos(&cursor)) {
        m_lookCursor = cursor;
      }
    } else if (m_lookCursor.has_value() && (!freeCamera.isLooking() || window.hasRawMouse)) {
      if (window.gameInForeground) {
        SetCursorPos(m_lookCursor->x, m_lookCursor->y);
      }
      if (!freeCamera.isLooking()) {
        m_lookCursor.reset();
      }
    }
  }

  void ImGUI::keepCursorInWindow() {
    RECT client {};
    POINT cursor {};
    if (!GetClientRect(m_gameHwnd, &client) || !GetCursorPos(&cursor)) {
      return;
    }
    POINT center { client.right / 2, client.bottom / 2 };
    ClientToScreen(m_gameHwnd, &center);
    if (std::abs(cursor.x - center.x) > client.right / 4 || std::abs(cursor.y - center.y) > client.bottom / 4) {
      SetCursorPos(center.x, center.y);
    }
  }

  void ImGUI::updateGameInputHold(const RtFreeCamera& freeCamera) {
    const bool menuHolds = RtxOptions::blockInputToGameInUI() &&
                           (RtxOptions::showUI() != UIType::None || freeCamera.isWindowOpen());
    const bool holds = m_prewarmScreenActive || menuHolds || freeCamera.holdsGameInput();
    if (m_holdsGameInput.exchange(holds, std::memory_order_relaxed) != holds) {
      // The bridge client holds back the game's keyboard and mouse input while the UI is active.
      BridgeMessageChannel::get().send("UWM_REMIX_UIACTIVE_MSG", holds ? 1 : 0, 0);
    }
  }

  void ImGUI::updateQuickActions(const Rc<DxvkContext>& ctx) {
#ifdef REMIX_DEVELOPMENT
    enum RtxQuickAction : uint32_t {
      kOriginal = 0,
      kRtxOnEnhanced,
      kRtxOn,
      kCount
    };

    auto common = ctx->getCommonObjects();
    static RtxQuickAction sQuickAction = common->getSceneManager().hasAnyMods() ? RtxQuickAction::kRtxOnEnhanced : RtxQuickAction::kRtxOn;

    if (ImGui::IsKeyPressed(ImGui::GetKeyIndex(ImGuiKey_KeypadAdd))) {
      sQuickAction = (RtxQuickAction) ((sQuickAction + 1) % RtxQuickAction::kCount);

      // Skip "RTX On Enhanced" if no mods are present — the mode would be identical to plain RTX On
      if(!common->getSceneManager().hasAnyMods() && sQuickAction == RtxQuickAction::kRtxOnEnhanced)
        sQuickAction = (RtxQuickAction) ((sQuickAction + 1) % RtxQuickAction::kCount);

      switch (sQuickAction) {
      case RtxQuickAction::kOriginal:
        RtxOptions::enableRaytracing.setDeferred(false);
        RtxOptions::enableReplacementLights.setDeferred(false);
        RtxOptions::enableReplacementMaterials.setDeferred(false);
        RtxOptions::enableReplacementMeshes.setDeferred(false);
        break;
      case RtxQuickAction::kRtxOnEnhanced:
        RtxOptions::enableRaytracing.setDeferred(true);
        RtxOptions::enableReplacementLights.setDeferred(true);
        RtxOptions::enableReplacementMaterials.setDeferred(true);
        RtxOptions::enableReplacementMeshes.setDeferred(true);
        break;
      case RtxQuickAction::kRtxOn:
        RtxOptions::enableRaytracing.setDeferred(true);
        RtxOptions::enableReplacementLights.setDeferred(false);
        RtxOptions::enableReplacementMaterials.setDeferred(false);
        RtxOptions::enableReplacementMeshes.setDeferred(false);
        break;
      case RtxQuickAction::kCount:
        assert(false && "invalid RtxQuickAction::kCount in ImGUI::updateQuickActions");
        break;
      }
    }
#endif
  }


  namespace {
    // Opens the file's folder in Explorer with the file selected.
    void showFileInExplorer(const std::wstring& file) {
      WCHAR windowsDir[MAX_PATH] = {};
      GetWindowsDirectoryW(windowsDir, MAX_PATH);
      const std::wstring explorer = std::wstring(windowsDir) + L"\\explorer.exe";
      std::wstring commandLine = L"\"" + explorer + L"\" /select,\"" + file + L"\"";

      STARTUPINFOW startupInfo = { sizeof(startupInfo) };
      PROCESS_INFORMATION processInfo = {};
      if (CreateProcessW(explorer.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                         &startupInfo, &processInfo)) {
        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);
      } else {
        Logger::warn(str::format("[Log] Could not open a folder in Explorer, error ", GetLastError(), "."));
      }
    }
  }

  std::string ImGUI::reportFilePath() {
    return reportFile();
  }

  void ImGUI::showLogFolder(bool withReportHelp) {
    if (withReportHelp) {
      if (logHelpText().empty()) {
        ImGui::TextWrapped("Send the log files below with a bug report.");
      } else {
        ImGui::TextWrapped("%s", logHelpText().c_str());
      }

      const std::string& report = reportFile();
      if (!report.empty()) {
        if (ImGui::Button("Show Report File")) {
          showFileInExplorer(str::tows(report.c_str()));
        }
        RemixGui::SetTooltipToLastWidgetOnHover("Opens the folder of the newest report file, with the file selected.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Copy Path##report")) {
          ImGui::SetClipboardText(report.c_str());
        }
        RemixGui::SetTooltipToLastWidgetOnHover("Copies the newest report file's full path to the clipboard.");
        const std::string reportName = str::fromws(std::filesystem::path(str::tows(report.c_str())).filename().c_str());
        ImGui::TextWrapped("Newest report: %s", reportName.c_str());
      }
    }

    // The path comes from the log file's own handle, so it is the real folder even under a virtual file system.
    // Explorer is not redirected by such a file system, so it must be given that real path.
    const std::wstring& logFile = Logger::realFilePath();

    ImGui::BeginDisabled(logFile.empty());
    if (ImGui::Button("Open Log Folder")) {
      showFileInExplorer(logFile);
    }
    ImGui::EndDisabled();
    RemixGui::SetTooltipToLastWidgetOnHover("Opens the folder that holds the log files, with the current log selected.");

    if (logFile.empty()) {
      ImGui::TextWrapped("No log file is being written.");
      return;
    }

    const std::string folder = str::fromws(std::filesystem::path(logFile).parent_path().c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy Path##logFolder")) {
      ImGui::SetClipboardText(folder.c_str());
    }
    RemixGui::SetTooltipToLastWidgetOnHover("Copies the log folder's path to the clipboard.");
    ImGui::TextWrapped("Log folder: %s", folder.c_str());
    if (Logger::virtualFileSystemActive()) {
      ImGui::TextWrapped("A mod manager's virtual file system is active. The logs are in the folder above, which can be "
                         "outside the game folder.");
    }
  }

  void ImGUI::showDebugVisualizations(const Rc<DxvkContext>& ctx) {
    auto common = ctx->getCommonObjects();
    common->getSceneManager().getLightManager().showImguiDebugVisualization();
  }

  void ImGUI::showMainMenu(const Rc<DxvkContext>& ctx) {
    // Target rtx.conf layer for developer menu changes
    RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::User);

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(m_windowOnRight ? viewport->Size.x - m_windowWidth : 0.f, viewport->Pos.y));
    ImGui::SetNextWindowSize(ImVec2(m_windowWidth, viewport->Size.y));

    // Remember switch state first, the switch UI when the curent window is finished.
    int switchUI = -1;
    bool advancedMenuOpen = RtxOptions::showUI() == UIType::Advanced;

    // The window ID after "###" stays fixed, so the title can follow the product name.
    const std::string developerMenuTitle = str::format(productName(), " Developer Menu###RTX Remix Developer Menu");
    if (ImGui::Begin(developerMenuTitle.c_str(), &advancedMenuOpen, windowFlags)) {
      // Begin handles window resize so this is fine. Do not set m_windowWidth after tabs so that tabs can modify the width
      m_windowWidth = ImGui::GetWindowWidth();

      if (ImGui::Button("Graphics Settings Menu", ImVec2(ImGui::GetContentRegionAvail().x * 0.5f, 0))) {
        switchUI = (int) UIType::Basic;
      }

      ImGui::SameLine();
      RemixGui::Checkbox("Default Menu", &RtxOptions::defaultToAdvancedUIObject());
      
      RemixGui::Separator();

      // The search results replace the tabs while the search field holds a search.
      const bool isSearching = m_optionSearch.show();

      const static ImGuiTabBarFlags tab_bar_flags = ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_NoCloseWithMiddleMouseButton;
      const static ImGuiTabItemFlags tab_item_flags = ImGuiTabItemFlags_NoCloseWithMiddleMouseButton;

      // Tab Bar
      if (!isSearching && ImGui::BeginTabBar("Developer Tabs", tab_bar_flags)) {
        for (int n = 0; n < kTab_Count; n++) {
          // Only surface the Plugin tab when an external wrapper has registered a draw callback.
          if (n == kTab_Wrapper && !remixapi_imgui_HasDrawCallback()) {
            continue;
          }
          // Only surface Host Settings once a host has registered one.
          if (n == kTab_HostSettings && host_settings::empty()) {
            continue;
          }
          auto tabItemFlags = tab_item_flags;
          if(n == m_triggerTab) {
            tabItemFlags |= ImGuiTabItemFlags_SetSelected;
            m_triggerTab = kTab_Count;
          }
          if (ImGui::BeginTabItem(tabNames[n], nullptr, tabItemFlags)) {
            const Tabs tab = (Tabs) n;
            switch (tab) {
            case kTab_Rendering:
              showRenderingSettings(ctx);
              break;
            case kTab_HostSettings:
              host_settings::showImguiTab();
              break;
            case kTab_Setup:
              showSetupWindow(ctx);
              break;
            case kTab_Enhancements:
              showEnhancementsWindow(ctx);
              break;
            case kTab_About:
              m_about->show(ctx);
              break;
            case kTab_Development:
              showDevelopmentSettings(ctx);
              break;
            case kTab_Wrapper:
              fork_hooks::wrapperTabDraw();
              break;
            case kTab_Count:
              assert(false && "kTab_Count hit in ImGUI::showMainMenu");
              break;
            }
            m_curTab = tab;
            ImGui::EndTabItem();
          }
        }

        if (ImGui::TabItemButton(m_windowOnRight ? "<<" : ">>")) {
          m_windowOnRight = !m_windowOnRight;
        }

        ImGui::EndTabBar();
      }
    }

    ImGui::Dummy(ImVec2(0, 2));
    RemixGui::Separator();
    ImGui::Dummy(ImVec2(0, 2));

    // Get layer pointers and check for unsaved changes
    RtxOptionLayer* rtxConfLayer = RtxOptionLayer::getRtxConfLayer();
    RtxOptionLayer* userLayer = const_cast<RtxOptionLayer*>(RtxOptionLayer::getUserLayer());
    const bool rtxHasUnsaved = rtxConfLayer && rtxConfLayer->hasUnsavedChanges();
    const bool userHasUnsaved = userLayer && userLayer->hasUnsavedChanges();
    
    // ============================================================================
    // Settings Management Section
    // ============================================================================
    if (RemixGui::CollapsingHeader("Settings Management", ImGuiTreeNodeFlags_DefaultOpen)) {

      // --- User Config Layer (higher priority, shown first) ---
      ImGui::Text("User Settings (user.conf):");
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Your personal preferences. Saved to `user.conf`.\n"
          "This includes graphics preset choices, direct graphics settings,\n"
          "and other per-user preferences like UI configuration.");
      }
      if (userHasUnsaved) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.0f, 1.0f), "(unsaved changes)");
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("Changes have been made since the user.conf file was last saved.");
        }
      }

      // Show unsaved changes in a CollapsingHeader
      if (userHasUnsaved && userLayer) {
        if (RemixGui::CollapsingHeader("View Changes##User")) {
          ImGui::Indent();
          OptionLayerUI::RenderOptions renderOpts;
          renderOpts.uniqueId = "##UserLayerList";
          OptionLayerUI::renderToImGui(userLayer, renderOpts);
          ImGui::Unindent();
        }
      }
      
      OptionLayerUI::renderLayerButtons(userLayer, "User");

      ImGui::Separator();

      // --- Migration: Move miscategorized options from user.conf to rtx.conf ---
      // Get cached count of options in user.conf that don't have UserSetting flag
      const uint32_t userMiscategorizedCount = userLayer ? userLayer->countMiscategorizedOptions() : 0;

      if (userMiscategorizedCount > 0) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.65f, 0.0f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.75f, 0.1f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.75f, 0.55f, 0.0f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
        
        std::string buttonLabel = str::format("Migrate ", userMiscategorizedCount, " Developer Setting", (userMiscategorizedCount > 1 ? "s" : ""), " to rtx.conf");
        if (ImGui::Button(buttonLabel.c_str(), ImVec2(-1, 0))) {
          const uint32_t migratedCount = userLayer->migrateMiscategorizedOptions();
          Logger::info(str::format("[RTX Option]: Migrated ", migratedCount, " developer settings from user.conf to rtx.conf"));
        }
        
        ImGui::PopStyleColor(4);

        // Tooltip needs to come after the PopStyleColor button to avoid having black text on a dark background
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("The user.conf file should only contain end user options (preferences and graphics quality settings).\n\n"
                            "This button will move all other settings from user.conf to rtx.conf.\n"
                            "It does not save the changes.");
        }
      }

      ImGui::Spacing();
      ImGui::Spacing();
      ImGui::Spacing();

      // --- RTX Config Layer ---
      ImGui::Text("Remix Config (rtx.conf):");
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("The main place where Remix configuration is stored.\n"
          "Saves to rtx.conf. This should be where mod\n"
          "developers configure game-specific settings.");
      }
      if (rtxHasUnsaved) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.0f, 1.0f), "(unsaved changes)");
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("Changes have been made since the rtx.conf file was last saved.");
        }
      }

      // Show unsaved changes in a CollapsingHeader
      if (rtxHasUnsaved && rtxConfLayer) {
        if (RemixGui::CollapsingHeader("View Changes##RtxConf")) {
          ImGui::Indent();
          OptionLayerUI::RenderOptions renderOpts;
          renderOpts.uniqueId = "##RtxConfLayerList";
          OptionLayerUI::renderToImGui(rtxConfLayer, renderOpts);
          ImGui::Unindent();
        }
      }
      
      OptionLayerUI::renderLayerButtons(rtxConfLayer, "RtxConf");

      // --- Migration: Move miscategorized options from rtx.conf to user.conf ---
      const uint32_t rtxMiscategorizedCount = rtxConfLayer ? rtxConfLayer->countMiscategorizedOptions() : 0;
      if (rtxMiscategorizedCount > 0) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.65f, 0.0f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.75f, 0.1f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.75f, 0.55f, 0.0f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
        
        std::string buttonLabel = str::format("Migrate ", rtxMiscategorizedCount, " User Setting", (rtxMiscategorizedCount > 1 ? "s" : ""), " to user.conf");
        if (ImGui::Button(buttonLabel.c_str(), ImVec2(-1, 0))) {
          const uint32_t migratedCount = rtxConfLayer->migrateMiscategorizedOptions();
          Logger::info(str::format("[RTX Option]: Migrated ", migratedCount, " user settings from rtx.conf to user.conf"));
        }
        
        ImGui::PopStyleColor(4);

        // Tooltip needs to come after the PopStyleColor button to avoid having black text on a dark background
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("The rtx.conf file contains settings that should be in user.conf (end user options that should not be in mods).\n\n"
                            "This button will move these settings from rtx.conf to user.conf.\n"
                            "It does not save the changes.");
        }
      }

      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      // --- Create .conf file for Logic ---
      ImGui::Text("Create .conf file for Logic:");
      ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.7f, 1.0f), "(Only unsaved Remix Config changes will be exported)");
      static char exportFileName[512] = "exported_rtx.conf";
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 100);
      ImGui::InputText("##ExportFileName", exportFileName, IM_ARRAYSIZE(exportFileName));
      ImGui::SameLine();
      ImGui::BeginDisabled(!rtxHasUnsaved);
      if (ImGui::Button("Create", ImVec2(-1, 0))) {
        if (rtxConfLayer) {
          std::string exportPath(exportFileName);
          rtxConfLayer->exportUnsavedChanges(exportPath);
        }
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (rtxHasUnsaved) {
          ImGui::SetTooltip("Create a .conf file containing only the unsaved changes from rtx.conf.\nIf the file already exists, changes will be merged into it.");
        } else {
          ImGui::SetTooltip("No unsaved changes in rtx.conf to export.");
        }
      }
      ImGui::EndDisabled();

    }

    ImGui::Spacing();

    // --- Bottom Buttons ---
    const float buttonWidth = ImGui::GetContentRegionAvail().x / 2 - (ImGui::GetStyle().ItemSpacing.x / 2);
    const bool anyUnsavedChanges = rtxHasUnsaved || userHasUnsaved;
    ImGui::BeginDisabled(!anyUnsavedChanges);
    if (ImGui::Button("Revert All Unsaved Changes", ImVec2(buttonWidth, 0))) {
      // Reload all layers that have unsaved changes
      if (rtxConfLayer && rtxConfLayer->hasUnsavedChanges()) {
        rtxConfLayer->reload();
      }
      if (userLayer && userLayer->hasUnsavedChanges()) {
        userLayer->reload();
      }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      if (anyUnsavedChanges) {
        ImGui::SetTooltip("Reload rtx.conf and user.conf from disk,\ndiscarding all unsaved changes in both layers.");
      } else {
        ImGui::SetTooltip("No unsaved changes to revert.");
      }
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    if (ImGui::Button("Hide UI", ImVec2(buttonWidth, 0))) {
      switchUI = (int) UIType::None;
    }

    RemixGui::TextCentered("[Alt + Del] Toggle cursor        [Alt + Backspace] Toggle game input");
    ImGui::End();

    // Close via titlebar close button
    if (!advancedMenuOpen) {
      switchUI = (int) UIType::None;
    }

    if (switchUI >= 0) {
      switchMenu((UIType) switchUI);
    }
  }

  void ImGUI::setPrewarmScreenActive(bool active) {
    if (active == m_prewarmScreenActive) {
      return;
    }
    m_prewarmScreenActive = active;

    Logger::info(active ? "[ShaderPrewarm] wait screen shown, game input held until the shaders are ready"
                        : "[ShaderPrewarm] wait screen closed");
  }

  void ImGUI::showShaderPrewarmScreen(const Rc<DxvkContext>& ctx) {
    // Frames without ray tracing (menus, loading screens) register the shaders for changed options here.
    RtxInitializer& initializer = ctx->getCommonObjects()->getRtxInitializer();
    initializer.refreshPrewarm();
    const RtxInitializer::PrewarmProgress progress = initializer.updateStartupPrewarm();

    // Warm caches finish the prewarm in about a second without a real compile, so the screen waits for a compile that
    // lasts and for this delay before it covers anything.
    constexpr double kShowAfterSeconds = 1.0;
    const bool show = RtxOptions::Shader::blockUntilPrewarmed() && progress.running && progress.compiling &&
                      progress.elapsedSeconds >= kShowAfterSeconds;
    setPrewarmScreenActive(show);
    if (!show) {
      return;
    }

    // The background draw list is drawn over the game's frame and under every ImGui window, so the Remix menu still opens.
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImDrawList* drawList = ImGui::GetBackgroundDrawList();
    const ImVec2 origin = viewport->Pos;
    const ImVec2 size = viewport->Size;
    drawList->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(10, 11, 13, 255));

    ImFont* titleFont = m_largeFont != nullptr ? m_largeFont : ImGui::GetFont();
    ImFont* bodyFont = m_regularFont != nullptr ? m_regularFont : ImGui::GetFont();
    const float titleSize = titleFont->FontSize;
    const float bodySize = bodyFont->FontSize;

    const auto drawCentered = [&](ImFont* font, float fontSize, float y, ImU32 color, const std::string& text) {
      const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text.c_str());
      drawList->AddText(font, fontSize, ImVec2(origin.x + (size.x - textSize.x) * 0.5f, y), color, text.c_str());
    };

    const float fraction = progress.total > 0 ? float(progress.done) / float(progress.total) : 0.0f;
    const uint32_t elapsed = uint32_t(progress.elapsedSeconds);
    const ImU32 textColor = IM_COL32(235, 235, 235, 255);
    const ImU32 dimColor = IM_COL32(160, 160, 165, 255);

    float y = origin.y + size.y * 0.38f;
    drawCentered(titleFont, titleSize, y, textColor, "Compiling shaders...");
    y += titleSize * 1.6f;
    drawCentered(bodyFont, bodySize, y, dimColor, "This only happens on the first launch, or after an update or a graphics driver change.");
    y += bodySize * 1.4f;
    drawCentered(bodyFont, bodySize, y, dimColor, "The game continues once every shader is ready. Its input is paused until then.");
    y += bodySize * 2.4f;

    // The bar.
    const float barWidth = std::min(size.x * 0.5f, 900.0f);
    const float barHeight = std::max(bodySize * 0.9f, 10.0f);
    const ImVec2 barMin(origin.x + (size.x - barWidth) * 0.5f, y);
    const ImVec2 barMax(barMin.x + barWidth, barMin.y + barHeight);
    drawList->AddRectFilled(barMin, barMax, ImGui::GetColorU32(ImGuiCol_FrameBg), barHeight * 0.5f);
    if (fraction > 0.0f) {
      drawList->AddRectFilled(barMin, ImVec2(barMin.x + barWidth * fraction, barMax.y), ImGui::GetColorU32(ImGuiCol_CheckMark), barHeight * 0.5f);
    }
    y += barHeight + bodySize * 0.9f;

    drawCentered(bodyFont, bodySize, y, textColor,
                 str::format(progress.done, " of ", progress.total, " shaders (", uint32_t(fraction * 100.0f), "%)   ",
                             elapsed / 60, ":", elapsed % 60 < 10 ? "0" : "", elapsed % 60, " elapsed"));
    y += bodySize * 1.4f;
    drawCentered(bodyFont, bodySize, y, dimColor, "The largest shaders finish last, so the final few can take a while.");
  }

  struct HudMessage {
    HudMessage(const std::string& text, const std::optional<std::string>& subText, bool isProgress = true)
      : text{ text }, subText{ subText }, isProgress{ isProgress } {}

    std::string text;
    std::optional<std::string> subText;
    // Adds animated dots to the text.
    bool isProgress;
  };

  void ImGUI::showHudMessages(const Rc<DxvkContext>& ctx) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    auto common = ctx->getCommonObjects();
    const auto& pipelineManager = common->pipelineManager();

    std::vector<HudMessage> hudMessages;

    // Add Shader Compilation HUD messages

    // Only real compiles (pipelines in creation for longer than a cache hit takes), not every pipeline
    // the runtime creates at startup, most of which come from the pipeline cache in a few ms.
    uint32_t asyncShaderCompilationCount = 0;
    if (RtxOptions::Shader::enableAsyncCompilation()) {
      asyncShaderCompilationCount = pipelineManager.remixShaderSlowCompileCount();
    }

    // The prewarm wait screen shows the same progress.
    if (RtxOptions::Shader::enableAsyncCompilationUI() && asyncShaderCompilationCount > 0 && !m_prewarmScreenActive) {
      const auto compilationText = str::format("Compiling shaders (", asyncShaderCompilationCount, " in progress)");

      hudMessages.emplace_back(std::move(compilationText), "This may take some time if shaders are not cached yet.\nRemix will not render properly until compilation is finished.");
    }

    // Add Enhancement Loading HUD messages

    const auto replacementStates = common->getSceneManager().getReplacementStates();
    std::string replacementLoadingSubtext;
    std::uint32_t loadingReplacementStateCount{ 0U };

    for (std::size_t i{ 0U }; i < replacementStates.size(); ++i) {
      auto&& replacementState = replacementStates[i];

      // Add a newline when reporting on more than one mod in a loading state

      if (loadingReplacementStateCount != 0) {
        replacementLoadingSubtext += '\n';
      }

      // Hide individual mod progress messages beyond a requested amount
      // Note: This ensures if for some reason there are a significant amount of mods in place that the screen will not be filled with progress hud messages.

      constexpr std::size_t maxModProgressCount{ 4 };

      if (loadingReplacementStateCount >= maxModProgressCount) {
        replacementLoadingSubtext += str::format(replacementStates.size() - maxModProgressCount, " more hidden...");

        break;
      }

      // Set the progress message if the mod is in a loading state and increment the number of currently loading mods

      switch (replacementState.progressState) {
      case Mod::ProgressState::OpeningUSD: replacementLoadingSubtext += str::format("Opening USD"); break;
      case Mod::ProgressState::ProcessingMaterials: replacementLoadingSubtext += str::format("Processing Materials (", replacementState.progressCount, " processed)"); break;
      case Mod::ProgressState::ProcessingMeshes: replacementLoadingSubtext += str::format("Processing Meshes (", replacementState.progressCount, " processed)"); break;
      case Mod::ProgressState::ProcessingLights: replacementLoadingSubtext += str::format("Processing Lights (", replacementState.progressCount, " processed)"); break;
      default: break;
      }

      if (
        replacementState.progressState == Mod::ProgressState::OpeningUSD ||
        replacementState.progressState == Mod::ProgressState::ProcessingMaterials ||
        replacementState.progressState == Mod::ProgressState::ProcessingMeshes ||
        replacementState.progressState == Mod::ProgressState::ProcessingLights
      ) {
        ++loadingReplacementStateCount;
      }
    }

    assert((loadingReplacementStateCount == 0U) == replacementLoadingSubtext.empty());

    if (loadingReplacementStateCount != 0U) {
      hudMessages.emplace_back("Loading enhancements", replacementLoadingSubtext);
    }

    std::string sweepText;
    std::string sweepSubText;
    if (common->metaSettingsSweep().getHudMessage(sweepText, sweepSubText)) {
      hudMessages.emplace_back(sweepText, sweepSubText);
    }

    std::string screenshotText;
    std::string screenshotSubText;
    if (common->metaScreenshot().getHudMessage(screenshotText, screenshotSubText)) {
      hudMessages.emplace_back(screenshotText, screenshotSubText);
    }

    // Only the note that says how to bring the interface back is left.
    if (hidesInterface()) {
      hudMessages.clear();
    }

    std::string freeCameraText;
    std::string freeCameraSubText;
    if (common->getSceneManager().getCameraManager().getFreeCamera().getHudMessage(freeCameraText, freeCameraSubText)) {
      hudMessages.emplace_back(freeCameraText, freeCameraSubText, false);
    }

    // Draw Hud Messages

    if (!hudMessages.empty()) {
      // Reset Hud Message time if needed
      // Note: This is done to minimize any potential precision issues if the game is left running for a long time.
      // Not the best solution ever, ideally just accumulating time with delta time passed in would probably be better
      // rather than querying the OS for timestamps, but getting delta time in the ImGui system is rather annoying, so
      // this is fine for now as this code isn't performance-critical anyways.

      const auto currentTime = std::chrono::steady_clock::now();

      if (!m_hudMessageTimeReset) {
        m_hudMessageStartTime = currentTime;
        m_hudMessageTimeReset = true;
      }

      // Calculate the length of the animated dot sequence based on the current time

      const auto hudMessageDisplayDuration{ currentTime - m_hudMessageStartTime };
      const auto hudMessageDisplayMilliseconds{
        std::chrono::duration_cast<std::chrono::milliseconds>(hudMessageDisplayDuration).count()
      };
      // Note: Generates a looping set of values in the range [1, 3] based on the time and the duration of each dot.
      const auto dotSequenceLength{ (hudMessageDisplayMilliseconds / hudMessageAnimatedDotDurationMilliseconds()) % 3 + 1 };

      ImGui::SetNextWindowPos(ImVec2(0, viewport->Size.y), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
      // Note: 368 pixels chosen as a minimum width for the message box width to ensure the current length of text has enough space
      // to render an animated dot sequence without causing the width of the window to change, as this is visually distracting.
      // If longer message box text fields are ever desired than the current ones, this number will have to be updated.
      // Hack: Currently ImGui does not properly respect the window size constraints when ImGuiWindowFlags_AlwaysAutoResize is set.
      // This call should be using the size constraints (368, -1), (-1, -1) as -1 indicates "don't care" (and we only care about setting
      // a minimum width), but for some reason that does not work as reported by this bug: https://github.com/ocornut/imgui/issues/2629
      ImGui::SetNextWindowSizeConstraints(ImVec2(368.0f, 0.0f), ImVec2(1000.0f, 1000.0f));
      ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.5f, 0.2f, 0.2f, 0.35f));

      const ImGuiWindowFlags hud_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
      if (ImGui::Begin("HUD", nullptr, hud_flags)) {
        for (std::size_t i{ 0U }; i < hudMessages.size(); ++i) {
          auto&& message{ hudMessages[i] };

          // Append the animated dot sequence to the message main text

          constexpr auto dotSequence{ "..." };
          std::string animatedMessageText{ message.text };

          if (message.isProgress) {
            animatedMessageText.append(dotSequence, dotSequenceLength);
          }

          // Add a large main text and smaller sub text for each message

          ImGui::PushFont(m_largeFont);
          ImGui::Text(animatedMessageText.c_str());
          ImGui::PopFont();

          if (message.subText && !message.subText->empty()) {
            ImGui::Text(message.subText->c_str());
          }

          // Add a seperator between messages

          if (i != hudMessages.size() - 1) {
            RemixGui::Separator();
          }
        }
      }

      ImGui::PopStyleColor();
      ImGui::End();
    } else {
      // Note: Indicate that the Hud Message time will need to be reset the next time it is used.
      m_hudMessageTimeReset = false;
    }
  }

  void ImGUI::showDevelopmentSettings(const Rc<DxvkContext>& ctx) {
    ImGui::PushItemWidth((largeUiMode() ? m_largeWindowWidgetWidth : m_regularWindowWidgetWidth) + 50.0f);
    showLogFolder();

    if (ImGui::Button("Save Screenshot to Log Folder")) {
      const std::time_t now = std::time(nullptr);
      std::tm local {};
      localtime_s(&local, &now);
      char stem[32];
      std::strftime(stem, sizeof(stem), "manual-%Y%m%d-%H%M%S", &local);
      RtxSessionLog::screenshotRequestObject().setDeferred(stem);
    }
    RemixGui::SetTooltipToLastWidgetOnHover("Saves the next frame as a PNG in the screenshots folder of the log folder, for a bug report. The image is the game's frame with its own interface, without this menu.");

    ctx->getCommonObjects()->metaScreenshot().showButtons();
    RtxScreenshot::showKeySettings();
    RemixGui::InputText("Screenshot Folder", &RtxScreenshot::folderObject());

    {
      const FrameExportStatus exportStatus = ctx->getCommonObjects()->metaFrameExport().status();
      switch (exportStatus.state) {
      case FrameExportState::Off:
        ImGui::TextUnformatted("External frame: off");
        break;
      case FrameExportState::Exporting:
        ImGui::Text("External frame: %ux%u", exportStatus.width, exportStatus.height);
        break;
      case FrameExportState::Unavailable:
        ImGui::Text("External frame: unavailable: %s", RtxFrameExport::describe(exportStatus.reason));
        break;
      }
    }
    RemixGui::SetTooltipToLastWidgetOnHover("Whether a host application receives the presented frame through remixapi_ConfigureExternalFrame, and at which size. The shared frame never contains this menu.");

    RemixGui::Separator();

    if (RemixGui::CollapsingHeader("Performance Logging", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RemixGui::Checkbox("Detailed Performance Logging", &RtxPerfLog::detailedLoggingObject());
      RemixGui::Checkbox("Write All Repeated Log Lines", &RtxSessionLog::writeAllRepeatsObject());
      RemixGui::SetTooltipToLastRow("Off: a kind of repeated diagnostic line is written for its first 10 lines, then at most once every 5 minutes with a count of the lines held back. On while Detailed Performance Logging is on.");
      RemixGui::DragInt("Log Interval (frames)", &RtxPerfLog::detailedLogIntervalFramesObject(), 1.f, 10, 100000);
      RemixGui::DragInt("GPU Timestamp Sample Every N Frames", &RtxPerfLog::detailedGpuSamplePeriodObject(), 1.f, 1, 120);
      RemixGui::Checkbox("Serialize GPU Stage Timestamps (exact attribution)", &RtxPerfLog::serializeGpuStageTimestampsObject());
      RemixGui::Checkbox("Split GBuffer Stage (sub-pass timings)", &RtxPerfLog::splitGBufferStagesObject());
      RemixGui::DragFloat("Spike Threshold (ms)", &RtxPerfLog::spikeThresholdMsObject(), 1.f, 1.f, 10000.f, "%.0f");
      RemixGui::DragFloat("Spike x Rolling Median (0 = off)", &RtxPerfLog::spikeMedianMultiplierObject(), 0.1f, 0.f, 20.f, "%.1f");
      RemixGui::DragInt("Max Spike Lines per Interval", &RtxPerfLog::spikeMaxPerIntervalObject(), 1.f, 0, 1000);
      RemixGui::DragFloat("GPU Stall Warning (s, 0 = off)", &RtxPerfLog::gpuStallWarnSecondsObject(), 0.1f, 0.f, 60.f, "%.1f");
      RemixGui::DragFloat("GPU Stall Watchdog Timeout (s, 0 = off)", &RtxPerfLog::gpuStallTimeoutSecondsObject(), 1.f, 0.f, 600.f, "%.0f");
      RemixGui::Separator();
      RemixGui::DragInt("Log AS Memory Breakdown Every N Frames (0 = off)##perf", &RtxOptions::accelMemoryLogIntervalFramesObject(), 1.f, 0, 100000);
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Present Pacing", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RemixGui::DragInt("Log Present Pacing Every N Presents (0 = off)##pacing", &RtxPerfLog::pacingLogIntervalPresentsObject(), 1.f, 0, 100000);
      RemixGui::DragInt("Present GPU Queue Limit (0 = off, 1 = strictest)##pacing", &RtxPerfLog::gpuQueueLimitObject(), 0.05f, 0, 4);
      RemixGui::DragFloat("Present GPU Queue Limit Max Wait (ms, 200 = full)##pacing", &RtxPerfLog::gpuQueueLimitMaxWaitMsObject(), 0.1f, 0.1f, 200.f, "%.1f");
      RemixGui::DragInt("Present-Wait Pacing (0 = off, 1 = hold RT work until previous present completes, not under Wine, 2 = also under Wine)##pacing", &RtxPerfLog::presentWaitPacingObject(), 0.05f, 0, 2);
      RemixGui::DragInt("Present-Wait Lag (0 = previous present, 1 = one extra in flight)##pacing", &RtxPerfLog::presentWaitLagObject(), 0.05f, 0, 8);
      RemixGui::DragFloat("Present-Wait Timeout (ms)##pacing", &RtxPerfLog::presentWaitTimeoutMsObject(), 0.5f, 1.f, 1000.f, "%.0f");
      RemixGui::DragInt("Mid-Frame Flushes (bitmask: 1 GBuf, 2 pre-direct, 4 pre-indirect, 8 pre-denoise, 16 pre-upscale; 31 = all)##pacing", &RtxPerfLog::midFrameFlushesObject(), 0.1f, 0, 31);
      RemixGui::Separator();
      ImGui::TextWrapped("Gap fill (needs Present-Wait Pacing): submits the start of the frame before the pacing wait. 2 is recommended.");
      RemixGui::DragInt("Gap Fill: Early Submit Point (0 off, 1 TLAS, 2 +atmosphere, 3 +volumetrics, 4 +G-buffer)##pacing", &RtxPerfLog::presentWaitPreGateFlushObject(), 0.05f, 0, 4);
      RemixGui::DragInt("Pre-Gate Guard: Max BLAS Builds per Frame (0 = no limit)##pacing", &RtxPerfLog::presentWaitPreGateMaxBlasBuildsObject(), 0.2f, 0, 10000);
      RemixGui::DragInt("Pre-Gate Guard: Max OMM Micro-Triangles per Frame (thousands, 0 = no limit)##pacing", &RtxPerfLog::presentWaitPreGateMaxOmmKTrisObject(), 1.f, 0, 1000000);
      RemixGui::DragInt("Queue Global Priority (0 = unset, 1 LOW, 2 MEDIUM, 3 HIGH, 4 REALTIME) (restart required)##pacing", &RtxPerfLog::queueGlobalPriorityObject(), 0.05f, 0, 4);
      RemixGui::Checkbox("Disable NVIDIA Present Layer (restart required)##pacing", &RtxPerfLog::disableNvPresentLayerObject());
      RemixGui::Checkbox("Per-Present Trace CSV (remix-present-trace.csv; pair with PresentMon --qpc_time_ms)##pacing", &RtxPerfLog::traceCsvObject());
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Settings Sweep", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RtxSettingsSweep& sweep = ctx->getCommonObjects()->metaSettingsSweep();
      if (sweep.isActive()) {
        if (ImGui::Button("Stop Settings Sweep")) {
          sweep.requestStop();
        }
        RemixGui::SetTooltipToLastWidgetOnHover("Stops the sweep and restores the user's settings.");
      } else {
        if (ImGui::Button("Run Settings Sweep")) {
          sweep.requestStart();
        }
        RemixGui::SetTooltipToLastWidgetOnHover("Switches through the main rendering settings one step at a time and measures each step, for validation, stability and performance runs. The user's settings come back at the end. Results go to remix-dxvk.log, sweep-perf.csv and, with a validation layer, validation-sweep.log.");
      }
      RemixGui::DragFloat("Seconds per Step##sweep", &RtxSettingsSweep::stepSecondsObject(), 0.5f, 1.f, 3600.f, "%.0f");
      RemixGui::DragFloat("Start Delay (s)##sweep", &RtxSettingsSweep::startDelaySecondsObject(), 0.5f, 0.f, 3600.f, "%.0f");
      RemixGui::InputText("Step Filter##sweep", &RtxSettingsSweep::stepsObject());
      RemixGui::Checkbox("Loop##sweep", &RtxSettingsSweep::loopObject());
      ImGui::TextWrapped("Status: %s", sweep.getStatus().c_str());
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Nsight Graphics Capture", collapsingHeaderClosedFlags)) {
      ImGui::Indent();

#if DXVK_ENABLE_NSIGHT_GRAPHICS_CAPTURE
      RemixGui::Checkbox("Enable Nsight Graphics Capture On Launch", &NsightGraphicsCapture::graphicsCaptureEnabledObject());
      RemixGui::InputText("Nsight Graphics Install Path", &NsightGraphicsCapture::graphicsCaptureInstallPathObject());
      RemixGui::InputText("Capture Output Directory", &NsightGraphicsCapture::graphicsCaptureOutputDirObject());
      RemixGui::InputText("Capture Output File", &NsightGraphicsCapture::graphicsCaptureOutputFileObject());

      RemixGui::DragInt("Capture Frames", &NsightGraphicsCapture::graphicsCaptureFramesToCaptureObject(), 1.0f,
                        NsightGraphicsCapture::kMinFramesToCapture, NsightGraphicsCapture::kMaxFramesToCapture, "%d",
                        ImGuiSliderFlags_AlwaysClamp);
      RemixGui::Checkbox("Show Nsight HUD", &NsightGraphicsCapture::graphicsCaptureShowHudObject());

      ImGui::TextWrapped("Status: %s", NsightGraphicsCapture::statusText().c_str());
      ImGui::TextWrapped("Last Result: %s", NsightGraphicsCapture::lastResultText().c_str());

      ImGui::BeginDisabled(!NsightGraphicsCapture::isAvailable());
      if (ImGui::Button("Trigger Nsight Graphics Capture")) {
        NsightGraphicsCapture::requestGraphicsCapture(NsightGraphicsCapture::graphicsCaptureFramesToCapture());
      }
      ImGui::EndDisabled();
#else
      ImGui::TextWrapped("Nsight Graphics capture is supported only by x64 builds. See the build instructions in README.md.");
#endif

      ImGui::Unindent();
    }

    RemixGui::Separator();
        
#ifdef REMIX_DEVELOPMENT
    { // Recompile Shaders button and its status information (Only available for Development Remix builds)
      const auto& shaderManager{ ShaderManager::getInstance() };
      const auto shaderReloadPhase{ shaderManager->getShaderReloadPhase() };
      const auto lastShaderReloadStatus{ shaderManager->getLastShaderReloadStatus() };

      // Note: Only allow the Recompile Shaders button to function if a shader recompile is not currently in progress (be
      // it one manually initiated by the user, or something automatic from the live shader edit mode).
      ImGui::BeginDisabled(shaderReloadPhase != ShaderManager::ShaderReloadPhase::Idle);

      if (ImGui::Button("Recompile Shaders")) {
        shaderManager->requestReloadShaders();
      }

      ImGui::EndDisabled();

      ImGui::SameLine(200.f);
      RemixGui::Checkbox("Live shader edit mode", &RtxOptions::Shader::useLiveEditModeObject());

      const char* shaderReloadPhaseText;
      const char* lastShaderReloadStatusText;
      ImVec4 shaderReloadPhaseTextColor;
      ImVec4 lastShaderReloadStatusTextColor;

      switch (shaderReloadPhase) {
      default: assert(false); [[fallthrough]];
      case ShaderManager::ShaderReloadPhase::Idle:
        shaderReloadPhaseText = "Idle";
        shaderReloadPhaseTextColor = ImVec4(0.5f, 0.5f, 0.5f, 1.0f);
        break;
      case ShaderManager::ShaderReloadPhase::SPIRVRecompilation:
        shaderReloadPhaseText = "Working (SPIR-V Recompilation)";
        shaderReloadPhaseTextColor = ImVec4(0.73f, 0.87f, 0.54f, 1.0f);
        break;
      case ShaderManager::ShaderReloadPhase::ShaderRecreation:
        shaderReloadPhaseText = "Working (Shader Recreation)";
        shaderReloadPhaseTextColor = ImVec4(0.73f, 0.87f, 0.54f, 1.0f);
        break;
      }

      switch (lastShaderReloadStatus) {
      default: assert(false); [[fallthrough]];
      case ShaderManager::ShaderReloadStatus::Unknown:
        lastShaderReloadStatusText = "N/A";
        lastShaderReloadStatusTextColor = ImVec4(0.5f, 0.5f, 0.5f, 1.0f);
        break;
      case ShaderManager::ShaderReloadStatus::Failure:
        lastShaderReloadStatusText = "Failure";
        lastShaderReloadStatusTextColor = ImVec4(0.83f, 0.32f, 0.32f, 1.0f);
        break;
      case ShaderManager::ShaderReloadStatus::Success:
        lastShaderReloadStatusText = "Success";
        lastShaderReloadStatusTextColor = ImVec4(0.44f, 0.81f, 0.42f, 1.0f);
        break;
      }

      ImGui::TextUnformatted("Shader Reload Phase:");
      ImGui::SameLine();
      ImGui::PushStyleColor(ImGuiCol_Text, shaderReloadPhaseTextColor);
      ImGui::TextUnformatted(shaderReloadPhaseText);
      ImGui::PopStyleColor();

      ImGui::TextUnformatted("Last Shader Reload Status:");
      ImGui::SameLine();
      ImGui::PushStyleColor(ImGuiCol_Text, lastShaderReloadStatusTextColor);
      ImGui::TextUnformatted(lastShaderReloadStatusText);
      ImGui::PopStyleColor();
    }

    ImGui::Separator();

    { // Crash Hotkey Feature - arms both CPU crash (deliberate crash) and GPU crash (dialog + Sentry) hotkeys
      const bool isArmed = RtxOptions::enableCrashHotkey();
      
      // Use warning color when armed to make it visually distinct
      if (isArmed) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.3f, 0.3f, 1.0f));
      }
      
      const bool changed = RemixGui::Checkbox("Arm Crash Hotkey", &RtxOptions::enableCrashHotkeyObject());
      
      if (isArmed) {
        ImGui::PopStyleColor();
      }
      
      const auto crashHotkeyStr = buildKeyBindDescriptorStringForDisplay(RtxOptions::crashHotkey());
      const auto gpuCrashHotkeyStr = buildKeyBindDescriptorStringForDisplay(RtxOptions::gpuCrashHotkey());
      RemixGui::SetTooltipToLastRow(
        str::format("When armed: ", crashHotkeyStr, " = deliberate CPU crash; ", gpuCrashHotkeyStr, " = deliberate GPU crash.\n"
        "A red warning indicator will appear on screen while armed.").c_str());
      
      // Log state changes for crash dump analysis
      if (changed) {
        const bool nowArmed = RtxOptions::enableCrashHotkey();
        if (nowArmed) {
          Logger::warn(str::format("Crash hotkeys ARMED - ", crashHotkeyStr, " = CPU crash, ", gpuCrashHotkeyStr, " = GPU crash"));
        } else {
          Logger::warn("Crash hotkeys disarmed");
        }
      }
    }
    
    RemixGui::Separator();
#endif


    showVsyncOptions(false);

    // Render GUI for memory profiler here
    GpuMemoryTracker::renderGui();

    if (RemixGui::CollapsingHeader("Camera", collapsingHeaderFlags)) {
      ImGui::Indent();

      RtFreeCamera& freeCamera = ctx->getCommonObjects()->getSceneManager().getCameraManager().getFreeCamera();
      if (freeCamera.showMenuSection()) {
        openCameraWindow(freeCamera);
      }
      WorldOrigin::showImguiSettings();  // rtx.worldOrigin.enable

      {
        ImGui::PushID("CameraInfos");
        auto& cameraManager = ctx->getCommonObjects()->getSceneManager().getCameraManager();
        if (RemixGui::CollapsingHeader("Types", collapsingHeaderClosedFlags)) {
          ImGui::Indent();
          constexpr static std::pair<CameraType::Enum, const char*> cameras[] = {
            { CameraType::Main,             "Main" },
            { CameraType::ViewModel,        "ViewModel" },
            { CameraType::Portal0,          "Portal0" },
            { CameraType::Portal1,          "Portal1" },
            { CameraType::Sky,              "Sky" },
            { CameraType::RenderToTexture,  "RenderToTexture" },
          };
          // C++20: should be static_assert with std::ranges::find_if
          assert(
            std::find_if(
              std::begin(cameras),
              std::end(cameras),
              [](const auto& p) { return p.first == CameraType::Unknown; })
            == std::end(cameras));
          static_assert(std::size(cameras) == CameraType::Count - 1);

          static auto printCamera = [](const char* name, const RtCamera* c) {
            if (RemixGui::CollapsingHeader(name, collapsingHeaderFlags)) {
              ImGui::Indent();
              if (c) {
                ImGui::Text("Position: %.2f %.2f %.2f", c->getPosition().x, c->getPosition().y, c->getPosition().z);
                ImGui::Text("Direction: %.2f %.2f %.2f", c->getDirection().x, c->getDirection().y, c->getDirection().z);
                ImGui::Text("Vertical FOV: %.1f", c->getFov() * kRadiansToDegrees);
                ImGui::Text("Near / Far plane: %.1f / %.1f", c->getNearPlane(), c->getFarPlane());
                ImGui::Text("Projection Handedness: %s", c->isLHS() ? "Left-handed" : "Right-handed");
                ImGui::Text("Overall Handedness: %s", c->isLHS() ^ isMirrorTransform(c->getViewToWorld(false))   ? "Left-handed" : "Right-handed");
              } else {
                ImGui::Text("Position: -");
                ImGui::Text("Direction: -");
                ImGui::Text("Vertical FOV: -");
                ImGui::Text("Near / Far plane: -");
                ImGui::Text("-");
                ImGui::Text("-");
              }
              ImGui::Unindent();
            }
          };

          for (const auto& [type, name] : cameras) {
            printCamera(name, cameraManager.isCameraValid(type) ? &cameraManager.getCamera(type) : nullptr);
          }
          ImGui::Unindent();
        }
        ImGui::PopID();
      }

      if (RemixGui::CollapsingHeader("Camera Animation", collapsingHeaderClosedFlags)) {
        RemixGui::Checkbox("Animate Camera", &RtxOptions::shakeCameraObject());
        cameraAnimationModeCombo.getKey(&RtxOptions::cameraAnimationModeObject());
        RemixGui::DragFloat("Animation Amplitude", &RtxOptions::cameraAnimationAmplitudeObject(), 0.1f, 0.f, 1000.f, "%.2f", sliderFlags);
        RemixGui::DragInt("Shake Period", &RtxOptions::cameraShakePeriodObject(), 0.1f, 1, 100, "%d", sliderFlags);
      }

      if (RemixGui::CollapsingHeader("Advanced", collapsingHeaderClosedFlags)) {

        RemixGui::Checkbox("Portals: Camera History Correction", &RtxOptions::rayPortalCameraHistoryCorrectionObject());
        RemixGui::Checkbox("Portals: Camera In-Between Portals Correction", &RtxOptions::rayPortalCameraInBetweenPortalsCorrectionObject());

        if (RtxOptions::rayPortalCameraInBetweenPortalsCorrection()) {
          ImGui::Indent();

          RemixGui::DragFloat("Portals: Camera In-Between Portals Correction Threshold", &RtxOptions::rayPortalCameraInBetweenPortalsCorrectionThresholdObject(), 0.01f, 0.0f, FLT_MAX, "%.3f", sliderFlags);

          ImGui::Unindent();
        }

        RemixGui::Checkbox("Skip Objects Rendered with Unknown Camera", &RtxOptions::skipObjectsWithUnknownCameraObject());

        RemixGui::Checkbox("Override Near Plane (if less than original)", &RtxOptions::enableNearPlaneOverrideObject());
        ImGui::BeginDisabled(!RtxOptions::enableNearPlaneOverride());
        RemixGui::DragFloat("Desired Near Plane Distance", &RtxOptions::nearPlaneOverrideObject(), 0.01f, 0.0001f, FLT_MAX, "%.3f");
        ImGui::EndDisabled();
      }
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Camera Sequence", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RtCameraSequence::getInstance()->showImguiSettings();
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Developer Options", collapsingHeaderFlags)) {
      ImGui::Indent();
      RemixGui::Checkbox("Enable Preserve Path", &RtxOptions::enablePreservePathObject());
      // NV-DXVK start: Optional UV animation cache optimization
      RemixGui::Checkbox("Optimize Animated Texture Coordinates", &SceneManager::optimizeAnimatedTexcoordsObject());
      // NV-DXVK end
      RemixGui::Checkbox("Enable Instance Debugging", &RtxOptions::enableInstanceDebuggingToolsObject());
      RemixGui::Checkbox("Disable Draw Calls Post RTX Injection", &RtxOptions::skipDrawCallsPostRTXInjectionObject());
      RemixGui::Checkbox("GPU Screen Overlay (D3D11 Hosts)", &RtxOptions::enableGpuScreenOverlayObject());
      RemixGui::Checkbox("Break into Debugger On Press of Key 'B'", &RtxOptions::enableBreakIntoDebuggerOnPressingBObject());
      RemixGui::Checkbox("Block Input to Game in UI", &RtxOptions::blockInputToGameInUIObject());
      RemixGui::Checkbox("Hold Game Input in Native Hosts (restart)", &GameOverlay::holdGameInputInNativeHostsObject());
      RemixGui::Checkbox("Wait for Shader Compilation at Startup", &RtxOptions::Shader::blockUntilPrewarmedObject());
      RemixGui::Checkbox("Force Camera Jitter", &RtxOptions::forceCameraJitterObject());
      RemixGui::Checkbox("Force Static Scene Motion Vectors", &RtxOptions::forceStaticSceneMotionVectorsObject());
      RemixGui::DragInt("Camera Jitter Sequence Length", &RtxOptions::cameraJitterSequenceLengthObject());
      
      RemixGui::DragIntRange2("Draw Call Range Filter", &RtxOptions::drawCallRangeObject(), 1.f, 0, INT32_MAX, nullptr, nullptr, ImGuiSliderFlags_AlwaysClamp);
      RemixGui::InputInt("Instance Index Start", &RtxOptions::instanceOverrideInstanceIdxObject());
      RemixGui::InputInt("Instance Index Range", &RtxOptions::instanceOverrideInstanceIdxRangeObject());
      RemixGui::DragFloat3("Instance World Offset", &RtxOptions::instanceOverrideWorldOffsetObject(), 0.1f, -100.f, 100.f, "%.3f", sliderFlags);
      RemixGui::Checkbox("Instance - Print Hash", &RtxOptions::instanceOverrideSelectedInstancePrintMaterialHashObject());

      ImGui::Unindent();
      RemixGui::Checkbox("Throttle presents", &RtxOptions::enablePresentThrottleObject());
      if (RtxOptions::enablePresentThrottle()) {
        ImGui::Indent();
        RemixGui::SliderInt("Present delay", &RtxOptions::presentThrottleDelayObject(), 1, 1000, "%d ms", sliderFlags);
        ImGui::Unindent();
      }
      RemixGui::Checkbox("Hash Collision Detection", &HashCollisionDetectionOptions::enableObject());
      RemixGui::Checkbox("Keep Compiled Pipelines Between Runs (restart required)", &DxvkPipelineCache::persistObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.pipelineCache.persist. Restart required: the cache file is opened at device creation, so a change takes effect\n"
        "at the next launch (save rtx.conf first). When on, the compiled compute and ray tracing pipelines are saved to\n"
        "<exe>.remix-pipeline-cache next to the DXVK state cache and loaded at the next start.");
      RemixGui::Checkbox("Keep Compiled Pipelines Across Runtime Updates (restart required)", &DxvkPipelineCache::keepAcrossBuildsObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.pipelineCache.keepAcrossBuilds. Off: a pipeline cache saved by another runtime build is discarded and every\n"
        "pipeline compiles again. On: it loads as long as the GPU and driver match, so an update compiles only the shaders\n"
        "it changed. Read when the device is created.");
      RemixGui::DragInt("Pipeline Cache Max Size (MB)", &DxvkPipelineCache::maxSizeMBObject(), 16.f, 64, 65536);
      RemixGui::SetTooltipToLastRow(
        "rtx.pipelineCache.maxSizeMB. A cache larger than this is not saved, and the old file is removed so the next run\n"
        "starts a fresh one. Applies at the next save: when shader compiles that changed the cache settle, or at\n"
        "shutdown if the cache changed since the last save.");

      if (RemixGui::CollapsingHeader("Video Memory Failure Test", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        ImGui::TextWrapped("Allocations of the checked kinds fail while they are checked. The game can crash. These settings are not saved.");
        uint32_t mask = DxvkMemoryFaultInjection::failCategoryMask();
        bool maskChanged = false;
        for (uint32_t i = DxvkMemoryStats::First; i <= DxvkMemoryStats::Last; i++) {
          maskChanged |= ImGui::CheckboxFlags(DxvkMemoryStats::categoryToString(DxvkMemoryStats::Category(i)), &mask, 1u << i);
        }
        if (maskChanged) {
          DxvkMemoryFaultInjection::failCategoryMaskObject().setDeferred(mask);
        }
        RemixGui::DragInt("Allocations Before the First Failure", &DxvkMemoryFaultInjection::failAfterCountObject(), 1.f, 0, 1000000);
        RemixGui::DragFloat("Share That Fails", &DxvkMemoryFaultInjection::failProbabilityObject(), 0.01f, 0.f, 1.f, "%.2f", sliderFlags);
        RemixGui::Checkbox("Only Video Memory Is Full", &DxvkMemoryFaultInjection::systemMemoryHasRoomObject());
        RemixGui::DragInt("Use at Most This Much Video Memory (MB, 0 = no limit)", &DxvkMemoryFaultInjection::deviceLocalHeapLimitMBObject(), 64.f, 0, 65536);
        RemixGui::DragInt("Failed Attempts at Every 1000th Queue Submit (more than 20 ends the game)", &DxvkMemoryFaultInjection::failSubmitCountObject(), 1.f, 0, 100);
        ImGui::Unindent();
      }

      ImGui::Indent();
      showDeveloperSection(ctx);
      ImGui::Unindent();

#ifdef REMIX_DEVELOPMENT
      if (RemixGui::CollapsingHeader("Resource Aliasing Query", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        aliasingBeginPassCombo.getKey(&RtxOptions::Aliasing::beginPassObject());
        aliasingEndPassCombo.getKey(&RtxOptions::Aliasing::endPassObject());
        aliasingFormatCombo.getKey(&RtxOptions::Aliasing::formatCategoryObject());
        aliasingExtentCombo.getKey(&RtxOptions::Aliasing::extentTypeObject());
        const auto aliasingExtentType = RtxOptions::Aliasing::extentType();
        if (aliasingExtentType == RtxTextureExtentType::Custom) {
          RemixGui::DragInt("Aliasing Width", &RtxOptions::Aliasing::widthObject());
          RemixGui::DragInt("Aliasing Height", &RtxOptions::Aliasing::heightObject());
        }
        if (RtxOptions::Aliasing::imageType() == VkImageType::VK_IMAGE_TYPE_3D)
        {
          RemixGui::DragInt("Aliasing Depth", &RtxOptions::Aliasing::depthObject());
        }
        RemixGui::DragInt("Aliasing Layer", &RtxOptions::Aliasing::layerObject());
        aliasingImageTypeCombo.getKey(&RtxOptions::Aliasing::imageTypeObject());
        aliasingImageViewTypeCombo.getKey(&RtxOptions::Aliasing::imageViewTypeObject());

        if (IMGUI_ADD_TOOLTIP(ImGui::Button("Check aliasing for a new resource"),
          "Make sure to check the resources can be aliased under all major settings. For example, DLSS-RR or NRD, NRC or ReSTIR-GI.")) {
          Resources::s_queryAliasing = true;
        } else {
          Resources::s_queryAliasing = false;
        }
        std::string resourceAliasingQueryText = "Resource Aliasing Query Result: (";
        if (RtxOptions::enableRayReconstruction()) {
          resourceAliasingQueryText += "DLSS-RR, ";
        } else {
          resourceAliasingQueryText += "NRD, ";
        }
        if (RtxOptions::resolvedIntegrateIndirectMode() == IntegrateIndirectMode::NeuralRadianceCache) {
          resourceAliasingQueryText += "NRC)";
        } else if (RtxOptions::resolvedIntegrateIndirectMode() == IntegrateIndirectMode::ReSTIRGI) {
          resourceAliasingQueryText += "ReSTIR-GI)";
        } else {
          resourceAliasingQueryText += "ImportanceSampled)";
        }

        ImGui::Text(resourceAliasingQueryText.c_str());
        ImGui::Text("%s", Resources::s_resourceAliasingQueryText.c_str());

        if (IMGUI_ADD_TOOLTIP(ImGui::Button("Check aliasing for current resources"), "Make sure the resources are being active when checking for aliasing.")) {
          Resources::s_startAliasingAnalyzer = true;
        } else {
          Resources::s_startAliasingAnalyzer = false;
        }
        auto& str = Resources::s_aliasingAnalyzerResultText;
        ImGui::Text("Available Aliasing:\n%s", Resources::s_aliasingAnalyzerResultText.c_str());
        ImGui::Unindent();
      }
#endif
    }

    if (IMGUI_ADD_TOOLTIP(RemixGui::CollapsingHeader("Option Layers"), "View what options are present in each layer, and alter the blend strength and threshold for them.")) {
      ImGui::Indent();
      static char optionLayerFilter[256] = "";
      // Filter for option layer contents
      IMGUI_ADD_TOOLTIP(ImGui::InputText("RtxOption Display Filter", optionLayerFilter, IM_ARRAYSIZE(optionLayerFilter)), 
          "Filter options displayed in the Contents sections. Only options containing this text will be shown.");

          RemixGui::Checkbox("Pause Graph Execution", &GraphManager::pauseGraphUpdatesObject());
      RemixGui::SetTooltipToLastRow(
        "Many graphs set `enable`, `blendStrength`, and `blendThreshold` every frame.\n"
        "Pausing the graph execution will allow controlling these values without interference.");

      RemixGui::Checkbox("Run Global Graphs", &GraphManager::enableGlobalGraphsObject());
      RemixGui::SetTooltipToLastRow(
        "Runs the global graphs of the loaded mods (OmniGraph prims under /RootNode/logic) once each,\n"
        "instead of once per replaced mesh or light. The graph instance list shows them as 'Global: ...'.");

      RemixGui::Checkbox("Allow Graph Option Writes", &GraphManager::enableOptionWritesObject());
      RemixGui::SetTooltipToLastRow(
        "Lets the Rtx Option Write components of Remix Logic graphs write RTX options.\n"
        "Their values appear in the 'Remix Logic/Option Writes' layers and are never saved.\n"
        "Turning this off removes the values they wrote.");

        // Pre-compute lowercased filter once for efficiency
      std::string filterLower = optionLayerFilter;
      std::transform(filterLower.begin(), filterLower.end(), filterLower.begin(), ::tolower);

      uint32_t optionLayerCounter = 1;
      for (auto& [layerKey, optionLayerPtr] : RtxOptionManager::getLayerRegistry()) {
        RtxOptionLayer& optionLayer = *optionLayerPtr;

        const bool isDefaultLayer = layerKey == kRtxOptionLayerDefaultKey;
        const bool isUserLayer = layerKey == kRtxOptionLayerUserKey;
        const bool isQualityLayer = layerKey == kRtxOptionLayerQualityKey;
        const bool isDxvkLayer = layerKey == kRtxOptionLayerDxvkConfKey;
        const bool isRtxConfLayer = layerKey == kRtxOptionLayerRtxConfKey;
        const bool hasSaveableConfig = optionLayer.hasSaveableConfigFile() && !isDxvkLayer;
        const bool hasUnsaved = hasSaveableConfig && optionLayer.hasUnsavedChanges();

        // Skip layers with no values (empty layers), unless they have a saveable config
        // Dynamic layers with saveable configs should still be shown even when empty/disabled
        if (!optionLayer.hasValues() && !hasSaveableConfig) {
          continue;
        }
        
        // Determine display name - system layers have proper names,
        // dynamically loaded layers have file paths as names which need shortening
        std::string displayName = optionLayer.getName();
        
        // Add config file indicator for layers with associated config files
        if (isRtxConfLayer) {
          displayName += " (rtx.conf)";
        } else if (isUserLayer) {
          displayName += " (user.conf)";
        } else if (isDxvkLayer) {
          displayName += " (dxvk.conf)";
        }
        
        // For non-system layers, shorten long file paths for display
        if (displayName.length() > 40) {
          // Try to extract just the file name from the path
          const std::string modsMarker = (std::filesystem::path("rtx-remix") / "mods" / "").string();
          size_t modsPos = displayName.find(modsMarker);
          if (modsPos != std::string::npos) {
            displayName = displayName.substr(modsPos + modsMarker.length());
          } else {
            // Just take the last portion of the path
            size_t lastSep = displayName.find_last_of("/\\");
            if (lastSep != std::string::npos) {
              displayName = displayName.substr(lastSep + 1);
            }
          }
        }
        
        // Build header text and styling
        std::string unsavedIndicator = hasUnsaved ? " *" : "";
        const std::string optionLayerText = std::to_string(optionLayerCounter++) + ". " + displayName + unsavedIndicator + "###" + displayName;
        
        // Determine if layer is active (only applies to layers with blend controls)
        bool pendingEnabled = optionLayer.getPendingEnabled();
        float pendingStrength = optionLayer.getPendingBlendStrength();
        float pendingThreshold = optionLayer.getPendingBlendThreshold();
        const bool hasBlendControls = (hasSaveableConfig && !isUserLayer) || optionLayer.hasHostBlend();
        const bool isLayerActive = (!hasSaveableConfig && !optionLayer.hasHostBlend()) || (pendingEnabled && pendingStrength > pendingThreshold);
        
        // Apply header styling
        bool pushedStyle = false;
        if (!isLayerActive) {
          ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
          pushedStyle = true;
        } else if (hasUnsaved) {
          ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.8f, 0.2f, 1.0f));
          pushedStyle = true;
        }
        
        // Build tooltip
        std::string tooltipText;
        if (isQualityLayer) {
          tooltipText = "Quality preset settings (highest priority). Empty when Graphics Preset is Custom.";
        } else if (isUserLayer) {
          tooltipText = "A User's local graphics settings.  Overrides all other layers except Quality Presets.";
        } else if (isDefaultLayer) {
          tooltipText = "Default values for each option, as defined in RtxOptions.md.";
        } else {
          tooltipText = optionLayer.getName();
        }
        if (!optionLayer.getFilePath().empty() && optionLayer.getFilePath() != optionLayer.getName()) {
          tooltipText += "\nFile: " + optionLayer.getFilePath();
        }
        if (hasUnsaved) {
          tooltipText += "\n[Has unsaved changes]";
        }
        
        bool headerOpen = IMGUI_ADD_TOOLTIP(RemixGui::CollapsingHeader(optionLayerText.c_str(), collapsingHeaderClosedFlags), tooltipText.c_str());
        
        if (pushedStyle) {
          ImGui::PopStyleColor();
        }
        
        if (headerOpen) {
          ImGui::Indent();
          
          // Priority display
          if (isQualityLayer) {
            ImGui::Text("Priority: MAX");
            if (ImGui::IsItemHovered()) {
              ImGui::SetTooltip("Highest possible priority - quality preset settings control these options when preset is not Custom.\nThis layer is empty when Graphics Preset is set to Custom.");
            }
          } else if (isUserLayer) {
            ImGui::Text("Priority: MAX - 1");
            if (ImGui::IsItemHovered()) {
              ImGui::SetTooltip("Second highest priority - user settings that override all layers except Quality Presets.\nWhen Graphics Preset is Custom, this becomes the effective highest priority layer.");
            }
          } else if (isDefaultLayer) {
            ImGui::Text("Priority: 0");
            if (ImGui::IsItemHovered()) {
              ImGui::SetTooltip("Lowest possible priority - every other layer will be applied on top of this layer.");
            }
          } else {
            ImGui::Text("Priority: %u", optionLayer.getLayerKey().priority);
            if (ImGui::IsItemHovered()) {
              ImGui::SetTooltip(
                "Layers are applied starting with the lowest priority layer, ending with the highest.\n"
                "Each layer overrides the values written before it.\n"
                "If a layer's blendWeight is not 1 and the option is a float or Vector type,\n"
                "then the values will be calculated as LERP(previousValue, layerValue, blendWeight).");
            }
          }
          
          // Enable/blend controls only for saveable config layers (Remix Config, dynamically loaded mods) and host layers.
          if (hasBlendControls) {
            const std::string optionLayerEnabledText = "Enabled###Enabled_" + displayName;
            const std::string optionLayerStrengthText = " Strength###Strength_" + displayName;
            const std::string optionLayerThresholdText = " Threshold###Threshold_" + displayName;
            
            if (IMGUI_ADD_TOOLTIP(ImGui::Checkbox(optionLayerEnabledText.c_str(), &pendingEnabled), "Check to enable the option layer. Uncheck to disable it.")) {
              optionLayer.requestEnabled(pendingEnabled);
            }

            if (IMGUI_ADD_TOOLTIP(ImGui::SliderFloat(optionLayerStrengthText.c_str(), &pendingStrength, 0.0f, 1.0f),
                                  "Adjusts the blending strength of this option layer (0 = off, 1 = full effect).")) {
              if (optionLayer.hasHostBlend()) {
                optionLayer.setHostBlend({ pendingStrength, pendingThreshold });
              } else {
                optionLayer.requestBlendStrength(pendingStrength);
              }
            }

            if (IMGUI_ADD_TOOLTIP(ImGui::SliderFloat(optionLayerThresholdText.c_str(), &pendingThreshold, 0.0f, 1.0f),
                                  "Sets the blending strength threshold for this option layer.")) {
              if (optionLayer.hasHostBlend()) {
                optionLayer.setHostBlend({ pendingStrength, pendingThreshold });
              } else {
                optionLayer.requestBlendThreshold(pendingThreshold);
              }
            }
          }
          
          // Action buttons only for saveable config layers
          if (hasSaveableConfig) {
            OptionLayerUI::renderLayerButtons(optionLayerPtr.get(), displayName.c_str());
          }
          
          // Contents section
          const std::string optionLayerContentsText = "Contents###Contents_" + displayName;
          if (RemixGui::CollapsingHeader(optionLayerContentsText.c_str(), collapsingHeaderClosedFlags)) {
            ImGui::Indent();
            OptionLayerUI::displayContents(optionLayer, filterLower);
            ImGui::Unindent();
          }
          
          ImGui::Unindent();
        }
      }

      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("UI Options")) {
      ImGui::Indent();

      if (m_pendingUIOptionsScroll) {
        ImGui::SetScrollHereY(0.0f);
        m_pendingUIOptionsScroll = false;
      }

      {
        if (RemixGui::Checkbox("Compact UI", &compactGuiObject())) {
          // Scroll to UI Options on the next frame
          m_pendingUIOptionsScroll = true;
        }
      }

      RemixGui::Checkbox("Always Developer Menu", &RtxOptions::defaultToAdvancedUIObject());

      RemixGui::InputText("Product Name", &productNameObject());
      RemixGui::InputText("Donate Link", &donateUrlObject());

      if (RemixGui::SliderFloat("Background Alpha", &backgroundAlphaObject(), 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
        adjustStyleBackgroundAlpha(backgroundAlpha());
      }

      
      if (RemixGui::Checkbox("Use Large UI", &largeUiModeObject())) {
        m_pendingUIOptionsScroll = true;
      }

      RemixGui::Checkbox("Problem Notice", &FaultNotice::enableObject());
      // Not greyed out with the notice off: the player menu's Help section uses them either way.
      RemixGui::InputText("Problem Notice Report Channel", &FaultNotice::supportChannelObject());
      RemixGui::InputText("Problem Notice Help Link", &FaultNotice::supportUrlObject());

      {
        constexpr float indent = 60.0f;
        ImGui::PushID("gui theme");
        ImGui::Dummy(ImVec2(0, 2));
        ImGui::Text("GUI Theme:");
        ImGui::PushItemWidth(ImGui::GetContentRegionMax().x - indent);

        if (themeCombo.getKey(&themeGuiObject())) {
          m_pendingUIOptionsScroll = true;
        }

        ImGui::PopItemWidth();
        ImGui::PopID();
      }

      ImGui::Unindent();
    }

    ImGui::PopItemWidth();
  }

  namespace {
    Vector2i tovec2i(const ImVec2& v) {
      return Vector2i { static_cast<int>(v.x), static_cast<int>(v.y) };
    };

    bool isWorldTextureSelectionAllowed() {
      // mouse cursor is not obstructed by any imgui window
      return !ImGui::GetIO().WantCaptureMouse;
    }

    bool isMaterialReplacement(SceneManager& sceneManager, XXH64_hash_t texHash) {
      return sceneManager.getAssetReplacer()->getReplacementMaterial(texHash) != nullptr;
    }

    std::string makeTextureInfo(XXH64_hash_t texHash, bool isMaterialReplacement, bool includeLayerInfo = true) {
      const std::lock_guard<std::recursive_mutex> lock(g_imguiTextureMapMutex);
      auto iter = g_imguiTextureMap.find(texHash);
      if (iter == g_imguiTextureMap.end()) {
        return {};
      }
      const auto& imageInfo = iter->second.imageView->imageInfo();

      const auto isRT = (imageInfo.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);

      const auto vkFormatName = (std::stringstream{} << imageInfo.format).str();
      const auto formatName = std::string_view { vkFormatName }.substr(std::string_view{"VK_FORMAT_"}.length());

      auto str = std::ostringstream {};
      str << (isMaterialReplacement ? "Replaced material" : "Legacy material") << '\n';
      str << (isRT ? "Render Target " : "Texture ") << imageInfo.extent.width << 'x' << imageInfo.extent.height << '\n';
      str << formatName << '\n';
      str << "Hash: " << hashToString(texHash) << '\n';
      
      if (!includeLayerInfo) {
        return str.str();
      }
      
      // For each category, show which layers add/remove this hash
      for (const auto& category : rtxTextureOptions) {
        if (!category.textureSetOption) {
          continue;
        }
        
        std::string layerValues = RemixGui::FormatOptionLayerValues(category.textureSetOption, texHash, true);
        if (!layerValues.empty()) {
          str << '\n' << category.displayName << ":\n" << layerValues;
        }
      }
      
      return str.str();
    }

    std::string buildTextureCategoryTooltip(const RtxTextureOption& category,
                                            std::optional<XXH64_hash_t> texHash = std::nullopt) {
      if (!category.textureSetOption) {
        assert(false && "Texture category is missing an RTX option.");
        return category.displayName;
      }

      std::string tooltipText;
      const char* description = category.textureSetOption->getDescription();
      if (description && description[0] != '\0') {
        tooltipText = description;
        tooltipText += "\n\n";
      }

      tooltipText += category.textureSetOption->getFullName();

      if (texHash.has_value()) {
        std::string layerValues = RemixGui::FormatOptionLayerValues(category.textureSetOption, texHash, false);
        if (!layerValues.empty()) {
          tooltipText += "\n\nPer-layer status for this hash:\n";
          tooltipText += layerValues;
        }
      }

      return tooltipText;
    }

    float computeTexturePopupLabelColumnWidth(uint32_t textureFeatureFlags) {
      float maxWidth = 0.0f;
      for (const auto& rtxOption : rtxTextureOptions) {
        if ((rtxOption.featureFlagMask & textureFeatureFlags) != rtxOption.featureFlagMask) {
          continue;
        }
        const std::string labelForWidth = std::string(rtxOption.displayName) + " [!]";
        maxWidth = ImMax(maxWidth, ImGui::CalcTextSize(labelForWidth.c_str()).x);
      }
      return maxWidth + ImGui::GetStyle().FramePadding.x * 2.0f;
    }

    void toggleTextureSelection(XXH64_hash_t textureHash, const char* uniqueId, RtxOption<fast_unordered_set>* textureSet) {
      if (textureHash == kEmptyHash) {
        return;
      }
      
      // Determine if user wants to add (currently unchecked) or remove (currently checked)
      const bool userWantsRemove = textureSet->containsHash(textureHash);

      // Analyze the layer state in a single pass
      const RtxOptionLayer* targetLayer = textureSet->getTargetLayer();
      const auto& targetKey = targetLayer->getLayerKey();
      
      // Track target layer's opinion and strongest weaker layer's opinion
      bool targetHasPositive = false;
      bool targetHasNegative = false;
      bool weakerLayerAddsHash = false;  // True if strongest weaker layer adds this hash
      
      textureSet->forEachLayerValue([&](const RtxOptionLayer* layer, const GenericValue& value) {
        const HashSetLayer* hashSet = value.hashSet;
        const auto& layerKey = layer->getLayerKey();
        
        if (layerKey == targetKey) {
          targetHasPositive = hashSet->hasPositive(textureHash);
          targetHasNegative = hashSet->hasNegative(textureHash);
        } else if (targetKey < layerKey) {
          // First weaker layer with an opinion - determines what happens without target layer
          weakerLayerAddsHash = hashSet->hasPositive(textureHash);
          return false; // Stop iteration
        }
        return true; // Continue
      }, textureHash);

      // Lambda to apply the user's intended action to the target layer
      auto applyAction = [textureSet, textureHash, targetLayer, userWantsRemove, weakerLayerAddsHash, uniqueId,
                          targetHasPositive, targetHasNegative]() {
        const char* action;
        if (userWantsRemove) {
          // User wants to remove this hash from the resolved set
          if (!targetHasNegative) {
            // Either the target has a positive opinion, or no opinion at all
            // In both cases, create a negative opinion to express "I don't want this"
            textureSet->removeHash(textureHash, targetLayer);
            action = "removed (negative opinion)";
          } else {
            // Already has a negative opinion - nothing to do
            action = "already removed";
          }
        } else {
          // User wants to add this hash to the resolved set
          if (!targetHasPositive) {
            // Either the target has a negative opinion, or no opinion at all
            // In both cases, create a positive opinion to express "I want this"
            textureSet->addHash(textureHash, targetLayer);
            action = "added (positive opinion)";
          } else {
            // Already has a positive opinion - nothing to do
            action = "already added";
          }
        }

        char buffer[256];
        sprintf_s(buffer, "%s - %s %016llX\n", uniqueId, action, textureHash);
        Logger::info(buffer);
      };

      // Check for blocking layers using the standardized popup system.
      // If blocked, popup is shown and applyAction will be called after user clears blockers.
      // If not blocked, apply directly.
      if (!RemixGui::CheckRtxOptionPopups(textureSet, textureHash, applyAction)) {
        applyAction();
      }
    }

    RtxOption<fast_unordered_set>* findTextureSetByUniqueId(const char* uniqueId) {
      if (uniqueId) {
        for (RtxTextureOption& category : rtxTextureOptions) {
          if (strcmp(category.uniqueId, uniqueId) == 0) {
            return category.textureSetOption;
          }
        }
      }
      return nullptr;
    }

    namespace texture_popup {
      constexpr char POPUP_NAME[] = "rtx_texture_selection_popup";

      bool lastOpenCategoryActive { false };
      std::string lastOpenCategoryId {};

      bool g_wasLeftClick { false };

      // need to keep a reference to a texture that was passed to 'open()',
      // as 'open()' is called only once, but popup needs to reference that texture throughout open-close
      std::atomic<XXH64_hash_t> g_holdingTexture {};
      bool g_openWhenAvailable {};

      void openImguiPopupOrToggle() {
        // don't show popup window and toggle the list directly,
        // if was a left mouse click in the splitted lists
        bool toggleWithoutPopup = ImGUI::showLegacyTextureGui() &&
                                  g_wasLeftClick &&
                                  !lastOpenCategoryId.empty();
        g_wasLeftClick = false;

        if (toggleWithoutPopup) {
          if (auto textureSet = findTextureSetByUniqueId(lastOpenCategoryId.c_str())) {
            toggleTextureSelection(g_holdingTexture.load(),
                                   lastOpenCategoryId.c_str(),
                                   textureSet);
          }
        } else {
          ImGui::OpenPopup(POPUP_NAME);
        }
      }

      void open(std::optional<XXH64_hash_t> texHash) {
        g_holdingTexture.exchange(texHash.value_or(kEmptyHash));
        g_openWhenAvailable = false;
        // no need to wait, open immediately
        openImguiPopupOrToggle();
      }

      void openAsync() {
        g_holdingTexture.exchange(kEmptyHash);
        g_openWhenAvailable = true;
      }

      bool isOpened() {
        return ImGui::IsPopupOpen(POPUP_NAME);
      }

      // Returns a texture hash that it holds, if the popup is opened.
      // Must be called every frame.
      std::optional<XXH64_hash_t> produce(SceneManager& sceneMgr) {
        // delayed open, if waiting async to set g_holdingTexture
        if (g_openWhenAvailable) {
          if (g_holdingTexture.load() != kEmptyHash) {
            openImguiPopupOrToggle();
            g_openWhenAvailable = false;
          }
        }

        const XXH64_hash_t texHashForSizing = g_holdingTexture.load();
        float texturePopupLabelColumnW = 0.0f;
        if (texHashForSizing != kEmptyHash) {
          uint32_t textureFeatureFlagsForSizing = 0;
          const std::lock_guard<std::recursive_mutex> lock(g_imguiTextureMapMutex);
          const auto pairForSizing = g_imguiTextureMap.find(texHashForSizing);
          if (pairForSizing != g_imguiTextureMap.end()) {
            textureFeatureFlagsForSizing = pairForSizing->second.textureFeatureFlags;
          }
          texturePopupLabelColumnW = computeTexturePopupLabelColumnWidth(textureFeatureFlagsForSizing);
          if (ImGui::IsPopupOpen(POPUP_NAME, ImGuiPopupFlags_None)) {
            const ImGuiStyle& sizingStyle = ImGui::GetStyle();
            const float minPopupW =
              texturePopupLabelColumnW + sizingStyle.ItemInnerSpacing.x + ImGui::GetFrameHeight() + sizingStyle.WindowPadding.x * 2.0f;
            ImGui::SetNextWindowSizeConstraints(ImVec2(minPopupW, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
          }
        }

        if (ImGui::BeginPopup(POPUP_NAME)) {
          const XXH64_hash_t texHash = g_holdingTexture.load();
          if (texHash != kEmptyHash) {
            ImGui::Text("Texture Info:\n%s", makeTextureInfo(texHash, isMaterialReplacement(sceneMgr, texHash), false).c_str());
            if (ImGui::Button("Copy Texture hash##texture_popup")) {
              ImGui::SetClipboardText(hashToString(texHash).c_str());
            }
            uint32_t textureFeatureFlags = 0;
            {
              const std::lock_guard<std::recursive_mutex> lock(g_imguiTextureMapMutex);
              const auto& pair = g_imguiTextureMap.find(texHash);
              if (pair != g_imguiTextureMap.end()) {
                textureFeatureFlags = pair->second.textureFeatureFlags;
              }
            }
            RemixGui::PushLabelColumnFixedWidth(texturePopupLabelColumnW);
            for (auto& rtxOption : rtxTextureOptions) {
              rtxOption.bufferToggle = rtxOption.textureSetOption->containsHash(texHash);
              if ((rtxOption.featureFlagMask & textureFeatureFlags) != rtxOption.featureFlagMask) {
                // option requires a feature, but the texture doesn't have that feature.
                continue;
              }
              
              // Quick check for blocking layer (need this for display name)
              bool hasBlockingLayer = false;
              const RtxOptionLayer* targetLayer = rtxOption.textureSetOption->getTargetLayer();
              if (targetLayer) {
                hasBlockingLayer = rtxOption.textureSetOption->getBlockingLayer(targetLayer, texHash) != nullptr;
              }
              
              // Build display name with warning indicator if hash is blocked by higher priority layer
              std::string displayName = rtxOption.displayName;
              if (hasBlockingLayer) {
                displayName = std::string(rtxOption.displayName) + " [!]";
              }

              const bool toggleChanged = RemixGui::Checkbox(displayName.c_str(), &rtxOption.bufferToggle);
              const bool showTooltip = ImGui::IsItemHovered();

              if (toggleChanged) {
                toggleTextureSelection(texHash, rtxOption.uniqueId, rtxOption.textureSetOption);
              }
              
              // Only build the expensive tooltip when this item is actually hovered.
              if (showTooltip) {
                std::string tooltipText = buildTextureCategoryTooltip(rtxOption, texHash);
                RemixGui::SetTooltipUnformatted(tooltipText.c_str());
              }
            }
            RemixGui::PopLabelColumnFixedWidth();

            ImGui::EndPopup();
            return texHash;
          }
          ImGui::EndPopup();
          return {};
        } else {
          // popup is closed, forget texture
          g_holdingTexture.exchange(kEmptyHash);
          return {};
        }
      }
    }

    // NOTE: this is temporary, might need to show a full replacement material info
    namespace replacement_popup {
      double g_startTime { 0 };

      void open(uint32_t surfMaterialIndex) {
        g_startTime = ImGui::GetTime();
      }

      // Must be called every frame.
      std::optional< uint32_t > produce(SceneManager& sceneMgr) {
        // if mouse is now over imgui windows or there was a click, close this tooltip
        if (ImGui::GetIO().WantCaptureMouse ||
            ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
            ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
            ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
          g_startTime = 0;
        }
        if (ImGui::GetTime() - g_startTime < 1.5f) {
          ImGui::SetTooltip("Replacement material");
        }
        return {};
      }
    }

    float fract(float v) {
      return v - std::floor(v);
    }

    // should be in sync with post_fx_highlight.comp.slang::highlightIntensity(),
    // so animation of post-effect highlight and UI are same
    float animatedHighlightIntensity(uint64_t timeSinceStartMS) {
      constexpr float ymax = 0.65f;
      float t10 = 1.0f - fract(static_cast<float>(timeSinceStartMS) / 1000.0f);
      return clamp(t10 > ymax ? t10 - (1.0f - ymax) : t10, 0.0f, 1.0f) / ymax;
    }

    constexpr const char* Uncategorized = "_nocategory";
  } // anonymous namespace

  void ImGUI::showTextureSelectionGrid(const Rc<DxvkContext>& ctx, const char* uniqueId, const uint32_t texturesPerRow, const float thumbnailSize, const float minChildHeight) {
    ImGui::PushID(uniqueId);
    auto common = ctx->getCommonObjects();
    uint32_t cnt = 0;
    float x = 0;
    const float startX = ImGui::GetCursorPosX();
    const float thumbnailSpacing = ImGui::GetStyle().ItemSpacing.x;
    const float thumbnailPadding = ImGui::GetStyle().CellPadding.x;

    bool isListFiltered = false;
    RtxTextureOption listRtxOption{};

    for (auto rtxOption : rtxTextureOptions) {
      if (strcmp(rtxOption.uniqueId, uniqueId) == 0) {
        listRtxOption = rtxOption;
        isListFiltered = true;
        break;
      }
    }

    const ImVec2 availableSize = ImGui::GetContentRegionAvail();
    const float childWindowHeight = minChildHeight <= 600.0f ? minChildHeight
                                                             : availableSize.y < 600 ? 600.0f : availableSize.y;
    ImGuiWindowFlags window_flags = ImGuiWindowFlags_None;
    ImGui::BeginChild(str::format("Child", uniqueId).c_str(), ImVec2(availableSize.x, childWindowHeight), false, window_flags);

    bool clickedOnTextureButton = false;
    static std::atomic<XXH64_hash_t> g_jumpto {};

    const XXH64_hash_t textureInPopup = texture_popup::g_holdingTexture.load();

    auto foundTextureHash = std::optional<XXH64_hash_t> {};
    auto highlightColor = HighlightColor::World;

    const std::lock_guard<std::recursive_mutex> textureMapLock(g_imguiTextureMapMutex);
    for (auto& [texHash, texImgui] : g_imguiTextureMap) {
      bool textureHasSelection = false;

      if (isListFiltered) {
        const auto& textureSet = listRtxOption.textureSetOption->get();
        textureHasSelection = listRtxOption.textureSetOption->containsHash(texHash);

        if ((listRtxOption.featureFlagMask & texImgui.textureFeatureFlags) != listRtxOption.featureFlagMask) {
          // If the list needs to be filtered by texture feature, skip it for this category.
          continue;
        }
      } else {
        for (const auto rtxOption : rtxTextureOptions) {
          textureHasSelection = rtxOption.textureSetOption->containsHash(texHash);
          if (textureHasSelection) {
            break;
          }
        }
      }

      // Only apply "show assigned only" filtering when using the legacy split texture GUI
      // When showLegacyTextureGui() is false, we want to show ALL textures in the single grid
      if (showLegacyTextureGui() && legacyTextureGuiShowAssignedOnly()) {
        if (std::string_view { uniqueId } == Uncategorized) {
          if (textureHasSelection) {
            continue; // Currently handling the uncategorized texture tab and current texture is assigned to a category -> skip
          }
        } else {
          if (!textureHasSelection) {
            continue; // Texture is not assigned to this category -> skip
          }
        }
      }

      if (texHash == textureInPopup || texHash == g_jumpto.load()) {
        const auto blueColor = ImGui::GetStyleColorVec4(ImGuiCol_Button);
        const auto nvidiaColor = ImVec4(0.462745f, 0.725490f, 0.f, 1.f);

        const auto color = (texHash == textureInPopup ? blueColor : nvidiaColor);
        const float anim = animatedHighlightIntensity(GlobalTime::get().absoluteTimeMs());
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(anim * color.x, anim * color.y, anim * color.z, 1.f));
      } else if (textureHasSelection) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.996078f, 0.329412f, 0.f, 1.f));
      } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.f, 0.f, 0.f, 1.00f));
      }

      // Lazily create the tex ID ImGUI wants
      if (texImgui.texID == VK_NULL_HANDLE) {
        texImgui.texID = ImGui_ImplDxvk::AddTexture(nullptr, texImgui.imageView);

        if (texImgui.texID == VK_NULL_HANDLE) {
          ONCE(Logger::err("Failed to allocate ImGUI handle for texture, likely because we're trying to render more textures than VkDescriptorPoolCreateInfo::maxSets.  As such, we will truncate the texture list to show only what we can."));
          return;
        }
      }

      const auto& imageInfo = texImgui.imageView->imageInfo();

      // Calculate thumbnail extent with respect to image aspect
      const float aspect = static_cast<float>(imageInfo.extent.width) / imageInfo.extent.height;
      const ImVec2 extent {
        aspect >= 1.f ? thumbnailSize : thumbnailSize * aspect,
        aspect <= 1.f ? thumbnailSize : thumbnailSize / aspect
      };

      // Align thumbnail image button
      const float y = ImGui::GetCursorPosY();
      ImGui::SetCursorPosX(x + startX + (thumbnailSize - extent.x) / 2.f);
      ImGui::SetCursorPosY(y + (thumbnailSize - extent.y) / 2.f);

      // An ImageButton's ID is its texID alone, so thumbnails that share an image view would share one widget.
      ImGui::PushID(reinterpret_cast<const void*>(static_cast<uintptr_t>(texHash)));
      if (ImGui::ImageButton(texImgui.texID, extent)) {
        clickedOnTextureButton = true;
        texture_popup::g_wasLeftClick = true;
      }
      ImGui::PopID();

      if (!showLegacyTextureGui() || uniqueId == texture_popup::lastOpenCategoryId) {
        if (g_jumpto.load() == texHash) {
          ImGui::SetScrollHereY(0);
          g_jumpto.exchange(kEmptyHash);
        }
      }

      if (!texture_popup::isOpened()) {
        // if ImageButton is hovered
        if (ImGui::IsItemHovered()) {
          // imgui doesn't have right-click on a button, emulate it
          if (showLegacyTextureGui()) {
            if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
              clickedOnTextureButton = true;
              texture_popup::g_wasLeftClick = false;
            }
          }

          foundTextureHash = texHash;
          highlightColor = HighlightColor::UI;

          // show additional info
          std::string rtxTextureSelection;
          for (auto& rtxOption : rtxTextureOptions) {
            if (rtxOption.textureSetOption->containsHash(texHash)) {
              if (rtxTextureSelection.empty()) {
                rtxTextureSelection = "\n";
              }
              rtxTextureSelection = str::format(rtxTextureSelection, " - ", rtxOption.displayName, "\n");
            }
          }
          ImGui::SetTooltip("%s\n(Left click to assign categories. Middle click to copy a texture hash.)\n\nCurrent categories:%s",
                            makeTextureInfo(texHash, isMaterialReplacement(common->getSceneManager(), texHash)).c_str(),
                            rtxTextureSelection.empty() ? "\n - None\n" : rtxTextureSelection.c_str());
          if (ImGui::IsMouseReleased(ImGuiMouseButton_Middle)) {
            ImGui::SetClipboardText(hashToString(texHash).c_str());
          }
          texture_popup::lastOpenCategoryId = uniqueId;
        }
      }

      ImGui::PopStyleColor(1);

      if (++cnt % texturesPerRow != 0) {
        x += thumbnailSize + thumbnailSpacing + thumbnailPadding;
        ImGui::SetCursorPosY(y);
      } else {
        x = 0;
        ImGui::SetCursorPosY(y + thumbnailSize + thumbnailSpacing + thumbnailPadding);
      }
    }

    // popup for texture selection from world / ui
    // Only the "active" category is allowed to control the texture popup and highlighting logic
    if (!showLegacyTextureGui() || uniqueId == texture_popup::lastOpenCategoryId) {
      const bool wasUIClick = 
        !texture_popup::isOpened() && 
        clickedOnTextureButton;

      const bool wasWorldClick =
        isWorldTextureSelectionAllowed() &&
        !texture_popup::isOpened() &&
        !clickedOnTextureButton && 
        (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right));

      if (wasUIClick) {
        texture_popup::open(foundTextureHash);
      } else if (wasWorldClick) {
        texture_popup::g_wasLeftClick = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        // open as empty
        texture_popup::openAsync();
        // and make a request on a mouse click
        common->metaDebugView().ObjectPicking.request(
          tovec2i(ImGui::GetMousePos()),
          tovec2i(ImGui::GetMousePos()) + Vector2i { 1, 1 },

          // and callback on result:
          [](std::vector<ObjectPickingValue>&& objectPickingValues, std::optional<XXH64_hash_t> legacyTextureHash) {
            // assert(legacyTextureHash);
            // found asynchronously the legacy texture hash, place it into texture_popup; so we would highlight it
            texture_popup::g_holdingTexture.exchange(legacyTextureHash.value_or(kEmptyHash));
            // move UI menu focus
            g_jumpto.exchange(legacyTextureHash.value_or(kEmptyHash));
          });
      }

      if (wasUIClick) {
        texture_popup::lastOpenCategoryId = uniqueId;
      }

      auto texHashToHighlight = std::optional<XXH64_hash_t>{};

      // top priority for what's inside a currently open texture popup
      if (auto texInPopup = texture_popup::produce(common->getSceneManager())) {
        texHashToHighlight = *texInPopup;
        highlightColor = HighlightColor::UI;
      } else {
        if (foundTextureHash) {
          texHashToHighlight = *foundTextureHash;
        }
      }

      if (texHashToHighlight) {
        common->metaDebugView().Highlighting.requestHighlighting(*texHashToHighlight, highlightColor, ctx->getDevice()->getCurrentFrameId());
      } else {
        // if no hash to highlight: world -- highlight under a mouse cursor, ui - just desaturate
        if (isWorldTextureSelectionAllowed()) {
          common->metaDebugView().Highlighting.requestHighlighting(tovec2i(ImGui::GetMousePos()), highlightColor, ctx->getDevice()->getCurrentFrameId());
        } else {
          common->metaDebugView().Highlighting.requestHighlighting(XXH64_hash_t { kEmptyHash }, HighlightColor::UI, ctx->getDevice()->getCurrentFrameId());
        }
      }

      // checked after the last 'showTextureSelectionGrid' call to see if saved category is still active
      texture_popup::lastOpenCategoryActive = true;
    }

    ImGui::EndChild();

    ImGui::NewLine();
    ImGui::PopID();
  }

  namespace {
    // The mod order and the clashes between mods, read only. See documentation/RemixModOrder.md.
    void showModConflicts(const ModConflictReport& report) {
      static const char* const kKindNames[] = { "materials", "meshes", "lights" };
      static const char* const kKindPrefixes[] = { "mat_", "mesh_", "light_" };
      static const char* const kRuleNames[] = { "ownership file", "dependency", "name", "load order" };

      ImGui::TextWrapped("Mods from lowest to highest precedence. When several replace the same asset, the last one wins, "
                         "unless the asset's ownership file in rtx-remix/mods/owners names another of them.");
      for (size_t i = 0; i < report.mods.size(); ++i) {
        const ModConflictReport::ModEntry& mod = report.mods[i];
        ImGui::Text("%zu. %s  (%zu %s, %zu %s, %zu %s)", i + 1, mod.name.c_str(),
                    mod.replacedCounts[0], kKindNames[0], mod.replacedCounts[1], kKindNames[1],
                    mod.replacedCounts[2], kKindNames[2]);
        if (!mod.dependencies.empty()) {
          std::string dependencies;
          for (const std::string& dependency : mod.dependencies) {
            dependencies += (dependencies.empty() ? "" : ", ") + dependency;
          }
          ImGui::TextDisabled("    depends on %s", dependencies.c_str());
        }
      }

      RemixGui::Separator();
      if (report.clashes.empty()) {
        ImGui::Text("No asset is replaced by more than one mod.");
        return;
      }
      ImGui::Text("%zu assets are replaced by more than one mod:", report.clashes.size());
      const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
      const float height = std::min(rowHeight * static_cast<float>(report.clashes.size()) + rowHeight, 300.0f);
      ImGui::BeginChild("##modClashes", ImVec2(0.0f, height), true);
      ImGuiListClipper clipper;
      clipper.Begin(static_cast<int>(report.clashes.size()));
      while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
          const ModConflictReport::Clash& clash = report.clashes[static_cast<size_t>(row)];
          std::string losers;
          for (const std::string& mod : clash.mods) {
            if (mod != clash.winner) {
              losers += (losers.empty() ? "" : ", ") + mod;
            }
          }
          ImGui::Text("%s%016llX: %s wins over %s (%s)%s%s", kKindPrefixes[static_cast<size_t>(clash.kind)],
                      static_cast<unsigned long long>(clash.hash), clash.winner.c_str(), losers.c_str(),
                      kRuleNames[static_cast<size_t>(clash.rule)],
                      clash.staleOwner.empty() ? "" : ", stale ownership file names ", clash.staleOwner.c_str());
        }
      }
      ImGui::EndChild();
    }
  }

  void ImGUI::showEnhancementsWindow(const Rc<DxvkContext>& ctx) {
    ImGui::PushItemWidth(largeUiMode() ? m_largeWindowWidgetWidth : m_regularWindowWidgetWidth);

    m_capture->show(ctx);
    
    if(RemixGui::CollapsingHeader("Enhancements", collapsingHeaderFlags | ImGuiTreeNodeFlags_DefaultOpen)) {
      ImGui::Indent();
      showEnhancementsTab(ctx);
      ImGui::Unindent();
    }
    
    // Graph Visualization Section
    RemixGui::Separator();
    if (RemixGui::CollapsingHeader("Remix Logic", ImGuiTreeNodeFlags_DefaultOpen)) {
      ImGui::Indent();
      m_graphGUI->showGraphVisualization(ctx);
      ImGui::Unindent();
    }

    RemixGui::Separator();
    if (RemixGui::CollapsingHeader("Zones", collapsingHeaderFlags)) {
      ImGui::Indent();
      showZonesSection(ctx);
      ImGui::Unindent();
    }
  }
  
  void ImGUI::showEnhancementsTab(const Rc<DxvkContext>& ctx) {
    auto& replacer = ctx->getCommonObjects()->getSceneManager().getAssetReplacer();
    const auto states = replacer->getReplacementStates();
    if (states.empty()) {
      ImGui::Text("No USD enhancement mods detected. See documentation for how to use enhancements with Remix.");
    } else {
      const bool anyLoading = std::any_of(states.begin(), states.end(),
          [](const Mod::State& s) { return s.progressState != Mod::ProgressState::Unloaded
                                        && s.progressState != Mod::ProgressState::Loaded; });
      if (anyLoading) {
        ImGui::Text("Enhancement assets are loading...");
      } else {
        ImGui::Text("Mods Discovered: %zu", states.size());
      }
    }

    ImGui::BeginDisabled(replacer->isReloadPending());
    if (ImGui::Button("Reload Enhancements")) {
      replacer->requestReload();
    }
    ImGui::EndDisabled();

    RemixGui::Checkbox("Enable Enhanced Assets", &RtxOptions::enableReplacementAssetsObject());
    {
      ImGui::Indent();
      ImGui::BeginDisabled(!RtxOptions::enableReplacementAssets());

      RemixGui::Checkbox("Enable Enhanced Materials", &RtxOptions::enableReplacementMaterialsObject());
      RemixGui::Checkbox("Enable Enhanced Meshes", &RtxOptions::enableReplacementMeshesObject());
      RemixGui::Checkbox("Enable Enhanced Lights", &RtxOptions::enableReplacementLightsObject());
      RemixGui::DragInt("Max Lights per Instanced Draw (0 = all)", &RtxOptions::maxReplacementLightsPerInstancedDrawObject(), 4.f, 0, 65536);

      ImGui::EndDisabled();
      ImGui::Unindent();
    }

    RemixGui::Checkbox("Reload Enhancements on mod.usda change", &UsdMod::reloadOnChangedObject());
    ImGui::BeginDisabled(!UsdMod::reloadOnChanged());
    RemixGui::Checkbox("  Reload on any usd file change", &UsdMod::watchDependenciesObject());
    ImGui::EndDisabled();

    if (!states.empty() && RemixGui::CollapsingHeader("Mod Conflicts", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      showModConflicts(replacer->getModConflictReport());
      ImGui::Unindent();
    }
  }

  namespace {
    std::optional<float> calculateTextureCategoryHeight(bool onlySelected, const char* uniqueId,
                                                        uint32_t numThumbnailsPerRow, float thumbnailSize) {
      constexpr float HeightLimit = 600;
      if (strcmp(uniqueId, Uncategorized) == 0) {
        return HeightLimit;
      }

      const RtxOption<fast_unordered_set>* selected = nullptr;
      if (onlySelected) {
        const auto found = std::find_if(rtxTextureOptions.begin(), rtxTextureOptions.end(),
          [&](const RtxTextureOption& o) {
            return strcmp(o.uniqueId, uniqueId) == 0;
          });
        if (found == rtxTextureOptions.end() || !found->textureSetOption) {
          assert(0);
          return {};
        }
        selected = found->textureSetOption;
      }

      float height = -1;
      uint32_t textureCount = 0;
      const std::lock_guard<std::recursive_mutex> textureMapLock(g_imguiTextureMapMutex);
      for (const auto& [texHash, texImgui] : g_imguiTextureMap) {
        if (selected) {
          if (!selected->containsHash(texHash)) {
            continue;
          }
        }
        textureCount++;

        uint32_t rows = (textureCount + numThumbnailsPerRow - 1) / numThumbnailsPerRow;
        height = rows * thumbnailSize + 16.0f;
        if (height >= HeightLimit) {
          return HeightLimit;
        }
      }
      if (height <= 0) {
        return {};
      }
      assert(height >= thumbnailSize);
      return height;
    }
  }

  void ImGUI::showSetupWindow(const Rc<DxvkContext>& ctx) {
    static auto spacing = []() {
      ImGui::Dummy({ 0,2 });
    };
    static auto separator = []() {
      spacing();
      RemixGui::Separator();
      spacing();
    };

    constexpr ImGuiTabBarFlags tab_bar_flags = ImGuiTabBarFlags_NoCloseWithMiddleMouseButton;
    constexpr ImGuiTabItemFlags tab_item_flags = ImGuiTabItemFlags_NoCloseWithMiddleMouseButton;
    if (!ImGui::BeginTabBar("##showSetupWindow", tab_bar_flags)) {
      return;
    }
    ImGui::PushItemWidth(largeUiMode() ? m_largeWindowWidgetWidth : m_regularWindowWidgetWidth);

    texture_popup::lastOpenCategoryActive = false;

    const float thumbnailScale = RtxOptions::textureGridThumbnailScale();
    const float thumbnailSize = (120.f * thumbnailScale);
    const float thumbnailSpacing = ImGui::GetStyle().ItemSpacing.x;
    const float thumbnailPadding = ImGui::GetStyle().CellPadding.x;
    const uint32_t numThumbnailsPerRow = uint32_t(std::max(1.f, (m_windowWidth - 18.f) / (thumbnailSize + thumbnailSpacing + thumbnailPadding * 2.f)));

    if (IMGUI_ADD_TOOLTIP(ImGui::BeginTabItem("Step 1: Categorize Textures", nullptr, tab_item_flags), "Select texture definitions for Remix")) {
      spacing();
      RemixGui::Checkbox("Preserve discarded textures", &RtxOptions::keepTexturesForTaggingObject());
      showKeptTextures();
      separator();

      // set thumbnail size
      {
        constexpr int step = 25;
        int percentage = static_cast<int>(round(100.f * RtxOptions::textureGridThumbnailScale()));
        bool changed = false;

        float buttonsize = ImGui::GetFont() ? ImGui::GetFont()->FontSize * 1.3f : 4;
        if (ImGui::Button("-##thumbscale", { buttonsize, buttonsize })) {
          percentage = std::max(25, percentage - step);
          changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("+##thumbscale", { buttonsize, buttonsize })) {
          percentage = std::min(300, percentage + step);
          changed = true;
        }
        ImGui::SameLine();
        ImGui::Text("Texture Thumbnail Scale: %d%%", percentage);
        if (ImGui::IsItemHovered()) {
          RemixGui::SetTooltipUnformatted(RemixGui::BuildRtxOptionTooltip(&RtxOptions::textureGridThumbnailScale).c_str());
        }

        if (changed) {
          RemixGui::CheckRtxOptionPopups(&RtxOptions::textureGridThumbnailScaleObject());
          RtxOptions::textureGridThumbnailScale.setDeferred(static_cast<float>(percentage) / 100.f);
        }
      }

      RemixGui::Checkbox("Split Texture Category List", &showLegacyTextureGuiObject());
      ImGui::BeginDisabled(!showLegacyTextureGui());
      RemixGui::Checkbox("Only Show Assigned Textures in Category Lists", &legacyTextureGuiShowAssignedOnlyObject());
      ImGui::EndDisabled();

      separator();

      // One-time migration button: only show if there are texture hashes incorrectly stored in user.conf
      {
        const RtxOptionLayer* userLayer = RtxOptionLayer::getUserLayer();
        bool hasTexturesInUserConf = false;
        if (userLayer) {
          for (const auto& rtxOption : rtxTextureOptions) {
            if (rtxOption.textureSetOption && rtxOption.textureSetOption->hasValueInLayer(userLayer)) {
              hasTexturesInUserConf = true;
              break;
            }
          }
        }
        
        if (hasTexturesInUserConf) {
          ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.7f, 0.4f, 0.1f, 1.0f));
          ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.8f, 0.5f, 0.2f, 1.0f));
          if (IMGUI_ADD_TOOLTIP(ImGui::Button("Migrate user.conf Textures"), 
              "One-time fix: Move texture hashes from user.conf to rtx.conf.\n\n"
              "In previous versions, texture categories were incorrectly saved to user.conf.\n"
              "This button migrates them to rtx.conf where they belong.\n\n"
              "After clicking, use 'Save rtx.conf Layer' to write changes to disk.")) {
            RtxOptionLayer* rtxConfLayer = RtxOptionLayer::getRtxConfLayer();
            if (rtxConfLayer) {
              for (auto& rtxOption : rtxTextureOptions) {
                if (rtxOption.textureSetOption) {
                  rtxOption.textureSetOption->moveLayerValue(userLayer, rtxConfLayer);
                }
              }
              Logger::info("[RTX Option]: Migrated texture hashes from user.conf to rtx.conf");
            }
          }
          ImGui::PopStyleColor(2);
          separator();
        }
      }

      if (showLegacyTextureGui()) {
        ImGui::TextUnformatted(
          "Hover over an object on screen, or an icon in the grid below.\n"
          "Left click to toggle the currently active category.\n"
          "Right click to open a category selection window.");
      } else {
        ImGui::TextUnformatted(
          "Hover over an object on screen, or an icon in the grid below.\n"
          "Left click to open a category selection window.");
      }

      spacing();

      if (!showLegacyTextureGui()) {
        showTextureSelectionGrid(ctx, Uncategorized, numThumbnailsPerRow, thumbnailSize);
      } else {

        auto showLegacyGui = [&](const char* uniqueId, const char* displayName, const char* description) {
          const bool countOnlySelected = legacyTextureGuiShowAssignedOnly() && !(strcmp(uniqueId, Uncategorized) == 0);
          const auto height = calculateTextureCategoryHeight(countOnlySelected, uniqueId, numThumbnailsPerRow, thumbnailSize);
          if (!height.has_value()) {
            ImGui::BeginDisabled(true);
            const auto label = displayName + std::string { " [Empty]" };
            RemixGui::CollapsingHeader(label.c_str(), collapsingHeaderClosedFlags);
            ImGui::EndDisabled();
            return;
          }
          const bool isForToggle = (texture_popup::lastOpenCategoryId == uniqueId);
          if (isForToggle) {
            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4 { 0.996078f, 0.329412f, 0.f, 1.f });
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4 { 0.996078f, 0.329412f, 0.f, 1.f });
          }
          if (IMGUI_ADD_TOOLTIP(RemixGui::CollapsingHeader(displayName, collapsingHeaderClosedFlags), description)) {
            if (height) {
              if (ImGui::IsItemToggledOpen() || texture_popup::lastOpenCategoryId.empty()) {
                // Update last opened category ID if texture category (RemixGui::CollapsingHeader) was just toggled open or if ID is empty
                texture_popup::lastOpenCategoryId = uniqueId;
              }

              showTextureSelectionGrid(ctx, uniqueId, numThumbnailsPerRow, thumbnailSize, *height);
            }
          }
          if (isForToggle) {
            ImGui::PopStyleColor(2);
          }
        };

        if (legacyTextureGuiShowAssignedOnly()) {
          showLegacyGui(Uncategorized, "Uncategorized", "Textures that are not assigned to any category");
          spacing();
        }
        for (const RtxTextureOption& category : rtxTextureOptions) {
          std::string categoryTooltip = buildTextureCategoryTooltip(category);
          showLegacyGui(category.uniqueId, category.displayName, categoryTooltip.c_str());
        }

        // Check if last saved category was closed this frame
        if (!texture_popup::lastOpenCategoryActive) {
          texture_popup::lastOpenCategoryId.clear();
        }
      }

      //separator();
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Step 2: Parameter Tuning", nullptr, tab_item_flags)) {
      spacing();
      RemixGui::DragFloat("Scene Unit Scale", &RtxOptions::sceneScaleObject(), 0.00001f, 0.00001f, FLT_MAX, "%.5f", sliderFlags);
      ImGui::Indent();
      ImGui::TextWrapped("1 cm  =  %.2f game units", RtxOptions::sceneScale());
      ImGui::Unindent();
      RemixGui::Checkbox("Scene Z-Up", &RtxOptions::zUpObject());
      RemixGui::Checkbox("Scene Left-Handed Coordinate System", &RtxOptions::leftHandedCoordinateSystemObject());
      fusedWorldViewModeCombo.getKey(&RtxOptions::fusedWorldViewModeObject());
      RemixGui::Separator();

      RemixGui::DragFloat("Unique Object Search Distance", &RtxOptions::uniqueObjectDistanceObject(), 0.01f, FLT_MIN, FLT_MAX, "%.3f", sliderFlags);
      RemixGui::Separator();

      RemixGui::DragFloat("Vertex Color Strength", &RtxOptions::vertexColorStrengthObject(), 0.001f, 0.0f, 1.0f);
      RemixGui::Checkbox("Vertex Color Is Baked Lighting", &RtxOptions::vertexColorIsBakedLightingObject());
      RemixGui::Checkbox("Ignore All Baked Lighting", &RtxOptions::ignoreAllVertexColorBakedLightingObject());
      RemixGui::Separator();

      if (RemixGui::CollapsingHeader("Heuristics", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        frontend_ui::drawPanels(frontend_ui::Group::Heuristics);
        RemixGui::Checkbox("Always Calculate AABB (For Instance Matching)", &RtxOptions::enableAlwaysCalculateAABBObject());
        RemixGui::Checkbox("Skip Sky Fog Values", &RtxOptions::fogIgnoreSkyObject());
        RemixGui::Checkbox("Recompute Texture Hash On Write", &RtxOptions::recomputeTextureHashOnWriteObject());
        ImGui::Unindent();
      }

      if (RemixGui::CollapsingHeader("Texture Parameters", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        RemixGui::DragFloat("Force Cutout Alpha", &RtxOptions::forceCutoutAlphaObject(), 0.01f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("World Space UI Background Offset", &RtxOptions::worldSpaceUiBackgroundOffsetObject(), 0.01f, -FLT_MAX, FLT_MAX, "%.3f", sliderFlags);
        RemixGui::Checkbox("Ignore last texture stage", &RtxOptions::ignoreLastTextureStageObject());
        RemixGui::Checkbox("Enable Multiple Stage Texture Factor Blending", &RtxOptions::enableMultiStageTextureFactorBlendingObject());
        ImGui::Unindent();
      }

      frontend_ui::drawPanels(frontend_ui::Group::TuningSections);

      if (RemixGui::CollapsingHeader("View Model", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        RemixGui::Checkbox("Enable View Model", &RtxOptions::ViewModel::enableObject());
        RemixGui::SliderFloat("Max Z Threshold", &RtxOptions::ViewModel::maxZThresholdObject(), 0.0f, 1.0f);
        RemixGui::Checkbox("Virtual Instances", &RtxOptions::ViewModel::enableVirtualInstancesObject());
        RemixGui::Checkbox("Perspective Correction", &RtxOptions::ViewModel::perspectiveCorrectionObject());
        RemixGui::DragFloat("Scale", &RtxOptions::ViewModel::scaleObject(), 0.01f, 0.01f, 2.0f);
        RemixGui::Checkbox("Gate Stale Previous Positions", &RtxOptions::ViewModel::gatePreviousPositionsObject());
        ImGui::Unindent();
      }

      // NV-DXVK start: Sky appearance and game setup UI
      if (RemixGui::CollapsingHeader("Sky###Sky Tuning", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        showSkyImguiSettings(ctx.ptr());
        ImGui::Unindent();
      }
      // NV-DXVK end

      if (RtxOptions::Eye::showOptions() && RemixGui::CollapsingHeader("Eyes", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        RemixGui::Checkbox("Enable eye shading", &RtxOptions::Eye::enableObject());
        ImGui::BeginDisabled(!RtxOptions::Eye::enable());
        RemixGui::Checkbox("Detect texture-generation draw call as Eye", &RtxOptions::Eye::assumeViewTexgenModeAsEyeObject());
        RemixGui::DragFloat("Eye Whites Albedo Scale", &RtxOptions::Eye::eyeWhitesAlbedoScaleObject(), 0.01F);
        RemixGui::DragFloat("Base Reflectivity", &RtxOptions::Eye::baseReflectivityObject(), 0.001F, 0.F, 1.F);
        RemixGui::DragFloat("Normals: Eyeball Offset", &RtxOptions::Eye::eyeballSphereOffsetObject(), 0.001F);
        RemixGui::DragFloat("Normals: Cornea Offset", &RtxOptions::Eye::corneaSphereOffsetObject(), 0.001F);
        RemixGui::DragFloat("Iris Radius", &RtxOptions::Eye::irisRadiusObject(), 0.001F);
        RemixGui::DragFloat("Iris Depth", &RtxOptions::Eye::irisDepthObject(), 0.001F);
        ImGui::EndDisabled();
        ImGui::Unindent();
      }

      auto common = ctx->getCommonObjects();
      common->getSceneManager().getLightManager().showImguiSettings();

      showMaterialOptions();

      if (RemixGui::CollapsingHeader("Fog Tuning", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        ImGui::PushID("FogInfos");
        if (RemixGui::CollapsingHeader("Explanation", collapsingHeaderClosedFlags)) {
          ImGui::Indent();
          ImGui::TextWrapped("In D3D9, every draw call comes with its own fog settings."
            " In Remix pathtracing, all rays need to use the same fog setting."
            " So Remix will choose the earliest valid non-sky fog to use."

            "\n\nIn some games, fog can be used to indicate the player is inside some "
            "translucent medium, like being underwater.  In path tracing this is "
            "better represented as starting inside a translucent material.  To "
            "support this, you can copy one or more of the fog hashes listed below, "
            "and specify a translucent replacement material in your mod.usda."

            "\n\nThis replacement material should share transmittance and ior properties"
            " with your water material, but does not need any textures set."

            "\n\nReplacing a given fog state with a translucent material will disable that "
            "fog."
          );
          ImGui::Unindent();
        }

        constexpr static const char* fogModes[] = {
          "None",
          "Exp",
          "Exp2",
          "Linear",
        };

        {
          const std::lock_guard<std::mutex> lock(g_imguiFogMapMutex);
          for (const auto& pair : g_imguiFogMap) {
            const std::string hashString = hashToString(pair.first);
            const char* replaced = ctx->getCommonObjects()->getSceneManager().getAssetReplacer()->getReplacementMaterial(pair.first) ? 
              " (Replaced)" : "";
            const char* usedAsMain = (g_usedFogStateHash == pair.first) ? " (Used for Rendering)" : "";
            ImGui::Text("Hash: %s%s%s", hashString.c_str(), replaced, usedAsMain);
            const FogState& fog = pair.second;
            ImGui::Indent();

            if (ImGui::Button(str::format("Copy hash to clipboard##fog_list", hashString).c_str())) {
              ImGui::SetClipboardText(hashString.c_str());
            }
            if (uint32_t(fog.mode) < 4) {
              ImGui::Text("Mode: %s", fogModes[uint32_t(fog.mode)]);
            } else {
              ImGui::Text("Mode: unknown enum value: %u", uint32_t(fog.mode));
            }
            ImGui::Text("Color: %.2f %.2f %.2f", fog.color.r, fog.color.g, fog.color.b);
            ImGui::Text("Scale: %.2f", fog.scale);
            ImGui::Text("End: %.2f", fog.end);
            ImGui::Text("Density: %.2f", fog.density);
            
            ImGui::Unindent();
          }
        }
        ImGui::PopID();
        ImGui::Unindent();
      }

      if (RemixGui::CollapsingHeader("Input", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        RemixGui::Checkbox("Restore Mouse Position on Remix UI Close", &RtxOptions::restoreCursorPositionObject());
        ImGui::Unindent();
      }

      //separator();
      ImGui::EndTabItem();
    }

    ImGui::PopItemWidth();
    ImGui::EndTabBar();
  }

  void ImGUI::adjustStyleBackgroundAlpha(const float& alpha, ImGuiStyle* dst) {
    ImGuiStyle* style = dst ? dst : &ImGui::GetStyle();
    ImVec4& currColor = style->Colors[ImGuiCol_WindowBg];
    currColor.w = alpha;
  }

  void ImGUI::updateWindowWidths() {
    // Developer menu
    m_windowWidth = largeUiMode() ? m_largeWindowWidth : m_regularWindowWidth + (compactGui() ? 0.0f : 42.0f);
  }

  void ImGUI::setToolkitStyle(ImGuiStyle* dst) {
    ImGuiStyle* style = dst ? dst : &ImGui::GetStyle();

    style->Alpha = 1.0f;
    style->DisabledAlpha = 0.5f;

    style->WindowPadding = ImVec2(8.0f, 10.0f);
    style->FramePadding = compactGui() ? ImVec2(4.0f, 3.0f) : ImVec2(5.0f, 4.0f);
    style->CellPadding = ImVec2(5.0f, 4.0f);
    style->ItemSpacing = compactGui() ? ImVec2(8.0f, 4.0f) : ImVec2(3.0f, 5.0f);
    style->ItemInnerSpacing = ImVec2(4.0f, 4.0f);
    style->IndentSpacing = 10.0f;
    style->ColumnsMinSpacing = 10.0f;
    style->ScrollbarSize = 15.0f;
    style->GrabMinSize = 10.0f;

    style->WindowBorderSize = 1.5f;
    style->ChildBorderSize = 1.5f;
    style->PopupBorderSize = 1.5f;
    style->FrameBorderSize = 1.5f;
    style->TabBorderSize = 0.0f;

    style->WindowRounding = 0.0f;
    style->ChildRounding = 2.0f;
    style->FrameRounding = 3.0f;
    style->PopupRounding = 2.0f;
    style->ScrollbarRounding = 2.0f;
    style->GrabRounding = 1.0f;
    style->TabRounding = 2.0f;
    style->WindowMenuButtonPosition = ImGuiDir_None;

    style->WindowMinSize = ImVec2(32, 32);
    style->TouchExtraPadding = ImVec2(0, 0);
    style->LogSliderDeadzone = 4.0f;
    style->TabMinWidthForCloseButton = 0.0f;
    style->DisplayWindowPadding = ImVec2(19, 19);
    style->DisplaySafeAreaPadding = ImVec2(3, 3);
    style->MouseCursorScale = 1.0f;

    style->Colors[ImGuiCol_WindowBg] = ImVec4(0.188f, 0.188f, 0.188f, backgroundAlpha());
    style->Colors[ImGuiCol_PopupBg] = ImVec4(0.188f, 0.188f, 0.188f, 1.00f);
    style->Colors[ImGuiCol_Text] = ImVec4(0.8f, 0.8f, 0.8f, 1.00f);
    style->Colors[ImGuiCol_TextDisabled] = ImVec4(0.44f, 0.44f, 0.44f, 1.00f);
    style->Colors[ImGuiCol_ChildBg] = ImVec4(0.16f, 0.16f, 0.16f, 0.86f);
    style->Colors[ImGuiCol_Border] = ImVec4(0.34f, 0.34f, 0.34f, 1.0f);
    style->Colors[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    style->Colors[ImGuiCol_FrameBg] = ImVec4(0.188f, 0.188f, 0.188f, 1.00f);
    style->Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.15f, 0.30f, 0.35f, 1.00f);
    style->Colors[ImGuiCol_FrameBgActive] = ImVec4(0.10f, 0.15f, 0.16f, 0.59f);
    style->Colors[ImGuiCol_TitleBg] = ImVec4(0.06f, 0.06f, 0.06f, 1.00f);
    style->Colors[ImGuiCol_TitleBgActive] = ImVec4(0.06f, 0.06f, 0.06f, 1.00f);
    style->Colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.15f, 0.15f, 0.15f, 0.98f);
    style->Colors[ImGuiCol_MenuBarBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    style->Colors[ImGuiCol_ScrollbarBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.24f);
    style->Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.25f, 0.25f, 0.25f, 1.00f);
    style->Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.31f, 0.31f, 0.31f, 0.78f);
    style->Colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.78f, 0.78f, 0.78f, 0.33f);
    style->Colors[ImGuiCol_CheckMark] = ImVec4(0.53f, 0.53f, 0.53f, 1.00f);
    style->Colors[ImGuiCol_SliderGrab] = ImVec4(1.00f, 1.00f, 1.00f, 0.39f);
    style->Colors[ImGuiCol_SliderGrabActive] = ImVec4(0.10f, 0.46f, 0.56f, 1.00f);
    style->Colors[ImGuiCol_Button] = ImVec4(0.121f, 0.129f, 0.141f, 1.00f);
    style->Colors[ImGuiCol_ButtonHovered] = ImVec4(0.27f, 0.27f, 0.27f, 1.00f);
    style->Colors[ImGuiCol_ButtonActive] = ImVec4(0.40f, 0.44f, 0.45f, 1.00f);
    style->Colors[ImGuiCol_Header] = ImVec4(0.125f, 0.125f, 0.125f, 1.00f);
    style->Colors[ImGuiCol_HeaderHovered] = ImVec4(0.17f, 0.25f, 0.27f, 0.78f);
    style->Colors[ImGuiCol_HeaderActive] = ImVec4(0.17f, 0.25f, 0.27f, 0.78f);
    style->Colors[ImGuiCol_Separator] = ImVec4(0.35f, 0.35f, 0.35f, 1.00f);
    style->Colors[ImGuiCol_SeparatorHovered] = ImVec4(0.15f, 0.52f, 0.66f, 0.30f);
    style->Colors[ImGuiCol_SeparatorActive] = ImVec4(0.30f, 0.69f, 0.84f, 0.39f);
    style->Colors[ImGuiCol_ResizeGrip] = ImVec4(0.43f, 0.43f, 0.43f, 0.51f);
    style->Colors[ImGuiCol_ResizeGripHovered] = ImVec4(0.07f, 0.39f, 0.47f, 0.59f);
    style->Colors[ImGuiCol_ResizeGripActive] = ImVec4(0.30f, 0.69f, 0.84f, 0.39f);
    style->Colors[ImGuiCol_Tab] = ImVec4(0.00f, 0.00f, 0.00f, 0.37f);
    style->Colors[ImGuiCol_TabHovered] = ImVec4(0.22f, 0.33f, 0.36f, 1.00f);
    style->Colors[ImGuiCol_TabActive] = ImVec4(0.11f, 0.42f, 0.51f, 1.00f);
    style->Colors[ImGuiCol_TabUnfocused] = ImVec4(0.00f, 0.00f, 0.00f, 0.16f);
    style->Colors[ImGuiCol_TabUnfocusedActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.24f);
    style->Colors[ImGuiCol_PlotLines] = ImVec4(1.00f, 1.00f, 1.00f, 0.35f);
    style->Colors[ImGuiCol_PlotLinesHovered] = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    style->Colors[ImGuiCol_PlotHistogram] = ImVec4(1.00f, 1.00f, 1.00f, 0.35f);
    style->Colors[ImGuiCol_PlotHistogramHovered] = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    style->Colors[ImGuiCol_TableHeaderBg] = ImVec4(0.16f, 0.16f, 0.16f, 1.00f);
    style->Colors[ImGuiCol_TableBorderStrong] = ImVec4(0.00f, 0.00f, 0.00f, 1.00f);
    style->Colors[ImGuiCol_TableBorderLight] = ImVec4(0.00f, 0.00f, 0.00f, 0.54f);
    style->Colors[ImGuiCol_TableRowBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.39f);
    style->Colors[ImGuiCol_TableRowBgAlt] = ImVec4(0.11f, 0.42f, 0.51f, 0.35f);
    style->Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.00f, 0.00f, 0.00f, 1.00f);
    style->Colors[ImGuiCol_DragDropTarget] = ImVec4(0.00f, 0.51f, 0.39f, 0.31f);
    style->Colors[ImGuiCol_NavWindowingHighlight] = ImVec4(1.00f, 1.00f, 1.00f, 0.70f);
    style->Colors[ImGuiCol_NavWindowingDimBg] = ImVec4(0.80f, 0.80f, 0.80f, 0.20f);
    style->Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.56f);
  }

  void ImGUI::setLegacyStyle(ImGuiStyle* dst) {
    ImGuiStyle* style = dst ? dst : &ImGui::GetStyle();

    // Original ImGui theme from ImGuiStyle::ImGuiStyle()
    style->Alpha = 1.0f;
    style->DisabledAlpha = 0.60f;
    style->WindowPadding = ImVec2(8, 8);
    style->WindowRounding = 0.0f;
    style->WindowBorderSize = 1.0f;
    style->WindowMinSize = ImVec2(32, 32);
    style->WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style->WindowMenuButtonPosition = ImGuiDir_Left;
    style->ChildRounding = 0.0f;
    style->ChildBorderSize = 1.0f;
    style->PopupRounding = 0.0f;
    style->PopupBorderSize = 1.0f;
    style->FramePadding = compactGui() ? ImVec2(4, 3) : ImVec2(7, 5);
    style->FrameRounding = 0.0f;
    style->FrameBorderSize = 0.0f;
    style->ItemSpacing = compactGui() ? ImVec2(8, 4) : ImVec2(3, 5);
    style->ItemInnerSpacing = compactGui() ? ImVec2(4, 4) : ImVec2(3, 8);
    style->CellPadding = ImVec2(4, 2);
    style->TouchExtraPadding = ImVec2(0, 0);
    style->IndentSpacing = 21.0f;
    style->ColumnsMinSpacing = 6.0f;
    style->ScrollbarSize = 14.0f;
    style->ScrollbarRounding = 9.0f;
    style->GrabMinSize = 10.0f;
    style->GrabRounding = 0.0f;
    style->LogSliderDeadzone = 4.0f;
    style->TabRounding = 4.0f;
    style->TabBorderSize = 0.0f;
    style->TabMinWidthForCloseButton = 0.0f;
    style->ColorButtonPosition = ImGuiDir_Right;
    style->ButtonTextAlign = ImVec2(0.5f, 0.5f);
    style->SelectableTextAlign = ImVec2(0.0f, 0.0f);
    style->DisplayWindowPadding = ImVec2(19, 19);
    style->DisplaySafeAreaPadding = ImVec2(3, 3);
    style->MouseCursorScale = 1.0f;
    style->AntiAliasedLines = true;
    style->AntiAliasedLinesUseTex = true;
    style->AntiAliasedFill = true;
    style->CurveTessellationTol = 1.25f;
    style->CircleTessellationMaxError = 0.30f;
    ImGui::StyleColorsDark(style);

    // Remix changes
    style->Colors[ImGuiCol_WindowBg] = ImVec4(0.f, 0.f, 0.f, backgroundAlpha());
    style->Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.f, 0.f, 0.f, 0.4f);
    style->TabRounding = 1;
  }

  void ImGUI::setNvidiaStyle(ImGuiStyle* dst) {
    ImGuiStyle* style = dst ? dst : &ImGui::GetStyle();

    // Based on legacy theme
    setLegacyStyle(style);

    style->Colors[ImGuiCol_Text] = ImVec4(0.91f, 0.91f, 0.91f, 1.00f);
    style->Colors[ImGuiCol_TextDisabled] = ImVec4(0.44f, 0.44f, 0.44f, 1.00f);
    style->Colors[ImGuiCol_WindowBg] = ImVec4(0.10f, 0.10f, 0.10f, 0.90f);
    style->Colors[ImGuiCol_ChildBg] = ImVec4(0.19f, 0.19f, 0.19f, 0.80f);
    style->Colors[ImGuiCol_PopupBg] = ImVec4(0.28f, 0.28f, 0.28f, 1.00f);
    style->Colors[ImGuiCol_Border] = ImVec4(0.31f, 0.31f, 0.31f, 0.20f);
    style->Colors[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.23f);
    style->Colors[ImGuiCol_FrameBg] = ImVec4(0.19f, 0.19f, 0.19f, 1.00f);
    style->Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.33f, 0.47f, 0.08f, 1.00f);
    style->Colors[ImGuiCol_FrameBgActive] = ImVec4(0.46f, 0.73f, 0.00f, 1.00f);
    style->Colors[ImGuiCol_TitleBg] = ImVec4(0.20f, 0.20f, 0.20f, 0.98f);
    style->Colors[ImGuiCol_TitleBgActive] = ImVec4(0.15f, 0.15f, 0.15f, 0.98f);
    style->Colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.15f, 0.15f, 0.15f, 0.98f);
    style->Colors[ImGuiCol_MenuBarBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    style->Colors[ImGuiCol_ScrollbarBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.24f);
    style->Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.34f, 0.34f, 0.34f, 0.39f);
    style->Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.54f, 0.54f, 0.54f, 0.47f);
    style->Colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.78f, 0.78f, 0.78f, 0.33f);
    style->Colors[ImGuiCol_CheckMark] = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    style->Colors[ImGuiCol_SliderGrab] = ImVec4(1.00f, 1.00f, 1.00f, 0.39f);
    style->Colors[ImGuiCol_SliderGrabActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.31f);
    style->Colors[ImGuiCol_Button] = ImVec4(0.15f, 0.15f, 0.15f, 1.00f);
    style->Colors[ImGuiCol_ButtonHovered] = ImVec4(0.33f, 0.47f, 0.08f, 1.00f);
    style->Colors[ImGuiCol_ButtonActive] = ImVec4(0.46f, 0.73f, 0.00f, 1.00f);
    style->Colors[ImGuiCol_Header] = ImVec4(0.13f, 0.13f, 0.13f, 1.00f);
    style->Colors[ImGuiCol_HeaderHovered] = ImVec4(0.33f, 0.47f, 0.08f, 1.00f);
    style->Colors[ImGuiCol_HeaderActive] = ImVec4(0.33f, 0.47f, 0.08f, 1.00f);
    style->Colors[ImGuiCol_Separator] = ImVec4(0.35f, 0.35f, 0.35f, 1.00f);
    style->Colors[ImGuiCol_SeparatorHovered] = ImVec4(0.32f, 0.46f, 0.06f, 1.00f);
    style->Colors[ImGuiCol_SeparatorActive] = ImVec4(0.46f, 0.73f, 0.00f, 1.00f);
    style->Colors[ImGuiCol_ResizeGrip] = ImVec4(0.43f, 0.43f, 0.43f, 0.51f);
    style->Colors[ImGuiCol_ResizeGripHovered] = ImVec4(0.32f, 0.46f, 0.06f, 1.00f);
    style->Colors[ImGuiCol_ResizeGripActive] = ImVec4(0.46f, 0.73f, 0.00f, 1.00f);
    style->Colors[ImGuiCol_Tab] = ImVec4(0.00f, 0.00f, 0.00f, 0.37f);
    style->Colors[ImGuiCol_TabHovered] = ImVec4(0.32f, 0.46f, 0.06f, 1.00f);
    style->Colors[ImGuiCol_TabActive] = ImVec4(0.46f, 0.73f, 0.00f, 1.00f);
    style->Colors[ImGuiCol_TabUnfocused] = ImVec4(0.00f, 0.00f, 0.00f, 0.16f);
    style->Colors[ImGuiCol_TabUnfocusedActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.24f);
    style->Colors[ImGuiCol_PlotLines] = ImVec4(1.00f, 1.00f, 1.00f, 0.35f);
    style->Colors[ImGuiCol_PlotLinesHovered] = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    style->Colors[ImGuiCol_PlotHistogram] = ImVec4(1.00f, 1.00f, 1.00f, 0.35f);
    style->Colors[ImGuiCol_PlotHistogramHovered] = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    style->Colors[ImGuiCol_TableHeaderBg] = ImVec4(0.16f, 0.16f, 0.16f, 1.00f);
    style->Colors[ImGuiCol_TableBorderStrong] = ImVec4(0.00f, 0.00f, 0.00f, 1.00f);
    style->Colors[ImGuiCol_TableBorderLight] = ImVec4(0.00f, 0.00f, 0.00f, 0.54f);
    style->Colors[ImGuiCol_TableRowBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.39f);
    style->Colors[ImGuiCol_TableRowBgAlt] = ImVec4(0.46f, 0.73f, 0.00f, 1.00f);
    style->Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.00f, 0.00f, 0.00f, 1.00f);
    style->Colors[ImGuiCol_DragDropTarget] = ImVec4(0.00f, 0.51f, 0.39f, 0.31f);
    style->Colors[ImGuiCol_NavHighlight] = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    style->Colors[ImGuiCol_NavWindowingHighlight] = ImVec4(1.00f, 1.00f, 1.00f, 0.70f);
    style->Colors[ImGuiCol_NavWindowingDimBg] = ImVec4(0.80f, 0.80f, 0.80f, 0.20f);
    style->Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.56f);
  }

  void ImGUI::setRemixPlusStyle(ImGuiStyle* dst) {
    ImGuiStyle* style = dst ? dst : &ImGui::GetStyle();

    // Spacing and rounding from the default theme; plum, rose and cream colors.
    // Text is cream on dark plum fills. Bright rose is used only where no text sits on top of it.
    setToolkitStyle(style);

    const ImVec4 cream     = ImVec4(0.980f, 0.953f, 0.925f, 1.00f);
    const ImVec4 soft      = ImVec4(0.910f, 0.871f, 0.886f, 1.00f);
    const ImVec4 muted     = ImVec4(0.580f, 0.510f, 0.560f, 1.00f);
    const ImVec4 rose      = ImVec4(0.957f, 0.729f, 0.816f, 1.00f);
    const ImVec4 roseLight = ImVec4(1.000f, 0.835f, 0.894f, 1.00f);
    const ImVec4 roseDim   = ImVec4(0.725f, 0.518f, 0.604f, 1.00f);
    const ImVec4 roseDeep  = ImVec4(0.478f, 0.267f, 0.400f, 1.00f);
    const ImVec4 roseDark  = ImVec4(0.361f, 0.200f, 0.310f, 1.00f);
    const ImVec4 plumBlack = ImVec4(0.071f, 0.047f, 0.078f, 1.00f);
    const ImVec4 plum      = ImVec4(0.110f, 0.075f, 0.125f, 1.00f);
    const ImVec4 plumFrame = ImVec4(0.251f, 0.165f, 0.275f, 1.00f);
    const ImVec4 plumField = ImVec4(0.345f, 0.235f, 0.373f, 1.00f);
    const ImVec4 plumHover = ImVec4(0.431f, 0.290f, 0.459f, 1.00f);
    const ImVec4 plumLine  = ImVec4(0.290f, 0.200f, 0.282f, 1.00f);
    const ImVec4 frameLine = ImVec4(0.765f, 0.635f, 0.761f, 1.00f);

    auto withAlpha = [](ImVec4 c, float a) { c.w = a; return c; };

    style->Colors[ImGuiCol_Text] = cream;
    style->Colors[ImGuiCol_TextDisabled] = muted;
    style->Colors[ImGuiCol_WindowBg] = withAlpha(plumBlack, backgroundAlpha());
    style->Colors[ImGuiCol_ChildBg] = withAlpha(plum, 0.86f);
    style->Colors[ImGuiCol_PopupBg] = plum;
    // Fields and checkboxes stand out from the window by a lighter fill and a light border.
    style->Colors[ImGuiCol_Border] = frameLine;
    style->Colors[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    style->Colors[ImGuiCol_FrameBg] = plumField;
    style->Colors[ImGuiCol_FrameBgHovered] = plumHover;
    style->Colors[ImGuiCol_FrameBgActive] = roseDeep;
    style->Colors[ImGuiCol_TitleBg] = plumBlack;
    style->Colors[ImGuiCol_TitleBgActive] = plumBlack;
    style->Colors[ImGuiCol_TitleBgCollapsed] = withAlpha(plum, 0.98f);
    style->Colors[ImGuiCol_MenuBarBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    style->Colors[ImGuiCol_ScrollbarBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.24f);
    style->Colors[ImGuiCol_ScrollbarGrab] = plumLine;
    style->Colors[ImGuiCol_ScrollbarGrabHovered] = roseDeep;
    style->Colors[ImGuiCol_ScrollbarGrabActive] = roseDim;
    style->Colors[ImGuiCol_CheckMark] = roseLight;
    style->Colors[ImGuiCol_SliderGrab] = roseDim;
    style->Colors[ImGuiCol_SliderGrabActive] = rose;
    style->Colors[ImGuiCol_Button] = plumFrame;
    style->Colors[ImGuiCol_ButtonHovered] = roseDeep;
    style->Colors[ImGuiCol_ButtonActive] = roseDark;
    style->Colors[ImGuiCol_Header] = plumFrame;
    style->Colors[ImGuiCol_HeaderHovered] = roseDeep;
    style->Colors[ImGuiCol_HeaderActive] = roseDark;
    style->Colors[ImGuiCol_Separator] = plumLine;
    style->Colors[ImGuiCol_SeparatorHovered] = roseDim;
    style->Colors[ImGuiCol_SeparatorActive] = rose;
    style->Colors[ImGuiCol_ResizeGrip] = withAlpha(plumLine, 0.60f);
    style->Colors[ImGuiCol_ResizeGripHovered] = roseDim;
    style->Colors[ImGuiCol_ResizeGripActive] = rose;
    style->Colors[ImGuiCol_Tab] = withAlpha(plumBlack, 0.60f);
    style->Colors[ImGuiCol_TabHovered] = roseDeep;
    style->Colors[ImGuiCol_TabActive] = roseDeep;
    style->Colors[ImGuiCol_TabUnfocused] = withAlpha(plumBlack, 0.40f);
    style->Colors[ImGuiCol_TabUnfocusedActive] = roseDark;
    style->Colors[ImGuiCol_PlotLines] = roseDim;
    style->Colors[ImGuiCol_PlotLinesHovered] = rose;
    style->Colors[ImGuiCol_PlotHistogram] = roseDim;
    style->Colors[ImGuiCol_PlotHistogramHovered] = rose;
    style->Colors[ImGuiCol_TableHeaderBg] = plumFrame;
    style->Colors[ImGuiCol_TableBorderStrong] = plumLine;
    style->Colors[ImGuiCol_TableBorderLight] = withAlpha(plumLine, 0.54f);
    style->Colors[ImGuiCol_TableRowBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    style->Colors[ImGuiCol_TableRowBgAlt] = withAlpha(plumFrame, 0.50f);
    style->Colors[ImGuiCol_TextSelectedBg] = withAlpha(roseDeep, 0.80f);
    style->Colors[ImGuiCol_DragDropTarget] = rose;
    style->Colors[ImGuiCol_NavHighlight] = rose;
    style->Colors[ImGuiCol_NavWindowingHighlight] = withAlpha(soft, 0.70f);
    style->Colors[ImGuiCol_NavWindowingDimBg] = withAlpha(plumBlack, 0.40f);
    style->Colors[ImGuiCol_ModalWindowDimBg] = withAlpha(plumBlack, 0.60f);
  }

  std::string ImGUI::productVersion() {
    const std::string tag = remixBuildTag();
    const size_t space = tag.find_last_of(' ');
    std::string version = space == std::string::npos ? tag : tag.substr(space + 1);
    if (version.empty() || version[0] < '0' || version[0] > '9') {
      return {};
    }
    return version;
  }

  std::string ImGUI::productNameWithVersion() {
    const std::string version = productVersion();
    return version.empty() ? productName() : str::format(productName(), " ", version);
  }

  bool ImGUI::hasDonateLink() {
    return donateUrl().rfind("https://", 0) == 0;
  }

  // Draws nothing when rtx.gui.donateUrl holds no https link.
  void ImGUI::showDonateButton(const ImVec2& buttonSize) {
    if (!hasDonateLink()) {
      return;
    }
    const std::string& url = donateUrl();
    const bool stacked = buttonSize.x > 0.0f;
    if (stacked) {
      constexpr const char* kText = "Help keep this project going";
      const float textOffset = (buttonSize.x - ImGui::CalcTextSize(kText).x) * 0.5f;
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(textOffset, 0.0f));
      ImGui::TextUnformatted(kText);
    } else {
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Help keep this project going:");
      ImGui::SameLine();
    }
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, std::max(ImGui::GetStyle().FrameRounding, ImGui::GetFontSize() * 0.3f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(1.0f, 0.37f, 0.36f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 0.47f, 0.46f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.85f, 0.30f, 0.29f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
    if (ImGui::Button("Donate", buttonSize)) {
      env::openUrlInBrowser(url.c_str());
    }
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar();
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("%s", url.c_str());
    }
  }

  void ImGUI::onThemeChange(DxvkDevice* device) {
    if (GImGui != nullptr) {
      ImGUI& gui = device->getCommon()->getImgui();
      gui.setupStyle();

    }
  }

  void ImGUI::onBackgroundAlphaChange(DxvkDevice* device) {
    if (GImGui != nullptr) {
      ImGUI& gui = device->getCommon()->getImgui();
      gui.adjustStyleBackgroundAlpha(backgroundAlpha());
    }
  }

  void ImGUI::setupStyle(ImGuiStyle* dst) {
    ImGui::GetIO().FontDefault = largeUiMode() ? m_largeFont : m_regularFont;
    updateWindowWidths();
   
    ImGuiStyle* style = dst ? dst : &ImGui::GetStyle();
    switch (themeGui())
    {
    default:
    case Theme::Toolkit:
      setToolkitStyle(style);
      break;

    case Theme::Legacy:
      setLegacyStyle(style);
      break;
    
    case Theme::Nvidia:
      setNvidiaStyle(style);
      break;

    case Theme::RemixPlus:
      setRemixPlusStyle(style);
      break;
    }
  }

  void ImGUI::showVsyncOptions(bool enableDLFGGuard) {
    // we should never get here without a swapchain, so we must have latched the vsync value already
    assert(RtxOptions::enableVsyncState != EnableVsync::WaitingForImplicitSwapchain);

    const bool anyFGActive = enableDLFGGuard && fork_hooks::anyFrameGenerationEnabled();

    if (anyFGActive) {
      ImGui::BeginDisabled();
    }

    bool vsyncEnabled = RtxOptions::enableVsyncState == EnableVsync::On;
    bool changed = RemixGui::Checkbox("Enable V-Sync", &vsyncEnabled);
    if (changed) {
      // option has been toggled manually, so we need to actually store the value in the option.
      // RtxOptions::enableVsyncState will be changed by the onChange handler at the end of the frame.
      RemixGui::CheckRtxOptionPopups(&RtxOptions::enableVsyncObject());
      RtxOptions::enableVsync.setDeferred(vsyncEnabled ? EnableVsync::On : EnableVsync::Off);
    }

    ImGui::BeginDisabled();
    ImGui::Indent();
    ImGui::TextWrapped("This setting overrides the native game's V-Sync setting.");
    ImGui::Unindent();
    ImGui::EndDisabled();
    
    if (anyFGActive) {
      ImGui::Indent();
      ImGui::TextWrapped("When Frame Generation is active, V-Sync is automatically disabled.");
      ImGui::Unindent();

      ImGui::EndDisabled();
    }
  }

  void ImGUI::showReflexOptions(const Rc<DxvkContext>& ctx, bool displayStatsWindowToggle) {
    RtxReflex& reflex = m_device->getCommon()->metaReflex();

    // Note: Skip Reflex ImGUI options if Reflex is not initialized (either fully disabled or failed to be initialized).
    if (!reflex.reflexInitialized()) {
      return;
    }

    // Display Reflex mode selector

    {
      bool disableReflexUI = ctx->isDLFGEnabled();
      ImGui::BeginDisabled(disableReflexUI);
      reflexModeCombo.getKey(&RtxOptions::reflexModeObject());
      ImGui::EndDisabled();
    }

    // Add a button to toggle the Reflex latency stats Window if requested

    if (displayStatsWindowToggle) {
      if (ImGui::Button("Toggle Reflex Stats Window", ImVec2(ImGui::GetContentRegionAvail().x - GImGui->Style.FramePadding.x * 2, 0))) {
        m_reflexLatencyStatsOpen = !m_reflexLatencyStatsOpen;
      }
      RemixGui::Checkbox("Reflex on D3D11 Host Path (sleep + markers)", &RtxOptions::reflexD3D11MarkersObject());
    }

  }

  void ImGUI::showReflexLatencyStats() {
    // Set up the latency stats Window

    ImGui::SetNextWindowSize(ImVec2(m_reflexLatencyStatsWindowWidth, m_reflexLatencyStatsWindowHeight), ImGuiCond_Once);

    if (!ImGui::Begin("Reflex Latency Stats", &m_reflexLatencyStatsOpen, popupWindowFlags)) {
      ImGui::End();

      return;
    }

    RtxReflex& reflex = m_device->getCommon()->metaReflex();
    const auto latencyStats = reflex.getLatencyStats();

    constexpr ImPlotFlags druationGraphFlags = ImPlotFlags_NoMouseText | ImPlotFlags_NoInputs | ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect;
    constexpr ImPlotAxisFlags graphFrameAxisFlags = ImPlotAxisFlags_NoGridLines | ImPlotAxisFlags_NoTickMarks | ImPlotAxisFlags_NoTickLabels | ImPlotAxisFlags_Lock;
    constexpr ImPlotAxisFlags graphDurationAxisFlags = ImPlotAxisFlags_Lock;

    constexpr ImPlotFlags timingGraphFlags = ImPlotFlags_NoMouseText | ImPlotFlags_NoInputs | ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect | ImPlotFlags_NoLegend;
    constexpr ImPlotAxisFlags graphTimeAxisFlags = ImPlotAxisFlags_Lock;
    constexpr ImPlotAxisFlags graphRegionAxisFlags = ImPlotAxisFlags_NoGridLines | ImPlotAxisFlags_NoTickMarks;

    // Update Reflex stat ranges

    const auto& interpolationRate = reflexStatRangeInterpolationRate();
    const auto& paddingRatio = reflexStatRangePaddingRatio();

    const auto newCurrentGameToRenderDurationMin = std::max(latencyStats.gameToRenderDurationMin - latencyStats.gameToRenderDurationMin * paddingRatio, 0.0f);
    const auto newCurrentGameToRenderDurationMax = latencyStats.gameToRenderDurationMax + latencyStats.gameToRenderDurationMax * paddingRatio;
    const auto newCurrentCombinedDurationMin = std::max(latencyStats.combinedDurationMin - latencyStats.combinedDurationMin * paddingRatio, 0.0f);
    const auto newCurrentcombinedDurationMax = latencyStats.combinedDurationMax + latencyStats.combinedDurationMax * paddingRatio;

    // Note: Check if the various range members have been initialized yet to allow the first frame to set them rather than interpolate (since they are
    // left as undefined values right now, and even if they were set to 0 or some other value it might give slightly jarring initial behavior).
    if (m_reflexRangesInitialized) {
      // Note: Exponential-esque moving averages.
      m_currentGameToRenderDurationMin = lerp(m_currentGameToRenderDurationMin, newCurrentGameToRenderDurationMin, interpolationRate);
      m_currentGameToRenderDurationMax = lerp(m_currentGameToRenderDurationMax, newCurrentGameToRenderDurationMax, interpolationRate);
      m_currentCombinedDurationMin = lerp(m_currentCombinedDurationMin, newCurrentCombinedDurationMin, interpolationRate);
      m_currentCombinedDurationMax = lerp(m_currentCombinedDurationMax, newCurrentcombinedDurationMax, interpolationRate);
    } else {
      m_currentGameToRenderDurationMin = newCurrentGameToRenderDurationMin;
      m_currentGameToRenderDurationMax = newCurrentGameToRenderDurationMax;
      m_currentCombinedDurationMin = newCurrentCombinedDurationMin;
      m_currentCombinedDurationMax = newCurrentcombinedDurationMax;

      m_reflexRangesInitialized = true;
    }

    // Draw Total Duration Plot

    if (ImPlot::BeginPlot("Total Duration", ImVec2(-1, 200), druationGraphFlags)) {
      ImPlot::SetupAxes("Frame", "Duration (ms)", graphFrameAxisFlags, graphDurationAxisFlags);
      ImPlot::SetupAxisLimits(ImAxis_X1, static_cast<double>(latencyStats.frameIDMin), static_cast<double>(latencyStats.frameIDMax), ImGuiCond_Always);
      ImPlot::SetupAxisLimits(ImAxis_Y1, static_cast<double>(m_currentGameToRenderDurationMin), static_cast<double>(m_currentGameToRenderDurationMax), ImPlotCond_Always);

      ImPlot::PlotLine("Game to Render", latencyStats.frameID, latencyStats.gameToRenderDuration, LatencyStats::statFrames, 0, 0);

      ImPlot::EndPlot();
    }

    ImGui::Text("Game to Render Duration: %.2f ms", latencyStats.gameToRenderDuration[LatencyStats::statFrames - 1]);
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    RemixGui::SetTooltipToLastWidgetOnHover("This measures the time from the start of the simulation to the end of the GPU rendering as a total game to render latency.");

    RemixGui::Separator();

    // Draw Region Duration Plot

    if (ImPlot::BeginPlot("Region Durations", ImVec2(-1, 250), druationGraphFlags)) {
      ImPlot::SetupAxes("Frame", "Duration (ms)", graphFrameAxisFlags, graphDurationAxisFlags);
      ImPlot::SetupAxisLimits(ImAxis_X1, static_cast<double>(latencyStats.frameIDMin), static_cast<double>(latencyStats.frameIDMax), ImGuiCond_Always);
      ImPlot::SetupAxisLimits(ImAxis_Y1, static_cast<double>(m_currentCombinedDurationMin), static_cast<double>(m_currentCombinedDurationMax), ImPlotCond_Always);

      ImPlot::PlotLine("Simulation", latencyStats.frameID, latencyStats.simDuration, LatencyStats::statFrames, 0, 0);
      ImPlot::PlotLine("Render Submit", latencyStats.frameID, latencyStats.renderSubmitDuration, LatencyStats::statFrames, 0, 0);
      ImPlot::PlotLine("Present", latencyStats.frameID, latencyStats.presentDuration, LatencyStats::statFrames, 0, 0);
      ImPlot::PlotLine("Driver", latencyStats.frameID, latencyStats.driverDuration, LatencyStats::statFrames, 0, 0);
      ImPlot::PlotLine("OS Queue", latencyStats.frameID, latencyStats.osRenderQueueDuration, LatencyStats::statFrames, 0, 0);
      ImPlot::PlotLine("GPU Render", latencyStats.frameID, latencyStats.gpuRenderDuration, LatencyStats::statFrames, 0, 0);

      ImPlot::EndPlot();
    }

    ImGui::Text("Simulation Duration: %.2f ms", latencyStats.simDuration[LatencyStats::statFrames - 1]);
    ImGui::Text("Render Submit Duration: %.2f ms", latencyStats.renderSubmitDuration[LatencyStats::statFrames - 1]);
    ImGui::Text("Present Duration: %.2f ms", latencyStats.presentDuration[LatencyStats::statFrames - 1]);
    ImGui::Text("Driver Duration: %.2f ms", latencyStats.driverDuration[LatencyStats::statFrames - 1]);
    ImGui::Text("OS Queue Duration: %.2f ms", latencyStats.osRenderQueueDuration[LatencyStats::statFrames - 1]);
    ImGui::Text("GPU Render Duration: %.2f ms", latencyStats.gpuRenderDuration[LatencyStats::statFrames - 1]);

    RemixGui::Separator();

    // Draw Region Timing Plot

    constexpr float microsecondsPerMillisecond { 1000.0f };

    if (ImPlot::BeginPlot("Region Timings", ImVec2(-1, 150), timingGraphFlags)) {
      ImPlot::SetupAxes(nullptr, nullptr, graphTimeAxisFlags, graphRegionAxisFlags);
      ImPlot::SetupAxisLimits(ImAxis_X1, 0.0f, static_cast<double>(static_cast<float>(latencyStats.combinedCurrentTimeMax - latencyStats.combinedCurrentTimeMin) / microsecondsPerMillisecond), ImPlotCond_Always);

      constexpr const char* regions[]{ "Simulation", "Render Submit", "Present", "Driver", "OS Queue", "GPU Render" };
      ImPlot::SetupAxisTicks(ImAxis_Y1, 0, 5, 6, regions, false);

      // Note: Name needed to color label.
      constexpr const char* labels[]{ "", "Time", "" };
      const float timeData[]{
        // Pre-Span
        static_cast<float>(latencyStats.simCurrentStartTime - latencyStats.combinedCurrentTimeMin) / microsecondsPerMillisecond,
        static_cast<float>(latencyStats.renderSubmitCurrentStartTime - latencyStats.combinedCurrentTimeMin) / microsecondsPerMillisecond,
        static_cast<float>(latencyStats.presentCurrentStartTime - latencyStats.combinedCurrentTimeMin) / microsecondsPerMillisecond,
        static_cast<float>(latencyStats.driverCurrentStartTime - latencyStats.combinedCurrentTimeMin) / microsecondsPerMillisecond,
        static_cast<float>(latencyStats.osRenderQueueCurrentStartTime - latencyStats.combinedCurrentTimeMin) / microsecondsPerMillisecond,
        static_cast<float>(latencyStats.gpuRenderCurrentStartTime - latencyStats.combinedCurrentTimeMin) / microsecondsPerMillisecond,
        // Current Span
        latencyStats.simDuration[LatencyStats::statFrames - 1],
        latencyStats.renderSubmitDuration[LatencyStats::statFrames - 1],
        latencyStats.presentDuration[LatencyStats::statFrames - 1],
        latencyStats.driverDuration[LatencyStats::statFrames - 1],
        latencyStats.osRenderQueueDuration[LatencyStats::statFrames - 1],
        latencyStats.gpuRenderDuration[LatencyStats::statFrames - 1],
        // Post-Span
        static_cast<float>(latencyStats.combinedCurrentTimeMax - latencyStats.simCurrentEndTime) / microsecondsPerMillisecond,
        static_cast<float>(latencyStats.combinedCurrentTimeMax - latencyStats.renderSubmitCurrentEndTime) / microsecondsPerMillisecond,
        static_cast<float>(latencyStats.combinedCurrentTimeMax - latencyStats.presentCurrentEndTime) / microsecondsPerMillisecond,
        static_cast<float>(latencyStats.combinedCurrentTimeMax - latencyStats.driverCurrentEndTime) / microsecondsPerMillisecond,
        static_cast<float>(latencyStats.combinedCurrentTimeMax - latencyStats.osRenderQueueCurrentEndTime) / microsecondsPerMillisecond,
        static_cast<float>(latencyStats.combinedCurrentTimeMax - latencyStats.gpuRenderCurrentEndTime) / microsecondsPerMillisecond,
      };

      ImPlot::PlotBarGroups(labels, timeData, 3, 6, 0.75, 0, ImPlotBarGroupsFlags_Stacked | ImPlotBarGroupsFlags_Horizontal);

      ImPlot::EndPlot();
    }

    ImGui::End();
  }

  void ImGUI::showDeveloperSection(const Rc<DxvkContext>& ctx) {
    if (RemixGui::CollapsingHeader("Frontend and Scene Paths", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      ImGui::TextWrapped("Set these paths in rtx.conf before the game starts. Switching a path while a scene is loaded is not supported.");
      if (ImGui::TreeNode("D3D9 Frontend")) {
        frontend_ui::drawPanels(frontend_ui::Group::Geometry);
        ImGui::TreePop();
      }
      if (ImGui::TreeNode("Scene Interface")) {
        RemixGui::Checkbox("Scene: Origin Shift as One Event", &scene::Options::originShiftEventObject());
        RemixGui::Checkbox("Scene: Origin Shift Translates Merged BLAS (no rebuild)", &RtxOptions::originTranslationObject());
        RemixGui::Checkbox("API: External Preserve Path", &RtxOptions::enableExternalPreservePathObject());
        ImGui::TreePop();
      }
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Shader Variants", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RemixGui::Checkbox("Slim Indirect Variants Keep POM", &DxvkPathtracerIntegrateIndirect::slimKeepPomObject());
      RemixGui::Checkbox("SER SHARC Update on Displacement Frames", &DxvkPathtracerIntegrateIndirect::sharcUpdateSerWithPomObject());
      RemixGui::Checkbox("Indirect Ray Query Mode Runs the Compute Kernel on NVIDIA", &DxvkPathtracerIntegrateIndirect::rayQueryComputeKernelObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.integrateIndirect.rayQueryComputeKernel. Off, Ray Query mode traces the ray query kernel as a ray generation shader\n"
        "on NVIDIA GPUs, where the compute dispatch of this kernel faults the device, and the SHARC update and query run through\n"
        "their ray tracing pipelines there. Other GPUs always run the compute kernels.");
      showVariantTablesImguiSettings();
      showFrameFeaturesImguiSettings();
      RemixGui::Checkbox("Log Pipeline Shader Stats (restart required)", &RtxPipelineStats::logPipelineStatsObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.debug.logPipelineStats. Restart required: the Vulkan extension is enabled at device creation, and pipelines are\n"
        "created early and cached, so toggling this in a running game does nothing until the next launch (save rtx.conf first).\n"
        "When on, every compute / ray tracing / graphics pipeline logs one [PipelineStats] line per executable to remix-dxvk.log:\n"
        "register count, spills / local memory, instruction count, binary size, subgroup size (whatever the driver reports).");
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Self-Checks and Logs", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RemixGui::Checkbox("Material Census Log", &RtxOptions::CoreMaterial::censusObject());
      RemixGui::Checkbox("Core Material Self-Check (CPU)", &RtxOptions::CoreMaterial::selfCheckObject());
      RemixGui::Checkbox("Core Material GPU Check", &RtxOptions::CoreMaterial::gpuCheckObject());
      RemixGui::Separator();
      RemixGui::DragInt("Self-Check Incremental Bookkeeping Every N Frames (0 = off)", &RtxOptions::accelIncrementalSelfCheckFramesObject(), 1.f, 0, 100000);
      RemixGui::DragInt("Log Top N Meshes Dirtying Merged BLAS (0 = off)", &RtxOptions::accelDirtyLogTopNObject(), 1.f, 0, 256);
      RemixGui::DragInt("API Retained: Self-Check Steady Path Every N Frames (0 = off)", &RtxOptions::retainedSteadySelfCheckFramesObject(), 1.f, 0, 100000);
      RemixGui::DragInt("Scene: Self-Check Every N Frames (0 = off)", &scene::Options::selfCheckFramesObject(), 1.f, 0, 100000);
      RemixGui::Checkbox("Log Sampled GPU Stage Timings (verbose)", &RtxContext::gpuStagesObject());
      RemixGui::Checkbox("Device Fault Diagnostics on NVIDIA (restart required)", &GpuBreadcrumbs::deviceFaultDiagnosticsObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.deviceFaultDiagnostics. Restart required: the Vulkan extensions are enabled at device creation (save rtx.conf first).\n"
        "After a device loss, remix-dxvk.log gets [DeviceFault] lines: the driver's fault description, each faulting GPU address\n"
        "with the buffer that holds or recently held it, and the pass the GPU was in. GPUs other than NVIDIA always have this.");
      frontend_ui::drawPanels(frontend_ui::Group::SelfChecks);
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Stress Mode", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      ImGui::TextWrapped("Random delays on the worker, command stream and scene command threads, and early slot reuse, to "
                         "expose timing and lifetime bugs. Slows everything down. The seed is logged as [Stress].");
      RemixGui::DragInt("Longest Delay (us, 0 = off)", &RtxStress::delayUsObject(), 10.f, 0, 100000);
      RemixGui::DragFloat("Delay Chance", &RtxStress::delayChanceObject(), 0.01f, 0.f, 1.f);
      RemixGui::Checkbox("Force Early Slot Reuse", &RtxStress::forceSlotReuseObject());
      RemixGui::DragInt("Seed (0 = from the clock)", &RtxStress::seedObject(), 1.f, 0, INT32_MAX);
      ImGui::Text("Delays injected: %llu", static_cast<unsigned long long>(stress::delaysInjected()));
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Opacity Micromap Diagnostics", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RemixGui::Checkbox("OMM: Log Triangle Opacity Census ([AlphaBake])", &RtxOptions::censusObject());
      RemixGui::Checkbox("OMM: Census Counts Micro-Triangle States", &RtxOptions::censusMicroStatesObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.alphaBake.censusMicroStates. Needs the census above. Adds the share of transparent / opaque / unknown\n"
        "micro-triangles inside mixed and uniform triangles to the [AlphaBake] census lines (micromaps baked after it is set).");
      RemixGui::Combo("OMM: Software Micromaps", &RtxOptions::softwareOmmObject(), "Off\0Only Without the Extension\0Always (No Hardware OMM)\0");
      RemixGui::SetTooltipToLastRow(
        "rtx.alphaBake.softwareOmm. Bakes opacity micromaps as usual but keeps them as shader-readable stores instead of\n"
        "building hardware micromaps ([SoftOmm] log lines). Changing it restarts the micromap cache.");
      RemixGui::Checkbox("OMM: Simulate a GPU Without the Extension (restart)", &RtxOptions::softwareOmmSimulateNoExtensionObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.alphaBake.softwareOmmSimulateNoExtension. Read once at startup: VK_EXT_opacity_micromap is then treated as\n"
        "unsupported (no hardware micromaps, no micromap pipeline flags).");
      RemixGui::Checkbox("OMM: Software Micromaps in Visibility Rays", &RtxOptions::softwareOmmVisibilityObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.alphaBake.softwareOmmVisibility. Shadow / NEE candidates on surfaces with software micromap data skip transparent\n"
        "micro-triangles and commit opaque ones without the alpha test, as hardware micromaps do.");
      RemixGui::Checkbox("OMM: Software Micromaps in Resolve Loops (skip transparent)", &RtxOptions::softwareOmmResolveSkipObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.alphaBake.softwareOmmResolveSkip. Primary and PSR resolves re-trace past transparent micro-triangles\n"
        "without the hit function, and emulate the final CULL_NON_OPAQUE iteration, as hardware micromaps do.");
      RemixGui::Checkbox("OMM: Software Micromaps in Resolve Loops: Indirect Too", &RtxOptions::softwareOmmResolveSkipIndirectObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.alphaBake.softwareOmmResolveSkipIndirect. Also skips in the indirect resolves (integration and SHaRC update /\n"
        "query). Acts only with the option above on. Off by default because it adds GPU time in the indirect passes.");
      RemixGui::DragInt("OMM: Software Micromaps in Traversal (pass mask)", &RtxOptions::softwareOmmTraversalObject(), 0.05f, 0, 7);
      RemixGui::SetTooltipToLastRow(
        "rtx.alphaBake.softwareOmmTraversal. Bitmask: 1 = G-buffer (primary + PSR), 2 = SHaRC update, 4 = indirect integration\n"
        "(add the bits, 7 = all). Ray query resolves only (indirect needs rtx.renderPassIntegrateIndirectRaytraceMode = Ray Query).\n"
        "The resolve trace drops FORCE_OPAQUE and skips transparent micro-triangles inside traversal (no re-trace); everything\n"
        "else is committed as before. Replaces the resolve-loop skip above in those passes. 0 = off.");
      RemixGui::Checkbox("OMM: Log Software Micromap Candidate Counters ([SoftOmm])", &RtxOptions::softwareOmmCountersObject());
      RemixGui::Checkbox("OMM: Run bary2index Self-Test", &RtxOptions::softwareOmmSelfTestObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.alphaBake.softwareOmmSelfTest. Each switch to on runs the check once and logs [SoftOmm] bary2index self-test lines.");
      RemixGui::Checkbox("OMM: Split API Point Instancers Between Scene Lanes", &scene::Options::directInstancerSplitObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.scene.directInstancerSplit. The scene owns the point-instanced API submeshes of every second mesh, and the\n"
        "rest stay on the retained path. With Detailed Performance Logging, [D3d9Alpha] pointInstancers compares both lanes.");
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Live TLAS / Trace Readout", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RemixGui::Checkbox("Enable Readout##livetrace", &RtxPerfLog::liveTraceReadoutObject());
      LiveTraceSettings& last = m_liveTraceLast;
      if (!RtxPerfLog::liveTraceReadout()) {
        last.on = false;
      } else {
        SceneManager& scene = ctx->getCommonObjects()->getSceneManager();
        const uint32_t frameId = ctx->getDevice()->getCurrentFrameId();
        // Restart the averages whenever the BLAS layout settings change; skip the rebuild frames.
        static constexpr uint32_t kSettleFrames = 120;
        const bool minimize = RtxOptions::minimizeBlasMerging();
        const bool fastTrace = RtxOptions::preferFastTraceForStaticMergedBlas();
        const float cellSize = RtxOptions::effectiveMergedBucketCellSize();
        if (!last.on || minimize != last.minimize || fastTrace != last.fastTrace || cellSize != last.cellSize) {
          RtxPerfLog::resetLiveTrace(frameId, kSettleFrames);
          last.minimize = minimize;
          last.fastTrace = fastTrace;
          last.cellSize = cellSize;
        }
        last.on = true;

        RemixGui::Checkbox("Minimize BLAS Merging##livetrace", &RtxOptions::minimizeBlasMergingObject());
        RemixGui::DragFloat("Merged BLAS World Cell Size (0 = auto)##livetrace", &RtxOptions::mergedBucketCellSizeObject(), 64.f, 0.f, 1000000.f, "%.0f");
        RemixGui::Checkbox("Fast-Trace Flags for Static Merged BLAS##livetrace", &RtxOptions::preferFastTraceForStaticMergedBlasObject());
        if (ImGui::Button("Reset Averages##livetrace")) {
          RtxPerfLog::resetLiveTrace(frameId, 0);
        }
        ImGui::SameLine();
        if (ImGui::Button("Log Snapshot ([TlasAB])##livetrace")) {
          RtxPerfLog::logLiveTrace(scene);
        }

        const RtxPerfLog::TlasCounts c = RtxPerfLog::gatherTlasCounts(scene);
        ImGui::Text("TLAS instances: %u  (opaque %u, unordered %u, SSS %u, point-instancer slots %u)",
                    c.opaque + c.unordered + c.sss + c.piSlots, c.opaque, c.unordered, c.sss, c.piSlots);
        ImGui::Text("Merged BLAS: %u holding %u instances, %llu prims   Per-geometry BLAS: %u   TLAS: %.1f MiB",
                    c.mergedBlas, c.mergedInstances, (unsigned long long) c.mergedPrims, c.perGeomBlas,
                    double(c.tlasBytes) / (1024.0 * 1024.0));

        const RtxPerfLog::LiveTraceSnapshot snap = RtxPerfLog::liveTraceSnapshot();
        if (snap.samples == 0) {
          ImGui::TextUnformatted(snap.settling ? "GPU times: waiting for BLASes to settle..." : "GPU times: no samples yet");
        } else {
          ImGui::Text("GPU times, average of %u samples: trace stages %.2f ms, whole sequence %.2f ms",
                      snap.samples, snap.traceMs, snap.measuredMs);
          for (const RtxPerfLog::LiveTraceStage& st : snap.stages) {
            if (st.avgMs < 0.01) {
              continue;
            }
            const bool highlight = st.trace || std::strcmp(st.label, "TlasBuild") == 0 || std::strcmp(st.label, "BlasBuild") == 0;
            if (highlight) {
              ImGui::Text("  %-32s %6.2f ms%s", st.label, st.avgMs, st.trace ? "  (trace)" : "");
            } else {
              ImGui::TextDisabled("  %-32s %6.2f ms", st.label, st.avgMs);
            }
          }
        }
      }
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Experimental", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      ImGui::TextWrapped("Options that measured no gain or still wait for an A/B. They are off by default.");
      RemixGui::DragInt("Indirect: Skip Cutouts From Bounce (-1 off)", &RtxOptions::cullNonOpaqueFromBounceObject(), 0.1f, -1, 15, "%d", sliderFlags);
      RemixGui::Checkbox("Indirect: Skip Cutouts On Diffuse Rays", &RtxOptions::cullNonOpaqueOnDiffuseRaysObject());
      RemixGui::Combo("Indirect: Cutout Fast-Ray Mode", &RtxOptions::fastRayModeObject(),
        "Cull Non-Opaque (fastest, leaks)\0OMM 2-State (keeps coverage)\0");
      RemixGui::Checkbox("Fast-Trace Flags for Static Per-Geometry BLAS", &RtxOptions::preferFastTraceForStaticBlasObject());
      RemixGui::Checkbox("Fast-Trace Flags for Static Merged BLAS", &RtxOptions::preferFastTraceForStaticMergedBlasObject());
      RemixGui::SetTooltipToLastRow(
        "rtx.preferFastTraceForStaticMergedBlas. Applies when a merged BLAS is next built: buckets that are already built\n"
        "keep their flags, so compare after a restart or a cell change (enter / leave a building, fast travel).");
      ShadowRays::showImguiSettings();
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Remix API Recording", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      ApiRecorder::showImguiSettings();
      ImGui::Unindent();
    }
  }

  void ImGUI::showSccrSettings(DxvkObjects* common) {
    const bool sccrShellOn = SccrShellManager::enable();
    ImGui::Separator();
    ImGui::TextWrapped("SCCR: cone-stepped relief from the height maps. Shell tracing keeps deep relief on the mesh instead of sliding.");

    // The quality levels write the march budgets under Advanced. Picked here, a level also writes the opt-in options of
    // the sections below: Max turns them all on (and shell tracing with them), the other levels put their
    // defaults back. Editing one shows Custom.
    static const char* const kSccrQualityNames[] = { "High", "Medium", "Low", "Max" };
    const SccrShellManager::Quality currentQuality = SccrShellManager::qualityLevel();
    const int currentLevel = static_cast<int>(currentQuality);
    if (ImGui::BeginCombo("SCCR Quality", currentQuality == SccrShellManager::Quality::Custom ? "Custom" : kSccrQualityNames[currentLevel])) {
      for (int level = 0; level < int(std::size(kSccrQualityNames)); ++level) {
        if (ImGui::Selectable(kSccrQualityNames[level], level == currentLevel)) {
          // From the menu: also over values set in stronger layers (a host's API values), and with the opt-in options.
          SccrShellManager::setQualityLevel(static_cast<SccrShellManager::Quality>(level), true);
        }
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("High is the default. Medium and Low take fewer march steps and hand off to plain SCCR sooner,\n"
                        "for slower GPUs. These three leave the opt-in options at their defaults.\n"
                        "Max: every opt-in SCCR option in one switch. Shell tracing on at 32 steps with Medium's\n"
                        "march budgets, every opt-in shell and cone map option on, soft self-shadows, wall projection,\n"
                        "soften steep edges, smooth wall faces and the stable frame on, world-unit depth off.\n"
                        "Picking High, Medium or Low switches all of that off again, shell tracing included\n"
                        "(tick SCCR Shell Tracing by hand for shell tracing without the Max options).\n"
                        "The graphics presets set the budgets of High, Medium or Low, except while Max is\n"
                        "active: it holds until another level is picked here.\n"
                        "Changing a march setting or an opt-in option shows Custom.");
    }
    ImGui::TextWrapped("Max applies every opt-in SCCR option: shell tracing on, its step budgets, every option marked "
                       "(opt-in) below, and the cone map edits and Relief Look additions. High, Medium and Low switch all "
                       "of that off again, shell tracing included, which is SCCR as it was.");

    const PomConeMapManager::Progress coneProgress = common->metaPomConeMaps().progress();
    ImGui::Text("Cone maps ready: %u of %u", coneProgress.fullMaps, coneProgress.liveMaps);
    if (sccrShellOn) {
      const SccrShellManager::Stats shellStats = common->metaSccrShell().stats();
      ImGui::Text("Shell tracing on %u of %u displaced surfaces", shellStats.boundSurfaces, shellStats.eligibleSurfaces);
      if (RtxOptions::Displacement::referenceWorldUnitsPerUv() <= 0.0f) {
        ImGui::TextWrapped("Shell tracing needs Reference World Units per UV above 0 (SCCR Depth).");
      }
    }

    if (RemixGui::CollapsingHeader("SCCR Shell Tracing", collapsingHeaderFlags)) {
      ImGui::Indent();
      RemixGui::Checkbox("SCCR Shell Tracing", &SccrShellManager::enableObject());
      ImGui::BeginDisabled(!sccrShellOn);
      RemixGui::DragInt("Shell Max Steps", &SccrShellManager::maxStepsObject(), 1.f, 1, 1024, "%d", sliderFlags);
      RemixGui::DragInt("Shell Grazing Steps (opt-in, 0 = off)", &SccrShellManager::grazingMaxStepsObject(), 1.f, 0, 1024, "%d", sliderFlags);
      ImGui::BeginDisabled(SccrShellManager::grazingMaxSteps() <= SccrShellManager::maxSteps());
      RemixGui::DragFloat("Shell Grazing Below (degrees)", &SccrShellManager::grazingAngleObject(), 0.5f, 0.0f, 89.0f, "%.1f", sliderFlags);
      ImGui::EndDisabled();
      RemixGui::Checkbox("Carve Outlines: Continue at Shell Exits (opt-in)", &SccrShellManager::continueAtExitsObject());
      RemixGui::DragFloat("Shell Hand-off Below Depth (pixels, opt-in above 1)", &SccrShellManager::minDepthPixelsObject(), 0.1f, 0.0f, 64.0f, "%.1f", sliderFlags);
      RemixGui::Checkbox("Shell Depth Follows World-Unit Depth (opt-in)", &SccrShellManager::followWorldUnitDepthObject());
      ImGui::EndDisabled();
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("SCCR Shell Flat Skip and Distortion", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      ImGui::BeginDisabled(!sccrShellOn);
      RemixGui::DragFloat("Flat Skip Max Error (pixels, opt-in, 0 = off)", &SccrShellManager::flatSkipMaxErrorPixelsObject(), 0.05f, 0.0f, 64.0f, "%.2f", sliderFlags);
      ImGui::BeginDisabled(!(SccrShellManager::flatSkipMaxErrorPixels() > 0.0f));
      RemixGui::Checkbox("Flat Skip Follows Shell Direction", &SccrShellManager::flatSkipShellFrameObject());
      RemixGui::Checkbox("Flat Skip Keeps Shell Self-Shadows", &SccrShellManager::flatSkipShadowsObject());
      ImGui::EndDisabled();
      RemixGui::DragFloat("Distortion Limit (opt-in, 0 = off)", &SccrShellManager::distortionLimitObject(), 0.05f, 0.0f, 100.0f, "%.2f", sliderFlags);
      ImGui::BeginDisabled(!(SccrShellManager::distortionLimit() > 1.0f));
      RemixGui::DragFloat("Distortion Limit Off Below (degrees)", &SccrShellManager::distortionKeepAngleObject(), 0.5f, 0.0f, 89.0f, "%.1f", sliderFlags);
      ImGui::EndDisabled();
      ImGui::EndDisabled();
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("SCCR Cone Maps", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      ImGui::TextWrapped("Until a map's cones are ready, SCCR marches in linear steps of 1/N like Raymarched POM (N set by Max Iterations).");
      RemixGui::Combo("Cone Quality", &PomConeMapManager::qualityObject(), "Full (generated cones)\0Coarse only (comparison)\0");
      const bool coarseOnlyCones = PomConeMapManager::quality() == PomConeMapManager::ConeQuality::CoarseOnly;
      ImGui::Text("Cone maps: %u full, %u coarse, %u linear (of %u)", coneProgress.fullMaps, coneProgress.coarseMaps,
                  coneProgress.liveMaps - coneProgress.fullMaps - coneProgress.coarseMaps, coneProgress.liveMaps);
      ImGui::Text("Queue: %u maps, %llu tiles to generate, %zu MB", coneProgress.pendingMaps,
                  static_cast<unsigned long long>(coneProgress.tilesRemaining),
                  (coneProgress.derivedBytes + (size_t(1) << 19)) >> 20);
      // Cone maps for replacement (streamed) height textures; the two edits below reach those only with it.
      RemixGui::Checkbox("Cone Maps for Replacement Textures (opt-in)", &PomConeMapManager::replacementTexturesObject());
      // Soften the big steep edges of the height maps once, when their cone maps are made.
      RemixGui::Checkbox("Soften Steep Edges (remakes cone maps)", &PomConeMapManager::softenSteepEdgesObject());
      ImGui::BeginDisabled(!PomConeMapManager::softenSteepEdges());
      RemixGui::DragFloat("Soften Max Edge Angle (degrees)", &PomConeMapManager::softenMaxAngleObject(), 0.5f, 1.0f, 89.0f, "%.1f", sliderFlags);
      RemixGui::DragFloat("Soften Keep Detail Below (share of depth)", &PomConeMapManager::softenMinHeightObject(), 0.01f, 0.0f, 1.0f, "%.2f", sliderFlags);
      RemixGui::DragFloat("Soften Ramp Curve (1 = straight)", &PomConeMapManager::softenCurveObject(), 0.01f, 0.25f, 4.0f, "%.2f", sliderFlags);
      RemixGui::DragFloat("Soften Cut Into Top (0 = fill foot, 1 = inward)", &PomConeMapManager::softenCutObject(), 0.01f, 0.0f, 1.0f, "%.2f", sliderFlags);
      ImGui::EndDisabled();
      RemixGui::Checkbox("Smooth Wall Faces (remakes cone maps)", &PomConeMapManager::smoothWallFacesObject());
      ImGui::BeginDisabled(!PomConeMapManager::smoothWallFaces());
      RemixGui::DragFloat("Smooth Wall From (degrees)", &PomConeMapManager::smoothWallAngleObject(), 0.5f, 1.0f, 89.0f, "%.1f", sliderFlags);
      RemixGui::DragInt("Smooth Wall Reach (texels)", &PomConeMapManager::smoothWallRadiusObject(), 0.1f, 1, 32, "%d", sliderFlags);
      ImGui::EndDisabled();
      // A request to the manager, not an option write (see PomConeMapManager::bakeNow). Nothing generates in coarse-only
      // quality.
      ImGui::BeginDisabled(coarseOnlyCones);
      if (ImGui::Button("Bake now")) {
        common->metaPomConeMaps().requestBake();
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      ImGui::TextUnformatted(coarseOnlyCones ? "Generation paused: coarse-only cone quality." :
                             common->metaPomConeMaps().baking() ? "Baking: generation budget lifted until the queue is empty." :
                             "Generates every queued cone map at a higher budget.");
      ImGui::Unindent();
    }

    // Additions to the look, each off by default.
    if (RemixGui::CollapsingHeader("SCCR Relief Look", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RemixGui::DragFloat("Soft Self-Shadows (extra degrees, 0 = hard)", &RtxOptions::Displacement::shadowSoftnessObject(), 0.05f, 0.0f, 45.0f, "%.2f", sliderFlags);
      {
        // The normal map on steep relief walls (triplanar side projections).
        bool wallProjection = RtxOptions::Displacement::wallProjection() > 0;
        if (ImGui::Checkbox("Wall Projection, triplanar normal map (steep relief walls)", &wallProjection)) {
          RtxOptions::Displacement::wallProjectionObject().setDeferred(wallProjection ? 3 : 0);
        }
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("Steep walls in the relief stretch the top-down normal map, so they are lit like flat ground.\n"
                            "Triplanar blends in the normal map's two side views there (two extra reads). Camera hits only.\n"
                            "Off by default.\n\nrtx.displacement.wallProjection (0 = off, 3 = on)");
        }
      }
      RemixGui::DragFloat("Distance Fade Start (relief pixels, 0 = off)", &RtxOptions::Displacement::distanceFadeStartPixelsObject(), 0.01f, 0.0f, 16.0f, "%.2f", sliderFlags);
      ImGui::BeginDisabled(!(RtxOptions::Displacement::distanceFadeStartPixels() > 0.0f));
      RemixGui::DragFloat("Distance Fade End (relief pixels)", &RtxOptions::Displacement::distanceFadeEndPixelsObject(), 0.01f, 0.0f, 16.0f, "%.2f", sliderFlags);
      ImGui::EndDisabled();
      RemixGui::Checkbox("Stable Triangle Frame", &RtxOptions::Displacement::enableStableFrameObject());
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("SCCR Depth", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      // Shell tracing forces world-unit depth on, unless its depth follows the option (rtx_context.cpp).
      const bool shellForcesWorldUnitDepth = sccrShellOn && !SccrShellManager::followWorldUnitDepth();
      ImGui::BeginDisabled(shellForcesWorldUnitDepth);
      RemixGui::Checkbox("World-Unit Depth", &RtxOptions::Displacement::enableWorldUnitDepthObject());
      ImGui::EndDisabled();
      // Only world-unit depth and shell tracing read these two.
      ImGui::BeginDisabled(!RtxOptions::Displacement::enableWorldUnitDepth() && !sccrShellOn);
      RemixGui::DragFloat("Reference World Units per UV", &RtxOptions::Displacement::referenceWorldUnitsPerUvObject(), 1.0f, 1.0f, 100000.0f, "%.1f", sliderFlags);
      RemixGui::DragFloat("Max World Depth Scale", &RtxOptions::Displacement::maxWorldUnitDepthScaleObject(), 0.05f, 1.0f, 16.0f, "%.2f", sliderFlags);
      ImGui::EndDisabled();
      // Shell tracing turns the zero plane off (rtx_context.cpp).
      ImGui::BeginDisabled(sccrShellOn);
      RemixGui::DragFloat("Zero Plane (-1 = as authored)", &RtxOptions::Displacement::zeroPlaneObject(), 0.01f, -1.0f, 1.0f, "%.2f", sliderFlags);
      ImGui::EndDisabled();
      if (shellForcesWorldUnitDepth) {
        ImGui::TextWrapped("Shell tracing is on: world-unit depth is always on and the zero plane is ignored (the mesh is the top of the relief, which only goes inwards).");
      } else if (sccrShellOn) {
        ImGui::TextWrapped("Shell tracing is on: the zero plane is ignored (the mesh is the top of the relief, which only goes inwards).");
      }
      ImGui::Unindent();
    }

    if (!RemixGui::CollapsingHeader("SCCR Advanced", collapsingHeaderClosedFlags)) {
      return;
    }
    ImGui::Indent();

    ImGui::Separator();
    ImGui::TextUnformatted("Relief march");
    RemixGui::DragInt("Cone Steps", &RtxOptions::Displacement::coneStepsObject(), 1.f, 1, 64, "%d", sliderFlags);
    RemixGui::DragInt("Binary Steps", &RtxOptions::Displacement::binaryStepsObject(), 1.f, 0, 16, "%d", sliderFlags);
    RemixGui::DragInt("Shadow Cone Steps", &RtxOptions::Displacement::coneShadowStepsObject(), 1.f, 1, 64, "%d", sliderFlags);
    RemixGui::DragInt("Indirect Shadow Steps (0 = full)", &RtxOptions::Displacement::indirectShadowStepsObject(), 1.f, 0, 16, "%d", sliderFlags);
    RemixGui::DragFloat("Indirect Shadow Footprint Scale", &RtxOptions::Displacement::indirectShadowFootprintScaleObject(), 0.05f, 0.0f, 8.0f, "%.2f", sliderFlags);
    RemixGui::Checkbox("Step LOD", &RtxOptions::Displacement::enableStepLodObject());
    RemixGui::DragFloat("Step LOD Scale", &RtxOptions::Displacement::stepLodScaleObject(), 0.05f, 0.25f, 8.0f, "%.2f", sliderFlags);
    RemixGui::Checkbox("Curvature Correction", &RtxOptions::Displacement::enableCurvatureCorrectionObject());
    RemixGui::DragFloat("Curvature Scale", &RtxOptions::Displacement::curvatureScaleObject(), 0.01f, 0.0f, 2.0f, "%.2f", sliderFlags);
    RemixGui::Checkbox("Depth Offset (depth and motion at the relief)", &RtxOptions::Displacement::enableDepthOffsetObject());

    ImGui::Separator();
    ImGui::TextUnformatted("Shell tracing");
    ImGui::BeginDisabled(!sccrShellOn);
    RemixGui::DragFloat("Shell Hand-off Distance", &SccrShellManager::maxDistanceObject(), 10.0f, 0.0f, 100000.0f, "%.0f", sliderFlags);
    RemixGui::DragInt("Shell Max Prisms Crossed", &SccrShellManager::maxPrismsObject(), 1.f, 0, 64, "%d", sliderFlags);
    RemixGui::Checkbox("Shell Fold Guard", &SccrShellManager::foldGuardObject());
    RemixGui::Checkbox("Shell Self-Shadows (march through the prisms)", &SccrShellManager::shadowsObject());
    ImGui::BeginDisabled(!SccrShellManager::shadows());
    RemixGui::DragInt("Shell Max Shadow Prisms", &SccrShellManager::maxShadowPrismsObject(), 1.f, 0, 255, "%d", sliderFlags);
    ImGui::EndDisabled();
    RemixGui::DragFloat("Shell Weld Tolerance (of mesh size)", &SccrShellManager::weldEpsilonObject(), 0.000001f, 0.0f, 0.01f, "%.6f", sliderFlags);
    RemixGui::DragInt("Shell Memory Cap (MB)", &SccrShellManager::maxMBObject(), 1.f, 1, 4096, "%d", sliderFlags);
    RemixGui::DragInt("Shell Triangles Built per Frame", &SccrShellManager::buildTrianglesPerFrameObject(), 1000.f, 1000, 10000000, "%d", sliderFlags);
    ImGui::EndDisabled();
    if (sccrShellOn) {
      const SccrShellManager::Stats shellStats = common->metaSccrShell().stats();
      ImGui::Text("%u meshes, %u buffers, %.1f of %u MB; %u waiting (%u over the cap), %u dynamic surfaces",
                  shellStats.boundMeshes, shellStats.cachedBuffers, double(shellStats.bytes) / double(1 << 20),
                  SccrShellManager::maxMB(), shellStats.pendingBuilds, shellStats.overBudgetBuilds, shellStats.dynamicSurfaces);
    }

    ImGui::Unindent();
  }

  void ImGUI::showRenderingSettings(const Rc<DxvkContext>& ctx) {
    ImGui::PushItemWidth(largeUiMode() ? m_largeWindowWidgetWidth : m_regularWindowWidgetWidth);
    auto common = ctx->getCommonObjects();

    ImGui::Text("Disclaimer: The following settings are intended for developers,\nchanging them may introduce instability.");
    RemixGui::Separator();

    // Always display memory stats to user.
    showMemoryStats();

    RemixGui::Separator();

    if (RemixGui::CollapsingHeader("General", collapsingHeaderFlags)) {
      auto& dlss = common->metaDLSS();
      auto& rayReconstruction = common->metaRayReconstruction();
      ImGui::Indent();

      if (RtxOptions::showRaytracingOption()) {
        RemixGui::Checkbox("Raytracing Enabled", &RtxOptions::enableRaytracingObject());

        renderPassGBufferRaytraceModeCombo.getKey(&RtxOptions::renderPassGBufferRaytraceModeObject());
        renderPassIntegrateDirectRaytraceModeCombo.getKey(&RtxOptions::renderPassIntegrateDirectRaytraceModeObject());
        renderPassIntegrateIndirectRaytraceModeCombo.getKey(&RtxOptions::renderPassIntegrateIndirectRaytraceModeObject());

        RemixGui::Separator();
      }

      // NV-DXVK start: frame-generation panel (DLSS-G / FSR-FG selector)
      fork_hooks::showFrameGenerationOptions(ctx,
        ctx->getCommonObjects()->metaNGXContext().supportsDLFG() &&
        !ctx->getCommonObjects()->metaDLFG().hasDLFGFailed(), true);
      // NV-DXVK end

      RemixGui::Separator();

      showReflexOptions(ctx, true);

      RemixGui::Separator();

      if (ctx->getCommonObjects()->metaDLSS().supportsDLSS()) {
        // Show upscaler and DLSS-RR option.
        auto oldUpscalerType = RtxOptions::upscalerType();
        bool oldDLSSRREnabled = RtxOptions::enableRayReconstruction();
        getUpscalerCombo(dlss, rayReconstruction).getKey(&RtxOptions::upscalerTypeObject());
        showRayReconstructionEnable(rayReconstruction.supportsRayReconstruction());

        // Update path tracer settings when upscaler is changed or DLSS-RR is toggled.
        if (oldUpscalerType != RtxOptions::upscalerType() || oldDLSSRREnabled != RtxOptions::enableRayReconstruction()) {
          RtxOptions::updateLightingSetting();
        }
      } else {
        getUpscalerCombo(dlss, rayReconstruction).getKey(&RtxOptions::upscalerTypeObject());
      }

      RtxOptions::updatePresetFromUpscaler();

      RtxOptions::replaceUnsupportedUpscaler(ctx->getDevice().ptr());

      fork_hooks::showUpscalerFailure(ctx);

      if (RtxOptions::isRayReconstructionEnabled()) {
        dlssProfileCombo.getKey(&RtxOptions::qualityDLSSObject());
        rayReconstruction.showRayReconstructionImguiSettings(false);
      } else if (RtxOptions::upscalerType() == UpscalerType::DLSS) {
        dlssRenderPresetCombo.getKey(&DxvkDLSS::presetObject());
        dlssProfileCombo.getKey(&RtxOptions::qualityDLSSObject());
        dlss.showImguiSettings();
      } else if (RtxOptions::upscalerType() == UpscalerType::NIS) {
        RemixGui::SliderFloat("Resolution scale", &RtxOptions::resolutionScaleObject(), 0.5f, 1.0f);
        RemixGui::SliderFloat("Sharpness", &ctx->getCommonObjects()->metaNIS().m_sharpness, 0.1f, 1.0f);
        RemixGui::Checkbox("Use FP16", &ctx->getCommonObjects()->metaNIS().m_useFp16);
      } else if (RtxOptions::upscalerType() == UpscalerType::XeSS) {
          xessPresetCombo.getKey(&DxvkXeSS::XessOptions::presetObject());

          // Show resolution slider only for Custom preset
          if (DxvkXeSS::XessOptions::preset() == XeSSPreset::Custom) {
            RemixGui::SliderFloat("Resolution Scale", &RtxOptions::resolutionScaleObject(), 0.1f, 1.0f, "%.2f");
          }

          // Display XeSS internal resolution
          auto& xess = ctx->getCommonObjects()->metaXeSS();

          uint32_t inputWidth;
          uint32_t inputHeight;
          xess.getInputSize(inputWidth, inputHeight);
          ImGui::TextWrapped(str::format("Render Resolution: ", inputWidth, "x", inputHeight).c_str());
        } else if (RtxOptions::upscalerType() == UpscalerType::TAAU) {
        RemixGui::SliderFloat("Resolution scale", &RtxOptions::resolutionScaleObject(), 0.5f, 1.0f);
      } else if (RtxOptions::upscalerType() == UpscalerType::FSR) {
        fork_hooks::showFsrUpscalerSettings(ctx);
      }

      fork_hooks::showSharedSharpnessSlider();

      RemixGui::Separator();
      RemixGui::Checkbox("Path Tracing: Performance", &PtPerformance::enableObject());
      if (RemixGui::CollapsingHeader("Path Tracing: Performance Settings##ptPerformanceSection", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        ImGui::BeginDisabled(!PtPerformance::active());
        ImGui::TextSeparator("Sampling");
        // Sparse rendering applies while DLSS Ray Reconstruction is on.
        RemixGui::DragFloat("Sparse Sampling Rate##ptPerformance", &PtPerformance::samplingRateObject(), 0.005f, 1.0f / 16.0f, 1.0f, "%.3f");
        RemixGui::DragFloat("Sparse Resolution Scaling Exponent##ptPerformance", &PtPerformance::samplingRateResolutionExponentObject(), 0.01f, 0.0f, 1.0f, "%.2f");

        ImGui::TextSeparator("First Hit");
        ptPerformanceFirstHitCombo.getKey(&PtPerformance::firstHitObject());
        if (PtPerformance::active() && PtPerformance::firstHit() == PtPerformanceFirstHit::Auto) {
          const RtxRasterFirstHit& rasterFirstHit = common->metaRasterFirstHit();
          auto msText = [](float ms) {
            std::array<char, 32> text = {};
            if (ms < 0.0f) {
              std::snprintf(text.data(), text.size(), "-");
            } else {
              std::snprintf(text.data(), text.size(), "%.2f ms", ms);
            }
            return text;
          };
          ImGui::Text("Auto: %s%s", PtPerformance::firstHitRaster() ? "Raster" : "Trace", rasterFirstHit.autoMeasuring() ? " (measuring)" : "");
          ImGui::Text("Raster %s, Trace %s", msText(rasterFirstHit.autoRasterMs()).data(), msText(rasterFirstHit.autoTraceMs()).data());
        }
        ImGui::BeginDisabled(PtPerformance::firstHit() == PtPerformanceFirstHit::Trace);
        RemixGui::Checkbox("Raster Alpha Test", &PtPerformance::rasterAlphaTestObject());
        RemixGui::Checkbox("Raster Blended Surfaces as Cutouts", &PtPerformance::rasterBlendedAsCutoutObject());
        RemixGui::Checkbox("Raster Occlusion Culling", &PtPerformance::rasterOcclusionCullingObject());
        RemixGui::DragInt("Raster Log Interval (frames)", &PtPerformance::rasterLogIntervalFramesObject(), 1.0f, 0, 3600);
        ImGui::EndDisabled();

        ImGui::TextSeparator("Indirect");
        RemixGui::DragInt("Indirect Bounces##ptPerformance", &PtPerformance::indirectBouncesObject(), 0.05f, 1, 2);
        RemixGui::Checkbox("Extra Bounce on Cache Miss", &PtPerformance::cacheMissExtraBounceObject());
        if (PtPerformance::active()) {
          const char* missingFeature = RtxSharc::missingFeature(m_device);
          if (RtxOptions::resolvedIntegrateIndirectMode() == IntegrateIndirectMode::Sharc) {
            ImGui::TextUnformatted("Indirect light: SHARC radiance cache");
          } else if (missingFeature != nullptr) {
            ImGui::TextWrapped("Indirect light: preset mode, the device lacks %s", missingFeature);
          } else {
            ImGui::TextUnformatted("Indirect light: preset mode");
          }
        }
        RemixGui::Checkbox("Indirect Rays Treat Alpha-Tested as Opaque", &PtPerformance::indirectAlphaAsOpaqueObject());
        {
          const bool nvidiaGpu = m_device->adapter()->deviceProperties().vendorID == static_cast<uint32_t>(DxvkGpuVendor::Nvidia);
          ImGui::BeginDisabled(PtPerformance::indirectAlphaAsOpaque() || nvidiaGpu);
          RemixGui::DragFloat("Indirect Alpha-Tested Opaque Beyond (m)", &PtPerformance::indirectAlphaOpaqueDistanceObject(), 0.1f, 0.0f, 100000.0f, "%.1f");
          ImGui::EndDisabled();
        }
        RemixGui::Checkbox("Indirect Simple Shading", &PtPerformance::indirectSimpleShadingObject());
        ImGui::BeginDisabled(!PtPerformance::indirectSimpleShading());
        RemixGui::DragFloat("Indirect Mip Bias", &PtPerformance::secondaryMipBiasObject(), 0.1f, 0.0f, 6.0f, "%.1f");
        ImGui::EndDisabled();
        RemixGui::DragFloat("Indirect Ray Max Distance (m)", &PtPerformance::indirectRayMaxDistanceObject(), 1.0f, 0.0f, 100000.0f, "%.0f");

        ImGui::TextSeparator("Direct");
        RemixGui::DragFloat("Local Shadow Cull Ratio##ptPerformance", &PtPerformance::localShadowCullRatioObject(), 0.001f, 0.0f, 1.0f, "%.3f");
        RemixGui::DragInt("Light BVH Candidates##ptPerformance", &PtPerformance::lightCandidatesObject(), 0.05f, 1, 32);
        RemixGui::Checkbox("Reduced Direct Lighting", &PtPerformance::reducedDirectLightObject());

        ImGui::TextSeparator("Volumetrics and Denoising");
        RemixGui::Checkbox("Reduced Volumetrics", &PtPerformance::reducedVolumetricsObject());
        RemixGui::Checkbox("Combined Denoiser", &PtPerformance::combinedDenoiserObject());
        RemixGui::Checkbox("Reduced Denoiser", &PtPerformance::reducedDenoiserObject());
        RemixGui::DragFloat("Denoiser History (ms, 0 = default)##ptPerformance", &PtPerformance::denoiserHistoryMsObject(), 5.0f, 0.0f, 1000.0f, "%.0f");
        ImGui::BeginDisabled(PtPerformance::denoiserHistoryMs() <= 0.0f);
        RemixGui::DragInt("Denoiser Min History Frames##ptPerformance", &PtPerformance::denoiserMinHistoryFramesObject(), 0.1f, 2, 32);
        ImGui::EndDisabled();
        RemixGui::DragFloat("Denoiser Fast History Clamp (sigma, 0 = default)##ptPerformance", &PtPerformance::denoiserFastHistoryClampSigmaObject(), 0.05f, 0.0f, 4.0f, "%.2f");
        RemixGui::Checkbox("Denoiser Skips Anti-Firefly##ptPerformance", &PtPerformance::denoiserSkipAntiFireflyObject());

        ImGui::TextSeparator("Cache");
        RemixGui::Checkbox("Adaptive Cache Update Interval", &PtPerformance::cacheUpdateAdaptiveObject());
        ImGui::BeginDisabled(!PtPerformance::cacheUpdateAdaptive());
        RemixGui::DragFloat("Relax Above Resolvable Hit Ratio", &PtPerformance::cacheUpdateRelaxHitRatioObject(), 0.005f, 0.5f, 1.0f, "%.3f");
        ImGui::EndDisabled();
        ImGui::BeginDisabled(PtPerformance::cacheUpdateAdaptive());
        RemixGui::DragInt("Cache Update Interval (frames)##ptPerformance", &PtPerformance::cacheUpdateIntervalObject(), 0.05f, 1, 4);
        ImGui::EndDisabled();
        if (PtPerformance::active()) {
          const RtxSharc& sharc = common->metaSharc();
          const float hitRatio = sharc.getPtPerformanceResolvableHitRatio();
          if (hitRatio < 0.0f) {
            ImGui::Text("Cache update interval %u, resolvable hit ratio -", sharc.getUpdateInterval());
          } else {
            ImGui::Text("Cache update interval %u, resolvable hit ratio %.3f", sharc.getUpdateInterval(), hitRatio);
          }
          RemixGui::SetTooltipToLastWidgetOnHover("The adaptive interval compares this ratio with the setting above: cache hits over the first "
                                                  "indirect hits, without the rejected, too close and footprint misses, which no update can fix.");
          // Shares of the first indirect hits, from the recent read back frames.
          const auto& rc = common->metaPathtracerIntegrateIndirect().getRecentPtPerformanceCounters();
          const double queries = rc[PT_PERFORMANCE_COUNTER_CACHE_QUERIES];
          if (queries > 0.0) {
            ImGui::Text("Cache hit ratio over all first hits %.3f", rc[PT_PERFORMANCE_COUNTER_CACHE_HITS] / queries);
            ImGui::Text("Misses: rejected %.3f, too close %.3f, footprint %.3f", rc[PT_PERFORMANCE_COUNTER_MISS_REJECTED] / queries,
                        rc[PT_PERFORMANCE_COUNTER_MISS_TOO_CLOSE] / queries, rc[PT_PERFORMANCE_COUNTER_MISS_FOOTPRINT] / queries);
            ImGui::Text("Misses: no entry %.3f, unfilled %.3f; sky %.3f", rc[PT_PERFORMANCE_COUNTER_MISS_NO_ENTRY] / queries,
                        rc[PT_PERFORMANCE_COUNTER_MISS_UNFILLED] / queries,
                        rc[PT_PERFORMANCE_COUNTER_SKY] / (queries + rc[PT_PERFORMANCE_COUNTER_SKY]));
          }
        }
        ImGui::EndDisabled();
        ImGui::Unindent();
      }

      RemixGui::Separator();

      RemixGui::Checkbox("Allow Full Screen Exclusive?", &RtxOptions::allowFSEObject());
      RemixGui::Checkbox("Show DXVK HUD (Alt+H)", &RtxOptions::showDxvkHudObject());

      // Deliberately not gated on a support query. The driver-core capability parameters are
      // exactly what is missing on the machines the snippet backend exists to serve, so hiding
      // the section behind them would hide the fix along with the problem; the panel reports
      // availability in its own status line instead.
      {
        auto& neuralUplift = common->metaNeuralUplift();
        RemixGui::Separator();

        if (RemixGui::CollapsingHeader("DLSS 3D-Guided Neural Generation [Experimental]", collapsingHeaderClosedFlags)) {
          ImGui::Indent();
          ImGui::PushID("DLSS 3D-Guided Neural Generation");
          neuralUplift.showImguiSettings(true);
          ImGui::PopID();
          ImGui::Unindent();
        }
      }

      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Pathtracing", collapsingHeaderClosedFlags)) {
      ImGui::Indent();

      RemixGui::Checkbox("RNG: seed with frame index", &RtxOptions::rngSeedWithFrameIndexObject());
      RemixGui::Checkbox("Advance time", &RtxOptions::advanceTimeObject());
      if (RemixGui::CollapsingHeader("Resolver", collapsingHeaderClosedFlags)) {
        ImGui::Indent();

        RemixGui::DragInt("Max Primary Interactions", &RtxOptions::primaryRayMaxInteractionsObject(), 1.0f, 1, 255, "%d", sliderFlags);
        RemixGui::DragInt("Max PSR Interactions", &RtxOptions::psrRayMaxInteractionsObject(), 1.0f, 1, 255, "%d", sliderFlags);
        RemixGui::DragInt("Max Secondary Interactions", &RtxOptions::secondaryRayMaxInteractionsObject(), 1.0f, 1, 255, "%d", sliderFlags);
        RemixGui::Checkbox("Last Interaction Skips Cutouts", &RtxOptions::resolveFinalInteractionSkipsNonOpaqueObject());
        RemixGui::Checkbox("Separate Unordered Approximations", &RtxOptions::enableSeparateUnorderedApproximationsObject());
        RemixGui::Checkbox("Direct Translucent Shadows", &RtxOptions::enableDirectTranslucentShadowsObject());
        RemixGui::Checkbox("Direct Alpha Blended Shadows", &RtxOptions::enableDirectAlphaBlendShadowsObject());
        RemixGui::Checkbox("Indirect Translucent Shadows", &RtxOptions::enableIndirectTranslucentShadowsObject());
        RemixGui::Checkbox("Indirect Alpha Blended Shadows", &RtxOptions::enableIndirectAlphaBlendShadowsObject());
        RemixGui::Checkbox("Decal Material Blending", &RtxOptions::enableDecalMaterialBlendingObject());
        RemixGui::Checkbox("Billboard Orientation Correction", &RtxOptions::enableBillboardOrientationCorrectionObject());
        if (RtxOptions::enableBillboardOrientationCorrection()) {
          ImGui::Indent();
          RemixGui::Checkbox("Dev: Use i-prims on primary rays", &RtxOptions::useIntersectionBillboardsOnPrimaryRaysObject());
          ImGui::Unindent();
        }
        RemixGui::Checkbox("Track Particle Object", &RtxOptions::trackParticleObjectsObject());

        RemixGui::SliderFloat("Resolve Transparency Threshold", &RtxOptions::resolveTransparencyThresholdObject(), 0.0f, 1.0f);
        RemixGui::SliderFloat("Resolve Opaqueness Threshold", &RtxOptions::resolveOpaquenessThresholdObject(), 0.0f, 1.0f);

        ImGui::Unindent();
      }

      if (RemixGui::CollapsingHeader("PSR", collapsingHeaderClosedFlags)) {
        ImGui::Indent();

        RemixGui::Checkbox("Reflection PSR Enabled", &RtxOptions::enablePSRRObject());
        RemixGui::Checkbox("Transmission PSR Enabled", &RtxOptions::enablePSTRObject());
        // # bounces limitted by 8b allocation in payload
        // Note: value of 255 effectively means unlimited bounces, and we don't want to allow that
        RemixGui::DragInt("Max Reflection PSR Bounces", &RtxOptions::psrrMaxBouncesObject(), 1.0f, 1, 254, "%d", sliderFlags);
        RemixGui::DragInt("Max Transmission PSR Bounces", &RtxOptions::pstrMaxBouncesObject(), 1.0f, 1, 254, "%d", sliderFlags);
        // Skip PSR on far primary hits (distant water planes).
        RemixGui::DragFloat("PSR Max Distance (m, 0 off)", &RtxOptions::psrMaxDistanceMetersObject(), 1.0f, 0.0f, 100000.0f, "%.0f");
        RemixGui::Checkbox("Outgoing Transmission Approx Enabled", &RtxOptions::enablePSTROutgoingSplitApproximationObject());
        RemixGui::Checkbox("Incident Transmission Approx Enabled", &RtxOptions::enablePSTRSecondaryIncidentSplitApproximationObject());
        RemixGui::DragFloat("Reflection PSR Normal Detail Threshold", &RtxOptions::psrrNormalDetailThresholdObject(), 0.001f, 0.f, 1.f);
        RemixGui::DragFloat("Transmission PSR Normal Detail Threshold", &RtxOptions::pstrNormalDetailThresholdObject(), 0.001f, 0.f, 1.f);

        ImGui::Unindent();
      }

      if (RemixGui::CollapsingHeader("Integrator", collapsingHeaderClosedFlags)) {
        ImGui::Indent();

        RemixGui::Checkbox("Enable Secondary Bounces", &RtxOptions::enableSecondaryBouncesObject());
        RemixGui::Checkbox("Enable Russian Roulette", &RtxOptions::enableRussianRouletteObject());
        RemixGui::Checkbox("Enable Probability Dithering Filtering for Primary Bounce", &RtxOptions::enableFirstBounceLobeProbabilityDitheringObject());
        RemixGui::Checkbox("Unordered Resolve in Indirect Rays", &RtxOptions::enableUnorderedResolveInIndirectRaysObject());
        ImGui::BeginDisabled(!RtxOptions::enableUnorderedResolveInIndirectRays());
        RemixGui::Checkbox("Probabilistic Unordered Resolve in Indirect Rays", &RtxOptions::enableProbabilisticUnorderedResolveInIndirectRaysObject());
        ImGui::EndDisabled();
        RemixGui::Checkbox("Unordered Emissive Particles in Indirect Rays", &RtxOptions::enableUnorderedEmissiveParticlesInIndirectRaysObject());
        RemixGui::Checkbox("Transmission Approximation in Indirect Rays", &RtxOptions::enableTransmissionApproximationInIndirectRaysObject());
        // # bounces limitted by 4b allocation in payload
        // Note: It's possible get up to 16 bounces => will require logic adjustment
        RemixGui::DragInt("Minimum Path Bounces", &RtxOptions::pathMinBouncesObject(), 1.0f, 0, 15, "%d", sliderFlags);
        RemixGui::DragInt("Maximum Path Bounces", &RtxOptions::pathMaxBouncesObject(), 1.0f, RtxOptions::pathMinBounces(), 15, "%d", sliderFlags);
        RemixGui::DragFloat("Firefly Filtering Luminance Threshold", &RtxOptions::fireflyFilteringLuminanceThresholdObject(), 0.1f, 0.0f, FLT_MAX, "%.3f", sliderFlags);
        RemixGui::DragFloat("Secondary Specular Firefly Filtering Threshold", &RtxOptions::secondarySpecularFireflyFilteringThresholdObject(), 0.1f, 0.0f, FLT_MAX, "%.3f", sliderFlags);
        RemixGui::DragFloat("Opaque Diffuse Lobe Probability Zero Threshold", &RtxOptions::opaqueDiffuseLobeSamplingProbabilityZeroThresholdObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Min Opaque Diffuse Lobe Probability", &RtxOptions::minOpaqueDiffuseLobeSamplingProbabilityObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Opaque Specular Lobe Probability Zero Threshold", &RtxOptions::opaqueSpecularLobeSamplingProbabilityZeroThresholdObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Min Opaque Specular Lobe Probability", &RtxOptions::minOpaqueSpecularLobeSamplingProbabilityObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Opaque Opacity Transmission Lobe Probability Zero Threshold", &RtxOptions::opaqueOpacityTransmissionLobeSamplingProbabilityZeroThresholdObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Min Opaque Opacity Transmission Lobe Probability", &RtxOptions::minOpaqueOpacityTransmissionLobeSamplingProbabilityObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Diffuse Transmission Lobe Probability Zero Threshold", &RtxOptions::opaqueDiffuseTransmissionLobeSamplingProbabilityZeroThresholdObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Min Diffuse Transmission Lobe Probability", &RtxOptions::minOpaqueDiffuseTransmissionLobeSamplingProbabilityObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Translucent Specular Lobe Probability Zero Threshold", &RtxOptions::translucentSpecularLobeSamplingProbabilityZeroThresholdObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Min Translucent Specular Lobe Probability", &RtxOptions::minTranslucentSpecularLobeSamplingProbabilityObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Translucent Transmission Lobe Probability Zero Threshold", &RtxOptions::translucentTransmissionLobeSamplingProbabilityZeroThresholdObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Min Translucent Transmission Lobe Probability", &RtxOptions::minTranslucentTransmissionLobeSamplingProbabilityObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);
        RemixGui::DragFloat("Indirect Ray Spread Angle Factor", &RtxOptions::indirectRaySpreadAngleFactorObject(), 0.001f, 0.0f, 1.0f, "%.3f", sliderFlags);

        if (RtxOptions::enableRussianRoulette() && RemixGui::CollapsingHeader("Russian Roulette", collapsingHeaderClosedFlags)) {
          ImGui::Indent();

          RemixGui::DragFloat("1st bounce: Min Continue Probability", &RtxOptions::russianRoulette1stBounceMinContinueProbabilityObject(), 0.01f, 0.0f, 1.0f, "%.3f", sliderFlags);
          RemixGui::DragFloat("1st bounce: Max Continue Probability", &RtxOptions::russianRoulette1stBounceMaxContinueProbabilityObject(), 0.01f, 0.0f, 1.0f, "%.3f", sliderFlags);
          
          secondPlusBounceRussianRouletteModeCombo.getKey(&RtxOptions::russianRouletteModeObject());
          if (RtxOptions::russianRouletteMode() == RussianRouletteMode::ThroughputBased)
          {
            RemixGui::DragFloat("2nd+ bounce: Max Continue Probability", &RtxOptions::russianRouletteMaxContinueProbabilityObject(), 0.01f, 0.0f, 1.0f, "%.3f", sliderFlags);
          }
          else
          {
            RemixGui::DragFloat("2nd+ bounce: Diffuse Continue Probability", &RtxOptions::russianRouletteDiffuseContinueProbabilityObject(), 0.01f, 0.0f, 1.0f, "%.3f", sliderFlags);
            RemixGui::DragFloat("2nd+ bounce: Specular Continue Probability", &RtxOptions::russianRouletteSpecularContinueProbabilityObject(), 0.01f, 0.0f, 1.0f, "%.3f", sliderFlags);
            RemixGui::DragFloat("2nd+ bounce: Distance Factor", &RtxOptions::russianRouletteDistanceFactorObject(), 0.01f, 0.0f, 1.0f, "%.3f", sliderFlags);
          }
          
          ImGui::Unindent();
        }
        ImGui::Unindent();
      }

      // Shown without VK_EXT_opacity_micromap too, where software micromaps can stand in.
      if (RemixGui::CollapsingHeader("Opacity Micromap", collapsingHeaderClosedFlags)) {
        ImGui::Indent();

        RemixGui::Checkbox("Enable Opacity Micromap", &RtxOptions::OpacityMicromap::enableObject());
        RemixGui::Checkbox("Software Micromaps Without the Extension", &RtxOptions::softwareOmmAutoObject());
        RemixGui::SetTooltipToLastRow(
          "rtx.alphaBake.softwareOmmAuto. On GPUs without VK_EXT_opacity_micromap, bakes the micromaps into shader-readable\n"
          "stores and turns on the software micromaps in visibility rays and the primary / PSR resolve loops.\n"
          "Does nothing on GPUs with the extension. More software micromap options are under Opacity Micromap Diagnostics.");
        if (!RtxOptions::getIsOpacityMicromapSupported()) {
          ImGui::TextWrapped(RtxOptions::getEnableSoftwareOmm()
            ? "VK_EXT_opacity_micromap is unavailable. Software micromaps are in use."
            : "VK_EXT_opacity_micromap is unavailable. No micromaps are in use.");
        }

        if (common->getOpacityMicromapManager()) {
          common->getOpacityMicromapManager()->showImguiSettings();
        }
        ImGui::Unindent();
      }

      const VkPhysicalDeviceProperties& props = m_device->adapter()->deviceProperties();
      const NV_GPU_ARCHITECTURE_ID archId = RtxOptions::getNvidiaArch();

      // Shader Execution Reordering
      if (RtxOptions::isShaderExecutionReorderingSupported()) {
        if (RemixGui::CollapsingHeader("Shader Execution Reordering", collapsingHeaderClosedFlags)) {
          ImGui::Indent();

          if (RtxOptions::renderPassIntegrateIndirectRaytraceMode() == DxvkPathtracerIntegrateIndirect::RaytraceMode::TraceRay)
            RemixGui::Checkbox("Enable In Integrate Indirect Pass", &RtxOptions::enableShaderExecutionReorderingInPathtracerIntegrateIndirectObject());
            // Surface/material coherence hint for the indirect reorder (0 = off).
            RemixGui::DragInt("Indirect Surface Hint Bits (0 off)", &RtxOptions::serSurfaceCoherenceHintBitsObject(), 0.1f, 0, 14, "%d", ImGuiSliderFlags_AlwaysClamp);

          ImGui::Unindent();
        }
      }

      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Lighting", collapsingHeaderClosedFlags)) {
      ImGui::Indent();

      common->getSceneManager().getLightManager().showImguiLightOverview();

      if (RemixGui::CollapsingHeader("Effect Light", collapsingHeaderClosedFlags)) {
        ImGui::Indent();

        ImGui::TextWrapped("These settings control the effect lights, which are created by Remix, and attached to objects tagged using the rtx.lightConverter option (found in the texture tagging menu as 'Add Light to Texture').");

        RemixGui::DragFloat("Light Intensity", &RtxOptions::effectLightIntensityObject(), 0.01f, 0.0f, FLT_MAX, "%.3f", sliderFlags);
        RemixGui::DragFloat("Light Radius", &RtxOptions::effectLightRadiusObject(), 0.01f, 0.01f, FLT_MAX, "%.3f", sliderFlags);
        // Plasma ball has first priority
        RemixGui::Checkbox("Plasma Ball Effect", &RtxOptions::effectLightPlasmaBallObject());
        ImGui::BeginDisabled(RtxOptions::effectLightPlasmaBall());
        RemixGui::ColorPicker3("Light Color", &RtxOptions::effectLightColorObject());
        ImGui::EndDisabled();
        ImGui::Unindent();
      }

      RemixGui::DragFloat("Emissive Intensity", &RtxOptions::emissiveIntensityObject(), 0.01f, 0.0f, FLT_MAX, "%.3f", sliderFlags);
      RemixGui::Separator();
      RemixGui::SliderInt("RIS Light Sample Count", &RtxOptions::risLightSampleCountObject(), 0, 64);
      RemixGui::Separator();
      RemixGui::Checkbox("Direct Lighting Enabled", &RtxOptions::enableDirectLightingObject());
      RemixGui::Checkbox("Indirect Lighting Enabled", &RtxOptions::enableSecondaryBouncesObject());

      if (RemixGui::CollapsingHeader("RTXDI", collapsingHeaderClosedFlags)) {
        ImGui::Indent();

        RemixGui::Checkbox("Enable RTXDI", &RtxOptions::useRTXDIObject());

        auto& rtxdi = common->metaRtxdiRayQuery();
        rtxdi.showImguiSettings();
        ImGui::Unindent();
      }

      common->getSceneManager().getLightManager().getLightBvh().showImguiSettings();

      // Indirect Illumination Integration Mode
      if (RemixGui::CollapsingHeader("Indirect Illumination", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        integrateIndirectModeCombo.getKey(&RtxOptions::integrateIndirectModeObject());

        // The cache needs device features some GPUs lack, so the control is disabled there, and performance mode
        // selects the cache on its own, so the control is disabled while the mode is on.
        ImGui::BeginDisabled(!RtxSharc::checkIsSupported(m_device) || PtPerformance::active());
        RemixGui::Checkbox("Indirect Light From Radiance Cache", &RtxSharc::indirectFromCacheObject());
        ImGui::EndDisabled();

        if (RtxOptions::resolvedIntegrateIndirectMode() == IntegrateIndirectMode::ReSTIRGI) {
          if (RemixGui::CollapsingHeader("ReSTIR GI", collapsingHeaderClosedFlags)) {
            ImGui::Indent();
            ImGui::PushID("ReSTIR GI");
            auto& restirGI = common->metaReSTIRGIRayQuery();
            restirGI.showImguiSettings();
            ImGui::PopID();
            ImGui::Unindent();
          }
        } else if (RtxOptions::resolvedIntegrateIndirectMode() == IntegrateIndirectMode::NeuralRadianceCache) {
          if (RemixGui::CollapsingHeader("RTX Neural Radiance Cache", collapsingHeaderClosedFlags)) {

            ImGui::Indent();
            ImGui::PushID("Neural Radiance Cache");
            NeuralRadianceCache& nrc = common->metaNeuralRadianceCache();
            nrc.showImguiSettings(*ctx);
            ImGui::PopID();
            ImGui::Unindent();
          }
        } else if (RtxOptions::resolvedIntegrateIndirectMode() == IntegrateIndirectMode::Sharc) {
          if (RemixGui::CollapsingHeader("SHARC", collapsingHeaderClosedFlags)) {
            ImGui::Indent();
            ImGui::PushID("SHARC");
            common->metaSharc().showImguiSettings();
            ImGui::PopID();
            ImGui::Unindent();
          }
        }

        ImGui::Unindent();
      }

      if (RemixGui::CollapsingHeader("NEE Cache", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        ImGui::PushID("NEE Cache");
        auto& neeCache = common->metaNeeCache();
        neeCache.showImguiSettings();
        ImGui::PopID();
        ImGui::Unindent();
      }

      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Sparse Rendering", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      common->metaSparseRendering().showImguiSettings();
      ImGui::Unindent();
    }

    RtxParticleSystemManager::showImguiSettings();

    RtxPointInstancerSystem::showImguiSettings();

    if (RemixGui::CollapsingHeader("RTX Volumetrics (Global)", collapsingHeaderClosedFlags)) {
      ImGui::Indent();

      common->metaGlobalVolumetrics().showImguiSettings();

      common->metaDustParticles().showImguiSettings();

      common->metaRasterParticles().showImguiSettings();

      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Subsurface Scattering", collapsingHeaderClosedFlags)) {
      ImGui::Indent();

      RemixGui::Checkbox("Enable Thin Opaque", &RtxOptions::SubsurfaceScattering::enableThinOpaqueObject());
      RemixGui::Checkbox("Enable Texture Maps", &RtxOptions::SubsurfaceScattering::enableTextureMapsObject());

      RemixGui::Checkbox("Enable Diffusion Profile SSS", &RtxOptions::SubsurfaceScattering::enableDiffusionProfileObject());

      if (RtxOptions::SubsurfaceScattering::enableDiffusionProfile()) {
        RemixGui::SliderFloat("SSS Scale", &RtxOptions::SubsurfaceScattering::diffusionProfileScaleObject(), 0.0f, 100.0f);
        RemixGui::Checkbox("Transmittance Texture Follows Albedo (sRGB + Tint)", &RtxOptions::SubsurfaceScattering::transmittanceFollowsAlbedoObject());

        RemixGui::Checkbox("Enable SSS Transmission", &RtxOptions::SubsurfaceScattering::enableTransmissionObject());
        if (RtxOptions::SubsurfaceScattering::enableTransmission()) {
          RemixGui::Checkbox("Enable SSS Transmission Single Scattering", &RtxOptions::SubsurfaceScattering::enableTransmissionSingleScatteringObject());
          RemixGui::Checkbox("Enable Transmission Diffusion Profile Correction [Experimental]", &RtxOptions::SubsurfaceScattering::enableTransmissionDiffusionProfileCorrectionObject());
          RemixGui::DragInt("SSS Transmission BSDF Sample Count", &RtxOptions::SubsurfaceScattering::transmissionBsdfSampleCountObject(), 0.1f, 1, 64, "%d", ImGuiSliderFlags_AlwaysClamp);
          RemixGui::DragInt("SSS Transmission Single Scattering Sample Count", &RtxOptions::SubsurfaceScattering::transmissionSingleScatteringSampleCountObject(), 0.1f, 1, 64, "%d", ImGuiSliderFlags_AlwaysClamp);
        }
      }

      RemixGui::DragInt2("Diffusion Profile Sampling Debugging Pixel Position", &RtxOptions::SubsurfaceScattering::diffusionProfileDebugPixelPositionObject(), 0.1f, 0, INT32_MAX, "%d", ImGuiSliderFlags_AlwaysClamp);

      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Alpha Test/Blending", collapsingHeaderClosedFlags)) {
      ImGui::Indent();

      RemixGui::Checkbox("Render Alpha Blended", &RtxOptions::enableAlphaBlendObject());
      RemixGui::Checkbox("Render Alpha Tested", &RtxOptions::enableAlphaTestObject());
      RemixGui::Separator();

      RemixGui::Checkbox("Emissive Blend Translation", &RtxOptions::enableEmissiveBlendModeTranslationObject());

      RemixGui::Checkbox("Emissive Blend Override", &RtxOptions::enableEmissiveBlendEmissiveOverrideObject());
      RemixGui::DragFloat("Emissive Blend Override Intensity", &RtxOptions::emissiveBlendOverrideEmissiveIntensityObject(), 0.001f, 0.0f, FLT_MAX, "%.3f", sliderFlags);
      RemixGui::Checkbox("Emissive Blend Override: Scale by Material", &RtxOptions::emissiveBlendOverrideScaleByMaterialObject());

      RemixGui::Separator();
      RemixGui::SliderFloat("Particle Softness", &RtxOptions::particleSoftnessFactorObject(), 0.f, 0.5f);
      RemixGui::Checkbox("Skip See-Through Particle Spots", &RtxOptions::skipTransparentHitsObject());
      RemixGui::SetTooltipToLastWidgetOnHover("Skips the lighting work where a ray crosses a fully see-through part of a particle (smoke sprite corners and edges). "
                                              "Faster in thick smoke, with no change to the image at a threshold of 0.");
      ImGui::BeginDisabled(!RtxOptions::skipTransparentHits());
      RemixGui::SliderFloat("Skip Below Opacity", &RtxOptions::skipOpacityThresholdObject(), 0.f, 0.05f, "%.4f");
      RemixGui::SetTooltipToLastWidgetOnHover("Also skips particle spots at or below this opacity. 0 changes nothing in the image; "
                                              "0.004 (1/255) skips more in thick smoke but can thin out many very faint layers slightly.");
      ImGui::EndDisabled();
      RemixGui::Separator();
      if (RemixGui::CollapsingHeader("Weighted Blended OIT", collapsingHeaderClosedFlags)) {
        RemixGui::Checkbox("Enable", &RtxOptions::wboitEnabledObject());
        ImGui::BeginDisabled(!RtxOptions::wboitEnabled());
        RemixGui::SliderFloat("Energy Compensation", &RtxOptions::wboitEnergyLossCompensationObject(), 1.f, 10.f);
        RemixGui::SliderFloat("Depth Weight Tuning", &RtxOptions::wboitDepthWeightTuningObject(), 0.01f, 10.f);
        ImGui::EndDisabled();
      }
      common->metaComposite().showStochasticAlphaBlendImguiSettings();
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Denoising", collapsingHeaderClosedFlags)) {
      bool isRayReconstructionEnabled = RtxOptions::isRayReconstructionEnabled();
      const bool useNRD = !isRayReconstructionEnabled;
      ImGui::Indent();
      ImGui::BeginDisabled(!useNRD);
      RemixGui::Checkbox("Denoising Enabled", &RtxOptions::useDenoiserObject());
      RemixGui::Checkbox("Reference Mode | Accumulation", &RtxOptions::useDenoiserReferenceModeObject());

      if (RtxOptions::useDenoiserReferenceMode()) {
        common->metaComposite().showAccumulationImguiSettings();
      }

      ImGui::EndDisabled();

      if(RemixGui::CollapsingHeader("Settings", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        RemixGui::Checkbox("Separate Primary Direct/Indirect Denoiser", &RtxOptions::denoiseDirectAndIndirectLightingSeparatelyObject());
        RemixGui::Checkbox("Reset History On Settings Change", &RtxOptions::resetDenoiserHistoryOnSettingsChangeObject());
        RemixGui::Checkbox("Replace Direct Specular HitT with Indirect Specular HitT", &RtxOptions::replaceDirectSpecularHitTWithIndirectSpecularHitTObject());
        RemixGui::Checkbox("Use Virtual Shading Normals", &RtxOptions::useVirtualShadingNormalsForDenoisingObject());
        RemixGui::Checkbox("Adaptive Resolution Denoising", &RtxOptions::adaptiveResolutionDenoisingObject());
        RemixGui::Checkbox("Adaptive Accumulation", &RtxOptions::adaptiveAccumulationObject());
        common->metaDemodulate().showImguiSettings();
        common->metaComposite().showDenoiseImguiSettings();
        ImGui::Unindent();
      }
      bool useDoubleDenoisers = RtxOptions::resolvedDenoiseDirectAndIndirectLightingSeparately();
      if (isRayReconstructionEnabled) {
        if (RemixGui::CollapsingHeader("DLSS-RR", collapsingHeaderClosedFlags)) {
          ImGui::Indent();
          ImGui::PushID("DLSS-RR");
          common->metaRayReconstruction().showRayReconstructionImguiSettings(true);
          ImGui::PopID();
          ImGui::Unindent();
        }
      }
      
      if (useNRD)
      {
        if (useDoubleDenoisers) {
          if (RemixGui::CollapsingHeader("Primary Direct Light Denoiser", collapsingHeaderClosedFlags)) {
            ImGui::Indent();
            ImGui::PushID("Primary Direct Light Denoiser");
            common->metaPrimaryDirectLightDenoiser().showImguiSettings();
            ImGui::PopID();
            ImGui::Unindent();
          }

          if (RemixGui::CollapsingHeader("Primary Indirect Light Denoiser", collapsingHeaderClosedFlags)) {
            ImGui::Indent();
            ImGui::PushID("Primary Indirect Light Denoiser");
            common->metaPrimaryIndirectLightDenoiser().showImguiSettings();
            ImGui::PopID();
            ImGui::Unindent();
          }
        } else {
          if (RemixGui::CollapsingHeader("Primary Direct/Indirect Light Denoiser", collapsingHeaderClosedFlags)) {
            ImGui::Indent();
            ImGui::PushID("Primary Direct/Indirect Light Denoiser");
            common->metaPrimaryCombinedLightDenoiser().showImguiSettings();
            ImGui::PopID();
            ImGui::Unindent();
          }
        }

        if (RemixGui::CollapsingHeader("Secondary Direct/Indirect Light Denoiser", collapsingHeaderClosedFlags)) {
          ImGui::Indent();
          ImGui::PushID("Secondary Direct/Indirect Light Denoiser");
          common->metaSecondaryCombinedLightDenoiser().showImguiSettings();
          ImGui::PopID();
          ImGui::Unindent();
        }
      }

      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Post-Processing", collapsingHeaderClosedFlags)) {
      ImGui::Indent();

      if (RemixGui::CollapsingHeader("Composition", collapsingHeaderClosedFlags))
        common->metaComposite().showImguiSettings();

      if (RtxOptions::upscalerType() == UpscalerType::TAAU) {
        if (RemixGui::CollapsingHeader("TAA-U", collapsingHeaderClosedFlags))
          common->metaTAA().showImguiSettings();
      }

      fork_hooks::showPostProcessingStackSettings(ctx);

      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Debug", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      common->metaDebugView().showImguiSettings();
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Geometry", collapsingHeaderClosedFlags)) {
      ImGui::Indent();

      RemixGui::Checkbox("Enable Triangle Culling (Globally)", &RtxOptions::enableCullingObject());
      RemixGui::Checkbox("Enable Triangle Culling (Override Secondary Rays)", &RtxOptions::enableCullingInSecondaryRaysObject());
      RemixGui::Separator();
      RemixGui::DragInt("Min Prims in Dynamic BLAS", &RtxOptions::minPrimsInDynamicBLASObject(), 1.f, 100, 0);
      RemixGui::DragInt("Max Prims in Merged BLAS", &RtxOptions::maxPrimsInMergedBLASObject(), 1.f, 100, 0);
      RemixGui::Checkbox("Force Merge All Meshes", &RtxOptions::forceMergeAllMeshesObject());
      RemixGui::Checkbox("Minimize BLAS Merging", &RtxOptions::minimizeBlasMergingObject());
      RemixGui::Checkbox("Defer Deforming Geometry Uploads", &RtxGeometryUtils::deferVertexUploadsObject());
      if (RemixGui::CollapsingHeader("Acceleration Structure Tuning", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        RemixGui::DragInt("Share Small BLAS at N Instances (0 = off)", &RtxOptions::minInstancesToShareSmallBlasObject(), 1.f, 0, 4096);
        RemixGui::DragInt("BLAS Build Scratch Budget (MB, 0 = unlimited)", &RtxOptions::maxBlasBuildScratchMBObject(), 1.f, 0, 16384);
        RemixGui::DragInt("Min Frames Between OMM Rebinds (0 = next frame)", &RtxOptions::ommRebindIntervalFramesObject(), 1.f, 0, 600);
        RemixGui::DragInt("Own BLAS for Moved Geometry, Frames (0 = off)", &RtxOptions::ownBlasForMovedInstancesFramesObject(), 1.f, 0, 100000);
        RemixGui::DragInt("Own BLAS for Hidden/Shown Geometry, Frames (0 = off)", &RtxOptions::ownBlasForToggledInstancesFramesObject(), 1.f, 0, 100000);
        RemixGui::DragInt("Own BLAS for Chronically Dirty Geometry After N Frames (0 = off)", &RtxOptions::ownBlasForChronicallyDirtyFramesObject(), 1.f, 0, 1000);
        RemixGui::DragInt("Chronically Dirty Geometry: Keep Own BLAS for N Frames", &RtxOptions::ownBlasChronicallyDirtyHoldFramesObject(), 1.f, 1, 100000);
        RemixGui::DragInt("Keep Recently Changed Geometry Apart for N Frames (0 = off)", &AccelManager::volatileGeometryFramesObject(), 1.f, 0, 100000);
        RemixGui::DragInt("Max Prims per Merged BLAS Bucket (0 = unlimited)", &RtxOptions::maxPrimsPerMergedBucketObject(), 1024.f, 0, 16777216);
        RemixGui::DragFloat("Merged BLAS World Cell Size (0 = auto)", &RtxOptions::mergedBucketCellSizeObject(), 64.f, 0.f, 1000000.f, "%.0f");
        RemixGui::Checkbox("Auto Cell Size from Scene Scale (when size is 0)", &RtxOptions::autoCellSizeObject());
        ImGui::TextDisabled("Effective cell size: %.1f", RtxOptions::effectiveMergedBucketCellSize());
        RemixGui::DragInt("Static Clusters: Young Instance Frames", &RtxOptions::clusterYoungFramesObject(), 1.f, 0, 1000);
        RemixGui::DragInt("Static Clusters: Young Folds per Frame", &RtxOptions::clusterFoldsPerFrameObject(), 0.1f, 1, 64);
        RemixGui::Checkbox("Compact Stable BLAS", &RtxOptions::compactStableBlasObject());
        RemixGui::DragInt("Compact BLAS Unchanged for N Frames", &RtxOptions::compactStableBlasFramesObject(), 1.f, 1, 100000);
        RemixGui::DragInt("Rebuild BLAS After N Refits (0 = never)", &RtxOptions::maxBlasRefitsBeforeRebuildObject(), 1.f, 0, 100000);
        RemixGui::Checkbox("Rebuild Particle BLASes Instead of Refitting", &RtxOptions::rebuildParticleBlasObject());
        RemixGui::Checkbox("Temporal Passes Trace the Previous Frame's TLAS", &AccelManager::usePreviousTlasObject());
        RemixGui::Checkbox("Refit TLAS While Instances Are Unchanged", &AccelManager::tlasRefitObject());
        RemixGui::DragInt("TLAS: Full Build After N Refits", &AccelManager::tlasRefitRebuildFramesObject(), 1.f, 1, 1000);
        RemixGui::DragFloat("TLAS: Full Build When Moved Fraction Exceeds", &AccelManager::tlasRefitMovedFractionObject(), 0.01f, 0.f, 1.f, "%.2f");
        RemixGui::DragInt("Frames to Keep Instances", &RtxOptions::numFramesToKeepInstancesObject(), 1.f, 1, 10000);
        RemixGui::DragInt("Frames to Keep BLAS / Geometry", &RtxOptions::numFramesToKeepBLASObject(), 1.f, 1, 10000);
        RemixGui::DragInt("Frames to Keep Pooled BLAS (0 = as above)", &RtxOptions::numFramesToKeepMergedBlasObject(), 1.f, 0, 10000);
        RemixGui::Combo("API Retained: Hidden Instances", &RtxOptions::retainedHiddenPolicyObject(),
          "Release (age out)\0Keep ray traced\0Keep resident, not ray traced\0");
        ImGui::Unindent();
      }
      RemixGui::Separator();
      RemixGui::Checkbox("Portals: Virtual Instance Matching", &RtxOptions::useRayPortalVirtualInstanceMatchingObject());
      RemixGui::Checkbox("Portals: Fade In Effect", &RtxOptions::enablePortalFadeInEffectObject());
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Shadow Terminator Fix", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RemixGui::Checkbox("Enable Terminator Offset", &RtxOptions::ShadowTerminator::enableOffsetObject());
      ImGui::Indent();
      ImGui::BeginDisabled(!RtxOptions::ShadowTerminator::enableOffset());
      ImGui::TextWrapped("NOTE: The options below are metric (ensure a correct scene scale).");
      RemixGui::DragFloat("Area Threshold (in meters^2)", &RtxOptions::ShadowTerminator::maxAreaObject(), 0.01f, 0.f, 100.f);
      RemixGui::DragFloat("Max Offset Length (in meters)", &RtxOptions::ShadowTerminator::maxLengthObject(), 0.01f, 0.f, 1.f);
      ImGui::EndDisabled();
      ImGui::Unindent();

      RemixGui::Separator();
      RemixGui::Checkbox("Terminator Transition Softening", &RtxOptions::ShadowTerminator::softenObject());

      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Host Integration (API)", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RemixGui::DragInt("Max Imported Texture Dimension (0 = host cap only)", &RtxOptions::HostImport::maxCopiedTextureDimensionObject(), 16.f, 0, 16384);
      ImGui::TextWrapped("This applies to textures imported after the change.");
      RemixGui::Checkbox("Device-Local Static Meshes, No Second Copy (new meshes)", &RtxOptions::HostImport::deviceLocalStaticMeshesObject());
      RemixGui::Checkbox("Refresh Meshes in Their Own Buffers", &RtxOptions::HostImport::refreshGeometryInPlaceObject());
      RemixGui::Checkbox("Trees Sway in the Wind (when the game sends wind)", &RtxOptions::WindDeform::enableObject());
      RemixGui::Checkbox("Grass Sways in the Wind (when the game sends wind)", &RtxOptions::WindDeform::instanceShearObject());
      if (SpecularOcclusionOptions::enable()) {
        // Specular occlusion forces the grazing rule on (OpaqueMaterialOptions::fillShaderParams): show it so.
        bool forcedOn = true;
        ImGui::BeginDisabled();
        ImGui::Checkbox("Grazing Reflection Follows Material F0", &forcedOn);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
          ImGui::SetTooltip("On while Specular Occlusion is on: the occluded F0 also lowers the grazing reflection.\n"
                            "rtx.opaqueMaterial.grazingFollowsBaseReflectivity applies again when Specular Occlusion is off.");
        }
      } else {
        RemixGui::Checkbox("Grazing Reflection Follows Material F0", &OpaqueMaterialOptions::grazingFollowsBaseReflectivityObject());
      }
      RemixGui::Checkbox("Material Dielectric Specular", &RtxOptions::HostImport::enableMaterialDielectricSpecularObject());
      RemixGui::Checkbox("Material Dielectric Specular: Highlights Only Where Declared", &RtxOptions::HostImport::enableDielectricSpecularDirectOnlyObject());
      RemixGui::Checkbox("Specular Occlusion", &SpecularOcclusionOptions::enableObject());
      if (SpecularOcclusionOptions::enable()) {
        ImGui::Indent();
        RemixGui::SliderFloat("Specular Occlusion Strength", &SpecularOcclusionOptions::strengthObject(), 0.0f, 1.0f, "%.2f");
        RemixGui::Combo("Specular Occlusion Estimator", &SpecularOcclusionOptions::estimatorObject(), "Cone-Cone\0Lagarde\0");
        ImGui::Unindent();
      }
      energyConservingBsdfModeCombo.getKey(&EnergyConservingBsdfOptions::modeObject());
      if (EnergyConservingBsdfOptions::mode() != EnergyConservingBsdfMode::Legacy) {
        ImGui::Indent();
        RemixGui::SliderFloat("Energy-Conserving BSDF Diffuse Roughness", &EnergyConservingBsdfOptions::diffuseRoughnessScaleObject(), 0.0f, 1.0f, "%.2f");
        RemixGui::Checkbox("OpenPBR Coat Split PSR", &EnergyConservingBsdfOptions::enableSplitCoatPsrObject());
        ImGui::Unindent();
      }
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("VRAM Budget", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      {
        static const char* kLevelNames[] = { "none", "elevated", "high", "critical" };
        const vram_budget::HostInfo info = vram_budget::hostInfo();
        const vram_budget::FreedTotals freed = vram_budget::freedTotals();
        const double pct = info.budgetBytes ? 100.0 * double(info.usageBytes) / double(info.budgetBytes) : 0.0;
        const uint32_t level = vram_budget::level();
        ImGui::Text("Level: %u (%s)%s", level, kLevelNames[std::min(level, 3u)],
                    info.requestHostRelease ? ", host asked to release" : "");
        ImGui::Text("Demand (driver usage minus free space inside chunks): %llu / %llu MiB (%.1f%%), to release %llu MiB",
                    (unsigned long long) (info.usageBytes >> 20), (unsigned long long) (info.budgetBytes >> 20), pct,
                    (unsigned long long) (info.bytesToRelease >> 20));
        ImGui::Text("Freed so far: pooled BLAS %llu MiB, scratch %llu MiB, empty chunks %llu MiB, import mips ~%llu MiB (%u level changes)",
                    (unsigned long long) (freed.pooledBlas >> 20), (unsigned long long) (freed.scratch >> 20),
                    (unsigned long long) (freed.emptyChunks >> 20), (unsigned long long) (freed.importCapSkipped >> 20), freed.levelChanges);
      }
      if (ImGui::TreeNode("Memory Report##vrambudget")) {
        showMemoryReport();
        ImGui::TreePop();
      }
      if (ImGui::TreeNode("Allocator Chunks##vrambudget")) {
        showAllocatorChunks();
        ImGui::TreePop();
      }
      RemixGui::Checkbox("Enable VRAM Budget", &VramBudget::enableObject());
      ImGui::BeginDisabled(!VramBudget::enable());
      RemixGui::Checkbox("Keep What Is Only Out of View", &OutOfViewMemory::keepOutOfViewObject());
      ImGui::EndDisabled();
      if (ImGui::TreeNode("Advanced##vrambudget")) {
        ImGui::BeginDisabled(!VramBudget::enable());
        RemixGui::DragFloat("Elevated at % of Budget", &VramBudget::elevatedPercentObject(), 0.1f, 50.f, 120.f, "%.1f");
        RemixGui::DragFloat("High at % of Budget", &VramBudget::highPercentObject(), 0.1f, 50.f, 120.f, "%.1f");
        RemixGui::DragFloat("Critical at % of Budget", &VramBudget::criticalPercentObject(), 0.1f, 50.f, 120.f, "%.1f");
        RemixGui::DragFloat("Hysteresis (%)", &VramBudget::hysteresisPercentObject(), 0.1f, 0.f, 20.f, "%.1f");
        RemixGui::DragInt("Frames Below Before Relaxing", &VramBudget::relaxFramesObject(), 1.f, 1, 100000);
        RemixGui::DragInt("Frames Between Escalations", &VramBudget::escalateFramesObject(), 1.f, 0, 10000);
        RemixGui::DragInt("Max Level", &VramBudget::maxLevelObject(), 0.05f, 0, 3);
        RemixGui::DragInt("Budget Override MiB (0 = driver)", &VramBudget::budgetOverrideMBObject(), 16.f, 0, 262144);
        RemixGui::DragFloat("Drain Memory Kinds With Free Space Above (%)", &VramBudget::slackPercentObject(), 0.5f, 1.f, 100.f, "%.0f");
        RemixGui::Checkbox("Drain Sparse Memory Chunks", &VramBudget::drainSparseChunksObject());
        RemixGui::DragInt("Released Import Copy Size (px, 0 = keep game image)", &VramBudget::releasedImportMaxSizeObject(), 16.f, 0, 16384);
        RemixGui::DragFloat("Drain Chunks Used Below (%)", &VramBudget::drainOccupancyPercentObject(), 0.5f, 1.f, 100.f, "%.0f");
        RemixGui::Checkbox("Move Textures Out of Draining Chunks", &VramBudget::relocateDrainingTexturesObject());
        RemixGui::DragInt("Drop Mips Unsampled for Frames (0 = never)", &VramBudget::idleMipFramesObject(), 10.f, 0, 100000);
        RemixGui::DragInt("Evict Micromaps Unused for Frames (0 = at limit only)", &VramBudget::idleMicromapFramesObject(), 10.f, 0, 100000);
        RemixGui::DragInt("Log Interval Frames (0 = changes only)", &VramBudget::logIntervalFramesObject(), 1.f, 0, 100000);
        RemixGui::Separator();
        RemixGui::Checkbox("L1: Free Idle Pooled BLAS and Scratch", &VramBudget::freeIdleAccelMemoryObject());
        RemixGui::Checkbox("L1: Release Empty Allocator Chunks", &VramBudget::releaseEmptyChunksObject());
        RemixGui::Checkbox("L1: Shrink OMM Cache (x0.5, L2 x0.25)", &VramBudget::shrinkOmmCacheObject());
        RemixGui::Checkbox("L1: Shrink Replacement Texture Budget (x0.75, L2 x0.5)", &VramBudget::shrinkReplacementTextureBudgetObject());
        RemixGui::Checkbox("L1: Force BLAS Compaction", &VramBudget::forceBlasCompactionObject());
        RemixGui::Checkbox("L2: Cap New Host-Import Copies", &VramBudget::capHostImportCopiesObject());
        RemixGui::DragInt("L2 Import Cap (px)", &VramBudget::highImportCapObject(), 16.f, 0, 16384);
        RemixGui::DragInt("L3 Import Cap (px)", &VramBudget::criticalImportCapObject(), 16.f, 0, 16384);
        RemixGui::Checkbox("Ask Host to Release Far Content", &VramBudget::signalHostObject());
        RemixGui::DragInt("Host Release From Level", &VramBudget::hostSignalLevelObject(), 0.05f, 1, 3);
        ImGui::EndDisabled();
        RemixGui::Checkbox("Release Empty Chunks Even Without Pressure (measure slack)", &VramBudget::releaseEmptyChunksAlwaysObject());
        ImGui::TreePop();
      }
      if (ImGui::TreeNode("Allocation Trace##vrambudget")) {
        RemixGui::Checkbox("Log Application Texture Allocations", &AllocationTrace::allocationTraceObject());
        RemixGui::DragInt("Summary Interval (s, 0 = only when turned off)", &AllocationTrace::allocationTraceSummarySecondsObject(), 1.f, 0, 3600);
        ImGui::TreePop();
      }
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Texture Streaming [Experimental]", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      if (RtxOptions::TextureManager::hotReload()) {
        ImGui::TextColored(ImVec4{ 250 / 255.F, 176 / 255.F, 50 / 255.F, 1.F }, "Hot-reloading active.");
        ImGui::Dummy({ 0, 2 });
      }
      ImGui::BeginDisabled(!RtxOptions::TextureManager::samplerFeedbackEnable());
      {
        if (RtxOptions::TextureManager::fixedBudgetEnable() && RtxOptions::TextureManager::samplerFeedbackEnable()) {
          if (RemixGui::DragFloatMB_showGB("Texture Budget##1",
                                        &RtxOptions::TextureManager::fixedBudgetMiBObject(),
                                        0.5f, 1.f, 32.f, "%.1f GB", ImGuiSliderFlags_NoRoundToFormat)) {
            ctx->getCommonObjects()->getSceneManager().requestVramCompaction();
          }
        } else {
          // always disabled drag float just to show the available texture cache budget
          ImGui::BeginDisabled(true);
          const char* formatstr = RtxOptions::TextureManager::samplerFeedbackEnable()
            ? "%.1f GB"
            : "UNB%0.0fUND";
          static float s_dummy{};
          s_dummy = RtxOptions::TextureManager::samplerFeedbackEnable()
            ? float(g_streamedTextures_budgetBytes) / 1024.F / 1024.F / 1024.F
            : 0.F;
          RemixGui::DragFloat("Texture Cache##2", &s_dummy, 0.5f, 1.f, 32.f, formatstr, ImGuiSliderFlags_NoRoundToFormat);
          ImGui::EndDisabled();
        }
      }
      {
        ImGui::BeginDisabled(RtxOptions::TextureManager::fixedBudgetEnable());
        if (RemixGui::DragInt("of VRAM is dedicated to Textures",
                            &RtxOptions::TextureManager::budgetPercentageOfAvailableVramObject(),
                            10.F,
                            10,
                            100,
                            "%d%%")) {
          ctx->getCommonObjects()->getSceneManager().requestVramCompaction();
        }
        ImGui::EndDisabled();
      }
      if (RemixGui::Checkbox("Force Fixed Texture Budget", &RtxOptions::TextureManager::fixedBudgetEnableObject())) {
        // budgeting technique changed => ask DXVK to return unused VRAM chunks to OS to better represent consumption
        ctx->getCommonObjects()->getSceneManager().requestVramCompaction();
      }
      ImGui::EndDisabled();

      ImGui::Dummy({ 0, 2 });
      if (RemixGui::CollapsingHeader("Advanced##texstream", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        ImGui::Text("Streamed Texture VRAM usage: %.1f GB", float(g_streamedTextures_usedBytes) / 1024.F / 1024.F / 1024.F);
        ImGui::Dummy({ 0, 2 });
        RemixGui::Separator();
        ImGui::Dummy({ 0, 2 });
        ImGui::TextUnformatted("Warning: toggling this option will enforce a full texture reload.");
        if (RemixGui::Checkbox("Sampler Feedback", &RtxOptions::TextureManager::samplerFeedbackEnableObject())) {
          // sampler feedback ON/OFF changed => free all to refit textures in VRAM
          ctx->getCommonObjects()->getSceneManager().requestTextureVramFree();
        }
        ImGui::Dummy({ 0, 2 });
        RemixGui::Separator();
        ImGui::Dummy({ 0, 2 });
        if (ImGui::Button("Demote All Textures")) {
          ctx->getCommonObjects()->getSceneManager().requestTextureVramFree();
        }
        RemixGui::Checkbox("Reload Textures on Window Resize", &RtxOptions::reloadTextureWhenResolutionChangedObject());
        ImGui::Unindent();
      }
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Terrain [Experimental]")) {
      ImGui::Indent();

      {
        TerrainMode mode = TerrainMode::None;
        if (TerrainBaker::enableBaking()) {
          mode = TerrainMode::TerrainBaker;
        } else {
          if (RtxOptions::terrainAsDecalsEnabledIfNoBaker()) {
            mode = TerrainMode::AsDecals;
          }
        }

        bool terrainModeChanged = IMGUI_ADD_TOOLTIP(
          terrainModeCombo.getKey(&mode),
          "\'Terrain Baker\': rasterize the draw calls marked as \'Terrain\' into a single mesh that would be used for ray tracing.\n"
          "\n"
          "\'Terrain-as-Decals\': draw calls marked as 'Terrain' are ray traced as decals.");

        if (terrainModeChanged) {
          if (mode == TerrainMode::TerrainBaker) {
            RemixGui::CheckRtxOptionPopups(&TerrainBaker::enableBakingObject());
          } else if (mode == TerrainMode::AsDecals) {
            RemixGui::CheckRtxOptionPopups(&RtxOptions::terrainAsDecalsEnabledIfNoBakerObject());
          }
        }

        switch (mode) {
        case TerrainMode::None: {
          TerrainBaker::enableBaking.setDeferred(false);
          RtxOptions::terrainAsDecalsEnabledIfNoBaker.setDeferred(false);
          break;
        }
        case TerrainMode::TerrainBaker: {
          TerrainBaker::enableBaking.setDeferred(true);
          RtxOptions::terrainAsDecalsEnabledIfNoBaker.setDeferred(false);
          break;
        }
        case TerrainMode::AsDecals: {
          TerrainBaker::enableBaking.setDeferred(false);
          RtxOptions::terrainAsDecalsEnabledIfNoBaker.setDeferred(true);
          break;
        }
        default: break;
        }
      }

      RemixGui::Separator();

      if (TerrainBaker::enableBaking()) {
        common->getTerrainBaker().showImguiSettings();
      } else if (RtxOptions::terrainAsDecalsEnabledIfNoBaker()) {
        RemixGui::Checkbox("Over-modulate Blending", &RtxOptions::terrainAsDecalsAllowOverModulateObject());
      }

      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Player Model", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      RemixGui::Checkbox("Primary Shadows", &RtxOptions::PlayerModel::enablePrimaryShadowsObject());
      RemixGui::Checkbox("Show in Primary Space", &RtxOptions::PlayerModel::enableInPrimarySpaceObject());
      RemixGui::Checkbox("Create Virtual Instances", &RtxOptions::PlayerModel::enableVirtualInstancesObject());
      if (RemixGui::CollapsingHeader("Calibration", collapsingHeaderClosedFlags)) {
        ImGui::Indent();
        RemixGui::DragFloat("Backward Offset", &RtxOptions::PlayerModel::backwardOffsetObject(), 0.01f, 0.f, 100.f);
        RemixGui::DragFloat("Horizontal Detection Distance", &RtxOptions::PlayerModel::horizontalDetectionDistanceObject(), 0.01f, 0.f, 100.f);
        RemixGui::DragFloat("Vertical Detection Distance", &RtxOptions::PlayerModel::verticalDetectionDistanceObject(), 0.01f, 0.f, 100.f);
        ImGui::Unindent();
      }
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Displacement [Experimental]", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      ImGui::TextWrapped("Warning: This is currently implemented using POM with a simple height map, displacing inwards.  The implementation may change in the future, which could include changes to the texture format or displacing outwards.\nRaymarched POM will use a simple raymarch algorithm, and will show artifacts on thin features and at oblique angles.\nQuadtree POM depends on custom mipmaps with maximums instead of averages, which can be generated using `generate_max_mip.py`.");
      RemixGui::Combo("Mode", &RtxOptions::Displacement::modeObject(), "Off\0Raymarched POM\0Quadtree POM\0SCCR (Silhouette Curvature-Corrected Cone Relief)\0");
      RemixGui::Checkbox("Enable Direct Lighting", &RtxOptions::Displacement::enableDirectLightingObject());
      RemixGui::Checkbox("Enable Indirect Lighting", &RtxOptions::Displacement::enableIndirectLightingObject());
      RemixGui::Checkbox("Enable Indirect Hit", &RtxOptions::Displacement::enableIndirectHitObject());
      RemixGui::Checkbox("Enable NEE Cache", &RtxOptions::Displacement::enableNEECacheObject());
      RemixGui::Checkbox("Enable ReSTIR_GI", &RtxOptions::Displacement::enableReSTIRGIObject());
      RemixGui::Checkbox("Enable PSR", &RtxOptions::Displacement::enablePSRObject());
      RemixGui::DragFloat("Global Displacement Factor", &RtxOptions::Displacement::displacementFactorObject(), 0.01f, 0.0f, 20.0f);
      RemixGui::DragFloat("Displacement In Factor", &RtxOptions::Displacement::displacementInFactorObject(), 0.01f, 0.0f, 20.0f);
      RemixGui::DragFloat("Displacement Out Factor", &RtxOptions::Displacement::displacementOutFactorObject(), 0.01f, 0.0f, 20.0f);
      RemixGui::DragInt("Max Iterations", &RtxOptions::Displacement::maxIterationsObject(), 1.f, 1, 256, "%d", sliderFlags);
      if (RtxOptions::Displacement::mode() == DisplacementMode::SCCR) {
        showSccrSettings(common);
      }
      ImGui::Unindent();
    }

    // After Mochabeanproto/dxvk-remix legacyrt ef6f42f, used with permission.
    if (RemixGui::CollapsingHeader("Underwater", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      ImGui::TextWrapped("Underwater look on surfaces seen through a medium (under the water surface, or with the camera underwater): sun absorption, procedural caustics and depth murk. A stand-in for real refractive caustics. The host sets the surface height.");
      RemixGui::Checkbox("Enable", &RtxOptions::Underwater::enableObject());
      RemixGui::DragFloat("Surface Height (world units)", &RtxOptions::Underwater::surfaceHeightObject(), 1.0f, -1.0e6f, 1.0e6f);
      RemixGui::DragFloat("Units Per Metre (0 = atmosphere's)", &RtxOptions::Underwater::unitsPerMeterObject(), 0.5f, 0.0f, 1000.0f);
      RemixGui::DragFloat("Sun Scale (underwater dimming)", &RtxOptions::Underwater::sunScaleObject(), 0.01f, 0.0f, 2.0f);
      RemixGui::DragFloat("Caustic Scale (per metre, higher = finer)", &RtxOptions::Underwater::causticScaleObject(), 0.01f, 0.0f, 10.0f);
      RemixGui::DragFloat("Caustic Strength", &RtxOptions::Underwater::causticStrengthObject(), 0.01f, 0.0f, 10.0f);
      RemixGui::DragFloat("Caustic Speed", &RtxOptions::Underwater::causticSpeedObject(), 0.01f, 0.0f, 10.0f);
      RemixGui::DragFloat3("Murk Absorption R,G,B per metre", &RtxOptions::Underwater::murkAbsorptionObject(), 0.02f, 0.0f, 10.0f, "%.3f", sliderFlags);
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Raytraced Render Target [Experimental]", collapsingHeaderClosedFlags)) {
      ImGui::Indent();
      ImGui::TextWrapped("When a screen in-game is displaying the rasterized results of another camera, this can be used to raytrace that scene.\nNote that the render target texture containing the rasterized results needs to be set to `raytracedRenderTargetTextures` in the texture selection menu.");

      RemixGui::Checkbox("Enable Raytraced Render Targets", &RtxOptions::RaytracedRenderTarget::enableObject());
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("View Distance", collapsingHeaderClosedFlags)) {
      ImGui::Indent();

      viewDistanceModeCombo.getKey(&ViewDistanceOptions::distanceModeObject());

      if (ViewDistanceOptions::distanceMode() != ViewDistanceMode::None) {
        viewDistanceFunctionCombo.getKey(&ViewDistanceOptions::distanceFunctionObject());

        if (ViewDistanceOptions::distanceMode() == ViewDistanceMode::HardCutoff) {
          RemixGui::DragFloat("Distance Threshold", &ViewDistanceOptions::distanceThresholdObject(), 0.1f, 0.0f, 0.0f, "%.2f", sliderFlags);
        } else if (ViewDistanceOptions::distanceMode() == ViewDistanceMode::CoherentNoise) {
          RemixGui::DragFloat("Distance Fade Min", &ViewDistanceOptions::distanceFadeMinObject(), 0.1f, 0.0f, ViewDistanceOptions::distanceFadeMax(), "%.2f", sliderFlags);
          RemixGui::DragFloat("Distance Fade Max", &ViewDistanceOptions::distanceFadeMaxObject(), 0.1f, ViewDistanceOptions::distanceFadeMin(), 0.0f, "%.2f", sliderFlags);
          RemixGui::DragFloat("Noise Scale", &ViewDistanceOptions::noiseScaleObject(), 0.1f, 0.0f, 0.0f, "%.2f", sliderFlags);
        }
      }

      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Material Filtering", collapsingHeaderClosedFlags)) {
      ImGui::Indent();

      RemixGui::Checkbox("Use White Material Textures", &RtxOptions::useWhiteMaterialModeObject());
      RemixGui::Separator();
      RemixGui::Checkbox("Linearize sRGB Textures", &RtxOptions::linearizeSrgbTexturesObject());
      RemixGui::Separator();
      constexpr float kMipBiasRange = 32;
      RemixGui::DragFloat("Mip LOD Bias", &RtxOptions::nativeMipBiasObject(), 0.01f, -kMipBiasRange, kMipBiasRange, "%.2f", sliderFlags);
      RemixGui::DragFloat("Upscaling LOD Bias", &RtxOptions::upscalingMipBiasObject(), 0.01f, -kMipBiasRange, kMipBiasRange, "%.2f", sliderFlags);
      RemixGui::Separator();
      RemixGui::Checkbox("Use Anisotropic Filtering", &RtxOptions::useAnisotropicFilteringObject());
      if (RtxOptions::useAnisotropicFiltering()) {
        RemixGui::DragFloat("Max Anisotropy Samples", &RtxOptions::maxAnisotropySamplesObject(), 0.5f, 1.0f, 16.f, "%.3f", sliderFlags);
      }
      RemixGui::DragFloat("Translucent Decal Albedo Factor", &RtxOptions::translucentDecalAlbedoFactorObject(), 0.01f);
      ImGui::Unindent();
    }

    if (RemixGui::CollapsingHeader("Anti-Culling", collapsingHeaderClosedFlags)) {

      ImGui::Indent();

      RemixGui::Checkbox("Keep Anti-Culling With Free Camera", &RtxOptions::AntiCulling::enableWithFreeCameraObject());
      if (RtCamera::isFreeCameraEnabled() && !RtxOptions::AntiCulling::enableWithFreeCamera()) {
        ImGui::TextUnformatted("Off while the free camera is on.");
      } else if (ctx->getCommonObjects()->getSceneManager().isAntiCullingSupported()) {
        RemixGui::Checkbox("Anti-Culling Objects", &RtxOptions::AntiCulling::Object::enableObject());
        if (RtxOptions::AntiCulling::Object::enable()) {
          RemixGui::Checkbox("High precision Anti-Culling", &RtxOptions::AntiCulling::Object::enableHighPrecisionAntiCullingObject());
          if (RtxOptions::AntiCulling::Object::enableHighPrecisionAntiCulling()) {
            RemixGui::Checkbox("Infinity Far Frustum", &RtxOptions::AntiCulling::Object::enableInfinityFarFrustumObject());
          }
          RemixGui::Checkbox("Enable Bounding Box Hash For Duplication Check", &RtxOptions::AntiCulling::Object::hashInstanceWithBoundingBoxHashObject());
          RemixGui::InputInt("Instance Max Size", &RtxOptions::AntiCulling::Object::numObjectsToKeepObject(), 1, 1, 0);
          RemixGui::DragFloat("Anti-Culling Fov Scale", &RtxOptions::AntiCulling::Object::fovScaleObject(), 0.01f, 0.1f, 2.0f);
          RemixGui::DragFloat("Anti-Culling Far Plane Scale", &RtxOptions::AntiCulling::Object::farPlaneScaleObject(), 0.1f, 0.1f, 10000.0f);
        }
        RemixGui::Separator();
        RemixGui::Checkbox("Anti-Culling Lights", &RtxOptions::AntiCulling::Light::enableObject());
        if (RtxOptions::AntiCulling::Light::enable()) {
          RemixGui::InputInt("Max Number Of Lights", &RtxOptions::AntiCulling::Light::numLightsToKeepObject(), 1, 1, 0);
          RemixGui::InputInt("Max Number of Frames to keep lights", &RtxOptions::AntiCulling::Light::numFramesToExtendLightLifetimeObject(), 1, 1, 0);
          RemixGui::DragFloat("Anti-Culling Lights Fov Scale", &RtxOptions::AntiCulling::Light::fovScaleObject(), 0.01f, 0.1f, 2.0f);
        }
      } else {
        ImGui::Text("The game doesn't set up the View Matrix, \nAnti-Culling is disabled to prevent visual corruption.");
      }

      ImGui::Unindent();
    }

    ImGui::PopItemWidth();
  }

  void ImGUI::render(const Rc<DxvkContext>& ctx, VkExtent2D surfaceSize) {
    ScopedGpuProfileZone(ctx, "ImGUI Render");

    const HWND gameHwnd = ctx->getCommonObjects()->getLastKnownWindowHandle();
    
    // We need a window to render the GUI and for input to work correctly
    if (gameHwnd == 0) {
      return;
    }

    if (m_overlayWin.ptr() != nullptr) {
      m_overlayWin->update(gameHwnd);
    }

    ImGui::SetCurrentContext(m_context);
    ImPlot::SetCurrentContext(m_plotContext);

    // Sometimes games can change windows on us, so we need to check that here and tell ImGUI
    if (m_gameHwnd != gameHwnd) {
      m_gameHwnd = gameHwnd;

      if (m_init) {
        ImGui_ImplWin32_Shutdown();
      }

      ImGui_ImplWin32_Init(gameHwnd);
    }

    if (!m_init) {
      ImGui_ImplDxvk::Init(m_device);

      //execute a gpu command to upload imgui font textures
      createFontsTexture(ctx);

      m_init = true;
    }

    releaseUnlistedTextures(m_device->getCurrentFrameId());

    ImGui_ImplDxvk::NewFrame();
    ImGui_ImplWin32_NewFrame(); 

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float) surfaceSize.width, (float) surfaceSize.height);

    // ImGui::NewFrame() spends ESC on the active text field, key binding or popup first, so the menu only closes
    // when none of them was open before it ran. The Basic menu is itself a modal popup.
    {
      const ImGuiContext& g = *ImGui::GetCurrentContext();
      const UIType showUI = RtxOptions::showUI();
      const int menuPopupCount = showUI == UIType::Basic ? 1 : 0;
      m_escClosesMenu = showUI != UIType::None && g.ActiveId == 0 && g.OpenPopupStack.Size <= menuPopupCount &&
                        g.NavLayer == ImGuiNavLayer_Main;
    }

    ImGui::NewFrame();

    update(ctx);

    ImGui_ImplDxvk::RenderDrawData(ImGui::GetDrawData(), ctx.ptr(), surfaceSize.width, surfaceSize.height);
  }

  void ImGUI::createFontsTexture(const Rc<DxvkContext>& ctx) {
    ImGuiIO& io = ImGui::GetIO();
    ImGui_ImplDxvk::Data* bd = (ImGui_ImplDxvk::Data*)io.BackendRendererUserData;
    
    // Letters and symbols use Inter; digits use Roboto Mono so numbers keep a fixed width.
    ImVector<ImWchar> characterRange;
    {
      ImFontGlyphRangesBuilder builder;
      builder.AddText("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ!\"#$ % &\'()*+,-./:;<=>?@[\\]^_`{|}~ \t\n\r\x0b\x0c");
      builder.BuildRanges(&characterRange);
    }

    ImVector<ImWchar> numericalRange;
    {
      ImFontGlyphRangesBuilder builder;
      builder.AddText("0123456789");
      builder.BuildRanges(&numericalRange);
    }

    ImVector<ImWchar> allRange;
    {
      ImFontGlyphRangesBuilder builder;
      builder.AddText("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ!\"#$ % &\'()*+,-./:;<=>?@[\\]^_`{|}~ \t\n\r\x0b\x0c");
      builder.BuildRanges(&allRange);
    }

    const size_t interMdLength = sizeof(___InterMd) / sizeof(___InterMd[0]);
    const size_t interBdLength = sizeof(___InterBd) / sizeof(___InterBd[0]);
    const size_t robotoMonoLength = sizeof(___RobotoMonoRg) / sizeof(___RobotoMonoRg[0]);

    // Normal Size Font (Default)

    ImFontConfig normalFontCfg = ImFontConfig();
    normalFontCfg.SizePixels = 16.f;
    normalFontCfg.FontDataOwnedByAtlas = false;

    m_regularFont = io.Fonts->AddFontFromMemoryTTF(&___InterMd[0], interMdLength, 0, &normalFontCfg, characterRange.Data);
    normalFontCfg.MergeMode = true;
    io.Fonts->AddFontFromMemoryTTF(&___RobotoMonoRg[0], robotoMonoLength, 0, &normalFontCfg, numericalRange.Data);
    normalFontCfg.MergeMode = false;

    m_boldFont = io.Fonts->AddFontFromMemoryTTF(&___InterBd[0], interBdLength, 0, &normalFontCfg, allRange.Data);

    // Large Size Font

    ImFontConfig largeFontCfg = ImFontConfig();
    largeFontCfg.SizePixels = 24.f;
    largeFontCfg.FontDataOwnedByAtlas = false;

    m_largeFont = io.Fonts->AddFontFromMemoryTTF(&___InterMd[0], interMdLength, 0, &largeFontCfg, characterRange.Data);
    largeFontCfg.MergeMode = true;
    io.Fonts->AddFontFromMemoryTTF(&___RobotoMonoRg[0], robotoMonoLength, 0, &largeFontCfg, numericalRange.Data);

    // User Menu Fonts

    for (size_t i = 0; i < std::size(kUserMenuFontSizes); ++i) {
      ImFontConfig userMenuFontCfg = ImFontConfig();
      userMenuFontCfg.SizePixels = kUserMenuFontSizes[i];
      userMenuFontCfg.FontDataOwnedByAtlas = false;
      m_userMenuFonts[i] = io.Fonts->AddFontFromMemoryTTF(&___InterMd[0], interMdLength, 0, &userMenuFontCfg, characterRange.Data);
      userMenuFontCfg.MergeMode = true;
      io.Fonts->AddFontFromMemoryTTF(&___RobotoMonoRg[0], robotoMonoLength, 0, &userMenuFontCfg, numericalRange.Data);
    }

    // Build the fonts

    io.Fonts->Build();

    // Apply the correct default font based on largeUiMode setting
    io.FontDefault = largeUiMode() ? m_largeFont : m_regularFont;


    // Allocate/upload glyph cache...

    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    size_t row_pitch = (size_t)width * 4 * sizeof(char);
    size_t upload_size = height * row_pitch;

    VkResult err;

    // Create the Image:
    {
      DxvkImageCreateInfo info = {};
      info.type = VK_IMAGE_TYPE_2D;
      info.format = VK_FORMAT_R8G8B8A8_UNORM;
      info.extent.width = width;
      info.extent.height = height;
      info.extent.depth = 1;
      info.mipLevels = 1;
      info.numLayers = 1;
      info.sampleCount = VK_SAMPLE_COUNT_1_BIT;
      info.tiling = VK_IMAGE_TILING_OPTIMAL;
      info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
      info.layout = VK_IMAGE_LAYOUT_GENERAL;
      info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      m_fontTexture = m_device->createImage(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::AppTexture, "imgui font texture");
      bd->FontImage = m_fontTexture->handle();
    }

    // Create the Image View:
    {
      DxvkImageViewCreateInfo info = {};
      info.type = VK_IMAGE_VIEW_TYPE_2D;
      info.format = VK_FORMAT_R8G8B8A8_UNORM;
      info.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
      info.numLevels = 1;
      info.numLayers = 1;
      info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
      m_fontTextureView = m_device->createImageView(m_fontTexture, info);
      bd->FontView = m_fontTextureView->handle();
    }

    ctx->updateImage(m_fontTexture,
      VkImageSubresourceLayers{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
      VkOffset3D{ 0, 0, 0 },
      m_fontTexture->mipLevelExtent(0),
      pixels, row_pitch, upload_size);

    Rc<DxvkSampler> sampler = m_device->getCommon()->getResources().getSampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

    // Store our identifier
    io.Fonts->SetTexID(ImGui_ImplDxvk::AddTexture(sampler, m_fontTextureView));
  }

  namespace {
    // Returns ImGuiMouseButton_COUNT for a key of the keyboard.
    ImGuiMouseButton toImGuiMouseButton(int virtualKey) {
      switch (virtualKey) {
      case VK_LBUTTON: return ImGuiMouseButton_Left;
      case VK_RBUTTON: return ImGuiMouseButton_Right;
      case VK_MBUTTON: return ImGuiMouseButton_Middle;
      case VK_XBUTTON1: return 3;
      case VK_XBUTTON2: return 4;
      default: return ImGuiMouseButton_COUNT;
      }
    }
  }

  bool ImGUI::checkHotkeyState(const VirtualKeys& virtKeys, const bool allowContinuousPress) {
    bool result = false;
    if(virtKeys.size() > 0) {
      auto& io = ImGui::GetIO();
      result = true;
      for(const auto& vk : virtKeys) {
        if(vk.val == VK_SHIFT) {
          result = result && io.KeyShift;
        } else if(vk.val == VK_CONTROL) {
          result = result && io.KeyCtrl;
        } else if(vk.val == VK_MENU) {
          result = result && io.KeyAlt;
        } else if (const ImGuiMouseButton button = toImGuiMouseButton(vk.val); button != ImGuiMouseButton_COUNT) {
          result = result && (allowContinuousPress ? ImGui::IsMouseDown(button) : ImGui::IsMouseClicked(button));
        } else {
          ImGuiKey key = ImGui::GetKeyIndex(ImGui_ImplWin32_VirtualKeyToImGuiKey(vk.val));
          if (allowContinuousPress) {
            result = result && ImGui::IsKeyDown(key);
          } else {
            result = result && ImGui::IsKeyPressed(key, false);
          }
        }
      }
    }
    return result;
  }

  void ImGUI::onCloseMenus() {
    // When closing the menus, try and free up some extra memory, just in case
    //  the user has toggled a bunch of systems while in menus causing an artificial
    //  inflation.
    freeUnusedMemory();

    if (RtxOptions::restoreCursorPosition()) {
      ::SetPhysicalCursorPos(m_cachedGameCursorX, m_cachedGameCursorY);
    }
  }

  void ImGUI::onOpenMenus() {
    // Before opening the menus, try free some memory, the idea being the 
    //  user may want to make some changes to various settings and so they
    //  should have all available memory to do so.
    freeUnusedMemory();

    // Use physical cursor position to avoid DPI scaling issues
    POINT pt;
    ::GetPhysicalCursorPos(&pt);
    m_cachedGameCursorX = pt.x;
    m_cachedGameCursorY = pt.y;
  }

  void ImGUI::freeUnusedMemory() {
    if (!m_device) {
      return;
    }

    m_device->getCommon()->getSceneManager().requestVramCompaction();
  }

}
