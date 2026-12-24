#include "menu.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include "roboto.inc"

namespace rpm_menu {
namespace {

struct Event { int action; float x, y; };
std::mutex g_lock; std::vector<Event> g_events; Region g_region{}; Display g_display; // shared with the touch thread

constexpr ImU32 kPanel = IM_COL32(19, 21, 26, 245), kRow = IM_COL32(36, 40, 49, 255), kLine = IM_COL32(58, 64, 77, 255), kText = IM_COL32(240, 242, 246, 255), kDim = IM_COL32(168, 175, 189, 255),
  kAccent = IM_COL32(255, 176, 74, 255), kOnAccent = IM_COL32(30, 20, 6, 255), kPressed = IM_COL32(255, 255, 255, 28);

float g_dp = 1; unsigned g_fontVersion = 0; ImFont *g_body = nullptr, *g_title = nullptr;
bool g_open = false, g_right = true, g_loaded = false; float g_slide = 0, g_tabY = 0.38f; int g_page = 0, g_lastUi = 0;
struct { bool tab = false, tabMoved = false, panel = false; int axis = 0; ImVec2 start, pos; float scroll = 0, velocity = 0, time = 0; } g_touch; // axis: 0 a tap so far, 1 sideways, 2 up and down
uint64_t g_picked = 0; std::string g_message; float g_messageTime = 0; const char* g_held = nullptr; float g_heldValue = 0; Host* g_host = nullptr;

ImVec2 operator+(ImVec2 a, ImVec2 b) { return { a.x + b.x, a.y + b.y }; }
ImVec2 operator-(ImVec2 a, ImVec2 b) { return { a.x - b.x, a.y - b.y }; }
float dp(float v) { return std::round(v * g_dp); }
std::string format(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string format(const char* f, ...) { char b[256]; va_list a; va_start(a, f); std::vsnprintf(b, sizeof(b), f, a); va_end(a); return b; }

float number(const char* key, float fallback = 0) { std::string v; return g_host->get(key, v) ? std::strtof(v.c_str(), nullptr) : fallback; }
bool flag(const char* key) { std::string v; return g_host->get(key, v) && (v == "True" || v == "true" || v == "1"); }
void set(const char* key, float v) { g_host->set(key, format("%.6g", double(v))); }
void set(const char* key, int v) { g_host->set(key, std::to_string(v)); }
void set(const char* key, bool v) { g_host->set(key, v ? "True" : "False"); }
bool vector3(const char* key, float* v) { std::string s; return g_host->get(key, s) && std::sscanf(s.c_str(), "%f , %f , %f", &v[0], &v[1], &v[2]) == 3; }
void set(const char* key, const float* v) { g_host->set(key, format("%.4g, %.4g, %.4g", double(v[0]), double(v[1]), double(v[2]))); }

// ---------------------------------------------------------------- widgets. A tap counts only when the finger did not travel.

void label(ImVec2 at, ImU32 color, const std::string& s, ImFont* font = nullptr) { if (!font) font = g_body; ImGui::GetWindowDrawList()->AddText(font, font->FontSize, at, color, s.c_str()); }
ImVec2 measure(const std::string& s, ImFont* font = nullptr) { if (!font) font = g_body; return font->CalcTextSizeA(font->FontSize, 1e9f, 0, s.c_str()); }
void centered(ImVec2 a, ImVec2 b, ImU32 color, const std::string& s) { ImVec2 t = measure(s); label({ (a.x + b.x - t.x) / 2, (a.y + b.y - t.y) / 2 }, color, s); }

struct Item { ImVec2 a, b; bool tapped, held; };
Item item(const char* id, float width, float height) {
  Item i; i.a = ImGui::GetCursorScreenPos(); i.b = i.a + ImVec2(width, height); i.tapped = ImGui::InvisibleButton(id, { width, height }) && g_touch.axis == 0; i.held = ImGui::IsItemActive() && g_touch.axis != 2;
  return i;
}
float rowWidth() { return ImGui::GetContentRegionAvail().x; }
void gap(float v) { ImGui::Dummy({ 1, dp(v) }); }
void note(const std::string& s) { ImGui::PushTextWrapPos(0); ImGui::PushStyleColor(ImGuiCol_Text, kDim); ImGui::TextUnformatted(s.c_str()); ImGui::PopStyleColor(); ImGui::PopTextWrapPos(); }

bool button(const char* text, float width, bool primary = false, bool enabled = true) {
  Item i = item(text, width, dp(48)); auto* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(i.a, i.b, primary && enabled ? kAccent : kRow, dp(10)); if (i.held && enabled) d->AddRectFilled(i.a, i.b, kPressed, dp(10));
  centered(i.a, i.b, !enabled ? IM_COL32(120, 126, 138, 255) : primary ? kOnAccent : kText, text);
  return i.tapped && enabled;
}
bool toggle(const char* text, bool on, float width = 0) {
  Item i = item(text, width > 0 ? width : rowWidth(), dp(48)); auto* d = ImGui::GetWindowDrawList(); const float w = dp(46), h = dp(26), y = (i.a.y + i.b.y - h) / 2, x = i.b.x - w;
  if (width <= 0) label({ i.a.x, (i.a.y + i.b.y - g_body->FontSize) / 2 }, kText, text);
  d->AddRectFilled({ x, y }, { x + w, y + h }, on ? kAccent : kLine, h / 2); d->AddCircleFilled({ on ? x + w - h / 2 : x + h / 2, y + h / 2 }, h / 2 - dp(3), on ? kOnAccent : kText);
  return i.tapped;
}
// Returns the tapped index or -1.
int segments(const char* id, const char* const* names, int count, int selected) {
  ImVec2 a = ImGui::GetCursorScreenPos(); const float w = rowWidth(), h = dp(46); auto* d = ImGui::GetWindowDrawList(); int tapped = -1;
  d->AddRectFilled(a, a + ImVec2(w, h), kRow, dp(10)); ImGui::PushID(id);
  for (int k = 0; k < count; ++k) {
    if (k) ImGui::SameLine(0, 0);
    ImGui::PushID(k); Item i = item("s", std::floor(w / float(count)), h); ImGui::PopID();
    if (k == selected) d->AddRectFilled(i.a + ImVec2(dp(3), dp(3)), i.b - ImVec2(dp(3), dp(3)), kAccent, dp(8)); else if (i.held) d->AddRectFilled(i.a, i.b, kPressed, dp(10));
    centered(i.a, i.b, k == selected ? kOnAccent : kText, names[k]); if (i.tapped) tapped = k;
  }
  ImGui::PopID(); return tapped;
}
// The value follows a sideways drag or a tap on the track. An up-and-down drag scrolls the page instead. With `late`, the value applies on release.
bool slider(const char* text, const std::string& shown, float low, float high, float step, float& value, bool late = false) {
  Item i = item(text, rowWidth(), dp(60)); auto* d = ImGui::GetWindowDrawList(); const float r = dp(11), x0 = i.a.x + r, x1 = i.b.x - r, y = i.b.y - dp(17);
  const bool dragging = i.held && g_touch.axis == 1; bool changed = false; float now = g_held == text ? g_heldValue : value;
  if (dragging || i.tapped) {
    float t = std::clamp((g_touch.pos.x - x0) / (x1 - x0), 0.0f, 1.0f); now = std::clamp(low + std::round(t * (high - low) / step) * step, low, high);
    if (late && dragging) { g_held = text; g_heldValue = now; } else if (now != value) { value = now; changed = true; }
  } else if (g_held == text) { g_held = nullptr; if (now != value) { value = now; changed = true; } }
  const float x = x0 + (x1 - x0) * std::clamp((now - low) / (high - low), 0.0f, 1.0f); ImVec2 size = measure(shown);
  label({ i.a.x, i.a.y + dp(6) }, kText, text); label({ i.b.x - size.x, i.a.y + dp(6) }, g_held == text ? kAccent : kDim, shown);
  d->AddRectFilled({ x0, y - dp(2) }, { x1, y + dp(2) }, kLine, dp(2)); d->AddRectFilled({ x0, y - dp(2) }, { x, y + dp(2) }, kAccent, dp(2)); d->AddCircleFilled({ x, y }, dragging ? r + dp(3) : r, kAccent);
  return changed;
}
float shownValue(const char* text, float value) { return g_held == text ? g_heldValue : value; }

// ---------------------------------------------------------------- pages

void qualityPage() {
  struct Preset { float scale; int bounces, samples, passes; }; static const Preset presets[3] = { { 0.35f, 0, 1, 4 }, { 0.5f, 1, 1, 4 }, { 0.75f, 2, 1, 5 } }; static const char* const names[3] = { "Fast", "Balanced", "High" };
  float scale = number("rtx.resolutionScale"); float bounces = number("rtx.pathMaxBounces"), samples = number("mobile.samplesPerPixel"), passes = number("mobile.denoisePasses"), history = number("mobile.maxHistory");
  int now = -1; for (int k = 0; k < 3; ++k) if (std::fabs(presets[k].scale - scale) < 0.005f && presets[k].bounces == int(bounces) && presets[k].samples == int(samples) && presets[k].passes == int(passes)) now = k;
  if (int k = segments("preset", names, 3, now); k >= 0) { set("rtx.resolutionScale", presets[k].scale); set("rtx.pathMaxBounces", presets[k].bounces); set("mobile.samplesPerPixel", presets[k].samples); set("mobile.denoisePasses", presets[k].passes); return; }
  gap(6);
  if (slider("Resolution", format("%.0f%%", double(shownValue("Resolution", scale) * 100)), 0.1f, 1, 0.05f, scale, true)) set("rtx.resolutionScale", scale);
  if (slider("Light bounces", format("%.0f", double(bounces)), 0, 4, 1, bounces)) set("rtx.pathMaxBounces", int(bounces));
  if (slider("Rays per pixel", format("%.0f", double(samples)), 1, 8, 1, samples)) set("mobile.samplesPerPixel", int(samples));
  if (slider("Noise filter", passes < 1 ? "Off" : format("%.0f", double(passes)), 0, 5, 1, passes)) set("mobile.denoisePasses", int(passes));
  if (slider("Light smoothing", format("%.0f frames", double(history)), 1, 64, 1, history)) set("mobile.maxHistory", int(history));
  if (toggle("Skip the game's own 3D draw", flag("mobile.skipRaster"))) set("mobile.skipRaster", !flag("mobile.skipRaster"));
  note("Faster. Turn it off if effects or menus go missing.");
}

void lightPage() {
  float exposure = number("rtx.tonemap.exposureBias"), sky = number("rtx.skyBrightness"), glow = number("rtx.emissiveIntensity"), colors = number("rtx.vertexColorStrength");
  if (slider("Exposure", format("%+.1f", double(exposure)), -4, 4, 0.1f, exposure)) set("rtx.tonemap.exposureBias", std::fabs(exposure) < 0.05f ? 0.0f : exposure);
  static const char* const names[3] = { "No sun", "Auto", "Always" }; const int mode = int(number("rtx.fallbackLightMode"));
  gap(4); if (int k = segments("sun", names, 3, mode); k >= 0) set("rtx.fallbackLightMode", k); gap(4);
  float dir[3], radiance[3];
  if (mode && vector3("rtx.fallbackLightDirection", dir) && vector3("rtx.fallbackLightRadiance", radiance)) {
    const int up = flag("rtx.zUp") ? 2 : 1, side = 3 - up; const float len = std::max(1e-6f, std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2])), deg = 57.2957795f;
    float height = std::asin(std::clamp(-dir[up] / len, -1.0f, 1.0f)) * deg, turn = std::atan2(-dir[side], -dir[0]) * deg; if (turn < 0) turn += 360;
    bool moved = slider("Sun height", format("%.0f\xC2\xB0", double(height)), 5, 89, 1, height); moved |= slider("Sun direction", format("%.0f\xC2\xB0", double(turn)), 0, 359, 1, turn);
    if (moved) { dir[up] = -std::sin(height / deg); dir[0] = -std::cos(height / deg) * std::cos(turn / deg); dir[side] = -std::cos(height / deg) * std::sin(turn / deg); set("rtx.fallbackLightDirection", dir); }
    float power = std::max({ radiance[0], radiance[1], radiance[2] }), before = power;
    if (slider("Sun strength", format("%.1f", double(power)), 0.1f, 10, 0.1f, power)) { for (float& c : radiance) c = before > 0 ? c * power / before : power; set("rtx.fallbackLightRadiance", radiance); }
  }
  if (slider("Sky brightness", format("%.1f", double(sky)), 0, 5, 0.1f, sky)) set("rtx.skyBrightness", sky);
  if (slider("Glow strength", format("%.1f", double(glow)), 0, 10, 0.1f, glow)) set("rtx.emissiveIntensity", glow);
  if (slider("Vertex colors", format("%.0f%%", double(colors * 100)), 0, 1, 0.05f, colors)) set("rtx.vertexColorStrength", colors);
  if (toggle("Up is the Z axis", flag("rtx.zUp"))) set("rtx.zUp", !flag("rtx.zUp"));
  note("Turn this on if the light comes from the side.");
}

void texturePage() {
  static const char* const names[4] = { "World", "UI", "Sky", "Ignore" }; auto list = g_host->textures();
  if (list.empty()) { note("No textures yet. They appear here once the game draws a 3D scene."); return; }
  auto picked = std::find_if(list.begin(), list.end(), [](const TextureItem& t) { return t.hash == g_picked; });
  if (picked == list.end()) { g_picked = 0; note("Tap a texture, then say what it is."); }
  else { note(format("%016llX  %u\xC3\x97%u", static_cast<unsigned long long>(picked->hash), picked->width, picked->height)); gap(4); if (int k = segments("tag", names, 4, picked->tag); k >= 0) g_host->tag(picked->hash, Tag(k)); }
  gap(8);
  const float width = rowWidth(), space = dp(8); const int columns = std::max(2, int((width + space) / (dp(88) + space))); const float cell = std::floor((width - space * float(columns - 1)) / float(columns)); int n = 0; auto* d = ImGui::GetWindowDrawList();
  for (const TextureItem& t : list) {
    if (n++ % columns) ImGui::SameLine(0, space);
    ImGui::PushID(int(t.hash)); ImGui::PushID(int(t.hash >> 32)); Item i = item("t", cell, cell); ImGui::PopID(); ImGui::PopID();
    d->AddRectFilled(i.a, i.b, kRow, dp(6)); d->AddImage(ImTextureID(t.glTexture), i.a + ImVec2(dp(3), dp(3)), i.b - ImVec2(dp(3), dp(3)), { 0, 1 }, { 1, 0 });
    if (t.tag != kWorld) { ImVec2 s = measure(names[t.tag]), a = { i.a.x + dp(3), i.b.y - s.y - dp(7) }; d->AddRectFilled(a, a + s + ImVec2(dp(10), dp(4)), kAccent, dp(4)); label(a + ImVec2(dp(5), dp(2)), kOnAccent, names[t.tag]); }
    if (t.hash == g_picked) d->AddRect(i.a, i.b, kAccent, dp(6), 0, dp(3));
    if (i.tapped) g_picked = t.hash;
    if (n % columns == 0) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + space);
  }
}

