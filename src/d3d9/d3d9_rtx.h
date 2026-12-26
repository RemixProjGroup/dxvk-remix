#pragma once

#include "d3d9_state.h"
#include "d3d9_sampler.h"
#include "d3d9_game_sky.h"
#include "d3d9_lamp_lights.h"
#include "d3d9_shader_matrix.h"
#include "d3d9_texture_draw.h"
#include "d3d9_capture_pool.h"
#include "d3d9_capture_reuse.h"
#include "d3d9_unchanged_draw.h"
#include "d3d9_capture_plans.h"
#include "d3d9_position_w_memo.h"
#include "d3d9_scene_picture.h"
#include "d3d9_shader_material.h"
#include "d3d9_mesh_place.h"
#include "d3d9_table_copies.h"
#include "../dxso/dxso_layer_recipe.h"
#include "../dxso/dxso_texture_roles.h"
#include "../dxso/dxso_output_constants.h"
#include "../dxvk/dxvk_buffer.h"
#include "../dxvk/rtx_render/rtx_image_utils.h"
#include "../dxvk/rtx_render/rtx_material_probe.h"
#include "../dxvk/rtx_render/rtx_capture_no_pixels.h"
#include "../dxvk/rtx_render/rtx_numos.h"
#include "../dxvk/rtx_render/rtx_options.h"
#include "../dxvk/rtx_render/rtx_target_use.h"
#include "../util/util_threadpool.h"

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <vector>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <string>

#include "../util/thread.h"

// The D3D9 frontend (draws converted for ray tracing). The API-only build (meson option enable_d3d9_frontend=false)
// sets it to 0: D3D9 draws are then only rasterized, and the module hosts the Remix API alone.
#ifndef REMIX_D3D9_FRONTEND
#define REMIX_D3D9_FRONTEND 1
#endif
// D3D9Rtx fills the D3D9 frontend's draw records in both builds.
#include "../frontends/d3d9/d3d9_draw_call.h"
#if REMIX_D3D9_FRONTEND
#include "../frontends/d3d9/d3d9_camera.h"
#include "../frontends/d3d9/d3d9_frontend.h"
#include "../frontends/d3d9/d3d9_raster_replay.h"
#endif

namespace dxvk {
  struct D3D9BufferSlice;
  class DxvkDevice;

  enum class D3D9RtxFlag : uint32_t {
    DirtyLights,
    DirtyClipPlanes,
  };

  using D3D9RtxFlags = Flags<D3D9RtxFlag>;

  namespace PrepareDrawFlag {
    enum {
      Ignore                      = 0,
      CommitToRayTracing          = 1 << 0, // Process the current state as a part of ray tracing
      ApplyDrawState              = 1 << 1, // Submit draw state to dxvk-cs, so it can be used to issue original or non-original draw calls (e.g. terrain, sky)
      OriginalDrawCall            = 1 << 2, // Issue the original draw call
      PreserveDrawCallAndItsState = ApplyDrawState | OriginalDrawCall,
      // The original draw call runs without pixel work (rtx.worldSpaceCapture.captureWithoutPixels). At most one is set.
      NoColour                    = 1 << 3, // colour writes off, depth and stencil as the game asked
      NoRaster                    = 1 << 4, // rasterizer off, only the vertex shader runs
      NoPixelWork                 = NoColour | NoRaster,
    };
  }
  using PrepareDrawFlags = uint32_t;

  //This class handles all of the RTX operations that are required from the D3D9 side.
  struct D3D9Rtx {
    friend class ImGUI; // <-- we want to modify these values directly.

    D3D9Rtx(D3D9DeviceEx* d3d9Device, bool enableDrawCallConversion = true);

