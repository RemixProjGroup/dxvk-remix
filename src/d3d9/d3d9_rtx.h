#pragma once

#include "d3d9_state.h"
#include "d3d9_shader_matrix.h"
#include "d3d9_shader_material.h"
#include "../dxso/dxso_output_constants.h"
#include "../dxvk/dxvk_buffer.h"
#include "../dxvk/rtx_render/rtx_derived_texture_cache.h"
#include "../dxvk/rtx_render/rtx_image_utils.h"
#include "../util/util_threadpool.h"

#include <array>
#include <atomic>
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
      RTX_OPTION("rtx.worldSpaceCapture", bool, alphaTestFromShader, false,
                 "Reads from the pixel shader what a draw's alpha test compares. The test compares the alpha the shader writes, "
                 "which is not always the color texture's own alpha. Foliage whose shader inverts or scales it, for example, is "
                 "missing or cut the wrong way round without this option.");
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
      RTX_OPTION("rtx.worldSpaceCapture", bool, smoothNormals, false,
                 "Generates smooth normals for every world-space captured draw that gets no normals from "
                 "rtx.worldSpaceCapture.normalOutput, as rtx.smoothNormalsTextures does for single textures. Turn it on when "
                 "captured geometry looks faceted. Hard edges, such as a box's corners, are smoothed as well.");
      RTX_OPTION("rtx.worldSpaceCapture", int, normalMapLayout, 0,
                 "The channels the normal maps of rtx.worldSpaceCapture.normalSamplers keep tangent-space X and Y in. "
                 "0: Red and green. 1: Alpha and green, as DXT5nm normal maps do.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, emissiveSamplers, "",
                 "Comma-separated pixel shader sampler names that hold a self-illumination map, in order of preference. The "
                 "texture's color times rtx.worldSpaceCapture.emissiveIntensity is the draw's emitted light.");
      RTX_OPTION("rtx.worldSpaceCapture", float, emissiveIntensity, 1.f,
                 "The emissive intensity of the self-illumination maps of rtx.worldSpaceCapture.emissiveSamplers.");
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
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipAlbedoLessDraws, false,
                 "Leaves out of ray tracing the world-space captured draws whose pixel shader samples textures but names none of "
                 "rtx.worldSpaceCapture.albedoSamplers, as depth, normal or occlusion prepasses. Keep it off for games that color "
                 "untextured surfaces from shader constants.");
      RTX_OPTION("rtx.worldSpaceCapture", std::string, unprojectConstants, "",
                 "Comma-separated vertex shader constant names that mark effect shaders, such as billboards and particles, whose "
                 "vertex shader also uses the camera for screen offsets or fading. A draw whose vertex shader has one of them is not "
                 "replayed. Its own output is turned back into world space with the main camera instead.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, relativeClipMatrices, false,
                 "Ray traces geometry that a game places relative to the camera, as many engines do for trees, bushes and fences. "
                 "Turn it on when such objects are missing from the ray traced scene or slide along with the camera. "
                 "Drop shadows and other darkening layers the game blends over the scene this way are left out, since Remix casts "
                 "its own shadows. A sky drawn this way needs its texture in rtx.skyBoxTextures, or it is ray traced as a shell "
                 "around the camera. Turn it on before the first camera detection when rtx.worldSpaceCapture.autoDetect is used.");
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
      RTX_OPTION("rtx.worldSpaceCapture", bool, skipRepeatPasses, false,
                 "Ray traces only the first pass of a mesh when a game draws it several times per frame. A world-space captured draw "
                 "that writes no depth or tests depth with less-equal or equal, blended or not, and draws a mesh range already ray "
                 "traced this frame at the same placement and with the same first bones stays a raster draw. "
                 "Enable for games that shade each mesh in more than one opaque pass, which otherwise gives duplicate, flickering geometry. "
                 "With auto-detection, normal-only lighting passes are separated from a matching later diffuse multiply pass, "
                 "which supplies the opaque ray-traced material. Additive normal-lighting duplicates are suppressed.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, singleCamera, false,
                 "Gives every world-space captured draw of a frame the same camera: the camera the most draws used in the previous "
                 "frame. World-space geometry does not depend on the camera, so this only keeps draws from being filed under a "
                 "second camera (a reflection or screen pass, say) when draw order changes. With shared camera constants, the "
                 "view comes from the value most draws share this frame, and only the projection from the previous frame's camera. "
                 "Without them, the ray traced view lags the game by one frame of camera movement.");
      RTX_OPTION("rtx.worldSpaceCapture", bool, logChangingConstants, false,
                 "Diagnostic: every 300 frames, logs which vertex shader constants of world-space captured draws changed since the "
                 "same draw in the previous frame, by name from the constant table. Use it to find constants that change the "
                 "geometry hash every frame and belong in the camera-dependent list. Costs CPU time while on.");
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

    // With rtx.worldSpaceCapture.logChangingConstants, logs StretchRect copies made after the ray traced image went into
    // an offscreen scene target, as [InjectTrace], to find what covers it.
    void traceStretchRect(const D3D9CommonTexture* pSource, const D3D9CommonTexture* pDest);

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

    inline static const uint32_t kMaxConcurrentDraws = 6 * 1024; // some games issuing >3000 draw calls per frame...  account for some consumer thread lag with x2
    using GeometryProcessor = WorkerThreadPool<kMaxConcurrentDraws>;
    const std::unique_ptr<GeometryProcessor> m_pGeometryWorkers;
    AtomicQueue<DrawCallState, kMaxConcurrentDraws> m_drawCallStateQueue;
