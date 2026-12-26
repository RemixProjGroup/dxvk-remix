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
#pragma once

#include <algorithm>
#include <unordered_set>
#include <cassert>
#include <limits>
#include <sstream>
#include <iomanip>

#include "../util/util_keybind.h"
#include "../util/config/config.h"
#include "../util/xxHash/xxhash.h"
#include "../util/util_math.h"
#include "../util/util_env.h"
#include "rtx/algorithm/accumulate.h"
#include "rtx_utils.h"
#include "rtx/concept/ray_portal/ray_portal.h"
#include "rtx_global_volumetrics.h"
#include "rtx_pathtracer_gbuffer.h"
#include "rtx_pathtracer_integrate_direct.h"
#include "rtx_pathtracer_integrate_indirect.h"
#include "rtx_dlss.h"
#include "rtx_materials.h"
#include "rtx/pass/material_args.h"
#include "rtx_anti_culling_view.h"
#include "rtx_option.h"
#include "rtx_option_manager.h"
#include "rtx_hashing.h"
#include "rtx_mod_manager.h"
#include "rtx_software_omm.h"

enum _NV_GPU_ARCHITECTURE_ID;
typedef enum _NV_GPU_ARCHITECTURE_ID NV_GPU_ARCHITECTURE_ID;
enum _NV_GPU_ARCH_IMPLEMENTATION_ID;
typedef enum _NV_GPU_ARCH_IMPLEMENTATION_ID NV_GPU_ARCH_IMPLEMENTATION_ID;

// RTX specific options

namespace dxvk {
  class DxvkDevice;

  using RenderPassVolumeIntegrateRaytraceMode = RtxGlobalVolumetrics::RaytraceMode;
  using RenderPassGBufferRaytraceMode = DxvkPathtracerGbuffer::RaytraceMode;
  using RenderPassIntegrateDirectRaytraceMode = DxvkPathtracerIntegrateDirect::RaytraceMode;
  using RenderPassIntegrateIndirectRaytraceMode = DxvkPathtracerIntegrateIndirect::RaytraceMode;

  // DLSS-RR is not listed here, because it's considered as a special mode of DLSS
  enum class UpscalerType : int {
    None = 0,
    DLSS,
    NIS,
    TAAU,
    XeSS,
    FSR
  };

  enum class GraphicsPreset : int {
    Ultra = 0,
    High,
    Medium,
    Low,
    Custom,
    // Note: Used to automatically have the graphics preset set on initialization, not used beyond this case
    // as it should be overridden by one of the other values by the time any other code uses it.
    Auto,
    // Low's values. It follows Auto, so the values the presets above store in config files stay the same.
    VeryLow
  };

  enum class RaytraceModePreset {
    Custom = 0,
    Auto = 1
  };

  enum class DlssPreset : int {
    Off = 0,
    On,
    Custom
  };

  enum class XeSSPreset : int {
    UltraPerf = 0,
    Performance,
    Balanced,
    Quality,
    UltraQuality,
    UltraQualityPlus,
    NativeAA,
    Custom,
    Invalid
  };

  enum class NisPreset : int {
    Performance = 0,
    Balanced,
    Quality,
    Fullscreen
  };

  enum class TaauPreset : int {
    UltraPerformance = 0,
    Performance,
    Balanced,
    Quality,
    Fullscreen
  };

  enum class CameraAnimationMode : int {
    CameraShake_LeftRight = 0,
    CameraShake_FrontBack,
    CameraShake_Yaw,
    CameraShake_Pitch,
    YawRotation
  };

  // The frame generation backend. This selection is the only control that enables frame generation.
  enum class FrameGenerationType : int {
    None = 0,    // Frame generation disabled
    DLSS,        // NVIDIA DLSS Frame Generation (DLSS 3.0/4.0)
    FSR          // AMD FSR Frame Generation
  };

  namespace fork_hooks {
    // Sets Reflex to Low Latency when DLSS Frame Generation is selected.
    // It is the onChange handler of rtx.frameGenerationType, so it also runs for config files, DXVK_FRAMEGEN_TYPE and the API.
    // It is declared here because including rtx_fork_hooks.h would be circular. Implementation in rtx_fork_upscaler_ui.cpp.
    void applyFrameGenerationType(DxvkDevice* device);
  } // namespace fork_hooks

  enum class UIType : int {
    None = 0,
    Basic,
    Advanced,
    FirstUseGuide,
    Count
  };

  enum class ReflexMode : int {
    None = 0,
    LowLatency,
    LowLatencyBoost
  };

  enum class FusedWorldViewMode : int {
    None = 0,
    View,
    World
  };
  
  enum class SkyAutoDetectMode : int {
    None = 0,
    CameraPosition,
    CameraPositionAndDepthFlags
  };

  enum class SkyMode : int {
    SkyboxRasterization = 0,
    Numos = 1
  };

  enum class EnableVsync : int {
    Off = 0,
    On = 1,
    WaitingForImplicitSwapchain = 2   // waiting for the app to create the device + implicit swapchain, we latch the vsync setting from there
  };

  enum class IntegrateIndirectMode : int {
    ImportanceSampled = 0,   // Importance sampled integration - provides the noisiest output and used primarily for reference comparisons
    ReSTIRGI = 1,            // Importance Sampled + ReSTIR GI integrations
    NeuralRadianceCache = 2, // Implements a live trained neural network to provide a world space radiance cache and allow the pathtracer to terminate paths earlier into the cache.
    Sharc = 3,               // Spatially hashed world space radiance cache, filled by a sparse update pass and read by the indirect pass to terminate paths early.
  
    Count
  };

  class RtxOptions {

    RTX_OPTION("rtx", fast_unordered_set, lightmapTextures, {},
                  "Textures used for lightmapping (baked static lighting on surfaces) in older games.\n"
                  "These textures will be ignored when attempting to determine the desired textures from a draw to use for ray tracing.");
    RTX_OPTION("rtx", fast_unordered_set, skyBoxTextures, {},
                  "Textures on draw calls used for the sky or are otherwise intended to be very far away from the camera at all times (no parallax).\n"
                  "Any draw calls using a texture in this list will be treated as sky and rendered as such in a manner different from typical geometry.");    
    RTX_OPTION("rtx", fast_unordered_set, skyBoxGeometries, {},
                  "Geometries from draw calls used for the sky or are otherwise intended to be very far away from the camera at all times (no parallax).\n"
                  "Any draw calls using a geometry hash in this list will be treated as sky and rendered as such in a manner different from typical geometry.\n"
                  "The geometry hash being used for sky detection is based off of the asset hash rule, see: \"rtx.geometryAssetHashRuleString\".");
    RTX_OPTION("rtx", fast_unordered_set, ignoreTextures, {},
                  "Textures on draw calls that should be ignored.\n"
                  "Any draw call using an ignore texture will be skipped and not ray traced, useful for removing undesirable rasterized effects or geometry not suitable for ray tracing.");
    RTX_OPTION("rtx", fast_unordered_set, ignoreLights, {},
                  "Lights that should be ignored.\nAny matching light will be skipped and not added to be ray traced.");
    RTX_OPTION("rtx", fast_unordered_set, uiTextures, {},
                  "Textures on draw calls that should be treated as screenspace UI elements.\n"
                  "All exclusively UI-related textures should be classified this way and doing so allows the UI to be rasterized on top of the ray traced scene like usual.\n"
                  "Note that currently the first UI texture encountered triggers RTX injection (though this may change in the future as this does cause issues with games that draw UI mid-frame).");
    RTX_OPTION("rtx", fast_unordered_set, worldSpaceUiTextures, {},
                  "Textures on draw calls that should be treated as worldspace UI elements.\n"
                  "Unlike typical UI textures this option is useful for improved rendering of UI elements which appear as part of the scene (moving around in 3D space rather than as a screenspace element).");
    RTX_OPTION("rtx", fast_unordered_set, worldSpaceUiBackgroundTextures, {}, 
                  "Hack/workaround option for dynamic world space UI textures with a coplanar background.\n"
                  "Apply to backgrounds if the foreground material is a dynamic world texture rendered in UI that is unpredictable and rapidly changing.\n"
                  "This offsets the background texture backwards.");
    RTX_OPTION("rtx", fast_unordered_set, hideInstanceTextures, {},
                  "Textures on draw calls that should be hidden from rendering, but not totally ignored.\n"
                  "This is similar to rtx.ignoreTextures but instead of completely ignoring such draw calls they are only hidden from rendering, allowing for the hidden objects to still appear in captures.\n"
                  "As such, this is mostly only a development tool to hide objects during development until they are properly replaced, otherwise the objects should be ignored with rtx.ignoreTextures instead for better performance.");
    RTX_OPTION("rtx", fast_unordered_set, playerModelTextures, {},
                  "Textures on draw calls that are part of the third-person player model, such as body, head, or held equipment.\n"
                  "By default, tagged instances appear in shadows and reflections but are not drawn in the primary camera view.");
    RTX_OPTION("rtx", fast_unordered_set, playerModelBodyTextures, {},
                  "Textures on the body/root of the third-person player model.\n"
                  "Apply together with third_person_player_model to give the body the same visibility behavior. This category also identifies the anchor Remix uses to filter nearby player-model parts and position virtual instances through portals.");
    RTX_OPTION("rtx", fast_unordered_set, lightConverter, {},
                  "Textures on draw calls that should spawn Remix effect lights.\n"
                  "An effect light is a dynamic sphere light placed at the tagged draw call's geometry centroid; radius, intensity, color, and plasma-ball animation are controlled in the Runtime UI's Lighting > Effect Light section.");
    RTX_OPTION("rtx", fast_unordered_set, particleTextures, {},
                  "Textures on draw calls that should be treated as particles.\n"
                  "When objects are marked as particles more approximate rendering methods are leveraged allowing for more effecient and typically better looking particle rendering.\n"
                  "Generally any billboard-like blended particle objects in the original application should be classified this way.");
    RTX_OPTION("rtx", fast_unordered_set, hairCardTextures, {},
                  "Textures on draw calls that should be treated as alpha-tested hair cards.\n"
                  "Tagged materials preserve fine texture detail, render as cutouts instead of alpha blends, and disable backface culling.");
    RTX_OPTION("rtx", fast_unordered_set, hexTilingTextures, {},
                  "Textures whose visible repetition should be hidden, such as ground, rock, plaster, dirt and grass.\n"
                  "Tagged surfaces show the texture as irregular patches, each taken from another place in it, that fade into each other. The controls are in the rtx.hexTiling options.\n"
                  "Do not tag textures with a regular pattern, such as bricks, planks, tiles or text: their lines break at the patch borders. It also does not suit textures that hold several unrelated images.\n"
                  "It works on solid surfaces. Cutouts, blended surfaces, decals, water, UI, sky, hair, eyes, baked terrain and animated textures stay as they are.");
    RTX_OPTION("rtx", float, hairCardMipBias, -32.0f,
               "The mip level bias applied to textures on materials tagged as hair cards. Large negative values preserve thin strand detail at a distance.");
    RTX_OPTION("rtx", float, hairCardRoughnessScale, 1.0f,
               "An additional roughness multiplier applied only to materials tagged as hair cards.");
    RTX_OPTION("rtx", fast_unordered_set, beamTextures, {},
                  "Textures on draw calls that are already particles or emissively blended and have beam-like geometry.\n"
                  "Typically objects marked as particles or objects using emissive blending will be rendered with a special method which allows re-orientation of the billboard geometry assumed to make up the draw call in indirect rays (reflections for example).\n"
                  "This method works fine for typical particles, but some (e.g. a laser beam) may not be well-represented with the typical billboard assumption of simply needing to rotate around its centroid to face the view direction.\n"
                  "To handle such cases a different beam mode is used to treat objects as more of a cylindrical beam and re-orient around its main spanning axis, allowing for better rendering of these beam-like effect objects.");
    RTX_OPTION("rtx", fast_unordered_set, decalTextures, {},
                  "Textures on draw calls used for static geometric decals or decals with complex topology.\n"
                  "These materials will be blended over the materials underneath them when decal material blending is enabled.\n"
                  "A small configurable offset is applied to each flat/co-planar part of these decals to prevent coplanar geometric cases (which poses problems for ray tracing).");
    // Deprecated decal texture options - these are migrated to decalTextures via onChange callbacks
    public: static void dynamicDecalTexturesOnChange(DxvkDevice* device);
    public: static void singleOffsetDecalTexturesOnChange(DxvkDevice* device);
    public: static void nonOffsetDecalTexturesOnChange(DxvkDevice* device);
    RTX_OPTION_ARGS("rtx", fast_unordered_set, dynamicDecalTextures, {},
                  "Warning: This option is deprecated, please use rtx.decalTextures instead.\n"
                  "Textures on draw calls used for dynamically spawned geometric decals, such as bullet holes.\n"
                  "These materials will be blended over the materials underneath them when decal material blending is enabled.\n"
                  "A small configurable offset is applied to each quad part of these decals to prevent coplanar geometric cases (which poses problems for ray tracing).",
                  args.onChangeCallback = &dynamicDecalTexturesOnChange);
    RTX_OPTION_ARGS("rtx", fast_unordered_set, singleOffsetDecalTextures, {},
                  "Warning: This option is deprecated, please use rtx.decalTextures instead.\n"
                  "Textures on draw calls used for geometric decals that don't inter-overlap for a given texture hash. Textures must be tagged as \"Decal Texture\" or \"Dynamic Decal Texture\" to apply.\n"
                  "Applies a single shared offset to all the batched decal geometry rendered in a given draw call, rather than increasing offset per decal within the batch (i.e. a quad in case of \"Dynamic Decal Texture\").\n"
                  "Note, the offset adds to the global offset among all decals drawn with different draw calls.\n"
                  "The decal textures tagged this way must not inter-overlap within a batch / single draw call since the same offset is applied to all of them.\n"
                  "Applying a single offset is useful for stabilizing decal offsets when a game dynamically batches decals together.\n"
                  "In addition, it makes the global decal offset index grow slower and thus it minimizes a chance of hitting the \"rtx.decals.maxOffsetIndex limit\".",
                  args.onChangeCallback = &singleOffsetDecalTexturesOnChange);
    RTX_OPTION_ARGS("rtx", fast_unordered_set, nonOffsetDecalTextures, {},
                  "Warning: This option is deprecated, please use rtx.decalTextures instead.\n"
                  "Textures on draw calls used for geometric decals with arbitrary topology that are already offset from the base geometry.\n"
                  "These materials will be blended over the materials underneath them when decal material blending is enabled.\n"
                  "Unlike typical decals however these decals have no offset applied to them due assuming the offset is already being done by whatever is passing data to Remix.",
                  args.onChangeCallback = &nonOffsetDecalTexturesOnChange);
    RTX_OPTION("rtx", fast_unordered_set, terrainTextures, {}, "Albedo textures that are baked blended together to form a unified terrain texture used during ray tracing.\n"
                                                                  "Put albedo textures into this category if the game renders terrain as a blend of multiple textures.");
    RTX_OPTION("rtx", fast_unordered_set, opacityMicromapIgnoreTextures, {}, "Textures to ignore when generating Opacity Micromaps. This generally does not have to be set and is only useful for black listing problematic cases for Opacity Micromap usage.");
    RTX_OPTION("rtx", fast_unordered_set, animatedWaterTextures, {},
                  "Textures on draw calls to be treated as \"animated water\".\n"
                  "Objects with this flag applied will animate their normals to fake a basic water effect based on the layered water material parameters, and only when rtx.opaqueMaterial.layeredWaterNormalEnable is set to true.\n"
                  "Should typically be used on static water planes that the original application may have relied on shaders to animate water on.");
    RTX_OPTION("rtx", fast_unordered_set, ignoreBakedLightingTextures, {},
                  "Textures for which to ignore two types of baked lighting, Texture Factors and Vertex Color.\n\n"
                  "Texture Factor disablement:\n"
                  "Using this feature on selected textures will eliminate the texture factors.\n"
                  "For instance, if a game bakes lighting information into the Texture Factor for particular textures, applying this option will remove them.\n"
                  "This becomes useful when unexpected results occur due to the Texture Factor.\n"
                  "Consider an example where the original texture contains red tints baked into the Texture Factor. If a user replaces the texture, it will blend with the red tints, resulting in an undesirable reddish outcome.\n"
                  "In such cases, users can employ this option to eliminate the unwanted tints from their replacement textures.\n"
                  "Similarly, users can tag textures if shadows are baked into the Texture Factor, causing the replacing texture to appear darker than anticipated.\n\n"
                  "Vertex Color disablement:\n"
                  "Using this feature on selected textures will eliminate the vertex colors.\n\n"
                  "Note, enabling this setting will automatically disable multiple-stage texture factor blendings for the selected textures.\n"
                  "Only use this option when necessary, as the Texture Factor and Vertex Color can be used for simulating various texture effects, tagging a texture with this option will unexpectedly eliminate these effects.");
    RTX_OPTION("rtx", fast_unordered_set, ignoreAlphaOnTextures, {},
                  "Textures for which to ignore the alpha channel of the legacy colormap. Textures will be rendered fully opaque as a result.");
    RTX_OPTION("rtx.antiCulling", fast_unordered_set, antiCullingTextures, {},
                  "Textures that are forced to extend life length when anti-culling is enabled.\n"
                  "Some games use different culling methods we can't fully match, use this option to manually add textures to force extend their life when anti-culling fails.");
    RTX_OPTION("rtx.postfx", fast_unordered_set, motionBlurMaskOutTextures, {}, "Disable motion blur for meshes with specific texture.");

    // Manually tagged: onChange parses these into plain static fields read directly by translation code, bypassing getValue(), so RTX_OPTION_INVALIDATION_SCOPE can't auto-tag them.
    public: static void geometryGenerationHashRuleStringOnChange(DxvkDevice* device);
    RTX_OPTION_ARGS("rtx", std::string, geometryGenerationHashRuleString, "positions,indices,texcoords,geometrydescriptor,vertexlayout,vertexshader",
                  "Defines which asset hashes we need to generate via the geometry processing engine.",
                  args.onChangeCallback = &geometryGenerationHashRuleStringOnChange,
                  args.flags = RtxOptionFlags::InvalidatesDrawcallTranslation);
    public: static void geometryAssetHashRuleStringOnChange(DxvkDevice* device);
    RTX_OPTION_ARGS("rtx", std::string, geometryAssetHashRuleString, "positions,indices,geometrydescriptor",
                  "Defines which hashes we need to include when sampling from replacements and doing USD capture.",
                  args.onChangeCallback = &geometryAssetHashRuleStringOnChange,
                  args.flags = RtxOptionFlags::InvalidatesDrawcallTranslation);
    RTX_OPTION("rtx", fast_unordered_set, raytracedRenderTargetTextures, {},
                    "DescriptorHashes for Render Targets. (Screens that should display the output of another camera).");
    RTX_OPTION("rtx", fast_unordered_set, particleEmitterTextures, {}, "Objects rendered with these textures will emit particles that inherit the material of the object itself.");
    RTX_OPTION("rtx", fast_unordered_set, glowTextures, {},
               "Textures of light sources that have no emissive map, such as torches, lava and lamps. A draw with one of them "
               "emits the texture's color where its brightest channel is above rtx.glow.threshold, so the dark parts of the "
               "texture, such as a torch's stick or a lamp's frame, do not glow. Applies to D3D9 draws.");
    RTX_OPTION("rtx", fast_unordered_set, smoothNormalsTextures, {},
                  "Textures on draw calls whose geometry should have smooth normals generated on the GPU.\n"
                  "This is useful for older D3D9 games where the geometry may be missing smooth normals, especially when using the VertexShader Capture mechanism.\n"
                  "When a draw call matches, smooth normals will be computed from the triangle mesh and used for ray tracing.");
    
  public:
    RTX_OPTION("rtx", bool, showRaytracingOption, true, "Enables or disables the option to toggle ray tracing in the UI. When set to false the ray tracing checkbox will not appear in the Remix UI.");
    RTX_OPTION_ENV("rtx", bool, enableRaytracing, true, "DXVK_ENABLE_RAYTRACING",
                   "Globally enables or disables ray tracing. When set to false the original game should render mostly as it would in DXVK typically.\n"
                   "Some artifacts may still appear however compared to the original game either due to issues with the underlying DXVK translation or issues in Remix itself.");

    RTX_OPTION("rtx", float, sceneScale, 1, "Defines the ratio of rendering unit (1cm) to game unit, i.e. sceneScale = 1cm / GameUnit.");
    RTX_OPTION("rtx", bool, zUp, false, "Indicates that the Z axis is the \"upward\" axis in the world when true, otherwise the Y axis when false.");
    RTX_OPTION("rtx", bool, leftHandedCoordinateSystem, false, "Indicates that the world space coordinate system is left-handed when true, otherwise right-handed when false.");
    // Note: This time is in milliseconds, should be named something like millisecondDeltaBetweenFrames ideally, but keeping it as it is for now.
    RTX_OPTION_ENV("rtx", float, timeDeltaBetweenFrames, 0.f, "RTX_FRAME_TIME_DELTA_MS",
                   "Frame time delta in milliseconds to use for rendering.\n"
                   "Setting this to 0 will use actual frame time delta for a given frame. Non-zero value allows the actual time delta to be overridden and is primarily used for automation to ensure determinism run to run without variance due to frame time fluctuations.");