    RTX_OPTION("rtx", bool, orthographicIsUI, true, "When enabled, draw calls that are orthographic will be considered as UI.");
    RTX_OPTION("rtx", bool, preTransformedVerticesIsUI, false, "When enabled, draw calls using pre-transformed (screen-space) vertices will be considered as UI. This is typical for D3D8/D3D9 games that render UI with RHW vertices.");
    RTX_OPTION("rtx", bool, allowCubemaps, false, "When enabled, cubemaps from the game are processed through Remix, but they may not render correctly.");
    RTX_OPTION("rtx", bool, solidBlendedCutouts, false,
               "Traces plants, signs and other cut-out surfaces as solid where the game blends their edges as well. Such a draw "
               "has an alpha test, writes depth and shows a texture that is mostly either solid or clear, or thin twigs. As a "
               "blended surface every ray has to pass through all of its layers, which is slow, and dense leaves can turn dark. "
               "Turned on, the surface is solid and covers about as much as before. Panes, smoke, surfaces that fade "
               "by their vertex colors, and objects that the game fades out stay blended. Applies to textures loaded after the "
               "option is turned on.");
    RTX_OPTION_ARGS("rtx", float, cutoutTransmission, 0.f,
                    "How much light passes through leaves, grass and other cut-out surfaces with an alpha test, 0 to 1. A plant with "
                    "the sun behind it is then lit instead of black. At 1, the side away from a light is as bright as the side "
                    "towards it, and the side towards it stays as it is. 0: off.<br>"
                    "Applies to surfaces whose texture is at least a quarter holes, so fences and gratings let the light through as "
                    "well. Needs the energy-conserving BSDF (rtx.opaqueMaterial.energyConservingBsdf.mode 2). Applies to textures loaded "
                    "after this option or rtx.solidBlendedCutouts is turned on.",
                    args.minValue = 0.f, args.maxValue = 1.f);
    RTX_OPTION("rtx", bool, useVertexCapture, true, "When enabled, injects code into the original vertex shader to capture final shaded vertex positions.  Is useful for games using simple vertex shaders, that still also set the fixed function transform matrices.");
    RTX_OPTION("rtx", bool, useVertexCapturedNormals, true, "When enabled, vertex normals are read from the input assembler and used in raytracing.  This doesn't always work as normals can be in any coordinate space, but can help sometimes.");
    RTX_OPTION("rtx", bool, useVertexCapturedTexcoords, false, "When enabled, vertex shader output texcoords always override input texcoords from the vertex declaration. Enable for games where the vertex shader applies meaningful UV transformations that should be used for ray tracing (e.g. animated UVs via shader constants).");
    RTX_OPTION("rtx", bool, useWorldMatricesForShaders, true, "When enabled, Remix will utilize the world matrices being passed from the game via D3D9 fixed function API, even when running with shaders.  Sometimes games pass these matrices and they are useful, however for some games they are very unreliable, and should be filtered out.  If you're seeing precision related issues with shader vertex capture, try disabling this setting.");
    RTX_OPTION("rtx", bool, enableIndexBufferMemoization, true, "CPU performance optimization, should generally be enabled.  Will reduce main thread time by caching processIndexBuffer operations and reusing when possible, this will come at the expense of some CPU RAM.");
    RTX_OPTION("rtx", uint32_t, geometryHashMemoSelfCheckFrames, 0,
               "Diagnostic for the geometry hash memo: every this many frames, every memo hit is hashed again in full "
               "and compared with the stored value. A mismatch, which means a buffer write did not update the buffer's "
               "content version, is logged as [GeometryHashMemoCheck] (the first 20) and counted as "
               "memoSelfCheckMismatch in [PerfD3D9]. The fresh hash is used on those frames. 0 = off.");
    // Vertex shader draws captured in world space by a replay with the camera constants replaced, see
    // documentation/WorldSpaceShaderCapture.md. The constant names are the ones in each vertex shader's constant table.
    struct WorldSpaceCapture {
      friend class ImGUI;
      RTX_OPTION("rtx.worldSpaceCapture", bool, recoverLitMaterials, false,
                 "Recovers texture, tint and vertex-color factors from supported normal-dependent lighting expressions. "
                 "The recovered surface is lit by Remix; additive original lighting is not baked into its albedo.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, offscreenScene, false,
                 "Ray traces world-space captured draws into a render target of another size than the back buffer, when it is at "
                 "least three quarters of the back buffer's width and a quarter of its height and not square, as games that render "
                 "cutscenes into a letterboxed offscreen target do. The ray traced image goes into that target when the game moves "
                 "on to another one, so the game's post effects and copy to the screen keep it. Square targets, such as shadow "
                 "maps, and smaller ones, such as blur passes, stay raster draws.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, autoDetect, false,
                 "Finds camera constants from vertex shader matrix values. rtx.worldSpaceCapture.saveDiscoveredBindings "
                 "decides whether the discovered names are saved to rtx.conf. "
                 "Validates saved camera bindings before using them to skip discovery. Projection-only matrices and identity "
                 "placeholders do not establish a combined world camera. Matrices equal to the camera are then "
                 "replaced, and matrices that hold an object's transform times the camera have the camera divided out. Needs "
                 "rtx.worldSpaceCapture.enable. Detection takes a few seconds of play after the first 3D frame. "
                 "Scene projection choices are checked against rigid mesh movement. Distinct coincident cameras enable "
                 "view-model handling only when that option has not been explicitly configured.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, autoDetectMaterials, false,
                 "The material analysis of rtx.worldSpaceCapture.autoDetect without its camera search: the colour texture, its "
                 "texture coordinate, normal maps, untextured surface colours, lighting-only passes and the material probe are "
                 "worked out from the shaders. For games whose camera is known another way, such as from "
                 "rtx.worldSpaceCapture.fixedFunctionCamera or named constants. Has no effect while "
                 "rtx.worldSpaceCapture.autoDetect is on, which includes it. Read when a shader is compiled: restart after a change.");
      // The shaders decide a draw's material, instead of the first textures it binds.
      static bool analyzeMaterials() {
        return autoDetect() || autoDetectMaterials();
      }
      RTX_OPTION("rtx.worldSpaceCapture", bool, enable, false,
                 "Captures vertex shader draws in world space: each draw is replayed with its camera matrices replaced by identity, "
                 "so the game's own vertex shader writes world positions and nothing is un-projected. "
                 "Auto-detection discovers constant names; manual bindings remain available. "
                 "Capture plans use shader constant tables and traced position matrices. "
                 "Read when the game starts, because the capture's code is compiled into the game's vertex shaders: "
                 "turning it on in the menu takes effect at the next start. Off, no capture code is compiled into the "
                 "shaders and no draw is replayed. Devices with software or mixed vertex processing are not captured. "
                 "See documentation/WorldSpaceShaderCaptureGuide.md.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, saveDiscoveredBindings, false,
                 "Writes what rtx.worldSpaceCapture.autoDetect finds (camera constant names, and view-model handling when "
                 "a second coincident camera is found) to rtx.conf and saves the whole rtx.conf layer, so the next start "
                 "skips discovery. Unsaved menu changes in that layer are written with it. "
                 "Off keeps the findings for the running session only, and neither discovery nor a later save writes them "
                 "to rtx.conf.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, cameraConstants, "",
                 "Comma-separated vertex shader constant names that hold camera matrices (world to view, view to projection or both "
                 "combined). The capture replay replaces each with identity.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, substituteConstants, "",
                 "Comma-separated pairs 'target=source' of vertex shader constant names. The capture replay writes the source "
                 "constant into the target, for example an object-to-screen matrix replaced by the object-to-world matrix.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, sharedCameraConstants, "",
                 "Comma-separated names of combined object-to-projection constants. In a shader with no substitute source for "
                 "such a constant, each draw's object-to-world matrix is its value times the inverse of the main camera's "
                 "world-to-projection matrix, taken from the camera constants, and the constant is replaced with it. Draws "
                 "whose result is not an affine transform, or that come before any camera, stay raster draws.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, fixedFunctionCamera, false,
                 "For games that set the view and projection transforms (SetTransform) for every scene although they draw with "
                 "vertex shaders. Draws with a constant of rtx.worldSpaceCapture.sharedCameraConstants are then placed with the "
                 "camera those transforms hold at the draw, instead of with the camera constants of an earlier draw or frame, "
                 "so they no longer lag behind while the camera turns. Draws whose transforms are not a rigid view and a "
                 "perspective projection are placed as with this off.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, ignoredConstants, "",
                 "Comma-separated vertex shader constant names that change often but do not move the captured geometry, such as "
                 "the camera position or a normal map strength. They are left out of the geometry hash and the change test, so "
                 "geometry keeps its identity while they change. A constant listed here that does move vertices leaves stale geometry.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, hashCapturedConstantsOnly, false,
                 "Reads each vertex shader to find the constants that can reach the outputs a world-space capture keeps "
                 "(position, the captured texture coordinate, normal and color). Only those constants decide whether a "
                 "draw's capture is redone, so constants that only feed fog, lighting or shadow outputs no longer cost a "
                 "capture each frame. Shaders the reader does not understand hash every constant, as with this off. "
                 "It changes the geometry hashes of captured draws, so set it before making replacements or hash lists.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, albedoSamplers, "",
                 "Comma-separated pixel shader sampler names that hold the albedo texture, in order of preference. When the "
                 "bound pixel shader has one of them, its texture is the draw's color texture instead of the texture in stage 0, "
                 "which shader games often use for a lighting or normal buffer. The pixel shader is read, never run.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, opacitySamplers, "",
                 "Comma-separated pixel shader sampler names that hold a cutout mask, such as the holes a game cuts into walls "
                 "for windows and doors. Where the bound pixel shader kills pixels by such a mask (texkill), the capture keeps the "
                 "texture coordinates the shader reads it with, and ray traced surfaces are cut where the game cuts them. Only "
                 "cut tests made of the mask, one vertex value and literal constants are understood. Other shaders stay solid and "
                 "are logged once. Read when the game starts: changing it needs a restart.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, materialColorConstants, "",
                 "Comma-separated shader constant names that hold a material's base color in rgb, in order of preference, looked "
                 "up in the pixel shader and then the vertex shader. The color multiplies the draw's albedo, and colors draws "
                 "without a texture, as games do for plain plastic or painted surfaces.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, normalSamplers, "",
                 "Comma-separated pixel shader sampler names that hold a tangent-space normal map, in order of preference. The "
                 "texture becomes the draw's normal map, read from its red and green channels with blue rebuilt. Leave it empty "
                 "for games whose normal maps store other channels.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, normalOutput, "",
                 "The vertex shader output semantic that holds the world-space vertex normal, such as texcoord3. Vertex captured "
                 "draws whose shader writes it get the game's smooth normals instead of flat generated ones. Shaders compiled "
                 "before a change keep the old setting, so restart the game after changing it.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, meshNormals, false,
                 "Takes the mesh's own normals for world-space captured draws wherever the vertex shader passes them on, "
                 "in every shader model. Only an output that holds the normal turned or scaled counts. Tangents and "
                 "reflections worked out from it do not, and such draws get generated normals. Without it, "
                 "rtx.worldSpaceCapture.autoDetect looks in shader model 3 only and can take a tangent for the normal. Meshes "
                 "whose copies are placed from a table, such as plants, need rtx.worldSpaceCapture.meshNormalsOfPlacedCopies "
                 "too. rtx.worldSpaceCapture.normalOutput wins over both. Read when the game starts: changing it needs a restart.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, meshNormalsOfPlacedCopies, false,
                 "With rtx.worldSpaceCapture.meshNormals, also takes the mesh's normals where a vertex shader places many copies "
                 "from a table of constants, as games do for trees and plants. Leaf cards often have normals that point out of "
                 "the crown instead of out of the card. That shades the crown evenly, but a path tracer can show dark spots "
                 "where the normal points away from the side that is seen. Off, such draws get generated normals. Read when the "
                 "game starts: changing it needs a restart.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, smoothNormals, true,
                 "Generates smooth normals for every world-space captured draw that gets no normals from "
                 "rtx.worldSpaceCapture.normalOutput, as rtx.smoothNormalsTextures does for single textures. Without them such "
                 "a draw is shaded with its face normals and looks faceted. Faces are weighted by their angle at the vertex, "
                 "and edges sharper than 60 degrees stay hard. The normals are generated when the captured vertices change, and a "
                 "kept capture reuses them. Turn it off for the face normals.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, smoothNormalsUprightFacesYield, false,
                 "Generated normals of world-space captured draws: where upright faces share a vertex with other faces across "
                 "an edge sharper than 60 degrees, the vertex takes the normal of the other faces alone instead of the mean of "
                 "all. Meant for ground tiles with vertical strips at their edges, whose shared vertices would otherwise shade "
                 "the ground darker or brighter along every tile edge.");
      RTX_OPTION("rtx.worldSpaceCapture", int, normalMapLayout, 0,
                 "The channels the normal maps of rtx.worldSpaceCapture.normalSamplers keep tangent-space X and Y in. "
                 "0: Red and green. 1: Alpha and green, as DXT5nm normal maps do.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, normalMapsFollowShader, false,
                 "Works out from each draw's shaders and mesh which way they take a normal map's X and Y, and turns the map "
                 "over where the game goes against the way the texture runs over the surface. Games mix the directions, even "
                 "between their own shaders. A draw whose direction cannot be proven gets no normal map, because a wrong "
                 "direction lights bumps from the wrong side. Off: every normal map is used as it is.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, solidFadingObjects, false,
                 "Keeps an object solid while the game fades it out with a blended draw, such as a tree close to the camera, "
                 "and cuts it away as the fade goes on. As a see-through layer it takes its light from its surroundings and can "
                 "turn into a dark smear at night. Applies to draws that write depth and whose opacity is the vertex shader "
                 "output their own kill tests. Needs rtx.worldSpaceCapture.opacitySamplers to be set. With "
                 "rtx.worldSpaceCapture.sceneCopyPaint, a painted object that the game fades by mixing in a copy of the scene "
                 "also stays solid, and is cut away once less than half of it is there.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, emissiveSamplers, "",
                 "Comma-separated pixel shader sampler names that hold a self-illumination map, in order of preference. The "
                 "texture's color times rtx.worldSpaceCapture.emissiveIntensity is the draw's emitted light.");
      RTX_OPTION("rtx.worldSpaceCapture", float, emissiveIntensity, 1.f,
                 "The emissive intensity of the self-illumination maps of rtx.worldSpaceCapture.emissiveSamplers. With "
                 "rtx.materialProbe.measureEmission it scales the measured emission instead, and is the game's calibration "
                 "factor from its output units to the path tracer's.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, emissiveColorConstants, "",
                 "Comma-separated names of the pixel shader constant that a game multiplies the self-illumination map of "
                 "rtx.worldSpaceCapture.emissiveSamplers by, in order of preference. A draw whose shader has one emits its "
                 "texture where the map marks it, in the colour and the strength of that constant, times "
                 "rtx.worldSpaceCapture.emissiveIntensity. The value is exact and there at once, so lamps that pulse, are far "
                 "away or stand in bright light glow as in the game, and nothing is measured for them. Shaders without such a "
                 "constant follow rtx.materialProbe.measureEmission.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, glossSamplers, "",
                 "Comma-separated pixel shader sampler names that hold a gloss or smoothness map, in order of preference. The "
                 "texture becomes the draw's roughness map, read as one minus its red channel.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, glossInAlpha, false,
                 "The textures of rtx.worldSpaceCapture.glossSamplers hold the specular colour in RGB and the gloss in "
                 "alpha, as specular maps of many shader games do. They are then repacked once per texture so that the "
                 "gloss becomes the smoothness and the brightest specular channel the specular level that "
                 "rtx.worldSpaceCapture.specularMetalStrength reads.");
      RTX_OPTION("rtx.worldSpaceCapture", float, specularMetalStrength, 0.f,
                 "How strongly a bright specular level makes a surface metallic, from 0 to 1, for gloss maps repacked by "
                 "rtx.worldSpaceCapture.glossInAlpha. In specular-colour content metals have a high specular level and "
                 "dielectrics a low one. 0 keeps every surface dielectric.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, captureVertexColor, false,
                 "Takes the vertex color a world-space captured draw's vertex shader writes, also when a pixel shader is bound. "
                 "Turn it on for games that keep the colors of plain surfaces in their vertices, such as a brick's color.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, vertexColorFromShader, false,
                 "Multiplies a captured draw's color and opacity by its vertex colors where its pixel shader multiplies the "
                 "surface by them. Each shader is tested by evaluating it. Painted ground then keeps its tint, also when it is "
                 "baked, and smoke, dust and other sheets that fade through their vertices keep their soft edges. Surfaces without "
                 "a texture take the color and the soft edges of their vertices the same way. A constant color that the "
                 "vertex colors mix into the surface, such as the color of a person's hair, is applied too. Vertex colors "
                 "with another use, such as the weights of blended ground textures, are left alone, which "
                 "rtx.worldSpaceCapture.captureVertexColor does not do.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, vertexFades, false,
                 "With rtx.worldSpaceCapture.vertexColorFromShader: also takes a fade that a game's vertex shader works out for each "
                 "vertex and hands on beside the vertex colour, for example light beams and glows that grow faint where they are "
                 "seen edge on. Without it such a beam shows with hard edges and the same strength everywhere. A fade that follows "
                 "the view is worked out again while the camera moves, so its surface is captured anew in those frames.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, opacityFromShader, false,
                 "Gives a captured draw that is blended or alpha tested the opacity its pixel shader's constants set, on top of "
                 "its texture's and vertices' alpha. Without it, dust, smoke and fading objects that a game draws at a few "
                 "percent show at full strength. Glowing sprites whose shader fades their color by the texture's alpha itself, "
                 "such as fire and sparks, also take their opacity from there. Without it they show as flat squares.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, renderedPictures, false,
                 "Shows a picture that the game renders itself on the surface it draws it on, such as the screen of a computer or "
                 "a hand-held device. Without it such a screen stays empty. Surfaces that read a copy of the scene or a "
                 "reflection by their place on the screen are left alone.");
      // Whether a capture stores the vertex colors for any of the options that read them.
      static bool keepsVertexColor() { return captureVertexColor() || recoverLitMaterials() || vertexColorFromShader(); }
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipAlbedoLessDraws, false,
                 "Leaves out of ray tracing the world-space captured draws whose pixel shader samples textures but names none of "
                 "rtx.worldSpaceCapture.albedoSamplers, as depth, normal or occlusion prepasses. Keep it off for games that color "
                 "untextured surfaces from shader constants.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, unprojectConstants, "",
                 "Comma-separated vertex shader constant names that mark effect shaders, such as billboards and particles, whose "
                 "vertex shader also uses the camera for screen offsets or fading. A draw whose vertex shader has one of them is not "
                 "replayed. Its own output is turned back into world space with the main camera instead.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, relativeClipMatrices, false,
                 "Ray traces vertex shader draws that no camera constant places, when one of their four-register matrices is "
                 "the main camera times a transform, as the clip matrix of an engine that draws positions relative to the camera "
                 "is. The replay uses that transform instead of the matrix, so it writes world positions. A draw with its own "
                 "depth range, such as a sky or a view model, stays raster, and so does a draw outside the scene's viewport. "
                 "Multiplying blends that write no depth, such as drop shadows, are left out, since the path tracer casts its own "
                 "shadows. Turn it on when the log shows many draws as \"no named camera constant\".");
      RTX_OPTION("rtx.worldSpaceCapture", int, unprojectedCapture, 0,
                 "Places draws by unprojecting the vertex shader's own clip position with the frame camera, instead of replaying "
                 "the shader with replaced constants. 0: Off. 1: Fallback, for draws that would stay raster because no rule "
                 "placed them, when their position is a perspective projection of the scene's: they are captured with the "
                 "game's own constants and unprojected with the frame camera, which while the camera moves must be one a draw "
                 "of this frame resolved. Draws without such a camera, draws that are not depth tested, screen-space passes, draws outside the scene's "
                 "viewport and draws whose clip matrix is another view's or a light's stay raster. Vertices the shader hides "
                 "are not found in this mode. 2: Cross-check, for draws that a rule placed: the capture report compares their "
                 "placement with the unprojected one per vertex shader, and nothing drawn changes.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, translucentBlends, false,
                 "Renders untextured world-space captured draws that blend over the scene by their source alpha (an alpha or a "
                 "premultiplied blend) and write no depth, such as window panes, as thin glass instead of an opaque surface in "
                 "the neutral colour. The glass lets 1 minus the draw's output alpha through, which rtx.materialProbe measures "
                 "per shader pair from the draw itself; until it is measured, or without the probe, the draw keeps its opaque "
                 "material, so it never flashes clear at load. A draw measured at 95% opacity or more keeps its opaque material. Textured blended draws keep their blended "
                 "material, whose opacity is the texture's alpha, and multiplying and additive blends are not changed.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, constantSheetOpacity, false,
                 "Reads the opacity of sheets blended over the scene, such as window panes, from each draw's own shader constants "
                 "when the shader gives the whole sheet one alpha. Without it an untextured sheet takes one measured opacity per "
                 "shader pair, so panes with different opacities all change together, and a textured one takes its texture's "
                 "alpha, which the game does not use there. Needs no measurement. Works only with "
                 "rtx.worldSpaceCapture.translucentBlends.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, flatPaintOutlines, false,
                 "Gives world-space captured draws that paint one constant colour inside the outline of a texture's alpha, such as "
                 "eyelashes, that colour and that outline. Without it such a draw has no colour texture, so its solid pass takes the "
                 "neutral colour and its blended pass becomes an even pane of glass. Only draws with an alpha test or an alpha "
                 "blend are changed.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, cubeMapMirrors, false,
                 "Shows world-space captured draws whose whole colour is a cube map read along the reflected view direction, such as "
                 "mirrors, as real mirrors. Without it such a draw has no colour texture and takes the neutral colour with the "
                 "default roughness. Surfaces that only add such a reflection to a colour of their own are not changed.");
      RTX_OPTION("rtx.worldSpaceCapture", float, unlitColorIntensity, 0.f,
                 "Above 0, solid world-space captured draws that a game paints in one plain colour without any light on them, "
                 "such as a backdrop behind windows, glow in that colour with this emissive intensity and take no light. "
                 "Raise it until such a surface looks as bright as in the original game. 0 keeps them as lit surfaces, which "
                 "daylight can make far too bright. Blended draws are not changed, and draws with a texture only with "
                 "rtx.worldSpaceCapture.unlitTextures.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, unlitTextures, false,
                 "With rtx.worldSpaceCapture.unlitColorIntensity above 0: solid world-space captured draws that a game shows with "
                 "their texture or their vertex colours alone, without any light on them, glow in those colours and take no "
                 "light. These are for example bright window panels, light bulbs, neon tubes and screens. Without it they are "
                 "ordinary surfaces, so a bright window panel looks like a white wall that the room's lamps shine on. Leave it "
                 "off for a game that stores the light of its levels in the vertex colours of such draws.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, unlitFirstPersonLayers, false,
                 "With rtx.worldSpaceCapture.unlitTextures: see-through layers on held objects that a game shows with their "
                 "texture alone, without any light on them, glow in their colours too. These are for example the crosshair and "
                 "the dark rim inside a scope. Without it they are lit surfaces, so a crosshair is dark at night and pale next "
                 "to a glowing picture. Only layers with an ordinary alpha blend change, and only on objects that the game "
                 "draws with a field of view of their own.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, unlitBrightLayers, false,
                 "With rtx.worldSpaceCapture.unlitTextures: see-through layers in the world that a game shows with their texture "
                 "alone, without any light on them, glow in their colours too when the game strengthens the texture to more than "
                 "full brightness. These are for example neon tubes, rows of running lights and energy beams. Without it they are "
                 "lit surfaces, so a neon sign is dark at night. Dust, smoke and other layers that are not strengthened stay lit "
                 "by the lights around them. Layers whose light is added to the picture glow with or without it, and with it "
                 "they do so in the colour and the strength the game gives their texture, up to full brightness.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, brightenedLayers, false,
                 "See-through layers in the world whose shader adds a constant colour to their texture get that colour too, up to "
                 "white, and are lit as before. This is for example rain, which a game brightens by the light of the weather. "
                 "Without it such a layer has only the texture's own colour, so raindrops are grey and hard to see by day. Only "
                 "layers with an ordinary alpha blend change.");
      RTX_OPTION("rtx.worldSpaceCapture", float, materialGlowIntensity, 0.f,
                 "Above 0, solid world-space captured draws glow in the emissive colour of Direct3D's material state "
                 "(IDirect3DDevice9::SetMaterial), with this emissive intensity where that colour is 1. The surface emits its "
                 "texture in that colour and is lit as before. A game or its proxy sets the state for surfaces with a glow of "
                 "their own, such as light bulbs, wall lamps and neon signs, whose shader adds the glow to the light in the "
                 "room, where it cannot be told apart. 0 does not read the state.");
      RTX_OPTION("rtx.worldSpaceCapture", float, clearColorIntensity, 0.f,
                 "Above 0, camera rays that leave the scene show the colour the game cleared its picture to, with this emissive "
                 "intensity, while the game draws no sky, as in rooms. Many games clear a room's picture to its fog colour and "
                 "match the backdrops behind its windows to it. Use the same value as for "
                 "rtx.worldSpaceCapture.unlitColorIntensity. The light the sky, the sun and the moon give to surfaces does not "
                 "change. 0 always shows the sky.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, sceneCopyGlass, false,
                 "Renders world-space captured draws whose shader mixes a copy of the scene into a plain colour, such as drinking "
                 "glasses, bottles and floating markers, as thin tinted glass. The game draws them solid, so without this they are "
                 "solid objects in a neutral colour. How much shows through and the tint are read from the shader and the draw's "
                 "constants. Surfaces that mix by a share that changes from pixel to pixel, such as the sea, are not changed; see "
                 "rtx.worldSpaceCapture.sceneCopyWater.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, sceneCopyWater, false,
                 "Renders world-space captured draws whose shader reads a copy of the scene bent by the texels of another texture, "
                 "such as the sea, ponds and pools, as a clear body of water that the path tracer refracts and darkens with depth. "
                 "The game draws them solid, so without this they are solid surfaces in a neutral colour. The water's look comes "
                 "from rtx.worldSpaceCapture.waterTransmittanceColor and waterTransmittanceDistance, and its "
                 "ripples from the game's own normal map (rtx.worldSpaceCapture.waterNormalStrength). Water the game fades out at the "
                 "shore by an alpha blend is water up to its edge. The material probe does not measure water.");
      RTX_OPTION("rtx.worldSpaceCapture", float, waterNormalStrength, 0.5f,
                 "How strongly the ripples of water found by rtx.worldSpaceCapture.sceneCopyWater bend its surface, from 0 (flat) "
                 "to 2. The ripples come from the normal map the game's water shader bends its copy of the scene with. The "
                 "slopes of the map are multiplied by this value; games often scale them down and add two of them, so 0.5 "
                 "is close to what such a shader shows.");
      RTX_OPTION("rtx.worldSpaceCapture", Vector3, waterTransmittanceColor, Vector3(0.55f, 0.75f, 0.75f),
                 "The share of each colour of light that water found by rtx.worldSpaceCapture.sceneCopyWater keeps over "
                 "rtx.worldSpaceCapture.waterTransmittanceDistance. Lower values make deep water darker; red lower than green "
                 "and blue gives the blue-green of sea water. Each channel from 0.02 to 1.");
      RTX_OPTION("rtx.worldSpaceCapture", float, waterTransmittanceDistance, 2.f,
                 "The depth in meters at which water found by rtx.worldSpaceCapture.sceneCopyWater keeps "
                 "rtx.worldSpaceCapture.waterTransmittanceColor of the light. Larger values make clearer water. Respects "
                 "rtx.sceneScale.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, waterColorConstants, "",
                 "Comma-separated pixel shader constant names that hold the colour of the water itself, such as one for shallow and "
                 "one for deep water. Water found by rtx.worldSpaceCapture.sceneCopyWater then has their mean as a milky layer that "
                 "takes the light of the scene, over the clear water below. The water of rivers and ponds looks murky and not "
                 "black where the ground is out of sight. Needs rtx.worldSpaceCapture.waterColorShareConstant as well.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, waterColorShareConstant, "",
                 "The pixel shader constant that holds how much of rtx.worldSpaceCapture.waterColorConstants covers what lies below "
                 "the water, from 0 to 1, as a name and a component, for example 'Amounts.z'. Water whose shader has no such "
                 "constant stays clear.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, waterWithoutWalls, false,
                 "Leaves out the upright walls that hang from the edges of a level water surface found by "
                 "rtx.worldSpaceCapture.sceneCopyWater. Games close the edges of distant water with them, and the path tracer "
                 "shows them as thin bright lines across a lake. Leave it off for games whose open tanks of water show their sides.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, sceneCopyPaint, false,
                 "Renders world-space captured draws whose shader mixes a copy of the scene into a painted and lit surface, such "
                 "as lamp shades and objects that fade out, as see-through by the share the draw's constants give. The game draws "
                 "them solid, so without this they are solid. A share of 95% or more of the surface's own colour stays solid.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, litPremultipliedLayers, false,
                 "Shows textured world-space captured draws with a premultiplied blend (one, inverse source alpha) as painted "
                 "layers that are lit by the scene, instead of surfaces that give off light. Without it every premultiplied blend "
                 "counts as a glow, so roads and ground paint blended over the terrain shine at night. Only draws that write "
                 "no depth, whose alpha comes from their textures and whose colour also reads another texture, such as a light "
                 "or shadow map, are changed. Additive blends keep their glow.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, paintedLayersAsDecals, false,
                 "Traces painted ground layers with the surface below them: the layers "
                 "rtx.worldSpaceCapture.litPremultipliedLayers lights, and alpha blended passes of baked ground. Off, they are "
                 "see-through surfaces, and the ground right below them can be missing where both lie in one plane. A layer "
                 "whose outline is the alpha of its colour texture becomes a decal. A layer that is baked, or whose shader makes "
                 "the outline from several textures, is not traced itself when an opaque draw lies in its plane: that surface "
                 "shows, with the layer's paint wherever the ground bake holds it. Such layers then stay in the bake also with "
                 "rtx.materialProbe.groundNeedsOpaqueBase. An alpha blended layer over the opaque pass of a ground mesh follows "
                 "the same rule also while that ground is not baked, and is never traced as a particle.");
      // rtx.worldSpaceCapture.shaderLayers. The renderer reads it too, before a D3D9 device exists.
      static bool shaderLayers() { return RtxOptions::ShaderLayers::shaderLayers(); }
      static bool layersFromVertexWeights() { return shaderLayers() && RtxOptions::ShaderLayers::layersFromVertexWeights(); }
      RTX_OPTION("rtx.worldSpaceCapture", bool, logShaderLayers, false,
                 "Logs every pixel shader rtx.worldSpaceCapture.shaderLayers reads once, with its mix or the reason it has none, "
                 "and every 300 frames a count of the draws by the way they are shown.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, checkShaderLayerKeys, false,
                 "Diagnostic for rtx.worldSpaceCapture.shaderLayers: each time a draw reuses a stored mix or texture coordinate "
                 "map, it is worked out again from the draw's own constants and any difference is logged. Every such draw then costs as "
                 "much as a new one. Use it to check that the stored results are keyed by everything they depend on.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, checkCapturePlans, false,
                 "Diagnostic: works out again, for every draw while rtx.worldSpaceCapture.enable is on, what the capture remembers "
                 "of its shaders, such as which registers hold the camera and which textures cut the surface, and logs every "
                 "difference with a count every 300 frames. Slow. Use it to check that nothing is remembered wrongly after a change "
                 "to the names in the capture's options.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, textureRolesFromShader, false,
                 "Finds which texture is a world-space captured surface's colour from its pixel shader's instructions, where they "
                 "prove it, so the surface shows that texture from its first frame. Such a surface is no longer measured for its "
                 "colour by rtx.materialProbe.enable, only for its opacity and emission. A surface whose shader leaves the choice "
                 "open is measured as before. Needs rtx.materialProbe.enable and rtx.worldSpaceCapture.autoDetect. See "
                 "documentation/ShaderTextureRoles.md.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, checkTextureRoles, false,
                 "Diagnostic for rtx.worldSpaceCapture.textureRolesFromShader: measures the surfaces it finds a colour texture for as "
                 "well and logs every surface whose measured texture is another one, with a count every 300 frames. The texture "
                 "found from the shader stays in use. Costs as much as measuring every surface.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, orderCoplanarSurfaces, false,
                 "Shows opaque world-space captured surfaces that lie in the same plane in the game's order: a surface the game "
                 "draws with a depth bias towards the camera, such as a road, and the later of two opaque ground surfaces in one "
                 "plane are raised by a few millimetres. Without it, which of the two shows is left to chance and can flicker.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, rasterizeBlendedEffects, false,
                 "Keeps alpha-blended vertex shader draws that write no depth and whose vertex shader has no "
                 "rtx.worldSpaceCapture.worldToViewConstant as raster draws instead of ray tracing them. These are mostly particles, "
                 "smoke and sparks placed through a combined object-to-projection matrix. Ray tracing hundreds of these layered "
                 "quads each frame is slow, and they look the same rasterized. Mesh layers drawn with the world-to-view constant "
                 "and sky draws (sky textures, or a viewport at the sky depth threshold) stay ray traced.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, shadowPassKeepsObjects, false,
                 "Keeps ray traced objects in the scene while the game still draws their mesh into a shadow map, even "
                 "after the game culls them from the camera's view. Walls and roofs behind the camera then keep blocking "
                 "sunlight indoors. A shadow-map draw writes depth with its color writes off, or into a square or small "
                 "render target. Kept objects that do not change cost memory but no per-frame rebuilds.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, objectToViewConstants, "",
                 "Comma-separated vertex shader constant names that hold an object's world-to-view matrix, such as a combined "
                 "world-view matrix that the shader multiplies by a projection listed in the camera constants. The replay "
                 "divides the camera's world-to-view out of them, so these draws land in world space instead of following the "
                 "camera. The draw's own world-to-view constant is used when it has one, otherwise the frame's main camera.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, autoCategories, false,
                 "Categorizes vertex shader draws whose texture has no category of its own from their render state. A textured "
                 "draw with a perspective matrix but no depth test, or with an orthographic matrix, is UI, and so is one without a "
                 "depth test whose vertex shader's constant table names no matrix at all. A draw with additive "
                 "blending and no depth write is a particle. A draw with alpha blending, no depth write and a depth bias is a decal. "
                 "A draw whose object matrix (rtx.worldSpaceCapture.objectToWorldConstant) follows the camera is sky. Texture "
                 "categories set by hand always win.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, farPlaneSky, false,
                 "With rtx.worldSpaceCapture.autoCategories, a draw whose vertex shader puts every vertex on the far plane is also "
                 "sky. Turn it on when the game's sky dome, clouds or moon stand in the ray traced scene while the camera moves, "
                 "where they show as shapes in the sky and block the light of the sun and the moon.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, boolGatedConstants, "",
                 "Comma-separated pairs 'constant:bool' of vertex shader constant names. The float constant counts toward a draw's "
                 "identity only while the bool constant is set, as bone matrices a shader reads only when its skinning bool is on. "
                 "Without it, a static mesh drawn with a shader that can skin changes identity whenever any character animates.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, cameraResiduals, false,
                 "Replaces camera constants with what is left after dividing out the main camera instead of with identity, so "
                 "effects that bake an object's transform into their camera constants keep it. Turn it on only for games that "
                 "do that: the main camera comes from earlier draws, so a camera that moves far between frames shifts objects.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, autoTagTextures, false,
                 "Adds the texture of each draw rtx.worldSpaceCapture.autoCategories classifies to the matching texture list "
                 "(UI, particle, sky or decal) in the layer the texture menu edits, so the tags show in the menu, apply to every "
                 "draw of the texture and can be saved. A texture that already has a tag or a removal in any list is left alone.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, objectToWorldConstant, "",
                 "The vertex shader constant that holds the object-to-world matrix, for rtx.worldSpaceCapture.autoCategories. A "
                 "draw whose object sits at the camera position, as a sky dome that moves with the camera does, is taken as sky.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipUnplannedDraws, false,
                 "Drops vertex shader draws that world-space capture cannot place, instead of drawing them over the ray traced "
                 "image. These are mostly full-screen post-processing passes, such as bloom or color grading, that read render "
                 "targets Remix does not fill. Draws with a UI texture are kept, so tag HUD textures as UI before turning this on.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipWindowViews, false,
                 "Leaves out of ray tracing the draws of a planar mirror or portal view, which show the scene again inside a "
                 "small part of the picture. Without it that second drawing of the room is placed in the world too, with "
                 "whatever the game changes for it, such as walls at full height. A draw counts as one when its vertex shader "
                 "is used with user clip planes of which at least three go through the eye, the sides of the window, and at "
                 "least one does not, the mirror's own plane. A single clip plane, as a water reflection uses, is not enough. "
                 "The mirror then shows only its own surface.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipUnreadTargets, false,
                 "Leaves out the game's raster draws into render targets whose contents nothing uses, such as shadow maps and "
                 "reflection views that only the game's own shading of ray traced surfaces reads. A target counts as unused when, "
                 "for a whole second, no draw drawn as raster samples it, no ray traced material takes its picture, and the game "
                 "neither copies nor reads it back. Only targets smaller than the back buffer that the game clears in full every "
                 "frame before drawing into them qualify. When a use appears, the target shows its cleared contents for one frame "
                 "and is drawn again from the next. Saves the GPU time of those draws.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, captureWithoutPixels, false,
                 "Runs captured scene draws without pixel work. A ray traced draw whose vertex shader writes the capture is still "
                 "drawn as raster so that the shader runs, and before the ray traced image is injected its colour goes into the "
                 "picture that the ray traced image then replaces. Such a draw runs with the rasterizer off, or with only its colour "
                 "writes off while something uses the depth it writes, such as later raster draws, an occlusion query or "
                 "rtx.depthCheck. The capture is unchanged. A draw qualifies only when its picture took the ray traced image in "
                 "each of the last 8 frames, nothing read the picture before the injection, and the draw writes no other colour "
                 "target. An image that the game only brings into that picture, as it does with a scene image and full-screen "
                 "passes, counts as the picture. The textures such draws sample then count as unused for "
                 "rtx.worldSpaceCapture.skipUnreadTargets. "
                 "Saves the GPU time of the game's own shading of ray traced surfaces.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipReplacedRaster, false,
                 "With rtx.worldSpaceCapture.captureWithoutPixels: also leaves out the draws that are not ray traced but go into a "
                 "picture that the ray traced image replaces, such as the game's sky, its glow and the full-screen passes that "
                 "bring the scene into the picture. A draw whose depth something uses, one inside an occlusion query and one the "
                 "material probe measures are still drawn. When ray tracing stops, as in a menu, one or two frames can show the "
                 "picture without them. Saves the GPU time of those draws.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, gameScreenEffects, false,
                 "Lets the game's own full-screen effects, such as tints, blurs and fades, work on the ray traced image. The image "
                 "goes into the picture the game draws its scene into before the game reads that picture, instead of over "
                 "everything the game drew before its interface. A picture the game saves of its scene, as for the background "
                 "of a menu, then holds the ray traced image too, and what the game draws in front of such a picture, such as a "
                 "lock or a terminal, is drawn by the game itself. Needs a game that draws its scene into a render target "
                 "before the screen. The game's own colour grading then also changes the image.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, objectsOverLivePicture, false,
                 "With rtx.worldSpaceCapture.gameScreenEffects: ray traces an object that the game draws in front of a picture "
                 "of its scene, such as a device in the player's hands, together with that scene. This needs a game or mod that "
                 "draws the scene anew in every frame behind the object. After two such frames in a row the object counts as "
                 "part of the scene, and the ray traced image goes in once the object is drawn. An object in front of a "
                 "picture that the game saved once, as in most menus, is still drawn by the game itself.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, rasterOnlyUi, false,
                 "Keeps scene geometry from being drawn as raster over the ray traced image, so only the UI goes on top of it. "
                 "The automatic UI test (rtx.worldSpaceCapture.autoCategories) then takes a draw for UI only when it tests no "
                 "depth and its vertex shader, run on the CPU for a few probe positions, puts them in screen space: their clip w "
                 "does not change with the position. A perspective draw is never UI, so a sky, halo or fog layer drawn in the "
                 "middle of the scene no longer starts the UI early. A draw after the injection whose positions go through the "
                 "scene camera is dropped and counted as a defect instead of drawn over the image. Draws before the injection "
                 "are covered by rtx.worldSpaceCapture.unprojectedCapture and skipUnplannedDraws.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, untexturedUi, false,
                 "With rtx.worldSpaceCapture.rasterOnlyUi and rtx.worldSpaceCapture.autoCategories, also takes a draw "
                 "without a texture for UI, such as a light beam or a plain bar. The automatic UI test needs a texture, so"
                 " such a draw is covered by the ray traced image when it comes before the first textured UI draw. It "
                 "counts when it is blended, uses neither depth nor stencil, is placed on the screen by its own vertex "
                 "shader, leaves a part of the screen free, and no draw through the scene camera comes after it. A new "
                 "kind of draw is watched for one frame first, so it shows one frame late. A draw taken for UI too early "
                 "would put the game's own picture over the ray traced one.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipRepeatPasses, false,
                 "Ray traces only the first pass of a mesh when a game draws it several times per frame. A world-space captured draw "
                 "that writes no depth or tests depth with less-equal or equal, blended or not, and draws a mesh range already ray "
                 "traced this frame at the same placement and with the same first bones stays a raster draw. "
                 "Enable for games that shade each mesh in more than one opaque pass, which otherwise gives duplicate, flickering geometry. "
                 "With auto-detection, normal-only lighting passes are separated from a matching later diffuse multiply pass, "
                 "which supplies the opaque ray-traced material. Additive normal-lighting duplicates are suppressed.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipSoftEdgePasses, false,
                 "Leaves out the second, blended pass with which a game softens the edges of a cut-out mesh, such as a tree card "
                 "it first draws solid with an alpha test. Ray traced, both passes lie in exactly the same place, and which of "
                 "them a ray meets first can change from frame to frame, so the mesh can flash or vanish while the camera "
                 "turns. Applies to a blended pass without depth writes that draws the same mesh with the same vertex shader, "
                 "constants and textures as a solid cut-out pass of this frame, with the texture of that cut as its opacity. "
                 "Every other layer is kept. Needs rtx.worldSpaceCapture.opacitySamplers to be set.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, replaceTableCopies, false,
                 "Shows replacement models for meshes a game draws several copies of in one draw, such as trees, bushes and flowers "
                 "whose vertex shader looks up each copy's place in a table. Every copy gets the model of its mesh, placed, turned "
                 "and scaled as the game places the copy, and the model leaves with the copy. The game's own copies are then "
                 "neither captured nor built for ray tracing, and all copies of a model share one acceleration structure. A mod "
                 "replaces a copy by the mesh hashes that rtx.worldSpaceCapture.logTableCopies logs: the one of the mesh with its "
                 "colour texture is looked up first, then the one of the mesh with any texture. The models stand still, so they do "
                 "not sway in the wind. A draw with a copy that has no replacement is shown as the game draws it, and so is a copy "
                 "with a part that has none, such as the leaves of a tree in another season. Games that place such copies relative "
                 "to the camera also need rtx.worldSpaceCapture.relativeClipMatrices.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, placeMeshReplacements, false,
                 "Shows mesh replacements of a mod where the game draws the object: moved, turned and scaled as the game's own mesh, "
                 "with their lights. The place is worked out from the vertex shader and its constants, also for objects a game "
                 "draws as many instances in one draw. Without this option a replacement of a captured mesh stands at the world's "
                 "origin, so a mod whose replacements are modeled at their place in the world needs it off. A mesh whose parts "
                 "move apart, by bones, blend shapes or a shader that bends it, keeps the game's look, but a plant that sways in the "
                 "wind can have a model, which stands still. Games that draw such meshes "
                 "relative to the camera also need rtx.worldSpaceCapture.relativeClipMatrices.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, keepEveryCopy, false,
                 "Keeps the captured vertices of every copy of a mesh for the next frame, not only of the last copy drawn. "
                 "Copies of one mesh, such as the chairs of a room, share one slot. Without this option only the last copy "
                 "drawn finds its vertices in the next frame, and every other copy is captured again although nothing changed. "
                 "With it each copy keeps its own vertices, found by the draw's inputs. A copy whose camera-relative fit fails "
                 "takes the vertices of the copy drawn last. Saves processor and graphics card time; the picture stays the same.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, reuseUnmovedCaptures, false,
                 "Keeps the last captured vertices of a draw whose constants changed only in registers that move none of the "
                 "captured outputs, such as a camera position that feeds only fog or a reflection. Before such a draw is "
                 "captured again, its vertex shader runs on the processor for a few of its vertices, once with the constants "
                 "the kept vertices were captured with and once with the current ones, and the first time a mesh shows a set "
                 "of changed registers, for all its vertices. When the position, the captured texture coordinate, normal and "
                 "colour agree, the kept vertices stay, and the draw keeps its identity, so neither the capture nor a ray "
                 "tracing structure update runs. Saves graphics card time while the camera moves, and costs processor time on "
                 "the first frames that see a mesh. Draws of shaders with flow control or texture reads are always captured "
                 "again, and so are draws whose changed registers the shader may read through a per-vertex index, such as bone "
                 "matrices. A shader whose check (rtx.worldSpaceCapture.reuseUnmovedCheckInterval) once found a difference is "
                 "always captured again from then on.");
      RTX_OPTION("rtx.worldSpaceCapture", int, reuseUnmovedCheckInterval, 0,
                 "With rtx.worldSpaceCapture.reuseUnmovedCaptures: every this many draws that would keep their vertices, one is "
                 "captured again instead, and the same processor test runs again on up to 512 of its vertices. It does not "
                 "compare with the new capture. Draws whose test finds a moved output are counted, the first 20 are logged as "
                 "[CaptureReuse] check, and their shader keeps no vertices from then on. 0 turns the check off.");
      RTX_OPTION("rtx.worldSpaceCapture", int, reuseUnmovedChecksPerFrame, 0,
                 "With rtx.worldSpaceCapture.reuseUnmovedCheckInterval: the most of those checks that run in one frame. A check "
                 "runs the vertex shader on the processor for up to 512 vertices twice, and while the camera moves many draws "
                 "keep their vertices, so several checks can fall into one frame. Set it when checks cause uneven frame "
                 "times. Checks past this number wait for later frames, so the checks still cover about one kept draw in every "
                 "interval. 0 runs every check in the frame it falls due.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, reuseLightingInstructions, false,
                 "With rtx.worldSpaceCapture.reuseUnmovedCaptures: also tests draws whose vertex shader uses the lighting "
                 "instructions lit or dst, which many shaders use for fog or a highlight. Without it such draws are captured "
                 "again whenever a register changes.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, reuseReachedRegisters, false,
                 "For a shader that reads registers through a per-vertex index, such as bone matrices or a table of placed "
                 "copies, finds once per mesh which registers its drawn vertices actually reach. With "
                 "rtx.worldSpaceCapture.hashCapturedConstantsOnly, a register that no captured output of the mesh reads, such as "
                 "a fog colour or another mesh's place in the table, then no longer counts as a change, so the draw keeps its "
                 "vertices. With rtx.worldSpaceCapture.reuseUnmovedCaptures, a changed register outside the set is tested like "
                 "any other. Without it every changed register of such a shader captures the draw again, and so does it for "
                 "meshes whose vertex buffers the game refills, for draws of several instances, and for shaders whose index "
                 "comes from a constant.");
      RTX_OPTION_ARGS("rtx.worldSpaceCapture", float, reuseMovementPixels, 0.f,
                      "With rtx.worldSpaceCapture.reuseUnmovedCaptures and rtx.worldSpaceCapture.reuseReachedRegisters: keeps the "
                      "vertices of a draw that moves by less than this many pixels of the game's picture since it was captured, "
                      "such as a tree swaying in a light wind or a person standing still. This applies to "
                      "shaders that read registers through a per-vertex index, whose draws are otherwise captured again whenever "
                      "a register that moves them changes. The movement is measured on the processor on a few vertices for each "
                      "set of registers the mesh reads, against the constants of the capture, so small movements do not add up. "
                      "Higher values capture less often and show the movement in larger steps. 0 captures every movement.",
                      args.minValue = 0.f, args.maxValue = 8.f);
      RTX_OPTION("rtx.worldSpaceCapture", bool, reuseUnsampledCoordinates, false,
                 "With rtx.worldSpaceCapture.reuseUnmovedCaptures: leaves the captured texture coordinate out of the test when "
                 "the draw's pixel shader samples no flat or volume texture with a coordinate the capture proved, as a mirror "
                 "that reads only a cube map by a reflected view direction does. Such a coordinate often follows the camera "
                 "and is never used for a texture, so the draw keeps its vertices while the camera moves. A replacement "
                 "material with its own textures on such a draw keeps the coordinates of the kept capture.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, reuseRoundedPlacements, false,
                 "With rtx.worldSpaceCapture.reuseUnmovedCaptures: keeps the vertices of a draw whose rounded placement moved by "
                 "one rounding step and nothing else changed (1/256 of a world unit in position, 1/4096 in rotation and scale). "
                 "Far from the world's origin, where a camera position holds fewer decimals, the step in position grows with "
                 "the camera's distance: 0.02 units at 72,000 units. "
                 "A placement recomputed from the camera in every frame can cross a rounding step while the object stands "
                 "still. The kept vertices are compared with the placement they were captured with, so an object that "
                 "really moves is captured again within one step.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, reuseAcrossMaterialChanges, false,
                 "Keeps the captured vertices of a draw whose material or categories changed while its vertices, indices, "
                 "constants and capture selectors stayed the same, such as a mirror or a glass whose texture is redrawn "
                 "in every frame. The material and categories move no vertex, so the draw is drawn with its new material "
                 "on the vertices it already has. Its vertex shader, pixel shader and vertex lighting must still be the "
                 "same, so a draw whose pixel shader changes which outputs it reads is captured again.");
      RTX_OPTION("rtx.worldSpaceCapture", int, recapturesPerFrame, 0,
                 "With rtx.worldSpaceCapture.reuseUnmovedCaptures: the most draws per frame that are captured again because "
                 "their float constants alone changed. Past this number such a draw keeps its last vertices for one frame and "
                 "is captured in the next frame, whatever that frame's number. This spreads the captures, ray tracing "
                 "structure updates and normal passes of a frame in which the camera moved over the next frame, at the cost of "
                 "one frame of lag on those objects, such as a turning character or a card facing the camera. 0 captures "
                 "every such draw in the frame it changes.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipUnchangedDraws, false,
                 "Prepares a captured draw only when something it reads changed. An opaque draw whose buffers, shaders, "
                 "textures, render states, place and read constants equal the last frame's is matched with its object in "
                 "the ray tracing scene at once, without reading its material, vertices and constants again. Each such draw "
                 "is still prepared in full about once a second. Saves processor time in scenes with many still objects; the "
                 "picture stays the same. A second pass over a mesh that is not ray traced itself, such as the game's own light "
                 "on it, is left out in the same way. Other draws without depth writes, draws that sample a texture the game "
                 "renders and draws whose shader has more than one camera matrix are always prepared.");
      RTX_OPTION("rtx.worldSpaceCapture", int, skipUnchangedCheckInterval, 0,
                 "With rtx.worldSpaceCapture.skipUnchangedDraws: every this many draws that would be skipped, one is prepared "
                 "in full and compared with what the skip would have used. Draws that differ are counted, and the first 20 "
                 "are logged as [UnchangedDraws] check. Use it to look for a surface that stops changing when it should not. "
                 "0 turns the check off.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, logRecaptureRegisters, false,
                 "Diagnostic: every 300 frames, logs per vertex shader why world-space captured draws were captured again "
                 "instead of keeping their vertices, and for draws whose float constants alone changed, which registers "
                 "differed from the last frame's capture of the same draw and how often. Costs some processor time while on.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, poolCaptureBuffers, false,
                 "Reuses the graphics card buffers that captured vertices go into once nothing references them any more, "
                 "instead of making a new buffer for every capture. Buffers are kept in power-of-two sizes, as many as the "
                 "last frames used, so this keeps some extra video memory. Saves the processor time of making buffers when "
                 "many draws are captured again.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, singleCamera, false,
                 "Gives every world-space captured draw of a frame the same camera: the camera the most draws used in the previous "
                 "frame. World-space geometry does not depend on the camera, so this only keeps draws from being filed under a "
                 "second camera (a reflection or screen pass, say) when draw order changes. With shared camera constants, the "
                 "view comes from the value most draws share this frame, and only the projection from the previous frame's camera. "
                 "Without them, the ray traced view lags the game by one frame of camera movement.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipDistanceFog, false,
                 "Leaves blended passes that only add distance or height fog out of ray tracing. They are not drawn at all, so "
                 "set up the runtime's own fog in their place. A pass counts as fog when it writes no depth, samples no texture, and its colour and alpha come only "
                 "from shader constants and the world position, never from normals, texture coordinates or vertex colours. Each "
                 "pair of shaders it leaves out is logged once. Needs auto-detection of camera constants.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipDrawsThatAddNothing, false,
                 "Leaves additive draws out of ray tracing while their pixel shader constants make their colour black, such as the "
                 "beam of a searchlight that is switched off. The game draws them all the time and they change nothing in its "
                 "picture, while a ray traced one can show as a white shape.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, secondTextureTint, false,
                 "Multiplies a surface's colour by the average colour of a second texture where its pixel shader multiplies the "
                 "two, such as the colour of roof tiles laid over a grey texture. A texture that the shader adds to correct the "
                 "colour first, such as the map of a person's own skin tone, counts by its average as well. Only the surface's "
                 "own colour texture is ray traced otherwise, so such a surface is too bright or has lost its colour. The finer "
                 "pattern of these textures does not show. Light maps, shadow maps and masks are never used. Ground baked into "
                 "the terrain already holds both textures and does not change.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, logChangingConstants, false,
                 "Diagnostic: every 300 frames, logs which vertex shader constants of world-space captured draws changed since the "
                 "same draw in the previous frame, by name from the constant table. Use it to find constants that change the "
                 "geometry hash every frame and belong in the camera-dependent list. Costs CPU time while on.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, logMeshIdentity, false,
                 "Diagnostic: logs each world-space captured mesh at one placement once per record (one line per pass that draws it): its "
                 "shaders, material key, triangles and instances, world bounds, blend, alpha test, cull and depth states, and "
                 "where its colour comes from. The render thread logs the geometry hash of its instance under the same key, with "
                 "the colour the Geometry Hash debug view shows for it. Costs one read-back of the captured vertices per mesh.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, logTableCopies, false,
                 "Diagnostic: logs one line for every mesh and colour texture a game draws several copies of in one draw: the mesh "
                 "hashes a mod replaces it by (rtx.worldSpaceCapture.replaceTableCopies), with this texture and with any, its size, "
                 "its vertex shader and its textures. "
                 "Every 300 frames it also logs how many draws and copies were replaced, how many models stand in the scene, "
                 "and why other draws kept the game's own copies.");
      RTX_OPTION("rtx.worldSpaceCapture", uint32_t, reportIntervalFrames, 0,
                 "Diagnostic: every this many frames, logs per vertex shader how its world-space draws ended (captured, kept "
                 "vertices reused and how often while the camera moved, unchanged, dropped, raster) and why draws stayed raster "
                 "(no matrix fits, several fit, no main camera, viewport, non-primary render target, after the injection, "
                 "screen-space, no matrix reaching the position, and other draws by where they left and whether they were drawn "
                 "at all, with light-space passes named by data flow), the hidden-set rebuilds, the non-primary render target fallbacks per shader pair, and the ground bake's "
                 "decisions per cascade level. 0 logs nothing. Costs a little CPU time per draw while on.");
      RTX_OPTION("rtx.worldSpaceCapture", uint32_t, drawListIntervalFrames, 0,
                 "Diagnostic: every this many frames, writes one line per draw of one frame to draw-list.jsonl next to the log: "
                 "which draw, whether it was path traced, drawn raster or left out and where that was decided, and the material "
                 "it was given (colour texture stage, texture coordinate, vertex colour, normal map, alpha test, blending). A new "
                 "list replaces the last one. The listed frame prepares every draw anew. 0 writes nothing.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, logPairTextures, false,
                 "Diagnostic: logs once per vertex and pixel shader pair of a world-space captured draw what each sampled "
                 "stage holds (kind, size, format, render target or not), which stages reach the output colour and alpha, "
                 "and where the colour comes from, the emissive map the draw takes and the shader's sampler names. Use it to find a "
                 "render target or a mask read as a surface's colour, or why a glowing surface emits nothing.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, dumpMeshes, "",
                 "Diagnostic: writes the captured world-space triangles of the listed meshes once each, as Wavefront OBJ files "
                 "in the mesh-dumps folder next to the log. List hexadecimal surface keys or material keys, as the mesh "
                 "identity log prints them, separated by commas. A short (8-digit) value matches either half of a key. Each "
                 "value writes at most rtx.worldSpaceCapture.dumpMeshesPerKey meshes. Empty writes nothing. Costs one read-back "
                 "of the captured vertices per mesh.");
      RTX_OPTION("rtx.worldSpaceCapture", uint32_t, dumpMeshesPerKey, 8,
                 "Diagnostic: the most meshes each value of rtx.worldSpaceCapture.dumpMeshes writes. Raise it to dump every "
                 "mesh of a key over a whole run, such as all the chunks of a terrain; each mesh costs one read-back and one file.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, checkCaptures, false,
                 "Diagnostic: fills the captured vertices of sampled world-space captured draws with a marker, reads them back and "
                 "logs per vertex shader how many vertices the draw's indices use but the capture left unwritten, and how far the "
                 "captured positions land from the game's own positions on screen, in pixels. Each stream-instanced draw that is "
                 "sampled also logs its instance count, vertices per instance and buffer sizes. Checks the "
                 "first 4 draws of each vertex shader, then one in every 300. With "
                 "rtx.worldSpaceCapture.reportIntervalFrames, each capture report also sums the checks since the last report per "
                 "vertex shader. Costs a GPU readback per sampled draw while on.");
      RTX_OPTION("rtx.worldSpaceCapture", int, checkIntervalMoving, 0,
                 "With rtx.worldSpaceCapture.checkCaptures on: while the main camera moves, every this many moving draws of a "
                 "vertex shader one draw is checked, counted apart from the still draws, so a recording with little movement "
                 "still checks placement in motion. 0 samples moving draws like still ones.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, checkShaders, "",
                 "With rtx.worldSpaceCapture.checkCaptures on: vertex shader hashes in hexadecimal, separated by commas. Only "
                 "draws of these shaders are checked, and every one of them in every frame, so a fault that lasts a single frame "
                 "shows. Empty checks samples of all shaders.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, worldToViewConstant, "",
                 "The vertex shader constant that holds the world-to-view matrix, used as the ray tracing camera.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, viewToProjectionConstant, "",
                 "The vertex shader constant that holds the view-to-projection matrix, used as the ray tracing camera's projection.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, worldToProjectionConstant, "",
                 "The vertex shader constant that holds the combined world-to-projection matrix. "
                 "With the world-to-view constant it gives the projection for shaders without a view-to-projection constant.");
    };