#if REMIX_D3D9_FRONTEND
    // The D3D9 frontend's CS-thread half: every committed draw goes through it.
    frontends::d3d9::D3D9Frontend m_frontend;
#endif

    DrawCallState m_activeDrawCallState;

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

    // While the window is inactive or minimized a game may draw whole frames without presenting them.
    // Frames are then ended at scene boundaries until the next present.
    std::atomic<bool> m_windowInactive { false };
    bool m_endingFramesWithoutPresent = false;
    uint32_t m_scenesThisFrame = 0;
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

    // Memoized geometry hashes, keyed by buildGeometryHashMemoizationKey(). Written from the
    // geometry worker threads once a hash completes and read from the main thread, hence the mutex.
    static constexpr size_t kMaxGeometryHashCacheEntries = 16384;
    std::unordered_map<XXH64_hash_t, GeometryHashes> m_geometryHashCache;
    mutable dxvk::mutex m_geometryHashCacheMutex;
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
    DxvkBufferSlice processIndexBuffer(const uint32_t indexCount, const uint32_t startIndex, const IndexContext& indexCtx, uint32_t& minIndex, uint32_t& maxIndex);

    void prepareVertexCapture(const int vertexIndexOffset);

    // rtx.worldSpaceCapture.albedoSamplers: the texture stage of the bound pixel shader's albedo sampler, cached per
    // shader. Returns kNoAlbedoStage when the shader names none of them.
    static constexpr uint32_t kNoAlbedoStage = UINT32_MAX;
    uint32_t findAlbedoStage();
    // rtx.worldSpaceCapture.materialColorConstants: multiplies the active material's albedo by the bound shaders'
    // material color.
    void applyMaterialColor();
    // rtx.worldSpaceCapture.normalSamplers and glossSamplers: the texture stages of the bound pixel shader's normal and
    // gloss samplers, cached per shader.
    struct PbrStages {
      uint32_t normal = kNoAlbedoStage;
      uint32_t gloss = kNoAlbedoStage;
      uint32_t emissive = kNoAlbedoStage;
    };
    PbrStages findPbrStages();
    // Gives the active material the normal and roughness maps the bound pixel shader samples.
    void applyPbrTextures();
    // Gives a draw whose color texture is in rtx.glowTextures that texture's bright texels as its emissive map.
    void applyGlow();
    struct GlowTexture {
      Rc<DxvkImageView> view;
      RtxImageUtils::GlowShape shape;
    };
    // The emissive maps of rtx.glowTextures by color texture hash, rebuilt when the threshold or softness changes.
    DerivedTextureCache<XXH64_hash_t, Rc<DxvkImageView>, GlowTexture> m_glowTextures;
    // rtx.worldSpaceCapture.glossInAlpha: the repacked spec/gloss map of a gloss texture, made once per image hash.
    Rc<DxvkImageView> specGlossRepacked(D3D9CommonTexture& gloss);
    DerivedTextureCache<XXH64_hash_t, Rc<DxvkImageView>, Rc<DxvkImageView>> m_specGlossRepacked;
    // Lets go of derived textures by the rules of DerivedTextureCache, twice a second.
    void sweepDerivedTextures();
    // Removes an image that Remix made from a game texture from the texture cache.
    void releaseDerivedImage(const Rc<DxvkImageView>& view);
    static uint64_t steadyClockMs();
    // The clock at the end of the last frame, which every lookup of a derived texture takes as its time.
    uint64_t m_derivedTextureTimeMs = steadyClockMs();
    uint64_t m_lastDerivedTextureSweepMs = 0;
    uint64_t m_lastDerivedTextureLogMs = 0;
    uint64_t m_loggedDerivedTextureDrops = 0;

    // rtx.vertexColorLights: scans the draw's baked vertex colors into the light grid once per capture inputs.
    void scanVertexColorLights(XXH64_hash_t slot, XXH64_hash_t inputs, const VertexContext vertexContext[caps::MaxStreams],
                               int vertexIndexOffset);
    // Submits the found lights, every frame, so they stay while their source is culled.
    void submitVertexColorLights();
    struct VertexLightCell {
      Vector3 position;  // weighted sum
      Vector3 color;     // weighted sum
      float weight = 0.f;
      uint32_t vertices = 0;
    };
    std::unordered_map<uint64_t, VertexLightCell> m_vertexLightCells;
    // Capture inputs already scanned, and the number of scanned inputs per draw slot. A slot with many is a moving object.
    std::unordered_set<XXH64_hash_t> m_vertexLightScanned;
    std::unordered_map<XXH64_hash_t, uint32_t> m_vertexLightSlotScans;
    std::vector<D3DLIGHT9> m_vertexLights;
    bool m_vertexLightsDirty = false;
    XXH64_hash_t m_vertexLightSettings = 0;
    XXH64_hash_t m_vertexLightBuild = 0;
    uint32_t m_vertexLightLogFrames = 0;
    uint32_t m_vertexLightUnsupportedLogs = 0;
    std::unordered_map<XXH64_hash_t, uint32_t> m_vertexLightShaderLogs;
    uint32_t m_vertexLightSkippedUncolored = 0;
    uint32_t m_vertexLightSkippedSkinned = 0;
    std::unordered_map<XXH64_hash_t, PbrStages> m_pbrStages;
    // rtx.worldSpaceCapture.logChangingConstants: the color textures whose size, mips and sampler were logged.
    std::unordered_set<XXH64_hash_t> m_loggedTextureQuality;

    // rtx.worldSpaceCapture.alphaTestFromShader. The alpha of shaders that compute it from draw constants, by the shader
    // and the values of those constants.
    std::unordered_map<XXH64_hash_t, DxsoAlphaOutput> m_alphaOutputs;
    std::unordered_set<XXH64_hash_t> m_loggedAlphaTests;
    // Turns the draw's alpha test into one on the color texture's alpha. Returns false when no pixel passes it.
    bool applyShaderAlphaTest(uint32_t colorStage);
    // Views of DXT5nm normal maps that read alpha as red, keyed by the view they were made from.
    // The entry's source keeps the key's address from being reused.
    DerivedTextureCache<const DxvkImageView*, Rc<DxvkImageView>, Rc<DxvkImageView>> m_swizzledNormalViews { swizzledViewPolicy() };
    static DerivedTexturePolicy swizzledViewPolicy();
    Rc<DxvkImageView> normalMapView(const Rc<DxvkImageView>& view);
    std::unordered_set<XXH64_hash_t> m_loggedMaterialColorShaders;
    std::unordered_map<XXH64_hash_t, uint32_t> m_albedoStages;
    // Pixel shaders that sample textures but name none of rtx.worldSpaceCapture.albedoSamplers.
    std::unordered_set<XXH64_hash_t> m_albedoLessShaders;
    // rtx.worldSpaceCapture.logChangingConstants: the UI-tagged texture bindings already logged.
    std::unordered_set<XXH64_hash_t> m_loggedUiBindings;

    // rtx.worldSpaceCapture.logChangingConstants: draws grouped by shader pair, depth test, blending, projection and
    // outcome, logged with the other world-space capture lines.
    struct DrawCensusEntry {
      std::string description;
      uint32_t draws = 0;
      XXH64_hash_t texture = 0;
    };
    std::unordered_map<XXH64_hash_t, DrawCensusEntry> m_drawCensus;
    bool m_censusUi = false;

    // The projection of the bound vertex shader's 4x4 matrix constants.
    enum class ShaderProjection { None, Orthographic, Perspective };
    ShaderProjection vertexShaderProjection() const;
    // rtx.worldSpaceCapture.autoCategories: the texture the draw's material would use, and whether its draw is UI by
    // its render state.
    XXH64_hash_t autoCategoryTexture();
    bool isAutoUiDraw();
    // Sets the categories rtx.worldSpaceCapture.autoCategories derives from the render state on the active draw.
    void applyAutoCategories();
    // rtx.worldSpaceCapture.autoTagTextures: adds the texture to the list once per session.
    void autoTagTexture(XXH64_hash_t texture, RtxOption<fast_unordered_set>& list, const char* listName);
    std::unordered_set<XXH64_hash_t> m_autoTaggedTextures;
    // The float registers each vertex shader declares in its constant table, so registers it never reads, which keep
    // other draws' values, stay out of the identity hashes. Empty for a shader without a constant table.
    std::unordered_map<XXH64_hash_t, std::vector<bool>> m_declaredRegisters;
    void recordDrawCensus(PrepareDrawFlags flags);
    void logDrawCensus();

    // rtx.shaderLights: reads the light of the bound pixel shader's light pass and sends it to Remix, once per light and
    // frame.
    void collectShaderLight();
    void collectVertexShaderLights();
    void collectPixelShaderLights();
    std::unordered_set<XXH64_hash_t> m_pixelLightsLogged;
    // The space and axis order validated for pixel shader lights, keyed by the registers that hold the light
    // positions. Shaders whose surface position cannot be traced, such as those that index their world matrices,
    // use the space a shader with the same light registers was validated in.
    struct PixelLightSpace {
      uint32_t permutation = 0;
      bool world = true;
    };
    std::unordered_map<XXH64_hash_t, PixelLightSpace> m_pixelLightSpaces;
    void applyShaderEmission();
    std::string m_emissionSelectionSource;
    std::unordered_set<XXH64_hash_t> m_emissionShaders;
    std::unordered_set<XXH64_hash_t> m_emissionLogged;
    std::unordered_set<XXH64_hash_t> m_vertexLightsLogged;
      bool isShaderLightPass();
    std::unordered_set<XXH64_hash_t> m_shaderLightsThisFrame;
      std::string m_shaderLightPassSource;
      std::vector<std::string> m_shaderLightPassNames;
      std::unordered_map<XXH64_hash_t, uint32_t> m_shaderLightPassMasks;
      uint32_t m_shaderLightPassesReplaced = 0;
      uint32_t m_shaderDiffusePassesPromoted = 0;
      struct ShaderLightingSurface {
        ShaderMaterialPasses passes;
        TextureRef normal;
      };
      std::unordered_map<XXH64_hash_t, ShaderLightingSurface> m_shaderLightingSurfaces;
      uint32_t m_shaderLightLogFrames = 0;
    void logUiTextureBindings(uint32_t albedoStage);

    // The parsed rtx.worldSpaceCapture name options, refreshed when an option string changes.
    struct WorldSpaceCaptureNames {
      std::string cameraSource;
      std::string substituteSource;
      std::string ignoredSource;
      std::string sharedCameraSource;
      std::string albedoSource;
      std::string materialColorSource;
      std::vector<std::string> materialColor;
      std::string unprojectSource;
      std::vector<std::string> unproject;
      std::string objectToViewSource;
      std::vector<std::string> objectToView;
      std::string boolGatedSource;
      std::vector<std::pair<std::string, std::string>> boolGated;
      std::vector<std::string> camera;
      std::vector<std::string> albedo;
      std::string normalSource;
      std::vector<std::string> normal;
      std::string glossSource;
      std::vector<std::string> gloss;
      std::string emissiveSource;
      std::vector<std::string> emissive;
      std::vector<std::string> ignored;
      std::vector<std::string> sharedCamera;
      std::vector<std::pair<std::string, std::string>> substitutes;
    } m_worldSpaceNames;

    // The world-space capture of the draw being prepared.
    struct WorldSpaceCaptureDraw {
      bool active = false;
      bool vertexLightingResolved = false;
      // D3D9RtxVertexCaptureData::texcoordSelector: the vertex shader output the material's color texture reads.
      uint32_t texcoordSelector = 0;
      bool deferSubmission = false;
      uint64_t deferredSerial = 0;
      ShaderCameraPose reference;
      // Vertex shader float constant registers and the values the capture replay writes to them.
      std::vector<std::pair<uint32_t, Vector4>> patches;
      // Registers of ignored constants, left out of the hashes.
      std::vector<uint32_t> unhashed;
      // The object-to-world matrix the replay writes, which places the object for the frontend's instance matching.
      // Identity when the draw writes none, and for a camera-relative draw, whose matrix only holds the camera position.
      Matrix4 placement;
      // The draw's captured vertices, which only the replay writes.
      DxvkBufferSlice capturedVertices;
      // The capture inputs equal the last frame's, so neither the capture nor the replay runs.
      bool captureSkipped = false;
      // The draw's positions are relative to the camera, so the replay adds the camera position,
      // and only the shader's other constants tell where the object stands.
      bool eyeRelative = false;
      Vector3 eye;
      // The registers of a camera-relative draw that follow the camera, in order, with the world value each stands for.
      // The hashes take these values instead of the registers.
      std::vector<std::pair<uint32_t, Vector4>> stableRegisters;
      // One of them reaches the position, so the draw stands in the world and does not move with the camera.
      bool placedByConstants = false;
      // The camera-relative draw was placed with the camera its own constants hold, so it does not wait for the frame camera.
      bool ownCamera = false;
      // The camera position the draw was placed with is not in its constants, so the camera has moved since.
      bool cameraUnconfirmed = false;
      // The camera-relative draw darkens what is behind it, as a drop shadow does.
      bool relativeMultiply = false;
    } m_worldSpaceDraw;

    ShaderSceneMotion m_sceneMotion;
    ShaderProjectionResolver m_sceneProjection;
    uint32_t m_sceneMotionLogFrame = 0;
    void logSceneMotion();

    // The vertex capture buffer bound while no captured draw is drawn, since every vertex shader writes its capture.
    Rc<DxvkBuffer> m_captureScratch;
    DxvkBufferSlice captureScratch();

    // Mesh ranges ray traced this frame, for rtx.worldSpaceCapture.skipRepeatPasses.
    std::unordered_set<XXH64_hash_t> m_worldSpaceSentMeshes;
    // Identifies the mesh range a draw reads, without its shader or constants.
    XXH64_hash_t meshRangeKey(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext) const;
    // Identifies where the captured draw stands, to tell another pass of a mesh from a copy of it elsewhere.
    XXH64_hash_t worldSpacePlaceKey() const;
    // Sets mask to the float constants that can reach the bound vertex shader's position.
    // Returns false and sets every register when the shader could not be analysed.
    bool positionConstants(DxsoConstantMask& mask) const;

    // rtx.worldSpaceCapture.shadowPassKeepsObjects: the scene objects drawn from each mesh range, and the frame they
    // were last drawn in, so a shadow-map draw of the same range keeps them.
    struct SceneMeshHandles {
      std::array<uint64_t, 4> handles = {};
      uint32_t frame = 0;
    };
    std::unordered_map<XXH64_hash_t, SceneMeshHandles> m_sceneMeshHandles;
    std::unordered_set<uint64_t> m_shadowKeptThisFrame;
    uint32_t m_shadowFrame = 0;
    uint32_t m_shadowDraws = 0;
    uint32_t m_shadowMatchedDraws = 0;
    // unchanged: the draw's capture inputs equal the last frame's, or its preparation was skipped as unchanged.
    void noteSceneMesh(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext, bool unchanged);
    void noteShadowCaster(const DrawContext& drawContext);

    // rtx.worldSpaceCapture.logChangingConstants: the float constants of each world-space captured draw in the
    // previous frame, keyed by shader and draw range, and the changes counted since the last log line.
    std::unordered_map<XXH64_hash_t, std::vector<Vector4>> m_worldSpacePreviousConstants;
    std::unordered_map<std::string, uint32_t> m_worldSpaceChangedNames;
    // The changes among them that the capture change test sees, keyed "<vertex shader>:<constant name>".
    std::unordered_map<std::string, uint32_t> m_worldSpaceRecapturingNames;
    uint32_t m_worldSpaceChangedUnnamed = 0;
    uint32_t m_worldSpaceComparedDraws = 0;
    uint32_t m_worldSpaceChangedDraws = 0;
    uint32_t m_worldSpaceLogFrames = 0;
    // How often each mesh range was drawn this frame, the histogram of those counts (1, 2, 3, 4 and more) and the
    // render state of each pass, counted since the last log line.
    std::unordered_map<XXH64_hash_t, uint32_t> m_worldSpaceMeshPasses;
    std::array<uint32_t, 4> m_worldSpacePassHistogram = {};
    std::unordered_map<std::string, uint32_t> m_worldSpacePassStates;
    // The color texture of each mesh's first pass this frame, and how often a second pass had the same one.
    std::unordered_map<XXH64_hash_t, XXH64_hash_t> m_worldSpaceFirstPassTexture;
    uint32_t m_worldSpaceSecondPassSameTexture = 0;
    uint32_t m_worldSpaceSecondPassOtherTexture = 0;
    // Draws per color texture for first and second passes, since the last log line.
    std::unordered_map<XXH64_hash_t, uint32_t> m_worldSpacePassTextures[2];
    void trackChangingConstants(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext);
    void logChangingConstants();

    // Hashes the first registerCount vertex shader float constants. For a world-space captured draw it hashes them as
    // the capture replay sees them, without the camera, so the hash does not change when only the camera moves.
    // With pKept, only the registers in it are hashed.
    // Only hashVertexShaderConstants calls it, so every constant hash leaves out the same registers.
    XXH64_hash_t hashVertexShaderFloatConstants(uint32_t registerCount, XXH64_hash_t seed,
                                                const DxsoConstantMask* pKept = nullptr) const;
    // The float constants that can reach the outputs the bound vertex shader's capture keeps.
    // Returns false when the shader could not be analysed, and every constant then counts.
    bool capturedConstantMask(DxsoConstantMask& mask) const;
    // The registers a world-space captured draw's constant hashes take under hashCapturedConstantsOnly, written to storage.
    // Returns null when every register counts.
    const DxsoConstantMask* keptConstants(DxsoConstantMask& storage) const;
    // Hashes the bound vertex shader's float, integer and boolean constants. The capture change test, the geometry hash
    // and the frontend identity all use it with the same pKept, since a skipped capture is kept only when the geometry
    // hash agrees (see "Constants that reach the captured outputs" in
    // WorldSpaceShaderCapture.md).
    XXH64_hash_t hashVertexShaderConstants(XXH64_hash_t seed, const DxsoConstantMask* pKept) const;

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
    std::unordered_set<uint64_t> m_loggedOffscreenTargets;
    // rtx.worldSpaceCapture.logChangingConstants: traced camera slots replaced or rejected by the per-draw camera check.
    uint32_t m_autoCameraAccepted = 0;
    uint32_t m_autoCameraRejected = 0;
    uint32_t m_autoCameraLogFrames = 0;
    // The detected camera's world-to-projection matrix as the game last sent it, which other constants are compared with.
    Matrix4 m_autoCameraReference;
    bool m_hasAutoCameraReference = false;
    bool m_loggedInvalidAutoCamera = false;
    // rtx.worldSpaceCapture.autoDetect: the first texture of the pixel shader that is not a render target or depth buffer.
    uint32_t findAutoAlbedoStage() const;
    uint32_t captureTexcoordSelector() const { return m_worldSpaceDraw.active ? m_worldSpaceDraw.texcoordSelector : 0u; }
    uint32_t findTexcoordSelector();
    // Whether the mesh has texture coordinates of its own that ray tracing can read.
    bool hasReadableInputTexcoords() const;
    bool isAlbedoLessShaderDraw();
    // Returns true when the vertex shader's captured output holds the world normal.
    static bool capturesOutputNormal(const D3D9CommonShader* pVertexShader);
    // Sets the categories of a world-space draw whose normals Remix generates.
    void applyGeneratedNormalCategory();
    void observeAutoCamera(const std::vector<DxsoCtab::Constant>& ctab);
    void advanceAutoCamera();

    using WorldSpaceFrameCamera = ShaderCameraPose;
    // Unambiguous mesh/shader sources of the previous frame's winning camera.
    std::unordered_set<XXH64_hash_t> m_worldSpaceMainCameraSources;
    std::unordered_map<XXH64_hash_t, XXH64_hash_t> m_worldSpaceCameraSources;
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
    std::unordered_map<XXH64_hash_t, WorldSpaceFrameCamera> m_worldSpaceFrameCameras;
    // rtx.worldSpaceCapture.logChangingConstants: draws of each vertex shader, and how many were captured.
    // Also how many draws had a frontend identity key that no draw had in the previous frame, and how many of the
    // draws read a dynamic buffer.
    struct WorldSpaceShaderDraws {
      uint32_t draws = 0;
      uint32_t captured = 0;
      uint32_t newKeys = 0;
      uint32_t dynamic = 0;
    };
    std::unordered_set<XXH64_hash_t> m_worldSpaceFrameKeys;
    std::unordered_set<XXH64_hash_t> m_worldSpacePreviousFrameKeys;
    std::unordered_map<XXH64_hash_t, WorldSpaceShaderDraws> m_worldSpaceShaderDraws;
    // The first camera of this frame next to the previous frame's main camera.
    ShaderCameraReference m_worldSpaceFrameCamera;
    // rtx.worldSpaceCapture.sharedCameraConstants: draw counts for the camera log.
    uint32_t m_worldSpaceSharedAccepted = 0;
    uint32_t m_worldSpaceSharedObjects = 0;
    uint32_t m_worldSpaceSharedRejected = 0;
    // rtx.worldSpaceCapture.singleCamera: the camera most draws read in the previous frame.
    bool m_worldSpaceHasMainCamera = false;
    WorldSpaceFrameCamera m_worldSpaceMainCamera;
    // The main camera of the frame before, which gives the camera's motion for isMainCameraInMotion.
    WorldSpaceFrameCamera m_worldSpacePreviousMainCamera;
    bool m_worldSpaceHasPreviousMainCamera = false;
    // True when the view is the main camera moved on by up to about twice its last frame's motion, which lets a fast
    // camera keep its draws although the main camera was chosen a frame earlier.
    bool isMainCameraInMotion(const Matrix4& worldToView) const;
    // True when the main camera's view changed in the last frame.
    bool mainCameraMoved() const;
    // rtx.worldSpaceCapture.relativeClipMatrices: the cameras this frame's draws gave, and per vertex shader the register
    // that held the camera position in an earlier draw.
    ShaderFrameCameras m_frameCameras;
    std::unordered_map<XXH64_hash_t, uint32_t> m_relativeEyeRegisters;
    ShaderEyeRegisters m_eyeRegisters;
    void recordFrameCamera(const WorldSpaceFrameCamera& camera);
    // rtx.worldSpaceCapture.logChangingConstants: camera-relative draws by outcome since the last log line.
    struct RelativeClipCounts {
      uint32_t ownCamera = 0;
      uint32_t exact = 0;
      uint32_t general = 0;
      uint32_t multiply = 0;
      uint32_t raster = 0;
      // Frames whose main camera came from the objects' draws, and those in which nothing gave one.
      uint32_t objectVotes = 0;
      uint32_t noVotes = 0;
      uint32_t frames = 0;
    } m_relativeClipCounts;
    void logRelativeClips();
    // rtx.worldSpaceCapture.relativeClipMatrices: keeps the main camera with the scene when the usual votes are missing.
    ShaderCameraHandover m_cameraHandover;
    uint32_t m_cameraHandoverLogs = 0;
    void recordCameraHandover(const WorldSpaceFrameCamera& camera, bool mainProjection);
    // Adds the handover's cameras to the frame's votes. Returns true when they are votes of the objects' draws.
    bool voteCameraHandover();
    // Per vertex shader and traced camera slot: how often the slot's value was the camera and how often it was not. A
    // slot that has been the camera in a shader many times and almost never anything else is trusted there, and is
    // replaced without the per-draw value test, which fast camera motion can fail.
    struct TracedSlotHistory {
      uint32_t accepted = 0;
      uint32_t rejected = 0;
    };
    std::unordered_map<uint64_t, TracedSlotHistory> m_tracedSlotHistory;
    // Cameras per frame since the last log line, and the cameras of the last frame, for logChangingConstants.
    uint32_t m_worldSpaceCameraFrames = 0;
    uint32_t m_worldSpaceCameraSum = 0;
    uint32_t m_worldSpaceCameraMax = 0;
    std::string m_worldSpaceLastFrameCameras;
    // Picks the main camera from this frame's cameras and starts the next frame.
    void endWorldSpaceCameraFrame();
    // Shaders whose world-space capture plan was logged.
    std::unordered_set<uint64_t> m_worldSpaceLoggedShaders;
    // Vertex shaders logged for instanced draws, which world-space capture leaves raster.
    std::unordered_set<uint64_t> m_worldSpaceInstancedShaders;

    // Resolves the world-space capture of the current draw into m_worldSpaceDraw, and its camera into transformData.
    // Returns false when the draw keeps the regular vertex capture.
    // rtx.worldSpaceCapture.enable, for a device whose vertex shaders were compiled with the capture's code. An option
    // turned on after the device was created logs once and stays off until the next start.
    bool worldSpaceCaptureEnabled() const;
    bool resolveWorldSpaceCapture(DrawCallTransforms& transformData, XXH64_hash_t meshKey);
    // rtx.worldSpaceCapture.relativeClipMatrices: places a draw through a matrix that takes positions relative to the camera.
    // Returns the camera it is placed with, or nothing when no matrix fits.
    // pNote receives the reason for the log when it is not null.
    std::optional<WorldSpaceFrameCamera> resolveRelativeClip(const std::vector<DxsoCtab::Constant>& ctab,
                                                             const WorldSpaceFrameCamera* pMainCamera, std::string* pNote);
    // Lets a camera-relative draw keep its identity while the camera moves.
    void stabilizeEyeRegisters(XXH64_hash_t meshKey);

    // True when every vertex element the draw reads lies inside its stream's buffer,
    // and a stream with a stride holds the whole range.
    bool verticesInRange(const VertexContext vertexContext[caps::MaxStreams], int64_t firstVertex, uint32_t vertexCount) const;
    void processVertices(const VertexContext vertexContext[caps::MaxStreams], int vertexIndexOffset, RasterGeometry& geoData);

    bool processRenderState(XXH64_hash_t meshKey);

    template<bool FixedFunction>
    bool processTextures();

    PrepareDrawFlags internalPrepareDraw(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext);
    // internalPrepareDraw = head + body (the early change test runs between them). The head (post-injection
    // gate, makeDrawCallType) runs for every draw; false = stop with `flags`.
    bool prepareDrawHead(const DrawContext& drawContext, PrepareDrawFlags& flags);
    PrepareDrawFlags prepareDrawBody(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext);
    // processRenderState's clip plane and D3D9 light steps, also run for draws the early change test skips.
    void updateClipPlanes();
    void emitDirtyLights();

