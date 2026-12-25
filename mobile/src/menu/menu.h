// The Remix menu for touch screens: a tab on the screen edge that slides a panel in. Built with Dear ImGui, like the desktop menu.
// frame() runs on the game's render thread. touch(), region() and display() may be called from any thread.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
struct ImDrawData;

namespace rpm_menu {

enum Tag { kWorld, kUi, kSky, kIgnore };
struct TextureItem { uint64_t hash; uint32_t glTexture, width, height; Tag tag; };
struct Stats { std::string gpu; float gpuMs = 0, waitMs = 0, memoryMb = 0; uint32_t traced = 0, meshes = 0, textures = 0, instanced = 0, otherCamera = 0, noData = 0, noMatrix = 0; };

// What the menu needs from the wrapper. Every call comes from frame().
struct Host {
  virtual ~Host() = default;
  virtual std::string problem() = 0;                                  // why ray tracing cannot run, empty when it can
  virtual bool get(const char* key, std::string& value) = 0;
  virtual void set(const char* key, const std::string& value) = 0;    // applies at once
  virtual bool dirty() = 0;                                           // changes that are not in the settings file
  virtual bool save(std::string& message) = 0;
  virtual void undo() = 0;                                            // back to the last save
  virtual std::vector<TextureItem> textures() = 0;
  virtual void tag(uint64_t hash, Tag tag) = 0;
  virtual Stats stats() = 0;
  virtual int uiState() = 0;                                          // remixapi_UIState
  virtual void setUiState(int state) = 0;
};

enum Action { kDown = 0, kUp = 1, kMove = 2, kCancel = 3 };           // Android's MotionEvent numbers
void touch(int action, float x, float y);                             // 0..1 across the game's picture, top left first
struct Region { bool visible; float x0, y0, x1, y1; };
Region region();                                                      // where touches belong to the menu
struct Display { float dp = 0, left = 0, top = 0, right = 0, bottom = 0; }; // all as fractions of the picture's height (dp, top, bottom) or width
void display(const Display& d);

ImDrawData* frame(Host& host, int width, int height, float seconds);
// RGBA8 font atlas. The version changes when it has to be uploaded again. Its texture id in the draw data is 0.
unsigned fontAtlas(unsigned char** pixels, int* width, int* height);

// Starts passing Android's touches to touch(), and the report to the app. Does nothing useful elsewhere.
void startTouch();
std::string report();                                                 // what the wrapper sees in this game, by gles_layer.cpp

} // namespace rpm_menu