    // Lights read from the pixel shader constants of a deferred renderer's light passes.
    struct ShaderLights {
      friend class ImGUI;
      RTX_OPTION("rtx.shaderLights", bool, vertexShaderLights, false,
                 "Extracts supported point lights from vertex-shader Lambert lighting and linear squared-distance falloff. "
                 "Coordinates must agree with captured world positions or the active view. Stripped shader names are supported. "
                 "Restart after enabling to capture the unlit vertex material color instead of baking the original vertex lighting.");
      RTX_OPTION("rtx.shaderLights", bool, pixelShaderLights, false,
                 "Extracts point lights from pixel shaders that light each pixel with Lambert lighting and a linear "
                 "squared-distance falloff from uniform light positions and colors. The surface position the pixel shader "
                 "reads is traced to the vertex shader output that writes it and must agree with captured world positions "
                 "or the active view. Turn it on for games that light the world per pixel instead of baking it.");
      RTX_OPTION("rtx.shaderLights", bool, enable, false,
                 "Reads configured pixel shader constants as point or directional lights for Remix. Light volumes provide a point light's position and range. "
                 "Use Replace Lighting Passes to remove the game's original deferred lighting image.");
      RTX_OPTION("rtx.shaderLights", bool, replacePasses, false,
                 "Removes original deferred lighting draws that read every named pass sampler, after a capture camera is available. "
                 "Enable with Shader Lights to replace the game's lighting with ray traced lighting. Unsupported ambient and projected-light effects are also removed.");
      RTX_OPTION("rtx.shaderLights", std::string, passSamplers, "",
                 "Comma-separated pixel shader sampler names that identify a deferred lighting pass. Every sampler must be read and bound to a render target. "
                 "Used by Replace Lighting Passes to leave HUD, particles and other raster draws alone.");
      RTX_OPTION("rtx.shaderLights", std::string, volumeTransformConstant, "",
                 "The pixel shader matrix that maps a position to a unit light volume centered at zero. Its inverse supplies the light's position and range. "
                 "Nonuniform volumes are approximated by a sphere with the largest radius.");
      RTX_OPTION("rtx.shaderLights", std::string, volumeTransformColumns, "",
                 "Three comma-separated pixel shader float4 constant names holding the columns of a position-to-unit-light transform. "
                 "Used when the light volume is supplied as separate vectors instead of Volume Transform Constant.");
      RTX_OPTION("rtx.shaderLights", std::string, directionConstant, "",
                 "The pixel shader constant holding the vector toward a directional light. It becomes a distant light when no light volume is present.");
      RTX_OPTION("rtx.shaderLights", bool, viewSpace, false,
                 "Light positions, directions and volume transforms use view coordinates. Converts them through the active capture camera to match the scene.");
      RTX_OPTION("rtx.shaderLights", std::string, positionConstant, "",
                 "The pixel shader constant that holds the light's world position in xyz.");
      RTX_OPTION("rtx.shaderLights", std::string, colorConstant, "",
                 "The pixel shader constant that holds the light's color in rgb, as the shader multiplies it into the lighting.");
      RTX_OPTION("rtx.shaderLights", std::string, falloffConstant, "",
                 "The pixel shader constant that holds the light's falloff: x is the distance the light keeps full strength, and y "
                 "is the inverse of the distance over which it then fades to zero. The light's reach is x + 1/y.");
      RTX_OPTION("rtx.shaderLights", float, intensityScale, 1.f,
                 "Scales the color of every shader light. Raise it when shader lights look dimmer than the game's.");
    };

    struct ShaderEmission {
      RTX_OPTION("rtx.shaderEmission", bool, enable, false,
                 "Evaluates supported uniform color and intensity calculations of explicitly selected pixel shaders as emission. "
                 "Supports one multiplicative texture and animated float constants; unsupported varying-dependent outputs stay unchanged.");
      RTX_OPTION("rtx.shaderEmission", std::string, shaders, "",
                 "Comma-separated hexadecimal pixel-shader bytecode hashes selected for emission conversion. "
                 "Selection is per shader, so sharing a white texture does not make unrelated materials emit. "
                 "The ShaderEmission diagnostic log lists evaluated shader hashes.");
      RTX_OPTION("rtx.shaderEmission", float, intensityScale, 1.f,
                 "Multiplies the original selected shader's evaluated HDR emission without changing its base texture or color calculations.");
    };

    // Point lights recovered from lighting that a game baked into its world-space captured vertex colors.
    struct VertexColorLights {
      friend class ImGUI;
      RTX_OPTION("rtx.vertexColorLights", bool, enable, false,
                 "Places point lights where a game's baked vertex lighting shows light sources: vertices of world-space "
                 "captured draws whose baked color is bright and warm (rtx.vertexColorLights.threshold and minWarmth) are "
                 "gathered in a world grid, and each grid cell that peaks above its neighbors becomes a light with their "
                 "color. Found lights stay while their source is culled. Turn it on for games that bake torch and lamp light "
                 "into vertex colors and draw no light sources of their own. Each draw is scanned once.");
      RTX_OPTION("rtx.vertexColorLights", float, threshold, 0.6f,
                 "The brightest channel of a baked vertex color, from 0 to 1, above which the vertex is lit by a light source.");
      RTX_OPTION("rtx.vertexColorLights", float, minWarmth, 0.15f,
                 "How much more red than blue a baked vertex color needs, from 0 to 1, to count as lit by a light source "
                 "rather than by daylight, which bakes white or bluish.");
      RTX_OPTION("rtx.vertexColorLights", float, cellSize, 2.f,
                 "The size of the world grid cells that gather lit vertices, in world units. One light at most per cell.");
      RTX_OPTION("rtx.vertexColorLights", float, minVertices, 6.f,
                 "The number of lit vertices a grid cell needs before it gets a light, so single bright vertices do not.");
      RTX_OPTION("rtx.vertexColorLights", float, range, 8.f,
                 "The range of the placed lights, in world units.");
      RTX_OPTION("rtx.vertexColorLights", float, intensity, 1.f,
                 "Scales the color of the placed lights.");
      RTX_OPTION("rtx.vertexColorLights", std::string, worldMatrixRegister, "",
                 "The vertex shader register, such as c15, whose 3 rows hold the object-to-world matrix that the vertex "
                 "shader multiplies input positions by, row by row. Draws use the object placement the capture found when "
                 "this is empty. Set it for games whose world meshes are placed by a matrix the camera constants do not cover.");
      RTX_OPTION("rtx.vertexColorLights", std::string, colorScaleConstant, "",
                 "The vertex shader register, such as c18, whose x component the vertex shader multiplies baked vertex "
                 "colors by. Set it for games that store vertex colors dimmed and brighten them in the shader. Empty: the "
                 "colors are used as stored.");
    };

    // Lights in lamps that a game colours with a lamp colour constant in its vertex shaders. See
    // documentation/LampLights.md.
    struct LampLights {
      friend class ImGUI;
      RTX_OPTION("rtx.lampLights", bool, enable, false,
                 "Places a light in each lamp of world-space captured draws whose vertex shader adds the lamp colour constant "
                 "(rtx.lampLights.colorConstant) to its output colour. The glow is measured by running the vertex shader on the "
                 "CPU with the lamp colour and with zero. The light sits at the glow-weighted centre of the draw's vertices and "
                 "takes the lamp colour's hue. A lamp whose colour is zero has no light, so a lamp the game switches off goes dark. "
                 "Turn it on for games that light their lamps this way.");
      RTX_OPTION("rtx.lampLights", std::string, colorConstant, "",
                 "The vertex shader constant that holds a lamp's colour. A draw whose shader does not have it gets no lamp light.");
      RTX_OPTION("rtx.lampLights", float, intensity, 1.0f,
                 "The one strength setting of the lamp lights: a light's intensity is the luminance of its lamp colour times this, "
                 "in the runtime's light units, so a surface one world unit away facing the lamp gets this times the luminance. "
                 "Set it once per game against a night frame of the game's own rendering.");
      RTX_OPTION("rtx.lampLights", bool, logFrames, false,
                 "Logs for every ray traced frame how many lit lamps the game drew and how many of them have a light in the "
                 "traced scene. For tests: the two numbers have to be equal in every frame.");
    };

    // The sky's sun, moon and clock read from constants the game's shaders carry. See
    // documentation/WorldSpaceShaderCapture.md, "Sun, moon and clock from the game's constants".
    struct GameSky {
      friend class ImGUI;
      RTX_OPTION("rtx.gameSky", bool, enable, false,
                 "Places the NUMOS sky's sun (its disc, sky colour, atmosphere, sunlight and ray traced shadows) along the "
                 "direction the game itself sends in rtx.gameSky.sunDirectionConstant, and its first moon along "
                 "moonDirectionConstant while moonSwitchConstant says the moon is the night's light. Each frame takes the "
                 "value most draws carried, so a shader holding an old value is outvoted. While no drawn frame carries the "
                 "sun, the sky keeps the game's last sun. Ignored while rtx.atmosphere.timeCycleEnable runs the sun.");
      RTX_OPTION("rtx.gameSky", std::string, sunDirectionConstant, "",
                 "The shader constant whose x, y and z point from the scene towards the sun, in the world space of the "
                 "captured scene. Below the horizon at night is fine: the sky runs its own night then.");
      RTX_OPTION("rtx.gameSky", std::string, moonDirectionConstant, "",
                 "The shader constant whose x, y and z point towards the game's moon, or towards the light the game uses at "
                 "night. Read only while rtx.gameSky.moonSwitchConstant is above 0.5. Empty: NUMOS places its own moons.");
      RTX_OPTION("rtx.gameSky", std::string, moonSwitchConstant, "",
                 "The shader constant, with its component (Name.x, .y, .z or .w), that rises above 0.5 while the "
                 "game lights its night with its moon. Empty: the game's moon is never used.");
      RTX_OPTION("rtx.gameSky", std::string, timeOfDayConstant, "",
                 "The shader constant, with its component (Name.x, .y, .z or .w), that holds the game's time of day. "
                 "Times rtx.gameSky.timeOfDayScale it gives hours. The stars and the real moon turn with it, and the log "
                 "compares it with the sun. Empty: the stars keep rtx.atmosphere.timeOfDayHours.");
      RTX_OPTION("rtx.gameSky", float, timeOfDayScale, 24.f,
                 "Multiplies rtx.gameSky.timeOfDayConstant into hours: 24 for a fraction of the day, 1 for hours.");
    };

    // How the light-source textures of rtx.glowTextures emit from their own bright texels.
    struct Glow {
      friend class ImGUI;
      RTX_OPTION("rtx.glow", float, threshold, 0.6f,
                 "The brightest color channel, from 0 to 1, below which a texel of a glow texture emits no light. Raise it "
                 "when dim parts of a light source glow, lower it when the lit parts do not.");
      RTX_OPTION("rtx.glow", float, softness, 0.15f,
                 "The width of the fade above rtx.glow.threshold over which texels go from no glow to full glow, from 0 to 1. "
                 "A small value gives hard edges.");
      RTX_OPTION("rtx.glow", float, intensity, 1.f,
                 "The emissive intensity of glow textures.");
      RTX_OPTION("rtx.glow", bool, normalize, false,
                 "Divides each glow texture by its own brightest part before rtx.glow.threshold applies, so dim and bright "
                 "light sources, such as a lantern and a torch, glow equally strongly at their hottest spot with one "
                 "rtx.glow.intensity. Turn it on when some glow textures come out too strong and others too weak.");
      RTX_OPTION("rtx.glow", float, exponent, 0.f,
                 "Scales the glow by the texel's brightness raised to this power, so the brightest parts of a light source "
                 "glow far more than its dimmer parts. 0 leaves the glow unscaled. Values from 2 to 6 suit flames.");
      RTX_OPTION("rtx.glow", float, warmth, 0.f,
                 "How much the glow favors warm texels, such as orange flames, over white and blue ones, from 0 to 1. "
                 "Raise it when pale parts of a light-source texture glow.");
    };

    RTX_OPTION("rtx", uint32_t, numGeometryProcessingThreads, 2,
               "The number of CPU worker threads for D3D9 geometry processing, 1 to 16, limited by the logical processor count. "
               "Read when the game starts. "
               "0 picks the count automatically: one worker per three logical processors, at least 2 (1 on CPUs with fewer than 4) and at most 4. "
               "The workers busy-wait for work, so each one keeps a CPU thread busy even when there is little to do. "
               "More workers cost CPU power and can compete with the game's own threads, most on CPUs with performance and efficiency cores. "
               "Raise it only for games with many draw calls per frame whose geometry processing is the bottleneck.");

    // Copy of the parameters issued to D3D9 on DrawXXX
    struct DrawContext {
      D3DPRIMITIVETYPE PrimitiveType;
      INT              BaseVertexIndex;
      UINT             MinVertexIndex;
      UINT             NumVertices;
      UINT             StartIndex;
      UINT             PrimitiveCount;
      BOOL             Indexed;
    };
    static_assert(sizeof(DrawContext) == 28, "Please, recheck initializer usages if this changes.");

    /**
      * \brief: Initialize the D3D9 RTX interface
      */
    void Initialize();

    /**
      * \brief: Signal that an occlusion query has started for the current device
      */
    void BeginOcclusionQuery() {
      ++m_activeOcclusionQueries;
    }

    /**
      * \brief: Signal that an occlusion query has ended for the current device
      */
    void EndOcclusionQuery() {
      --m_activeOcclusionQueries;
      assert(m_activeOcclusionQueries >= 0);
    }

    /**
      * \brief: Signal that a parameter needs to be updated for RTX
      *
      * \param [in] flag: parameter that requires updating
      */
    void SetDirty(D3D9RtxFlag flag) {
      m_flags.set(flag);
    }

    /**
      * \brief: Signal that a transform has updated
      *
      * \param [in] idx: index of transform
      */
    void SetTransformDirty(const uint32_t transformIdx) {
      if (transformIdx > GetTransformIndex(D3DTS_WORLD)) {
        m_maxBone = std::max(m_maxBone, transformIdx - GetTransformIndex(D3DTS_WORLD));
      }
    }

    /**
      * \brief: This function is responsible for preparing the geometry for rendering in Direct3D 9.
      *
      * \param [in] indexed: A boolean value indicating whether or not the geometry to be rendered is indexed.
      * \param [in] state : An object of type Direct3DState9 that contains the current state of the Direct3D pipeline.
      * \param [in] context : An object of type Draw that contains the context for the draw call.
      *
      * Returns false if this drawcall should be removed from further processing, returns true otherwise.
      */
    PrepareDrawFlags PrepareDrawGeometryForRT(const bool indexed, const DrawContext& context);

    // The GPU work kind of an original draw into the bound render target, for the BeforeInject split of
    // rtx.profile.detailedLogging: a back-buffer-sized target or another one.
    perf::GpuWork rasterGpuWork() const;

    // The current draw goes into a texture of the game's own and runs with the game's own texture filters.
    bool isDrawingGameTexture() const { return m_gameTextureDraw; }

    /**
      * \brief: This function is responsible for preparing the geometry for rendering in Direct3D 9 
      *         when the vertex and index data is packed into a single buffer: ||VERTICES|INDICES||
      * 
      * \param [in] indexed: A boolean value indicating whether or not the geometry to be rendered is indexed.
      * \param [in] buffer : An object of type D3D9BufferSlice that contains the packed vertex and index data.
      * \param [in] indexFormat : The format of the indices in the buffer.
      * \param [in] indexOffset : The offset of the index data in bytes
      * \param [in] indexSize : The size of the index data in bytes.
      * \param [in] vertexSize : The size of the vertex data in bytes.
      * \param [in] vertexStride : The stride of the vertex data in bytes.
      * \param [in] drawContext : An object of type Draw that contains the context for the draw call.
      *
      * Returns false if this drawcall should be removed from further processing, returns true otherwise.
      */
    PrepareDrawFlags PrepareDrawUPGeometryForRT(const bool indexed,
                                                const D3D9BufferSlice& buffer,
                                                const D3DFORMAT indexFormat,
                                                const uint32_t indexSize,
                                                const uint32_t indexOffset,
                                                const uint32_t vertexSize,
                                                const uint32_t vertexStride,
                                                const DrawContext& context);

    /**
      * \brief: Sends the pending drawcall geometry/state for raytracing, if nothing pending, does nothing.
      *
      * \param [in] drawContext : An object of type Draw that contains the context for the draw call.
      */
    void CommitGeometryToRT(const DrawContext& drawContext);

    // Replays a draw that is not ray traced for the material probe, when a probe job is pending for it. The draw's state
    // must be applied. See documentation/ShaderMaterialProbe.md, "When to probe again".
    void EmitProbeWithoutCommit(const DrawContext& drawContext);

    // With rtx.worldSpaceCapture.logChangingConstants, logs StretchRect copies made after the ray traced image went into
    // an offscreen scene target, as [InjectTrace], to find what covers it.
    void traceStretchRect(const D3D9CommonTexture* pSource, const D3D9CommonTexture* pDest);

    // rtx.worldSpaceCapture.reportIntervalFrames: a copy of a texture that holds the main view marks its destination,
    // and a clear of the render target removes its mark (documentation/WorldSpaceShaderCapture.md, "Raster over the
    // ray traced image").
    void noteMainViewCopy(const D3D9CommonTexture* pSource, const D3D9CommonTexture* pDest);
    void noteMainViewClear();

    // rtx.worldSpaceCapture.skipUnreadTargets (documentation/WorldSpaceShaderCapture.md, "Render targets nothing uses"):
    // what clears, fills, copies, read-backs and locks do to the game's render targets.
    // A Clear of the bound targets. count is 0 when no rectangle limits it.
    void noteTargetClear(DWORD count, const VkOffset3D& offset, const VkExtent3D& extent, DWORD flags, D3DCOLOR color);
    void noteTargetFill(const D3D9CommonTexture* pTexture, bool whole);
    void noteTargetCopy(const D3D9CommonTexture* pSource, const D3D9CommonTexture* pDest, bool wholeDest);
    void noteTargetRead(const D3D9CommonTexture* pTexture);

    /**
      * \brief: Signal that a swapchain has been resized or reconfigured.
      * 
      * \param [in] presentationParameters: A reference to the D3D present params.
      */
    void ResetSwapChain(const D3DPRESENT_PARAMETERS& presentationParameters);

    /**
      * \brief: Signal that we've reached the end of the frame.
      */
    void EndFrame(const Rc<DxvkImage>& targetImage, bool callInjectRtx = true);

    // rtx.present.holdGameSubmits: whether the last frame was ray traced, so this one's draws go to the GPU in one piece.
    bool holdsGameSubmits() const {
      return m_holdsGameSubmits;
    }

    /**
      * \brief: Records whether the game window is inactive or minimized, where a game may keep drawing without presenting.
      * Safe to call from any thread. Under the bridge the window procedure runs on the message-channel thread,
      * which must not touch frame state, so onBeginScene and onReset end such frames on the D3D9 thread.
      */
    void setWindowInactive(bool inactive) {
      m_windowInactive.store(inactive, std::memory_order_release);
    }

    /**
      * \brief: Runs at BeginScene on the D3D9 thread with the device lock held.
      * Without presents, it ends the frame without injection once the frame has more scenes than the last presented frame had.
      */
    void onBeginScene();

    /**
      * \brief: Runs at Reset and ResetEx on the D3D9 thread with the device lock held.
      * Without presents, it ends a frame that has a draw without injection.
      */
    void onReset();

    /**
      * \brief: Signal that we're about to present the image.
      */
    void OnPresent(const Rc<DxvkImage>& targetImage);

    /**
      * \brief: Increments the Reflex frame ID. Should be called after presentation and only after every Reflex related marker
      * call for the current frame (this typically means other threads running in parallel will need to cache this value from the
      * frame they were dispatched on).
      */
    void IncrementReflexFrameId() {
      ++m_reflexFrameId;
    }

    /**
      * \brief: Gets the Reflex frame ID for the current frame on the main thread. This is incremented after each present.
      * Only intended for use with Reflex, other methods for getting a frame ID exist which may make more sense for other systems.
      */
    uint64_t GetReflexFrameId() const {
      return m_reflexFrameId;
    }

  private: 
    // Reused fixed-size blocks of bone matrices for the skinning tasks. A block is never reallocated, so a task can
    // keep a raw pointer into it, and the write cursor rewinds each frame. A geometry worker can run a task after its
    // frame has ended, so a block is written again only after every staged copy in it is released.
    // It is declared before m_pGeometryWorkers, whose destruction releases the copies of tasks that never ran.
    struct SkinningMatrixPool {
      static constexpr size_t kMatricesPerBlock = 256 * 256;
      struct Block {
        std::array<Matrix4, kMatricesPerBlock> m_matrices;
        std::atomic<uint32_t> m_readers = 0;
      };

      // A staged copy of bone matrices. Its block is not written again while the copy exists.
      class Staged {
      public:
        Staged() = default;
        Staged(Block& block, const Matrix4* pMatrices);
        Staged(Staged&& other) noexcept;
        Staged(const Staged&) = delete;
        Staged& operator=(const Staged&) = delete;
        Staged& operator=(Staged&&) = delete;
        ~Staged();

        const Matrix4* matrices() const {
          return m_pMatrices;
        }

      private:
        Block* m_pBlock = nullptr;
        const Matrix4* m_pMatrices = nullptr;
      };

      std::vector<std::unique_ptr<Block>> m_blocks;
      size_t m_blockIndex = 0;          // which block the next write will use
      size_t m_nextIndexInBlock = 0;    // next free slot in m_blocks[m_blockIndex]

      void clear();
      Staged stageBones(const Matrix4* source, size_t matrixCount);
    } m_stagedBones;

    // Memoized geometry hashes, keyed by buildGeometryHashMemoizationKey(). Written from the
    // geometry worker threads once a hash completes and read from the main thread, hence the mutex.
    // They are declared before m_pGeometryWorkers, whose tasks write to them until it is destroyed.
    static constexpr size_t kMaxGeometryHashCacheEntries = 16384;
    fast_unordered_map<GeometryHashes> m_geometryHashCache;
    // The bounds of the same draws, under the same mutex.
    fast_unordered_map<AxisAlignedBoundingBox> m_geometryBoundsCache;
    mutable dxvk::mutex m_geometryHashCacheMutex;

    inline static const uint32_t kMaxConcurrentDraws = 6 * 1024; // some games issuing >3000 draw calls per frame...  account for some consumer thread lag with x2
    using GeometryProcessor = WorkerThreadPool<kMaxConcurrentDraws>;
    const std::unique_ptr<GeometryProcessor> m_pGeometryWorkers;
    AtomicQueue<DrawCallState, kMaxConcurrentDraws> m_drawCallStateQueue;
#if REMIX_D3D9_FRONTEND
    // The D3D9 frontend's CS-thread half: every committed draw goes through it.
    frontends::d3d9::D3D9Frontend m_frontend;
#endif

    DrawCallState m_activeDrawCallState;
    // The active draw's indices use every vertex of its range, so its vertex shader writes every captured vertex.
    bool m_drawUsesEveryVertex = false;

    RtxStagingDataAlloc m_rtStagingData;
    D3D9DeviceEx* m_parent;

    std::optional<D3DPRESENT_PARAMETERS> m_activePresentParams;

    D3D9RtxFlags m_flags = 0xFFFFffff;

    uint32_t m_drawCallID = 0;
    // Note: A frame identifier the the main thread holds on to passed down into thread invocations such that
    // Reflex markers have a consistent ID despite executing in parallel (as typical methods of getting a frame ID
    // in DXVK depend on say when the submit thread's present happens which is unpredictable).
    uint64_t m_reflexFrameId = 0;

    uint32_t m_maxBone = 0;

    const bool m_enableDrawCallConversion;
    bool m_rtxInjectTriggered = false;

    // rtx.worldSpaceCapture.skipUnreadTargets: the uses of the game's render targets, and per shader pair the texture stages
    // whose render target a ray traced draw's material took when it was last prepared in full.
    target_use::Tracker m_targetUse;
    bool m_targetUseOn = false;
    fast_unordered_map<uint32_t> m_targetUseStages;
    struct TargetUseStat {
      uint32_t width = 0;
      uint32_t height = 0;
      uint32_t format = 0;
      uint32_t left = 0;     // draws left out
      uint32_t drawn = 0;    // draws drawn
      bool everLeft = false;
    };
    fast_unordered_map<TargetUseStat> m_targetUseStats;
    uint32_t m_targetUseFrames = 0;
    // Leaves out a raster draw into render targets nothing uses, and notes the uses of the draw's textures. Also picks
    // how a captured draw runs without pixel work.
    PrepareDrawFlags trackTargetUse(PrepareDrawFlags flags, bool earlySkip);
    uint32_t rayTracedTargetStages() const;
    // presentTarget is the image the present injects into when the frame has not injected before.
    void endTargetUseFrame(const Rc<DxvkImage>& presentTarget, bool injectsAtPresent);

    // rtx.worldSpaceCapture.captureWithoutPixels (documentation/WorldSpaceShaderCapture.md, "Captured draws without
    // pixel work").
    no_pixels::SceneTarget m_noPixelsScene;
    // The images that only feed such a picture, as a scene image that full-screen passes bring into it does.
    no_pixels::PictureSources m_noPixelsSources;
    // The images m_noPixelsScene and m_noPixelsSources know, by the address they name them by. Holding them keeps an
    // address from being given to another image while it is known.
    fast_unordered_map<Rc<DxvkImage>> m_noPixelsPins;
    // Injections that put no ray traced image into the picture, as the CS thread counted them so far. The CS thread runs
    // frames behind, but the count only grows when an injection really was not ray traced.
    std::atomic<uint64_t> m_untracedInjections { 0 };
    uint64_t m_lastUntracedInjections = 0;
    bool m_holdsGameSubmits = false;
    // Notes the injection into image for m_noPixelsScene.
    void noteSceneInjection(const Rc<DxvkImage>& image);
    // The draw being prepared is drawn as raster only so that its vertex shader writes the capture.
    bool m_captureOnlyDraw = false;
    bool m_noPixelsOn = false;
    bool m_noPixelsLogged = false;
    // Captured draws before the injection in the last 300 frames, by decision.
    std::array<uint32_t, size_t(no_pixels::Reason::Count)> m_noPixelsCounts = {};
    uint32_t m_noPixelsColourOff = 0;
    // Raster draws left out in the last 300 frames since the ray traced image replaces all they draw
    // (rtx.worldSpaceCapture.skipReplacedRaster), and those kept for their depth or an occlusion query.
    uint32_t m_replacedRasterLeftOut = 0;
    uint32_t m_replacedRasterKept = 0;
    // Draws with the rasterizer off whose own capture nothing reads, left out in the last 300 frames.
    uint32_t m_noPixelsLeftOut = 0;
    // The colour target of the last captured draw decided, whose depth writes the decision follows, and the first draw in
    // the current log window that tested them (for the [CaptureNoPixels] line).
    uint64_t m_noPixelsPictureWriter = 0;
    std::string m_noPixelsDepthUser;
    uint32_t m_noPixelsFramesOn = 0;
    // Bit 0: a kept draw into another image than the picture was logged. Bit 1: one into the picture.
    uint32_t m_noPixelsMismatchLogged = 0;
    // Notes a use of pTexture for m_noPixelsScene: of the picture the ray traced image replaces, or of a copy of it.
    // dest is the image the use writes, 0 when it writes none or several. intoScene is true for a draw whose only colour
    // target is the picture.
    void noteSceneUse(const D3D9CommonTexture* pTexture, no_pixels::ReadKind kind, const D3D9CommonTexture* pDest, bool intoScene);
    // Notes for m_noPixelsSources where the contents of pTexture go: into pDest, or somewhere the ray traced image does not
    // replace when pDest is null.
    void noteSourceFlow(const D3D9CommonTexture* pTexture, const D3D9CommonTexture* pDest);
    // True when the ray traced image replaces what a draw puts into the image now, directly or through further images.
    bool pictureReplaced(uint64_t id) const;
    // The texture was overwritten in full by a clear or a fill, so it holds no copy of a picture any more.
    void noteSceneOverwrite(const D3D9CommonTexture* pTexture);

    // While the window is inactive or minimized a game may draw whole frames without presenting them.
    // Frames are then ended at scene boundaries until the next present.
    std::atomic<bool> m_windowInactive { false };
    bool m_endingFramesWithoutPresent = false;
    uint32_t m_scenesThisFrame = 0;
    // Whether the game drew a sky in this frame so far, and in the last presented one (rtx.particles.skyLitGameParticles).
    bool m_gameSkyThisFrame = false;
    bool m_gameSkyLastFrame = false;

    // rtx.worldSpaceCapture.clearColorIntensity (documentation/WorldSpaceShaderCapture.md, "Rooms without a sky").
    struct ClearBackdrop {
      // This frame's last full clear of each render target, by resource id.
      fast_unordered_cache<D3DCOLOR> cleared;
      // The clear colour of the scene's target, taken at the frame's first captured draw.
      std::optional<D3DCOLOR> scene;
      // Frames in a row with a scene but without a sky.
      uint32_t framesWithoutSky = 0;
      // The backdrop is decided once per frame, before the frame is ray traced.
      bool decided = false;
      // What the renderer was last told, colour and intensity.
      Vector4 sent = Vector4(0.f);
    };
    ClearBackdrop m_clearBackdrop;
    void submitClearBackdrop();

    // Count the scenes and the frames ended without a present since the last present.
    // Ending a frame without a present does not reset them.
    uint32_t m_scenesSincePresent = 0;
    uint32_t m_framesEndedSincePresent = 0;
    // Holds the scenes per frame since the previous present, averaged over the frames ended without a present.
    uint32_t m_scenesLastPresentedFrame = 0;

    bool m_forceGeometryCopy = false;
    DWORD m_texcoordIndex = 0;

    int m_activeOcclusionQueries = 0;

    Rc<DxvkBuffer> m_vsVertexCaptureData;

    fast_unordered_cache<Rc<DxvkSampler>> m_samplerCache;

    uint32_t m_geometryHashCacheHits = 0;
    uint32_t m_geometryHashCacheMisses = 0;
    // D3D9 frames seen (EndFrame), for rtx.geometryHashMemoSelfCheckFrames.
    uint32_t m_d3d9FrameIndex = 0;

    DxvkBufferSlice allocVertexCaptureBuffer(const VkDeviceSize size);

    // [PerfD3D9] d3d9ThreadCpuMsPerFrame (rtx.profile.detailedLogging), see sampleThreadCpuForPerfLog().
    bool m_perfThreadCpuValid = false;
    DWORD m_perfThreadId = 0;
    uint64_t m_perfThreadCpu100ns = 0;
    void sampleThreadCpuForPerfLog();
    // Returns false when there is no implicit swapchain back buffer to end the frame on.
    bool endFrameWithoutPresent();
    static PrepareDrawFlags countPrepareOutcome(const PrepareDrawFlags flags);

    // rtx.textureCategoryCache: every texture-list lookup a draw makes for one texture hash.
    struct TextureListInfo {
      CategoryFlags categories = 0;     // DrawCallState::computeTextureListCategories() + SmoothNormals
      bool lightmap = false;            // rtx.lightmapTextures
      bool ignoreBakedLighting = false; // rtx.ignoreBakedLightingTextures
      bool ui = false;                  // rtx.uiTextures
    };
    static constexpr size_t kMaxTextureListCacheEntries = 65536;
    fast_unordered_cache<TextureListInfo> m_textureListCache;
    uint64_t m_textureListCacheGeneration = ~0ull;
    // Never null. The pointer is valid until the next call.
    const TextureListInfo* getTextureListInfo(const XXH64_hash_t& textureHash);

    // NOTE: to avoid calculating matrix inverse,
    //       m_seenCameraPositions doesn't contain the actual positions,
    //       but only relative values, see USE_TRUE_CAMERA_POSITION_FOR_COMPARISON
    std::vector<Vector3> m_seenCameraPositions;
    std::vector<Vector3> m_seenCameraPositionsPrev;

    struct IndexContext {
      VkIndexType indexType = VK_INDEX_TYPE_NONE_KHR;
      D3D9CommonBuffer* ibo = nullptr;
      DxvkBufferSliceHandle indexBuffer;
    };

    struct VertexContext {
      uint32_t stride = 0;
      uint32_t offset = 0;
      DxvkBufferSlice buffer;
      DxvkBufferSliceHandle mappedSlice;
      D3D9CommonBuffer* pVBO = nullptr;
      bool canUseBuffer;
    };

    static bool isPrimitiveSupported(const D3DPRIMITIVETYPE PrimitiveType) {
      return (PrimitiveType == D3DPT_TRIANGLELIST || PrimitiveType == D3DPT_TRIANGLEFAN || PrimitiveType == D3DPT_TRIANGLESTRIP);
    }

    const Direct3DState9& d3d9State() const;

    template<typename T>
    static void copyIndices(const uint32_t indexCount, T*& pIndicesDst, T* pIndices, uint32_t& minIndex, uint32_t& maxIndex);

    template<typename T>
    DxvkBufferSlice processIndexBuffer(const uint32_t indexCount, const uint32_t startIndex, const IndexContext& indexCtx,
                                       uint32_t& minIndex, uint32_t& maxIndex, bool& usesEveryVertex);

    // keptVertices, when defined, is the last frame's capture of the same inputs. The geometry then takes its vertices
    // and nothing is captured.
    void prepareVertexCapture(const int vertexIndexOffset, const DxvkBufferSlice& keptVertices = DxvkBufferSlice());