#if REMIX_D3D9_FRONTEND
    // D3D9 v2: describe a draw committed to ray tracing by ids and versions for the
    // frontend's app-thread half. Called after internalPrepareDraw, while m_activeDrawCallState still holds the draw.
    // flags: what the preparation returned (a skip stores the ApplyDrawState bit).
    void observeFrontendInputs(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                               const DrawContext& drawContext, bool userPointer, PrepareDrawFlags flags);
    // Everything a world-space capture's vertices depend on: buffer ids and content versions, the drawn range, the
    // declaration, the shader and its constants with the camera removed, the material and categories.
    // Returns kEmptyHash when a source is dynamic and its version does not show its content.
    XXH64_hash_t captureInputsKey(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                                  const DrawContext& drawContext);
    // Capture input keys by mesh slot, this frame's and the last frame's, for skipping unchanged captures.
    std::unordered_map<XXH64_hash_t, XXH64_hash_t> m_captureInputsCurrent;
    std::unordered_map<XXH64_hash_t, XXH64_hash_t> m_captureInputsPrevious;
    uint32_t m_skippedCaptureMismatches = 0;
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
    std::unordered_map<XXH64_hash_t, std::pair<uint32_t, uint32_t>> m_boneRangeCache;
    // The content of the index range the draw reads, seeded with the primitive count (translator::DrawInputs::kIndexContent).
    // Returns 0 when the range is not host-mapped or lies outside the buffer.
    XXH64_hash_t hashIndexRange(const IndexContext& indexContext, const DrawContext& drawContext);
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
    // rtx.worldSpaceCapture.logChangingConstants: what happened around the injection into the offscreen scene target.
    Rc<DxvkImage> m_injectedSceneTarget;
    // [InjectTrace] lines left: draws and copies after an injection into an offscreen scene target.
    uint32_t m_injectTraceLines = 300;
    // The frame in which each offscreen scene target shape (size and format) last served as a prepass buffer: depth-tested
    // geometry drew into another scene-sized target while reading it, as a light prepass renderer's material pass reads
    // its light buffer. For a couple of frames after that, a screen pass reading a target of this shape does not trigger
    // the injection. The shape is kept rather than the image, since games create new targets of the same shape on scene
    // cuts, and only recently, since the same shape can hold the final scene in another part of the game.
    std::unordered_map<uint64_t, uint32_t> m_prepassSceneShapes;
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
    std::string m_sceneInjectTrigger;


    struct DrawCallType {
      RtxGeometryStatus status;
      bool triggerRtxInjection;
    };
    DrawCallType makeDrawCallType(const DrawContext& drawContext);

    bool checkBoundTextureCategory(const fast_unordered_set& textureCategory) const;

    bool isRenderingUI();

    Future<SkinningData> processSkinning(const RasterGeometry& geoData);

    Future<AxisAlignedBoundingBox> computeAxisAlignedBoundingBox(const RasterGeometry& geoData);

    // `memoizationKey` identifies the complete set of inputs this hash is derived from. Pass 0 to
    // force a full re-hash (the behaviour before memoization existed).
    Future<GeometryHashes> computeHash(RasterGeometry& geoData, const uint32_t maxIndexValue, const XXH64_hash_t memoizationKey);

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