void statsPage() {
  Stats s = g_host->stats(); static float fps = 0; fps = fps > 0 ? fps + (ImGui::GetIO().DeltaTime > 0 ? (1 / ImGui::GetIO().DeltaTime - fps) * 0.05f : 0) : 60;
  auto line = [](const char* name, const std::string& value) { ImVec2 a = ImGui::GetCursorScreenPos(); const float w = rowWidth(); label({ a.x, a.y + dp(6) }, kDim, name); label({ a.x + w - measure(value).x, a.y + dp(6) }, kText, value); ImGui::Dummy({ w, dp(30) }); };
  if (!s.gpu.empty()) note(s.gpu);
  line("Frames per second", format("%.0f", double(fps))); line("Ray tracing time", format("%.1f ms", double(s.gpuMs))); line("Wait for the GPU", format("%.1f ms", double(s.waitMs))); line("Memory", format("%.0f MB", double(s.memoryMb)));
  line("Objects traced", std::to_string(s.traced)); line("Meshes", std::to_string(s.meshes)); line("Textures", std::to_string(s.textures));
  gap(6); if (s.instanced + s.otherCamera + s.noData + s.noMatrix) note("Left out of the last frame"); else note(s.traced ? "Every 3D draw of the last frame was traced." : "Nothing was traced in the last frame.");
  if (s.instanced) line("Instanced draws", std::to_string(s.instanced));
  if (s.otherCamera) line("Drawn with another camera", std::to_string(s.otherCamera));
  if (s.noData) line("Unreadable geometry", std::to_string(s.noData));
  if (s.noMatrix) line("No camera found", std::to_string(s.noMatrix));
  gap(6); if (toggle("Log shader names", flag("mobile.logDraws"))) set("mobile.logDraws", !flag("mobile.logDraws"));
}