    // rtx.worldSpaceCapture.albedoSamplers: the texture stage of the bound pixel shader's albedo sampler, cached per
    // shader. Returns kNoAlbedoStage when the shader names none of them.
    static constexpr uint32_t kNoAlbedoStage = UINT32_MAX;
    uint32_t findAlbedoStage();
    // rtx.worldSpaceCapture.materialColorConstants: multiplies the active material's albedo by the bound shaders'
    // material color.
    void applyMaterialColor();
    // Multiplies the material's colour by the average of the textures that tint its colour texture, the one at the given
    // stage (rtx.worldSpaceCapture.secondTextureTint). See documentation/WorldSpaceShaderCapture.md, "Second texture tint".
    void applySecondTextureTint(uint32_t albedoStage);
    // The pixel shader's samplers that have a cube map bound, one bit each.
    uint32_t boundCubeMaps(const D3D9CommonShader& pixelShader) const;
    // Whether the draw adds a cube map's reflection to what is there and no texture's colour. See
    // WorldSpaceShaderCapture.md, "Unlit material products and linked texture coordinates".
    bool addsOnlyReflection() const;
    // rtx.worldSpaceCapture.normalSamplers and glossSamplers: the texture stages of the bound pixel shader's normal and
    // gloss samplers.
    struct PbrStages {
      uint32_t normal = kNoAlbedoStage;
      uint32_t gloss = kNoAlbedoStage;
      uint32_t emissive = kNoAlbedoStage;
    };
    PbrStages findPbrStages();
    // Gives the active material the normal and roughness maps the bound pixel shader samples.
    void applyPbrTextures(uint32_t colorStage);
    // rtx.materialProbe.measureEmission: the draw emits its colour texture times its surface's measured emission amount.
    void applyMeasuredEmission(uint32_t emissiveStage);
    // rtx.worldSpaceCapture.emissiveColorConstants: the draw emits its colour texture times the emission map and the
    // constant of that name. Returns false when the shader has none.
    bool applyNamedEmission(uint32_t emissiveStage);
    // The emission map times the colour texture and a tint, made once for each. Null when one of the textures has no content
    // hash. Without a map it is the colour texture times the tint. A tint above 1 is cut off at full brightness.
    Rc<DxvkImageView> emissionProduct(const Rc<DxvkImageView>& map, const TextureRef& colour, const Vector3& tint = Vector3(1.f));
    // The texture a surface with an emission map emits: its colour texture in the glow's tint. With onlyMarked it is dark
    // where the map is.
    TextureRef emissionTexture(const Rc<DxvkImageView>& map, const TextureRef& colour, const Vector3& tint, bool onlyMarked);
    fast_unordered_map<Rc<DxvkImageView>> m_emissionProducts;
    VkDeviceSize m_emissionProductBytes = 0;
    // Gives a draw whose color texture is in rtx.glowTextures that texture's bright texels as its emissive map.
    void applyGlow();
    struct GlowTexture {
      Rc<DxvkImageView> view;
      RtxImageUtils::GlowShape shape;
    };
    // The emissive maps of rtx.glowTextures by color texture hash, rebuilt when the threshold or softness changes.
    fast_unordered_map<GlowTexture> m_glowTextures;
    // rtx.worldSpaceCapture.glossInAlpha: the repacked spec/gloss map of a gloss texture, made once per image hash.
    Rc<DxvkImageView> specGlossRepacked(D3D9CommonTexture& gloss);
    fast_unordered_map<Rc<DxvkImageView>> m_specGlossRepacked;

    // rtx.vertexColorLights: scans the draw's baked vertex colors into the light grid once per capture inputs.
    void scanVertexColorLights(XXH64_hash_t slot, XXH64_hash_t inputs, const VertexContext vertexContext[caps::MaxStreams],
                               int vertexIndexOffset);
    // Submits the found lights, every frame, so they stay while their source is culled.
    void submitVertexColorLights();
    // rtx.lampLights: notes the light of the current draw's lamp, and once per frame submits the frame's lamp lights.
    void collectLampLight(const VertexContext vertexContext[caps::MaxStreams], int vertexIndexOffset);
    // Sends the lamp lights, before the frame is ray traced or at its end when that comes later (LampLightFrame).
    void submitLampLights(bool frameEnd);
    // The current draw's triangles as vertex numbers from the draw's first vertex. Empty when they cannot be read.
    // With a limit, at most that many triangles from all over the draw.
    std::vector<uint32_t> lampTriangles(uint32_t limit = UINT32_MAX) const;
    // Each vertex shader's code for running it on the CPU, by shader hash.
    fast_unordered_map<DxsoVertexProgram> m_vertexPrograms;
    // The instructions of a program that its position and the outputs in slots are made from, by shader and outputs.
    const DxsoVertexBatch& vertexBatch(const D3D9CommonShader& shader, const std::vector<int32_t>& slots);
    fast_unordered_map<DxsoVertexBatch> m_vertexBatches;
    const DxsoVertexProgram& vertexProgram(const D3D9CommonShader& shader);
    // True when the bound vertex shader puts every vertex on the far plane (z = w), as a sky, sun or halo shader does.
    // Such a draw has no place in the world. The answer is kept per shader.
    bool isFarPlaneShader();
    fast_unordered_map<bool> m_farPlaneShaders;
    // Where the bound vertex shader puts positions, from its outputs for probe inputs run on the CPU. pClip receives the
    // linear map from input to clip position, when not null.
    ShaderDrawSpace vertexShaderDrawSpace(Matrix4* pClip);
    fast_unordered_set m_lampProgramLogged;
    // The mask-weighted centres of lamp meshes in object space, by vertex range.
    fast_unordered_map<LampCentre> m_lampCentres;
    LampLightFrame m_lampFrame;
    // The lamp light positions the next ray traced frame holds, for rtx.lampLights.logFrames.
    std::vector<Vector3> m_lampLightsSent;
    // The vertex color lights of this frame were sent before its ray tracing.
    bool m_vertexLightsSent = false;
    struct LampLightCounts {
      uint64_t draws = 0;       // draws whose vertex shader holds the lamp colour
      uint64_t off = 0;         // of those, with a lamp colour of zero
      uint64_t noProgram = 0;   // whose vertex shader cannot run on the CPU
      uint64_t skinned = 0;     // whose vertex shader reads blend indices
      uint64_t unreadable = 0;  // with no readable position element in the declaration
      uint64_t unmapped = 0;    // whose vertex buffers have no CPU copy in range
      uint64_t unplaced = 0;    // whose placed centre is not finite
      uint64_t dark = 0;        // whose mesh has no vertex with a mask above zero
      uint64_t lights = 0;      // lights submitted
      uint64_t released = 0;    // lights released because their lamp is drawn switched off
      uint32_t frames = 0;
    } m_lampLightCounts;
    fast_unordered_set m_lampDeclLogged;
    void logGlassDecision(uint64_t key, float measured, const material_probe::GlassAnswer& answer);
    void noteUnnamedEmission();
    void noteNamedEmission(uint32_t emissiveStage, bool bound);
    // Per key, the last glass decision written to the log (applyTranslucentBlend), with the opacity of a glass sheet.
    fast_unordered_map<std::pair<material_probe::GlassDecision, float>> m_glassDecided;
    // Keys that may emit but have no named emission sampler, written once each (noteUnnamedEmission).
    fast_unordered_set m_unnamedEmissionKeys;
    // Pixel shaders with a named emission sampler, written once each (noteNamedEmission), and probe keys whose shaders
    // were written once.
    fast_unordered_set m_namedEmissionShaders;
    fast_unordered_set m_probeKeysNamed;
    // Vertex and pixel shader pairs whose user clip planes were written once (logClipPlanes).
    fast_unordered_set m_clipPlanePairs;
    struct VertexLightCell {
      Vector3 position;  // weighted sum
      Vector3 color;     // weighted sum
      float weight = 0.f;
      uint32_t vertices = 0;
    };
    fast_unordered_map<VertexLightCell> m_vertexLightCells;
    // Capture inputs already scanned, and the number of scanned inputs per draw slot. A slot with many is a moving object.
    fast_unordered_set m_vertexLightScanned;
    fast_unordered_map<uint32_t> m_vertexLightSlotScans;
    std::vector<D3DLIGHT9> m_vertexLights;
    bool m_vertexLightsDirty = false;
    XXH64_hash_t m_vertexLightSettings = 0;
    XXH64_hash_t m_vertexLightBuild = 0;
    uint32_t m_vertexLightLogFrames = 0;
    uint32_t m_vertexLightUnsupportedLogs = 0;
    fast_unordered_map<uint32_t> m_vertexLightShaderLogs;
    uint32_t m_vertexLightSkippedUncolored = 0;
    uint32_t m_vertexLightSkippedSkinned = 0;
    // rtx.worldSpaceCapture.logChangingConstants: the color textures whose size, mips and sampler were logged.
    fast_unordered_set m_loggedTextureQuality;
    // Views of DXT5nm normal maps that read alpha as red, keyed by the view they were made from.
    std::unordered_map<const DxvkImageView*, std::pair<Rc<DxvkImageView>, Rc<DxvkImageView>>> m_swizzledNormalViews;
    Rc<DxvkImageView> normalMapView(const Rc<DxvkImageView>& view);
    // rtx.worldSpaceCapture.normalMapsFollowShader: turns the draw's normal map the way its shaders take it, or takes it
    // off the draw when that way is not proven. Needs the draw's vertices and indices and its replay constants.
    void followNormalMapDirection(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext, int vertexIndexOffset);
    DxsoBumpFrame measureNormalMapDirection(const VertexContext vertexContext[caps::MaxStreams], int vertexIndexOffset);
    const DxsoShaderMath& fullShaderMath(const D3D9CommonShader& shader);
    // What the draw's shaders do with its vertices' COLOR0 (documentation/WorldSpaceShaderCapture.md, "Unlit material
    // products and linked texture coordinates").
    struct DrawVertexColor {
      // The pixel shader multiplies the surface by its color, and the texture's alpha by its alpha.
      bool color = false;
      bool alpha = false;
      // Both shaders were followed, so without `color` the vertices do not tint the surface.
      bool decided = false;
      // The vertex shader outputs the capture takes them from (D3D9RtxVertexCaptureData::colorSelector).
      uint32_t selector = 0;
      // Another output's component that fades the surface too, in place for the selector's bits 16 to 25, or 0.
      uint32_t fade = 0;
      // What the capture multiplies the alpha by, for rtx.worldSpaceCapture.opacityFromShader.
      float alphaScale = 1.f;
      // The shader multiplies the opacity into its colour, so the blend applies it here (takeColourOpacity).
      bool colourOpacity = false;
      // A constant colour that one component of the selected output mixes in, and what the capture makes of it for this
      // draw (D3D9RtxVertexCaptureData::colorTint), or 0.
      DxsoWeightedTint weightedTint;
      uint32_t tint = 0;
      // The vertex shader input that holds the color, when nothing but the color depends on it.
      uint32_t attribute = UINT32_MAX;
      // The draw's entry in m_shaderOpacities, or 0.
      XXH64_hash_t opacityKey = 0;
      // The draw's entry in m_fadeConstants, or 0.
      XXH64_hash_t fadeKey = 0;
    };
    // Whether the captured vertex color is anything but the vertex shader's COLOR0 as it is.
    static bool selectsVertexColor(const DrawVertexColor& use) { return use.selector != 0 || use.alphaScale != 1.f || use.tint != 0; }
    // Calls add(usage, index) for the vertex shader outputs the captured vertex color comes from.
    template<typename Add>
    static void forEachVertexColorOutput(const DrawVertexColor& use, const Add& add) {
      forEachSelectedOutput(use.selector, add);
      if (const uint32_t fade = (use.selector >> 16) & 0xffu) {
        forEachSelectedOutput(fade | (VertexColorSource::One << 8), add);
      }
    }
    // Calls add(usage, index) for the two VertexColorSource values of a selector.
    template<typename Add>
    static void forEachSelectedOutput(uint32_t selector, const Add& add) {
      for (const uint32_t shift : { 0u, 8u }) {
        const uint32_t source = (selector >> shift) & 0xffu;
        if (source == VertexColorSource::Color0) {
          add(DxsoUsage::Color, 0u);
        } else if (source >= VertexColorSource::FirstColor && source != VertexColorSource::One) {
          add(DxsoUsage::Color, source - VertexColorSource::FirstColor);
        } else if (source != VertexColorSource::One) {
          add(DxsoUsage::Texcoord, source - VertexColorSource::FirstTexcoord);
        }
      }
    }
    // rtx.worldSpaceCapture.vertexFades: adds the fade of the draw's shaders to what the capture takes.
    void selectVertexFade(DrawVertexColor& use) const;
    // Works out the colour that a weighted tint has in this draw, from its constant.
    void selectWeightedTint(DrawVertexColor& use) const;
    // rtx.worldSpaceCapture.opacityFromShader: the opacity the draw's pixel shader constants give the whole surface.
    float shaderOpacity(XXH64_hash_t opacityKey);
    void applyShaderOpacity();
    DrawVertexColor vertexColorUse(const D3D9CommonShader& vertexShader, const D3D9CommonShader& pixelShader, uint32_t sampler);
    // A copy of the normal map with the axes turned over, made once per image. Null for a texture without a hash.
    Rc<DxvkImageView> flippedNormalMap(const Rc<DxvkImageView>& view, bool flipX, bool flipY);
    fast_unordered_map<DxsoShaderMath> m_fullShaderMath;
    // rtx.worldSpaceCapture.vertexColorFromShader: the selections of each pixel shader its constants decide, and the
    // answer per shader pair, sampler and taken selections.
    struct PixelShaderChoices {
      std::vector<uint32_t> nodes;
      std::optional<std::vector<uint32_t>> constants; // choiceConstants of the nodes
      // The bits of these constants and the bool registers at the latest answer, and that answer.
      std::vector<uint32_t> values;
      uint32_t bools = 0;
      std::optional<uint64_t> taken;
      bool answered = false;
    };
    fast_unordered_map<PixelShaderChoices> m_pixelShaderChoices;
    fast_unordered_map<DrawVertexColor> m_vertexColorUse;
    // The vertex shader constants each fade reads, as register times 4 plus component, by the key of m_vertexColorUse.
    fast_unordered_map<std::vector<uint32_t>> m_fadeConstants;
    // rtx.worldSpaceCapture.opacityFromShader: what the opacity is worked out from, by the key of m_vertexColorUse, and
    // the opacities by that key and the constants it reads.
    struct ShaderOpacity {
      DxsoShaderMath math;
      uint32_t sampler = 0;
      int vertexAlpha = -1;
      DxsoKnownInputs known = {};
      std::vector<uint32_t> constants; // each as register times 4 plus the component
      bool logged = false;
    };
    fast_unordered_map<ShaderOpacity> m_shaderOpacities;
    fast_unordered_map<float> m_opacityValues;
    // The measured direction by mesh range, shaders and stages. One shader's meshes can differ, so a mesh keeps its own.
    fast_unordered_map<DxsoBumpFrame> m_normalMapDirections;
    // The same by the mesh's buffers without their contents, for a mesh the game keeps writing.
    struct RewrittenMeshDirection {
      DxsoBumpFrame frame;
      RemeasurePace pace;
      bool known = false;
    };
    fast_unordered_map<RewrittenMeshDirection> m_rewrittenMeshDirections;
    fast_unordered_map<Rc<DxvkImageView>> m_flippedNormalMaps;
    fast_unordered_set m_normalMapDirectionsLogged;
    fast_unordered_set m_loggedMaterialColorShaders;
    fast_unordered_map<uint32_t> m_albedoStages;
    // Pixel shaders that sample textures but name none of rtx.worldSpaceCapture.albedoSamplers.
    fast_unordered_set m_albedoLessShaders;
    // rtx.worldSpaceCapture.logChangingConstants: the UI-tagged texture bindings already logged.
    fast_unordered_set m_loggedUiBindings;

    // rtx.worldSpaceCapture.logChangingConstants: draws grouped by shader pair, depth test, blending, projection and
    // outcome, logged with the other world-space capture lines.
    struct DrawCensusEntry {
      std::string description;
      uint32_t draws = 0;
      XXH64_hash_t texture = 0;
    };
    fast_unordered_map<DrawCensusEntry> m_drawCensus;
    bool m_censusUi = false;

    // The projection of the bound vertex shader's 4x4 matrix constants.
    enum class ShaderProjection { None, Orthographic, Perspective };
    ShaderProjection vertexShaderProjection() const;
    // rtx.worldSpaceCapture.autoCategories: the texture the draw's material would use, and whether its draw is UI by
    // its render state.
    XXH64_hash_t autoCategoryTexture();
    bool isAutoUiDraw();
    // rtx.worldSpaceCapture.untexturedUi: see isUntexturedUiShape and ScreenDrawOrder.
    bool isUntexturedUiDraw(const DrawContext& drawContext);
    // The clip positions of the draw's vertices, worked out on the CPU from its bound vertex buffers. Returns false when
    // a buffer or the shader cannot be read, as for a draw from user memory.
    bool readClipPositions(const DrawContext& drawContext, std::vector<Vector4>& positions);
    // True when the draw's positions go through a perspective with the scene camera's projection.
    bool drawsThroughSceneCamera();
    const DxvkImage* boundTargetImage() const;
    // Sets the categories rtx.worldSpaceCapture.autoCategories derives from the render state on the active draw.
    void applyAutoCategories();
    // rtx.worldSpaceCapture.autoTagTextures: adds the texture to the list once per session.
    void autoTagTexture(XXH64_hash_t texture, RtxOption<fast_unordered_set>& list, const char* listName);
    fast_unordered_set m_autoTaggedTextures;
    void recordDrawCensus(PrepareDrawFlags flags);
    void logDrawCensus();

    // rtx.shaderLights: reads the light of the bound pixel shader's light pass and sends it to Remix, once per light and
    // frame.
    void collectShaderLight();
    // rtx.gameSky: adds the bound shaders' values of the configured constants to this frame's votes.
    void observeGameSky();
    // rtx.gameSky: turns the frame's votes into the sky's sun and moon and logs the source. Returns the game's sky for
    // this frame, or nothing when the sky's settings place the sun.
    std::optional<RtxNumos::GameSky> resolveGameSky();
    // rtx.gameSky: once per frame, resolves the game's sky and gives it to the sky.
    void submitGameSky();
    struct GameSkyReader {
      // The configured names, re-parsed when an option changes.
      std::string sunSource;
      std::string moonSource;
      std::string switchSource;
      std::string clockSource;
      GameSkyConstant sun;
      GameSkyConstant moon;
      GameSkyConstant moonSwitch;
      GameSkyConstant clock;
      // Per shader (by bytecode hash and stage), the float register each configured constant sits at, or -1.
      struct Registers {
        int sun = -1;
        int moon = -1;
        int moonSwitch = -1;
        int clock = -1;
      };
      fast_unordered_map<Registers> registers;
      GameSkyVotes sunVotes;
      GameSkyVotes moonVotes;
      GameSkyVotes switchVotes;
      GameSkyVotes clockVotes;
      bool drew = false;
      GameSkyTracker tracker;
      std::chrono::steady_clock::time_point lastFrame;
      bool timed = false;
      GameSkyRoute route = GameSkyRoute::Settings;
      bool routeLogged = false;
      // Drawn time without the sun before it was ever found.
      float undecidedSeconds = 0.f;
      bool moonLogged = false;
      bool moonWasDominant = false;
      // The sky was last given a game sky.
      bool sent = false;
      // Since the last summary line.
      struct Counts {
        uint32_t frames = 0;
        uint32_t gameFrames = 0;
        uint32_t heldFrames = 0;
        uint32_t outvotedFrames = 0;
        uint32_t moonFrames = 0;
      } counts;
    } m_gameSky;
    void collectVertexShaderLights();
    void collectPixelShaderLights();
    fast_unordered_set m_pixelLightsLogged;
    // The space and axis order validated for pixel shader lights, keyed by the registers that hold the light
    // positions. Shaders whose surface position cannot be traced, such as those that index their world matrices,
    // use the space a shader with the same light registers was validated in.
    struct PixelLightSpace {
      uint32_t permutation = 0;
      bool world = true;
    };
    fast_unordered_map<PixelLightSpace> m_pixelLightSpaces;
    void applyShaderEmission();
    // rtx.worldSpaceCapture.translucentBlends: an untextured sheet blended by its source alpha becomes thin glass.
    void applyTranslucentBlend();
    // rtx.worldSpaceCapture.sceneCopyGlass and sceneCopyPaint: a solid draw whose shader mixes a copy of the scene into
    // its colour becomes glass or a blended surface. See documentation/WorldSpaceShaderCapture.md, "Objects mixed with a
    // copy of the scene".
    void applySceneCopy();
    // The draw as water (dxsoWater) with the samplers it reads a copy of the scene from, which are bound render targets
    // read at the pixel's own place on the screen. Invalid for a blended draw.
    DxsoWater findWater();
    // The samplers of the draw that read a bound render target at the pixel's own place on the screen, one bit each.
    uint32_t sceneCopyTargets();
    // The stage of the water's normal map that makes its ripples: one of water.normalSamplers holding a 2D texture
    // of a format water_normals reads, with a coordinate the vertex shader writes. Sets its texcoord selector.
    uint32_t findWaterNormalStage(const DxsoWater& water, uint32_t& texcoordSelector);
    // A texture for a material from RGBA8 texels, one entry of levels per mip level. The material is told apart by hash.
    Rc<DxvkImageView> createMaterialImage(VkExtent3D extent, std::vector<std::vector<uint8_t>> levels, XXH64_hash_t hash, const char* pName);
    // The water's normal map in the octahedral encoding translucent materials read, at
    // rtx.worldSpaceCapture.waterNormalStrength, made once per image from the texture's own levels, or by
    // drawnWaterNormalMap for a render target. Null when a level cannot be read.
    Rc<DxvkImageView> waterNormalMap(D3D9CommonTexture& texture);
    fast_unordered_map<Rc<DxvkImageView>> m_waterNormalMaps;
    // One texel of the water's own colour, with its share in alpha (rtx.worldSpaceCapture.waterColorConstants).
    // Null when the draw's shader names no colour or shows nothing of it.
    Rc<DxvkImageView> waterLayer();
    fast_unordered_map<Rc<DxvkImageView>> m_waterLayers;
    // rtx.worldSpaceCapture.waterWithoutWalls: the limit of each water mesh at its place, or none.
    std::optional<float> findWaterFloor(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                                        const DrawContext& drawContext, int vertexIndexOffset);
    fast_unordered_map<std::optional<float>> m_waterFloors;
    // The reasons already logged for water that is taken with all its triangles.
    std::unordered_set<std::string> m_waterWallReasons;
    // The same for a normal map the game draws itself, such as ripples it blends from scrolled noise. Written on the GPU
    // once in every frame that shows it. One entry per render target, dropped when no water has shown it for a while.
    struct DrawnRipples {
      Rc<DxvkImageView> source;
      Rc<DxvkImageView> ripples;
      std::vector<Rc<DxvkImageView>> levels;
      uint64_t frame = 0;
    };
    Rc<DxvkImageView> drawnWaterNormalMap(const Rc<DxvkImageView>& view);
    std::unordered_map<const DxvkImage*, DrawnRipples> m_drawnRipples;
    uint32_t m_drawnRipplesFound = 0;
    // What the bound pixel shader's constants alone decide of its colour.
    const DxsoColourForm& colourForm() const;
    // rtx.worldSpaceCapture.flatPaintOutlines: whether the draw paints one constant colour inside the alpha of one bound
    // texture. That texture is then its colour texture (findAutoAlbedoStage), and applyFlatPaint gives it the colour.
    bool flatPaint(DxsoFlatPaint& paint) const;
    void applyFlatPaint();
    // rtx.worldSpaceCapture.cubeMapMirrors: a draw whose whole colour is a reflection from a cube map becomes a mirror.
    void applyMirror();
    // rtx.worldSpaceCapture.unlitColorIntensity: a solid draw in one plain colour without light emits that colour, and
    // with unlitTextures also one that shows a texture or its vertex colours without light. With unlitFirstPersonLayers
    // alpha-blended draws of a first-person pass do the same, and with unlitBrightLayers those in the world whose
    // constant is above 1.
    void applyUnlitColour(uint32_t albedoStage);
    // The same for a layer that is added to the picture: its emission takes the constant's colour and strength.
    void applyAddedColour(uint32_t albedoStage);
    // rtx.worldSpaceCapture.brightenedLayers: adds the constant of DxsoSurfaceColour::brightened to a blended layer's colour.
    void applyBrightenedLayer(uint32_t albedoStage);
    // rtx.worldSpaceCapture.materialGlowIntensity: a solid, lit draw emits its texture in the material state's emissive colour.
    void applyMaterialGlow();
    fast_unordered_set m_materialGlowLogged;
    fast_unordered_set m_sceneCopyLogged;
    fast_unordered_set m_constantSheetsLogged;
    fast_unordered_set m_flatPaintLogged;
    // rtx.worldSpaceCapture.litPremultipliedLayers: gives a lit premultiplied layer the alpha blend, which does not glow.
    void applyPremultipliedLayer();
    // rtx.worldSpaceCapture.paintedLayersAsDecals: decides how a lit layer, or a blended pass of baked ground, is traced
    // (material_probe::layerTrace), and remembers the opaque draws that layers can lie on.
    void layPaintOnSurfaceBelow();
    // Names the vertices, vertex shader and placement of the current draw, which a layer shares with the surface in its
    // plane. 0 without a vertex buffer.
    uint64_t planeKey();
    // Whether the current draw is a blended layer that a depth test keeps on an opaque surface of the same plane.
    bool liesOnOpaqueDraw();
    // The planes an opaque draw that writes depth was drawn in, by planeKey, and the surfaces such draws drew.
    fast_unordered_set m_opaquePlanes;