    RTX_OPTION_FLAG("rtx", bool, keepTexturesForTagging, false, RtxOptionFlags::NoSave, "A flag to keep all textures in video memory, which can drastically increase VRAM consumption. Intended to assist with tagging textures that are only used for a short period of time (such as loading screens). Use only when necessary!");
    RTX_OPTION_ARGS("rtx.gui", float, textureGridThumbnailScale, 1.f, 
                    "A float to set the scale of thumbnails while selecting textures.\n"
                    "This will be scaled by the default value of 120 pixels.\n"
                    "This value must always be greater than zero.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx", bool, skipDrawCallsPostRTXInjection, false, "Ignores all draw calls recorded after RTX Injection, the location of which varies but is currently based on when tagged UI textures begin to draw.");
    RTX_OPTION("rtx", bool, enableGpuScreenOverlay, true,
               "Lets a native D3D11 host pass its UI render targets to Remix with remixapi_DrawScreenOverlayD3D11, as a "
               "GPU copy with no CPU readback.\n"
               "When off, that call is refused and clears its layers, and the host falls back to the slower CPU overlay "
               "path (DrawScreenOverlay).");
    RTX_OPTION_ARGS("rtx", DlssPreset, dlssPreset, DlssPreset::On, "Combined DLSS Preset for quickly controlling Upscaling, Frame Interpolation and Latency Reduction.",
                    args.environment = "RTX_DLSS_PRESET",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", NisPreset, nisPreset, NisPreset::Balanced, "Adjusts NIS scaling factor, trades quality for performance.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", TaauPreset, taauPreset, TaauPreset::Balanced,  "Adjusts TAA-U scaling factor, trades quality for performance.",
                    args.flags = RtxOptionFlags::UserSetting);
    static void graphicsPresetOnChange(DxvkDevice* device);
    static void recordFallback(RtxOptionImpl& option, int value);
    // Removes the recorded fallbacks that the Quality layer still holds, and forgets all recorded fallbacks.
    static void dropFallbacksFromQualityLayer();
    RTX_OPTION_ARGS("rtx", GraphicsPreset, graphicsPreset, GraphicsPreset::Auto, "Overall rendering preset, higher presets result in higher image quality, lower presets result in better performance. 0: Ultra, 1: High, 2: Medium, 3: Low, 4: Custom, 5: Auto (chosen from the GPU at startup: Low on NVIDIA GPUs older than Ampere, on other vendors' GPUs and on Ampere GPUs with 8 GB of video memory or less, Medium on the others), 6: Very Low (Low's values). Medium, Low and Very Low switch performance mode (rtx.ptPerformance.enable) on, and Ultra and High switch it off.",
                    args.environment = "DXVK_GRAPHICS_PRESET_TYPE",
                    args.onChangeCallback = &graphicsPresetOnChange,
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ENV("rtx", RaytraceModePreset, raytraceModePreset, RaytraceModePreset::Auto, "DXVK_RAYTRACE_MODE_PRESET_TYPE", "");
    RTX_OPTION_FLAG("rtx", bool, lowMemoryGpu, false, RtxOptionFlags::NoSave | RtxOptionFlags::UserSetting, "Enables low memory mode, where we aggressively detune caches and streaming systems to accomodate the lower memory available.");
    RTX_OPTION_ARGS("rtx", float, emissiveIntensity, 1.0f,
                    "A global scale on all emissive intensities. Per-material emissive intensities are the normal way "
                    "to set emission, but this option is useful for debugging without authoring materials.\n"
                    "To convert a game's emissive units to physical units, use rtx.hostCalibration.emissiveOffsetEv "
                    "instead and leave this at 1.",
                    args.minValue = 0.0f);
    RTX_OPTION_ARGS("rtx", float, fireflyFilteringLuminanceThreshold, 1000.0f, "Maximum luminance threshold for the firefly filtering to clamp to.",
                    args.minValue = 0.0f);
    RTX_OPTION("rtx", float, secondarySpecularFireflyFilteringThreshold, 1000.0f, "Firefly luminance clamping threshold for secondary specular signal.");
    RTX_OPTION_ARGS("rtx", float, vertexColorStrength, 0.6f,
                    "A scalar to apply to how strong vertex color influence should be on materials.\n"
                    "A value of 1 indicates that it should be fully considered (though do note the texture operation and relevant parameters still control how much it should be blended with the actual albedo color), a value of 0 indicates that it should be fully ignored.",
                    args.minValue = 0.0f, args.maxValue = 1.0f);
    RTX_OPTION("rtx", bool, vertexColorIsBakedLighting, true, "If true, brightness contribution will be removed from the vertex color by dividing each component by the largest component.");
    RTX_OPTION("rtx", bool, ignoreAllVertexColorBakedLighting, false, "If true, all baked lighting bound to all vertex colors will be ignored.");
    RTX_OPTION("rtx", bool, allowFSE, false,
               "A flag indicating if the application should be able to utilize exclusive full screen mode when set to true, otherwise force it to be disabled when set to false.\n"
               "Exclusive full screen may see performance benefits over other fullscreen modes at the cost of stability in some cases.\n"
               "Do note that on modern Windows full screen optimizations will likely be used regardless which in most cases results in performance similar to exclusive full screen even when it is not in use.");
    RTX_OPTION("rtx", std::string, baseGameModRegex, "", "Regex used to determine if the base game is running a mod, like a sourcemod.");
    RTX_OPTION("rtx", std::string, baseGameModPathRegex, "", "Regex used to redirect RTX Remix Runtime to another path for replacements and rtx.conf.");
    RTX_OPTION("rtx", bool, disableAMDSwitchableGraphics, true,
               "A flag indicating if Remix should attempt to disable AMD's switchable graphics Vulkan layer (VK_LAYER_AMD_swichable_graphics).\n"
               "Due to how some older AMD drivers filter devices exposed to Vulkan it is possible for Remix to see no valid GPUs on a machine when using an integerated AMD GPU with a dedicated Nvidia GPU (for instance a laptop).\n"
               "This is because on such machines both Nvidia Optimus and AMD switchable graphics attempt to filter the device list to promote their respective GPUs, but rather than leaving at least one device all end up filtered out.\n"
               "To work around this issue, Remix can attempt to disable the AMD switchable graphics layer which should eliminate this buggy filtering. As such, this option should generally remain enabled.\n"
               "If this causes an undesired GPU to be selected (e.g. if for some reason you want to force Remix to run on an integerated AMD GPU via the switchable graphics layer), then this option should be disabled.");


    // Shader Compilation
    struct Shader {
      friend class ShaderManager;

      // Note: Shader recompilation is only useful with a development setup for the most part and is disabled when REMIX_DEVELOPMENT is not defined,
      // so these options will not take effect in such builds. They are however still included rather than ifdeffed out to keep consistent options documentation
      // across builds.
      RTX_OPTION("rtx.shader", bool, asyncSpirVRecompilation, true,
                 "When set to true runtime shader recompilation will recompile shaders to SPIR-V asynchronously rather than blocking until complete.\n"
                 "Do note that despite setting this option the actual compilation of the shader from SPIR-V to the ISA will still be blocking as only the prewarming process can handle this step asynchronously for now.\n"
                 "Generally this option should remain enabled, though disabling it may be useful for CI where deterministic behavior is needed, and may be useful to maximize performance at the cost of blocking (by not having application running while compiling to SPIR-V).\n"
                 "This option is mainly meant for development use and should not be set for user-facing operation.");
      RTX_OPTION("rtx.shader", bool, recompileOnLaunch, false,
                 "When set to true runtime shader recompilation will execute on the first frame after launch.\n"
                 "This option is mainly meant for development use and should not be set for user-facing operation. Also see rtx.useLiveShaderEditMode for a similar option which auto-detects shader changes instead.");
      RTX_OPTION("rtx.shader", bool, useLiveEditMode, false,
                 "When set to true shaders will be automatically recompiled when any shader file is updated (saved for instance) in addition to the usual manual recompilation trigger.\n"
                 "This option is mainly meant for development use and should not be set for user-facing operation.");

      RTX_OPTION_ENV("rtx.shader", bool, prewarmAllVariants, false, "RTX_PREWARM_ALL_VARIANTS",
                     "When set to true, all variants of shaders will be prewarmed at launch. Only takes effect when rtx.initializer.asyncShaderPrewarming is set to true.\n"
                     "By default Remix only prewarms shaders which may actually be used at runtime or are accessible by user-facing graphics menus rather than all shader variants accessible by changing options in the developer menu.\n"
                     "This has the benefit of minimizing shader compilation cost for typical users, but may cause shader compilation stalls when changing various options in the developer menu. As such, this option is useful to enable during development to minimize these stalls.\n"
                     "Do note however that enabling this option will have a significant performance impact whenever shaders are uncached (e.g. on first load) due to requiring many more shaders to be compiled. As such using the enviornment variable to set this option locally on a developer's machine is recommended over a configuration file change to ensure it is not accidently enabled for users.");
      RTX_OPTION_ENV("rtx.shader", bool, enableAsyncCompilation, true, "RTX_ENABLE_ASYNC_COMPILATION",
                 "When set to true shader compilation (especially that of prewarming) will be done asynchronously rather than blocking.\n"
                 "Typically shader prewarming with async finalization is done to attempt to compile all required shader variants before they are used, often by overlapping this work with a startup sequence (e.g. a game's loading screen). Often times however this prewarming takes longer than the time available, or an application may not have a startup sequence to begin with and immediately begin using Remix shaders.\n"
                 "To accomodate this, async shader compilation allows for this work to be done asynchronously to avoid blocking the application at the cost of being unable to render anything until the process is complete.\n"
                 "This is typically better choice than blocking however and is recommended to be enabled as on Windows Remix blocking will cause the application to stop responding, making it seem as if the application has crashed if shader compilation takes a long time. Additionally, when combined with rtx.shader.enableAsyncCompilationUI the progress of the compilation process can be shown to the user as a UI, improving user experience.\n"
                 "The main downside to this approach is that when blocking shader compilation is allowed to take up more of the CPU, whereas async shader compilation will have to compete with the application which can make compilation take slightly longer than it would otherwise (especially true if the application's framerate is uncapped).\n"
                 "To mitigate this, Remix can optionally throttle the application during async compilation via rtx.shader.asyncCompilationThrottleMilliseconds to ensure enough time is available for compilation.\n"
                 "Finally, a more minor downside is that when async shader compilation is in use Remix currently has no way of keeping the application in a startup sequence (e.g. keeping a game on its loading screen) while it waits for shaders to compile.\n"
                 "This will mean for instance a game's menu may be active but not be able to render until the compilation is complete, rather than blocking on the loading screen and transitioning to the menu only once all shaders are loaded. Not blocking the application is typically better for user experience regardless though as long as some sort of progress UI is displayed to indicate what is happening.");
      RTX_OPTION("rtx.shader", bool, enableAsyncCompilationUI, true,
                 "Enables a UI message when async shader compilation is in progress to indicate the current compilation progress. Only takes effect when rtx.shader.enableAsyncCompilation is true.\n"
                 "This should usually be enabled as providing information to the user about the current progress of compilation is useful. May be disabled however for automated testing purposes if the nondeterministic behavior of the UI's rendered text interferes with testing.");
      RTX_OPTION("rtx.shader", bool, blockUntilPrewarmed, true,
                 "Covers the screen with a progress screen and holds back the game's keyboard and mouse input while the startup shader prewarm "
                 "compiles shaders, so the game stays in its menus until every prewarmed shader is ready. Only shows when shaders actually "
                 "compile: on the first launch, after an update, or after a driver change. With warm shader caches the prewarm finishes "
                 "in about a second and no screen appears. The Remix menu still opens over it.\n"
                 "Only takes effect when rtx.initializer.asyncShaderPrewarming is true. Turn it off to play while shaders compile, "
                 "with hitches or missing ray traced effects until they are ready.");
      RTX_OPTION("rtx.shader", std::uint32_t, asyncCompilationThrottleMilliseconds, 33,
                 "Specifies a time in milliseconds to throttle each application frame when async shader compilation is in progress. Set to 0 to disable, and only takes effect when rtx.shader.enableAsyncCompilation is true.\n"
                 "This generally should be set to a value low enough to not impact the application framerate significantly (especially if non-ray traced visuals are capable of being displayed by the application while loading, e.g. an intro video), but also high enough to get the desired shader compilation performance (especially relevant if the application is fairly heavy on the CPU during async shader compilation, or on CPUs with few hardware threads).");
      RTX_OPTION("rtx.shader", bool, slimFallbackWhileCompiling, false,
                 "Avoids a stall the first time a slim shader variant is needed: while its pipeline compiles in the "
                 "background, the pass uses the next larger variant that is already compiled. The image is unchanged.");
    } shader;

    struct RaytracedRenderTarget {
      RTX_OPTION("rtx.raytracedRenderTarget", bool, enable, true,
                      "Enables or disables raytracing for render-to-texture effects.  The render target to be raytraced must be specified in the texture selection menu.");
    } raytracedRenderTarget;

    struct ViewModel {
      friend class ImGUI;
      public: static void enableOnChange(DxvkDevice* device);
      RTX_OPTION_ARGS("rtx.viewModel", bool, enable, false, "If true, try to resolve view models (e.g. first-person weapons). World geometry doesn't have shadows / reflections / etc from the view models.",
                       args.onChangeCallback = &enableOnChange);
      RTX_OPTION("rtx.viewModel", float, rangeMeters, 1.0f, "[meters] Max distance at which to find a portal for view model virtual instances. If rtx.viewModel.separateRays is true, this is also max length of view model rays.");
      RTX_OPTION("rtx.viewModel", float, scale, 1.0f, "Scale for view models. Minimize to prevent clipping.");
      RTX_OPTION("rtx.viewModel", bool, enableVirtualInstances, true, "If true, virtual instances are created to render the view models behind a portal.");
      RTX_OPTION("rtx.viewModel", bool, perspectiveCorrection, true, "If true, apply correction to view models (e.g. different FOV is used for view models).");
      RTX_OPTION("rtx.viewModel", bool, gatePreviousPositions, false,
                 "Uses a view model's previous-position buffer only on frames where its geometry was updated. Fixes "
                 "wrong motion vectors on animated, skinned view models (first-person weapons and hands), which "
                 "otherwise compute motion from positions two updates old.");
      RTX_OPTION("rtx.viewModel", bool, passSeeThroughLayers, false,
                 "Lets camera rays pass the see-through layers of a view model without evaluating each as a full surface, "
                 "for example the crosshair, dark edge and shadow in front of a scope's lens. Only layers that are empty at "
                 "the hit point or that reflect nothing are passed, and what they emit and darken stays the same. It acts "
                 "with ray query primary rays while particles are resolved once per pixel (a slim G-buffer level).");
      RTX_OPTION("rtx.viewModel", float, minLightDistance, 0.0f,
                 "A light closer to a view model than this, in the game's units, lights it only as strongly as from this distance. "
                 "A lamp the player carries is so close to the held weapon that it would turn it white, while many games light the "
                 "weapon and the ground alike. The height of the player's eyes is a good value. A lamp at the camera lights the dust and "
                 "smoke around the player by the same limit. 0 turns the limit off.");
      RTX_OPTION("rtx.viewModel", float, maxZThreshold, 0.0f, "If a draw call's viewport has max depth less than or equal to this threshold, then assume that it's a view model.");
    } viewModel;

    struct PlayerModel {
      friend class ImGUI;
      RTX_OPTION("rtx.playerModel", bool, enableVirtualInstances, true, "");
      RTX_OPTION("rtx.playerModel", bool, enableInPrimarySpace, false, "");
      RTX_OPTION("rtx.playerModel", bool, enablePrimaryShadows, true, "");
      RTX_OPTION("rtx.playerModel", float, backwardOffset, 0.f, "");
      RTX_OPTION("rtx.playerModel", float, horizontalDetectionDistance, 34.f, "");
      RTX_OPTION("rtx.playerModel", float, verticalDetectionDistance, 64.f, "");
      RTX_OPTION("rtx.playerModel", float, eyeHeight, 64.f, "");
      RTX_OPTION("rtx.playerModel", float, intersectionCapsuleRadius, 24.f, "");
      RTX_OPTION("rtx.playerModel", float, intersectionCapsuleHeight, 68.f, "");
    } playerModel;

    struct Displacement {
      friend class ImGUI;
      RTX_OPTION("rtx.displacement", DisplacementMode, mode, DisplacementMode::SCCR,
                 "The displacement (parallax) algorithm.\n"
                 "RaymarchPOM: advances the ray in linear steps until it is below the height field.\n"
                 "QuadtreePOM: uses special mipmaps that store maximum instead of average heights, as a quadtree.\n"
                 "SCCR: relaxed cone stepping on cone maps that are generated from the height maps at load time "
                 "(rtx.displacement.coneMap.*), followed by a binary search. Where no cone map is available yet, it "
                 "marches in linear steps like RaymarchPOM. Shell tracing (rtx.displacement.shell.enable) keeps deep "
                 "relief from sliding.\n"
                 "Values: 0: Off, 1: RaymarchPOM, 2: QuadtreePOM, 3: SCCR.");
      RTX_OPTION("rtx.displacement", bool, enableDirectLighting, true, "Whether direct lighting accounts for displacement mapping");
      RTX_OPTION("rtx.displacement", bool, enableIndirectLighting, true, "Whether indirect lighting accounts for displacement mapping");
      RTX_OPTION("rtx.displacement", bool, enableNEECache, true, "Whether the NEE cache accounts for displacement mapping");
      RTX_OPTION("rtx.displacement", bool, enableReSTIRGI, true, "Whether ReSTIR GI accounts for displacement mapping");
      RTX_OPTION("rtx.displacement", bool, enableIndirectHit, false, "Whether indirect ray hits account for displacement mapping (Enabling this is expensive.  Without it, non-perfect reflections of displaced objects will not show displacement.)");
      RTX_OPTION("rtx.displacement", bool, enablePSR, false, "Enable PSR (perfect reflections) for materials with displacement.  Rays that have been perfectly reflected off a POM surface will not collide correctly with other parts of that same surface.");
      RTX_OPTION("rtx.displacement", float, displacementFactor, 1.0f,
                 "Scaling factor for all displacement maps. The relief depth is the material's displace-in plus "
                 "displace-out depth times this factor, in units of the world size of one texture repeat, and it "
                 "means the same in every mode. SCCR differs only with rtx.displacement.enableWorldUnitDepth or "
                 "shell tracing on.");
      RTX_OPTION("rtx.displacement", float, displacementInFactor, 1.0f, "Scale factor for inwards displacement");
      RTX_OPTION("rtx.displacement", float, displacementOutFactor, 1.0f, "Scale factor for outwards displacement");
      RTX_OPTION("rtx.displacement", uint, maxIterations, 64, "The max number of times the POM raymarch will iterate.");
      RTX_OPTION("rtx.displacement", uint, coneSteps, 16,
                 "SCCR: the maximum number of cone steps per march. After that, and where a texel has no cone yet, the "
                 "march continues in linear steps like RaymarchPOM. Higher values resolve deep relief better at a "
                 "higher GPU cost.");
      RTX_OPTION("rtx.displacement", uint, binarySteps, 5,
                 "SCCR: the maximum number of steps that refine the surface crossing a march found. The last step is a "
                 "secant (false-position) step, so 5 is about as precise as 6 plain bisections. With "
                 "rtx.displacement.enableStepLod, refinement stops once the crossing is within half a pixel footprint.");
      RTX_OPTION("rtx.displacement", uint, coneShadowSteps, 8,
                 "SCCR: the maximum number of cone steps of a self-shadow march. After that it continues in linear "
                 "steps, as rtx.displacement.coneSteps does.");
      RTX_OPTION("rtx.displacement", bool, enableStepLod, true,
                 "SCCR: skips march steps that cannot change the result. No step is shorter than one pixel footprint of "
                 "UV travel, refinement stops at half a footprint, and a march that would move less than a quarter of a "
                 "footprint takes a single sample. Saves GPU time on minified height maps and head-on views. "
                 "Self-shadow marches use the height map texel size instead of the pixel footprint.");
      RTX_OPTION("rtx.displacement", float, stepLodScale, 1.0f,
                 "SCCR: steps per pixel footprint for rtx.displacement.enableStepLod. Larger values take finer steps (2 "
                 "takes half-footprint steps), smaller values are faster.");
      RTX_OPTION("rtx.displacement", bool, enableStableFrame, false,
                 "SCCR: marches in the triangle's own tangent frame (its geometric normal and the UV directions of its "
                 "edges) instead of a frame built around the interpolated vertex normal. This keeps the relief attached "
                 "to the mesh when the camera moves, instead of sliding across smoothly shaded low-poly triangles. "
                 "Self-shadows use the same normal.");
      RTX_OPTION("rtx.displacement", bool, enableCurvatureCorrection, true,
                 "SCCR: lays the relief on the smooth surface that the vertex normals describe instead of on the flat "
                 "triangle, by bending the march ray. Restores rounded parallax on smoothly shaded low-poly meshes such "
                 "as rocks. The bend is limited to half the displacement depth.\n"
                 "Needs vertex normals (no effect on flat-shaded meshes) and rtx.displacement.enableStableFrame.");
      RTX_OPTION("rtx.displacement", float, curvatureScale, 1.0f,
                 "SCCR: the strength of rtx.displacement.enableCurvatureCorrection. 1 follows the vertex normals (a "
                 "circular arc between two vertices). 0 is the flat triangle.");
      RTX_OPTION("rtx.displacement", bool, enableWorldUnitDepth, false,
                 "SCCR: keeps the displacement depth constant in world units, whatever the texture tiling. Material "
                 "depths are given in UV units (a ratio of the world size of one texture repeat), so without this a "
                 "densely tiled surface gets shallow relief and a stretched one deep relief, exactly as in the "
                 "RaymarchPOM and QuadtreePOM modes. With it, the depth is scaled by "
                 "rtx.displacement.referenceWorldUnitsPerUv divided by the triangle's world units per UV, limited by "
                 "rtx.displacement.maxWorldUnitDepthScale, so the same material depth only gives the same relief as "
                 "the other modes at the reference density. Self-shadows use the same depth. Shell tracing "
                 "(rtx.displacement.shell.enable) always uses world-unit depth, unless "
                 "rtx.displacement.shell.followWorldUnitDepth is on.");
      RTX_OPTION("rtx.displacement", float, referenceWorldUnitsPerUv, 256.0f,
                 "SCCR: the texture density, in world units per UV unit (the world size of one texture repeat), at "
                 "which rtx.displacement.enableWorldUnitDepth leaves material depths unchanged. This depends on the "
                 "game. Set it with the SCCR World Depth Scale debug view, which shows green where a surface is at this "
                 "density, red where it is tiled more densely and blue where it is stretched.");
      RTX_OPTION("rtx.displacement", float, zeroPlane, -1.0f,
                 "SCCR: the height-map value (0 = black, 1 = white) that lies on the mesh surface, overriding the "
                 "material's split of its depth into displace-in and displace-out. The total depth is kept. 0.5 puts "
                 "mid-grey on the mesh, so white rises above it and black sinks below. Use it when a host passes no "
                 "displace-out depth and the whole relief sinks into the mesh.\n"
                 "A negative value uses the material's own split.");
      RTX_OPTION("rtx.displacement", float, maxWorldUnitDepthScale, 4.0f,
                 "SCCR: the largest factor rtx.displacement.enableWorldUnitDepth applies to a material's depth, up or "
                 "down. 4 keeps the depth between a quarter and 4 times the authored depth.");
      RTX_OPTION("rtx.displacement", uint, indirectShadowSteps, 2,
                 "SCCR: the number of linear steps used for displacement self-shadows of indirect light (secondary "
                 "surfaces, the radiance caches, ReSTIR GI and the first indirect bounce). These marches sample a "
                 "coarser mip and skip refinement, which saves GPU time. Direct light on primary surfaces keeps full "
                 "detail.\n"
                 "0 marches every self-shadow at full detail.");
      RTX_OPTION("rtx.displacement", float, indirectShadowFootprintScale, 1.0f,
                 "SCCR: scales the ray cone footprint used to choose the mip of indirect-light self-shadows "
                 "(rtx.displacement.indirectShadowSteps). Larger values resolve less detail on secondary surfaces. 0 "
                 "uses the step count alone.");
      RTX_OPTION("rtx.displacement", bool, enableDepthOffset, true,
                 "SCCR: writes the depth, linear view depth and motion vectors of a displaced primary surface at the "
                 "relief point the march found instead of at the mesh. Upscalers such as DLSS then reproject the carved "
                 "texels with their own depth, which stops deep relief from smearing or swimming when the camera moves. "
                 "Shading positions, lighting distances and self-shadows still use the mesh.");
      // Opt-in SCCR additions: each one's off value leaves the picture as it was.
      RTX_OPTION("rtx.displacement", float, shadowSoftness, 0.0f,
                 "SCCR: soft self-shadows. The angular radius in degrees of a penumbra added on top of the light's own "
                 "size (which the path tracer already samples): the shadow fades out where the light ray passes the "
                 "relief by less than this cone, so it widens with the occluder's distance and stays sharp at contact. "
                 "0 = hard self-shadows (the default). The Max SCCR quality level sets 3. At most 45.");
      RTX_OPTION("rtx.displacement", int, wallProjection, 0,
                 "SCCR: wall projection of the normal map. Steep walls in the relief (stone sides, brick edges, roots) "
                 "stretch the top-down normal map, so they are lit like flat ground; this blends the normal map's two "
                 "side projections in there (triplanar), each view weighed by the relief normal's component along it. "
                 "0 = off (the default), 3 = on (the Max SCCR quality level sets it). The colour, roughness "
                 "and metallic maps keep the top-down read. Two more height reads and up to two more normal map reads "
                 "per camera hit (plain SCCR and shell); other rays are not affected.");
      RTX_OPTION("rtx.displacement", float, distanceFadeStartPixels, 0.0f,
                 "SCCR: the relief fades out once it is too small to see. Its size on screen is the parallax it can "
                 "show, in camera pixels: the world depth, times the view's slope over the surface, over a pixel's "
                 "world size there. At this many pixels the relief has its full depth; it fades to flat at "
                 "rtx.displacement.distanceFadeEndPixels. From the camera position only, so self-shadows fade alike. "
                 "Saves GPU time and shimmer far away without a visible line. 0 = off (the default); it runs only when the "
                 "start is above the end, for example 16 and 7.");
      RTX_OPTION("rtx.displacement", float, distanceFadeEndPixels, 7.0f,
                 "SCCR: the relief's on-screen size, in camera pixels, at which the distance fade reaches flat "
                 "(see rtx.displacement.distanceFadeStartPixels). 7 by default; it acts only while the start is above it.");
    } displacement;

    // Underwater look (sun absorption, procedural caustics, depth murk) on primary
    // surfaces seen through a medium, see integrator_direct.slangh. After Mochabeanproto/dxvk-remix legacyrt
    // ef6f42f, used with permission; the game-set per-frame camera depth is replaced by a surface height the
    // host sets when the water body changes, and depths are converted with the game's units per meter.
    struct Underwater {
      friend class ImGUI;
      RTX_OPTION("rtx.underwater", bool, enable, false,
                 "Renders an underwater look on primary surfaces that are seen through water, or when the camera is "
                 "inside a medium: direct light dimmed by rtx.underwater.sunScale, procedural caustics, and murk that "
                 "deepens below rtx.underwater.surfaceHeight. The game value __water.fog switches it on too while the camera "
                 "is under water. Costs nothing while off.");
      RTX_OPTION("rtx.underwater", float, surfaceHeight, 0.0f,
                 "The height of the water surface in world units, along the up axis. A host sets it when the water body "
                 "under the camera changes. The murk depth of a surface is this height minus the surface's height.");
      RTX_OPTION("rtx.underwater", float, unitsPerMeter, 0.0f,
                 "Game units per metre for the murk depth and the caustic size. 0 uses rtx.atmosphere.unitsPerMeter, or "
                 "rtx.sceneScale when that is 0 too.");
      RTX_OPTION("rtx.underwater", float, sunScale, 0.6f,
                 "Scales direct light on underwater surfaces, for the sunlight the water above absorbs. Lower values "
                 "are darker.");
      RTX_OPTION("rtx.underwater", float, causticScale, 1.5f,
                 "The frequency of the caustic pattern, per metre. Higher values give smaller, finer caustics.");
      RTX_OPTION("rtx.underwater", float, causticStrength, 1.3f,
                 "The brightness of the caustic ridges added to direct diffuse light under water.");
      RTX_OPTION("rtx.underwater", float, causticSpeed, 1.3f,
                 "The animation speed of the caustic pattern.");
      RTX_OPTION("rtx.underwater", Vector3, murkAbsorption, Vector3(0.15f, 0.06f, 0.02f),
                 "Absorption per metre of depth below the water surface, per colour channel. Red is absorbed fastest by "
                 "default, so deep water turns blue. Higher values darken faster with depth.");
    } underwater;

    // Per-frame feature mask, see rtx_fork_frame_features.h.
    struct FrameFeatures {
      RTX_OPTION("rtx.frameFeatures", bool, liveMaterialCounts, false,
                 "Decides whether a frame needs thin-film, ray portal and thin-opaque shading from the materials still "
                 "in use, instead of from whether such a material was ever created this session. Lets the slim shader "
                 "variants return once those materials are gone. The image is unchanged. [FrameFeatures] in the log "
                 "shows the result.");
      RTX_OPTION("rtx.frameFeatures", bool, validate, false,
                 "Diagnostic: forces the full G-buffer, direct and indirect shaders and records which features the "
                 "frame's pixels actually used. Logs [FrameFeatures] VIOLATION when a pixel used a feature the frame "
                 "was not flagged for, which means a slim shader variant would have left out code the frame needed. "
                 "Costs the savings of the slim variants while on. Run it once per game to check the slim variants are "
                 "safe.");
    };

    // Albedo mixed from several textures. The D3D9 frontend makes such materials, and the shader prewarm prepares for them.
    struct ShaderLayers {
      RTX_OPTION("rtx.worldSpaceCapture", bool, shaderLayers, false,
                 "Shades opaque world-space captured surfaces whose pixel shader mixes several of the game's textures, such as "
                 "terrain, lot ground, roads and distant lot pictures, with that mix: the paints, their shares and the detail "
                 "texture are read from the shader and evaluated at every ray hit at the hit's own sharpness. Ground the mix is "
                 "found for leaves the ground bake. Blended passes over such ground are mixed into it or shown as decals. "
                 "Shaders without a recognised mix keep their material. See documentation/ShaderLayers.md.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, layersFromVertexWeights, false,
                 "With rtx.worldSpaceCapture.shaderLayers, also shades ground whose vertices hold a weight for each of up to seven "
                 "textures with those textures, instead of baking it into a texture of limited sharpness. The ground also shows the "
                 "game's normal maps, and each texture can have a replacement material of its own. Turn it on for games whose "
                 "terrain looks blurry near the camera.");
    };

    // Material census (rtx_fork_material_census.h) and core material record checks (rtx_fork_core_material.h).
    struct CoreMaterial {
      RTX_OPTION("rtx.coreMaterial", bool, census, false,
                 "Diagnostic: every 300 frames, logs [MaterialCensus] lines describing the scene's surfaces: material "
                 "types, alpha states, material features and fixed-function state. CPU only. Does not change rendering.");
      RTX_OPTION("rtx.coreMaterial", bool, selfCheck, false,
                 "Diagnostic for the compact material records: every 300 frames, decodes every compact material record on the "
                 "CPU and compares it with the existing record. Logs [CoreMaterial] check lines with the number of "
                 "mismatches.");
      RTX_OPTION("rtx.coreMaterial", bool, gpuCheck, false,
                 "Diagnostic for the compact material records: every 300 frames, a compute pass decodes both material records "
                 "on the GPU and counts the surfaces that differ. Logs [CoreMaterial] gpuCheck lines two frames later.");
    };

    RTX_OPTION("rtx", bool, resolvePreCombinedMatrices, true, "");

    RTX_OPTION("rtx", uint32_t, minPrimsInDynamicBLAS, 1000, "The minimum number of triangles required to promote a mesh to it's own BLAS, otherwise it lands in the merged BLAS with multiple other meshes.");
    RTX_OPTION("rtx", uint32_t, maxPrimsInMergedBLAS, 50000, "The maximum number of triangles for a mesh that can be in the merged BLAS.  ");
    RTX_OPTION_FLAG("rtx", bool, forceMergeAllMeshes, false, RtxOptionFlags::NoSave, "Force merges all meshes into as few BLAS as possible.  This is generally not desirable for performance, but can be a useful debugging tool.");
    RTX_OPTION_FLAG("rtx", bool, minimizeBlasMerging, false, RtxOptionFlags::NoSave, "Minimize BLAS merging to the minimum possible, this option tries to give all meshes their own BLAS.  This is generally not desirable forperformance, but can be a useful debugging tool.");

    RTX_OPTION_ENV("rtx", bool, enableAlwaysCalculateAABB, false, "RTX_ALWAYS_CALCULATE_AABB", "Calculate an Axis Aligned Bounding Box for every draw call.\n This may improve instance tracking across frames for skinned and vertex shaded calls.");

    // Camera
    struct FreeCam{
      RTX_OPTION("rtx.freeCam", VirtualKeys, keyMoveFaster,  {VirtualKey{VK_LSHIFT}}, "Moves the free camera four times as fast while held.\nExample override: 'rtx.freeCam.keyMoveFaster = RSHIFT'");
      RTX_OPTION("rtx.freeCam", VirtualKeys, keyMoveForward, {VirtualKey{'W'}}, "Moves the free camera forward.\nExample override: 'rtx.freeCam.keyMoveForward = P'");
      RTX_OPTION("rtx.freeCam", VirtualKeys, keyMoveLeft,    {VirtualKey{'A'}}, "Moves the free camera left.\nExample override: 'rtx.freeCam.keyMoveLeft = P'");
      RTX_OPTION("rtx.freeCam", VirtualKeys, keyMoveBack,    {VirtualKey{'S'}}, "Moves the free camera back.\nExample override: 'rtx.freeCam.keyMoveBack = P'");
      RTX_OPTION("rtx.freeCam", VirtualKeys, keyMoveRight,   {VirtualKey{'D'}}, "Moves the free camera right.\nExample override: 'rtx.freeCam.keyMoveRight = P'");
      RTX_OPTION("rtx.freeCam", VirtualKeys, keyMoveUp,      {VirtualKey{'E'}}, "Moves the free camera up.\nExample override: 'rtx.freeCam.keyMoveUp = P'");
      RTX_OPTION("rtx.freeCam", VirtualKeys, keyMoveDown,    {VirtualKey{'Q'}}, "Moves the free camera down.\nExample override: 'rtx.freeCam.keyMoveDown = P'");
      RTX_OPTION("rtx.freeCam", VirtualKeys, keyPitchDown,   {VirtualKey{'I'}}, "Tilts the free camera so that it looks up, as pulling a flight stick down does.\nExample override: 'rtx.freeCam.keyPitchDown = P'");
      RTX_OPTION("rtx.freeCam", VirtualKeys, keyPitchUp,     {VirtualKey{'K'}}, "Tilts the free camera so that it looks down, as pushing a flight stick up does.\nExample override: 'rtx.freeCam.keyPitchUp = P'");
      RTX_OPTION("rtx.freeCam", VirtualKeys, keyYawLeft,     {VirtualKey{'J'}}, "Turns the free camera left.\nExample override: 'rtx.freeCam.keyYawLeft = P'");
      RTX_OPTION("rtx.freeCam", VirtualKeys, keyYawRight,    {VirtualKey{'L'}}, "Turns the free camera right.\nExample override: 'rtx.freeCam.keyYawRight = P'");
    } freeCam;
    RTX_OPTION_ENV("rtx", bool, shakeCamera, false, "RTX_FREE_CAMERA_ENABLE_ANIMATION", "Enables animation of the free camera.");
    RTX_OPTION_ENV("rtx", CameraAnimationMode, cameraAnimationMode, CameraAnimationMode::CameraShake_Pitch, "RTX_FREE_CAMERA_ANIMATION_MODE", "Free camera's animation mode.");
    RTX_OPTION_ENV("rtx", int, cameraShakePeriod, 20, "RTX_FREE_CAMERA_ANIMATION_PERIOD", "Period of the free camera's animation.");
    RTX_OPTION_ENV("rtx", float, cameraAnimationAmplitude, 2.0f, "RTX_FREE_CAMERA_ANIMATION_AMPLITUDE", "Amplitude of the free camera's animation.");
    RTX_OPTION("rtx", bool, skipObjectsWithUnknownCamera, false, "");
    RTX_OPTION("rtx", bool, enableNearPlaneOverride, false,
               "A flag to enable or disable the Camera's near plane override feature.\n"
               "Since the camera is not used directly for ray tracing the near plane the application uses typically does not matter, but for certain matrix-based operations (such as temporal reprojection or voxel grid projection) it is still relevant.\n"
               "The issue arises when geometry is ray traced that is behind where the chosen Camera's near plane is located, typically common on viewmodels especially with how they are ray traced, causing graphical artifacts and other issues.\n"
               "This option helps correct this issue by overriding the near plane value to else (usually smaller) to sit behind the objects in question (such as the view model). As such this option should usually be enabled on games with viewmodels.\n"
               "Do note that when adjusting the near plane the larger the relative magnitude gap between the near and far plane the worse the precision of matrix operations will be, so the near plane should be set as high as possible even when overriding.");
    RTX_OPTION("rtx", float, nearPlaneOverride, 0.1f,
               "The near plane value to use for the Camera when the near plane override is enabled.\n"
               "Only takes effect when rtx.enableNearPlaneOverride is enabled, see that option for more information about why this is useful.");

    RTX_OPTION("rtx", bool, useRayPortalVirtualInstanceMatching, true, "");
    RTX_OPTION("rtx", bool, enablePortalFadeInEffect, false, "");

    RTX_OPTION_ENV("rtx", bool, useRTXDI, true, "DXVK_USE_RTXDI",
                   "A flag indicating if RTXDI should be used, true enables RTXDI, false disables it and falls back on simpler light sampling methods.\n"
                   "RTXDI provides improved direct light sampling quality over traditional methods and should generally be enabled for improved direct lighting quality at the cost of some performance.");
    RTX_OPTION_ARGS("rtx", IntegrateIndirectMode, integrateIndirectMode, IntegrateIndirectMode::Sharc,
                   "Indirect integration mode:\n"
                   "0: Importance Sampled. Typical GI sampling. It gives the noisiest output, so it is not recommended "
                   "for general use. It serves as a reference for validating the other modes.\n"
                   "1: ReSTIR GI. Better indirect path sampling than Importance Sampled, with better indirect diffuse "
                   "and specular quality at a higher performance cost.\n"
                   "2: RTX Neural Radiance Cache (NRC). An AI-based world-space radiance cache, trained live by the "
                   "path tracer. Paths end early by looking up the cache, which saves performance. NRC supports "
                   "infinite bounces, often comes closer to the reference than ReSTIR GI, and is faster where paths "
                   "average 2 or more bounces.\n"
                   "3: SHARC (Spatially Hashed Radiance Cache). A world-space irradiance cache in a hash grid, filled "
                   "by a sparse update pass that traces one path per screen tile. The indirect pass ends a path in a "
                   "cell once that cell has converged.\n"
                   "Where the device lacks the features of the selected cache (SHARC: 64-bit buffer atomics, 16-bit "
                   "storage and ray queries. NRC: an NVIDIA GPU), or the cache cannot start, ReSTIR GI is used instead.\n"
                   "NRC switches to SHARC first where the device supports SHARC.",
                   args.environment = "RTX_INTEGRATE_INDIRECT_MODE",
                   args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", UpscalerType, upscalerType, UpscalerType::DLSS, "Upscaling boosts performance with varying degrees of image quality tradeoff depending on the type of upscaler and the quality mode/preset."
                    " When DLSS (or Ray Reconstruction) is not supported or fails to start, FSR is used instead, then XeSS, then TAA-U, whichever works; the replacement is not saved to the user settings.",
                    args.environment = "DXVK_UPSCALER_TYPE",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", FrameGenerationType, frameGenerationType, FrameGenerationType::None,
                    "The frame generation technology, and the only control that enables frame generation. 0: None "
                    "(off), 1: DLSS (NVIDIA DLSS Frame Generation), 2: FSR (AMD FSR Frame Generation).",
                    args.environment = "DXVK_FRAMEGEN_TYPE",
                    args.onChangeCallback = &fork_hooks::applyFrameGenerationType,
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", bool, enableRayReconstruction, true, "Enables DLSS ray reconstruction, an AI-based denoiser designed for real time ray tracing.",
                    args.environment = "DXVK_RAY_RECONSTRUCTION",
                    args.flags = RtxOptionFlags::UserSetting);

    RTX_OPTION_ARGS("rtx", float, resolutionScale, 0.75f, "",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx", bool, forceCameraJitter, false, "Force enables camera jitter frame to frame.");
    RTX_OPTION("rtx", bool, forceStaticSceneMotionVectors, false, "Forces primary screen-space motion vectors to assume the scene geometry is static, ignoring per-object/skinned (virtual) motion. Camera motion is still fully accounted for."
               "This reprojects the current pixel directly into the previous frame instead of reprojecting the absolute world-space hit position. This is mainly for testing purposes to detect issues due to world space position reprojection errors vs using translated world space which would be the solution.");
    RTX_OPTION("rtx", uint32_t, cameraJitterSequenceLength, 64, "Sets a camera jitter sequence length [number of frames]. It will loop around once the length is reached.");
    RTX_OPTION("rtx", bool, enableDirectLighting, true, "Enables direct lighting (lighting directly from lights on to a surface) on surfaces when set to true, otherwise disables it.");
    RTX_OPTION("rtx", bool, enableSecondaryBounces, true, "Enables indirect lighting (lighting from diffuse/specular bounces to one or more other surfaces) on surfaces when set to true, otherwise disables it.");
      
    // Needs to be > 0
    RTX_OPTION_ARGS("rtx", float, uniqueObjectDistance, 300.f, "The distance (in game units) that an object can move in a single frame before it is no longer considered the same object.\n"
                    "If this is too low, fast moving objects may flicker and have bad lighting.  If it's too high, repeated objects may flicker.\n"
                    "This does not account for sceneScale.", args.minValue = 0.f);

    RTX_OPTION("rtx", bool, useNewGuiInputMethod, true, "Disables the previous method for getting mouse/keyboard input and enables a new method which should be more reliable.  If successful the old method will be deprecated.  This setting can't be changed at runtime, so it must be set in a .conf file.");

    RTX_OPTION_ARGS("rtx", UIType, showUI, UIType::None, "0 = Don't Show, 1 = Show Simple, 2 = Show Advanced, 3 = First Use Guide.",
                    args.environment = "RTX_GUI_DISPLAY_UI",
                    args.flags = RtxOptionFlags::NoSave | RtxOptionFlags::NoReset);
    RTX_OPTION_ARGS("rtx", bool, defaultToAdvancedUI, false, "Whether to default to the Advanced UI when opening the developer menu.", 
                    args.flags = RtxOptionFlags::UserSetting | RtxOptionFlags::NoReset);

    public: static void showUICursorOnChange(DxvkDevice* device);
    RTX_OPTION_ARGS("rtx", bool, showUICursor, true, "If true, the ImGUI mouse cursor will be shown when the UI is active.\n"
                    "Can be toggled with Alt + Delete.", args.onChangeCallback = &showUICursorOnChange);
    
    RTX_OPTION_ARGS("rtx", bool, blockInputToGameInUI, true,
                    "If true, input will not be passed to the game when the UI is active.\n"
                    "Can be toggled with Alt + Backspace", args.flags = RtxOptionFlags::NoSave);

    RTX_OPTION_ARGS("rtx", bool, restoreCursorPosition, false,
                    "If true, the game's mouse cursor position will be restored when the Remix UI is closed.\n"
                    "This should fix the issue where the game camera suddenly turns when closing the UI.\n",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", bool, autoUnblockOptionEdits, false,
                    "If true, editing an RtxOption in the Remix UI that is overridden by a stronger config layer clears the stronger value immediately instead of showing a confirmation dialog.",
                    args.environment = "RTX_IMGUI_AUTO_UNBLOCK_OPTION_EDITS",
                    args.flags = RtxOptionFlags::UserSetting);

    inline static const VirtualKeys kDefaultRemixMenuKeyBinds{ VirtualKey{VK_MENU},VirtualKey{'X'} };
    RTX_OPTION("rtx", VirtualKeys, remixMenuKeyBinds, kDefaultRemixMenuKeyBinds,
               "Hotkey to open and close the Remix menu. ESC also closes it.\n"
               "example override: 'rtx.remixMenuKeyBinds = CTRL, SHIFT, Z'.\n"
               "Full list of key names available in `src/util/util_keybind.h`.");

    RTX_OPTION("rtx", bool, showDxvkHud, true,
               "Draws the DXVK HUD (the items selected by DXVK_HUD or dxvk.hud). Toggle it in the dev menu or with "
               "rtx.dxvkHudToggleKeyBinds. When DXVK_HUD and dxvk.hud select no item (empty or 0), the HUD shows the "
               "items of dxvk.hud = 1 and starts hidden.");
    inline static const VirtualKeys kDefaultDxvkHudToggleKeyBinds{ VirtualKey{VK_MENU},VirtualKey{'H'} };
    RTX_OPTION("rtx", VirtualKeys, dxvkHudToggleKeyBinds, kDefaultDxvkHudToggleKeyBinds,
               "Hotkey to show or hide the DXVK HUD.\n"
               "Example override: 'rtx.dxvkHudToggleKeyBinds = CTRL, SHIFT, H'.");

    RTX_OPTION_ARGS("rtx", DLSSProfile, qualityDLSS, DLSSProfile::Auto, "Adjusts internal DLSS scaling factor, trades quality for performance.",
                    args.environment = "RTX_QUALITY_DLSS",
                    args.flags = RtxOptionFlags::UserSetting);
    // Note: All ray tracing modes depend on the rtx.raytraceModePreset option as they may be overridden by automatic defaults for a specific vendor if the preset is set to Auto. Set
    // to Custom to ensure these settings are not overridden.
    //RenderPassVolumeIntegrateRaytraceMode renderPassVolumeIntegrateRaytraceMode = RenderPassVolumeIntegrateRaytraceMode::RayQuery;
    RTX_OPTION_ARGS("rtx", RenderPassGBufferRaytraceMode, renderPassGBufferRaytraceMode, RenderPassGBufferRaytraceMode::RayQuery,
                   "The ray tracing mode to use for the G-Buffer pass which resolves the initial primary and secondary surfaces to apply lighting to.",
                   args.environment = "DXVK_RENDER_PASS_GBUFFER_RAYTRACE_MODE",
                   args.maxValue = RenderPassGBufferRaytraceMode(uint32_t(RenderPassGBufferRaytraceMode::Count) - 1),
                   args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", RenderPassIntegrateDirectRaytraceMode, renderPassIntegrateDirectRaytraceMode, RenderPassIntegrateDirectRaytraceMode::RayQuery,
                   "The ray tracing mode to use for the Direct Lighting pass which applies lighting to the primary/secondary surfaces.",
                   args.environment = "DXVK_RENDER_PASS_INTEGRATE_DIRECT_RAYTRACE_MODE",
                   args.maxValue = RenderPassIntegrateDirectRaytraceMode(uint32_t(RenderPassIntegrateDirectRaytraceMode::Count) - 1),
                   args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", RenderPassIntegrateIndirectRaytraceMode, renderPassIntegrateIndirectRaytraceMode, RenderPassIntegrateIndirectRaytraceMode::TraceRay,
                   "The ray tracing mode to use for the Indirect Lighting pass which applies lighting to the primary/secondary surfaces.",
                   args.environment = "DXVK_RENDER_PASS_INTEGRATE_INDIRECT_RAYTRACE_MODE",
                   args.maxValue = RenderPassIntegrateIndirectRaytraceMode(uint32_t(RenderPassIntegrateIndirectRaytraceMode::Count) - 1),
                   args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx", bool, captureDebugImage, false, "");

    // Denoiser Options
    RTX_OPTION_ENV("rtx", bool, useDenoiser, true, "DXVK_USE_DENOISER",
                   "Enables usage of denoiser(s) when set to true, otherwise disables denoising when set to false.\n"
                   "Denoising is important for filtering the raw noisy ray traced signal into a smoother and more stable result at the cost of some potential spatial/temporal artifacts (ghosting, boiling, blurring, etc).\n"
                   "Generally should remain enabled except when debugging behavior which requires investigating the output directly, or diagnosing denoising-related issues.");
    RTX_OPTION_ENV("rtx", bool, useDenoiserReferenceMode, false, "DXVK_USE_DENOISER_REFERENCE_MODE",
                   "Enables reference \"denoiser\" (~ accumulation mode) when set to true, otherwise uses a standard denoiser.\n"
                   "The reference denoiser accumulates frames over time to generate a reference multi-sample per pixel contribution\n"
                   "which should converge slowly to the ideal result the renderer is working towards.\n"
                   "It is useful for analyzing quality differences in various denoising methods, post-processing filters,\n"
                   "or for more accurately comparing subtle effects of potentially biased rendering techniques\n"
                   "which may be hard to see through noise and filtering.\n"
                   "It is also useful for higher quality artistic renders of a scene beyond what is possible in real-time.");

    struct Accumulation {
      RTX_OPTION_ARGS("rtx.accumulation", uint32_t, numberOfFramesToAccumulate, 1024,
                 "Number of frames to accumulate render output.\n"
                 "This can be used for generating reference images smoothed over time.\n"
                 "By default the accumulation stops once the limit is reached.\n"
                 "When desired, continous accumulation can be enabled via enableContinuousAccumulation.",
                 args.environment = "RTX_ACCUMULATION_NUMBER_OF_FRAMES_TO_ACCUMULATE",
                 args.minValue = 1);
      RTX_OPTION_ENV("rtx.accumulation", AccumulationBlendMode, blendMode, AccumulationBlendMode::Average, "RTX_ACCUMULATION_BLEND_MODE",
                     "The blend mode to use for accumulating debug view output.\n"
                     "Supported modes are: 0 = Average, 1 = Min, 2 = Max.\n"
                     "Average is the default mode and is the most common mode to use for accumulation.\n"
                     "Min and Max are useful for visualizing the minimum or maximum value of a debug view output over time.");
      RTX_OPTION_ENV("rtx.accumulation", bool, resetOnCameraTransformChange, true, "RTX_ACCUMULATION_RESET_ON_CAMERA_TRANFORM_CHANGE",
                      "Resets the accumulated debug view output when the camera transform changes.");
    } accumulation;

    RTX_OPTION_ARGS("rtx", bool, denoiseDirectAndIndirectLightingSeparately, true, "Denoising quality, high uses separate denoising of direct and indirect lighting for higher quality at the cost of performance.",
                    args.environment = "DXVK_DENOISE_DIRECT_AND_INDIRECT_LIGHTING_SEPARATELY",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx", bool, replaceDirectSpecularHitTWithIndirectSpecularHitT, true, "");
    RTX_OPTION("rtx", bool, adaptiveResolutionDenoising, true, "");
    RTX_OPTION_ENV("rtx", bool, adaptiveAccumulation, true, "DXVK_USE_ADAPTIVE_ACCUMULATION", "");
    RTX_OPTION("rtx", uint32_t, numFramesToKeepInstances, 1, "");
    RTX_OPTION("rtx", uint32_t, numFramesToKeepBLAS, 1, "");
    RTX_OPTION("rtx", uint32_t, numFramesToKeepLights, 100, ""); // NOTE: This was the default we've had for a while, can probably be reduced...
    RTX_OPTION("rtx", bool, clearSceneOnLastExternalMeshDestroyed, true,
               "When the last mesh created through the Remix API is destroyed, immediately clear the scene and"
               " release unused DXVK memory chunks, instead of waiting for frames that an API client (e.g. HdRemix)"
               " may never submit once its scene is empty. Only applies to editor-mode (API-driven) sessions."
               " Set to false to restore the purely frame-driven behavior.");

    static uint32_t numFramesToKeepGeometryData() {
      return numFramesToKeepBLAS();
    }

    static uint32_t numFramesToKeepMaterialTextures() {
      return numFramesToKeepBLAS();
    }

    static bool enablePreviousTLAS() {
      return !isRayReconstructionEnabled() || useReSTIRGI();
    }

    struct AntiCulling {
      struct Object {
        friend class ImGUI;
        friend class RtxOptions;
        // Anti-Culling Options
        RTX_OPTION_ENV("rtx.antiCulling.object", bool, enable, false, "RTX_ANTI_CULLING_OBJECTS", "Extends lifetime of objects that go outside the camera frustum (anti-culling frustum).");
        RTX_OPTION("rtx.antiCulling.object", bool, enableHighPrecisionAntiCulling, true, "Use robust intersection check with Separate Axis Theorem.\n"
                   "This method is slightly expensive but it effectively addresses object flickering issues that arise from corner cases in the fast intersection check method.\n"
                   "Typically, it's advisable to enable this option unless it results in a notable performance drop; otherwise, the presence of flickering artifacts could significantly diminish the overall image quality.");
        RTX_OPTION("rtx.antiCulling.object", bool, enableInfinityFarFrustum, false, "Enable infinity far plane frustum for anti-culling.");
        RTX_OPTION("rtx.antiCulling.object", bool, hashInstanceWithBoundingBoxHash, true, "Hash instances with bounding box hash for object duplication check.\n Disable this when the game using primitive culling which may cause flickering.");
        // TODO: This should be a threshold of memory size
        RTX_OPTION("rtx.antiCulling.object", uint32_t, numObjectsToKeep, 10000, "The maximum number of RayTracing instances to keep when Anti-Culling is enabled.");
        RTX_OPTION("rtx.antiCulling.object", float, fovScale, 1.0f, "Scale applied to the FOV of Anti-Culling Frustum for matching the culling frustum in the original game.");
        RTX_OPTION("rtx.antiCulling.object", float, farPlaneScale, 10.0f, "Scale applied to the far plane for Anti-Culling Frustum for matching the culling frustum in the original game.");
      };
      struct Light {
        friend class ImGUI;
        friend class RtxOptions;
        RTX_OPTION_ENV("rtx.antiCulling.light", bool, enable, false, "RTX_ANTI_CULLING_LIGHTS", "Enable Anti-Culling for lights.");
        RTX_OPTION("rtx.antiCulling.light", uint32_t, numLightsToKeep, 1000, "(DEPRECATED)");
        RTX_OPTION("rtx.antiCulling.light", uint32_t, numFramesToExtendLightLifetime, 1000, "Maximum number of frames to keep  when Anti-Culling is enabled. Make sure not to set this too low (then the anti-culling won't work), nor too high (which will hurt the performance).");
        RTX_OPTION("rtx.antiCulling.light", float, fovScale, 1.0f, "Scalar of the FOV of lights Anti-Culling Frustum.");
      };

      RTX_OPTION("rtx.antiCulling", bool, enableWithFreeCamera, true,
                 "Keeps object and light anti-culling running while the free camera is on.\n"
                 "Objects are always judged against the game camera's frustum, so the free camera can look at what the game culled.\n"
                 "When off, anti-culling stops while the free camera is on and the objects it kept are dropped.");

      inline static bool isObjectAntiCullingEnabled() {
        return anti_culling::active(Object::enable(), RtCamera::isFreeCameraEnabled(), enableWithFreeCamera());
      }

      inline static bool isLightAntiCullingEnabled() {
        return anti_culling::active(Light::enable(), RtCamera::isFreeCameraEnabled(), enableWithFreeCamera());
      }
    };

    // Resolve Options
    // Todo: Potentially document that after a number of resolver interactions is exhausted the next interaction will be treated as a hit regardless.
    RTX_OPTION_ARGS("rtx", uint8_t, primaryRayMaxInteractions, 32,
               "The maximum number of resolver interactions to use for primary (initial G-Buffer) rays.\n"
               "This affects how many Decals, Ray Portals and potentially particles (if unordered approximations are not enabled) may be interacted with along a ray at the cost of performance for higher amounts of interactions.",
               args.minValue = static_cast<uint8_t>(1), args.maxValue = std::numeric_limits<uint8_t>::max());
    RTX_OPTION_ARGS("rtx", uint8_t, psrRayMaxInteractions, 32,
               "The maximum number of resolver interactions to use for PSR (primary surface replacement G-Buffer) rays.\n"
               "This affects how many Decals, Ray Portals and potentially particles (if unordered approximations are not enabled) may be interacted with along a ray at the cost of performance for higher amounts of interactions.",
               args.minValue = static_cast<uint8_t>(1), args.maxValue = std::numeric_limits<uint8_t>::max());
    RTX_OPTION_ARGS("rtx", uint8_t, secondaryRayMaxInteractions, 8,
               "The maximum number of resolver interactions to use for secondary (indirect) rays.\n"
               "This affects how many Decals, Ray Portals and potentially particles (if unordered approximations are not enabled) may be interacted with along a ray at the cost of performance for higher amounts of interactions.\n"
               "This value is recommended to be set lower than the primary/PSR max ray interactions as secondary ray interactions are less visually relevant relative to the performance cost of resolving them.",
               args.minValue = static_cast<uint8_t>(1), args.maxValue = std::numeric_limits<uint8_t>::max());
    RTX_OPTION("rtx", bool, resolveFinalInteractionSkipsNonOpaque, true,
               "Traces the last interaction a resolver ray has left (rtx.primaryRayMaxInteractions, "
               "rtx.psrRayMaxInteractions and rtx.secondaryRayMaxInteractions) without non-opaque geometry, so it lands "
               "on the first opaque surface behind it, or misses.\n"
               "Without this, a ray that crosses more cutout texels than it has interactions, such as dense grass or "
               "foliage seen at a low angle, treats the last card it hits as solid, which shows as sharp triangles of "
               "texture and background colour. Rays that do not run out of interactions are unaffected.");
    // Cheaper foliage in secondary (indirect) rays. Both default off.
    RTX_OPTION_ARGS("rtx.foliageRays", int, cullNonOpaqueFromBounce, -1,
               "Indirect rays at this bounce and later skip non-opaque geometry instead of alpha testing it. -1: off. "
               "0: every indirect ray. 1: from the second indirect bounce on.\n"
               "Alpha-tested geometry with an opacity micromap still occludes through its opaque micro-triangles, "
               "without the cost of repeated alpha tests. Alpha-tested geometry without a micromap, and blended or "
               "translucent geometry such as glass and water, is not hit by these rays at all, which brightens indirect "
               "light under foliage. rtx.foliageRays.fastRayMode chooses how strict the culling is. Applies to the "
               "SHARC update and query passes and the other indirect passes alike.",
               args.minValue = -1, args.maxValue = 15);
    RTX_OPTION("rtx.foliageRays", bool, cullNonOpaqueOnDiffuseRays, false,
               "Applies the culling of rtx.foliageRays.cullNonOpaqueFromBounce to every indirect ray that leaves a "
               "diffuse lobe of an opaque surface (diffuse reflection or transmission), at any bounce, including the "
               "first indirect ray from the primary surface. Specular, glossy and refraction rays keep exact alpha "
               "testing.");
    RTX_OPTION_ARGS("rtx.foliageRays", int, fastRayMode, 1,
               "How the rays selected by rtx.foliageRays.cullNonOpaqueFromBounce and "
               "rtx.foliageRays.cullNonOpaqueOnDiffuseRays treat non-opaque geometry.\n"
               "0 = CullNonOpaque: skips every non-opaque surface except opaque micromap micro-triangles. Fastest, but "
               "cutouts without a micromap, partly covered texels, and blended and translucent surfaces stop occluding, "
               "so indirect light gets brighter.\n"
               "1 = Omm2State: drops the micro-triangles the micromap bake found less than 50% covered and alpha tests "
               "the rest as usual. Cutouts without a micromap, and blended and translucent surfaces, behave as without "
               "the option. Needs opacity micromaps. Only the SHARC update and query passes and the TraceRay indirect "
               "pass support it; other passes stay exact.",
               args.minValue = 0, args.maxValue = 1);
    static bool foliageRaysOmm2StateActive() {
      return fastRayMode() == 1 && (cullNonOpaqueFromBounce() >= 0 || cullNonOpaqueOnDiffuseRays());
    }
    RTX_OPTION("rtx", bool, enableSeparateUnorderedApproximations, true,
               "Use a separate loop during resolving for surfaces which can have lighting evaluated in an approximate unordered way on each path segment (such as particles).\n"
               "This improves performance typically in how particles or decals are rendered and should usually always be enabled.\n"
               "Do note however the unordered nature of this resolving method may result in visual artifacts with large numbers of stacked particles due to difficulty in determining the intended order.\n"
               "Additionally, unordered approximations will only be done on the first indirect ray bounce (as particles matter less in higher bounces), and only if enabled by its corresponding setting.");
    RTX_OPTION("rtx", bool, trackParticleObjects, true, "Track last frame's corresponding particle object.");
    RTX_OPTION_ENV("rtx", bool, enableDirectTranslucentShadows, false, "RTX_ENABLE_DIRECT_TRANSLUCENT_SHADOWS", "Calculate coloured shadows for translucent materials (i.e. glass, water) in direct lighting. In engineering terms: include OBJECT_MASK_TRANSLUCENT into primary visibility rays.");
    RTX_OPTION_ENV("rtx", bool, enableDirectAlphaBlendShadows, true, "RTX_ENABLE_DIRECT_ALPHABLEND_SHADOWS", "Calculate shadows for semi-transparent materials (alpha blended) in direct lighting. In engineering terms: include OBJECT_MASK_ALPHA_BLEND into primary visibility rays.");
    RTX_OPTION_ENV("rtx", bool, enableIndirectTranslucentShadows, false, "RTX_ENABLE_INDIRECT_TRANSLUCENT_SHADOWS", "Calculate coloured shadows for translucent materials (i.e. glass, water) in indirect lighting (i.e. reflections and GI). In engineering terms: include OBJECT_MASK_TRANSLUCENT into secondary visibility rays.");
    RTX_OPTION_ENV("rtx", bool, enableIndirectAlphaBlendShadows, true, "RTX_ENABLE_INDIRECT_ALPHABLEND_SHADOWS", "Calculate shadows for semi-transparent (alpha blended) objects in indirect lighting (i.e. reflections and GI). In engineering terms: include OBJECT_MASK_ALPHA_BLEND into secondary visibility rays.");

    public: static void resolveTransparencyThresholdOnChange(DxvkDevice* device);
    RTX_OPTION_ARGS("rtx", float, resolveTransparencyThreshold, 1.0f / 255.0f, "A threshold for which any opacity value below is considered totally transparent and may be safely skipped without as significant of a performance cost.",
               args.minValue = 0.0f, args.maxValue = 1.0f, args.onChangeCallback = &resolveTransparencyThresholdOnChange);
    RTX_OPTION_ARGS("rtx", float, resolveOpaquenessThreshold, 254.0f / 255.0f, "A threshold for which any opacity value above is considered totally opaque.",
               args.minValue = 0.0f, args.maxValue = 1.0f);

    // PSR Options
    RTX_OPTION("rtx", bool, enablePSRR, true,
               "A flag to enable or disable reflection PSR (Primary Surface Replacement).\n"
               "When enabled this feature allows higher quality mirror-like reflections in special cases by replacing the G-Buffer's surface with the reflected surface.\n"
               "Should usually be enabled for the sake of quality as almost all applications will utilize it in the form of glass or mirrors.");
    RTX_OPTION("rtx", bool, enablePSTR, true,
               "A flag to enable or disable transmission PSR (Primary Surface Replacement).\n"
               "When enabled this feature allows higher quality glass-like refraction in special cases by replacing the G-Buffer's surface with the refracted surface.\n"
               "Should usually be enabled for the sake of quality as almost all applications will utilize it in the form of glass.");
    RTX_OPTION_ARGS("rtx", uint8_t, psrrMaxBounces, 10,
               "The maximum number of Reflection PSR bounces to traverse. Must be 15 or less due to payload encoding.\n"
               "Should be set higher when many mirror-like reflection bounces may be needed, though more bounces may come at a higher performance cost.",
               args.minValue = static_cast<uint8_t>(1), args.maxValue = static_cast<uint8_t>(254));
    RTX_OPTION_ARGS("rtx", uint8_t, pstrMaxBounces, 10,
               "The maximum number of Transmission PSR bounces to traverse. Must be 15 or less due to payload encoding.\n"
               "Should be set higher when refraction through many layers of glass may be needed, though more bounces may come at a higher performance cost.",
               args.minValue = static_cast<uint8_t>(1), args.maxValue = static_cast<uint8_t>(254));
    RTX_OPTION_ARGS("rtx", float, psrMaxDistanceMeters, 0.0f,
               "Primary hits farther than this from the camera, in metres (see rtx.sceneScale), skip reflection and "
               "transmission PSR. The surface, such as distant water or glass, is then lit by the regular direct and "
               "indirect passes instead of two extra G-buffer passes. Saves GPU time when large distant water surfaces "
               "are in view, at the cost of slightly noisier far reflections. 0 = off.",
               args.minValue = 0.0f, args.maxValue = 100000.0f);
    RTX_OPTION_ARGS("rtx", float, psrFadeStartMeters, 0.0f,
               "Softens the border of rtx.psrMaxDistanceMeters. Between this distance and that one, in metres, fewer and fewer "
               "pixels get reflection and transmission PSR, chosen anew each frame, so that no line shows on water or glass "
               "where it ends. 0 = a hard border. No effect while rtx.psrMaxDistanceMeters is 0.",
               args.minValue = 0.0f, args.maxValue = 100000.0f);
    RTX_OPTION("rtx", bool, enablePSTROutgoingSplitApproximation, true,
               "Enable transmission PSR on outgoing transmission events such as leaving translucent materials (rather than respecting no-split path PSR rule).\n"
               "Typically this results in better looking glass when enabled (at the cost of accuracy due to ignoring non-TIR inter-reflections within the glass itself).");
    RTX_OPTION("rtx", bool, enablePSTRSecondaryIncidentSplitApproximation, true,
               "Enable transmission PSR on secondary incident transmission events such as entering a translucent material on an already-transmitted path (rather than respecting no-split path PSR rule).\n"
               "Typically this results in better looking glass when enabled (at the cost accuracy due to ignoring reflections off of glass seen through glass for example).");
    
    // Note: In a more technical sense, any PSR reflection or transmission from a surface with "normal detail" greater than the specified value will generate a 1.0 in the
    // disocclusionThresholdMix mask, indicating that the alternate disocclusion threshold in the denoiser should be used.
    // A value of 0 is a valid setting as it means that any detail at all, no matter how small, will set that mask bit (e.g. any usage of a normal map deviating from from the
    // underlying normal).
    RTX_OPTION("rtx", float, psrrNormalDetailThreshold, 0.0f,
               "A threshold value to indicate that the denoiser's alternate disocclusion threshold should be used when normal map \"detail\" on a reflection PSR surface exceeds a desired amount.\n"
               "Normal detail is defined as 1-dot(tangent_normal, vec3(0, 0, 1)), or in other words it is 0 when no normal mapping is used, and 1 when the normal mapped normal is perpendicular to the underlying normal.\n"
               "This is typically used to reduce flickering artifacts resulting from reflection on surfaces like glass leveraging normal maps as often the denoiser is too aggressive with disocclusion checks frame to frame when DLSS or other camera jittering is in use.");
    RTX_OPTION("rtx", float, pstrNormalDetailThreshold, 0.0f,
               "A threshold value to indicate that the denoiser's alternate disocclusion threshold should be used when normal map \"detail\" on a transmission PSR surface exceeds a desired amount.\n"
               "Normal detail is defined as 1-dot(tangent_normal, vec3(0, 0, 1)), or in other words it is 0 when no normal mapping is used, and 1 when the normal mapped normal is perpendicular to the underlying normal.\n"
               "This is typically used to reduce flickering artifacts resulting from refraction on surfaces like glass leveraging normal maps as often the denoiser is too aggressive with disocclusion checks frame to frame when DLSS or other camera jittering is in use.");

    // Shader Execution Reordering Options
    RTX_OPTION_ENV("rtx", bool, isShaderExecutionReorderingSupported, true, "DXVK_IS_SHADER_EXECUTION_REORDERING_SUPPORTED", "Enables Shader Execution Reordering (SER) if it is supported by the target HW and SW."); 
    // True if `isShaderExecutionReorderingSupported` is true and the computer actually supports it.
    public: static inline bool enableShaderExecutionReordering = true;
    RTX_OPTION("rtx", bool, enableShaderExecutionReorderingInPathtracerGbuffer, false, "(Note: Hard disabled in shader code) Enables Shader Execution Reordering (SER) in GBuffer Raytrace pass if SER is supported.");
    RTX_OPTION("rtx", bool, enableShaderExecutionReorderingInPathtracerIntegrateIndirect, true, "Enables Shader Execution Reordering (SER) in Integrate Indirect pass if SER is supported.");
    RTX_OPTION_ARGS("rtx", int, serSurfaceCoherenceHintBits, 0,
               "Extra Shader Execution Reordering coherence-hint bits for the indirect trace (the SHARC query and the "
               "TraceRay indirect pass): 2 bits of material type plus low bits of the surface and geometry index. May "
               "improve GPU performance on GPUs that support SER. 0 = off, and values below 3 also act as off. Only has "
               "an effect while rtx.enableShaderExecutionReorderingInPathtracerIntegrateIndirect is on.",
               args.minValue = 0, args.maxValue = 14);

    // Path Options
    RTX_OPTION("rtx", bool, enableRussianRoulette, true,
               "A flag to enable or disable Russian Roulette, a rendering technique to give paths a chance of terminating randomly with each bounce based on their importance.\n"
               "This is usually useful to have enabled as it will ensure useless paths are terminated earlier while more important paths are allowed to accumulate more bounces.\n"
               "Furthermore this allows for the renderer to remain unbiased whereas a hard clamp on the number of bounces will introduce bias (though this is also done in Remix for the sake of performance).\n"
               "On the other hand, randomly terminating paths too aggressively may leave threads in GPU warps without work which may hurt thread occupancy when not used with a thread-reordering technique like SER.\n"
               "Additionally, Russian Roulette will always for the most part increase variance and will reduce the average path depth from whatever the current maximum path length is set to.\n"
               "This increase in variance will slightly impact image quality especially on scenes relying heavily on many bounces of indirect lighting, but this is usually worth it for efficiency purposes, as Russian Roulette allows each ray to reduces variance more than it would otherwise.");
    RTX_OPTION_ARGS("rtx", RussianRouletteMode, russianRouletteMode, RussianRouletteMode::ThroughputBased, "Russian Roulette Mode. Throughput Based: paths with higher throughput become longer; Specular Based: specular paths become longer.\n",
                    args.environment = "DXVK_PATH_TRACING_RR_MODE",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx", float, russianRouletteDiffuseContinueProbability, 0.1f, "The probability of continuing a diffuse path when Russian Roulette is being used. Only apply to specular based mode.\n");
    RTX_OPTION("rtx", float, russianRouletteSpecularContinueProbability, 0.98f, "The probability of continuing a specular path when Russian Roulette is being used. Only apply to specular based mode.\n");
    RTX_OPTION("rtx", float, russianRouletteDistanceFactor, 0.1f, "Path segments whose distance proportion are under this threshold are more likely to continue. Only apply to specular based mode.\n");
    RTX_OPTION_ARGS("rtx", float, russianRouletteMaxContinueProbability, 0.9f,
               "The maximum probability of continuing a path when Russian Roulette is being used.\n"
               "This ensures all rays have a small probability of terminating each bounce, mostly to prevent infinite paths in perfectly reflective mirror rooms (though the maximum path bounce count will also ensure this).",
               args.minValue = 0.0f, args.maxValue = 1.0f,
               args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", float, russianRoulette1stBounceMinContinueProbability, 0.6f,
               "The minimum probability of continuing a path when Russian Roulette is being used on the first bounce.\n"
               "This ensures that on the first bounce rays are not terminated too aggressively as it may be useful for some denoisers to have a contribution even if it is a relatively unimportant one rather than a missing indirect sample.",
               args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx", float, russianRoulette1stBounceMaxContinueProbability, 1.0f,
               "The maximum probability of continuing a path when Russian Roulette is being used on the first bounce.\n"
               "This is similar to the usual max continuation probability for Russian Roulette, but specifically only for the first bounce.");
    public: static void pathMinBouncesOnChange(DxvkDevice* device);
    RTX_OPTION_ARGS("rtx", uint8_t, pathMinBounces, 1,
                   "The minimum number of indirect bounces the path must complete before Russian Roulette can be used. Must be < 16.\n"
                   "This value is recommended to stay fairly low (1 for example) as forcing longer paths when they carry little contribution quickly becomes detrimental to performance.",
                   args.environment = "DXVK_PATH_TRACING_MIN_BOUNCES",
                   args.minValue = static_cast<uint8_t>(0), args.maxValue = static_cast<uint8_t>(15),
                   args.onChangeCallback = &pathMinBouncesOnChange,
                   args.flags = RtxOptionFlags::UserSetting);
    public: static void pathMaxBouncesOnChange(DxvkDevice* device);
    RTX_OPTION_ARGS("rtx", uint8_t, pathMaxBounces, 4,
                   "The maximum number of indirect bounces the path will be allowed to complete. Must be < 16.\n"
                   "Higher values result in better indirect lighting quality due to biasing the signal less, lower values result in better performance.\n"
                   "Very high values are not recommended however as while long paths may be technically needed for unbiased rendering, in practice the contributions from higher bounces have diminishing returns.",
                   args.environment = "DXVK_PATH_TRACING_MAX_BOUNCES",
                   args.minValue = static_cast<uint8_t>(0), args.maxValue = static_cast<uint8_t>(15),
                   args.onChangeCallback = &pathMaxBouncesOnChange,
                   args.flags = RtxOptionFlags::UserSetting);
    // Note: Use caution when adjusting any zero thresholds as values too high may cause entire lobes of contribution to be missing in material edge cases. For example
    // with translucency, a zero threshold on the specular lobe of 0.05 removes the entire contribution when viewing straight on for any glass with an IoR below 1.58 or so
    // which can be paticularly noticable in some scenes. To bias sampling more in the favor of one lobe the min probability should be used instead, but be aware this will
    // end up wasting more samples in some cases versus pure importance sampling (but may help denoising if it cannot deal with super sparse signals).
    RTX_OPTION("rtx", float, opaqueDiffuseLobeSamplingProbabilityZeroThreshold, 0.01f, "The share of the summed opaque lobe weights at or below which the diffuse lobe is never sampled.");
    RTX_OPTION_ARGS("rtx", float, minOpaqueDiffuseLobeSamplingProbability, 0.25f, "The minimum allowed non-zero value for opaque diffuse probability weights.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx", float, opaqueSpecularLobeSamplingProbabilityZeroThreshold, 0.01f, "The share of the summed opaque lobe weights at or below which the specular lobe is never sampled.");
    RTX_OPTION_ARGS("rtx", float, minOpaqueSpecularLobeSamplingProbability, 0.25f, "The minimum allowed non-zero value for opaque specular probability weights.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx", float, opaqueOpacityTransmissionLobeSamplingProbabilityZeroThreshold, 0.01f, "The share of the summed opaque lobe weights at or below which the opacity transmission lobe is never sampled.");
    RTX_OPTION("rtx", float, minOpaqueOpacityTransmissionLobeSamplingProbability, 0.25f, "The minimum allowed non-zero value for opaque opacity probability weights.");
    RTX_OPTION("rtx", float, opaqueDiffuseTransmissionLobeSamplingProbabilityZeroThreshold, 0.01f, "The share of the summed opaque lobe weights at or below which the thin opaque diffuse transmission lobe is never sampled.");
    RTX_OPTION("rtx", float, minOpaqueDiffuseTransmissionLobeSamplingProbability, 0.25f, "The minimum allowed non-zero value for thin opaque diffuse transmission probability weights.");
    // Note: 0.01 chosen as mentioned before to avoid cutting off reflection lobe on most common types of glass when looking straight on (a base reflectivity
    // of 0.01 corresponds to an IoR of 1.22 or so). Avoid changing this default without good reason to prevent glass from losing its reflection contribution.
    RTX_OPTION("rtx", float, translucentSpecularLobeSamplingProbabilityZeroThreshold, 0.01f, "The threshold for which to zero translucent specular probability weight values.");
    RTX_OPTION("rtx", float, minTranslucentSpecularLobeSamplingProbability, 0.3f, "The minimum allowed non-zero value for translucent specular probability weights.");
    RTX_OPTION("rtx", float, translucentTransmissionLobeSamplingProbabilityZeroThreshold, 0.01f, "The threshold for which to zero translucent transmission probability weight values.");
    RTX_OPTION("rtx", float, minTranslucentTransmissionLobeSamplingProbability, 0.25f, "The minimum allowed non-zero value for translucent transmission probability weights.");

    RTX_OPTION("rtx", float, indirectRaySpreadAngleFactor, 0.05f,
               "A tuning factor applied to the spread angle calculated from the sampled lobe solid angle PDF. Should be 0-1.\n"
               "This scaled spread angle is used to widen a ray's cone angle after indirect lighting BRDF samples to essentially prefilter the effects of the BRDF lobe's spread which potentially may reduce noise from indirect rays (e.g. reflections).\n"
               "Prefiltering will overblur detail however compared to the ground truth of casting multiple samples especially given this calculated spread angle is a basic approximation and ray cones to begin with are a simple approximation for ray pixel footprint.\n"
               "As such rather than using the spread angle fully this spread angle factor allows it to be scaled down to something more narrow so that overblurring can be minimized. Similarly, setting this factor to 0 disables this cone angle widening feature.");
    RTX_OPTION("rtx", bool, rngSeedWithFrameIndex, true,
               "Indicates that pseudo-random number generator should be seeded with the frame number of the application every frame, otherwise seed with 0.\n"
               "This should generally always be enabled as without the frame index each frame will typically be identical in the random values that are produced which will result in incorrect rendering. Only meant as a debugging tool.");
    // declare onAdvanceTimeChanged
    static void onAdvanceTimeChanged(DxvkDevice* device);
    RTX_OPTION_ARGS("rtx", bool, advanceTime, true,
                    "A flag to enable or disable advancing time used by Remix subsystems (particle effects, animations, etc.).\n",
                    args.environment = "RTX_ADVANCE_TIME",
                    args.onChangeCallback = &RtxOptions::onAdvanceTimeChanged);
    RTX_OPTION_ARGS("rtx", bool, enableFirstBounceLobeProbabilityDithering, true,
               "A flag to enable or disable screen-space probability dithering on the first indirect lobe sampled.\n"
               "Generally sampling a diffuse, specular or other lobe relies on a random number generated against the probability of sampling each lobe, effectively focusing more rays/paths on lobes which matter more.\n"
               "This can cause issues however with denoisers which do not handle sparse stochastic signals (like those from path tracing) well as they may be expecting a more \"complete\" signal like those used in simpler branching ray tracing setups.\n"
               "To help solve this issue this option uses a temporal screenspace dithering based on the probability rather than a purely random choice to determine which lobe to sample from on the first indirect bounce.\n"
               "This as a result helps ensure there will always be a diffuse or specular sample within the dithering pattern's area and should help the denoising resolve a more stable result.",
               args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", bool, enableUnorderedResolveInIndirectRays, true,
               "A flag to enable or disable unordered resolve approximations in indirect rays.\n"
               "This allows for the presence of unordered approximations in resolving to be overridden in indirect rays and as such requires separate unordered approximations to be enabled to have any effect.\n"
               "This option should be enabled if objects which can be resolvered in an unordered way in indirect rays are expected for higher quality in reflections, but may come at a performance cost.\n"
               "Note that even with this option enabled, unordered resolve approximations are only done on the first indirect bounce for the sake of performance overall.",
               args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx", bool, enableProbabilisticUnorderedResolveInIndirectRays, true,
               "A flag to enable or disable probabilistic unordered resolve approximations in indirect rays.\n"
               "This flag speeds up the unordered resolve for indirect rays by probabilistically deciding when to perform unordered resolve or not.  Must have both unordered resolve and unordered resolve in indirect rays enabled for this to take effect.\n"
               "This option should be enabled by default as it can significantly improve performance on some hardware.  In rare cases it may come at the cost of some quality for particles and decals in reflections.\n"
               "Note that even with this option enabled, unordered resolve approximations are only done on the first indirect bounce for the sake of performance overall.");
    RTX_OPTION_ARGS("rtx", bool, enableUnorderedEmissiveParticlesInIndirectRays, false,
                   "A flag to enable or disable unordered resolve emissive particles specifically in indirect rays.\n"
                   "Should be enabled in higher quality rendering modes as emissive particles are fairly important in reflections, but may be disabled to skip such interactions which can improve performance on lower end hardware.\n"
                   "Note that rtx.enableUnorderedResolveInIndirectRays must first be enabled for this option to take any effect (as it will control if unordered resolve is used to begin with in indirect rays).",
                   args.environment = "DXVK_EMISSIVE_INDIRECT_PARTICLES",
                   args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", bool, enableTransmissionApproximationInIndirectRays, false,
               "A flag to enable transmission approximations in indirect rays.\n"
               "Translucent objects hit by indirect rays will not alter ray direction, just change the ray throughput.",
               args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx", bool, enableDecalMaterialBlending, true,
               "A flag to enable or disable material blending on decals.\n"
               "This should generally always be enabled when decals are in use as this allows decals to be blended down on to the surface they sit slightly above which results in more convincing decals rendering.");

    RTX_OPTION("rtx", bool, enableBillboardOrientationCorrection, true, "");
    RTX_OPTION("rtx", bool, useIntersectionBillboardsOnPrimaryRays, false, "");
    RTX_OPTION("rtx", float, translucentDecalAlbedoFactor, 10.0f,
               "A global scale factor applied to the albedo of decals that are applied to a translucent base material, to make the decals more visible.\n"
               "This is generally needed as albedo values for decals may be fairly low when dealing with opaque surfaces, but the translucent diffuse layer requires a fairly high albedo value to result in an expected look.\n"
               "The need for this option could be avoided by simply authoring decals applied to translucent materials with a higher albedo to begin with, but sometimes applications may share decals between different material types.");

    RTX_OPTION("rtx", float, worldSpaceUiBackgroundOffset, -0.01f, "Distance along normal to offset objects rendered as worldspace UI, specifically for the background of screens.");

    struct ShadowTerminator {
      RTX_OPTION("rtx.shadowTerminator", bool, soften, true,
                 "Fix the harsh transition on a shadow terminator by gradually smoothing, when the geometry normal is inconsistent with shading normal."
                 "Note that it doesn't modify the shadow ray, and only applies a falloff when calculating a direct illumination.");

      RTX_OPTION("rtx.shadowTerminator", bool, enableOffset, true,
                 "Offset the shadow ray origin along the triangle vertex normals to avoid self-intersection. "
                 "Helps to remove the triangular shadow artifacts on a terminator region. "
                 "Note that it may introduce a noticeable light leaking if the geometry is low-poly.");
      RTX_OPTION("rtx.shadowTerminator", float, maxArea, 0.05f, "If a polygon area is larger than this value (in square meters), then a shadow terminator offset will not be applied.");
      RTX_OPTION("rtx.shadowTerminator", float, maxLength, 0.02f, "Clamp shadow terminator length by this value (in meters).");
    };

    // Light Selection/Sampling Options
    RTX_OPTION_ARGS("rtx", uint16_t, risLightSampleCount, 7,
               "The number of lights randomly selected from the global pool to consider when selecting a light with RIS.\n"
               "Higher values generally increases the quality of RIS light sampling, but also has diminishing returns and higher performance cost past a point.\n"
               "Note that RIS is only used when RTXDI is disabled for direct lighting, or for light sampling in indirect rays, so the impact of this effect will vary.",
               args.minValue = static_cast<uint16_t>(1), args.maxValue = std::numeric_limits<uint16_t>::max());

    // Subsurface Scattering
    struct SubsurfaceScattering {
      friend class RtxOptions;
      friend class ImGUI;

      RTX_OPTION("rtx.subsurface", bool, enableThinOpaque, true, "Enable thin opaque material. The materials withthin opaque properties will fallback to normal opaque material.");
      RTX_OPTION("rtx.subsurface", bool, enableTextureMaps, true, "Enable texture maps such as thickness map or scattering albedo map. The corresponding subsurface properties will fallback to per-material constants if this is disabled.");
      RTX_OPTION("rtx.subsurface", float, surfaceThicknessScale, 1.0f, "Scalar of the subsurface thickness.");
      RTX_OPTION("rtx.subsurface", bool, enableDiffusionProfile, true, "Enable subsurface material. Solve subsurface rendering equation with (burley/SOTO) diffusion profile.");
      RTX_OPTION("rtx.subsurface", float, diffusionProfileScale, 1.0f, "Scalar of the diffusion profile scale.");
      RTX_OPTION("rtx.subsurface", bool, enableTransmission, true, "Enable subsurface transmission. Implement single scattering transmission for thin or curved SSS surface.");
      RTX_OPTION("rtx.subsurface", bool, enableTransmissionSingleScattering, true, "Enable single scattering for subsurface transmission. If this option is disabled, then the refracted ray will not be scattered again inside of the volume.");
      RTX_OPTION("rtx.subsurface", bool, enableTransmissionDiffusionProfileCorrection, false,
        "Enable diffusion profile correction when enabling SSS Transmission.\n"
        "Both burley's diffusion profile and SSS Transmission includes the single scattering energy.\n"
        "The correction removes the single scattering part from diffusion profile to avoid double counting the single scattering energy.");
      RTX_OPTION("rtx.subsurface", bool, enableHeuristicSingleScatteringTransmission, true,
        "Heuristically checks the mean free path (MFP) of SSS materials to determine whether "
        "single scattering transmission should be enabled. Extremely large MFP values usually "
        "indicate thick volumes dominated by high-order scattering, which is already approximated "
        "by the diffusion profile and captures most of the SSS energy. In these cases, the single "
        "scattering contribution can be safely ignored.");
      RTX_OPTION("rtx.subsurface", uint8_t, transmissionBsdfSampleCount, 1, "The sample count for transmission BSDF.(1spp as default)");
      RTX_OPTION("rtx.subsurface", uint8_t, transmissionSingleScatteringSampleCount, 1, "The sample count for every single scattering on BSDF transmission (refracted) ray.(1spp as default)");
      RTX_OPTION("rtx.subsurface", Vector2i, diffusionProfileDebugPixelPosition, Vector2i(INT32_MAX, INT32_MAX), "Pixel position where we show debugging sampling positions for diffusion profile. Requires set debug view to 'SSS Diffusion Profile Sampling'.");
      RTX_OPTION("rtx.subsurface", bool, transmittanceFollowsAlbedo, true,
        "Diffusion profile subsurface scattering: when a material's subsurface transmittance texture is its albedo "
        "texture, reads it the same way as the albedo. It skips the software gamma decode on sRGB textures (see "
        "rtx.linearizeSrgbTextures) and applies the material's albedo tint (remixapi_MaterialInfoOpaqueAlbedoTintEXT). "
        "Without this, such textures are decoded twice and a host's tint, such as a skin tone, is lost. "
        "Thin-walled transmission of the energy-conserving BSDF reads a thin-opaque material's single-scattering "
        "albedo texture the same way when it is the albedo texture.");
    };

    // Alpha Test/Blend Options
    // A change re-translates every draw for a frame, so preserved, retained and transient instances re-derive RtInstance::hiddenByAlphaToggles.
    RTX_OPTION_ARGS("rtx", bool, enableAlphaBlend, true, "Enable rendering alpha blended geometry, used for partial opacity and other blending effects on various surfaces in many games.",
                    args.flags = RtxOptionFlags::InvalidatesDrawcallTranslation);
    RTX_OPTION_ARGS("rtx", bool, enableAlphaTest, true, "Enable rendering alpha tested geometry, used for cutout style opacity in some games.",
                    args.flags = RtxOptionFlags::InvalidatesDrawcallTranslation);
    RTX_OPTION("rtx", bool, enableCulling, true, "Enable front/backface culling for opaque objects. Objects with alpha blend are not culled unless rtx.enableCullingOfBlendedObjects is on.");
    RTX_OPTION("rtx", bool, enableCullingOfBlendedObjects, false,
               "Hides the back faces of alpha blended objects from the camera when the game draws them one-sided, as triangle culling does for solid objects.\n"
               "Turn it on when stains, posters or other see-through layers show from behind in places where the original game hides them.\n"
               "Needs triangle culling. Objects that the game draws two-sided keep both sides.");
    RTX_OPTION("rtx", bool, enableCullingInSecondaryRays, false, "Enable front/backface culling for opaque objects. Objects with alpha blend or alpha test are not culled.  Only applies in secondary rays, defaults to off.  Generally helps with light bleeding from objects that aren't watertight.");
    RTX_OPTION("rtx", bool, enableEmissiveBlendModeTranslation, true, "Treat incoming semi/additive D3D blend modes as emissive.");
    RTX_OPTION("rtx", bool, enableEmissiveBlendEmissiveOverride, true, "Override typical material emissive information on draw calls with any emissive blending modes to emulate their original look more accurately.");
    RTX_OPTION_ARGS("rtx", float, emissiveBlendOverrideEmissiveIntensity, 0.2f, "The emissive intensity to use when the emissive blend override is enabled. Adjust this if particles for example look overly bright globally.",
               args.minValue = 0.0f, args.maxValue = FLOAT16_MAX);
    RTX_OPTION("rtx", bool, emissiveBlendOverrideScaleByMaterial, false,
               "Multiplies the emissive blend override intensity by the material's own emissive intensity, for "
               "materials that enable emission. Lets an API host give each additive effect its own brightness, which "
               "the override otherwise replaces with one global value. Materials without emission are unchanged.");
    RTX_OPTION_ARGS("rtx", float, particleSoftnessFactor, 0.05f, "Multiplier for the view distance that is used to calculate the particle blending range.",
               args.minValue = 0.0f, args.maxValue = 1.0f);
    RTX_OPTION("rtx", float, forceCutoutAlpha, 0.5f,
               "When an object is added to the cutout textures list it will have a cutout alpha mode forced on it, using this value for the alpha test.\n"
               "This is meant to improve the look of some legacy mode materials using low-resolution textures and alpha blending instead of alpha cutout as this can cause blurry halos around edges due to the difficulty of handling this sort of blending in Remix.\n"
               "Such objects are generally better handled with actual replacement assets using fully opaque geometry replacements or alpha cutout with higher resolution textures, so this should only be relied on until proper replacements can be authored.");
    RTX_OPTION("rtx", float, wboitEnergyLossCompensation, 4.f, "Multiplier for the coverage term in the weighted blended OIT imlementation - allows for some configuration to recover energy loss from the technique.  This is non physical, be careful overtuning ");
    RTX_OPTION("rtx", float, wboitDepthWeightTuning, 2.f, "Allows for tuning the weighted blended OIT depth weight - which can be used to fine tune blending for various circumstances.  This control has a side effect, larger numbers here can adversely affect brightness of emissive blended materials.");
    RTX_OPTION("rtx", bool, wboitEnabled, true, "Enables the new rendering mode for handling alpha blended objects.  Changing this will trigger a shader recompile.  The new mode improves rendering accuracy, especially in cases where there are many layers of transparent things being rendered.");
    RTX_OPTION("rtx", bool, wboitAdditiveBlending, false,
      "Blends additive effects, such as fire, sparks, light shafts and rain streaks, by adding their light and leaving what "
      "is behind them as it is. Without it such an effect also covers what is behind it by its brightness times its "
      "opacity, so a faint effect in front of a bright background darkens it. Turn it on when rain, dust or glows look "
      "dark against the sky. Effects that overlap add up, so dense fire can get brighter. Only applies while "
      "rtx.wboitEnabled is on.");
    RTX_OPTION_ARGS("rtx", float, wboitAdditiveBackgroundLevel, 0.0f,
      "With rtx.wboitAdditiveBlending: how bright the picture behind an additive effect usually is on screen (gamma "
      "encoded, 1 = white). A game adds such effects to its finished, gamma encoded picture, where a faint effect "
      "brightens a bright sky far more than the same amount of light does. With a level above 0 the effect also "
      "brightens what is behind it by the share the game would at that level, so rain, sparks and fire stay visible by "
      "day, while a dark background stays dark. Lower levels make the effects stronger. 0.5 suits a scene with auto "
      "exposure. Only the camera's own picture changes, not shadows or bounced light. 0 = off.",
      args.minValue = 0.0f, args.maxValue = 1.0f);
    RTX_OPTION("rtx.unorderedResolve", bool, skipTransparentHits, false,
               "Makes particles and other alpha-blended effects cheaper to ray trace. Each place a ray crosses a particle first checks how see-through the particle is there, "
               "and skips the lighting and fog work for spots that add nothing to the image, such as the empty corners and soft edges of smoke sprites.\n"
               "With the threshold at 0 only fully see-through spots are skipped and the image does not change. Particles that glow regardless of their opacity are always fully evaluated.");
    RTX_OPTION_ARGS("rtx.unorderedResolve", float, skipOpacityThreshold, 0.0f,
               "With rtx.unorderedResolve.skipTransparentHits on, particle spots whose opacity (texture alpha times vertex alpha times the soft-particle fade) is at or below this value are skipped as well. "
               "0 skips only fully see-through spots (no image change). Small values such as 0.004 (1/255) skip more work in thick smoke, but many very faint overlapping layers can then lose a little density.",
               args.minValue = 0.0f, args.maxValue = 0.05f);
    RTX_OPTION_ARGS("rtx.unorderedResolve", int, psrMaxSteps, 128,
               "The most particle and decal hits a reflection or refraction ray off a mirror, glass or water (PSR) walks. "
               "128 is the camera rays' own limit, which PSR rays shared before this option. A ray through thick smoke can cross well over a hundred smoke cards, "
               "and each costs a material and lighting evaluation, so a lower limit such as 32 (what indirect rays use) keeps reflected smoke cheap; "
               "beyond about 32 overlapping cards the smoke is nearly opaque anyway, and the cards past the limit are left out. Takes effect immediately.",
               args.minValue = 1, args.maxValue = 128);

    // Ray Portal Options
    // Note: Not a set as the ordering of the hashes is important. Keep this list small to avoid expensive O(n) searching (should only have 2 or 4 elements usually).
    // Also must always be a multiple of 2 for proper functionality as each pair of hashes defines a portal connection.
    public: static void rayPortalModelTextureHashesOnChange(DxvkDevice* device);
    RTX_OPTION_ARGS("rtx", std::vector<XXH64_hash_t>, rayPortalModelTextureHashes, {},
                    "Texture hashes identifying ray portals.\n"
                    "Entries are interpreted as pairs of hashes; the list length must be even and will be clamped to the internal max portal count.",
                    args.onChangeCallback = &rayPortalModelTextureHashesOnChange);
    // Todo: Add option for if a model to world transform matrix should be used or if PCA should be used instead to attempt to guess what the matrix should be (for games with
    // pretransformed Ray Portal vertices).
    // Note: Axes used for orienting the portal when PCA is used.
    RTX_OPTION("rtx", Vector3, rayPortalModelNormalAxis, Vector3(0.0f, 0.0f, 1.0f), "The axis in object space to map the ray portal geometry's normal axis to. Currently unused (as PCA is not implemented).");
    RTX_OPTION("rtx", Vector3, rayPortalModelWidthAxis, Vector3(1.0f, 0.0f, 0.0f), "The axis in object space to map the ray portal geometry's width axis to. Currently unused (as PCA is not implemented).");
    RTX_OPTION("rtx", Vector3, rayPortalModelHeightAxis, Vector3(0.0f, 1.0f, 0.0f), "The axis in object space to map the ray portal geometry's height axis to. Currently unused (as PCA is not implemented).");
    public: static void rayPortalSamplingWeightMinDistanceOnChange(DxvkDevice* device);
    RTX_OPTION_ARGS("rtx", float, rayPortalSamplingWeightMinDistance, 10.0f,
               "The minimum distance from a portal which the interpolation of the probability of light sampling through portals will begin (and is at its maximum value).\n"
               "Currently unimplemented, kept here for future use.",
               args.minValue = 0.0f, args.onChangeCallback = &rayPortalSamplingWeightMinDistanceOnChange);
    public: static void rayPortalSamplingWeightMaxDistanceOnChange(DxvkDevice* device);
    RTX_OPTION_ARGS("rtx", float, rayPortalSamplingWeightMaxDistance, 1000.0f,
               "The maximum distance from a portal which the interpolation of the probability of light sampling through portals will end (and is at its minimum value such that no portal light sampling will happen beyond this point).\n"
               "Currently unimplemented, kept here for future use.",
               args.minValue = 0.0f, args.onChangeCallback = &rayPortalSamplingWeightMaxDistanceOnChange);
    RTX_OPTION("rtx", bool, rayPortalCameraHistoryCorrection, false,
               "A flag to control if history correction on ray portal camera teleportation events is enabled or disabled.\n"
               "This allows for the previous camera matrix to be set to a virtual matrix to correct the large discontunity in position and view direction which happens when a camera teleports from moving through a ray portal (in games like Portal).\n"
               "As such this option should always be enabled in games utilizing ray portals the camera can pass through as it should fix artifacts from incorrectly calculated motion vectors or other deltas that rely on the current and previous camera matrix.");
    RTX_OPTION("rtx", bool, rayPortalCameraInBetweenPortalsCorrection, false,
               "A flag to contol correction when the camera is \"in-between\" a pair of ray portals.\n"
               "This is mostly relevant in applications which allow the camera to move through a ray portal (games like Portal) as often the ray portals are placed slightly off of a surface, allowing the camera to sometimes end up in this tiny gap for a frame.\n"
               "To correct this artifact (as it can mess up denoising and other temporal surface consistency checks due to the sudden frame of geometry in front of the camera) this option pushes the camera slightly backwards if this occurs when entering a ray portal.\n"
               "Similar to ray portal camera history correction this option should always be enabled in games utilizing ray portals the camera can pass through.");
    RTX_OPTION("rtx", float, rayPortalCameraInBetweenPortalsCorrectionThreshold, 0.1f,
               "The threshold to use for camera \"in-between\" ray portal detection in meters.\n"
               "When the camera is less than this distance behind the surface of a ray portal it will be pushed backwards to stay behind the ray portal.\n"
               "This value should stay small but be large enough to cover the gap between ray portals and the geometry behind them (if such a gap exists in the underlying application).\n"
               "Additionally, this setting must be set at startup and changing it will not take effect at runtime.");

    RTX_OPTION_ARGS("rtx", bool, useWhiteMaterialMode, false, "Override all objects' materials by white material",
                    args.environment = "RTX_USE_WHITE_MATERIAL_MODE");
    RTX_OPTION("rtx", bool, linearizeSrgbTextures, true,
               "Detects opaque albedo and emissive textures that use an sRGB format and skips the path tracer's "
               "software gamma conversion for them, because the texture hardware already converts them on read. This "
               "avoids converting twice, which darkens such textures. Constants and non-sRGB textures still get the "
               "software conversion.\n"
               "Turn it off to always apply the software conversion, whatever the texture format.");
    RTX_OPTION("rtx", bool, enableSpecularMetal, true,
               "For materials that describe a specular/gloss roughness map with a non-zero metal strength (API materials "
               "through remixapi_MaterialInfoOpaqueSpecGlossEXT, and USD materials through "
               "inputs:specular_metal_strength), derives a per-pixel metalness from the map's red (specular) channel. "
               "Turn it off to keep such materials dielectric, using only the constant metalness. Roughness is "
               "unaffected.");
    RTX_OPTION("rtx", float, nativeMipBias, 0.0f,
               "Specifies a mipmapping level bias to add to all material texture filtering. Stacks with the upscaling mip bias.\n"
               "Mipmaps are determined based on how far away a texture is, using this can bias the desired level in a lower quality direction (positive bias), or a higher quality direction with potentially more aliasing (negative bias).\n"
               "Note that mipmaps are also important for good spatial caching of textures, so too far negative of a mip bias may start to significantly affect performance, therefore changing this value is not recommended");
    RTX_OPTION("rtx", float, upscalingMipBias, 0.0f,
               "Specifies a mipmapping level bias to add to all material texture filtering when upscaling (such as DLSS) is used.\n"
               "Mipmaps are determined based on how far away a texture is, using this can bias the desired level in a lower quality direction (positive bias), or a higher quality direction with potentially more aliasing (negative bias).\n"
               "Note that mipmaps are also important for good spatial caching of textures, so too far negative of a mip bias may start to significantly affect performance, therefore changing this value is not recommended");
    RTX_OPTION("rtx", bool, useAnisotropicFiltering, true,
               "A flag to indicate if anisotropic filtering should be used on material textures, otherwise typical trilinear filtering will be used.\n"
               "This should generally be enabled as anisotropic filtering allows for less blurring on textures at grazing angles than typical trilinear filtering with only usually minor performance impact (depending on the max anisotropy samples).");
    RTX_OPTION("rtx", float, maxAnisotropySamples, 8.0f,
               "The maximum number of samples to use when anisotropic filtering is enabled.\n"
               "The actual max anisotropy used will be the minimum between this value and the hardware's maximum. Higher values increase quality but will likely reduce performance.");
    RTX_OPTION_ENV("rtx", bool, enableMultiStageTextureFactorBlending, true, "RTX_ENABLE_MULTI_STAGE_TEXTURE_FACTOR_BLENDING", "Support texture factor blending in stage 1~7. Currently only support 1 additional blending stage, more than 1 additional blending stages will be ignored.");

    // Developer Options
    RTX_OPTION_FLAG_ENV("rtx", bool, enableBreakIntoDebuggerOnPressingB, false, RtxOptionFlags::NoSave, "RTX_BREAK_INTO_DEBUGGER_ON_PRESSING_B",
                    "Enables a break into a debugger at the start of InjectRTX() on a press of key \'B\'.\n"
                    "If debugger is not attached at the time, it will wait until a debugger is attached and break into it then.");
    
    // Crash Hotkey Feature (Development builds only)
    // When enabled via checkbox in the Development tab, pressing the configured hotkey will trigger a deliberate crash.
    // This is useful for testing crash handling, crash dumps, and crash reporting systems.
    // The feature is only available in REMIX_DEVELOPMENT builds and defaults to disabled.
    // The checkbox state is not saved to config files (NoSave), but can be pre-enabled by setting rtx.enableCrashHotkey = True in rtx.conf.
    RTX_OPTION_FLAG_ENV("rtx", bool, enableCrashHotkey, false, RtxOptionFlags::NoSave, "RTX_ENABLE_CRASH_HOTKEY",
                    "Arms the crash hotkey feature. When enabled, pressing the crash hotkey combination (Ctrl+Shift+Alt+K by default) will trigger a deliberate crash.\n"
                    "This option is only available in development builds and is intended for testing crash handling and crash dump generation.\n"
                    "The armed state is indicated by a red warning overlay on screen. This setting is not saved to config files but can be set manually in rtx.conf.");
    inline static const VirtualKeys kDefaultCrashHotkey{ VirtualKey{VK_CONTROL}, VirtualKey{VK_SHIFT}, VirtualKey{VK_MENU}, VirtualKey{'K'} };
    RTX_OPTION_FLAG("rtx", VirtualKeys, crashHotkey, kDefaultCrashHotkey, RtxOptionFlags::NoSave,
                    "The hotkey combination that triggers a deliberate crash when the crash hotkey feature is armed.\n"
                    "Default is Ctrl+Shift+Alt+K. Only takes effect when rtx.enableCrashHotkey is True.\n"
                    "This setting is not saved to config files but can be set manually in rtx.conf.");
    // GPU crash hotkey - same "armed" state as crashHotkey. When armed, this key triggers a GPU crash (dialog + Sentry).
    inline static const VirtualKeys kDefaultGpuCrashHotkey{ VirtualKey{VK_CONTROL}, VirtualKey{VK_SHIFT}, VirtualKey{VK_MENU}, VirtualKey{'G'} };
    RTX_OPTION_FLAG("rtx", VirtualKeys, gpuCrashHotkey, kDefaultGpuCrashHotkey, RtxOptionFlags::NoSave,
                    "The hotkey that triggers a GPU crash when the crash hotkey feature is armed.\n"
                    "Default is Ctrl+Shift+Alt+G.");

    RTX_OPTION_ARGS("rtx", bool, enablePreservePath, true,
                "When true, Remix attempts to identify draw calls whose state has not changed since last frame and re-use the previous\n"
                "frame's translation, rather than retranslating the draw call into raytrace-ready scene data.\n"
                "When false, every submit uses full dynamic geometry and instance processing (drawReplacements / processDrawCallState).\n"
                "Disable for debugging or compatibility when suspecting preserve-path regressions.");
    RTX_OPTION_FLAG("rtx", bool, enableInstanceDebuggingTools, false, RtxOptionFlags::NoSave,
                    "NOTE: This will disable temporal correllation for instances, but allow the use of instance developer debug tools");
    RTX_OPTION("rtx", Vector2i, drawCallRange, Vector2i(0, INT32_MAX), "");
    RTX_OPTION("rtx", Vector3, instanceOverrideWorldOffset, Vector3(0.f, 0.f, 0.f), "");
    RTX_OPTION("rtx", uint, instanceOverrideInstanceIdx, UINT32_MAX, "");
    RTX_OPTION("rtx", uint, instanceOverrideInstanceIdxRange, 15, "");
    RTX_OPTION("rtx", bool, instanceOverrideSelectedInstancePrintMaterialHash, false, "");
    RTX_OPTION("rtx", bool, enablePresentThrottle, false,
               "A flag to enable or disable present throttling, when set to true a sleep for a time specified by the throttle delay will be inserted into the DXVK presentation thread.\n"
               "Useful to manually reduce the framerate if the application is running too fast or to reduce GPU power usage during development to keep temperatures down.\n"
               "Should not be enabled in anything other than development situations.");
    RTX_OPTION("rtx", std::uint32_t, presentThrottleDelay, 16U,
               "A time in milliseconds that the DXVK presentation thread should sleep for. Requires present throttling to be enabled to take effect.\n"
               "Note that the application may sleep for longer than the specified time as is expected with sleep functions in general.");
    RTX_OPTION_ARGS("rtx", bool, recomputeTextureHashOnWrite, false,
                "When true, Remix computes the hash of a texture when the game writes to the resource. Some games manage their own pool of\n"
                "textures and shuffle data around those resources resulting in incorrect textures being displayed. Recomputing the hash\n"
                "when the game writes to the resource can resolve this issue, however this can have unintended side effects when replacing\n"
                "animated game textures.");
    RTX_OPTION("rtx", uint, dumpAllInstancesOnFrame, UINT32_MAX, "If set, and running in a REMIX_DEVELOPMENT build, this will dump all active instances to the log on the specified frame.");
    // Note: Use use areValidationLayersEnabled helper function rather than accessing this option directly as additional logic must be done to determine if validation layers should be used or not.
    RTX_OPTION_FLAG_ENV("rtx", bool, enableValidationLayers, false, RtxOptionFlags::NoSave, "DXVK_ENABLE_VALIDATION_LAYERS",
                        "A flag to enable validation layers in Vulkan. Note that in Debug builds validation layers will always be enabled and this flag will have no effect.\n"
                        "Enabling validation layers is useful for debugging and development to catch common issues in Vulkan, but will reduce overall performance.\n"
                        "Should only be enabled by developers during development and not put into production builds of any project.\n"
                        "Additionally, this setting must be set at startup and changing it will not take effect at runtime.");
    RTX_OPTION_FLAG_ENV("rtx", bool, enableValidationLayerExtendedValidation, false, RtxOptionFlags::NoSave, "DXVK_ENABLE_VALIDATION_LAYER_EXTENDED_VALIDATION",
                        "A flag to enable extended validation to validation layers in Vulkan. Only takes effect if validation layers are enabled already.\n"
                        "This flag enables GPU assisted and synchronization validation along with best practices within the Vulkan validation layers which allow for greater error-checking capability at the cost of significant performance impact.\n"
                        "Much like the rtx.enableValidationLayers option, this option should only be enabled by developers during development and not be put into production builds of any project.\n"
                        "Additionally, this setting must be set at startup and changing it will not take effect at runtime.");
    RTX_OPTION_FLAG_ENV("rtx", bool, logCallstacksOnValidationLayerErrors, true, RtxOptionFlags::NoSave, "DXVK_LOG_CALLSTACKS_ON_VALIDATION_LAYER_ERRORS",
                        "A flag to enable logging of callstacks when validation layer errors occur.\n"
                        "This is useful for debugging and development to help track down the source of validation layer errors more easily.\n"
                        "Requires pdb symbols to be present next to Remix's d3d9 dll and/or in the working directory to resolve symbols.");


    struct Aliasing {
      RTX_OPTION("rtx.aliasing", RtxFramePassStage, beginPass, RtxFramePassStage::FrameBegin, "The first render pass where the aliasing resource is bound in a frame.");
      RTX_OPTION("rtx.aliasing", RtxFramePassStage, endPass, RtxFramePassStage::FrameEnd, "The last render pass where the aliasing resource is bound in a frame.");
      RTX_OPTION("rtx.aliasing", RtxTextureFormatCompatibilityCategory, formatCategory, RtxTextureFormatCompatibilityCategory::InvalidFormatCompatibilityCategory, "Specifies the texture format compatibility category for the aliasing resource.");
      RTX_OPTION("rtx.aliasing", RtxTextureExtentType, extentType, RtxTextureExtentType::DownScaledExtent, "Specifies the resolution type for the aliasing resource. If a 3D texture is used, depth must also be set.");
      RTX_OPTION("rtx.aliasing", uint32_t, width, 1280, "The width of the aliasing resource in pixels.");
      RTX_OPTION("rtx.aliasing", uint32_t, height, 720, "The height of the aliasing resource in pixels.");
      RTX_OPTION("rtx.aliasing", uint32_t, depth, 1, "The depth of the aliasing resource. Required for 3D textures.");
      RTX_OPTION("rtx.aliasing", uint32_t, layer, 1, "The number of layers in the aliasing resource.");
      RTX_OPTION("rtx.aliasing", VkImageType, imageType, VkImageType::VK_IMAGE_TYPE_2D, "The image type of the aliasing resource (e.g., 1D, 2D, or 3D).");
      RTX_OPTION("rtx.aliasing", VkImageViewType, imageViewType, VkImageViewType::VK_IMAGE_VIEW_TYPE_2D, "The image view type of the aliasing resource (e.g., 1D, 2D, 3D, or cube).");
    } aliasing;

    struct OpacityMicromap {
      friend class RtxOptions;
      friend class ImGUI;
      bool isSupported = false;
      RTX_OPTION_ENV("rtx.opacityMicromap", bool, enable, true, "DXVK_ENABLE_OPACITY_MICROMAP", 
                     "Enables Opacity Micromaps for geometries with textures that have alpha cutouts.\n"
                     "This is generally the case for geometries such as fences, foliage, particles, etc. .\n"
                     "Opacity Micromaps greatly speed up raytracing of partially opaque triangles.\n"
                     "Examples of scenes that benefit a lot: multiple trees with a lot of foliage,\n"
                     "a ground densely covered with grass blades or steam consisting of many particles.");
    } opacityMicromap;

    RTX_OPTION_ARGS("rtx", ReflexMode, reflexMode, ReflexMode::LowLatency,
               "Reflex mode selection, enabling it helps minimize input latency, boost mode may further reduce latency by boosting GPU clocks in CPU-bound cases.\n"
               "Supported enum values are 0 = None (Disabled), 1 = LowLatency (Enabled), 2 = LowLatencyBoost (Enabled + Boost).\n"
               "Note that even when using the \"None\" Reflex mode Reflex will attempt to be initialized. Use rtx.isReflexEnabled to fully disable to skip this initialization if needed.",
               args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_FLAG("rtx", bool, isReflexEnabled, true, RtxOptionFlags::NoSave,
                    "Enables or disables Reflex globally.\n"
                    "Note that this option when set to false will prevent Reflex from even attempting to initialize, unlike setting the Reflex mode to \"None\" which simply tells an initialized Reflex not to take effect.\n"
                    "Additionally, this setting must be set at startup and changing it will not take effect at runtime.");
    RTX_OPTION("rtx", bool, reflexD3D11Markers, false,
               "Drives Reflex from the native D3D11 host present path (remixapi_RenderD3D11 with DXGI Present), as the "
               "D3D9 swapchain does: the Reflex sleep after Present, simulation markers on the game thread and present "
               "markers around the queue present. rtx.reflexMode still decides whether Reflex does anything. When off, "
               "the D3D11 path emits no sleep and no simulation or present markers.");

    RTX_OPTION("rtx", bool, enableExternalPreservePath, false,
               "Lets draws submitted through the Remix API reuse the instances they produced on earlier frames when "
               "nothing about them has changed, instead of processing every draw again each frame. Saves CPU time in "
               "API hosts.\n"
               "Only applies to single-submesh draws without USD replacements or particles. A wrong reuse shows as "
               "frozen or stale geometry, so confirm it per game. The [ExternalPreserve] log line shows the preserved "
               "and resubmitted counts.");

    RTX_OPTION("rtx", bool, splitBlasBucketsByPreserveState, true,
               "Keeps instances that were preserved this frame in separate merged BLAS buckets from instances that were "
               "processed again. A merged bucket is rebuilt whenever any of its instances changes, so this keeps a few "
               "moving instances from rebuilding thousands of unchanged ones. Roughly doubles the number of buckets, "
               "but lowers the per-frame build work.");

    RTX_OPTION("rtx", bool, splitBlasBucketsByVolatility, true,
               "Keeps skinned geometry, and geometry whose BLAS was refit this frame, in separate merged BLAS buckets "
               "from static geometry. Otherwise a small skinned mesh that shares a bucket with static clutter rebuilds "
               "all of that clutter every frame. Unlike rtx.splitBlasBucketsByPreserveState, this also works when the "
               "preserve path is not in use.");

    RTX_OPTION("rtx", uint32_t, retainedHiddenPolicy, 2,
               "What happens to a Remix API retained instance while its host marks it hidden, for example because the "
               "host culled it.\n"
               "0 = Release: the instance, its BLAS and its geometry are freed after rtx.numFramesToKeepInstances / "
               "rtx.numFramesToKeepBLAS frames, and rebuilt when it is shown again. Uses the least VRAM, but can cause "
               "a VRAM spike and a hitch when the camera turns back.\n"
               "1 = Keep ray traced: the instance stays resident and in the ray-traced scene, so off-screen geometry "
               "keeps casting shadows and appearing in reflections. Only correct if the host never hides objects it "
               "means to remove.\n"
               "2 = Keep resident, not ray traced: the instance, its BLAS and its geometry stay resident but are left "
               "out of the scene until shown again, so showing it again costs no geometry copies or BLAS builds.");

    RTX_OPTION("rtx", bool, enableRetainedPreservePath, true,
               "Lets a Remix API retained instance that has not changed since the last frame (same description, "
               "transform, mesh and material) refresh its existing instance instead of being processed in full every "
               "frame. Saves CPU time. Only applies to single-submesh draws without USD replacements or particles. "
               "Independent of rtx.enableExternalPreservePath, which covers per-frame DrawInstance calls.");
    RTX_OPTION("rtx", bool, retainedSteadyFastPath, true,
               "Reduces the CPU cost of rtx.enableRetainedPreservePath: a retained entry that passed the preserve "
               "checks keeps their result and skips them while nothing they depend on has changed, such as its meshes, "
               "materials, replacements and light conversion settings. The result is the same. See "
               "rtx.retainedSteadySelfCheckFrames to verify it.");
    RTX_OPTION("rtx", uint32_t, retainedSteadySelfCheckFrames, 0,
               "Diagnostic for rtx.retainedSteadyFastPath and rtx.retainedPinSteadyEntries: every this many frames, "
               "entries on the fast path run the full checks instead, and any disagreement is logged as "
               "[RetainedSteadyCheck] or [RetainedPinCheck]. 0 = off.");
    RTX_OPTION("rtx", bool, retainedPinSteadyEntries, true,
               "Reduces the CPU cost of retained instances further: an entry on rtx.retainedSteadyFastPath is pinned, "
               "and later frames only keep its instance and geometry alive instead of checking it again. The pin is "
               "dropped as soon as anything the checks read can change, such as the host updating, moving, hiding or "
               "destroying the entry. Particles, skinned, billboard, portal and view-model instances are never pinned. "
               "The result is the same.");
    RTX_OPTION("rtx", bool, retainedParallelPinnedStamps, true,
               "Reduces the CPU cost of rtx.retainedPinSteadyEntries: the per-frame keep-alive updates of pinned "
               "entries run on worker threads instead of the rendering thread. The result is the same.");

    RTX_OPTION("rtx", uint32_t, numFramesToKeepMergedBlas, 0,
               "Frames an unused pooled (merged or retired) BLAS is kept for reuse before it is freed. 0 uses "
               "rtx.numFramesToKeepBLAS. Lower it to free VRAM sooner when rtx.numFramesToKeepBLAS is set high to keep "
               "geometry resident.");

    RTX_OPTION("rtx", uint32_t, maxBlasBuildScratchMB, 256,
               "The most scratch memory one batch of BLAS builds may use, in MB. A frame that needs more, such as a "
               "burst of new geometry, splits its builds into batches that reuse the same scratch memory. This lowers "
               "peak VRAM use. A single build larger than this still runs on its own. 0 = unlimited.");

    RTX_OPTION("rtx", uint32_t, minInstancesToShareSmallBlas, 0,
               "A mesh below rtx.minPrimsInDynamicBLAS is normally copied into a merged BLAS once per instance. With "
               "this set, a mesh with at least this many instances gets one BLAS that all of them share. Saves BLAS "
               "memory and speeds up rebuilds for repeated pieces and clutter, at the cost of more TLAS instances. A "
               "promoted mesh keeps its own BLAS while it exists. 0 = off.");

    RTX_OPTION("rtx", bool, limitOmmRebindToOmmBuckets, true,
               "When opacity micromaps finish baking, rebuilds only the merged BLAS buckets that hold instances using "
               "micromaps. Otherwise every merged BLAS in the scene is "
               "rebuilt, which repeats on most frames while alpha-tested geometry streams in. Option changes that "
               "invalidate all bindings still rebuild everything.");

    RTX_OPTION("rtx.accel", uint32_t, clusterYoungFrames, 30,
               "Merged BLAS instances form stable clusters: instances with the same key (TLAS class and "
               "rtx.mergedBucketCellSize cell) always form the same buckets, filled in a fixed order. Instances created "
               "within this many frames stay in buckets of their own, "
               "so streaming does not rebuild their cell's cluster every frame. 0 = off.");
    RTX_OPTION("rtx.accel", bool, originTranslation, false,
               "With rtx.scene.originShiftEvent: when the scene origin shifts, moves the scene's instances without "
               "rebuilding their BLASes, and moves cached merged BLASes through their TLAS instance. This avoids "
               "rebuilding every merged bucket in one frame on each origin shift. Merged-bucket cells "
               "(rtx.mergedBucketCellSize) use absolute coordinates, so clusters keep their keys across shifts.");
    RTX_OPTION("rtx.accel", uint32_t, clusterFoldsPerFrame, 2,
               "The most cluster keys per frame whose young buckets join their cluster. "
               "Limits the rebuild cost per frame.");
    RTX_OPTION("rtx.alphaBake", bool, census, false,
               "Diagnostic: before a baked opacity micromap is freed, classifies each of its triangles as fully "
               "transparent, fully opaque or mixed, and logs the totals as [AlphaBake] every 300 frames. Costs one "
               "small compute dispatch per micromap. Does not change rendering.");
    RTX_OPTION("rtx.alphaBake", bool, censusMicroStates, false,
               "Diagnostic, with rtx.alphaBake.census: also counts the micro-triangle states (transparent, opaque, "
               "unknown-transparent and unknown-opaque) of each baked micromap, by format and subdivision level, and "
               "adds them to the [AlphaBake] lines. Costs one more small compute dispatch per micromap. Does not change "
               "rendering.");
    // Software opacity micromaps.
    RTX_OPTION_ARGS("rtx.alphaBake", int, softwareOmm, 0,
                    "Software opacity micromaps, for GPUs without hardware micromap support. 0 = off. 1 = only when the "
                    "device lacks VK_EXT_opacity_micromap (or rtx.alphaBake.softwareOmmSimulateNoExtension is on). 2 = "
                    "always, without hardware micromaps, for testing on GPUs that have them.\n"
                    "The micromaps are baked as for hardware and stored in GPU buffers that the shaders read. Needs "
                    "rtx.opacityMicromap.enable. They have no effect until a consumer option such as "
                    "rtx.alphaBake.softwareOmmVisibility is on. [SoftOmm] log lines report them every 300 frames.",
                    args.minValue = 0, args.maxValue = 2);
    RTX_OPTION("rtx.alphaBake", bool, softwareOmmAuto, false,
               "On GPUs without VK_EXT_opacity_micromap, turns on software opacity micromaps together with the "
               "consumers that reproduce the hardware micromap image: visibility rays "
               "(rtx.alphaBake.softwareOmmVisibility) and the primary and PSR resolve skip "
               "(rtx.alphaBake.softwareOmmResolveSkip). Does nothing on GPUs with the extension, unless "
               "rtx.alphaBake.softwareOmmSimulateNoExtension is on. Needs rtx.opacityMicromap.enable. The other "
               "software micromap options still add to it.");
    RTX_OPTION("rtx.alphaBake", bool, softwareOmmSimulateNoExtension, false,
               "Testing: treats VK_EXT_opacity_micromap as unsupported, as on a GPU without the extension. With "
               "rtx.alphaBake.softwareOmm = 1, software micromaps then take over. Takes effect after a restart.");
    // Software micromap consumers and diagnostics.
    RTX_OPTION("rtx.alphaBake", bool, softwareOmmVisibility, false,
               "Shadow and light-sampling visibility rays use the software opacity micromaps "
               "(rtx.alphaBake.softwareOmm): transparent micro-triangles are skipped, opaque ones are accepted without "
               "an alpha test, and unknown ones are alpha tested as usual, as with hardware micromaps. Saves alpha "
               "tests on alpha-tested geometry.");
    RTX_OPTION("rtx.alphaBake", bool, softwareOmmCounters, false,
               "Diagnostic: counts visibility-ray candidates by software micromap state per pass and logs them as "
               "[SoftOmm] counters every 300 frames. Works without rtx.alphaBake.softwareOmmVisibility too. Costs GPU "
               "time.");
    RTX_OPTION("rtx.alphaBake", bool, softwareOmmResolveSkip, false,
               "The primary and PSR ray passes use the software opacity micromaps (rtx.alphaBake.softwareOmm) as "
               "hardware micromaps are used: a hit on a transparent micro-triangle is skipped without an alpha test and "
               "without using up an interaction, and unknown micro-triangles are alpha tested as usual. After 16 such "
               "skips a ray falls back to the normal alpha test. rtx.alphaBake.softwareOmmResolveSkipIndirect extends "
               "this to the indirect passes.");
    RTX_OPTION("rtx.alphaBake", bool, softwareOmmResolveSkipIndirect, false,
               "Also applies rtx.alphaBake.softwareOmmResolveSkip to the indirect passes, including the SHARC update "
               "and query passes. Needs rtx.alphaBake.softwareOmmResolveSkip. This can cost more GPU time in the "
               "indirect passes than it saves.");
    RTX_OPTION_ARGS("rtx.alphaBake", uint32_t, softwareOmmTraversal, 0,
                    "Skips transparent software micromap micro-triangles inside ray traversal instead of re-tracing "
                    "past them, per ray query pass. A bitmask: 1 = G-buffer (primary and PSR), 2 = SHARC update, 4 = "
                    "indirect integration (ray query mode only, rtx.renderPassIntegrateIndirectRaytraceMode = 0). Needs "
                    "rtx.alphaBake.softwareOmm. In the selected passes it takes the place of "
                    "rtx.alphaBake.softwareOmmResolveSkip. On GPUs with fixed-function traversal, every non-opaque "
                    "triangle a ray passes costs extra time.",
                    args.minValue = 0, args.maxValue = 7);
    RTX_OPTION("rtx.alphaBake", bool, softwareOmmSelfTest, false,
               "Testing: runs a compute pass that checks the software micromap lookup against the bake for every "
               "micro-triangle of subdivision levels 0-12, and logs [SoftOmm] self-test lines. Turn it off and on again "
               "to repeat it. Needs no micromaps.");
    RTX_OPTION("rtx", bool, limitOmmRebindToNewOmms, true,
               "Narrows rtx.limitOmmRebindToOmmBuckets: when opacity micromaps finish baking, rebuilds only the merged "
               "buckets that hold an instance whose micromap is new, instead of every bucket with any micromap user. "
               "Saves rebuilds in foliage-heavy scenes where micromaps stream in continuously. Split-billboard "
               "(particle) instances are always rebuilt.");

    RTX_OPTION("rtx", uint32_t, ommRebindIntervalFrames, 10,
               "The fewest frames between opacity micromap rebinds. Micromaps that finish baking are bound in one batch "
               "at most this often, so a bucket that receives several new micromaps over a few frames is rebuilt once. "
               "Until then the geometry uses the alpha test, so the image is the same. 0 = bind on the next frame.");

    RTX_OPTION("rtx", bool, keepAccelScratchBuffer, true,
               "Keeps the BLAS and TLAS build scratch buffer across frames instead of allocating a new one every frame. "
               "It shrinks when it has been more than twice the need for a few seconds. Avoids fragmenting GPU memory, "
               "which otherwise shows as allocated but unused VRAM.");

    RTX_OPTION("rtx", uint32_t, accelMemoryLogIntervalFrames, 300,
               "Diagnostic: every this many frames, logs an [AccelMem] breakdown of acceleration-structure memory "
               "(geometry copies, merged and per-geometry BLASes, pooled BLASes, scratch and TLAS) and of GPU memory "
               "fragmentation. 0 = off.");

    RTX_OPTION("rtx", uint32_t, ownBlasForMovedInstancesFrames, 120,
               "Gives geometry its own BLAS while any of its instances has moved within this many frames. A merged BLAS "
               "bakes its instances' positions, so moving one small instance, such as a door, otherwise rebuilds its "
               "whole merged bucket every frame it moves. The geometry returns to a merged bucket once it has been "
               "still this long. The traced result is the same. 0 = off.");

    RTX_OPTION("rtx", uint32_t, ownBlasForToggledInstancesFrames, 600,
               "Gives geometry its own BLAS while any of its instances was hidden or shown within this many frames, for "
               "example a Remix API host hiding culled retained instances with rtx.retainedHiddenPolicy = 2. Further "
               "toggles then only add or remove a TLAS instance instead of rebuilding a merged bucket. The first toggle "
               "still rebuilds the bucket it leaves. The traced result is the same. 0 = off.");

    RTX_OPTION("rtx", uint32_t, maxPrimsPerMergedBucket, 131072,
               "The most triangles in one merged BLAS. Instances that would exceed it are split into several buckets, "
               "so a change rebuilds only the bucket that holds it. Lower values mean smaller rebuilds but more TLAS "
               "instances. The traced result is the same. 0 = unlimited.");

    RTX_OPTION("rtx", float, mergedBucketCellSize, 0.f,
               "Splits merged BLAS buckets by a world-space grid with cells of this size, in world units. Each merged "
               "BLAS then holds one cell's geometry, so the BLASes are spatially tight, rays visit fewer of them and a "
               "change rebuilds only its own cell. Instances are placed by the centre of their bounding box. The traced "
               "result is the same. 0 = rtx.accel.autoCellSize picks the size, or no grid when that is off.");
    // A game-independent default for rtx.mergedBucketCellSize.
    RTX_OPTION("rtx.accel", bool, autoCellSize, true,
               "When rtx.mergedBucketCellSize is 0, derives the merged BLAS cell size from rtx.sceneScale, as about "
               "58.5 metres in the game's world units. Keeps merged BLAS cluster rebuilds small in any game without a "
               "hand-tuned cell size, for API hosts and D3D9 games alike. An explicit rtx.mergedBucketCellSize takes "
               "precedence.");
    static float effectiveMergedBucketCellSize() {
      const float cellSize = mergedBucketCellSize();
      if (cellSize > 0.f) {
        return cellSize;
      }
      // The floor keeps a very small scene scale from giving each merged instance its own cell.
      return autoCellSize() ? std::max(58.5f * getMeterToWorldUnitScale(), 16.f) : 0.f;
    }
    RTX_OPTION("rtx", bool, batchBlasInputBarriers, true,
               "Reduces CPU cost: records the memory barriers for BLAS build inputs once per frame, before the builds, "
               "and only for BLASes that are built or refit, instead of once per BLAS. The synchronisation is the same.");
    RTX_OPTION("rtx", bool, incrementalBucketBookkeeping, true,
               "Reduces CPU cost: tracks which merged BLAS bucket each instance belongs to as instances change, instead "
               "of rebuilding that index every frame. The buckets and BLASes are the same. See "
               "rtx.accelIncrementalSelfCheckFrames to verify it.");
    RTX_OPTION("rtx", uint32_t, accelIncrementalSelfCheckFrames, 0,
               "Diagnostic for the incremental acceleration-structure options (rtx.incrementalBucketBookkeeping, "
               "rtx.parallelDynamicBlasPass, rtx.ommHoldBoundMicromaps and others): every this many frames, rebuilds "
               "their state from scratch and compares it with the incremental state, including the surface, material and "
               "point instancer tables on the GPU. This keeps a second copy of those tables, so it is slow with many "
               "instances. Mismatches are logged as [AccelIncCheck], [DynamicEmitCheck], [OmmBindingCheck], "
               "[SurfaceUploadCheck], [SurfaceMaterialCheck], [PointInstancerCheck] or [PointInstancerUploadCheck]. 0 = off.");
    RTX_OPTION("rtx", uint32_t, accelDirtyLogTopN, 0,
               "Diagnostic, with rtx.accelMemoryLogIntervalFrames: adds an [AccelDirty] log line naming the meshes that "
               "dirtied the most merged buckets, with the reasons, an [AccelBuilt] line naming the color textures of the "
               "geometry whose own BLASes were fully built most often, and an [AccelSpatial] line with the merged buckets' "
               "extent and overlap. With rtx.profile.detailedLogging: adds an [OmmMissing] line naming the color textures with "
               "the most triangles that are traced without an opacity micromap. Costs CPU time while on. 0 = off, otherwise "
               "the number of meshes to list.");
    RTX_OPTION("rtx", uint32_t, ownBlasForChronicallyDirtyFrames, 3,
               "Gives geometry its own BLAS when its instance changes on this many consecutive frames, such as a view "
               "model or small skinned geometry, so it stops rebuilding the merged bucket it shares every frame. It "
               "returns to a merged bucket after rtx.ownBlasChronicallyDirtyHoldFrames frames without changes. The "
               "traced result is the same. 0 = off.");
    RTX_OPTION("rtx", uint32_t, ownBlasChronicallyDirtyHoldFrames, 120,
               "How many frames without changes geometry promoted by rtx.ownBlasForChronicallyDirtyFrames keeps its own "
               "BLAS.");
    RTX_OPTION("rtx", bool, skipIdleBlasInputTracking, true,
               "Reduces CPU cost: only BLASes that are built or refit this frame register their input buffers for "
               "lifetime tracking, instead of every BLAS every frame. Needs rtx.batchBlasInputBarriers.");
    RTX_OPTION("rtx", bool, parallelSurfaceUpload, true,
               "Reduces CPU cost: builds and compares the per-frame surface table on worker threads. The uploaded data "
               "is the same.");
    RTX_OPTION("rtx", bool, incrementalSurfaceMaterialUpload, true,
               "Reduces CPU cost and upload bandwidth: keeps the per-surface material table across frames, fills it on "
               "worker threads and uploads only the parts that changed, as rtx.incrementalSurfaceUpload does for "
               "surfaces. The data on the GPU is the same.");
    RTX_OPTION("rtx", bool, lockFreeScalarOptionReads, true,
               "Reduces CPU cost: reading a bool, integer, float or enum option skips the global option lock. The "
               "values read are the same. Takes effect from the next frame.");
    RTX_OPTION("rtx", bool, retainedPreciseInvalidation, true,
               "Reduces CPU spikes with retained instances: creating or destroying a Remix API material or mesh, or "
               "destroying a retained replacement instance, only resets the cached checks of the entries that use it, "
               "instead of every retained entry. Mod, reload, variant and light conversion changes still reset every "
               "entry. The results are the same.");
    RTX_OPTION("rtx", bool, ommIncrementalBookkeeping, true,
               "Reduces the CPU cost of opacity micromaps: tracks candidate instances as they are created instead of "
               "scanning every instance each frame. The candidates and their order are the same.");
    RTX_OPTION("rtx", bool, ommHoldBoundMicromaps, true,
               "Keeps every opacity micromap alive while a BLAS that was built with it exists, and rebuilds the BLASes "
               "that use a micromap when it is evicted. Prevents micro-triangle holes on unrelated alpha-tested "
               "geometry, which appear when a micromap's memory is reused while a BLAS still references it, for example "
               "under VRAM budget pressure.");
    RTX_OPTION("rtx", bool, mergedBlasNoRefitOfOmmBlas, true,
               "Rebuilds, instead of refitting, a pooled merged BLAS that was built with opacity micromaps when it is "
               "reused for a bucket without them, and never drops the micromaps a BLAS holds. Prevents corrupted "
               "alpha-tested geometry, such as grass, after micromaps are evicted or reset.");
    RTX_OPTION("rtx", bool, parallelDynamicBlasPass, true,
               "Reduces CPU cost: finds the per-geometry BLASes that need no build or refit on worker threads, and "
               "decides builds and refits only for the rest. With rtx.stableSurfaceOrder, their TLAS instances and "
               "surfaces are also written on worker threads. The BLASes and TLAS instances are the same.");
    RTX_OPTION("rtx", bool, stableSurfaceOrder, true,
               "Reduces surface uploads: writes the surfaces of per-geometry BLAS instances after those of the merged "
               "buckets, so a change in their number does not shift every surface index after them. Most of the surface "
               "table then stays unchanged from frame to frame. The traced result is the same.");
    RTX_OPTION("rtx", bool, parallelBindlessUpdate, true,
               "Reduces CPU cost: with rtx.trackBindlessResourcesOnChange, compares the bindless texture and sampler "
               "tables with the descriptor sets on worker threads. The descriptors are the same.");
    RTX_OPTION("rtx", bool, parallelScenePrepScans, true,
               "Reduces CPU cost: runs the whole-scene scans of scene preparation (the merged BLAS instance scan and "
               "the garbage collection searches) on worker threads. The results are the same.");
    RTX_OPTION("rtx", bool, trackDynamicBlasOnChange, true,
               "Reduces CPU cost: per-geometry BLASes that are neither built nor refit are kept alive by the "
               "acceleration-structure manager instead of being registered for lifetime tracking every frame.");

    RTX_OPTION("rtx", bool, skipUnchangedTlasBuild, true,
               "Skips rebuilding a TLAS when nothing it contains changed: no BLAS was built or refit, and its instance "
               "list is identical to the last build. Saves GPU time in static scenes.");

    RTX_OPTION("rtx", uint32_t, maxBlasRefitsBeforeRebuild, 0,
               "A BLAS that is refit every frame, such as a skinned character or a merged bucket whose instances keep "
               "moving, slowly loses trace performance, because a refit keeps the tree built for the first pose. With "
               "this set, the BLAS is rebuilt after this many consecutive refits. Costs one full build per this many "
               "frames per such BLAS. 0 = never.");
    RTX_OPTION("rtx", bool, rebuildParticleBlas, false,
               "Rebuilds the BLAS of particle geometry (instances with the particle category) on every frame its "
               "vertices change, instead of refitting it. Particles keep respawning in new places, so a refit keeps a "
               "tree made for positions the particles left long ago, and rays through a particle cloud then test many "
               "large, overlapping boxes. The rebuild goes into a spare BLAS the geometry keeps for this, so it "
               "allocates nothing per frame. The image is the same. Takes effect immediately.");

    RTX_OPTION("rtx", bool, preferFastTraceForStaticBlas, false,
               "Builds the per-geometry BLASes of geometry that is not being refit with the fast-trace build flag and "
               "without refit support. They take longer to build, but are built once, and trace faster. If the geometry "
               "later starts changing, its BLAS is rebuilt with refit support.");

    RTX_OPTION("rtx", bool, preferFastTraceForStaticMergedBlas, false,
               "Builds merged BLAS buckets that hold only static geometry with the fast-trace build flag. Needs "
               "rtx.splitBlasBucketsByVolatility. These buckets hold most of the world and are traced by every ray, so "
               "every ray pass gets faster, while loading new areas costs more build time.");
    RTX_OPTION("rtx", bool, compactStableBlas, false,
               "Compacts BLASes that have not been built or refit for rtx.compactStableBlasFrames frames (per-geometry "
               "BLASes, and merged buckets without opacity micromaps). Typically saves 30-50% of BLAS memory. A "
               "compacted BLAS that changes later is replaced by a full-size one. The [AccelMem] log counts compactions "
               "and the memory saved. The traced result is the same.");
    RTX_OPTION("rtx", uint32_t, compactStableBlasFrames, 120,
               "How many frames a BLAS must go without a build or refit before rtx.compactStableBlas compacts it.");
    RTX_OPTION("rtx", bool, incrementalSurfaceUpload, true,
               "Uploads only the parts of the per-surface GPU buffer (256 bytes per surface) that changed since the "
               "last upload, instead of the whole buffer every frame. A new buffer is always uploaded in full. The data "
               "on the GPU is the same.");

    // Store the computed value separately from the user preference.  This enables changing it immediately when needed,
    // and lets us store the final value to be used by the game.
    public: inline static EnableVsync enableVsyncState = EnableVsync::WaitingForImplicitSwapchain;
    public: static void EnableVsyncOnChange(DxvkDevice* device) {
      if (enableVsync() != EnableVsync::WaitingForImplicitSwapchain) {
        enableVsyncState = enableVsync();
      }
      // If the option is changed to WaitingForImplicitSwapchain, just leave the computed state as it was.
    }
    RTX_OPTION_ARGS("rtx", EnableVsync, enableVsync, EnableVsync::WaitingForImplicitSwapchain, "Controls the game's V-Sync setting. Native game's V-Sync settings are ignored.", 
                    args.flags = RtxOptionFlags::UserSetting,
                    args.onChangeCallback = &EnableVsyncOnChange);

    // Replacement options
    RTX_OPTION_ARGS("rtx", bool, enableReplacementAssets, true, "Globally enables or disables all enhanced asset replacement (materials, meshes, lights) functionality.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", bool, enableReplacementLights, true,
               "Enables or disables enhanced light replacements.\n"
               "Requires replacement assets in general to be enabled to have any effect.",
               args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", bool, enableReplacementMeshes, true,
               "Enables or disables enhanced mesh replacements.\n"
               "Requires replacement assets in general to be enabled to have any effect.",
               args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx", bool, enableReplacementMaterials, true,
               "Enables or disables enhanced material replacements.\n"
               "Requires replacement assets in general to be enabled to have any effect.",
               args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx", bool, replacementMeshVertexColor, false,
               "Multiplies the albedo of a replacement mesh that has a material of its own by the mesh's vertex colors, such as the "
               "tints of single leaves. When off, the vertex colors only count where the game's own draw used vertex colors, and "
               "then often without their brightness (see rtx.vertexColorIsBakedLighting).\n"
               "Objects that are already in the scene change once they are drawn anew.");
    RTX_OPTION_ARGS("rtx", float, replacementFoliageColorVariation, 0.f,
               "How much the color of replacement plants differs from place to place, from 0 (not at all) to 1. It applies to "
               "replacement meshes whose material lets light through as a thin leaf does, moves them between yellow green and blue "
               "green, and darkens some.\n"
               "Objects that are already in the scene change once they are drawn anew.",
               args.minValue = 0.f, args.maxValue = 1.f);
    RTX_OPTION("rtx", bool, enableReplacementInstancerMeshRendering, true,
               "Enables or disables rendering GeomPointInstancer meshes using an optimized path.\n"
               "Requires reloading replacement assets.");
    RTX_OPTION("rtx", uint32_t, maxReplacementLightsPerInstancedDraw, 256,
               "The most lights a mesh replacement places on one draw that the host GPU-instances through the Remix API. "
               "Each placement of such a draw gets the replacement's lights. When there are more placements than this "
               "allows, the placements nearest the camera get them. 0 lights every placement.");
    RTX_OPTION("rtx", uint, adaptiveResolutionReservedGPUMemoryGiB, 2,
               "The amount of GPU memory in gibibytes to reserve away from consideration for adaptive resolution replacement textures.\n"
               "This value should only be changed to reflect the estimated amount of memory Remix itself consumes on the GPU (aside from texture loading, mostly from rendering-related buffers) and should not be changed otherwise.\n"
               "Only relevant when force high resolution replacement textures is disabled and adaptive resolution replacement textures is enabled. See asset estimated size parameter for more information.\n");
    RTX_OPTION("rtx", uint, limitedBonesPerVertex, 4,
               "Limit the number of bone influences per vertex for replacement geometry.  D3D9 games were limited to 4, which is the default.  In rare instances you may want to increase this based on your preference for replaced assets.  This config only takes affect when set on startup via the rtx.conf.");

    struct TextureManager {
      RTX_OPTION("rtx.texturemanager", int, budgetPercentageOfAvailableVram, 50,
                 "The percentage of available VRAM we should use for material textures.  If material textures are required beyond "
                 "this budget, then those textures will be loaded at lower quality.  Important note, it's impossible to perfectly "
                 "match the budget while maintaining reasonable quality levels, so use this as more of a guideline.  If the "
                 "replacements assets are simply too large for the target GPUs available vid mem, we may end up going overbudget "
                 "regularly.  Defaults to 50% of the available VRAM.");
      RTX_OPTION("rtx.texturemanager", bool, fixedBudgetEnable, false, "If true, rtx.texturemanager.fixedBudgetMiB is used instead of rtx.texturemanager.budgetPercentageOfAvailableVram.");
      RTX_OPTION_ARGS("rtx.texturemanager", int, fixedBudgetMiB, 2048, "Fixed-size VRAM budget for replacement textures. In mebibytes. To use, set rtx.texturemanager.fixedBudgetEnable to True.",
                      args.minValue = 256,
                      args.maxValue = 1024 * 32);
      RTX_OPTION_ENV("rtx.texturemanager", bool, samplerFeedbackEnable, true, "DXVK_TEXTURES_SAMPLER_FEEDBACK_ENABLE",
                 "Enable texture sampler feedback. If true, a texture prioritization logic considers the amount of mip-levels that was sampled by a GPU while rendering a scene."
                 "(For example, if a texture is in the distance, it will have a lower priority compared to a texture rendered just in front of the camera).");
      RTX_OPTION_FLAG_ENV("rtx.texturemanager", bool, neverDowngradeTextures, false, RtxOptionFlags::NoSave, "DXVK_TEXTURES_NEVER_DOWNGRADE", 
                 "Debug option to forcibly prevent uploading lower resolution data, if the texture already has been promoted to a high resolution.");
      RTX_OPTION("rtx.texturemanager", int, stagingBufferSizeMiB, 96,
                 "Size of a pre-allocated staging (intermediate) buffer to use when sending a texture from a RAM to GPU VRAM. "
                 "If a texture size exceeds this limit, it will not be considered for the texture streaming. In mebibytes.");
      RTX_OPTION_FLAG_ENV("rtx.texturemanager", bool, hotReload, false, RtxOptionFlags::NoSave, "DXVK_TEXTURES_HOTRELOAD",
                 "While a game is running, if a texture file is modified on a disk, it will be automatically reuploaded to GPU.");
      RTX_OPTION_FLAG_ENV("rtx.texturemanager", uint, hotReloadRateMs, 100, RtxOptionFlags::NoSave, "DXVK_TEXTURES_HOTRELOAD_RATE_MS",
                 "Amount of time to wait between filesystem OS events, for texture hot-reloading. In milliseconds.");
    };

    // Host-driven vertex wind (remixapi_InstanceInfoWindEXT).
    struct WindDeform {
      RTX_OPTION("rtx.windDeform", bool, enable, false,
                 "Moves the vertices of instances that carry a wind (remixapi_InstanceInfoWindEXT, e.g. Fallout 4's "
                 "trees) on the GPU each frame with the game's wind formula, and refits their BLASes, so leaves and "
                 "branches sway in the path-traced scene, its shadows and reflections. Each such instance gets geometry "
                 "and a BLAS of its own, which costs VRAM and refit time; the host chooses which instances (a radius or "
                 "a budget). Off: the wind is ignored and the image is unchanged.");
      RTX_OPTION("rtx.windDeform", bool, instanceShear, false,
                 "Leans each placement of a GPU-instanced draw that carries a grass wind (remixapi_InstanceInfoWindEXT "
                 "revision 2, e.g. Fallout 4's grass) toward the wind each frame, as a shear of its ray-tracing "
                 "transform: the tips move, the base stays. No geometry is copied or refit, so the cost is a few "
                 "instructions per placement. Each placement leans as a whole, so blades of one clump move together. "
                 "Off: the wind is ignored and the image is unchanged.");
    };

    // Textures a native D3D11 host imports with remixapi_PrepareD3D11Texture / ImportD3D11TextureEx.
    struct HostImport {
      RTX_OPTION("rtx.hostImport", bool, shareImmutableTextures, true,
                 "Samples an imported D3D11_USAGE_IMMUTABLE texture in place instead of making a copy. Such a texture "
                 "can never change, so sharing it saves its full size in VRAM. Remix keeps the image alive after the "
                 "game releases it, until the host destroys the Remix texture. Takes effect for imports made after the "
                 "change.");
      RTX_OPTION("rtx.hostImport", bool, shareDefaultTextures, true,
                 "Samples an imported D3D11_USAGE_DEFAULT texture in place too, with copy-on-write: the first time the "
                 "game writes the image afterwards, Remix copies it just before the write lands, so every Remix texture "
                 "keeps the contents it was imported with. A texture the game never rewrites is never duplicated, which "
                 "saves VRAM.\n"
                 "A missed write path would show as wrong textures, such as normal maps on albedo, not as a crash. The "
                 "[HostImport] log line counts shares and copies. Takes effect for imports made after the change.");
      RTX_OPTION("rtx.hostImport", int, maxCopiedTextureDimension, 0,
                 "Leaves out the mips of an imported texture that are larger than this many texels on their longest "
                 "side, to bound the VRAM Remix uses for imports. The game keeps its own full-resolution texture. A "
                 "host can also pass its own limit through remixapi_PrepareD3D11TextureEx, and the smaller of the two "
                 "applies. 0 = no limit. Takes effect for imports made after the change.");
      RTX_OPTION("rtx.hostImport", bool, skipRepeatedMeshCreate, true,
                 "Returns at once from remixapi_CreateMesh and CreateMeshBatched for a mesh handle that is still alive, "
                 "unless remixapi_MeshInfoRefreshGeometryEXT is passed, instead of allocating buffers and copying "
                 "vertices on the calling thread. The runtime ignores such a create anyway, so the result is the same.");
      RTX_OPTION("rtx.hostImport", bool, lockFreeIdleMeshFlush, true,
                 "Reduces CPU cost: remixapi_DrawInstance checks for queued batched mesh creates without taking the API "
                 "lock when none are queued. The result is the same.");
      RTX_OPTION("rtx.hostImport", bool, refreshGeometryInPlace, false,
                 "Reduces CPU work and memory churn for meshes refreshed every frame with "
                 "remixapi_MeshInfoRefreshGeometryEXT (particles, CPU-deformed meshes): a refresh with the same vertex "
                 "and index sizes as the mesh's last one writes into that mesh's own buffers instead of allocating new "
                 "ones. Each buffer keeps a few copies in rotation, so the GPU never reads a copy that is being written. "
                 "Skinned surfaces, refreshes while rtx.hostImport.deviceLocalStaticMeshes is on, and refreshes with "
                 "other sizes take the usual path. The image is the same. Takes effect immediately.");
      RTX_OPTION("rtx.hostImport", bool, deviceLocalStaticMeshes, false,
                 "Uploads static (non-skinned, indexed) Remix API meshes to GPU memory when they are created, and uses "
                 "those buffers directly, instead of keeping a CPU-visible copy and a second GPU copy. Saves system "
                 "memory and one GPU copy per mesh. Features that read mesh data on the CPU (effect lights, particle "
                 "billboards and beams, micromap texel estimates and capture) then skip such meshes. Applies to meshes "
                 "created after the change.");
      RTX_OPTION("rtx.hostImport", bool, deferPrepareFlush, true,
                 "remixapi_PrepareD3D11Texture(Ex) no longer flushes and submits the game's pending texture uploads on "
                 "the game thread. The flush runs on the rendering thread right before the texture is imported, which "
                 "still guarantees the game's upload lands first.");
      RTX_OPTION("rtx.hostImport", bool, enableInPlaceTextureReplace, true,
                 "Lets remixapi_ReplaceD3D11TextureEx point an imported texture at a new D3D11 texture in place, "
                 "keeping its hash and texture table slot, so the materials, meshes and BLASes that use it are "
                 "untouched. A streamed mip upgrade then costs one table write. An import under a hash that is still "
                 "alive replaces it the same way. The old image is freed once no frame in flight can read it.\n"
                 "When off, the export returns an error so the host uses its own path, and a repeated import keeps the "
                 "first image.");
      RTX_OPTION("rtx.hostImport", bool, enableMaterialAlbedoTint, true,
                 "Applies the albedo tint a material declares (remixapi_MaterialInfoOpaqueAlbedoTintEXT for API materials, "
                 "inputs:albedo_tint for USD materials) to its albedo texture, so a host can share one untinted texture "
                 "between differently tinted materials. "
                 "Materials without a tint are unaffected. Takes effect immediately.");
      RTX_OPTION("rtx.hostImport", bool, enableMaterialDielectricSpecular, false,
                 "Uses the dielectric reflectance an API material declares (remixapi_MaterialInfoDielectricSpecularEXT) as "
                 "the F0 of its non-metal texels in place of the standard 0.04, scaled by the specular level of a "
                 "specular/gloss map. For hosts whose content authors a specular level per material. Materials "
                 "without the struct are unaffected. Takes effect immediately.");
      RTX_OPTION("rtx.hostImport", bool, enableDielectricSpecularDirectOnly, false,
                 "Honours REMIXAPI_DIELECTRIC_SPECULAR_FLAG_DIRECT_ONLY: a material's own dielectric F0 then lights its "
                 "highlights from light sources only, and its reflections of the surroundings use at most the standard "
                 "0.04. For content whose shading has light highlights but no reflections on such materials (for example "
                 "materials without an environment map). Needs rtx.hostImport.enableMaterialDielectricSpecular. Takes "
                 "effect immediately.");
      RTX_OPTION("rtx.hostImport", bool, shareGeometryAcrossMaterials, true,
                 "API instances with a per-instance material override (remixapi_InstanceInfoMaterialOverrideEXT) share "
                 "one geometry copy and one BLAS per mesh across materials, which saves memory and BLAS builds. "
                 "Alpha-tested and blended materials keep separate copies per opacity texture. The material override is "
                 "applied either way. Affects draws processed after the change.");
    };

    RTX_OPTION("rtx", bool, trackBindlessResourcesOnChange, true,
               "Reduces CPU cost: bindless texture, buffer and sampler table entries keep their resources alive "
               "themselves, and a resource is registered for lifetime tracking only when its slot changes, instead of "
               "every bound resource every frame.");
    RTX_OPTION("rtx", bool, reloadTextureWhenResolutionChanged, false, "Reload texture when resolution changed.");
    RTX_OPTION_FLAG_ENV("rtx", bool, alwaysWaitForAsyncTextures, false, RtxOptionFlags::NoSave, "DXVK_WAIT_ASYNC_TEXTURES", 
               "Force CPU to wait for the texture upload. Do not use an asynchronous thread for textures. If true, a frame stutter should be expected.");
    RTX_OPTION_FLAG_ENV("rtx.initializer", bool, asyncAssetLoading, true, RtxOptionFlags::NoSave, "DXVK_ASYNC_ASSET_LOADING", "If true, a separate thread is created to load USD assets asynchronously.");
    RTX_OPTION("rtx", bool, usePartialDdsLoader, true,
               "A flag controlling if the partial DDS loader should be used, true to enable, false to disable and use GLI instead.\n"
               "Generally this should be always enabled as it allows for simple parsing of DDS header information without loading the entire texture into memory like GLI does to retrieve similar information.\n"
               "Should only be set to false for debugging purposes if the partial DDS loader's logic is suspected to be incorrect to compare against GLI's implementation.");

    // Capture Options
    //   General
    RTX_OPTION("rtx", bool, captureShowMenuOnHotkey, true,
               "If true, then the capture menu will appear whenever one of the capture hotkeys are pressed. A capture MUST be started by using a button in the menu, in that case.\n"
               "If false, the hotkeys behave as expected. The user must manually open the menu in order to change any values.");
    inline static const VirtualKeys kDefaultCaptureMenuKeyBinds{VirtualKey{VK_CONTROL},VirtualKey{VK_SHIFT},VirtualKey{'Q'}};
    RTX_OPTION("rtx", VirtualKeys, captureHotKey, kDefaultCaptureMenuKeyBinds,
               "Hotkey to trigger a capture without bringing up the menu.\n"
               "example override: 'rtx.captureHotKey = CTRL, SHIFT, P'.\n"
               "Full list of key names available in `src/util/util_keybind.h`.");
    RTX_OPTION("rtx", bool, captureInstances, true,
               "If true, an instanced snapshot of the game scene will be captured and exported to a USD stage, in addition to all meshes, textures, materials, etc.\n"
               "If false, only meshes, etc will be captured.");
    RTX_OPTION("rtx", bool, captureNoInstance, false, "Same as \'rtx.captureInstances\' except inverse. This is the original/old variant, and will be deprecated, however is still functional.");
    RTX_OPTION("rtx", std::string, captureTimestampReplacement, "{timestamp}",
               "String that can be used for auto-replacing current time stamp in instance stage name.\n"
               "Note: Changing this value does not change the default value for rtx.captureInstanceStageName.");
    // Note: default values are used before configs are loaded.  Cannot use the value of `captureTimestampReplacement` to set the default value of `captureInstanceStageName`.
    RTX_OPTION("rtx", std::string, captureInstanceStageName, "capture_{timestamp}.usd",
               "Name of the \'instance\' stage (see: \'rtx.captureInstances\').");
    RTX_OPTION("rtx", bool, captureOverwriteExistingCapture, false,
               "If true, a capture with the same filename will overwrite any existing capture file instead of appending a numeric suffix to avoid collisions.");
    RTX_OPTION("rtx", bool, captureEnableMultiframe, false, "Enables multi-frame capturing. THIS HAS NOT BEEN MAINTAINED AND SHOULD BE USED WITH EXTREME CAUTION.");
    RTX_OPTION("rtx", uint32_t, captureMaxFrames, 1, "Max frames capturable when running a multi-frame capture. The capture can be toggled to completion manually.");
    RTX_OPTION("rtx", uint32_t, captureFramesPerSecond, 24,
               "Playback rate marked in the USD stage.\n"
               "Will eventually determine frequency with which game state is captured and written. Currently every frame -- even those at higher frame rates -- are recorded.");
    //   Mesh
    RTX_OPTION("rtx", float, captureMeshPositionDelta, 0.3f, "Inter-frame position min delta warrants new time sample.");
    RTX_OPTION("rtx", float, captureMeshNormalDelta, 0.3f, "Inter-frame normal min delta warrants new time sample.");
    RTX_OPTION("rtx", float, captureMeshTexcoordDelta, 0.3f, "Inter-frame texcoord min delta warrants new time sample.");
    RTX_OPTION("rtx", float, captureMeshColorDelta, 0.3f, "Inter-frame color min delta warrants new time sample.");
    RTX_OPTION("rtx", float, captureMeshBlendWeightDelta, 0.01f, "Inter-frame blend weight min delta warrants new time sample.");

    RTX_OPTION("rtx", bool, useVirtualShadingNormalsForDenoising, true,
               "A flag to enable or disable the usage of virtual shading normals for denoising passes.\n"
               "This is primairly important for anything that modifies the direction of a primary ray, so mainly PSR and ray portals as both of these will view a surface from an angle different from the \"virtual\" viewing direction perceived by the camera.\n"
               "This can cause some issues with denoising due to the normals not matching the expected perception of what the normals should be, for example normals facing away from the camera direction due to being viewed from a different angle via refraction or portal teleportation.\n"
               "To correct this, virtual normals are calculcated such that they always are oriented relative to the primary camera ray as if its direction was never altered, matching the virtual perception of the surface from the camera's point of view.\n"
               "As an aside, virtual normals themselves can cause issues with denoising due to the normals suddenly changing from virtual to \"real\" normals upon traveling through a portal, causing surface consistency failures in the denoiser, but this is accounted for via a special transform given to the denoiser on camera ray portal teleportation events.\n"
               "As such, this option should generally always be enabled when rendering with ray portals in the scene to have good denoising quality.");
    RTX_OPTION("rtx", bool, resetDenoiserHistoryOnSettingsChange, false, "");

    RTX_OPTION("rtx", bool, fogIgnoreSky, false, "If true, sky draw calls will be skipped when searching for the D3D9 fog values.")

    RTX_OPTION("rtx", float, skyBrightness, 1.f, "");
    RTX_OPTION("rtx", bool, skyForceHDR, false, "By default sky will be rasterized in the color format used by the game. Set the checkbox to force sky to be rasterized in HDR intermediate format. This may be important when sky textures replaced with HDR textures.");
    RTX_OPTION("rtx", bool, skyGammaEncoded, false, "Reads the game's original sky as gamma encoded color when the game draws it into a floating-point target.\n"
               "Enable it for a game that shades in gamma space, as most games of the Direct3D 9 era do, when its original sky looks washed out. An 8-bit target is always read this way.");
    RTX_OPTION("rtx", uint32_t, skyProbeSide, 1024, "Resolution of the skybox for indirect illumination (rough reflections, global illumination etc).");
    RTX_OPTION_FLAG("rtx", uint32_t, skyUiDrawcallCount, 0, RtxOptionFlags::NoSave, "");
    RTX_OPTION("rtx", uint32_t, skyDrawcallIdThreshold, 0, "It's common in games to render the skybox first, and so, this value provides a simple mechanism to identify those early draw calls that are untextured (textured draw calls can still use the Sky Textures functionality.");
    RTX_OPTION("rtx", float, skyMinZThreshold, 1.f, "If a draw call's viewport has min depth greater than or equal to this threshold, then assume that it's a sky.");
    RTX_OPTION("rtx", SkyAutoDetectMode, skyAutoDetect, SkyAutoDetectMode::None, 
               "Automatically tag sky draw calls using various heuristics.\n"
               "0 = None\n"
               "1 = CameraPosition - assume the first seen camera position is a sky camera.\n"
               "2 = CameraPositionAndDepthFlags - assume the first seen camera position is a sky camera, if its draw call's depth test is disabled. If it's enabled, assume no sky camera.\n"
               "Note: if all draw calls are marked as sky, then assume that there's no sky camera at all.");
    RTX_OPTION("rtx", float, skyAutoDetectUniqueCameraDistance, 1.0f,
               "If multiple cameras are found, this threshold distance (in game units) is used to distinguish a sky camera from a main camera. "
               "Active if sky auto-detect is set to CameraPosition / CameraPositionAndDepthFlags.")
    RTX_OPTION("rtx", bool, skyReprojectToMainCameraSpace, false,
               "Move sky geometry to the main camera space.\n"
               "Useful, if a game has a skybox that contains geometry that can be a part of the main scene (e.g. buildings, mountains). "
               "So with this option enabled, that geometry would be promoted from sky rasterization to ray tracing.");
    RTX_OPTION("rtx", float, skyReprojectScale, 16.0f, "Scaling of the sky geometry on reprojection to main camera space.");
    RTX_OPTION("rtx", bool, skyForceAutoDetectedToReproject, false,
               "When enabled, draw calls classified as sky by auto-detect are always reprojected to main camera space "
               "instead of being rasterized to the sky cubemap. This fixes a class of bugs where auto-detect misclassifies "
               "world geometry as sky (due to shared camera positions), causing that geometry to become invisible. "
               "Only effective when Sky Auto-Detect and Reproject Sky to Main Camera are both enabled.");

    RTX_OPTION("rtx", SkyMode, skyMode, SkyMode::SkyboxRasterization,
               "Sky rendering mode. 0: SkyboxRasterization rasterizes the game's own skybox. 1: Numos renders a "
               "physically based sky and atmosphere.");

    // TODO (REMIX-656): Remove this once we can transition content to new hash
    RTX_OPTION("rtx", bool, logLegacyHashReplacementMatches, false, "");

    RTX_OPTION("rtx", FusedWorldViewMode, fusedWorldViewMode, FusedWorldViewMode::None, "Set if game uses a fused World-View transform matrix.");

    RTX_OPTION("rtx", bool, useBuffersDirectly, true, "When enabled Remix will use the incoming vertex buffers directly where possible instead of copying data. Note: setting the d3d9.allowDiscard to False will disable this option.");
    RTX_OPTION("rtx", bool, alwaysCopyDecalGeometries, true, "When set to True tells the geometry processor to always copy decals geometry. This is an optimization flag to experiment with when rtx.useBuffersDirectly is True.");

    RTX_OPTION("rtx", bool, ignoreLastTextureStage, false, 
               "Removes the last texture bound to a draw call, when using fixed-function pipeline. Primary textures are untouched.\n"
               "Might be set to true, if a game applies a lightmap as last shading step, to omit the original lightmap data.");

    RTX_OPTION("rtx.terrain", bool, terrainAsDecalsEnabledIfNoBaker, false, "If terrain baker is disabled, attempt to blend with the decals.");
    RTX_OPTION("rtx.terrain", bool, terrainAsDecalsAllowOverModulate, false, "Set to true, if it's known that terrain layers with ModulateX2 / ModulateX4 flags do not contain a lighting info, but ModulateX2 / ModulateX4 are used only to blend layers.");

    struct Eye {
      RTX_OPTION("rtx.eye", bool, showOptions, false, "Show eye options in the developer menu.");
      RTX_OPTION("rtx.eye", bool, enable, false,
                      "Enable shader code for eye drawing (eyeball normals, iris blending).");
      RTX_OPTION("rtx.eye", bool, assumeViewTexgenModeAsEye, true,
                 "Used to detect eyes and its vectors, by assuming that a draw call with D3DTSS_TCI_CAMERASPACEPOSITION and specific texture transform is an eye draw call.");
      RTX_OPTION("rtx.eye", float, eyeballSphereOffset, 0.18F,
                 "The radius of the sphere used for eye normals on the whites of the eyes, in world units. Larger "
                 "values give more pronounced ambient shadowing on the eyeball, which grounds the eyes in the face.");
      RTX_OPTION("rtx.eye", float, corneaSphereOffset, 0.1F,
                 "The radius of the sphere used for eye normals on the cornea, in world units. Larger values make the "
                 "cornea look more spherical.");
      RTX_OPTION("rtx.eye", float, eyeWhitesAlbedoScale, 0.5F, "Brightness multiplier for the eye whites.");
      RTX_OPTION_ARGS("rtx.eye", float, baseReflectivity, 0.04F,
                      "Reflectivity of the eye surface at normal incidence (F0). "
                      "0.04 is the value of other non-metal materials; larger values make the eye's reflections brighter.",
                      args.minValue = 0.F, args.maxValue = 1.F);
      RTX_OPTION("rtx.eye", float, irisRadius, 0.165F,
                 "Size of an iris in the iris texture. "
                 "If the iris texture is sampled outside of this radius, it's assumed that that area is a transition to the eye whites, "
                 "so iris depth gradually goes to 0.");
      RTX_OPTION("rtx.eye", float, irisDepth, 0.06F,
                 "How deep should the iris (colored part of an eye) be placed behind the cornea (eye lens). "
                 "The larger the value the more distortion there is, because of the lens.");
    };

    // Automation Options
    struct Automation {
      RTX_OPTION_FLAG_ENV("rtx.automation", bool, disableBlockingDialogBoxes, false, RtxOptionFlags::NoSave, "RTX_AUTOMATION_DISABLE_BLOCKING_DIALOG_BOXES",
                          "Disables various blocking blocking dialog boxes (such as popup windows) requiring user interaction when set to true, otherwise uses default behavior when set to false.\n"
                          "This option is typically meant for automation-driven execution of Remix where such dialog boxes if present may cause the application to hang due to blocking waiting for user input.");
      RTX_OPTION_FLAG_ENV("rtx.automation", bool, disableDisplayMemoryStatistics, false, RtxOptionFlags::NoSave, "RTX_AUTOMATION_DISABLE_DISPLAY_MEMORY_STATISTICS",
                          "Disables display of memory statistics in the Remix window.\n"
                          "This option is typically meant for automation of tests for which we don't want non-deterministic runtime memory statistics to be shown in GUI that is included as part of test image output.");
      RTX_OPTION_FLAG_ENV("rtx.automation", bool, disableUpdateUpscaleFromDlssPreset, false, RtxOptionFlags::NoSave, "RTX_AUTOMATION_DISABLE_UPDATE_UPSCALER_FROM_DLSS_PRESET",
                          "Disables updating upscaler from DLSS preset.\n"
                          "This option is typically meant for automation of tests for which we don't want upscaler to be updated based on a DLSS preset.");
      RTX_OPTION_FLAG_ENV("rtx.automation", bool, suppressAssetLoadingErrors, false, RtxOptionFlags::NoSave, "RTX_AUTOMATION_SUPPRESS_ASSET_LOADING_ERRORS",
                          "Suppresses asset loading errors by turning them into warnings.\n"
                          "This option is typically meant for automation of tests for which acceptable asset loading issues are known.");
      RTX_OPTION_FLAG_ENV("rtx.automation", bool, enableTestTrace, false, RtxOptionFlags::NoSave, "RTX_TEST_TRACE",
                          "Enables opt-in frame trace artifacts for automation-driven image tests.\n"
                          "When enabled, Remix records a bounded frame window around the configured screenshot frame, writes frame_trace.jsonl, and appends dxvk_trace_* summary fields to metrics.txt.");
      RTX_OPTION_FLAG_ENV("rtx.automation", bool, writeShaderStatus, false, RtxOptionFlags::NoSave, "RTX_AUTOMATION_WRITE_SHADER_STATUS",
                          "Keeps the file shader-status.txt in the log folder while the game runs. It says \"compiling\" with the number of pipelines left, or \"ready\".\n"
                          "A test script waits for \"ready\" before it takes a picture or measures speed, because until then parts of the image can be missing and frames can be slow.\n"
                          "Covers the shaders compiled at startup, in the background, after a settings change and on first use. Takes effect after a restart.");
    };

  public:
    LegacyMaterialDefaults legacyMaterial;
    OpaqueMaterialOptions opaqueMaterialOptions;
    TranslucentMaterialOptions translucentMaterialOptions;
    ViewDistanceOptions viewDistanceOptions;

    static const HashRule& geometryHashGenerationRule() {
      return s_geometryHashGenerationRule;
    }
    static const HashRule& geometryAssetHashRule() {
      return s_geometryAssetHashRule;
    }

  private:
    static HashRule s_geometryHashGenerationRule;
    static HashRule s_geometryAssetHashRule;

    RTX_OPTION("rtx", Vector3, effectLightColor, Vector3(1, 1, 1), "Colour of the effect light, if not using plasma ball mode.  Effect lights can be attached to materials from the remix runtime menu, using the `Add Light to Texture` texture tag in game setup.");
    RTX_OPTION("rtx", float, effectLightIntensity, 1.f, "The intensity of the effect light.  Effect lights can be attached to materials from the remix runtime menu, using the `Add Light to Texture` texture tag in game setup.");
    RTX_OPTION("rtx", float, effectLightRadius, 5.f, "The sphere radius of the effect light.  Effect lights can be attached to materials from the remix runtime menu, using the `Add Light to Texture` texture tag in game setup.");
    RTX_OPTION("rtx", bool, effectLightPlasmaBall, false, "Use plasma ball mode, in this mode the effect light color is ignored.  Effect lights can be attached to materials from the remix runtime menu, using the `Add Light to Texture` texture tag in game setup.");

    RTX_OPTION("rtx", bool, useObsoleteHashOnTextureUpload, false,
               "Whether or not to use slower XXH64 hash on texture upload.\n"
               "New projects should not enable this option as this solely exists for compatibility with older hashing schemes.");

    RTX_OPTION("rtx", uint32_t, applicationId, 102100511, "Used to uniquely identify the application to DLSS. Generally should not be changed without good reason.");

    static RtxOptions* s_instance;

  public:

    RtxOptions(const RtxOptions&) = delete;
    RtxOptions(RtxOptions&&) = delete;
    RtxOptions& operator=(const RtxOptions&) = delete;
    RtxOptions& operator=(RtxOptions&&) = delete;

  private:

    RtxOptions() {
      Logger::info("Initializing RtxOptions...");

      // Optionally write documentation (captures code-defined defaults from RTX_OPTION macros)
      if (env::getEnvVar("DXVK_DOCUMENTATION_WRITE_RTX_OPTIONS_MD") == "1") {
        RtxOptionManager::writeMarkdownDocumentation("RtxOptions.md");
      }

      // Initialize all system layers (creates layers from config files)
      RtxOptionLayer::initializeSystemLayers();

      // Need to set this to true after conf files are parsed, but before any options are accessed.
      RtxOptionImpl::setInitialized(true);

      // Replacement options
      if (env::getEnvVar("DXVK_DISABLE_ASSET_REPLACEMENT") == "1") {
        enableReplacementAssets.setDeferred(false);
        enableReplacementLights.setDeferred(false);
        enableReplacementMeshes.setDeferred(false);
        enableReplacementMaterials.setDeferred(false);
      }

      // Mark all options with onChange callbacks as dirty. This ensures that options with derived
      // settings (like NRC's qualityPreset which sets trainingMaxPathBounces) are properly 
      // initialized even when using default values.
      RtxOptionManager::markOptionsWithCallbacksDirty();

      // Ensure all of the above values are promoted before the first frame starts.
      // DxvkDevice hasn't been created yet, so pass nullptr here.
      RtxOptionManager::applyPendingValues(nullptr, /* forceOnChange */ true);

      // Log effective RtxOption values after all initialization and migrations are complete
      RtxOptionManager::logEffectiveValues();
    }

  public:
    static void updateUpscalerFromDlssPreset();
    static void updateUpscalerFromNisPreset();
    static void updateUpscalerFromTaauPreset();
    static void updateUpscalerFromXeSSPreset();
    static void updatePresetFromUpscaler();
    static NV_GPU_ARCHITECTURE_ID getNvidiaArch();
    static NV_GPU_ARCH_IMPLEMENTATION_ID getNvidiaChipId();
    static void updateGraphicsPresets(DxvkDevice* device);
    static void updateLightingSetting();
    static void updatePathTracerPreset(PathTracerPreset preset);
    static void updateRaytraceModePresets(const uint32_t vendorID, const VkDriverId driverID);

    static void resetUpscaler();

    // Replaces DLSS when it is selected but unsupported, with FSR, then XeSS, then TAA-U, whichever the device supports first.
    // When FSR was picked here and then cannot start, replaces it with XeSS, then TAA-U. An FSR the user picked stays.
    static void replaceUnsupportedUpscaler(DxvkDevice* device);

    // Replaces an upscaler that failed at runtime.
    // DLSS (or DLSS-RR) is replaced with FSR, then XeSS, then TAA-U, as for an unsupported DLSS. XeSS is replaced with TAA-U.
    // The replacement runs from the next frame, and the menu and the log say why.
    // failed must be DLSS or XeSS.
    // failedName must be a string literal. It is the name the user reads.
    // hadStarted is false when the feature could not start, and true when it stopped working later.
    // outOfVideoMemory is true when the upscaler's library itself reported that as the cause.
    static void replaceFailedUpscaler(DxvkDevice* device, UpscalerType failed, const char* failedName, bool hadStarted, bool outOfVideoMemory);

    // The layer that runtime fallbacks write to: the Quality layer, which no menu saves. It outranks the user's
    // settings, and an edit in the user menu clears it there, so the user can select the failed feature again.
    static const RtxOptionLayer* fallbackLayer();

    // Writes a fallback value into fallbackLayer() and records it, so that a switch to the Custom graphics preset
    // drops it instead of moving it into the user settings with the other Quality layer values.
    // Only for bool, int and enum options.
    template<typename T>
    static void setFallback(RtxOption<T>& option, const T& value) {
      option.setDeferred(value, fallbackLayer());
      recordFallback(option, static_cast<int>(value));
    }

    static void Create() {
      if (s_instance == nullptr) {
        s_instance = new RtxOptions();
      }
      // If called a second time, nothing to do - singleton already exists with all options initialized.
    }

    // Returns the merged configuration for DXKV Options. This includes all config files loaded from DXVK_CONFIG_FILE and DXVK_RTX_CONFIG_FILE.
    // This is available after Create() is called and can be used for DxvkOptions, etc.
    static const Config& getMergedConfig() {
      return RtxOptionLayer::getMergedConfig();
    }

    static bool getRayPortalTextureIndex(const XXH64_hash_t& h, std::size_t& index) {
      const auto findResult = std::find(rayPortalModelTextureHashes().begin(), rayPortalModelTextureHashes().end(), h);

      if (findResult == rayPortalModelTextureHashes().end()) {
        return false;
      }

      index = std::distance(rayPortalModelTextureHashes().begin(), findResult);

      return true;
    }

    // The indirect integrator the runtime runs. It is rtx.integrateIndirectMode, except that rtx.sharc.indirectFromCache
    // and performance mode select SHARC without writing that option. Code that writes presets for one mode reads the option
    // itself instead. Defined in rtx_options.cpp.
    static IntegrateIndirectMode resolvedIntegrateIndirectMode();

    // True when direct and indirect primary light are denoised by separate NRD instances. It is
    // rtx.denoiseDirectAndIndirectLightingSeparately, except that rtx.ptPerformance.combinedDenoiser selects the
    // combined instance without writing that option while NRD is the denoiser. Defined in rtx_options.cpp.
    static bool resolvedDenoiseDirectAndIndirectLightingSeparately();

    // The path bounce limits the integrators run with. They are rtx.pathMinBounces and rtx.pathMaxBounces, except that
    // Performance mode uses 1 and rtx.ptPerformance.indirectBounces, plus one with rtx.ptPerformance.cacheMissExtraBounce, without writing
    // those options. Defined in rtx_options.cpp.
    static uint8_t resolvedPathMinBounces();
    static uint8_t resolvedPathMaxBounces();

    static bool useReSTIRGI() {
      return resolvedIntegrateIndirectMode() == IntegrateIndirectMode::ReSTIRGI;
    }

    // useRTXDI() && rtx.lightSampling.mode != LightBVH. Gate RTXDI work on this,
    // not on useRTXDI() directly. Defined in rtx_fork_light_bvh.cpp.
    static bool rtxdiActive();

    // True when a pass writes the primary RTXDI reservoirs this frame: RTXDI, or the Light BVH select pass.
    // Defined in rtx_fork_light_bvh.cpp.
    static bool primaryReservoirsActive();

    static bool shouldConvertToLight(const XXH64_hash_t& h) {
      return lightConverter().find(h) != lightConverter().end();
    }


    static bool isRayReconstructionEnabled() {
      return upscalerType() == UpscalerType::DLSS && enableRayReconstruction();
    }

    static bool showRayReconstructionOption() {
      return RtxOptions::upscalerType() == UpscalerType::DLSS;
    }

    static bool isDLSSEnabled() {
      // Note: DLSS-RR performs both denoising and upscaling so DLSS-SR should be disabled when it is enabled.
      return upscalerType() == UpscalerType::DLSS && !enableRayReconstruction();
    }

    static bool isDLSSOrRayReconstructionEnabled() {
      return upscalerType() == UpscalerType::DLSS;
    }
    static bool isNISEnabled() { return upscalerType() == UpscalerType::NIS; }
    static bool isTAAEnabled() { return upscalerType() == UpscalerType::TAAU; }
    static bool isXeSSEnabled() { return upscalerType() == UpscalerType::XeSS; }
    static bool isFSREnabled() { return upscalerType() == UpscalerType::FSR; }
    
    static float getUniqueObjectDistanceSqr() { return uniqueObjectDistance() * uniqueObjectDistance(); }
    static uint32_t getNumFramesToPutLightsToSleep() { return numFramesToKeepLights() /2; }
    static float getMeterToWorldUnitScale() { return 100.f * sceneScale(); } // RTX Remix world unit is in 1cm 

    // Returns shared enablement composed of multiple enablement inputs
    static bool needsMeshBoundingBox();
    
    static bool isShaderExecutionReorderingInPathtracerGbufferEnabled() { return enableShaderExecutionReorderingInPathtracerGbuffer() && enableShaderExecutionReordering; }
    static bool isShaderExecutionReorderingInPathtracerIntegrateIndirectEnabled() { return enableShaderExecutionReorderingInPathtracerIntegrateIndirect() && enableShaderExecutionReordering; }

    // Developer Options
    static bool areValidationLayersEnabled() {
#ifndef _DEBUG
      return enableValidationLayers();
#else
      return true;
#endif
    }

    static bool getIsOpacityMicromapSupported() { return s_instance->opacityMicromap.isSupported; }
    static void setIsOpacityMicromapSupported(bool enabled) { s_instance->opacityMicromap.isSupported = enabled; }
    // Hardware opacity micromaps (built, bound to BLASes, micromap pipeline flags). False while software micromaps
    // replace them (rtx.alphaBake.softwareOmm).
    static bool getEnableOpacityMicromap() { return s_instance->opacityMicromap.enable() && s_instance->opacityMicromap.isSupported && !getEnableSoftwareOmm(); }
    // Whether software micromaps are in effect (rtx.alphaBake.softwareOmm, rtx.alphaBake.softwareOmmAuto).
    static bool getEnableSoftwareOmm() { return softOmmActive(getSoftwareOmmSettings()); }
    static SoftOmmSettings getSoftwareOmmSettings() {
      SoftOmmSettings settings;
      settings.opacityMicromapEnabled = s_instance->opacityMicromap.enable();
      settings.extensionSupported = s_instance->opacityMicromap.isSupported;
      settings.mode = softwareOmm();
      settings.autoEnable = softwareOmmAuto();
      settings.visibility = softwareOmmVisibility();
      settings.counters = softwareOmmCounters();
      settings.resolveSkip = softwareOmmResolveSkip();
      settings.resolveSkipIndirect = softwareOmmResolveSkipIndirect();
      settings.traversal = softwareOmmTraversal();
      return settings;
    }

    static bool getEnableAnyReplacements() { return enableReplacementAssets() && (enableReplacementLights() || enableReplacementMeshes() || enableReplacementMaterials()); }
    static bool getEnableReplacementLights() { return enableReplacementAssets() && enableReplacementLights(); }
    static bool getEnableReplacementMeshes() { return enableReplacementAssets() && enableReplacementMeshes(); }
    static bool getEnableReplacementMaterials() { return enableReplacementAssets() && enableReplacementMaterials(); }

    // Capture Options
    //   General
    static bool getCaptureInstances() {
      if (captureNoInstance() != captureNoInstance.getDefaultValue()) {
        Logger::warn("rtx.captureNoInstance has been deprecated, but will still be respected for the time being, unless rtx.captureInstances is set.");
        if (captureInstances() != captureInstances.getDefaultValue()) {
          return captureInstances();
        }
        return !captureNoInstance();
      }
      return captureInstances();
    }
    
    static std::string getCurrentDirectory();
  };
}