void restyle(float scale) {
  g_dp = scale; auto& io = ImGui::GetIO(); io.Fonts->Clear();
  static const ImWchar ranges[] = { 0x20, 0x7E, 0xB0, 0xB0, 0xD7, 0xD7, 0x2013, 0x2013, 0x2026, 0x2026, 0 };
  g_body = io.Fonts->AddFontFromMemoryCompressedTTF(RobotoMedium_compressed_data, RobotoMedium_compressed_size, std::max(8.0f, std::round(15 * scale)), nullptr, ranges);
  g_title = io.Fonts->AddFontFromMemoryCompressedTTF(RobotoMedium_compressed_data, RobotoMedium_compressed_size, std::max(10.0f, std::round(19 * scale)), nullptr, ranges);
  io.Fonts->Build(); io.Fonts->SetTexID(0); ++g_fontVersion;
}

} // namespace

void touch(int action, float x, float y) { std::lock_guard<std::mutex> l(g_lock); if (g_events.size() < 256) g_events.push_back({ action, x, y }); }
Region region() { std::lock_guard<std::mutex> l(g_lock); return g_region; }
void display(const Display& d) { std::lock_guard<std::mutex> l(g_lock); g_display = d; }
unsigned fontAtlas(unsigned char** pixels, int* w, int* h) { ImGui::GetIO().Fonts->GetTexDataAsRGBA32(pixels, w, h); return g_fontVersion; }