    // rtx.worldSpaceCapture.shaderLayers: the draw's albedo mixed from several textures. See documentation/ShaderLayers.md.
    // Reads the draw's layer recipe, before the ground verdict.
    void prepareShaderLayers();
    // Decides how a draw with a recipe is shown once the ground verdict is known ("Routes").
    void routeShaderLayers();
    // Shows a blended pass of layered ground: as a further group of the surface it was drawn over, or as a decal, or hides
    // it ("Blended passes").
    void routeBlendedLayers();
    // How the current draw's blend joins the colour below (SHADER_LAYERS_MODE_*), or nothing when no mode says it.
    std::optional<uint8_t> layerBlendMode() const;
    // Builds the draw's layered description from its recipe and maps, or returns null when they do not fit the record.
    std::shared_ptr<const LayeredSurfaceDesc> describeShaderLayers(const DxsoLayerRecipe& recipe, const std::array<DxsoLayerHitMap, 7>& maps,
                                                                   uint8_t mode = SHADER_LAYERS_MODE_BASE);
    // The draws of this frame that the scene shows with layers, each with the later passes over the same mesh.
    struct LayerStack {
      uint64_t handle = 0;
      std::shared_ptr<const LayeredSurfaceDesc> base;
      std::vector<std::shared_ptr<const LayeredSurfaceDesc>> groups;
      // capturedCoordinateKey of the draw's two captured coordinates, 0 for one that its layers do not use.
      std::array<XXH64_hash_t, 2> coordinates = {};
      // A pass over the mesh is shown as a decal, so the ones after it are decals too and stay above it.
      bool closed = false;
    };
    std::vector<LayerStack> m_layerStacks;
    // The stack of the newest opaque draw of each surface (WorldSpaceDraw::surface).
    std::unordered_map<uint64_t, size_t> m_layerStackOfSurface;
    // The stack the current draw lies on, or null.
    LayerStack* layerStackBelow();
    // Whether the current draw's mix gives at a hit on the stack's surface what it gives on the draw's own.
    bool joinsLayerStack(const LayerStack& stack, const LayeredSurfaceDesc& desc) const;
    // Names what decides a captured texture coordinate of the current draw's vertices, by its selector (captureTexcoordSelector
    // or captureSecondSelector) and its texcoord usage index, or -1.
    XXH64_hash_t capturedCoordinateKey(uint32_t selector, int texcoord) const;
    // The keys of the two captured coordinates that desc reads, and 0 for one it does not.
    std::array<XXH64_hash_t, 2> capturedCoordinateKeys(const LayeredSurfaceDesc& desc) const;
    // Whether the current draw is a later pass over a mesh shown with layers that can join them, although
    // rtx.worldSpaceCapture.skipRepeatPasses keeps later passes out of the scene.
    bool paintsLayeredMesh();
    // Records the stack of the current draw once the frontend has decided about it. own: the draw's own layers, or null.
    void noteLayerStack(const std::shared_ptr<const LayeredSurfaceDesc>& own);
    // Gives the scene the frame's finished stacks. Before the frame's batch is taken.
    void sendLayerStacks();
    // The textures of blended passes by id, to leave out a pass whose texture the game keeps writing.
    std::unordered_map<uint64_t, TextureRewrites> m_layerTextureRewrites;
    // rtx.worldSpaceCapture.logShaderLayers: the count of draws by route, every 300 frames.
    void logShaderLayerCensus();
    struct LayerRecipe {
      DxsoLayerRecipe recipe;
      bool logged = false;
      // A failed recipe is worked out again for a draw under other constants, at most kLayerRecipeTries times
      // ("Cache keys"). triedConstants is the hash of the pixel constants it was last worked out under.
      uint32_t tries = 0;
      XXH64_hash_t triedConstants = 0;
    };
    struct LayerShader {
      DxsoLayerShader shader;
      bool logged = false;
      // The mix by vertex weights (weightedPaints), and the recipe of its first paint alone, whose coordinate all paints share.
      std::optional<DxsoWeightedPaints> weighted;
      LayerRecipe firstPaint;
    };
    std::unordered_map<XXH64_hash_t, std::unique_ptr<LayerShader>> m_layerShaders;
    // The pixel shader's mix by vertex weights, worked out at the first draw that asks for it.
    const DxsoWeightedPaints& weightedPaints(LayerShader& shader);
    // The vertex shader outputs whose weights an opaque draw captures (D3D9RtxVertexCaptureData::weightSelector), or 0.
    uint32_t findWeightSelector();
    // Shows a draw that captures weights with its paints, or leaves it as it is.
    void routeWeightedPaints();
    std::shared_ptr<const LayeredSurfaceDesc> describeWeightedPaints(const DxsoWeightedPaints& mix, const DxsoLayerHitMap& map);
    std::shared_ptr<const LayeredSurfaceDesc> shareLayerDesc(LayeredSurfaceDesc&& desc);
    // The pixel shader's expressions, worked out at its first draw. Also for rtx.worldSpaceCapture.textureRolesFromShader.
    LayerShader& analysedPixelShader(const D3D9CommonShader& shader);
    static constexpr uint32_t kLayerRecipeTries = 8;
    // Failed recipes worked out again in one frame, for families without and with a valid recipe: at most one and
    // kLayerRetriesPerFrame.
    static constexpr uint32_t kLayerRetriesPerFrame = 4;
    uint32_t m_layerRetryFrame = 0;
    std::array<uint32_t, 2> m_layerRetries = {};
    // The recipes of one pixel shader under one state, by the values of the constants they depend on ("Cache keys").
    struct LayerFamily {
      DxsoLayerKeyFamily keys;
      std::unordered_map<XXH64_hash_t, std::unique_ptr<LayerRecipe>> recipes;
    };
    std::unordered_map<XXH64_hash_t, LayerFamily> m_layerFamilies;
    size_t m_layerRecipeCount = 0;
    // The maps of a recipe's textures (paints, mask, detail) and of its gain, by the recipe's textures and the vertex
    // constants that reach them.
    struct LayerMaps {
      std::array<DxsoLayerHitMap, 7> maps;
      bool valid = false;
      std::string reason;
      // The second texture coordinate that would make the maps valid (captureSecondSelector), or 0, and the frame a draw
      // first asked for it.
      uint32_t missingCoordinate = 0;
      uint32_t missingFrame = UINT32_MAX;
    };
    std::unordered_map<XXH64_hash_t, LayerMaps> m_layerMaps;
    // The maps of the draw's recipe, fitted the first time the route asks for them in a draw ("Cache keys").
    // Returns null when the draw has no replay.
    LayerMaps* layerMaps();
    // The second texture coordinates that layered draws capture, by the draw's shaders and its first captured coordinate.
    // An entry never changes, so a surface is captured again at most once because of it.
    std::unordered_map<XXH64_hash_t, uint32_t> m_secondTexcoordSelectors;
    XXH64_hash_t secondTexcoordKey() const;
    uint32_t findSecondTexcoordSelector() const;
    // Captures, from the next frame on, the second coordinate that a layered draw without valid maps misses.
    void captureMissingCoordinate(LayerMaps& maps);
    // The draw being prepared.
    struct LayerDraw {
      bool active = false;
      const LayerShader* pShader = nullptr;
      XXH64_hash_t pixelHash = 0;
      LayerRecipe* pStored = nullptr;
      const DxsoLayerRecipe* pRecipe = nullptr;
      // Set once layerMaps ran for the draw.
      bool mapsTried = false;
      LayerMaps* pMaps = nullptr;
      std::shared_ptr<const LayeredSurfaceDesc> desc;
      // Why describeShaderLayers gave no description, and the sampler it is about, or -1.
      const char* refusal = "";
      int refusedSampler = -1;
      // The draw was hidden before the ground rules, by its texture's category.
      bool hiddenByCategory = false;
    };
    LayerDraw m_layerDraw;
    // Descriptions by content, so draws of the same content share one.
    std::unordered_map<XXH64_hash_t, std::shared_ptr<const LayeredSurfaceDesc>> m_layerDescs;
    // Whether the game's shaders work on linear colours: most mixes of the last frame that had enough of them read a paint
    // through an sRGB view. See documentation/ShaderLayers.md, "Colour space".
    void voteColourSpace(const DxsoLayerRecipe& recipe);
    bool readsLinearPaint(const DxsoLayerRecipe& recipe) const;
    bool m_gameLightsLinear = false;
    uint32_t m_colourSpaceFrame = UINT32_MAX;
    uint32_t m_linearMixes = 0;
    uint32_t m_encodedMixes = 0;
    // Planes and surfaces of opaque draws shown with layers. A blended pass over them is a pass of layered ground.
    std::unordered_set<uint64_t> m_layeredPlanes;
    // Whether some ground has left the ground bake to show layers of its own.
    bool m_layeredGround = false;
    // Why a blended pass of layered ground is not shown.
    enum class LayerHidden : uint8_t {
      Blend,        // no group mode says its blend
      Coverage,     // its alpha is not the mix's coverage
      Coordinates,  // its textures' coordinates cannot be found at a hit
      Rewritten,    // a texture was written in two frames in a row
      Texture,      // the record cannot hold its textures (LayerDraw::refusal)
      Added,        // it only adds light, over another mesh
      Count
    };
    struct LayerCensus {
      uint64_t layered = 0;
      uint64_t layeredOutOfBake = 0;
      uint64_t weighted = 0;
      uint64_t colourOnly = 0;
      uint64_t waitingForFacing = 0;
      uint64_t oneTexture = 0;
      // Blended passes of layered ground: joined to the surface below, shown as decals, and hidden by reason.
      uint64_t merged = 0;
      uint64_t decals = 0;
      std::array<uint64_t, size_t(LayerHidden::Count)> hidden = {};
      // Surfaces the scene built again because their passes changed after their draw.
      uint64_t restacked = 0;
      uint64_t noRecipe = 0;
      uint64_t noMaps = 0;
      uint64_t secondCoordinate = 0;
      uint64_t notReplayed = 0;
      uint64_t lifted = 0;
      uint64_t newKeys = 0;
      uint64_t retried = 0;
      // Recipes worked out under moved constants, to find those that do not matter.
      uint64_t shifted = 0;
      double analysisMs = 0.0;
      double maxKeyMs = 0.0;
      uint64_t newMapKeys = 0;
      double mapMs = 0.0;
      double maxMapMs = 0.0;
      // rtx.worldSpaceCapture.checkShaderLayerKeys: stored results checked, and those that differed.
      uint64_t checked = 0;
      uint64_t recipeDifferences = 0;
      uint64_t mapDifferences = 0;
    };
    LayerCensus m_layerCensus;
    // rtx.worldSpaceCapture.logShaderLayers: names each pair of shaders whose blended pass stays hidden, once per reason.
    void logHiddenPass(LayerHidden reason);
    std::unordered_set<uint64_t> m_loggedHiddenPasses;
    // rtx.worldSpaceCapture.orderCoplanarSurfaces: lifts the current opaque draw over the opaque draws of this frame in its
    // plane, and a draw with a depth bias towards the camera over every surface. See documentation/ShaderLayers.md,
    // "Surfaces in the same plane".
    void orderCoplanarSurface();
    struct PlaneDraw {
      GroundFacing facing;
      uint32_t rank = 0;
    };
    std::vector<PlaneDraw> m_planeDraws;
    uint32_t m_planeDrawsFrame = UINT32_MAX;
    // rtx.worldSpaceCapture.unlitFirstPersonLayers: brings each unlit layer of a held object a little nearer to the eye than
    // the layers drawn before it. See documentation/WorldSpaceShaderCapture.md, "Untextured surface colour".
    void orderFirstPersonLayer();
    uint32_t m_firstPersonLayers = 0;
    uint32_t m_firstPersonLayersFrame = UINT32_MAX;
    // rtx.materialProbe.groundWeightedPaints: whether the current draw is a blended pass that mixes paints by a weight map
    // (dxsoWeightedPaints) and may join the ground bake as a layer. Logs each such pixel shader once.
    bool mixesGroundPaints();
    fast_unordered_set m_paintMixShadersLogged;
    // Per pixel shader, by bytecode hash: what it writes to its output alpha.
    fast_unordered_map<DxsoAlphaOutput> m_layerAlphas;
    // Whether the draw's blend lays a sheet over the scene by its source alpha, which translucentBlends shows as glass.
    bool isTranslucentSheetBlend() const;
    // Whether a blended untextured draw takes its colour only from render targets or depth buffers, which the path
    // tracer cannot read as a material. See documentation/WorldSpaceShaderCapture.md, "Passes coloured by a render target".
    bool isUnreadableTargetLayer() const;
    // rtx.worldSpaceCapture.renderedPictures: the sampler that holds a picture the game rendered for the surface, or
    // kNoAlbedoStage. See documentation/WorldSpaceShaderCapture.md, "Pictures the game renders for a surface".
    uint32_t renderedPictureStage() const;
    // Per vertex and pixel shader pair: the samplers read at the mesh's own coordinates, one bit each (dxsoMeshSamplers).
    mutable fast_unordered_map<uint32_t> m_meshSamplers;
    std::string m_emissionSelectionSource;
    fast_unordered_set m_emissionShaders;
    fast_unordered_set m_emissionLogged;
    fast_unordered_set m_vertexLightsLogged;
      bool isShaderLightPass();
    fast_frame_set m_shaderLightsThisFrame;
      std::string m_shaderLightPassSource;
      std::vector<std::string> m_shaderLightPassNames;
      fast_unordered_map<uint32_t> m_shaderLightPassMasks;
      uint32_t m_shaderLightPassesReplaced = 0;
      uint32_t m_shaderDiffusePassesPromoted = 0;
      struct ShaderLightingSurface {
        ShaderMaterialPasses passes;
        TextureRef normal;
        // The lighting base's alpha test, which the texture multiplied over it takes over when the base read its cut from
        // the same texture. The later passes draw only where the base left its depth, so they have no test of their own.
        bool alphaTest = false;
        VkCompareOp alphaTestCompareOp = VK_COMPARE_OP_ALWAYS;
        uint8_t alphaTestReference = 0;
        std::array<uint64_t, caps::MaxTexturesPS> baseTextures = {};
        // The pixel shader of an opaque pass whose only colour is a glow.
        XXH64_hash_t glowShader = 0;
        // The lighting base's emission map and how strongly it glows. The texture multiplied over the base scales it too.
        Rc<DxvkImageView> emissionMap;
        Vector3 emissionTint = Vector3(1.f);
        bool emissionOnlyMarked = true;
        float emissiveIntensity = 0.f;
      };
      fast_unordered_map<ShaderLightingSurface> m_shaderLightingSurfaces;
      // The entry of the surface a draw lies on. Multipass layouts can bind different vertex streams for the same index
      // range, so the index range names the surface. place is the draw's placementKey.
      ShaderLightingSurface& shaderLightingSurface(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                                                   const DrawContext& drawContext, XXH64_hash_t place);
      uint32_t m_shaderLightLogFrames = 0;
    void logUiTextureBindings(uint32_t albedoStage);

    // The parsed name options that are looked up outside the capture plans, refreshed when an option string changes.
    struct WorldSpaceCaptureNames {
      std::string albedoSource;
      std::string materialColorSource;
      std::vector<std::string> materialColor;
      std::vector<std::string> albedo;
    } m_worldSpaceNames;

    // What the captured draws look up of their shaders. See documentation/WorldSpaceShaderCapture.md, "Capture plans".
    mutable D3D9CapturePlans m_capturePlans;
    // The plans of the bound shaders. The references hold until refreshCapturePlans runs again.
    const capture_plan::VertexPlan& vertexPlan() const;
    const capture_plan::PixelPlan& pixelPlan() const;
    D3D9CapturePlans::Pair& shaderPairPlan() const;
    // Makes the plans follow the options. Runs before anything of a draw reads a plan.
    void refreshCapturePlans();
    // rtx.worldSpaceCapture.checkCapturePlans: works out the bound shaders' plans again and logs what differs.
    void checkCapturePlan();
    void reportCapturePlanDifference(const char* pAnswer);
    void logCapturePlanCheck();
    // rtx.worldSpaceCapture.opacitySamplers as the results in m_cutoutShaders were found with.
    std::string m_cutoutOpacitySamplers;
    // Checks and differences since the last report.
    struct CapturePlanCheck {
      uint64_t draws = 0;
      uint64_t differences = 0;
      uint64_t hiddenSets = 0;
      uint64_t hiddenSetDifferences = 0;
    };
    CapturePlanCheck m_capturePlanCheck;
    uint32_t m_capturePlanWarnings = 0;

    // rtx.worldSpaceCapture.checkCaptures: what one checked draw needs once its captures are read back. See
    // documentation/WorldSpaceShaderCapture.md, "Checking the captured positions".
    struct CaptureCheckRecord {
      CaptureCheckInput input;
      uint64_t vertexShader = 0;
      uint64_t pixelShader = 0;
      DxvkBufferSlice captured;
      // The draw's own capture, which holds the game's raw clip positions, and a second replay of the draw, when the
      // draw has a replay. The own capture runs with captureData changed to store the clip position, and the replays
      // run with captureData itself.
      DxvkBufferSlice own;
      DxvkBufferSlice repeat;
      D3D9RtxVertexCaptureData captureData = {};
      // The instances the replay drew.
      uint32_t replayInstances = 0;
      // The render target and viewport sizes, and whether they are the scene's, and whether the capture placed the
      // draw with the main camera instead of the draw's own camera constants.
      uint32_t targetWidth = 0;
      uint32_t targetHeight = 0;
      bool sceneTarget = false;
      bool mainCamera = false;
      // The replay tagged the vertices its transform places (D3D9RtxVertexCaptureData::hiddenTagW).
      bool hiddenTag = false;
      bool hiddenSetMayChange = false;
      // The draw's number among the draws of its vertex shader, counted from 0, and the game's frame it belongs to.
      uint32_t shaderDraw = 0;
      uint32_t frame = 0;
      // rtx.worldSpaceCapture.checkShaders names the draw's shader.
      bool everyDraw = false;
      // The indices could not be read on the host, so the used slots are unknown.
      bool indicesUnknown = false;
      bool replayed = false;
      // The draw reused kept vertices, which the check compares with the draw's own capture of this frame.
      bool kept = false;
      bool deferred = false;
      // The main camera moved since the previous frame when the draw was captured.
      bool cameraMoving = false;
      // One line about a stream-instanced draw, empty for other draws.
      std::string instancing;
      // rtx.worldSpaceCapture.checkCaptures logs the draw. A draw sampled only for the cross-check is not logged.
      bool logged = true;
      // rtx.worldSpaceCapture.unprojectedCapture 2 compares the draw's replay with its unprojected clip positions, and
      // the comparison is skipped when the camera the draw was captured with is not this frame's.
      bool crossCheck = false;
      bool crossCheckSkipped = false;
      // The cross-check unprojected with the draw's own camera, which its plan placed it with, instead of the frame
      // camera.
      bool crossCheckOwnCamera = false;
      // The draw's object, for following one of its points over the report window (CrossCheckWobble), 0 for none.
      uint64_t wobbleKey = 0;
    };
    // rtx.worldSpaceCapture.unprojectedCapture 2: the cross-check per vertex shader since the last capture report.
    // Filled on the CS thread and read by the capture report, hence the mutex, which also guards m_captureCheckInterval.
    // The pooled offsets stop growing at kMaxCrossCheckSamples.
    struct CrossCheckTotals {
      uint32_t draws = 0;
      uint32_t skipped = 0;
      // Draws unprojected with the draw's own camera and with the frame camera.
      uint32_t ownCamera = 0;
      uint32_t frameCamera = 0;
      uint64_t vertices = 0;
      float maxOffset = 0.f;
      float maxShare = 0.f;
      float largestObject = 0.f;
      std::vector<float> offsets;
      std::vector<float> shares;
      // Draws placed with their own camera, unprojected with the frame camera as well when it is proven to be this
      // frame's: how far the two cameras of one frame place the same draw apart.
      uint32_t secondDraws = 0;
      uint64_t secondVertices = 0;
      float secondMaxOffset = 0.f;
      float secondMaxShare = 0.f;
      std::vector<float> secondOffsets;
      std::vector<float> secondShares;
    };
    static constexpr size_t kMaxCrossCheckSamples = 16384;
    // rtx.worldSpaceCapture.unprojectedCapture 2: one point of a draw placed with its own camera, followed over the
    // report window under the draw's own placement and under the frame camera's unprojection. A still object's point
    // stays where it is under the placement that is right. Guarded by m_checkReportMutex.
    struct CrossCheckWobble {
      uint64_t vertexShader = 0;
      int32_t anchor = -1;
      Vector3 firstOwn { 0.f, 0.f, 0.f };
      Vector3 firstFrame { 0.f, 0.f, 0.f };
      bool hasFrame = false;
    };
    struct CrossCheckWobbleTotals {
      uint32_t objects = 0;
      uint32_t samples = 0;
      uint32_t frameSamples = 0;
      float maxOwn = 0.f;
      float maxFrame = 0.f;
    };
    fast_unordered_map<CrossCheckWobble> m_crossCheckWobble;
    fast_unordered_map<CrossCheckWobbleTotals> m_crossCheckWobbleTotals;
    dxvk::mutex m_checkReportMutex;
    fast_unordered_map<CrossCheckTotals> m_crossCheck;
    struct CaptureCheckPending {
      std::shared_ptr<CaptureCheckRecord> record;
      Rc<DxvkBuffer> captured;
      Rc<DxvkBuffer> own;
      Rc<DxvkBuffer> repeat;
    };
    struct CaptureCheckTotals {
      uint32_t draws = 0;
      // Scene-target draws with unwritten slots, a differing repeat or a p99 distance of 1 pixel or more, and the
      // worst p99 of scene-target draws and of draws to other targets.
      uint32_t failed = 0;
      float worstSceneP99 = 0.f;
      float worstOtherP99 = 0.f;
      // The worst p99 placement distance of scene-target draws, with the camera still and moving.
      float worstStillPlacement = 0.f;
      float worstMovingPlacement = 0.f;
      // The same for draws that reused kept vertices, which show what the scene holds from an earlier frame.
      float worstKeptStillPlacement = 0.f;
      float worstKeptMovingPlacement = 0.f;
      uint32_t keptDraws = 0;
      uint64_t referenced = 0;
      uint64_t unwritten = 0;
      uint64_t ownUnwritten = 0;
      uint64_t outOfRange = 0;
      uint64_t notFinite = 0;
      uint64_t repeatDiffers = 0;
      uint64_t hidden = 0;
      uint64_t hiddenTriangles = 0;
    };
    // Whether this draw of the vertex shader is one rtx.worldSpaceCapture.checkCaptures samples. Writes the draw's number
    // among the shader's draws.
    bool sampleCaptureCheck(uint64_t vertexShader, bool cameraMoving, uint32_t& shaderDraw);
    // rtx.worldSpaceCapture.checkShaders and its parsed list.
    std::string m_captureCheckList;
    std::vector<uint64_t> m_captureCheckShaders;
    // Copies a checked draw's captures to host memory. Runs on the CS thread after the draw's replays.
    void queueCaptureCheck(DxvkContext& ctx, std::shared_ptr<CaptureCheckRecord> record);
    // Checks and logs the read-backs the GPU has finished. Runs on the CS thread.
    void finishCaptureChecks();
    fast_unordered_map<uint32_t> m_captureCheckDraws;
    // Draws of each vertex shader captured while the main camera moved, for checkIntervalMoving.
    fast_unordered_map<uint32_t> m_captureCheckMovingDraws;
    std::vector<CaptureCheckPending> m_captureChecks;
    // rtx.worldSpaceCapture.checkCaptures: the checks per vertex shader since the last capture report, which the report
    // sums up in one line per shader, since the per-draw lines are held back by the repeat limit.
    fast_unordered_map<CaptureCheckTotals> m_captureCheckInterval;

    // Ground facing checks: one read-back of a replayed draw's captured vertices per surface (mesh range and placement)
    // that asked for one, to tell whether it lies flat enough for the top-down terrain bake. The render thread reads them
    // back and writes the result; the application thread asks for and reads results under m_upFacingMutex.
    struct UpFacingRequest {
      uint64_t key = 0;
      // The read-back measures the facing for upFacing, writes a mesh dump when dumpHeader is set, or both.
      bool facing = true;
      std::string dumpHeader;
      DxvkBufferSlice captured;
      uint32_t vertexCount = 0;
      std::vector<uint32_t> indices;
      Vector3 up;
    };
    struct UpFacingPending {
      std::shared_ptr<UpFacingRequest> request;
      Rc<DxvkBuffer> buffer;
    };
    struct UpFacingResult {
      bool done = false;
      // Application thread frame of the request, and once it is done the last frame the facing was asked for.
      uint32_t requestedFrame = 0;
      // Counts the finished read-backs.
      uint32_t serial = 0;
      // The read-back with the most triangles, and the last one.
      GroundFacing facing;
      GroundFacing latest;
      // The union of the bounds of all read-backs, for a candidate that starts anew.
      Vector3 minPos { 0.f, 0.f, 0.f };
      Vector3 maxPos { 0.f, 0.f, 0.f };
    };
    // A triangle whose face normal has at least this dot product with the up axis counts as facing up: a height field.
    static constexpr float kGroundUpDot = 0.3f;
    std::vector<UpFacingPending> m_upFacingPending;
    mutable dxvk::mutex m_upFacingMutex;
    fast_unordered_map<UpFacingResult> m_upFacingResults;
    // Application thread: keys whose next replayed capture is to be checked.
    fast_unordered_set m_upFacingWanted;
    // Application thread: asks for a facing check of the surface's next replayed capture. Returns the result once one
    // was read back, else nothing.
    std::optional<GroundFacing> upFacing(uint64_t surface);
    // Forgets a read-back that cannot run. An earlier result stays. The caller holds m_upFacingMutex.
    void dropUpFacing(uint64_t surface);
    // rtx.materialProbe.bakeGround: the captured surfaces (mesh range and placement) that a layered pass drew, and whether
    // they lie flat and large enough to bake as ground, and the surfaces of blended colour passes that may be lines painted
    // on ground. See documentation/ShaderMaterialProbe.md, "Ground composites".
    enum class GroundVerdict : uint8_t { Unmeasured, Ground, Tilted, Small, Line, Stacked, Solid };
    // What became of a pass over a candidate surface, for its log line.
    enum class GroundPassOutcome : uint8_t { NotJudged, Ground, NotGround, Deferred, Multiply, ByTexture, NoAnswer, NotColour, NoTexture,
                                             RecentTarget, Listed, Kept };
    // The names of GroundVerdict and GroundPassOutcome in the log.
    static constexpr const char* kGroundVerdicts[] = { "unmeasured", "ground", "tilted", "too small", "line", "stacked above other ground",
                                                 "line on a solid object" };
    static constexpr const char* kGroundOutcomes[] = { "not judged", "baked", "not ground", "waits for the camera", "multiply",
                                                 "terrain by texture", "no answer", "light or untextured", "no forced texture",
                                                 "samples a recent render target", "texture on a user list",
                                                 "shows its last bake while it waits for the camera" };
    struct GroundPassRecord {
      uint64_t key = 0;
      uint64_t pixelShader = 0;
      uint8_t blend = 0;
      GroundPassOutcome outcome = GroundPassOutcome::NotJudged;
      uint32_t forced = 0;
    };
    static constexpr size_t kGroundPassRecords = 12;
    // rtx.materialProbe.groundKeepsRoute: a pass that was baked, with the last answer that named its colour.
    struct GroundPass {
      uint64_t key = 0;
      GroundRoute route;
      std::shared_ptr<const MaterialProbe::Recipe> recipe;
    };
    static constexpr uint32_t kGroundMeasureWait = 15;
    static constexpr uint32_t kGroundMeasureWaitMax = 240;
    struct GroundSurface {
      GroundVerdict verdict = GroundVerdict::Unmeasured;
      // The facing and bounds of all its read-backs so far.
      GroundMeasurement measurement;
      // The last read-back taken into the measurement (UpFacingResult::serial), and the frame the last one was asked for.
      uint32_t measuredSerial = 0;
      uint32_t measureFrame = 0;
      // Vertex shaders whose capture of the surface ran again since it was last measured, and the one being measured.
      std::vector<uint64_t> recaptured;
      uint64_t measuring = 0;
      // The candidate below that made it stacked, 0 without one.
      uint64_t stackedOn = 0;
      // Frames between two read-backs. Doubles while they find nothing new.
      uint32_t measureWait = kGroundMeasureWait;
      // With rtx.materialProbe.logCensus: the keys drawn over it, and the frame its line is logged.
      std::vector<GroundPassRecord> passes;
      uint32_t logFrame = 0;
      std::vector<GroundPass> baked;
      // rtx.materialProbe.logGroundOutside: the draws of its opaque passes since the last report, those outside the bake,
      // and why the last of them was.
      uint32_t opaqueDraws = 0;
      uint32_t outsideDraws = 0;
      GroundPassOutcome outsideOutcome = GroundPassOutcome::NotJudged;
      GroundVerdict outsideVerdict = GroundVerdict::Unmeasured;
      // The buffers and draw range of its mesh, whatever they hold and wherever it is placed, and the last frame it was drawn.
      uint64_t range = 0;
      uint32_t drawnFrame = 0;
      // The last frame one of its passes waited for the frame camera.
      uint32_t deferredFrame = UINT32_MAX;
      // rtx.materialProbe.groundBeforeAnswer: the frame its passes began to wait (waitsForGround).
      uint32_t waitingSince = UINT32_MAX;
      // The recipe keys that counted this surface's verdict (GroundKey).
      std::vector<uint64_t> countedKeys;
      // A line candidate: no pass over the surface shows layers, and a blended colour pass made it a candidate.
      bool line = false;
      // A pass over the surface wrote depth without showing layers, so it is a solid object and its blended passes are
      // decals on it, not on the ground below.
      bool opaque = false;
      // A pass over the surface drew opaque and wrote depth, so the bake has texels its blended passes can cover.
      bool base = false;
      // rtx.materialProbe.groundWholeMesh: another piece of its mesh is ground with an opaque pass (m_groundMeshes).
      bool part = false;
      // Whether m_judgedSurfaces and m_flatSurfaces name it.
      bool judged = false;
      bool flat = false;
      // The verdict and kind its passes follow (see groundClass), which trail the measured ones by
      // rtx.materialProbe.groundFlipDelayFrames.
      HeldClass shown;
    };
    fast_unordered_map<GroundSurface> m_groundSurfaces;
    // The candidates that have a verdict, and of those the lines and the ones that were ground at some time. Every step of a
    // moving layered mesh is a candidate of its own, so the map holds thousands that no comparison needs to visit.
    std::vector<std::pair<uint64_t, GroundSurface*>> m_judgedSurfaces;
    std::vector<std::pair<uint64_t, GroundSurface*>> m_flatSurfaces;
    void listGroundSurface(uint64_t key, GroundSurface& surface);
    // How many surfaces name each surface as the one below them (GroundSurface::stackedOn).
    fast_unordered_map<uint32_t> m_groundStackedCounts;
    void setStackedOn(GroundSurface& surface, uint64_t below);
    // Surfaces that a blended colour pass would make line candidates, with the frame they were last drawn in. A line stays
    // where it is, so it becomes a candidate when it is drawn there again in the next frame. A particle never is.
    fast_unordered_map<uint32_t> m_groundLineSightings;
    bool seenAsLine(uint64_t surface);
    // rtx.materialProbe.groundStackGap: another measured candidate lies more than the gap below the surface, under at least
    // half of it: their triangles with rtx.materialProbe.groundStackByTriangles, else their whole boxes.
    bool stackedOver(const GroundSurface& upper, const GroundSurface& lower) const;
    // A candidate got its verdict: a ground surface above another candidate becomes stacked, and ground surfaces above
    // the new one do too.
    void updateStacking(uint64_t key);
    // A line is stacked when candidates lie under it and no ground surface among them reaches within the gap of it, so a
    // decal on a raised surface that keeps its own material is not painted onto the ground below.
    void updateLineStacking(GroundSurface& line);
    // The kind of a candidate follows from all passes over it: a layered pass makes a line candidate a ground candidate,
    // and an opaque pass without layers makes it solid.
    void updateKind(uint64_t key, bool layeredPass, bool opaquePass);
    // A candidate's verdict in the low bits and its line flag in bit 4.
    static uint8_t groundClass(const GroundSurface& surface) {
      return uint8_t(uint32_t(surface.verdict) | (surface.line ? 0x10u : 0u));
    }
    // Whether the candidate has a verdict that keeps its passes out of the bake, with no other one on its way: no read-back
    // is wanted or pending, and the shown class is the measured one. An unchanged pass over it can then be skipped.
    static bool staysOutsideGround(const GroundSurface& surface);
    // The verdict a facing gives a candidate of the surface's kind.
    GroundVerdict judgeFacing(const GroundSurface& surface, const GroundFacing& facing) const;
    // Judges a measured candidate anew from its measurement and the candidates around it.
    void judgeGround(uint64_t key, GroundSurface& surface);
    // Forgets candidates whose mesh the game has moved or rewritten since, such as a lot's ground dragged to another
    // place, so nothing counts as stacked above a place that no longer holds them.
    void forgetMovedGround();
    // Forgets candidates that were never drawn again before their facing was known, which is what each step of a moving
    // mesh leaves behind, and later their read-backs. The queues hold each candidate with the frame it was made or forgotten.
    void forgetPassedGround();
    std::deque<std::pair<uint64_t, uint32_t>> m_newGroundSurfaces;
    std::deque<std::pair<uint64_t, uint32_t>> m_passedGroundSurfaces;
    // Takes a finished read-back of the candidate, if there is one, and judges the candidate again when it changed.
    void measureGround(uint64_t key, GroundSurface& surface);
    // Whether the current draw's captured vertices are to be read back to measure its candidate again: the draw's vertex
    // shader hides a part of the surface that can change, and its capture ran again since.
    bool wantsGroundMeasurement(uint64_t key, bool captured);
    // Surfaces in m_groundSurfaces whose verdict is ground.
    uint32_t m_groundSurfaceCount = 0;
    std::vector<uint64_t> m_groundLogQueue;
    // With the ground census: pairs of candidate surfaces with opaque passes that lie in one plane over overlapping
    // footprints, where at least one of them is outside the bake, with their keys.
    void logCoplanarPairs() const;
    // Draw counts since the last census line.
    struct GroundCensus {
      uint32_t ground = 0;
      uint32_t facingUnmeasured = 0;
      uint32_t tilted = 0;
      uint32_t tooSmall = 0;
      uint32_t stacked = 0;
      uint32_t solid = 0;
      uint32_t promoted = 0;
      uint32_t deferred = 0;
      uint32_t multiply = 0;
      uint32_t waiting = 0;
      uint32_t forced = 0;
      uint32_t forcedUnmeasured = 0;
      uint32_t notColour = 0;
      uint32_t noTexture = 0;
      uint32_t byTexture = 0;
      uint32_t facingRequested = 0;
      uint32_t facingRetried = 0;
      uint32_t recentTarget = 0;
      uint32_t lines = 0;
      uint32_t lineListed = 0;
      uint32_t noBase = 0;
      uint32_t flipHeld = 0;
      uint32_t routeKept = 0;
      uint32_t meshParts = 0;
    } m_groundCensus;
    // Frames a facing read-back may stay unfinished before it is asked for again, as when the draw that was to carry
    // it was dropped before its submission.
    static constexpr uint32_t kUpFacingRetryFrames = 8;
    uint32_t m_groundCensusFrames = 0;
    // Application thread, once the draw's categories are known: judges whether the draw's surface is ground and, with the
    // bake, marks a pass over a ground surface for the ratio bake.
    // range: the draw's mesh range. mesh: the vertices it draws from, shared by every piece of one mesh. 0 when unknown.
    void decideGroundDraw(uint64_t range, uint64_t mesh);
    // rtx.materialProbe.groundWholeMesh: meshes with a piece that is ground by itself and has an opaque pass.
    fast_unordered_set m_groundMeshes;
    // rtx.worldSpaceCapture.logMeshIdentity: each logged pair of a surface and its record, hashed together. A surface
    // drawn by several passes a frame has one record per pass, and each pair is logged once.
    fast_unordered_set m_meshIdentities;
    // Recipe keys that drew a surface facing up, for blendsGroundPaints.
    fast_unordered_set m_groundPaintKeys;
    // rtx.materialProbe.groundBeforeAnswer: per recipe key, whether it was baked as ground and how many of its measured
    // surfaces were ground or not, and the bounds of the last surface baked.
    struct GroundKey {
      bool baked = false;
      uint32_t ground = 0;
      uint32_t other = 0;
    };
    fast_unordered_map<GroundKey> m_groundKeys;
    Vector3 m_groundBakedMin { 0.f, 0.f, 0.f };
    Vector3 m_groundBakedMax { 0.f, 0.f, 0.f };
    // Application thread, once the draw's categories are known: logs the draw's surface when its pair of surface and record
    // is new.
    void recordMeshIdentity();
    // rtx.worldSpaceCapture.dumpMeshes: the parsed list, the surfaces each listed value matched, the surfaces whose next
    // replayed capture is read back for a dump, and the application thread frame of each surface's last request.
    std::string m_meshDumpList;
    std::vector<uint64_t> m_meshDumpTargets;
    fast_unordered_map<uint32_t> m_meshDumpMatches;
    fast_unordered_set m_meshDumpWanted;
    fast_unordered_map<uint32_t> m_meshDumpRequested;
    // Surfaces whose dump was written, under m_upFacingMutex.
    fast_unordered_set m_meshDumpDone;
    // Application thread: asks for a dump of the draw's surface when the list names it.
    void decideMeshDump();
    // Writes a read-back's triangles to the dump file of its surface.
    void writeMeshDump(const UpFacingRequest& request, const uint8_t* pVertices);
    void logGroundCensus();
    // rtx.materialProbe.logGroundOutside: every 300 frames, the ground tiles drawn outside the bake or measured in part.
    void logGroundOutside();
    uint32_t m_groundOutsideFrames = 0;
    // Render thread, after the draw's replay wrote its captured vertices.
    void queueUpFacing(DxvkContext& ctx, std::shared_ptr<UpFacingRequest> request);
    void finishUpFacing();
    fast_unordered_map<CaptureCheckTotals> m_captureCheckTotals;

    // What the vertices of one mesh take through their index (findMeshReach).
    struct MeshReach {
      DxsoOutputReach registers = {};
      // rtx.worldSpaceCapture.reuseMovementPixels: the vertices its movement is tested on.
      capture_reuse::MovementSamples movement;
    };