ImDrawData* frame(Host& host, int width, int height, float seconds) {
  if (!ImGui::GetCurrentContext()) {
    ImGui::CreateContext(); auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.LogFilename = nullptr; io.MouseDrawCursor = false; io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    auto& s = ImGui::GetStyle(); s.WindowPadding = s.ItemSpacing = s.FramePadding = { 0, 0 }; s.WindowBorderSize = s.ChildBorderSize = 0;
  }
  g_host = &host; auto& io = ImGui::GetIO(); std::vector<Event> events; Display display;
  { std::lock_guard<std::mutex> l(g_lock); events.swap(g_events); display = g_display; }
  const float W = float(width), H = float(height); float scale = display.dp > 0 ? display.dp * H : std::min(W, H) / 360;
  if (std::fabs(scale - g_dp) > 0.01f * g_dp || !g_body) restyle(std::clamp(scale, 0.5f, 8.0f));
  if (!g_loaded) { g_loaded = true; std::string v; if (host.get("mobile.menuButton", v)) { g_right = v.compare(0, 4, "left") != 0; if (size_t c = v.find(','); c != std::string::npos) g_tabY = std::clamp(std::strtof(v.c_str() + c + 1, nullptr), 0.0f, 1.0f); } }

  // The Remix API can open and close the menu too.
  if (int ui = host.uiState(); ui != g_lastUi) { g_open = ui != 0; if (ui == 2) g_page = 2; g_lastUi = ui; }
  const bool shown = flag("mobile.menu");

  const float tabW = dp(24), tabH = dp(64), panelW = std::min(dp(340), W * 0.92f), insetL = display.left * W, insetR = display.right * W, insetT = display.top * H, insetB = display.bottom * H, fullW = std::min(W, panelW + (g_right ? insetR : insetL));
  auto tabTop = [&] { return insetT + g_tabY * std::max(0.0f, H - insetT - insetB - tabH); };
  auto hit = [&] { const float w = dp(44) + (g_right ? insetR : insetL), y = tabTop(); return g_right ? ImVec4(W - w, y - dp(4), W, y + tabH + dp(4)) : ImVec4(0, y - dp(4), w, y + tabH + dp(4)); };
  auto close = [&] { g_open = false; g_held = nullptr; };
  g_touch.scroll = 0; g_touch.time += seconds;
  for (const Event& e : events) {
    const ImVec2 p = { e.x * W, e.y * H }; const float slop = dp(9);
    if (e.action == kDown) {
      g_touch.tab = g_touch.panel = g_touch.tabMoved = false; g_touch.axis = 0; g_touch.start = g_touch.pos = p; g_touch.velocity = 0; g_touch.time = 0; const ImVec4 r = hit();
      if (g_open) { g_touch.panel = g_right ? p.x >= W - fullW : p.x <= fullW; if (g_touch.panel) { io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen); io.AddMousePosEvent(p.x, p.y); io.AddMouseButtonEvent(0, true); } }
      else if (shown && p.x >= r.x && p.x <= r.z && p.y >= r.y && p.y <= r.w) g_touch.tab = true;
      continue;
    }
    const ImVec2 total = p - g_touch.start; const float dy = p.y - g_touch.pos.y;
    if (g_touch.tab) {
      if (std::fabs(total.x) + std::fabs(total.y) > slop) g_touch.tabMoved = true;
      if (g_touch.tabMoved && e.action != kCancel) { g_right = p.x > W / 2; g_tabY = std::clamp((p.y - insetT - tabH / 2) / std::max(1.0f, H - insetT - insetB - tabH), 0.0f, 1.0f); }
      if (e.action == kUp && !g_touch.tabMoved) g_open = true;
      if (e.action != kMove && g_touch.tabMoved) host.set("mobile.menuButton", format("%s, %.2f", g_right ? "right" : "left", double(g_tabY)));
    } else if (g_touch.panel) {
      if (!g_touch.axis && std::max(std::fabs(total.x), std::fabs(total.y)) > slop) g_touch.axis = std::fabs(total.x) > std::fabs(total.y) ? 1 : 2;
      if (g_touch.axis == 2 && e.action == kMove) { g_touch.scroll -= dy; const float dt = std::max(g_touch.time, 0.004f); g_touch.velocity = g_touch.velocity * 0.5f - dy / dt * 0.5f; g_touch.time = 0; }
      if (e.action == kCancel) { g_touch.axis = 2; g_touch.velocity = 0; } else if (e.action == kUp && g_touch.time > 0.08f) g_touch.velocity = 0;
      io.AddMousePosEvent(p.x, p.y); if (e.action != kMove) { io.AddMouseButtonEvent(0, false); }
    }
    g_touch.pos = p; if (e.action != kMove) g_touch.tab = g_touch.panel = false;
  }
  if (!g_touch.panel && g_touch.axis == 2 && std::fabs(g_touch.velocity) > dp(20)) { g_touch.scroll += g_touch.velocity * seconds; g_touch.velocity *= std::exp(-4 * seconds); }

  g_slide = std::clamp(g_slide + (g_open ? 1 : -1) * seconds / 0.18f, 0.0f, 1.0f); const float ease = 1 - (1 - g_slide) * (1 - g_slide);
  io.DisplaySize = { W, H }; io.DeltaTime = std::clamp(seconds, 0.0001f, 0.25f); ImGui::NewFrame(); ImGui::PushFont(g_body);

  if (g_slide > 0) {
    const float x = g_right ? W - fullW * ease : fullW * (ease - 1), pad = dp(16), left = x + (g_right ? 0 : insetL), inner = panelW - pad * 2;
    ImGui::SetNextWindowPos({ x, 0 }); ImGui::SetNextWindowSize({ fullW, H }); ImGui::PushStyleColor(ImGuiCol_WindowBg, kPanel); ImGui::PushStyleColor(ImGuiCol_Text, kText); ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::Begin("Remix", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus);
    auto place = [&](float px, float py) { ImGui::SetCursorScreenPos({ left + px, py }); }; float y = insetT + dp(6);
    const std::string problem = host.problem(); const bool running = problem.empty();
    label({ left + pad, y + (dp(48) - g_title->FontSize) / 2 }, kText, running ? "Ray tracing" : "Remix Plus", g_title);
    if (running) { place(panelW - dp(52) - dp(56) - dp(12), y); if (toggle("##on", flag("rtx.enableRaytracing"), dp(56))) set("rtx.enableRaytracing", !flag("rtx.enableRaytracing")); }
    place(panelW - dp(52), y); { Item i = item("close", dp(48), dp(48)); auto* d = ImGui::GetWindowDrawList(); const ImVec2 c = { (i.a.x + i.b.x) / 2, (i.a.y + i.b.y) / 2 }; const float r = dp(7); if (i.held) d->AddCircleFilled(c, dp(20), kPressed); d->AddLine(c - ImVec2(r, r), c + ImVec2(r, r), kText, dp(2)); d->AddLine({ c.x - r, c.y + r }, { c.x + r, c.y - r }, kText, dp(2)); if (i.tapped) close(); }
    y += dp(52); static const char* const pages[4] = { "Quality", "Light", "Textures", "Stats" };
    if (running) {
      ImGui::SetCursorScreenPos({ left + pad, y }); ImGui::BeginChild("top", { inner, dp(46) }, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
      if (int k = segments("pages", pages, 4, g_page); k >= 0) { g_page = k; g_touch.velocity = 0; }
      ImGui::EndChild(); y += dp(52);
    } else g_page = 3;
    const bool dirty = host.dirty(), foot = running && (dirty || !g_message.empty()); const float footer = foot ? dp(68) : 0; // Undo and Save show up once there is something to save
    const float bodyH = std::max(dp(60), H - insetB - y - footer);
    ImGui::SetCursorScreenPos({ left + pad, y }); ImGui::PushID(g_page); ImGui::BeginChild("body", { inner, bodyH }, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground); ImGui::PopID();
    if (g_touch.scroll != 0) ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + g_touch.scroll, 0.0f, ImGui::GetScrollMaxY()));
    if (!running) note(problem);
    gap(4); if (running) switch (g_page) { case 0: qualityPage(); break; case 1: lightPage(); break; case 2: texturePage(); break; default: statsPage(); break; } gap(10);
    const float maxScroll = ImGui::GetScrollMaxY(), at = ImGui::GetScrollY(); ImGui::EndChild();
    if (maxScroll > 1) { auto* d = ImGui::GetWindowDrawList(); const float h = std::max(dp(24), bodyH * bodyH / (bodyH + maxScroll)), t = y + (bodyH - h) * at / maxScroll, bx = left + panelW - dp(6); d->AddRectFilled({ bx, t }, { bx + dp(3), t + h }, kLine, dp(2)); }
    if (foot) {
      const float fy = H - insetB - footer; ImGui::GetWindowDrawList()->AddLine({ left, fy }, { left + panelW, fy }, kLine); place(pad, fy + dp(10));
      if (button("Undo", std::floor(inner * 0.35f), false, dirty)) { host.undo(); g_message.clear(); }
      ImGui::SameLine(0, dp(10));
      if (button(!g_message.empty() ? g_message.c_str() : "Save", ImGui::GetWindowPos().x + (left - x) + panelW - pad - ImGui::GetCursorScreenPos().x, true, dirty)) { host.save(g_message); g_messageTime = 3; }
    }
    ImGui::End(); ImGui::PopStyleVar(); ImGui::PopStyleColor(2);
  }
  if (g_messageTime > 0 && (g_messageTime -= seconds) <= 0) g_message.clear();

  if (shown && g_slide < 1) { // the tab, sliding out of the way as the panel comes in
    auto* d = ImGui::GetForegroundDrawList(); const float out = tabW * ease * 1.2f, y = tabTop(), x = g_right ? W - insetR - tabW + out : insetL - out; const bool active = g_touch.tab;
    const ImVec2 a = { x, y }, b = { x + tabW, y + tabH }, c = { x + tabW / 2, y + tabH / 2 }; const float s = g_right ? -1.0f : 1.0f, k = dp(5); const ImU32 fill = active ? kAccent : IM_COL32(19, 21, 26, 190), mark = active ? kOnAccent : kAccent;
    d->AddRectFilled(a, b, fill, dp(10), g_right ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersRight); if (!active) d->AddRect(a, b, IM_COL32(255, 255, 255, 70), dp(10), g_right ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersRight, std::max(1.0f, dp(1)));
    const ImVec2 points[3] = { { c.x - s * k * 0.6f, c.y - k * 1.6f }, { c.x + s * k * 0.6f, c.y }, { c.x - s * k * 0.6f, c.y + k * 1.6f } }; d->AddPolyline(points, 3, mark, 0, dp(2.5f));
  }
  ImGui::PopFont(); ImGui::Render();
  if (g_open != (g_lastUi != 0)) { g_lastUi = g_open ? 1 : 0; host.setUiState(g_lastUi); }

  Region r{}; const ImVec4 t = hit();
  if (g_open) r = { true, g_right ? (W - fullW) / W : 0, 0, g_right ? 1 : fullW / W, 1 }; else if (shown) r = { true, t.x / W, std::max(0.0f, t.y / H), t.z / W, std::min(1.0f, t.w / H) };
  { std::lock_guard<std::mutex> l(g_lock); g_region = r; }
  return ImGui::GetDrawData();
}

} // namespace rpm_menu