    // The world-space capture of the draw being prepared.
    struct WorldSpaceCaptureDraw {
      bool active = false;
      // The captured surface: a hash of the mesh range and the placement.
      uint64_t surface = 0;
      bool vertexLightingResolved = false;
      // The draw's camera has another field of view than the scene's, as a first-person pass has.
      bool ownFieldOfView = false;
      // An alpha-blended draw that glows because of rtx.worldSpaceCapture.unlitFirstPersonLayers.
      bool unlitLayer = false;
      bool deferSubmission = false;
      uint64_t deferredSerial = 0;
      ShaderCameraPose reference;
      // Vertex shader float constant registers and the values the capture replay writes to them.
      std::vector<std::pair<uint32_t, Vector4>> patches;
      // Registers left out of the hashes (capture_plan::VertexPlan::unhashedRegisters).
      DxsoConstantMask unhashed = {};
      // rtx.worldSpaceCapture.reuseReachedRegisters: the registers the mesh's relative reads take (findMeshReach) and the
      // program they belong to. Null when they are not known, and every register such a read could take then counts.
      std::shared_ptr<MeshReach> pReach;
      const DxsoVertexProgram* pProgram = nullptr;
      // The object-to-world matrix the replay writes, which places the object for the frontend's instance matching.
      // Identity when the draw writes none.
      Matrix4 placement;
      // The draw's captured vertices, which only the replay writes.
      DxvkBufferSlice capturedVertices;
      // The capture inputs equal the last frame's, so neither the capture nor the replay runs.
      bool captureSkipped = false;
      // rtx.materialProbe.groundWeightedPaints: a repeat pass that rtx.worldSpaceCapture.skipRepeatPasses let through
      // because it mixes ground paints. It is hidden unless it joins the ground bake.
      bool paintMixRepeat = false;
      // rtx.worldSpaceCapture.shaderLayers: a repeat pass let through because it can join the layers of its mesh. It shows
      // only there.
      bool layerRepeat = false;
      // The capture entry the draw's vertices are kept in for the next frame (captureEntryKey), when it has one.
      XXH64_hash_t captureSlot = 0;
      bool hasCaptureSlot = false;
      // The draw's capture inputs (captureInputsKey), which tell instances of one mesh apart by their constants, 0 for none.
      XXH64_hash_t captureInputs = 0;
      // The stages of the draw's own normal map and of its color texture, for rtx.worldSpaceCapture.normalMapsFollowShader.
      uint32_t normalStage = kNoAlbedoStage;
      uint32_t colorStage = kNoAlbedoStage;
      // rtx.worldSpaceCapture.vertexColorFromShader: how the draw uses its vertex color.
      DrawVertexColor vertexColor;
      // rtx.worldSpaceCapture.sceneCopyWater: the draw is water (dxsoWater), and the stage of the normal map that makes
      // its ripples, whose coordinate the capture keeps, or kNoAlbedoStage.
      bool water = false;
      uint32_t waterNormalStage = kNoAlbedoStage;
      // rtx.worldSpaceCapture.waterWithoutWalls: the world height below which the water's mesh is only walls.
      std::optional<float> waterFloor;
      // D3D9RtxVertexCaptureData::texcoordSelector: the vertex shader output the material's color texture reads.
      uint32_t texcoordSelector = 0;
      // The vertex shader output that a texture of the draw's layers reads and the captured coordinate does not give, as a
      // cutout's selector names its coordinates (findCutout), or 0. A cutout takes its place in the captured vertices.
      uint32_t secondTexcoordSelector = 0;
      // The outputs that hold the draw's paint weights (findWeightSelector), or 0.
      uint32_t weightSelector = 0;
      // Which way the draw's shaders take its normal map, when followNormalMapDirection could prove it.
      std::optional<DxsoBumpFrame> normalFrame;
      // An instanced draw is captured per instance: instanceCount copies of instanceVertices vertices. The streams in
      // instancedStreams hold one element per instance. See documentation/WorldSpaceShaderCapture.md, Instanced draws.
      uint32_t instancedStreams = 0;
      uint32_t instanceCount = 1;
      uint32_t instanceVertices = 0;
      // The content of the instance streams' elements the draw reads, so draws of one mesh with other instances differ.
      XXH64_hash_t instanceData = 0;
      // Registers whose hashed value is the world value they stand for, for draws placed by a camera-relative clip
      // matrix (rtx.worldSpaceCapture.relativeClipMatrices).
      std::vector<std::pair<uint32_t, Vector4>> stableRegisters;
      // Registers a kept capture hashes with the values its vertices were captured with (decideCaptureReuse). Unlike
      // stableRegisters they are never world places.
      std::vector<std::pair<uint32_t, Vector4>> keptRegisters;
      // A multiplying blend over a camera-relative draw, which is left out of the scene unless it paints a lighting base.
      bool relativeMultiply = false;
      // The opaque draw's only colour is a glow, so a later pass can turn it into a lighting base.
      bool glowOnly = false;
      // The camera-relative draw was placed with its own camera from its own constants, so its
      // world positions do not depend on the main camera and it need not wait for this frame's camera.
      bool ownCamera = false;
      // The camera-relative draw fits a camera that its own camera position does not confirm, so it waits for this frame's.
      bool cameraUnconfirmed = false;
      // The draw was placed by a camera-relative clip matrix, and so its slot can be taken over on a failed fit.
      bool relativeFit = false;
      // The clip matrix only takes the camera's position back out, so the placement says nothing about the object's place.
      bool followsCamera = false;
      // The camera position the draw's positions are relative to, when its clip matrix is exactly a camera's.
      std::optional<Vector3> relativeEye;
      // The draw's fit failed, and it takes the last frame's vertices of its slot.
      bool keepAfterFailedFit = false;
      // The draw's own capture goes to the scratch buffer, which nothing reads: a replay writes its vertices, or it takes
      // kept ones. Without pixel work the draw then produces nothing.
      bool ownCaptureUnused = false;
      // No rule placed the draw, and its own clip position is unprojected with the frame camera
      // (rtx.worldSpaceCapture.unprojectedCapture 1). Untested: no four-register matrix reaches its position, so its
      // projection could not be compared with the scene's.
      bool unprojected = false;
      bool unprojectedUntested = false;
      // The registers of the one replaced matrix that takes positions to the replay's output, which the replay scales
      // by kHiddenTagScale when hiddenTag is set. See documentation/WorldSpaceShaderCapture.md, "Vertices a shader hides".
      uint32_t tagFirst = 0;
      uint32_t tagCount = 0;
      bool tagConflict = false;
      bool hiddenTag = false;
      // The tagged draw's captures can hide different vertices each time (evaluatePositionW).
      bool hiddenSetMayChange = false;
      // With hiddenSetMayChange: the key of the constants the position's w reads in this draw (positionWInputs), or 0
      // when there is none.
      XXH64_hash_t hiddenSetInputs = 0;
      // hiddenSetInputs with the draw's vertices, indices and shader (RasterGeometry::hiddenSetKey), or 0.
      XXH64_hash_t hiddenSetKey = 0;
      // The key in m_instancedMeshes that waits for the draw's asset hash, or 0.
      XXH64_hash_t newInstancedMesh = 0;
      // The key of the draw's mesh in m_recapturedDraws, or 0 when no model can take the draw's place.
      XXH64_hash_t recapturedMesh = 0;
      // The copies the draw places from a table and what works out their places (replaceTableCopies). Null without any.
      const TableCopyBatch* pTableCopies = nullptr;
      DxsoCopyPlacer* pCopyPlacer = nullptr;

      // Makes this the state of a draw nothing is known of. The lists keep their memory for the next draw.
      void reset() {
        WorldSpaceCaptureDraw empty;
        for (auto list : { &WorldSpaceCaptureDraw::patches, &WorldSpaceCaptureDraw::stableRegisters, &WorldSpaceCaptureDraw::keptRegisters }) {
          (this->*list).clear();
          (empty.*list).swap(this->*list);
        }
        *this = std::move(empty);
      }

      // The tint of the draw's emission map, and whether the draw emits only where the map marks it (emissionTexture).
      Vector3 emissionTint = Vector3(1.f);
      bool emissionOnlyMarked = true;
      // The matrix the replay writes to the tag's registers.
      Matrix4 tagMatrix;
      // A camera was divided out of the draw's matrix, so its numbers vary by rounding while the object stands still.
      bool measuredPlace = false;

      // Two replaced matrices could both lie on the position's path, and scaling one would not tag the vertices.
      void setTag(uint32_t first, uint32_t count, const Matrix4& matrix) {
        tagConflict = tagConflict || tagCount != 0;
        tagFirst = first;
        tagCount = count;
        tagMatrix = matrix;
      }
      // The capture placed the draw with the main camera instead of the draw's own camera constants.
      bool mainCamera = false;
      // The draw's check, when rtx.worldSpaceCapture.checkCaptures samples it.
      std::shared_ptr<CaptureCheckRecord> check;
      // An up-facing check this draw's replay feeds, or null.
      std::shared_ptr<UpFacingRequest> upFacing;
      // The draw's texture cutout (rtx.worldSpaceCapture.opacitySamplers). D3D9RtxVertexCaptureData holds the same
      // selector and terms.
      struct Cutout {
        bool active = false;
        uint32_t stage = 0;
        uint32_t channel = 0;
        bool negate = false;
        uint32_t selector = 0;
        float biasScale = 0.f;
        float biasConstant = 0.f;
        float gateScale = 0.f;
        float gateConstant = -1.f;
      } cutout;
    } m_worldSpaceDraw;

    // The cut test of each pixel shader on its rtx.worldSpaceCapture.opacitySamplers sampler, or without one on the only
    // sampler its kills read, keyed by bytecode hash.
    struct CutoutShader {
      uint32_t stage = UINT32_MAX;
      // The stage was found from the kills, not by name.
      bool fromKill = false;
      DxsoCutout test;
      // When the kills read draw constants, the test for each set of their values, keyed by a hash of the values.
      fast_unordered_map<DxsoCutout> testByConstants;
      // The cut of a fade without a texture, which applies to blended draws only.
      DxsoCutout fade;
      // What the shader writes to oC0.a, for translating the alpha test.
      DxsoAlphaOutput alpha;
      // When oC0.a reads draw constants, its form for each set of their values, keyed by a hash of the values.
      fast_unordered_map<DxsoAlphaOutput> alphaByConstants;
      // The shader has logged why a draw with it is not cut.
      bool loggedSkip = false;
      bool loggedSolidFade = false;
      bool loggedSoftEdge = false;
      // The shader has logged why its alpha test stays on the albedo's alpha.
      bool loggedAlpha = false;
      // The shader has logged a draw dropped since its constant alpha fails the alpha test.
      bool loggedConstantFail = false;
    };
    // Alpha-tested world-space draws since the last census line: tests turned into a cut, tests turned off since oC0.a
    // reads no texture, and tests kept on the albedo's alpha since oC0.a has another form.
    struct AlphaTestCensus {
      uint32_t translated = 0;
      uint32_t off = 0;
      uint32_t kept = 0;
      // Draws dropped since no alpha passes their test, and blended draws whose test only skips invisible pixels.
      uint32_t neverPasses = 0;
      uint32_t fillRate = 0;
      // Tests on a constant alpha: passed, so turned off, or failed, so the draw is dropped.
      uint32_t constantPasses = 0;
      uint32_t constantFails = 0;
      // Tests whose alpha read a lrp weight between 0 and 1 as its heavier operand.
      uint32_t approximate = 0;
      // Times a shader's cache of alpha forms per set of draw constants was full and started over.
      uint32_t constantsOverflow = 0;
    } m_alphaTestCensus;
    fast_unordered_map<CutoutShader> m_cutoutShaders;
    // Draws given a cutout since the last log line, per vertex and pixel shader pair (logChangingConstants).
    struct CutoutDraws {
      std::array<XXH64_hash_t, 2> shaders = {};
      uint32_t draws = 0;
    };
    fast_unordered_map<CutoutDraws> m_cutoutDrawsByShaders;
    // World-space draws since the last log line, per vertex and pixel shader pair, by what their albedo texture holds
    // (logChangingConstants).
    struct AlbedoDraws {
      std::array<XXH64_hash_t, 2> shaders = {};
      uint32_t draws = 0;
      uint32_t renderTarget = 0;
      uint32_t refilled = 0;
    };
    fast_unordered_map<AlbedoDraws> m_albedoDrawsByShaders;
    // Draws since the last report whose colour texture another one tints, by shader pair, tint and outcome.
    struct TintDraws {
      uint32_t draws = 0;
      std::string text;
    };
    fast_unordered_map<TintDraws> m_tintDraws;
    // The draw being prepared is a world-space shader draw without a color texture (processTextures).
    bool m_untexturedDraw = false;
    // How much of the draw's color texture is half transparent and how much is clear (D3D9CommonTexture::remixAlpha).
    material_probe::AlphaShares m_colorAlpha;
    // The color textures that keepBlendedCutoutSolid has logged.
    fast_unordered_set m_loggedBlendedCutouts;
    // rtx.solidBlendedCutouts: turns the blended draw of a cut-out texture into an alpha tested one.
    void keepBlendedCutoutSolid();
    // rtx.cutoutTransmission: lets light through the draw's surface when it is a cutout.
    void letLightThroughCutout();
    // The pixel shader's float constants this draw's preparation read (rtx.worldSpaceCapture.skipUnchangedDraws).
    mutable unchanged_draw::ComponentMask m_pixelConstantsRead = {};
    void notePixelConstant(uint32_t reg) const {
      unchanged_draw::addRegister(m_pixelConstantsRead, reg);
    }
    // Notes one constant, given as register times 4 plus the component, and returns its bits.
    uint32_t readPixelConstant(uint32_t component) const;
    void notePixelConstants(const DxsoColourForm& form) const;

    // rtx.materialProbe: the recipe key, recipe and candidate textures of the draw being prepared, and the job scheduled
    // for it. See documentation/ShaderMaterialProbe.md.
    struct ProbeDraw {
      bool active = false;
      std::shared_ptr<const MaterialProbe::Recipe> recipe;
      MaterialProbe::DrawDesc desc;
      // The candidate textures, for the variant of the draw at another place (placeProbeRequest).
      std::array<uint64_t, material_probe::kMaxCandidates> textureIds = {};
      // Pixel sampler stages of the kept colour-format textures: cube maps and render targets written lately.
      uint32_t keptStages = 0;
      // The draw samples a render target written in this or the last frame, which holds this frame's lighting or screen.
      bool recentTarget = false;
      // Pixel sampler stages of light maps (dxsoLightMapSamplers).
      uint32_t lightMaps = 0;
      // The pixel shader paints one of the draw's colour textures over another (dxsoCoveringSamplers), for
      // rtx.materialProbe.groundFromShaderLayers.
      bool layersInShader = false;
      // rtx.materialProbe.groundBeforeAnswer: those textures (dxsoLayerSamplers), one bit per stage, and whether the shader
      // gives the surface more than one lit paint at all.
      uint32_t shaderPaints = 0;
      bool severalPaints = false;
      // rtx.materialProbe.groundVertexWeights: the textures the shader mixes by weights from the vertices
      // (dxsoVertexWeightedPaints), and the 2D textures past kMaxCandidates, which are never measured. One bit per stage.
      uint32_t vertexPaints = 0;
      uint32_t unmeasured = 0;
      // The stages this draw bakes as its paint when it joins the ground bake.
      uint32_t bakedPaints = 0;
      // rtx.materialProbe.groundWholeMesh: the one texture that gives the shader its colour (dxsoOnlyPaint), as a stage bit.
      uint32_t onlyPaint = 0;
      std::shared_ptr<const MaterialProbeJob> job;
      // rtx.materialProbe.guessPaint or guessGroundPaint holds for the draw while it has no answer.
      bool guess = false;
      // For the census.
      bool staticAnalysis = false;
      bool disagreement = false;
      bool unprovenCoordinate = false;
    };
    ProbeDraw m_probeDraw;
    // Only PrepareDrawGeometryForRT's draws are measured, since a draw from user memory unbinds its vertex buffer.
    bool m_probeAllowed = false;
    // rtx.materialProbe.logCensus: keys whose candidate views were logged.
    fast_unordered_set m_probeViewsLogged;
    void prepareProbeDraw(XXH64_hash_t meshKey);
    // Names the surface a request is for by the draw's mesh range and place (placementKey).
    static void placeProbeRequest(MaterialProbe::DrawDesc& desc, const std::array<uint64_t, material_probe::kMaxCandidates>& textureIds,
                                  XXH64_hash_t meshKey, XXH64_hash_t place);

    // rtx.worldSpaceCapture.textureRolesFromShader: what a pixel shader's instructions say under one set of texture kinds.
    // pRecipe holds the answer in the probe's form, or null when they do not tell.
    struct ReadTextureRoles {
      DxsoTextureState textures;
      DxsoTextureRoles roles;
      std::shared_ptr<const MaterialProbe::Recipe> pRecipe;
    };
    // By the pixel shader's hash.
    std::unordered_map<XXH64_hash_t, std::vector<ReadTextureRoles>> m_textureRoles;
    // The semantic in which each vertex shader hands over the mesh's normal (DxsoTextureState::normalSemantic).
    std::unordered_map<XXH64_hash_t, int> m_normalSemantics;
    int normalSemantic(const D3D9CommonShader& vertexShader);
    // Gives the probe draw the answer read from its pixel shader, ahead of the measured one.
    void readTextureRoles();
    // Notes on a job of stage 1 whether the draw can show its textures at all (MaterialProbeJob::texturesCanShow).
    std::shared_ptr<const MaterialProbeJob> noteShownTextures(std::shared_ptr<const MaterialProbeJob> pJob);
    // rtx.worldSpaceCapture.checkTextureRoles: compares the answer with the measured one and logs what differs.
    void checkTextureRoles(const ReadTextureRoles& answer);
    void logTextureRoles();
    // Draws since the last report: by the rule that decided, and those checked against the measurement.
    struct TextureRoleCensus {
      std::array<uint64_t, kDxsoTextureRules> rules = {};
      uint64_t lostToConstants = 0;
      uint64_t same = 0;
      uint64_t different = 0;
      uint64_t unmeasured = 0;
    };
    TextureRoleCensus m_textureRoleCensus;
    std::unordered_set<XXH64_hash_t> m_textureRoleDifferences;
    // Records that the bound render targets are written this frame, so the probe keeps their textures real.
    void markProbeTargets();
    void scheduleProbe(PrepareDrawFlags& flags);
    void emitProbe(const DrawContext& drawContext);
    DrawParameters drawParameters(const DrawContext& drawContext) const;
    // Surfaces the game drew with a color texture, whether or not they were ray traced: mesh ranges at one placement
    // this frame, and mesh ranges alone last frame, since a moving object's placement differs between frames. An
    // opaque untextured pass of such a surface is a prepass or a lighting pass of it, not a surface of its own.
    fast_frame_set m_texturedSurfaces;
    void noteTexturedSurface(XXH64_hash_t rangeKey, XXH64_hash_t surfaceKey);
    // True when the draw adds a colour that its pixel constants make black (rtx.worldSpaceCapture.skipDrawsThatAddNothing).
    bool drawAddsNothing() const;
    fast_frame_set m_texturedRanges;
    fast_frame_set m_texturedRangesPrevious;
    // Mesh ranges drawn only untextured, this frame and last frame.
    fast_frame_set m_untexturedRanges;
    fast_frame_set m_untexturedRangesPrevious;
    // The pixel shader of each surface drawn untextured this frame, and the pixel shaders seen drawing an untextured
    // pass before a textured pass of the same surface. Only those are held back until their mesh range was untextured
    // only in the last frame, so a prepass never shows and other untextured surfaces show at once.
    fast_frame_map<XXH64_hash_t> m_untexturedSurfaceShaders;
    fast_unordered_set m_passShaders;
    // Pixel shaders that light a surface with its normal map and give it no colour but a glow. Such a pass is the whole
    // surface in one engine and the lighting base of a texture multiplied over it in another, which only that later pass
    // tells: m_paintedLater holds the mesh ranges it covered, and m_paintedLaterShaders the shaders of their first passes.
    fast_unordered_map<bool> m_glowOnlyShaders;
    bool glowsOnly(const D3D9CommonShader& shader);
    fast_frame_set m_glowRanges;
    fast_frame_set m_glowRangesPrevious;
    fast_frame_set m_paintedLater;
    fast_frame_set m_paintedLaterPrevious;
    fast_unordered_set m_paintedLaterShaders;
    // Untextured draws since the last log line, per pixel shader (logChangingConstants).
    struct UntexturedDraws {
      uint32_t kept = 0;
      // Opaque or depth-writing passes of a textured surface, dropped.
      uint32_t dropped = 0;
      // Opaque untextured surfaces held back in their first frame.
      uint32_t waiting = 0;
      // Blended passes over a textured surface, kept as layers.
      uint32_t layers = 0;
      // Multiply passes, the game's own darkening, dropped.
      uint32_t multiply = 0;
      // Blended passes coloured only by a render target, dropped.
      uint32_t targetOnly = 0;
      // Draws without an identifiable mesh range, kept without the rule.
      uint32_t unkeyed = 0;
      // Where a kept draw's color comes from: 0 the shader's proven untextured base, 1 materialColorConstants, 2 none.
      std::array<uint32_t, 3> sources = {};
    };
    fast_unordered_map<UntexturedDraws> m_untexturedDrawsByShader;
    // Logs once per vertex and pixel shader pair what each sampled stage holds and which stage became the albedo
    // (logChangingConstants, logPairTextures).
    void logSampledTextures(uint32_t sampled, bool samplesRenderTarget);
    fast_unordered_set m_loggedSampledTextures;
    // Consecutive cut draws usually share a mask, so the last description is reused.
    std::shared_ptr<const OpacityCutoutDesc> m_lastCutout;
    // Sets m_worldSpaceDraw.cutout from the bound shaders. See documentation/WorldSpaceShaderCapture.md, "Texture cutouts".
    // Returns false when the alpha test fails for every pixel of the draw, so the game draws nothing.
    bool findCutout();
    // Returns the draw's sampler of a texture stage, made once per sampler state.
    Rc<DxvkSampler> stageSampler(uint32_t stage);

    ShaderSceneMotion m_sceneMotion;
    // rtx.worldSpaceCapture.relativeClipMatrices: registers that follow the camera, and the counts of the last log period.
    ShaderEyeRegisters m_eyeRegisters;
    // The register each vertex shader's exact camera-relative fit found the camera position in, by shader hash.
    fast_unordered_map<uint32_t> m_relativeEyeRegisters;
    // The cameras this frame's draws gave exactly, which confirm a camera-relative draw's own camera.
    ShaderFrameCameras m_frameCameras;
    // The camera a camera-relative clip matrix projects with, from its own constants: the learned register, or another
    // one, that holds the position of a camera another shader gave in this frame. Returns false when none does.
    bool relativeOwnCamera(const Matrix4& clip, const DxsoConstantMask* pPositionMask, uint32_t firstMatrixRegister,
                           const ShaderCameraPose& reference, ShaderCameraPose& camera, Vector3& eye) const;
    // Adds a failed camera-relative fit to the report.
    void reportFitFailure(const DxsoCtab::Constant* pClosest, const ShaderRelativeClipResidual& residual,
                          const ShaderCameraPose& fitCamera, const DxsoConstantMask* pPositionMask);
    // The material probe's view counter (MaterialProbe::DrawDesc::view) and the main camera at its last change.
    uint32_t m_probeView = 0;
    Matrix4 m_probeViewPose;
    bool m_hasProbeViewPose = false;
    // rtx.worldSpaceCapture.reportIntervalFrames: what happened to the draws since the last report.
    struct CaptureReport {
      struct Shader {
        uint32_t captured = 0;
        // Planned draws placed with their own camera.
        uint32_t ownCamera = 0;
        uint32_t kept = 0;
        uint32_t keptMoving = 0;
        // Draws whose fit failed and which took the last frame's vertices of their slot.
        uint32_t keptAfterFailedFit = 0;
        uint32_t unchanged = 0;
        uint32_t dropped = 0;
        // Those of them that draw a mirror or portal view.
        uint32_t droppedWindowView = 0;
        uint32_t rasterAfterPlan = 0;
        uint32_t noFit = 0;
        uint32_t ambiguous = 0;
        uint32_t noCamera = 0;
        uint32_t viewport = 0;
        uint32_t offscreen = 0;
        uint32_t afterInjection = 0;
        uint32_t other = 0;
        uint32_t screenSpace = 0;
        uint32_t noMatrix = 0;
        uint32_t farPlane = 0;
        // Captured draws whose replay tagged the vertices its transform places, so vertices the shader hides were found.
        // See documentation/WorldSpaceShaderCapture.md, "Vertices a shader hides".
        uint32_t hiddenTag = 0;
        // rtx.worldSpaceCapture.unprojectedCapture 1: draws placed by unprojection, those of them without a matrix to
        // test, and the draws left raster by each exclusion (UnprojectExclusion).
        uint32_t unprojected = 0;
        uint32_t unprojectedUntested = 0;
        uint32_t unprojectExcluded[8] = {};
        // Draws without a plan by where they left the preparation (ReportExit), raster or not drawn at all.
        uint32_t exits[uint32_t(19)][2] = {};
        // Of those, draws whose position only other matrices than the main camera's reach (a light-space pass), and
        // the shader's flow, found once per interval.
        uint32_t lightSpace = 0;
        uint8_t flow = 0;
        uint32_t hiddenRebuilds = 0;
        // Draws given generated normals (rtx.worldSpaceCapture.smoothNormals), and of them those with freshly captured
        // vertices, whose normals are generated again; a kept capture reuses its normals.
        uint32_t generatedNormals = 0;
        uint32_t generatedNormalsFresh = 0;
        // Draws whose normal map was left out because the draw has no vertex normal or tangent frame.
        uint32_t normalMapsWithoutFrame = 0;
        // rtx.worldSpaceCapture.normalMapsFollowShader: draws by what their shaders said about the normal map's direction
        // (BumpDirection), those of the proven ones whose map was turned over, and the meshes measured.
        uint32_t normalMapDirections[kBumpDirections] = {};
        uint32_t normalMapsTurned = 0;
        uint32_t normalMapsMeasured = 0;
        uint32_t normalMapsRewritten = 0;
        // rtx.worldSpaceCapture.relativeClipMatrices: fits that failed, by the camera they were tested against (this
        // frame's, a resolved earlier one, or the previous frame's main camera), and by the first test the closest
        // matrix failed (ShaderRelativeClipResidual::Stage).
        uint32_t fitFailures = 0;
        uint32_t fitThisFrame = 0;
        uint32_t fitResolvedEarlier = 0;
        uint32_t fitPreviousFrame = 0;
        uint32_t fitStages[7] = {};
        // The closest matrix's row residual over its tolerance: the smallest and largest seen, and the entry of the largest.
        double fitRatioMin = 0.0;
        double fitRatioMax = 0.0;
        uint32_t fitRatioRow = 0;
        uint32_t fitRatioColumn = 0;
        double fitAxesMax = 0.0;
        // The camera rebuilt from the draw's own constants (shaderRelativeOwnCamera), compared with the fit's camera:
        // failures where it was found, the largest rotation between them in degrees, and the largest projection
        // difference relative to its row's largest entry, with the row.
        uint32_t fitOwnCamera = 0;
        float fitRotationMax = 0.f;
        float fitProjectionMax = 0.f;
        uint32_t fitProjectionRow = 0;
        std::string fitMatrix;
      };
      struct Fallback {
        uint64_t vs = 0;
        uint64_t ps = 0;
        uint32_t draws = 0;
        fast_unordered_set targets;
      };
      // Raster draws into the screen or the scene target, by shader pair, target, side of the injection and kind.
      enum class OverlayKind : uint32_t { Context, LateScene, PostEffect, Ui };
      struct Overlay {
        uint64_t vs = 0;
        uint64_t ps = 0;
        uint32_t target = 0;
        bool afterInjection = false;
        uint32_t categories = 0;
        OverlayKind kind = OverlayKind::Context;
        uint32_t draws = 0;
      };
      fast_unordered_map<Shader> shaders;
      fast_unordered_map<Fallback> fallbacks;
      fast_unordered_map<Overlay> overlays;
      // Fallback targets a later draw into a screen-sized target sampled.
      fast_unordered_set reached;
      // The draws into a screen-sized target that sampled a fallback target, per target and shader pair, and how they ended:
      // ray traced, raster, or not drawn at all.
      struct Reader {
        uint64_t vs = 0;
        uint64_t ps = 0;
        uint32_t draws = 0;
        uint32_t rayTraced = 0;
        uint32_t raster = 0;
        uint32_t notDrawn = 0;
      };
      fast_unordered_set fallbackTargets;
      fast_unordered_map<std::unordered_map<XXH64_hash_t, Reader>> readers;
      uint32_t frames = 0;
      uint32_t movingFrames = 0;
      // Frame camera candidates from combined matrices before the frame's camera was committed: taken, and not taken
      // for their projection, their distance from the last camera, or their turn. Distance rejections on a frame whose
      // camera had not moved in the frame before, when the reach is only the minimum, are counted apart as well.
      uint32_t cameraTaken = 0;
      uint32_t cameraProjection = 0;
      uint32_t cameraDistance = 0;
      uint32_t cameraTurn = 0;
      uint32_t cameraFirstMoving = 0;
    } m_report;
    // Images that hold the main view in this frame: the ray traced image's target, a screen-sized target a depth-tested
    // draw placed by the main camera lands in, and whatever a draw sampling or a copy of a marked image writes.
    std::unordered_set<const DxvkImage*> m_mainView;
    // Shader pairs whose post effect state or UI textures were logged.
    fast_unordered_set m_reportedPairs;
    void markMainView(const DxvkImage* pImage);
    // Returns a mask of the bound texture stages the draw samples whose image holds the main view.
    uint32_t sampledMainView() const;
    // True when a 4x4 matrix in the vertex shader's constant table is the main camera's, or the main camera times a
    // transform (solveShaderRelativeClip).
    bool placedByMainCamera() const;
    // Each sampled stage's kind, size, format and main view mark.
    std::string describeSampledTextures() const;
    // Why the current draw has no world-space plan, as resolveRelativeClip found.
    // ScreenSpace: no constant reaches the position output, as in a full-screen pass. NoMatrix: constants reach it, but no
    // four-register matrix does.
    enum class RasterCause : uint8_t { None, NoFit, Ambiguous, NoCamera, Viewport, ScreenSpace, NoMatrix, FarPlane };
    // Where the current draw left the preparation, when it got no world-space plan for another reason than a cause above.
    enum class ReportExit : uint8_t {
      None, DrawCallRange, NoVertexCapture, NoPrimitives, Topology, AlphaTestOff, AlphaBlendOff, OcclusionQuery,
      NoRenderTarget, NoTargetImage, ColourWritesOff, ShadowMask, StencilShadow, Ui, PreTransformed, BlendedEffect,
      LightPass, Injection, SavedPicture, Count
    };
    static_assert(uint32_t(ReportExit::Count) == 19, "CaptureReport::Shader::exits holds one row per exit.");
    ReportExit m_reportExit = ReportExit::None;
    // How a vertex shader places its position, by data flow: no four-register matrix reaches it, a matrix that is the
    // main camera's or the main camera times a transform does, or only other matrices do (a light's or another view's).
    enum class PositionFlow : uint8_t { Unknown, NoMatrix, MainCamera, OtherMatrix };
    PositionFlow positionFlow() const;
    // Why a draw without a plan is not placed by unprojection (rtx.worldSpaceCapture.unprojectedCapture 1).
    enum class UnprojectExclusion : uint8_t { None, NoMainCamera, NoCurrentCamera, Viewport, NotDepthTested, ScreenSpace, OtherView, FarPlane, Count };
    static_assert(uint32_t(UnprojectExclusion::Count) == 8, "CaptureReport::Shader::unprojectExcluded holds one entry per exclusion.");
    // Decides by data flow and state whether the current draw's own clip position is a perspective projection of the
    // scene. Sets untested when no four-register matrix reaches the position to compare with the scene's projection.
    UnprojectExclusion unprojectedEligibility(const capture_plan::VertexPlan& plan, const ShaderCameraPose* pMainCamera,
                                              bool& untested) const;
    RasterCause m_reportCause = RasterCause::None;
    // The current draw got a world-space plan, or fell back to rasterization for a non-primary render target.
    bool m_reportPlanned = false;
    uint64_t m_reportFallbackTarget = 0;
    // Counts the current draw's outcome. earlySkip: the draw was unchanged and skipped before its body.
    void recordReport(PrepareDrawFlags flags, bool earlySkip);
    // Writes and clears the report.
    // Returns false, writing nothing, for an interval without world-space captured draws, such as a loading screen.
    bool logReport();
    // rtx.worldSpaceCapture.unprojectedCapture 2: logs the cross-check per vertex shader and starts it over.
    void logCrossCheck();
    // rtx.worldSpaceCapture.checkCaptures: logs the checks since the last capture report per vertex shader.
    void logCaptureChecks();
    // The camera of the last fit, whose products all draws of a camera share.
    ShaderRelativeClipCamera m_relativeClipCamera;
    const ShaderRelativeClipCamera& relativeClipCamera(const Matrix4& worldToView, const Matrix4& viewToProjection);

    struct RelativeClipCounts {
      uint32_t followsCamera = 0;
      uint32_t translated = 0;
      uint32_t general = 0;
      uint32_t confirmed = 0;
      uint32_t unconfirmed = 0;
      uint32_t noFit = 0;
      uint32_t screenSpace = 0;
      uint32_t ambiguous = 0;
      uint32_t viewport = 0;
      uint32_t multiply = 0;
      uint32_t noCamera = 0;
      uint32_t stabilized = 0;
      uint32_t ownCamera = 0;
      uint32_t keptAfterFailedFit = 0;
      uint32_t nonRigid = 0;
      uint32_t farPlane = 0;
      uint32_t frames = 0;
    } m_relativeClip;

    ShaderProjectionResolver m_sceneProjection;
    uint32_t m_sceneMotionLogFrame = 0;
    void logSceneMotion();

    // The vertex capture buffer bound while no captured draw is drawn, since every vertex shader writes its capture.
    Rc<DxvkBuffer> m_captureScratch;
    DxvkBufferSlice captureScratch();
    // rtx.worldSpaceCapture.poolCaptureBuffers: the capture buffers of the last frames, by power-of-two size from 4 KiB.
    capture_reuse::BufferPool<Rc<DxvkBuffer>, 24> m_capturePool;

    // Mesh ranges ray traced this frame and their places, for rtx.worldSpaceCapture.skipRepeatPasses.
    capture_reuse::FramePlacements m_worldSpaceSentMeshes;
    // How far apart the rounded translations of one object's passes can lie at the camera's distance from the origin.
    float placementRounding() const;
    float sceneCameraDistance() const;
    // The hash of a place that stays the same from frame to frame while the object stands still. Every key that names a
    // surface by its place takes it.
    capture_reuse::StandingPlacements m_standingPlacements;
    XXH64_hash_t placementKey(const Matrix4& placement);
    XXH64_hash_t placementKey(const capture_reuse::StandingPlacements::Placement& placement);
    // The solid cut-out passes ray traced this frame, for rtx.worldSpaceCapture.skipSoftEdgePasses.
    fast_frame_set m_cutPasses;
    // Remembers a solid cut-out pass. Returns true for a later pass that only softens the edges of one.
    bool softensCutPass(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext);
    // With rtx.materialProbe.logCensus: per mesh this frame, the colour answer of its first opaque pass, and the key
    // pairs already logged by checkRepeatPassAnswer.
    struct OpaquePassAnswer {
      uint64_t key;
      XXH64_hash_t texture;
      uint32_t slot;
    };
    fast_frame_map<OpaquePassAnswer> m_firstOpaquePasses;
    fast_unordered_set m_repeatPassPairsLogged;
    // Logs once per key pair when a later opaque pass of a mesh this frame has another colour answer than the first.
    void checkRepeatPassAnswer(XXH64_hash_t meshKey);
    // Identifies the mesh range a draw reads, without its shader or constants. An instanced draw's key includes its
    // instance count and instance data, since each set of instances is another set of meshes. Without the contents, the
    // key names the buffers and the range alone.
    XXH64_hash_t meshRangeKey(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext, bool contents = true) const;
    // Mixes an instanced draw's instance count and instance data into seed.
    // Returns seed unchanged for a draw that is not instanced.
    XXH64_hash_t mixInstances(XXH64_hash_t seed, const VertexContext vertexContext[caps::MaxStreams]) const;

    // rtx.worldSpaceCapture.shadowPassKeepsObjects: the scene objects drawn from each mesh range, and the frame they
    // were last drawn in, so a shadow-map draw of the same range keeps them.
    struct SceneMeshHandles {
      std::array<uint64_t, 4> handles = {};
      uint32_t frame = 0;
    };
    fast_unordered_map<SceneMeshHandles> m_sceneMeshHandles;
    fast_frame_set m_shadowKeptThisFrame;
    uint32_t m_shadowFrame = 0;
    uint32_t m_shadowDraws = 0;
    uint32_t m_shadowMatchedDraws = 0;
    // unchanged: the draw's capture inputs equal the last frame's, or its preparation was skipped as unchanged.
    void noteSceneMesh(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext, bool unchanged);
    void noteShadowCaster(const DrawContext& drawContext);

    // rtx.worldSpaceCapture.logChangingConstants: the float constants of each world-space captured draw in the
    // previous frame, keyed by shader and draw range, and the changes counted since the last log line.
    fast_unordered_map<std::vector<Vector4>> m_worldSpacePreviousConstants;
    std::unordered_map<std::string, uint32_t> m_worldSpaceChangedNames;
    // The changes among them that the capture change test sees, keyed "<vertex shader>:<constant name>".
    std::unordered_map<std::string, uint32_t> m_worldSpaceRecapturingNames;
    uint32_t m_worldSpaceChangedUnnamed = 0;
    uint32_t m_worldSpaceComparedDraws = 0;
    uint32_t m_worldSpaceChangedDraws = 0;
    uint32_t m_worldSpaceLogFrames = 0;
    // How often each mesh range was drawn this frame, the histogram of those counts (1, 2, 3, 4 and more) and the
    // render state of each pass, counted since the last log line.
    fast_unordered_map<uint32_t> m_worldSpaceMeshPasses;
    std::array<uint32_t, 4> m_worldSpacePassHistogram = {};
    std::unordered_map<std::string, uint32_t> m_worldSpacePassStates;
    // The color texture of each mesh's first pass this frame, and how often a second pass had the same one.
    fast_unordered_map<XXH64_hash_t> m_worldSpaceFirstPassTexture;
    uint32_t m_worldSpaceSecondPassSameTexture = 0;
    uint32_t m_worldSpaceSecondPassOtherTexture = 0;
    // Draws per color texture for first and second passes, since the last log line.
    std::unordered_map<XXH64_hash_t, uint32_t> m_worldSpacePassTextures[2];
    void trackChangingConstants(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext);
    void logChangingConstants();

    // Hashes the first registerCount vertex shader float constants. For a world-space captured draw it hashes them as
    // the capture replay sees them, without the camera, so the hash does not change when only the camera moves.
    // With pKept, only the constants and folded values in it are hashed. withSelectors also mixes in hashCaptureSelectors.
    // Only hashVertexShaderConstants calls it, so every constant hash leaves out the same registers.
    // With pSnapshot, also writes the registers as hashed and, as rest, the hash of everything mixed in before them.
    XXH64_hash_t hashVertexShaderFloatConstants(uint32_t registerCount, XXH64_hash_t seed,
                                                const DxsoKeptConstants* pKept = nullptr, bool withSelectors = true,
                                                capture_reuse::Snapshot* pSnapshot = nullptr) const;
    // The registers whose value the change test replaces: the patched ones and the ignored ones.
    DxsoConstantMask replacedConstants() const;
    // Mixes in the capture's texcoord and cutout selectors, which come from the pixel shader and change the captured
    // vertices.
    XXH64_hash_t hashCaptureSelectors(XXH64_hash_t seed) const;
    // The float constants that can reach the outputs the bound vertex shader's capture keeps.
    // Returns false when the shader could not be analysed, and every constant then counts.
    bool capturedConstants(DxsoKeptConstants& kept) const;
    // The constants a world-space captured draw's constant hashes take under hashCapturedConstantsOnly, written to storage.
    // Returns null when every register counts.
    const DxsoKeptConstants* keptConstants(DxsoKeptConstants& storage) const;
    // Hashes the bound vertex shader's float, integer and boolean constants. The capture change test, the geometry hash
    // and the frontend identity all use it with the same pKept, since a skipped capture is kept only when the geometry
    // hash agrees (see "Constants that reach the captured outputs" in
    // WorldSpaceShaderCapture.md).
    // With pSnapshot, rest also takes the integer and boolean constants.
    XXH64_hash_t hashVertexShaderConstants(XXH64_hash_t seed, const DxsoKeptConstants* pKept, bool withSelectors = true,
                                           capture_reuse::Snapshot* pSnapshot = nullptr) const;

    // rtx.worldSpaceCapture.reuseUnmovedCaptures and logRecaptureRegisters. See documentation/WorldSpaceShaderCapture.md,
    // "Captures whose changed constants move nothing".
    struct ReuseDraw {
      bool active = false;
      XXH64_hash_t slot = 0;
      // The draw's inputs as hashed, and the snapshot the slot keeps for the next frame.
      capture_reuse::Snapshot snapshot;
      capture_reuse::Reason reason = capture_reuse::Reason::NoPrevious;
      std::vector<uint32_t> changed;
      // A snapshot of the last frame equals this draw's, so the capture is skipped as it always was.
      bool exact = false;
      // Vertices ran for rtx.worldSpaceCapture.reuseMovementPixels.
      bool movementTested = false;
      // The parts of rest that differ from the slot's nearest snapshot, when no snapshot has the same rest.
      uint32_t otherParts = 0;
      // rtx.worldSpaceCapture.logRecaptureRegisters: the last frame's entry for the draw's inputs was found, and whether
      // it held vertices large enough for the draw.
      bool entryFound = false;
      bool entryHadVertices = false;
      bool keptTooSmall = false;
      // The key of the draw's copy in m_captureLooksCurrent, taken before accountCaptureReuse moves the snapshot away.
      XXH64_hash_t lookKey = 0;
    } m_reuseDraw;
    // rtx.worldSpaceCapture.logRecaptureRegisters: by slot and inputs without the material, the material hash and the
    // categories each copy was drawn with, this frame's and the last frame's. Tells apart why a draw whose registers
    // were kept was captured again.
    struct CaptureLook {
      XXH64_hash_t material = 0;
      uint64_t categories = 0;
    };
    fast_frame_map<CaptureLook> m_captureLooksCurrent;
    fast_frame_map<CaptureLook> m_captureLooksPrevious;
    capture_reuse::DroppedCaptures m_droppedCaptures;
    // The inputs of the current draw's capture without the material and categories, as a snapshot.
    // Returns false when a refilled source's range cannot be read from the host.
    bool captureReuseSnapshot(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                              const DrawContext& drawContext, capture_reuse::Snapshot& snapshot);
    // The capture change test's key of a draw whose inputs are in the snapshot, with the draw's material and categories.
    XXH64_hash_t captureInputsKeyFrom(const capture_reuse::Snapshot& snapshot) const;
    // Decides, before the draw's hashes are taken, whether it keeps the vertices its slot captured in the last frame
    // although some of its hashed registers changed. A draw that does takes the last values of those registers into its
    // hashes (as keptRegisters), so every hash and the capture change test match the last frame.
    void decideCaptureReuse(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                            const DrawContext& drawContext);
    // How many vertices the draw names.
    uint32_t drawnVertexCount(const DrawContext& drawContext) const;
    // Runs the bound vertex program for the given vertices of the draw with the current constants and with
    // the changed registers set back to the snapshot's values, and compares the outputs the capture keeps.
    // Returns false when the program or the vertices cannot be read on the processor. equal is set otherwise.
    // slack widens the tolerances.
    bool unmovedOutputs(const DrawContext& drawContext, const capture_reuse::Snapshot& last, const std::vector<uint32_t>& changed,
                        const std::vector<uint32_t>& vertices, bool& equal, float slack = 1.f);
    // The constants the replay would run with now, and the same with the changed registers as last was captured.
    void reuseConstants(const capture_reuse::Snapshot& last, const std::vector<uint32_t>& changed,
                        std::array<capture_reuse::Register, 256>& current, std::array<capture_reuse::Register, 256>& earlier) const;
    // rtx.worldSpaceCapture.reuseMovementPixels: whether the changed registers have moved the draw's vertices by less than
    // the limit since last was captured, as pace predicts it or as a test of the mesh's movement samples measures it.
    bool movedLittle(const DrawContext& drawContext, const capture_reuse::Snapshot& last, const std::vector<uint32_t>& changed,
                     capture_reuse::MovementPace& pace);
    // The output slots of the bound program that the capture keeps besides the position.
    std::vector<int32_t> keptOutputSlots(const DxsoVertexProgram& program) const;
    // Runs unmovedOutputs on all the draw's vertices per mesh and set of changed registers, and keeps the result for
    // changes of about that size (capture_reuse::FullTest).
    // A register scaled by a per-vertex weight moves only the vertices with a weight, which the samples can miss.
    // Tests the part of the vertices that this frame's budget has room for, and goes on in the mesh's next frame.
    // Returns false when the mesh has no result yet. equal is set otherwise.
    bool unmovedMesh(const DrawContext& drawContext, const capture_reuse::Snapshot& last, const std::vector<uint32_t>& changed,
                     bool& equal);
    // unmovedMesh's results, by shader, streams, range, declaration, selectors, kept outputs and changed registers.
    fast_unordered_map<capture_reuse::FullTest> m_meshUnmoved;
    capture_reuse::FullTestBudget m_fullTests;
    capture_reuse::FullTestBudget m_firstMovementTests;
    // A vertex input of the bound program as the draw's streams hold it, from the draw's first vertex on.
    struct ProgramInput {
      uint32_t reg = 0;
      uint32_t type = 0;
      uint32_t stride = 0;
      const uint8_t* pBase = nullptr;
    };
    // Finds where the bound program's inputs lie for the draw's vertices, first and count.
    // Returns false when a stream cannot be read on the processor or the program reads no input from it.
    bool programInputs(const DrawContext& drawContext, const DxsoVertexProgram& program, std::vector<ProgramInput>& inputs,
                       uint64_t& count) const;
    // The inputs the reuse tests read, kept so that a frame's many tests do not allocate them again.
    std::vector<ProgramInput> m_reuseInputs;
    // Some vertices of the draw, run with the current constants and with the earlier ones (reuseConstants).
    struct ReuseBatch {
      DxsoVertexBatch::Inputs inputs;
      DxsoVertexBatch::Outputs now;
      DxsoVertexBatch::Outputs then;
      // One output of one vertex.
      static std::array<float, 4> value(const DxsoVertexBatch::Outputs& outputs, uint32_t slot, uint32_t vertex) {
        const DxsoVertexBatch::Lanes& lanes = outputs[slot];
        return { lanes[0][vertex], lanes[1][vertex], lanes[2][vertex], lanes[3][vertex] };
      }
    };
    // Runs batch for vertices from first on, and leaves the results in run. read holds the draw's inputs, for count
    // vertices.
    // Returns how many vertices that are, or 0 when one of them cannot run.
    static uint32_t runReuseBatch(const DxsoVertexBatch& batch, const std::vector<ProgramInput>& read, uint64_t count,
                                  const std::vector<uint32_t>& vertices, size_t first,
                                  const std::array<capture_reuse::Register, 256>& current,
                                  const std::array<capture_reuse::Register, 256>& earlier, ReuseBatch& run);
    // The mesh the draw reads, as a key: its shader, streams, vertex range, indices and the number of primitives given.
    // leftOut has one bit per stream that does not count.
    // Returns 0 for a draw from a buffer the game refills, or whose indices cannot be read.
    XXH64_hash_t drawnMeshKey(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                              const DrawContext& drawContext, uint32_t primitives, uint32_t leftOut = 0);
    // Finds the copies the draw places from a table, for scene captures and rtx.worldSpaceCapture.replaceTableCopies.
    // With that option it puts the models that replace them into m_placedTableCopies.
    // Returns true when they stand for the whole draw, which is then not needed.
    bool replaceTableCopies(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                            const DrawContext& drawContext);
    // Finds the copies in the draw's vertices, and those the game stores after the draw's end.
    TableCopyBatch readTableCopies(const IndexContext& indexContext, const DrawContext& drawContext, const DxsoVertexProgram& program,
                                   DxsoCopyPlacer& placer) const;
    // Logs each mesh of the batch that was not logged before.
    void logTableCopies(const TableCopyBatch& batch, XXH64_hash_t texture);
    // Hands the frame's models to the frontend, before it hands its commands to the CS thread. camera is the one the
    // deferred captures of the frame are placed with.
    void sendTableCopies(const ShaderCameraPose& camera);
    // Ends the frame of the copies' budget and log.
    void endTableCopyFrame();
    // rtx.worldSpaceCapture.placeMeshReplacements: what the place of the current draw's mesh is worked out from.
    // registers receives the constants of the replay, and perInstance the program's inputs that hold one value per
    // instance. Returns null when no mesh drawn like this has one place.
    DxsoMeshPlacer* meshPlacer(MeshPlaceDraw& draw, std::array<std::array<float, 4>, 256>& registers, uint32_t& perInstance);
    // Where the current draw puts its mesh, when it is one mesh in one place.
    std::optional<DrawCallState::MeshPlace> findDrawnMeshPlace();
    // The meshes the current draw's captured vertices hold, for scene captures (DrawCallState::placedMeshes).
    void findPlacedMeshes(const DrawContext& drawContext);
    // Puts the models that replace the instances of an instanced draw into m_placedTableCopies, or the one that replaces
    // the mesh of an ordinary draw whose vertices were captured anew in the last frames while it stood still.
    // Returns true when they stand for the whole draw, which is then not needed.
    bool replaceInstances(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                          const DrawContext& drawContext);
    // The inputs in perInstance of every instance of the current draw. Returns false when they cannot be read.
    bool instanceInputs(const DxsoVertexProgram& program, uint32_t perInstance, std::vector<DxsoVertexInputs>& inputs) const;
    // The look the current draw gives to a model's parts without a material.
    translator::CopyLook drawnLook();
    // By vertex shader.
    std::unordered_map<XXH64_hash_t, std::unique_ptr<DxsoMeshPlacer>> m_meshPlacers;
    // The asset hashes, without the material, of the meshes that instanced draws and the draws in m_recapturedDraws hold.
    // By drawnMeshKey without the streams of the instances.
    std::unordered_map<XXH64_hash_t, XXH64_hash_t> m_instancedMeshes;
    // Ordinary draws whose vertices were captured anew, and those a model stands for instead.
    translator::StandingDraws m_recapturedDraws;
    // Meshes logged because the instances of their draws cannot be placed.
    std::unordered_set<uint64_t> m_loggedUnplacedInstances;
    std::vector<DxsoVertexInputs> m_instanceInputs;
    std::vector<FoundMeshPlace> m_instancePlaces;
    // A model that stands for a copy placed from a table or for an instance.
    struct PlacedTableCopy {
      translator::CopyMesh mesh;
      uint64_t model = 0;
      translator::CopyLook look;
      Matrix4 objectToWorld;
      // How far two results of this place can lie apart.
      float rounding = 0.f;
      AxisAlignedBoundingBox bounds;
      // The draw waited for this frame's camera, and was placed with reference until then.
      bool waits = false;
      ShaderCameraPose reference;
      // One of several meshes that make up a copy, which m_copyParts keeps together.
      bool part = false;
    };
    std::vector<PlacedTableCopy> m_placedTableCopies;
    translator::CopyParts m_copyParts;
    // By vertex shader and first clip register.
    std::unordered_map<XXH64_hash_t, std::unique_ptr<DxsoCopyPlacer>> m_copyPlacers;
    struct TableCopyReading {
      TableCopyBatch batch;
      // Draws of this many triangles and more cannot be read.
      uint32_t unreadableFrom = UINT32_MAX;
    };
    // By drawnMeshKey of the draws that start at the same triangle.
    std::unordered_map<XXH64_hash_t, TableCopyReading> m_tableCopyBatches;
    // Meshes logged with their textures, and meshes logged as the reason a draw kept the game's own copies, by CopyMesh::hash.
    std::unordered_set<uint64_t> m_loggedTableCopies;
    std::unordered_set<uint64_t> m_loggedMissingCopies;
    // D3D9FrontendApp::copyModelsVersion that m_copyParts and m_loggedMissingCopies belong to.
    uint32_t m_copyModelsVersion = 0;
    struct TableCopyCounts {
      uint32_t frames = 0;
      uint32_t draws = 0;
      uint32_t copies = 0;
      // Draws that kept the game's own copies, by cause.
      uint32_t noModel = 0;
      uint32_t mixed = 0;
      uint32_t parted = 0;
      uint32_t unsolved = 0;
      uint32_t unread = 0;
      uint32_t refilled = 0;
    } m_tableCopyCounts;
    std::vector<TableCopyModel> m_tableCopyModels;
    // rtx.worldSpaceCapture.reuseReachedRegisters: finds the registers the relative reads of the draw's mesh take and
    // sets m_worldSpaceDraw.pReach, null when they are not known. Runs a new mesh's vertices, within the frame's budget.
    // Only the vertices the draw's indices name count: the others of a batch can name registers left by an earlier shader.
    void findMeshReach(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                       const DrawContext& drawContext);
    // The vertices the draw uses, counted from the first of its count vertices: those its indices name, or all of them
    // when it has no indices or they cannot be read. False when an index lies outside the draw's range.
    bool drawnVertices(const IndexContext& indexContext, const DrawContext& drawContext, uint64_t count,
                       std::vector<uint32_t>& vertices) const;
    // Whether a changed register can be read through the program's per-vertex index by any vertex of the draw. True for
    // every changed register of a program with relative reads when the mesh's reach is not known.
    bool changesReachedRegister(const DxsoVertexProgram& program, const std::vector<uint32_t>& changed) const;
    // The registers the relative reads of a mesh's vertices reach, by shader, streams, vertex range and indices. Null when they
    // cannot be found.
    fast_unordered_map<std::shared_ptr<MeshReach>> m_relativeReach;
    // Vertices run for reaches in this frame. A mesh past the budget is found in a later frame.
    uint64_t m_reachVerticesThisFrame = 0;
    // Whether the captured texture coordinate output is read by a flat or volume texture of the pixel stage.
    bool capturedCoordinateSampled() const;
    // Counts the current draw for the recapture log and keeps its snapshot for the next frame.
    void accountCaptureReuse(bool captureSkipped);
    // Why a draw whose registers were kept found no vertices for its inputs as a whole.
    capture_reuse::KeptMiss keptMissOf() const;
    void logCaptureReuse();
    // Snapshots by capture slot, of this frame and of the last one. A slot holds one per copy, up to kMaxReuseCopies.
    static constexpr size_t kMaxReuseCopies = 32;
    fast_frame_map<std::vector<capture_reuse::Snapshot>> m_reuseSnapshotsCurrent;
    fast_frame_map<std::vector<capture_reuse::Snapshot>> m_reuseSnapshotsPrevious;
    fast_unordered_map<capture_reuse::ShaderAccount> m_reuseAccounts;
    uint32_t m_reuseLogFrames = 0;
    capture_reuse::CheckPacer m_reuseChecks;
    capture_reuse::RecaptureSpread m_recaptureSpread;
    uint32_t m_reuseMismatchLogs = 0;
    // Vertex shaders whose self-check found a difference. Their draws are captured again whenever registers change.
    fast_unordered_set m_reuseFailedShaders;

    // The last camera read from vertex shader constants, for draws whose shader has no camera constant.
    bool m_worldSpaceHasCamera = false;
    Matrix4 m_worldSpaceWorldToView;
    Matrix4 m_worldSpaceViewToProjection;

    // The cameras read from vertex shader constants this frame, with the number of draws that read each.
    // Per-name observations used by the original camera discovery and constant-classification phases.
    using AutoCameraName = ShaderCameraStatistics;
    enum class AutoCameraPhase { FindCamera, ClassifyConstants, Done };
    AutoCameraPhase m_autoCameraPhase = AutoCameraPhase::FindCamera;
    uint32_t m_autoCameraFrames = 0;
    std::unordered_map<std::string, AutoCameraName> m_autoCameraNames;
    // Constants whose role is decided, which are no longer observed.
    std::unordered_set<std::string> m_autoCameraSettled;
    // rtx.worldSpaceCapture.offscreenScene: the render target sizes already logged.
    fast_unordered_set m_loggedOffscreenTargets;
    // rtx.worldSpaceCapture.logChangingConstants: traced camera slots replaced or rejected by the per-draw camera check.
    uint32_t m_autoCameraAccepted = 0;
    uint32_t m_autoCameraRejected = 0;
    uint32_t m_autoCameraLogFrames = 0;
    // The detected camera's world-to-projection matrix as the game last sent it, which other constants are compared with.
    Matrix4 m_autoCameraReference;
    bool m_hasAutoCameraReference = false;
    bool m_loggedInvalidAutoCamera = false;
    // rtx.worldSpaceCapture.autoDetect: the first texture of the pixel shader that is not a render target or depth buffer.
    // provenOnly: only a sampler the analysis proves reaches the output color, never any large 2D texture.
    uint32_t findAutoAlbedoStage(bool provenOnly = false) const;
    // The texture that shapes a draw in which the probe found no colour texture: the only one that reaches both its colour
    // and its opacity, when its alpha has an outline.
    // Returns kNoAlbedoStage without one.
    uint32_t outlineStage(uint32_t normalMaps) const;
    // Returns the stage of the only plain 2D texture bound to one of the samplers.
    // Returns kNoAlbedoStage for none or several.
    uint32_t onlyPlainTexture(uint32_t samplers) const;
    // Whether the draw belongs to a shader pair that paints ground with several textures: two or more of paints are lit
    // colours (rtx.materialProbe.guessGroundPaint), and a surface of its key faces up as ground does. Asks for the
    // surface's facing, and says no until it is known.
    bool blendsGroundPaints(const DxsoInputReach& reach, uint32_t paints);
    // In plain words, where the stage found by findAlbedoStage comes from, and what cuts or fades the draw.
    std::string describeColourSource(uint32_t stage) const;
    std::string describeMask(uint32_t stage) const;
    // The paint of a draw without an answer (material_probe::guessPaint), or kNoAlbedoStage. One bit per stage in the masks.
    uint32_t guessPaintStage(const DxsoInputReach& reach, uint32_t paints, uint32_t data, uint32_t runtimeWritten, uint64_t pixelShader) const;
    // Untextured pixel shaders whose colour source was logged.
    fast_unordered_set m_surfaceColourLogged;
    // rtx.materialProbe: the albedo stage the current draw's recipe names.
    // Returns kNoAlbedoStage for a light pass or an untextured draw.
    // Returns kProbeNoAnswer when there is no usable recipe, so the heuristic decides.
    static constexpr uint32_t kProbeNoAnswer = UINT32_MAX - 1;
    uint32_t probeAlbedoStage() const;
    uint32_t captureTexcoordSelector() const { return m_worldSpaceDraw.active ? m_worldSpaceDraw.texcoordSelector : 0u; }
    uint32_t findTexcoordSelector();
    // The second texture coordinate the current draw captures for its layers, in the layout of a cutout's selector, or 0.
    // The weights the current draw captures in the second coordinate's place, or 0.
    uint32_t captureWeightSelector() const {
      return m_worldSpaceDraw.active && !m_worldSpaceDraw.cutout.active ? m_worldSpaceDraw.weightSelector : 0u;
    }
    uint32_t captureSecondSelector() const {
      return m_worldSpaceDraw.active && !m_worldSpaceDraw.cutout.active ? m_worldSpaceDraw.secondTexcoordSelector : 0u;
    }
    bool isAlbedoLessShaderDraw();
    // Returns true when the vertex shader's captured output holds the world normal.
    static bool capturesOutputNormal(const D3D9CommonShader* pVertexShader);
    // Sets the categories of a world-space draw whose normals Remix generates.
    void applyGeneratedNormalCategory();
    void observeAutoCamera(const std::vector<DxsoCtab::Constant>& ctab);
    void advanceAutoCamera();

    using WorldSpaceFrameCamera = ShaderCameraPose;
    // Unambiguous mesh/shader sources of the previous frame's winning camera.
    fast_unordered_set m_worldSpaceMainCameraSources;
    fast_unordered_map<XXH64_hash_t> m_worldSpaceCameraSources;
    uint32_t m_worldSpaceCurrentCameraFrames = 0;
    uint32_t m_worldSpacePreviousCameraFrames = 0;
#if REMIX_D3D9_FRONTEND
    struct PendingWorldCapture {
      DrawParameters params;
      DrawCallState state;
      frontends::d3d9::CommitMode mode;
      uint64_t handle;
      ShaderCameraPose reference;
      uint64_t serial;
    };
    // CS-thread records own the original shader replay's buffers until the frame camera is available.
    std::vector<PendingWorldCapture> m_pendingWorldCaptures;
    uint64_t m_worldSpaceDeferredSerial = 0;
    uint32_t m_worldSpaceDeferredQueued = 0;
    std::atomic<uint32_t> m_worldSpaceDeferredResolved = 0;
    ShaderCameraPose pendingWorldCamera() const;
    void flushWorldSpaceCaptures(RtxContext& ctx, const ShaderCameraPose& camera, bool feedCamera);
#endif
    fast_frame_map<WorldSpaceFrameCamera> m_worldSpaceFrameCameras;
    // rtx.worldSpaceCapture.logChangingConstants: draws of each vertex shader, and how many were captured.
    // Also how many draws had a frontend identity key that no draw had in the previous frame, and how many of the
    // draws read a dynamic buffer.
    struct WorldSpaceShaderDraws {
      uint32_t draws = 0;
      uint32_t captured = 0;
      uint32_t newKeys = 0;
      uint32_t dynamic = 0;
    };
    fast_frame_set m_worldSpaceFrameKeys;
    fast_frame_set m_worldSpacePreviousFrameKeys;
    fast_unordered_map<WorldSpaceShaderDraws> m_worldSpaceShaderDraws;
    // The first camera of this frame next to the previous frame's main camera.
    ShaderCameraReference m_worldSpaceFrameCamera;
    // rtx.worldSpaceCapture.sharedCameraConstants: draw counts for the camera log.
    uint32_t m_worldSpaceSharedAccepted = 0;
    uint32_t m_worldSpaceSharedObjects = 0;
    uint32_t m_worldSpaceSharedRejected = 0;
    // rtx.worldSpaceCapture.fixedFunctionCamera: the comparison with the camera constants is logged once per result.
    bool m_fixedFunctionCameraLoggedMatch = false;
    bool m_fixedFunctionCameraLoggedMismatch = false;
    // rtx.worldSpaceCapture.singleCamera: the camera most draws read in the previous frame.
    bool m_worldSpaceHasMainCamera = false;
    WorldSpaceFrameCamera m_worldSpaceMainCamera;
    // The scene's camera as far as this frame knows it: the one its draws gave, or else the last frame's main camera.
    // A game whose shaders name no camera never has a main camera. Null before any draw gave one.
    const WorldSpaceFrameCamera* sceneCamera() const {
      return m_worldSpaceFrameCamera.resolved ? &m_worldSpaceFrameCamera.camera
        : m_worldSpaceHasMainCamera ? &m_worldSpaceMainCamera : nullptr;
    }
    // The main camera of the frame before, which gives the camera's motion for isMainCameraInMotion.
    WorldSpaceFrameCamera m_worldSpacePreviousMainCamera;
    bool m_worldSpaceHasPreviousMainCamera = false;
    // True when the view is the main camera moved on by up to about twice its last frame's motion, which lets a fast
    // camera keep its draws although the main camera was chosen a frame earlier.
    bool isMainCameraInMotion(const Matrix4& worldToView) const;
    // Records a camera that the current draw gave exactly for the handover, when the draw is opaque and visible.
    void recordCameraHandover(const WorldSpaceFrameCamera& camera, bool mainProjection);
    // The frame's cameras with a projection other than the main camera's.
    ShaderCameraHandover m_cameraHandover;
    ShaderSceneViewport m_sceneViewport;
    // The size of the current draw's target and of its viewport. Returns false without a target.
    bool drawViewport(ShaderSceneViewport::Extent& target, ShaderSceneViewport::Extent& viewport) const;
    void logInsetDraw(const ShaderSceneViewport::Extent& target, const ShaderSceneViewport::Extent& viewport);
    // This frame's draws of views inside the picture and the scene draws placed after the first of them, and the frames
    // with such a view.
    uint32_t m_insetDraws = 0;
    uint32_t m_sceneDrawsAfterInset = 0;
    uint32_t m_insetLogs = 0;
    uint32_t m_cameraHandoverLogs = 0;
    // Frames since the last [AutoCamera] line whose main camera came from the objects' cameras, and frames without one.
    uint32_t m_cameraVotesFromObjects = 0;
    uint32_t m_cameraWithoutVotes = 0;
    uint32_t m_movedPlaneLogs = 0;
    // Per vertex shader and traced camera slot: how often the slot's value was the camera and how often it was not. A
    // slot that has been the camera in a shader many times and almost never anything else is trusted there, and is
    // replaced without the per-draw value test, which fast camera motion can fail.
    struct TracedSlotHistory {
      uint32_t accepted = 0;
      uint32_t rejected = 0;
    };
    fast_unordered_map<TracedSlotHistory> m_tracedSlotHistory;
    // Cameras per frame since the last log line, and the cameras of the last frame, for logChangingConstants.
    uint32_t m_worldSpaceCameraFrames = 0;
    uint32_t m_worldSpaceCameraSum = 0;
    uint32_t m_worldSpaceCameraMax = 0;
    std::string m_worldSpaceLastFrameCameras;
    // Picks the main camera from this frame's cameras and starts the next frame.
    void endWorldSpaceCameraFrame();
    // Shaders whose world-space capture plan was logged.
    fast_unordered_set m_worldSpaceLoggedShaders;
    // Vertex shaders whose replay tags the vertices its transform places, logged once each.
    // Captures per vertex shader whose geometry is rebuilt because its hidden set may change, logged every 300 frames.
    fast_unordered_map<uint32_t> m_hiddenSetRebuilds;
    // The hidden-set class of each tagged vertex shader. Once a draw of a shader may change its hidden set, every later
    // draw is treated the same. A fixed draw keeps the 0 and 1 constants of the shader's first fixed draw, so a fixed
    // capture is never refit from a build whose hidden vertices were decided differently.
    struct HiddenSetShader {
      bool logged = false;
      bool changing = false;
      bool hasSignature = false;
      std::vector<uint32_t> signature;
      // The fixed draws with this signature.
      std::optional<PositionWMemo> memo;
    };
    fast_unordered_map<HiddenSetShader> m_hiddenSetShaders;
    // Decides whether the current draw's replay tags the vertices its transform places, and whether the set of hidden
    // vertices may change.
    void resolveHiddenSet(const capture_plan::VertexPlan& plan, bool unprojected);
    std::vector<uint32_t> m_positionWInputs;
    uint32_t m_hiddenSetLogFrames = 0;
    // Vertex shaders logged for instanced draws that world-space capture leaves raster.
    fast_unordered_set m_worldSpaceInstancedShaders;
    // Instanced world-space draws since the last log line, per vertex shader (logChangingConstants).
    struct InstancedDraws {
      uint32_t draws = 0;
      uint32_t raster = 0;
      // Draws whose instance data none of the same mesh range's draws had in the previous frame.
      uint32_t changed = 0;
      uint64_t instances = 0;
      uint32_t maxInstances = 0;
      uint64_t vertices = 0;
      uint32_t maxVertices = 0;
    };
    fast_unordered_map<InstancedDraws> m_instancedDrawsByShader;
    // The instance data of the draws of each instanced mesh range and vertex shader, this frame and the previous one
    // (logChangingConstants). A range can be drawn several times a frame with other instances.
    fast_unordered_map<std::unordered_set<XXH64_hash_t>> m_instanceDataCurrent;
    fast_unordered_map<std::unordered_set<XXH64_hash_t>> m_instanceDataPrevious;

    // Resolves the world-space capture of the current draw into m_worldSpaceDraw, and its camera into transformData.
    // Returns false when the draw keeps the regular vertex capture.
    // rtx.worldSpaceCapture.enable, for a device whose vertex shaders were compiled with the capture's code. An option
    // turned on after the device was created logs once and stays off until the next start.
    bool worldSpaceCaptureEnabled() const;
    bool resolveWorldSpaceCapture(DrawCallTransforms& transformData, XXH64_hash_t meshKey);
    // Returns the main camera when a matrix of the draw is the main camera times a transform, and sets the replay's
    // patches and identity for it (rtx.worldSpaceCapture.relativeClipMatrices).
    // Returns the pass's camera instead when the draw fits that one, or null when the pass has none of its own.
    std::optional<WorldSpaceFrameCamera> resolveRelativeClip(const capture_plan::VertexPlan& plan,
                                                             const WorldSpaceFrameCamera* pMainCamera,
                                                             const WorldSpaceFrameCamera* pPassCamera, XXH64_hash_t meshKey,
                                                             std::string* pNote);
    // The draw being prepared when it is one of the game's own sky and rtx.skyMode shows that sky.
    struct GameSkyDraw {
      bool active = false;
      Matrix4 worldToView;
      Matrix4 viewToProjection;
      // The constant that places the draw, or null when several could.
      const DxsoCtab::Constant* pClip = nullptr;
    };
    GameSkyDraw m_gameSkyDraw;
    void noteGameSkyDraw(const capture_plan::VertexPlan& plan, const WorldSpaceFrameCamera& camera);
    // Keeps the state of a sky draw that stays raster, since the sky pictures are drawn with it.
    void keepGameSkyState(PrepareDrawFlags& flags);
    void emitGameSky(const DrawContext& drawContext);

    // Returns the streams the draw reads one element per instance from.
    // Returns 0 when no stream the vertex shader, or the fixed-function input, reads is instanced.
    uint32_t instancedStreams() const;
    // The instances the D3D9 device draws for the current draw, from application-thread state. The device's
    // GenerateDrawInfo decides the same from state the CS thread writes, so it is stale on the application thread.
    uint32_t drawInstanceCount() const;
    // Returns why an instanced world-space draw cannot be captured per instance.
    // Returns nullptr when it can.
    const char* instancedCaptureBlocker(const DrawContext& drawContext, uint32_t streams, uint32_t instanceCount, uint32_t vertexCount) const;
    // Replaces the draw's indices with one copy per instance, each offset by the instance's first captured vertex.
    void replicateIndices(RasterGeometry& geoData);

    // True when every vertex element the draw reads lies inside its stream's buffer, and a stream with a stride holds
    // the whole range.
    bool verticesInRange(const VertexContext vertexContext[caps::MaxStreams], int64_t firstVertex, uint32_t vertexCount) const;
    void processVertices(const VertexContext vertexContext[caps::MaxStreams], int vertexIndexOffset, RasterGeometry& geoData);

    bool processRenderState(XXH64_hash_t meshKey);

    template<bool FixedFunction>
    bool processTextures();

    PrepareDrawFlags internalPrepareDraw(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext);
    // internalPrepareDraw = head + body (the early change test runs between them). The head (post-injection
    // gate, makeDrawCallType) runs for every draw; false = stop with `flags`.
    bool prepareDrawHead(const DrawContext& drawContext, PrepareDrawFlags& flags);
    // What prepareDrawBody returned, and the line of the return, which rtx.worldSpaceCapture.drawListIntervalFrames lists.
    struct DrawExit {
      PrepareDrawFlags flags;
      uint32_t line;
      DrawExit(PrepareDrawFlags drawFlags, uint32_t callerLine = __builtin_LINE())
        : flags(drawFlags), line(callerLine) { }
    };
    DrawExit prepareDrawBody(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext);
    // rtx.worldSpaceCapture.drawListIntervalFrames: adds the current draw to the list, before recordReport clears its causes.
    void listDraw(const DrawContext& drawContext, PrepareDrawFlags flags, bool unchanged);
    void endDrawListFrame();
    bool m_listDraws = false;
    uint32_t m_drawsThisFrame = 0;
    uint32_t m_drawExitLine = 0;
    std::string m_drawList;
    // processRenderState's clip plane and D3D9 light steps, also run for draws the early change test skips.
    void updateClipPlanes();
    // Tells the hash checks of replacement assets that the texture is in use.
    void reportTextureUse(XXH64_hash_t textureHash);
    void logClipPlanes();
    void emitDirtyLights();

#if REMIX_D3D9_FRONTEND
    // D3D9 v2: describe a draw committed to ray tracing by ids and versions for the
    // frontend's app-thread half. Called after internalPrepareDraw, while m_activeDrawCallState still holds the draw.
    // flags: what the preparation returned (a skip stores the ApplyDrawState bit).
    void observeFrontendInputs(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                               const DrawContext& drawContext, bool userPointer, PrepareDrawFlags flags);
    // The vertex data a world-space capture reads, from every stream (mixCaptureStream). readable is false when a refilled
    // stream's range cannot be read from the host, and that stream counts by its version.
    XXH64_hash_t captureStreamsKey(const VertexContext vertexContext[caps::MaxStreams], bool& readable) const;
    // Everything a world-space capture's vertices depend on: buffer ids and content versions, the drawn range, the
    // declaration, the shader and its constants with the camera removed, the material and categories.
    // Returns kEmptyHash when a refilled source's range cannot be read from the host.
    // The draw's indices: their buffer and version, or the content of the range a refilled buffer holds.
    // Returns 0 when that content cannot be read.
    XXH64_hash_t indicesKey(const IndexContext& indexContext, const DrawContext& drawContext);
    // With pSnapshot, the material and categories are left out, and the snapshot receives the hashed registers.
    XXH64_hash_t captureInputsKey(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                                  const DrawContext& drawContext, capture_reuse::Snapshot* pSnapshot = nullptr);
    // The pixel stage's inputs of a terrain draw that its geometry and material hashes miss: each sampled texture (object
    // and image hash), the sRGB decode of its sampler, the blend, alpha test and write states, the pixel shader or the
    // fixed-function stages, and the ground bake's forced textures. Pixel shader constants are left out. Returns 0, which
    // makes the draw count as changed in every frame, when a texture was written as a render target in this or the last
    // frame.
    uint64_t bakeInputsKey() const;
    // Capture inputs and captured vertices by slot, this frame's and the last frame's, for skipping unchanged captures.
    // A skipped capture's geometry takes the kept vertices, so the scene can update the object from them.
    struct CaptureSlot {
      XXH64_hash_t inputs = kEmptyHash;
      DxvkBufferSlice vertices;
      // A draw placed by a camera-relative clip matrix: its patched registers, its world-value registers, its placement
      // and its tag, which a later frame whose fit fails takes over with the vertices,
      // so its hashes match this frame's.
      bool relativeFit = false;
      std::vector<uint32_t> patchRegisters;
      std::vector<std::pair<uint32_t, Vector4>> stableRegisters;
      std::vector<std::pair<uint32_t, Vector4>> keptRegisters;
      Matrix4 placement;
      uint32_t tagFirst = 0;
      uint32_t tagCount = 0;
    };
    // The current draw's streams and range, for resolveRelativeClip to find the draw's slot.
    const VertexContext* m_slotVertices = nullptr;
    const DrawContext* m_slotDraw = nullptr;
    // Takes over the last frame's camera-relative placement of the current draw's slot when its fit failed. Returns false
    // when the slot held none.
    bool keepLastRelativePlacement();
    // By entry: the slot alone, or with rtx.worldSpaceCapture.keepEveryCopy the slot and the copy's inputs (captureEntryKey).
    fast_frame_map<CaptureSlot> m_captureInputsCurrent;
    fast_frame_map<CaptureSlot> m_captureInputsPrevious;
    // With rtx.worldSpaceCapture.keepEveryCopy: by slot, the entry of the copy drawn last, which a failed fit takes.
    fast_frame_map<XXH64_hash_t> m_captureLatestCurrent;
    fast_frame_map<XXH64_hash_t> m_captureLatestPrevious;
    // The entry a copy's vertices are kept under: the slot alone, or the slot and the copy's inputs.
    static XXH64_hash_t captureEntryKey(XXH64_hash_t slot, XXH64_hash_t inputs);
    // The last frame's entry of the copy drawn last from a slot, or end() when there is none.
    fast_frame_map<CaptureSlot>::iterator latestPreviousCapture(XXH64_hash_t slot);
    // The identity part of the frontend record (ids, versions, range, shaders, declaration, extras; no material).
    void fillFrontendIdentity(translator::DrawInputs& in, const IndexContext& indexContext,
                              const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext,
                              bool userPointer);
    // Fixed-function skinning: the world matrices the draw's vertices blend with, firstBone .. firstBone + boneCount - 1.
    // Returns false when the blend indices cannot be read on the host.
    bool usedBoneRange(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext,
                       uint32_t& firstBone, uint32_t& boneCount);
    // usedBoneRange's scans, by vertex buffer version and range.
    static constexpr size_t kMaxBoneRangeCacheEntries = 4096;
    fast_unordered_map<std::pair<uint32_t, uint32_t>> m_boneRangeCache;
    // The content of the index range the draw reads, seeded with the primitive count (translator::DrawInputs::kIndexContent).
    // Returns 0 when the range is not host-mapped or lies outside the buffer.
    XXH64_hash_t hashIndexRange(const IndexContext& indexContext, const DrawContext& drawContext);
    // Hashes the part of a stream the prepared draw reads, its vertices or its instances.
    // Returns 0 when that part cannot be read from the host.
    XXH64_hash_t hashStreamRange(uint32_t streamIndex, const VertexContext& stream, uint64_t vertexCount) const;
    // Hashes size bytes of a stream from byte start, clamped to the buffer. Returns 0 when they cannot be read. The last
    // range hashed per stream is kept, so the capture change test and the frontend's content key hash it once.
    XXH64_hash_t hashMappedRange(uint32_t streamIndex, const VertexContext& stream, int64_t start, uint64_t size) const;
    struct MappedRangeHash {
      uint64_t resourceId = 0;
      uint64_t version = 0;
      int64_t start = 0;
      uint64_t size = 0;
      XXH64_hash_t hash = 0;
    };
    mutable std::array<MappedRangeHash, caps::MaxStreams> m_lastStreamRanges = {};
    // Identifies a draw's world-space capture from one frame to the next, so its inputs can be compared with the last
    // frame's (captureInputsKey).
    XXH64_hash_t captureSlotKey(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext) const;
    struct IndexRangeHash {
      uint64_t resourceId = 0;
      uint64_t version = 0;
      VkDeviceSize offset = 0;
      VkDeviceSize size = 0;
      uint32_t primitiveCount = 0;
      XXH64_hash_t hash = 0;
    } m_lastIndexRange;
    // Describes a dynamic-source draw by the bytes it draws (translator::DrawInputs::kContent): the vertex range the last
    // preparation copied, hashed for each dynamic stream. Leaves the record as it is when a dynamic stream or a dynamic
    // index buffer cannot be read on the host.
    void describeContent(translator::DrawInputs& in, const IndexContext& indexContext,
                         const VertexContext vertexContext[caps::MaxStreams]) const;
    // The clip planes, stream frequencies and viewport, hashed (translator::DrawInputs::extra).
    XXH64_hash_t hashDrawExtras() const;
    // The pre-key over every D3D9 input the preparation reads.
    translator::EarlyKey buildEarlyKey(const translator::DrawInputs& identity, const Matrix4& objectToWorld) const;
    // Skip a draw of an object the scene owns before preparing it. True = handled (flags set).
    bool tryEarlySkip(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                      const DrawContext& drawContext, PrepareDrawFlags& flags);

    // rtx.worldSpaceCapture.skipUnchangedDraws. See documentation/WorldSpaceShaderCapture.md, "Draws that did not change".
    struct UnchangedShader {
      // The shader is placed by one combined camera matrix alone.
      bool eligible = false;
      // The matrix is fitted to the frame's camera (resolveRelativeClip), not divided by the draw's own.
      bool relative = false;
      DxsoCtab::Constant matrix;
      // The registers of the first bones, as the repeat pass rule reads them. A count of 0 means none.
      uint32_t boneFirst = 0;
      uint32_t boneCount = 0;
    };
    // What the last full preparation of a draw found, for the frames in which nothing it read changes.
    struct UnchangedDraw {
      uint32_t lastFrame = 0;
      // The frame from which the draw is prepared in full again.
      uint32_t refreshFrame = 0;
      // The rounded placement the kept vertices were captured with, and its place's key.
      std::array<float, 16> placement = {};
      capture_reuse::StandingPlacements::KeptKey placeKey;
      unchanged_draw::ConstantRecord vertexConstants;
      unchanged_draw::ConstantRecord pixelConstants;
      translator::DrawKeys keys;  // of the inputs and the prepared state
      translator::DrawInputs inputs;
      frontends::d3d9::PreparedState prepared;
      XXH64_hash_t rangeKey = 0;
      // The kept vertices and the draw's reuse snapshot. While the draw is skipped they leave the maps of the last frame,
      // and a full preparation gets them back from here (restoreUnchangedDraw).
      XXH64_hash_t slot = 0;
      XXH64_hash_t entry = 0;
      CaptureSlot capture;
      std::optional<capture_reuse::Snapshot> snapshot;
      // The placement is not the identity, so it names the object's place.
      bool placed = false;
      // The material probe knows the draw's surface, which can become ground.
      bool probed = false;
      // The request of a draw whose key is still being measured, and the answer its material was made with.
      std::optional<MaterialProbe::DrawDesc> probeRequest;
      std::shared_ptr<const MaterialProbe::Recipe> probeRecipe;
    };
    // The draws of one key, which differ in their place or constants.
    static constexpr size_t kMaxUnchangedCopies = 512;
    // What the last full preparation of a pass that ended before ray tracing found. All draws of a key share it, since
    // their place and constants only decide through the rules that are asked again (unchanged_draw::endsAlike).
    struct EndedDraw {
      unchanged_draw::PassEnd end = unchanged_draw::PassEnd::None;
      PrepareDrawFlags flags = 0;
      uint32_t lastFrame = 0;
      uint32_t refreshFrame = 0;
      bool textured = false;
      XXH64_hash_t rangeKey = 0;
      XXH64_hash_t colorTextureHash = 0;
      CategoryFlags categories;
      TextureRef normal;
      // Read by a pass that stays in the game's picture, whose alpha test can depend on them.
      unchanged_draw::ConstantRecord pixelConstants;
      std::optional<MaterialProbe::DrawDesc> probeRequest;
      std::array<uint64_t, material_probe::kMaxCandidates> probeTextures = {};
      std::shared_ptr<const MaterialProbe::Recipe> probeRecipe;
    };
    fast_unordered_map<EndedDraw> m_endedDraws;
    // How prepareDrawBody ended the draw, and the place it had found for it.
    struct EndedPass {
      unchanged_draw::PassEnd end = unchanged_draw::PassEnd::None;
      std::array<float, 16> placement = {};
    } m_endedPass;
    fast_unordered_map<std::vector<std::unique_ptr<UnchangedDraw>>> m_unchangedDraws;
    fast_unordered_map<UnchangedShader> m_unchangedShaders;
    // The option state the records were made with, and whether it allows skipping at all.
    uint64_t m_unchangedGeneration = 0;
    bool m_unchangedOptions = false;
    uint32_t m_unchangedCheckCounter = 0;
    uint32_t m_unchangedMismatchLogs = 0;
    unchanged_draw::Account m_unchangedAccount;
    // The camera of the draws, derived once for all draws that share it.
    struct UnchangedCamera {
      bool known = false;
      bool valid = false;
      uint32_t frame = 0;
      Matrix4 worldToView;
      Matrix4 viewToProjection;
      translator::CameraInputs inputs;
      Vector3 eye;
      float placementStep = 0.f;
      float placementRounding = 0.f;
      XXH64_hash_t voteKey = 0;
    } m_unchangedCamera;
    // The look-up of the draw being prepared. Key 0 means that the draw is never recorded.
    struct UnchangedLookup {
      XXH64_hash_t key = 0;
      // The draw's record, also when it does not fit any more.
      UnchangedDraw* pDraw = nullptr;
      bool check = false;
      bool compared = false;
      // What was already decided for a draw that is prepared in full after all.
      std::optional<frontends::d3d9::Decision> decision;
      std::shared_ptr<const MaterialProbeJob> job;
      // The key of a pass that can end before ray tracing, 0 for none, and how its record says it ends, for the check.
      XXH64_hash_t endKey = 0;
      unchanged_draw::PassEnd checkedEnd = unchanged_draw::PassEnd::None;
      PrepareDrawFlags checkedFlags = 0;
    } m_unchanged;
    // Skips a captured draw whose record still fits. True = handled (flags set).
    bool skipUnchangedDraw(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                           const DrawContext& drawContext, PrepareDrawFlags& flags);
    unchanged_draw::Reason lookUpUnchangedDraw(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                                               const DrawContext& drawContext, PrepareDrawFlags& flags);
    // Leaves out a pass that ended before ray tracing when it was last prepared and ends the same way now.
    unchanged_draw::Reason lookUpEndedDraw(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                                           const DrawContext& drawContext, const UnchangedShader& shader, PrepareDrawFlags& flags);
    // Records how the draw just prepared ended, or compares it with its record for the check.
    void noteEndedDraw(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext, PrepareDrawFlags flags);
    // The material a draw was recorded with still stands. The probe chooses among the draws that ask in every frame, so an
    // unmeasured draw asks for its measurement here.
    bool probeStaysUnchanged(MaterialProbe::DrawDesc& request, const std::shared_ptr<const MaterialProbe::Recipe>& recipe);
    // True when one of the first draws of the frame has found its camera.
    bool frameCameraKnown() const { return m_worldSpaceFrameCamera.current && m_worldSpaceFrameCamera.committed; }
    // The mesh and the bones of a draw, as the repeat pass rule names it.
    XXH64_hash_t unchangedMeshKey(const UnchangedShader& shader, XXH64_hash_t rangeKey) const;
    // What every skipped draw does that later draws depend on.
    void noteSkippedCamera(const UnchangedShader& shader);
    bool unchangedOptionsFit() const;
    // Every input of the preparation but the placement and the float constants. Returns 0 for a draw that is never skipped.
    XXH64_hash_t unchangedDrawKey(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                                  const DrawContext& drawContext) const;
    const UnchangedShader& unchangedShader(const D3D9CommonShader& shader);
    // relative: the frame's camera instead of the one the game set for the draw.
    const UnchangedCamera& unchangedCamera(bool relative);
    // The rounded placement resolveWorldSpaceCapture finds for the draw. Returns false when it finds none.
    bool unchangedPlacement(const UnchangedShader& shader, std::array<float, 16>& placement);
    // Gives a draw that was skipped in the last frame its kept vertices and snapshot back before a full preparation.
    void restoreUnchangedDraw(const UnchangedDraw& draw);
    // Returns why the draw just prepared has to be prepared in every frame.
    // Returns null when it can be recorded.
    const char* unchangedRefusal(const translator::DrawInputs& in, const frontends::d3d9::PreparedState& prepared) const;
    // Records the draw just prepared, or compares it with its record for the check.
    void noteUnchangedDraw(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext,
                           const translator::DrawInputs& in, const frontends::d3d9::PreparedState& prepared);
    void compareUnchangedDraw(const translator::DrawInputs* pInputs, const frontends::d3d9::PreparedState* pPrepared);
    // The capture inputs that set the draw just prepared apart from its record, and how far apart the two places are.
    std::string captureInputsApart(const UnchangedDraw& draw) const;
    // The largest difference between the place the full preparation gave the draw and its record's.
    float recordedPlaceApart(const UnchangedDraw& draw) const;
    void endUnchangedDrawsFrame();

    // True when the draw's render states mark it as a per-draw draw (rtx.d3d9v2.perDrawRenderState). Such a draw skips
    // the early change test and decide.
    bool perDrawMarked() const;
    // The prepared draw's fog, as the frontend records it.
    translator::FogRecord frontendFog() const;
    // Sends the camera the frontend chose for this draw (first draw of its type in the frame).
    void sendFrontendCamera(const frontends::d3d9::Decision& decision, const Matrix4& worldToView, const Matrix4& viewToProjection,
                            const frontends::d3d9::CameraSource& source);
    // The draw a camera feed comes from, for rtx.d3d9v2.log's camera cut lines.
    frontends::d3d9::CameraSource frontendCameraSource(const translator::DrawInputs& in, const frontends::d3d9::PreparedState& prepared,
                                                       bool early) const;
    frontends::d3d9::D3D9FrontendApp m_frontendApp;
    // The frontend's verdict for the draw being prepared, consumed by CommitGeometryToRT.
    frontends::d3d9::Decision m_frontendDecision;
    // The last VS constants hash, reused while no VS constant was written and the shader is the same.
    uint64_t m_frontendVsConstantsVersion = 0;
    XXH64_hash_t m_frontendVsConstantsShader = 0;
    XXH64_hash_t m_frontendVsConstantsHash = 0;
    XXH64_hash_t m_frontendVsConstantsMask = 0;
#endif
    // The first vertex of the last preparation's vertex range (the base vertex plus the lowest index), which
    // describeContent hashes from.
    int32_t m_preparedVertexOffset = 0;

    // Injects the ray traced image into targetImage, or into the bound render target when it is null.
    void triggerInjectRTX(const Rc<DxvkImage>& targetImage = nullptr);
    // rtx.worldSpaceCapture.offscreenScene: the offscreen render target this frame's ray traced draws went to. The ray
    // traced image goes into it when the game moves on to another target, so the game's own post effects and copy to the
    // screen carry it.
    Rc<DxvkImage> m_offscreenSceneTarget;
    // rtx.worldSpaceCapture.gameScreenEffects: the picture the game draws its scene into, also when it has the size of the
    // back buffer.
    ScenePicture m_scenePicture;
    // True when the game draws over a picture it saved, which this draw may put there.
    bool drawsOverSavedPicture(const DrawContext& drawContext);
    // True for a full-screen pass that replaces the whole target with a picture the game rendered.
    bool isPictureCopy(const DrawContext& drawContext) const;
    // Takes the bound target for the scene's picture when the draw is depth-tested.
    void noteScenePicture(const DrawContext& drawContext);
    // Tells the scene picture which part of an object the draw is, where it asks for that.
    void noteScenePart(const DrawContext& drawContext);
    // Finds the targets that hold a second drawing of the scene's objects for the bound full-screen pass.
    void noteSecondDrawings(const DrawContext& drawContext);
    uint32_t m_secondDrawingsLogged = 0;
    uint32_t m_partsBesideLogged = 0;
    // Names the mesh and the first texture of the draw.
    uint64_t objectPartKey(const DrawContext& drawContext) const;
    // Finds the targets whose texels shift where the bound full-screen pass reads the scene.
    void noteOffsetPictures(const DxvkImage* pScene);
    // Names the bound shaders and the shape of the bound target.
    uint64_t screenPassKey() const;
    fast_unordered_set m_savedPicturesLogged;
    // rtx.worldSpaceCapture.logChangingConstants: what happened around the injection into the offscreen scene target.
    Rc<DxvkImage> m_injectedSceneTarget;
    // [InjectTrace] lines left: draws and copies after an injection into an offscreen scene target.
    uint32_t m_injectTraceLines = 300;
    // The frame in which each offscreen scene target shape (size and format) last served as a prepass buffer: depth-tested
    // geometry drew into another scene-sized target while reading it, as a light prepass renderer's material pass reads
    // its light buffer. For a couple of frames after that, a screen pass reading a target of this shape does not trigger
    // the injection. The shape is kept rather than the image, since games create new targets of the same shape on scene
    // cuts, and only recently, since the same shape can hold the final scene in another part of the game.
    fast_unordered_map<uint32_t> m_prepassSceneShapes;
    static uint64_t sceneTargetShape(const DxvkImage& image) {
      const auto& info = image.info();
      return (uint64_t(info.extent.width) << 40) | (uint64_t(info.extent.height) << 20) | uint64_t(info.format);
    }
    // Records the source's shape when the current draw is depth-tested geometry that reads it while drawing into another
    // scene-sized target.
    void notePrepassRead(const Rc<DxvkImage>& source);
    bool isRecentPrepassShape(const DxvkImage& image) const;
    void traceDrawAfterInject();
    uint32_t m_sceneDrawsBeforeInject = 0;
    uint32_t m_sceneDrawsAfterInject = 0;
    uint32_t m_sceneInjectLogs = 0;
    // rtx.worldSpaceCapture.rasterOnlyUi: the image the ray traced picture went into this frame, and the scene draws
    // after it, which are defects.
    const DxvkImage* m_uiBoundaryTarget = nullptr;
    ScreenDrawOrder m_screenDrawOrder;
    fast_unordered_set m_untexturedUiLogged;
    uint32_t m_lateSceneDrawsFrame = 0;
    // What the game did with the boundary image after the boundary: colour clears, and copies out of it once scene draws
    // came after it, which shows a game that draws its scene a second time for a picture of its own.
    uint32_t m_boundaryClears = 0;
    uint32_t m_boundaryCopies = 0;
    std::string m_boundaryCopyTarget;
    uint32_t m_lateSceneEvents = 0;
    struct LateSceneCensus {
      uint32_t frames = 0;
      uint32_t framesWithLateDraws = 0;
      uint32_t dropped = 0;
    } m_lateScene;
    bool isLateSceneDraw();
    // Shader pairs logged once as perspective draws without a depth test that are not UI.
    fast_unordered_set m_perspectiveNotUiLogged;
    std::string m_sceneInjectTrigger;


    struct DrawCallType {
      RtxGeometryStatus status;
      bool triggerRtxInjection;
    };
    // Decides what happens to a draw that can be part of the scene.
    DrawCallType makeDrawCallType(const DrawContext& drawContext);
    // True for a draw into a texture the game made for itself, which the game reads later: it is drawn untouched, before
    // any rule about scene geometry sees it (documentation/WorldSpaceShaderCapture.md, "Textures the game draws for itself").
    // sceneReady: the ray traced image is in the scene target, or this draw does not call for it.
    bool passGameTextureDraw(const DrawContext& drawContext, bool sceneReady);
    bool isGameTextureDraw(const DrawContext& drawContext) const;
    bool replacesLightPass();
    bool readsTarget(const DxvkImage* pImage) const;
    bool m_gameTextureDraw = false;
    bool m_drawFromUserMemory = false;
    // Such draws since the last log line.
    uint32_t m_gameTextureDraws = 0;
    uint32_t m_gameTextureFrames = 0;

    bool checkBoundTextureCategory(const fast_unordered_set& textureCategory) const;

    bool isRenderingUI();

    Future<SkinningData> processSkinning(const RasterGeometry& geoData);

    // The bounds of the draw's input positions. A memoizationKey of 0 always computes them.
    Future<AxisAlignedBoundingBox> computeAxisAlignedBoundingBox(const RasterGeometry& geoData, const XXH64_hash_t memoizationKey);

    // `memoizationKey` identifies everything the buffers' part of the hashes is derived from. Pass 0 to force a full
    // re-hash. The vertex shader and its constants are not part of it and are hashed for every draw.
    // captureStreams is the draw's captureStreamsKey when it is captured in world space, 0 otherwise.
    Future<GeometryHashes> computeHash(RasterGeometry& geoData, const uint32_t maxIndexValue, const XXH64_hash_t memoizationKey,
                                       const XXH64_hash_t captureStreams);

    // Builds the memoization key for the current draw call, or returns 0 when this draw is not
    // eligible for memoization.
    XXH64_hash_t buildGeometryHashMemoizationKey(const RasterGeometry& geoData,
                                                 const VertexContext vertexContext[caps::MaxStreams],
                                                 const IndexContext& indexContext,
                                                 const uint32_t startIndex,
                                                 const int vertexIndexOffset,
                                                 const uint32_t maxIndexValue) const;

    void submitActiveDrawCallState();
  };
}
