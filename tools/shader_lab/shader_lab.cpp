#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <remix/remix_c.h>

#include "lab_core.h"
#include "tree_geometry.h"
#include "tree_textures.h"
#define XXH_INLINE_ALL
#include "../../src/util/xxHash/xxhash.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <cwchar>
#include <iostream>
#include <memory>
#include <sstream>
#include <thread>

namespace {
  using namespace shader_lab;
  using namespace DirectX;
  using Microsoft::WRL::ComPtr;
  namespace fs = std::filesystem;

  constexpr UINT kWidth = 1100;
  constexpr UINT kHeight = 760;
  constexpr UINT kPanelWidth = 430;
  constexpr int kCamera = 101, kMaterial = 102, kRelocate = 103, kTranspose = 104;
  constexpr int kPause = 105, kStep = 106, kPath = 107, kDeform = 108, kSnow = 109;
  constexpr int kOrigin = 110, kRt = 111, kCapture = 112, kReload = 113, kReset = 114;
  constexpr int kSave = 115, kLoad = 116, kShot = 117, kStatus = 118, kResults = 119;
  constexpr int kMarkPass = 120, kMarkFail = 121, kMarkUnknown = 122;
  constexpr int kDetailed = 123, kNeedleCards = 124;
  constexpr int kNight = 125, kVertexLighting = 126, kEmission = 127, kEmissionShader = 128, kEmissionScale = 129;
  constexpr int kTwinkle = 130;
  const wchar_t* const kCameraNames[] = {
    L"Separate model / view / projection", L"Model + view-projection",
    L"Model-view + projection", L"Per-object MVP (ambiguity test)"
  };
  const wchar_t* const kMaterialNames[] = {
    L"0: Texture only", L"1: Texture x tint", L"2: Texture x vertex color",
    L"3: Animated UV math", L"4: Two-texture procedural blend",
    L"5: Tangent-space normal map", L"6: Animated clipping / opacity", L"7: Lit ornament / gloss math"
  };

  void require(bool condition, const std::string& message) {
    if (!condition) { throw std::runtime_error(message); }
  }

  void check(HRESULT hr, const char* operation) {
    if (FAILED(hr)) {
      std::ostringstream text;
      text << operation << " failed (0x" << std::hex << uint32_t(hr) << ')';
      throw std::runtime_error(text.str());
    }
  }

  std::wstring widen(const std::string& text) {
    if (text.empty()) { return {}; }
    int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring result(size, L' ');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), result.data(), size);
    return result;
  }

  fs::path executableDirectory() {
    std::wstring path(32768, L'\0');
    DWORD count = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    require(count && count < path.size(), "Could not locate executable");
    path.resize(count);
    return fs::path(path).parent_path();
  }

  fs::path newSessionDirectory() {
    FILETIME now {};
    GetSystemTimeAsFileTime(&now);
    uint64_t stamp = (uint64_t(now.dwHighDateTime) << 32) | now.dwLowDateTime;
    return executableDirectory() / "sessions" / (std::to_wstring(stamp) + L"-" + std::to_wstring(GetCurrentProcessId()));
  }

  struct Options {
    fs::path runtime = executableDirectory().parent_path();
    fs::path shaders = executableDirectory() / "shaders";
    fs::path output = newSessionDirectory();
    fs::path loadState;
    bool system = false;
    bool selfTest = false;
    bool smoke = false;
    bool hidden = false;
    bool captureOff = false;
    bool raster = false;
    bool verifyVariants = false;
    bool simple = false;
    bool needleCards = false;
    bool daylight = false, noEmission = false, noVertexLighting = false;
    int frames = 0;
    int screenshotFrame = -1;
  };

  Options parseOptions(int argc, wchar_t** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
      std::wstring arg = argv[i];
      auto value = [&]() -> std::wstring {
        require(i + 1 < argc, "Missing argument value");
        return argv[++i];
      };
      if (arg == L"--runtime") { options.runtime = fs::absolute(value()); }
      else if (arg == L"--shaders") { options.shaders = fs::absolute(value()); }
      else if (arg == L"--output") { options.output = fs::absolute(value()); }
      else if (arg == L"--load-state") { options.loadState = fs::absolute(value()); }
      else if (arg == L"--frames") {
        std::wstring number = value();
        size_t end = 0;
        options.frames = std::stoi(number, &end);
        require(end == number.size() && options.frames > 0, "--frames must be positive");
      }
      else if (arg == L"--screenshot-frame") {
        std::wstring number = value();
        size_t end = 0;
        options.screenshotFrame = std::stoi(number, &end);
        require(end == number.size() && options.screenshotFrame >= 0, "--screenshot-frame must be nonnegative");
      }
      else if (arg == L"--system-d3d9") { options.system = true; }
      else if (arg == L"--self-test") { options.selfTest = true; }
      else if (arg == L"--smoke") { options.smoke = true; }
      else if (arg == L"--hidden") { options.hidden = true; }
      else if (arg == L"--capture-off") { options.captureOff = true; }
      else if (arg == L"--raster") { options.raster = true; }
      else if (arg == L"--verify-variants") { options.verifyVariants = true; }
      else if (arg == L"--simple-tree") { options.simple = true; }
      else if (arg == L"--needle-cards") { options.needleCards = true; }
      else if (arg == L"--daylight") { options.daylight = true; }
      else if (arg == L"--no-emission") { options.noEmission = true; }
      else if (arg == L"--no-vertex-lights") { options.noVertexLighting = true; }
      else if (arg == L"--help") {
        std::cout << "Shader Lab: --runtime DIR | --system-d3d9; --shaders DIR; --output DIR;\n"
          "  --load-state FILE; --self-test (CPU/compiler only); --smoke --hidden --frames N;\n"
          "  --capture-off (legacy capture control); --raster (initial RT off);\n"
          "  --verify-variants (system D3D9 only; compares 16 layouts with/without vertex lights);\n"
          "  --simple-tree (original diagnostic scene); --needle-cards (alpha foliage);\n"
          "  --screenshot-frame N (save presented backbuffer at zero-based frame N);\n"
          "  --daylight; --no-emission; --no-vertex-lights (source shader lighting off).\n";
        std::exit(0);
      } else { throw std::runtime_error("Unknown argument"); }
    }
    if (options.smoke && !options.frames) { options.frames = 240; }
    if (options.verifyVariants) {
      require(options.system && !options.smoke, "--verify-variants requires --system-d3d9 without --smoke");
      options.frames = kVertexShaderCount;
    }
    require(!options.frames || options.screenshotFrame < options.frames, "Screenshot frame must be below --frames");
    return options;
  }

  std::string readText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "Could not read shader source: " + path.string());
    return std::string(std::istreambuf_iterator<char>(in), {});
  }

  struct Bytecode {
    std::vector<DWORD> words;
    uint64_t hash = 0;
    uint64_t runtimeHash = 0;
    size_t originalSize = 0;
  };

  Bytecode compile(const std::string& source, const char* label, const D3D_SHADER_MACRO* macros, const char* target) {
    ComPtr<ID3DBlob> code, errors;
    HRESULT result = D3DCompile(source.data(), source.size(), label, macros, nullptr, "main", target,
      D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(result)) {
      std::string details = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize())
        : "Compiler returned no diagnostic";
      throw std::runtime_error(std::string(label) + ": " + details);
    }
    require(code->GetBufferSize() % sizeof(DWORD) == 0, "Unaligned compiled shader");
    auto begin = static_cast<const DWORD*>(code->GetBufferPointer());
    std::vector<DWORD> original(begin, begin + code->GetBufferSize() / sizeof(DWORD));
    Bytecode output;
    output.words = stripComments(original);
    require(stripComments(output.words) == output.words, "Shader stripping is not idempotent");
    output.originalSize = code->GetBufferSize();
    output.hash = hashBytes(output.words.data(), output.words.size() * sizeof(DWORD));
    output.runtimeHash = XXH3_64bits(output.words.data(), output.words.size() * sizeof(DWORD));
    return output;
  }

  struct CompiledShaders {
    std::array<Bytecode, kVertexShaderCount> vertex;
    std::array<Bytecode, kShaderCount> pixel;
  };

  CompiledShaders compileAll(const fs::path& directory, bool injectError = false) {
    std::string vertex = readText(directory / "scene_vs.hlsl");
    std::string pixel = readText(directory / "scene_ps.hlsl");
    if (injectError) { pixel += "\n#error intentional shader reload failure\n"; }
    CompiledShaders result;
    for (int variant = 0; variant < kVertexShaderCount; ++variant) {
      std::string mode = std::to_string(variant % 4);
      const char* base = variant & 4 ? "48" : "0";
      const char* transpose = variant & 8 ? "1" : "0";
      D3D_SHADER_MACRO macros[] { { "CAMERA_MODE", mode.c_str() }, { "MATRIX_BASE", base },
        { "TRANSPOSED", transpose }, { "VERTEX_LIGHTS", variant & 16 ? "1" : "0" }, { nullptr, nullptr } };
      result.vertex[variant] = compile(vertex, "scene_vs.hlsl", macros, "vs_3_0");
    }
    for (int effect = 0; effect < kShaderCount; ++effect) {
      std::string number = std::to_string(effect);
      D3D_SHADER_MACRO macros[] { { "EFFECT_CASE", number.c_str() }, { nullptr, nullptr } };
      result.pixel[effect] = compile(pixel, "scene_ps.hlsl", macros, "ps_3_0");
    }
    return result;
  }

  void writeShaderManifest(const CompiledShaders& shaders, std::ostream& out, unsigned generation) {
    for (int i = 0; i < kVertexShaderCount + kShaderCount; ++i) {
      const Bytecode& code = i < kVertexShaderCount ? shaders.vertex[i] : shaders.pixel[i - kVertexShaderCount];
      out << "shader generation=" << generation << " stage=" << (i < kVertexShaderCount ? "vs" : "ps")
          << " variant=" << (i < kVertexShaderCount ? i : i - kVertexShaderCount) << " hash=" << std::hex << code.hash
          << " runtimeHash=0x" << code.runtimeHash
          << std::dec << " originalBytes=" << code.originalSize << " executableBytes=" << code.words.size() * 4
          << " metadata=none\n";
    }
  }

  void selfTest(const Options& options) {
    fs::create_directories(options.output);
    auto shaders = compileAll(options.shaders);
    std::ofstream log(options.output / "self_test.log");
    writeShaderManifest(shaders, log, 1);
    require(shaders.vertex[0].originalSize > shaders.vertex[0].words.size() * 4,
      "Expected compiler metadata to exercise stripping");
    // DEF payloads can contain opcode-looking float bits. They must not be parsed as instructions.
    std::vector<DWORD> tokenTest { 0xfffe0300, 0x0002fffe, 0x42415443, 0x0000ffff,
      0x05000051, 0xa00f0000, 0x0000fffe, 0x0000ffff, 0x3f800000, 0, 0x0000ffff };
    auto stripped = stripComments(tokenTest);
    require(stripped.size() == 8 && stripped[3] == 0x0000fffe && stripped[4] == 0x0000ffff,
      "Stripping changed executable DEF literals");
    for (const auto& bad : std::vector<std::vector<DWORD>> {
        { 0xfffe0300, 0x0003fffe, 0 }, { 0xfffe0300, 0x05000051, 0 }, { 0xfffe0300, 0 } }) {
      bool rejected = false;
      try { stripComments(bad); } catch (const std::exception&) { rejected = true; }
      require(rejected, "Malformed bytecode was accepted");
    }
    State s;
    s.time = 2.25;
    s.cameraTime = 3;
    s.relocated = s.transposed = s.paused = true;
    s.cameraMode = 3;
    s.night = false;
    s.emissionShader = 3;
    s.emissionScale = 7.25f;
    s.save(options.output / "roundtrip.state");
    State restored = State::load(options.output / "roundtrip.state");
    require(restored.variant() == s.variant() && restored.time == s.time && restored.paused,
      "State roundtrip failed");
    require(restored.detailed == s.detailed && restored.needleCards == s.needleCards, "Tree selection was not restored");
    require(restored.night == s.night && restored.vertexLighting == s.vertexLighting && restored.shaderEmission == s.shaderEmission
      && restored.emissionShader == s.emissionShader && restored.emissionScale == s.emissionScale
      && restored.twinkle == s.twinkle, "Lighting reproduction was not restored");
    {
      std::ofstream legacy(options.output / "legacy.state");
      legacy << "shader_lab_state 1\n0 1 0 0 1 0 1 1 0 1 1\n2.25 3 0.35 0.2 11 0 2.3 0\n";
    }
    State legacy = State::load(options.output / "legacy.state");
    require(!legacy.detailed && legacy.material == 1 && legacy.time == 2.25 && !legacy.night && !legacy.vertexLighting && !legacy.shaderEmission,
      "Legacy reproduction compatibility failed");
    {
      std::ofstream legacyTree(options.output / "legacy_tree.state");
      legacyTree << "shader_lab_state 2\n0 1 0 0 1 0 1 1 0 1 1\n2.25 3 0.35 0.2 11 0 2.3 0\n1 1\n";
    }
    State legacyTree = State::load(options.output / "legacy_tree.state");
    require(legacyTree.detailed && legacyTree.needleCards && !legacyTree.night && !legacyTree.vertexLighting && !legacyTree.shaderEmission,
      "Version 2 reproduction lighting changed");
    {
      std::ofstream warm(options.output / "warm.state");
      warm << "shader_lab_state 3\n0 7 0 0 1 0 1 0 0 1 1\n2.25 0 0.35 0.2 9 0 2.3 0\n1 0\n1 1 1 11 25\n";
    }
    require(!State::load(options.output / "warm.state").twinkle, "Version 3 warm lights changed to animated colors");
    DetailedTree tree = TreeBuilder().build();
    require(tree.needles.vertices.size() > 65535 && tree.needleCount > 50000, "Detailed tree lacks dense 32-bit geometry");
    for (const TreeGeometry* part : { &tree.trunk,&tree.branches,&tree.needles,&tree.cards,&tree.cable,&tree.star }) {
      require(!part->vertices.empty() && part->indices.size() % 3 == 0, "Empty or malformed tree part");
      for (uint32_t index : part->indices) { require(index < part->vertices.size(), "Tree index exceeds vertex buffer"); }
      for (const auto& vertex : part->vertices) {
        require(std::isfinite(vertex.position.x) && std::isfinite(vertex.position.y) && std::isfinite(vertex.position.z)
          && std::isfinite(vertex.normal.x) && std::isfinite(vertex.normal.y) && std::isfinite(vertex.normal.z), "Nonfinite tree vertex");
      }
      for (size_t i = 0; i < part->indices.size(); i += 3) {
        const auto& a = part->vertices[part->indices[i]];
        const auto& b = part->vertices[part->indices[i + 1]];
        const auto& c = part->vertices[part->indices[i + 2]];
        XMVECTOR geometric = XMVector3Cross(XMLoadFloat3(&b.position) - XMLoadFloat3(&a.position),
          XMLoadFloat3(&c.position) - XMLoadFloat3(&a.position));
        XMVECTOR normal = XMLoadFloat3(&a.normal) + XMLoadFloat3(&b.normal) + XMLoadFloat3(&c.normal);
        require(XMVectorGetX(XMVector3Dot(geometric, normal)) > 0, "Detailed mesh winding disagrees with outward normals");
      }
    }
    log << "detailed tree needles=" << tree.needleCount << " needleTriangles=" << tree.needles.indices.size() / 3 << '\n';
    int opaqueTexels = 0, emptyTexels = 0;
    for (int y = 0; y < 512; y += 4) {
      for (int x = 0; x < 512; x += 4) {
        DWORD pixel = detailedTexturePixel(6, x, y, 512);
        opaqueTexels += (pixel >> 24) > 102;
        emptyTexels += (pixel >> 24) == 0;
      }
    }
    require(opaqueTexels > 300 && emptyTexels > 3000, "Needle texture has no meaningful cutout coverage");
    restored.step();
    require(std::abs(restored.time - s.time - kTick) < 1e-12, "Frame stepping drifted");
    XMMATRIX world = XMMatrixScaling(0.7f, 0.7f, 0.7f) * XMMatrixRotationY(0.4f) * XMMatrixTranslation(2, 1, -3);
    XMMATRIX camera = view(s), proj = projection(1.6f);
    XMVECTOR p = XMVectorSet(0.7f, 1.2f, -0.3f, 1);
    XMVECTOR expected = XMVector4Transform(p, world * camera * proj);
    for (int mode = 0; mode < 4; ++mode) {
      auto matrices = positionMatrices(mode, world, camera, proj);
      XMVECTOR actual = p;
      for (const auto& matrix : matrices) { actual = XMVector4Transform(actual, matrix); }
      require(XMVector4NearEqual(actual, expected, XMVectorReplicate(0.0001f)), "Camera layouts disagree");
      XMVECTOR transposed = p;
      for (const auto& matrix : matrices) {
        XMMATRIX stored = XMMatrixTranspose(matrix);
        XMFLOAT4 values;
        XMStoreFloat4(&values, transposed);
        // Matrix-vector HLSL multiplication dots each stored row against the input vector.
        XMVECTOR input = XMVectorSet(values.x, values.y, values.z, values.w);
        transposed = XMVectorSet(XMVectorGetX(XMVector4Dot(stored.r[0], input)), XMVectorGetX(XMVector4Dot(stored.r[1], input)),
          XMVectorGetX(XMVector4Dot(stored.r[2], input)), XMVectorGetX(XMVector4Dot(stored.r[3], input)));
      }
      require(XMVector4NearEqual(transposed, expected, XMVectorReplicate(0.0001f)), "Transposed layout disagrees");
    }
    bool rejected = false;
    try { compileAll(options.shaders, true); } catch (const std::exception&) { rejected = true; }
    require(rejected, "Intentional shader compile error was accepted");
    log << "PASS: " << kVertexShaderCount << " vertex variants, " << kShaderCount << " pixel cases, metadata removal, DEF preservation, malformed tokens, "
      "state roundtrip, tree mesh validation, stepping, camera equivalence, compile-error handling. No GPU/device used.\n";
    std::cout << "PASS: shader lab CPU/compiler checks. " << options.output.string() << '\n';
  }

  struct Mesh {
    ComPtr<IDirect3DVertexBuffer9> vertices;
    ComPtr<IDirect3DIndexBuffer9> indices;
    UINT vertexCount = 0;
    UINT primitiveCount = 0;
  };

  struct Object {
    int mesh = 0;
    int texture = 0;
    int effect = 1;
    XMFLOAT3 position { 0, 0, 0 };
    float scale = 1;
    float rotation = 0;
    XMFLOAT4 tint { 1, 1, 1, 1 };
    bool deform = false;
    bool ornament = false;
    bool particle = false;
    float sway = 1;
    bool treeAttachment = false;
  };

  struct ShaderSet {
    std::array<ComPtr<IDirect3DVertexShader9>, kVertexShaderCount> vertex;
    std::array<ComPtr<IDirect3DPixelShader9>, kShaderCount> pixel;
    CompiledShaders bytecode;
  };

  class Lab {
  public:
    explicit Lab(Options options) : m_options(std::move(options)) { }
    int run();

  private:
    Options m_options;
    State m_state;
    HWND m_window = nullptr;
    HWND m_panel = nullptr;
    HWND m_status = nullptr;
    HMODULE m_runtime = nullptr;
    ComPtr<IDirect3D9> m_d3d;
    ComPtr<IDirect3DDevice9> m_device;
    ComPtr<IDirect3DVertexDeclaration9> m_declaration;
    D3DPRESENT_PARAMETERS m_present {};
    remixapi_Interface m_remix {};
    std::array<Mesh, 12> m_meshes;
    std::array<ComPtr<IDirect3DTexture9>, 11> m_textures;
    std::vector<Object> m_objects;
    std::vector<Object> m_detailedObjects;
    std::array<XMFLOAT3,4> m_vertexLightPositions = {};
    std::array<float,4> m_vertexLightPhases = {};
    std::array<XMFLOAT4,4> m_vertexLightColors { XMFLOAT4 { 1,.65f,.26f,1 },XMFLOAT4 { 1,.65f,.26f,1 },
      XMFLOAT4 { 1,.65f,.26f,1 },XMFLOAT4 { 1,.65f,.26f,1 } };
    ShaderSet m_shaders;
    std::ofstream m_log;
    std::ofstream m_truth;
    unsigned m_generation = 0;
    uint64_t m_frame = 0;
    unsigned m_shot = 0;
    bool m_running = true;
    bool m_dragging = false;
    bool m_pendingScreenshot = false;
    std::vector<DWORD> m_referencePixels;
    POINT m_mouse {};
    std::string m_message = "Ready. Capture results are unclassified; appearance alone is not proof of world space.";
    double m_accumulator = 0;

    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT handleWindow(HWND window, UINT message, WPARAM wp, LPARAM lp);
    void createWindows();
    void createDevice();
    void createScene();
    void createDetailedTree();
    void reloadShaders(bool injectError = false);
    void draw();
    void command(int id, int notification);
    void updatePanel();
    void configure(const char* name, bool value);
    void configure(const char* name, const char* value);
    void applyLightingTools();
    XMFLOAT3 attachmentPosition(XMFLOAT3 position) const;
    void logState(const char* reason);
    void saveState();
    void loadState();
    void screenshot(const std::string& label);
    void smokeEvents();
    Mesh mesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices);
    void uploadMatrix(UINT reg, FXMMATRIX matrix);
  };

  LRESULT CALLBACK Lab::windowProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    auto* lab = reinterpret_cast<Lab*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
      lab = static_cast<Lab*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(lab));
    }
    try {
      return lab ? lab->handleWindow(window, message, wp, lp) : DefWindowProcW(window, message, wp, lp);
    } catch (const std::exception& error) {
      if (lab) {
        lab->m_message = error.what();
        lab->m_log << "ERROR " << lab->m_message << '\n';
        lab->updatePanel();
      }
      return 0;
    }
  }

  LRESULT Lab::handleWindow(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    switch (message) {
      case WM_CLOSE: m_running = false; return 0;
      case WM_COMMAND:
        try { command(LOWORD(wp), HIWORD(wp)); }
        catch (const std::exception& error) { m_message = error.what(); m_log << "ERROR " << m_message << '\n'; updatePanel(); }
        return 0;
      case WM_LBUTTONDOWN:
        if (window == m_window) { m_dragging = true; m_mouse = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }; SetCapture(window); }
        return 0;
      case WM_LBUTTONUP: m_dragging = false; ReleaseCapture(); return 0;
      case WM_CAPTURECHANGED: m_dragging = false; return 0;
      case WM_MOUSEMOVE:
        if (m_dragging) {
          int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
          m_state.yaw += (x - m_mouse.x) * 0.006f;
          m_state.pitch = std::clamp(m_state.pitch + (y - m_mouse.y) * 0.006f, -1.35f, 1.35f);
          m_mouse = { x, y };
          m_state.cameraPath = false;
          updatePanel();
        }
        return 0;
      case WM_MOUSEWHEEL:
        m_state.distance = std::clamp(m_state.distance - GET_WHEEL_DELTA_WPARAM(wp) / 240.f, 2.f, 80.f);
        return 0;
      case WM_KEYDOWN:
        if (wp == VK_ESCAPE) { m_running = false; }
        else if (wp == VK_F5) { command(kReload, 0); }
        else if (wp == VK_SPACE) { command(kPause, 0); }
        else if (wp == VK_RIGHT) { command(kStep, 0); }
        else if (wp == 'R') { command(kRt, 0); }
        else if (wp == 'W') { m_state.targetZ += 0.2f; }
        else if (wp == 'S') { m_state.targetZ -= 0.2f; }
        else if (wp == 'A') { m_state.targetX -= 0.2f; }
        else if (wp == 'D') { m_state.targetX += 0.2f; }
        else if (wp == 'Q') { m_state.targetY -= 0.2f; }
        else if (wp == 'E') { m_state.targetY += 0.2f; }
        return 0;
      default: return DefWindowProcW(window, message, wp, lp);
    }
  }

  void Lab::createWindows() {
    WNDCLASSW type {};
    type.lpfnWndProc = windowProc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"RemixShaderLab";
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    require(RegisterClassW(&type) != 0, "Could not register lab window");
    RECT rect { 0, 0, LONG(kWidth), LONG(kHeight) };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&rect, style, FALSE);
    m_window = CreateWindowW(type.lpszClassName, L"Christmas Tree - D3D9 Shader Lab", style,
      30, 30, rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, type.hInstance, this);
    int panelX = std::max(0, std::min(1145, GetSystemMetrics(SM_CXSCREEN) - int(kPanelWidth)));
    m_panel = CreateWindowW(type.lpszClassName, L"Shader Lab Controls", style,
      panelX, 10, kPanelWidth, 1010, nullptr, nullptr, type.hInstance, this);
    require(m_window && m_panel, "Could not create lab windows");
    auto control = [&](const wchar_t* cls, const wchar_t* title, DWORD flags, int x, int y, int w, int h, int id) {
      HWND child = CreateWindowW(cls, title, WS_CHILD | WS_VISIBLE | flags, x, y, w, h, m_panel,
        reinterpret_cast<HMENU>(INT_PTR(id)), type.hInstance, nullptr);
      require(child != nullptr, "Could not create lab control");
      SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
      return child;
    };
    control(L"STATIC", L"No camera names, register hints, or fixed-function transforms.", 0, 12, 12, 395, 35, 0);
    HWND camera = control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 12, 50, 390, 200, kCamera);
    for (auto name : kCameraNames) { SendMessageW(camera, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name)); }
    HWND material = control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 12, 85, 390, 230, kMaterial);
    for (auto name : kMaterialNames) { SendMessageW(material, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name)); }
    const std::pair<int, const wchar_t*> checks[] {
      { kDetailed, L"Detailed fir tree (procedural high-detail model)" },
      { kNeedleCards, L"Needle cards instead of 3D needles (alpha test)" },
      { kNight, L"Night (no fallback sun)" },
      { kVertexLighting, L"Original vertex-shader point lighting" },
      { kEmission, L"Convert selected pixel shader to emission" },
      { kRelocate, L"Relocate matrix registers (c0 -> c48)" },
      { kTranspose, L"Transpose matrix storage and multiplication" },
      { kPath, L"Repeatable moving camera" }, { kDeform, L"Vertex-shader branch sway" },
      { kSnow, L"Snow particles (alpha/discard test)" }, { kOrigin, L"World origin at x = 100,000" }
    };
    int y = 120;
    for (const auto& entry : checks) {
      control(L"BUTTON", entry.second, BS_AUTOCHECKBOX | WS_TABSTOP, 12, y, entry.first == kNight ? 205 : 390, 25, entry.first);
      if (entry.first == kNight) {
        control(L"BUTTON", L"Bulb twinkle", BS_AUTOCHECKBOX | WS_TABSTOP, 228, y, 174, 25, kTwinkle);
      }
      y += 28;
    }
    HWND emission = control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 12, 430, 260, 220, kEmissionShader);
    for (int shader = 0; shader < kShaderCount; ++shader) {
      std::wstring label = std::to_wstring(shader) + (shader == 11 ? L": Animated bulb output" : L": Pixel shader case");
      SendMessageW(emission, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    control(L"STATIC", L"Scale", 0, 281, 434, 44, 24, 0);
    control(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 330, 430, 72, 24, kEmissionScale);
    control(L"BUTTON", L"Pause effects [Space]", WS_TABSTOP, 12, 465, 190, 30, kPause);
    control(L"BUTTON", L"Step 1/60 sec [Right]", WS_TABSTOP, 212, 465, 190, 30, kStep);
    control(L"BUTTON", L"Reload shaders [F5]", WS_TABSTOP, 12, 505, 190, 30, kReload);
    control(L"BUTTON", L"Reset scene", WS_TABSTOP, 212, 505, 190, 30, kReset);
    control(L"BUTTON", L"", WS_TABSTOP, 12, 545, 190, 30, kRt);
    control(L"BUTTON", L"", WS_TABSTOP, 212, 545, 190, 30, kCapture);
    control(L"BUTTON", L"Save reproduction", WS_TABSTOP, 12, 585, 190, 30, kSave);
    control(L"BUTTON", L"Load reproduction", WS_TABSTOP, 212, 585, 190, 30, kLoad);
    control(L"BUTTON", L"Save scene BMP", WS_TABSTOP, 12, 625, 390, 30, kShot);
    control(L"STATIC", L"Record your inspection (not an automatic verdict):", 0, 12, 670, 390, 22, 0);
    control(L"BUTTON", L"Supported", WS_TABSTOP, 12, 695, 122, 28, kMarkPass);
    control(L"BUTTON", L"Failed", WS_TABSTOP, 146, 695, 122, 28, kMarkFail);
    control(L"BUTTON", L"Inconclusive", WS_TABSTOP, 280, 695, 122, 28, kMarkUnknown);
    control(L"STATIC", L"Drag: orbit | Wheel: zoom | WASD/QE: move target\nEffect pause leaves the camera usable.\nMVP-only may lack enough evidence to recover a world.\nMaterial lighting differs between raster and Remix.",
      0, 12, 735, 390, 70, 0);
    m_status = control(L"EDIT", L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_BORDER, 12, 810, 390, 150, kStatus);
    updatePanel();
    if (!m_options.hidden) { ShowWindow(m_window, SW_SHOW); ShowWindow(m_panel, SW_SHOW); }
  }

  void Lab::configure(const char* name, bool value) {
    configure(name,value ? "True" : "False");
  }

  void Lab::configure(const char* name, const char* value) {
    if (!m_options.system) {
      require(m_remix.SetConfigVariable && m_remix.SetConfigVariable(name, value) == REMIXAPI_ERROR_CODE_SUCCESS,
        std::string("Could not set ") + name);
    }
  }

  void Lab::applyLightingTools() {
    configure("rtx.fallbackLightMode",m_state.night ? "0" : "2");
    configure("rtx.autoExposure.enabled",false);
    configure("rtx.shaderEmission.enable",m_state.shaderEmission);
    std::ostringstream selected;
    selected << std::hex << m_shaders.bytecode.pixel[m_state.emissionShader].runtimeHash;
    configure("rtx.shaderEmission.shaders",selected.str().c_str());
    configure("rtx.shaderEmission.intensityScale",std::to_string(m_state.emissionScale).c_str());
  }

  XMFLOAT3 Lab::attachmentPosition(XMFLOAT3 position) const {
    if (m_state.deformation) {
      float y = position.y - 0.025f;
      float bend = std::sin(float(m_state.time) * 1.7f + y * 2.5f) * 0.08f * y * y * 0.035f;
      position.x += bend * std::cos(0.17f);
      position.z -= bend * std::sin(0.17f);
    }
    return position;
  }

  void Lab::createDevice() {
    fs::path dll;
    if (m_options.system) {
      wchar_t directory[MAX_PATH] {};
      require(GetSystemDirectoryW(directory, MAX_PATH) != 0, "Could not locate system directory");
      dll = fs::path(directory) / "d3d9.dll";
    } else {
      // The profile lives in a new session directory. No previous discovered bindings are reused.
      fs::path config = m_options.output / "rtx.conf";
      std::ofstream out(config, std::ios::trunc);
      out << "rtx.worldSpaceCapture.enable = " << (m_state.capture ? "True" : "False") << '\n'
          << "rtx.worldSpaceCapture.autoDetect = True\n"
          << "rtx.worldSpaceCapture.logChangingConstants = True\n"
          << "rtx.worldSpaceCapture.recoverLitMaterials = True\n"
          << "rtx.shaderLights.vertexShaderLights = True\n"
          << "rtx.autoExposure.enabled = False\n"
          << "rtx.fallbackLightMode = " << (m_state.night ? 0 : 2) << '\n'
          << "rtx.enableRaytracing = " << (m_state.raytracing ? "True" : "False") << '\n';
      require(bool(out), "Could not create isolated profile");
      out.close();
      require(SetEnvironmentVariableW(L"DXVK_RTX_CONFIG_FILE", config.c_str()), "Could not select isolated profile");
      fs::path dxvkConfig = m_options.output / "dxvk.conf";
      std::ofstream(dxvkConfig).close();
      SetEnvironmentVariableW(L"DXVK_CONFIG_FILE", dxvkConfig.c_str());
      fs::path logs = m_options.output / "rtx-remix" / "logs";
      fs::path captures = m_options.output / "rtx-remix" / "captures";
      fs::path mods = m_options.output / "rtx-remix" / "mods";
      fs::create_directories(logs); fs::create_directories(captures); fs::create_directories(mods);
      SetEnvironmentVariableW(L"DXVK_LOG_PATH", logs.c_str());
      SetEnvironmentVariableW(L"DXVK_CAPTURE_PATH", captures.c_str());
      SetEnvironmentVariableW(L"DEFAULT_MODS_DIR", mods.c_str());
      fs::path shaderCache = executableDirectory() / "shader-cache";
      fs::create_directories(shaderCache);
      SetEnvironmentVariableW(L"DXVK_STATE_CACHE_PATH", shaderCache.c_str());
      // Do not inherit diagnostic termination or capture schedules from a game test shell.
      SetEnvironmentVariableW(L"DXVK_DUMP_SCREENSHOT_FRAME", nullptr);
      SetEnvironmentVariableW(L"DXVK_TERMINATE_APP_FRAME", nullptr);
      SetEnvironmentVariableW(L"DXVK_ENABLE_RAYTRACING", nullptr);
      dll = m_options.runtime / "d3d9.dll";
    }
    m_runtime = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    require(m_runtime != nullptr, "Could not load " + dll.string() + "; keep the complete runtime beside its DLL");
    using Create9 = IDirect3D9* (WINAPI*)(UINT);
    auto create = reinterpret_cast<Create9>(GetProcAddress(m_runtime, "Direct3DCreate9"));
    require(create != nullptr, "Direct3DCreate9 missing");
    m_d3d.Attach(create(D3D_SDK_VERSION));
    require(bool(m_d3d), "Direct3DCreate9 returned null");
    D3DCAPS9 caps {};
    check(m_d3d->GetDeviceCaps(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, &caps), "GetDeviceCaps");
    require(caps.VertexShaderVersion >= D3DVS_VERSION(3, 0) && caps.PixelShaderVersion >= D3DPS_VERSION(3, 0),
      "Shader Model 3 support is required");
    m_present.BackBufferWidth = kWidth;
    m_present.BackBufferHeight = kHeight;
    m_present.BackBufferFormat = D3DFMT_X8R8G8B8;
    m_present.BackBufferCount = 1;
    // COPY preserves the scene buffer for readback after Remix's Present-time injection.
    m_present.SwapEffect = D3DSWAPEFFECT_COPY;
    m_present.hDeviceWindow = m_window;
    m_present.Windowed = TRUE;
    m_present.EnableAutoDepthStencil = TRUE;
    m_present.AutoDepthStencilFormat = D3DFMT_D24S8;
    m_present.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    check(m_d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, m_window,
      D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &m_present, &m_device), "CreateDevice");
    if (!m_options.system) {
      auto initialize = reinterpret_cast<PFN_remixapi_InitializeLibrary>(GetProcAddress(m_runtime, "remixapi_InitializeLibrary"));
      remixapi_InitializeLibraryInfo info {};
      info.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
      info.version = REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH);
      require(initialize && initialize(&info, &m_remix) == REMIXAPI_ERROR_CODE_SUCCESS, "Remix configuration API unavailable");
    }
    D3DVERTEXELEMENT9 declaration[] {
      { 0, WORD(offsetof(Vertex, position)), D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
      { 0, WORD(offsetof(Vertex, normal)), D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0 },
      { 0, WORD(offsetof(Vertex, color)), D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0 },
      { 0, WORD(offsetof(Vertex, uv)), D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
      D3DDECL_END()
    };
    check(m_device->CreateVertexDeclaration(declaration, &m_declaration), "CreateVertexDeclaration");
    m_log << "device=" << dll.string() << " no fixed-function transforms, lights, materials or scene API submissions\n";
  }

  Mesh Lab::mesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
    Mesh result;
    result.vertexCount = UINT(vertices.size());
    result.primitiveCount = UINT(indices.size() / 3);
    check(m_device->CreateVertexBuffer(UINT(vertices.size() * sizeof(Vertex)), D3DUSAGE_WRITEONLY,
      0, D3DPOOL_MANAGED, &result.vertices, nullptr), "CreateVertexBuffer");
    check(m_device->CreateIndexBuffer(UINT(indices.size() * sizeof(uint32_t)), D3DUSAGE_WRITEONLY,
      D3DFMT_INDEX32, D3DPOOL_MANAGED, &result.indices, nullptr), "CreateIndexBuffer");
    void* data = nullptr;
    check(result.vertices->Lock(0, 0, &data, 0), "VertexBuffer Lock");
    std::memcpy(data, vertices.data(), vertices.size() * sizeof(Vertex));
    check(result.vertices->Unlock(), "VertexBuffer Unlock");
    check(result.indices->Lock(0, 0, &data, 0), "IndexBuffer Lock");
    std::memcpy(data, indices.data(), indices.size() * sizeof(uint32_t));
    check(result.indices->Unlock(), "IndexBuffer Unlock");
    return result;
  }

  void Lab::createScene() {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    // A cone with a separate bottom cap, used for the trunk and foliage tiers.
    for (int i = 0; i <= 40; ++i) {
      float angle = i * kPi / 20;
      float x = std::cos(angle), z = std::sin(angle);
      for (int j = 0; j < 2; ++j) {
        vertices.push_back({ { j ? 0.f : x, float(j), j ? 0.f : z },
          { x * 0.7071068f, 0.7071068f, z * 0.7071068f }, 0xffffffff, { i / 10.f, float(j) } });
      }
      if (i < 40) { uint16_t v = uint16_t(i * 2); indices.insert(indices.end(), { v, uint16_t(v + 1), uint16_t(v + 2) }); }
    }
    uint16_t center = uint16_t(vertices.size());
    vertices.push_back({ { 0, 0, 0 }, { 0, -1, 0 }, 0xffffffff, { 0.5f, 0.5f } });
    for (int i = 0; i <= 40; ++i) {
      float angle = i * kPi / 20;
      vertices.push_back({ { std::cos(angle), 0, std::sin(angle) }, { 0, -1, 0 }, 0xffffffff,
        { std::cos(angle) * 0.5f + 0.5f, std::sin(angle) * 0.5f + 0.5f } });
      if (i < 40) { indices.insert(indices.end(), { center, uint16_t(center + i + 1), uint16_t(center + i + 2) }); }
    }
    m_meshes[0] = mesh(vertices, indices);
    vertices.clear(); indices.clear();
    for (int y = 0; y <= 14; ++y) {
      float latitude = kPi * y / 14;
      for (int x = 0; x <= 24; ++x) {
        float longitude = kPi * x / 12;
        XMFLOAT3 p { std::sin(latitude) * std::cos(longitude), std::cos(latitude), std::sin(latitude) * std::sin(longitude) };
        vertices.push_back({ p, p, D3DCOLOR_XRGB(80 + x * 7, 70 + y * 12, 220 - y * 8), { x / 24.f, y / 14.f } });
        if (x < 24 && y < 14) {
          uint16_t v = uint16_t(y * 25 + x);
          indices.insert(indices.end(), { v, uint16_t(v + 1), uint16_t(v + 25), uint16_t(v + 1), uint16_t(v + 26), uint16_t(v + 25) });
        }
      }
    }
    m_meshes[1] = mesh(vertices, indices);
    vertices.clear(); indices.clear();
    const XMFLOAT3 normals[] { { 0, 0, -1 }, { 0, 0, 1 }, { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 } };
    const XMFLOAT3 corners[6][4] {
      { { -1,-1,-1 }, { -1,1,-1 }, { 1,1,-1 }, { 1,-1,-1 } },
      { { 1,-1,1 }, { 1,1,1 }, { -1,1,1 }, { -1,-1,1 } },
      { { -1,-1,1 }, { -1,1,1 }, { -1,1,-1 }, { -1,-1,-1 } },
      { { 1,-1,-1 }, { 1,1,-1 }, { 1,1,1 }, { 1,-1,1 } },
      { { -1,-1,1 }, { -1,-1,-1 }, { 1,-1,-1 }, { 1,-1,1 } },
      { { -1,1,-1 }, { -1,1,1 }, { 1,1,1 }, { 1,1,-1 } }
    };
    for (int face = 0; face < 6; ++face) {
      uint16_t v = uint16_t(vertices.size());
      for (int i = 0; i < 4; ++i) {
        vertices.push_back({ corners[face][i], normals[face], D3DCOLOR_XRGB(100 + i * 45, 220 - i * 35, 160),
          { i >= 2 ? 1.f : 0.f, i == 0 || i == 3 ? 1.f : 0.f } });
      }
      indices.insert(indices.end(), { v, uint16_t(v + 1), uint16_t(v + 2), v, uint16_t(v + 2), uint16_t(v + 3) });
    }
    m_meshes[2] = mesh(vertices, indices);
    m_meshes[3] = mesh({ { { -1,0,-1 }, { 0,1,0 }, 0xffffffff, { 0,0 } },
      { { -1,0,1 }, { 0,1,0 }, 0xffffffff, { 0,8 } }, { { 1,0,1 }, { 0,1,0 }, 0xffffffff, { 8,8 } },
      { { 1,0,-1 }, { 0,1,0 }, 0xffffffff, { 8,0 } } }, { 0,1,2,0,2,3 });
    m_meshes[4] = mesh({ { { -1,-1,0 }, { 0,0,-1 }, 0xffffffff, { 0,1 } },
      { { -1,1,0 }, { 0,0,-1 }, 0xffffffff, { 0,0 } }, { { 1,1,0 }, { 0,0,-1 }, 0xffffffff, { 1,0 } },
      { { 1,-1,0 }, { 0,0,-1 }, 0xffffffff, { 1,1 } } }, { 0,1,2,0,2,3 });
    for (int texture = 0; texture < 5; ++texture) {
      check(m_device->CreateTexture(128, 128, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &m_textures[texture], nullptr), "CreateTexture");
      D3DLOCKED_RECT lock {};
      check(m_textures[texture]->LockRect(0, &lock, nullptr, 0), "LockRect");
      for (int y = 0; y < 128; ++y) {
        auto row = reinterpret_cast<DWORD*>(static_cast<unsigned char*>(lock.pBits) + y * lock.Pitch);
        for (int x = 0; x < 128; ++x) {
          bool checker = ((x / 16) ^ (y / 16)) & 1;
          DWORD pixel = checker ? D3DCOLOR_XRGB(235, 210, 160) : D3DCOLOR_XRGB(100, 55, 30);
          if (texture == 1) { pixel = x % 32 < 6 || y % 32 < 6 ? D3DCOLOR_XRGB(255, 225, 80) : D3DCOLOR_XRGB(220, 40, 60); }
          if (texture == 2) {
            float nx = std::sin(x * 0.3f) * 0.45f, ny = std::cos(y * 0.3f) * 0.45f;
            float nz = std::sqrt(1 - nx * nx - ny * ny);
            pixel = D3DCOLOR_XRGB(int((nx + 1) * 127.5f), int((ny + 1) * 127.5f), int((nz + 1) * 127.5f));
          }
          if (texture == 3) {
            float dx = (x + 0.5f) / 64.f - 1, dy = (y + 0.5f) / 64.f - 1;
            int alpha = int(std::clamp((1 - std::sqrt(dx * dx + dy * dy)) * 2, 0.f, 1.f) * 255);
            pixel = D3DCOLOR_ARGB(alpha, 235, 245, 255);
          }
          if (texture == 4) { pixel = checker ? D3DCOLOR_XRGB(230, 240, 245) : D3DCOLOR_XRGB(180, 200, 215); }
          row[x] = pixel;
        }
      }
      check(m_textures[texture]->UnlockRect(0), "UnlockRect");
    }
    m_objects.push_back({ 3, 4, 1, { 0,0,0 }, 9, 0, { 0.7f,0.8f,1,1 } });
    m_objects.push_back({ 0, 0, 1, { 0,0,0 }, 0.65f, 0.2f, { 0.5f,0.25f,0.12f,1 } });
    for (int tier = 0; tier < 4; ++tier) {
      m_objects.push_back({ 0, 0, 1, { 0,0.55f + tier * 0.95f,0 }, 2.5f - tier * 0.5f, 0.2f * tier,
        { 0.10f,0.65f + tier * 0.05f,0.23f,1 }, true });
    }
    for (int i = 0; i < 24; ++i) {
      float y = 1.1f + i / 8 * 1.05f;
      float angle = i * 2.4f;
      float radius = 2.18f - i / 8 * 0.5f;
      m_objects.push_back({ 1, i % 2, 1, { std::cos(angle) * radius,y,std::sin(angle) * radius },
        0.19f, angle, { 0.5f + (i % 3 == 0 ? 0.5f : 0.f), 0.3f + (i % 3 == 1 ? 0.7f : 0.f),
          0.3f + (i % 3 == 2 ? 0.7f : 0.f),1 }, false, true });
    }
    m_objects.push_back({ 1, 1, 1, { 0,4.57f,0 }, 0.26f, 0.3f, { 1,0.8f,0.2f,1 } });
    for (int i = 0; i < 4; ++i) {
      m_objects.push_back({ 2, 1, 1, { -2.f + i * 1.2f,0.4f,-2.2f }, 0.4f, 0.3f + i * 0.2f,
        { 1.f,0.5f + i * 0.12f,0.7f,1 }, false, true });
    }
    for (int i = 0; i < 32; ++i) {
      m_objects.push_back({ 4, 3, 7, { std::sin(i * 9.1f) * 4,0,std::cos(i * 3.7f) * 4 },
        0.035f + (i % 4) * 0.01f, 0, { 1,1,1,0.8f }, false, false, true });
    }
    m_log << "scene objects=" << m_objects.size() << " meshes=5 textures=5\n";
    createDetailedTree();
  }

  void Lab::createDetailedTree() {
    DetailedTree tree = TreeBuilder().build();
    const TreeGeometry* parts[] { &tree.trunk,&tree.branches,&tree.needles,&tree.cards,&tree.cable,&tree.star };
    size_t triangles = 0;
    for (int i = 0; i < 6; ++i) {
      m_meshes[5 + i] = mesh(parts[i]->vertices, parts[i]->indices);
      if (i != 3) { triangles += parts[i]->indices.size() / 3; }
    }
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    for (int y = 0; y <= 32; ++y) {
      float latitude = kPi * y / 32;
      for (int x = 0; x <= 48; ++x) {
        float longitude = kPi * x / 24;
        XMFLOAT3 p { std::sin(latitude) * std::cos(longitude), std::cos(latitude), std::sin(latitude) * std::sin(longitude) };
        vertices.push_back({ p,p,0xffffffff,{ x / 48.f,y / 32.f } });
        if (x < 48 && y < 32) {
          uint32_t a = y * 49 + x;
          indices.insert(indices.end(), { a,a + 1,a + 49,a + 1,a + 50,a + 49 });
        }
      }
    }
    m_meshes[11] = mesh(vertices, indices);
    for (int texture = 5; texture < 11; ++texture) {
      UINT size = texture == 10 ? 64 : 512;
      check(m_device->CreateTexture(size, size, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &m_textures[texture], nullptr), "Create detailed texture");
      D3DLOCKED_RECT lock {};
      check(m_textures[texture]->LockRect(0, &lock, nullptr, 0), "Lock detailed texture");
      for (UINT y = 0; y < size; ++y) {
        auto row = reinterpret_cast<DWORD*>(static_cast<unsigned char*>(lock.pBits) + y * lock.Pitch);
        for (UINT x = 0; x < size; ++x) { row[x] = detailedTexturePixel(texture, x, y, size); }
      }
      check(m_textures[texture]->UnlockRect(0), "Unlock detailed texture");
    }
    m_detailedObjects.push_back({ 3,8,8,{ 0,-0.015f,0 },9,0,{ 1,1,1,1 } });
    for (int i = 0; i < 6; ++i) {
      Object part;
      part.mesh = 5 + i;
      part.texture = i <= 1 ? 5 : i == 3 ? 6 : 10;
      part.effect = i == 3 ? 10 : i == 5 ? 9 : 8;
      part.position = { 0,0.025f,0 };
      part.rotation = 0.17f;
      part.tint = i == 5 ? XMFLOAT4 { 1,0.76f,0.22f,1 } : XMFLOAT4 { 1,1,1,1 };
      part.deform = i < 5;
      part.sway = 0.08f;
      m_detailedObjects.push_back(part);
    }
    XMMATRIX root = XMMatrixRotationY(0.17f) * XMMatrixTranslation(0, 0.025f, 0);
    const XMFLOAT4 colors[] { { 0.72f,0.035f,0.055f,1 },{ 1,0.72f,0.23f,1 },{ 0.06f,0.38f,0.35f,1 },{ 0.8f,0.85f,0.92f,1 } };
    for (size_t i = 0; i < tree.ornaments.size(); ++i) {
      const auto& decoration = tree.ornaments[i];
      XMFLOAT3 position;
      XMStoreFloat3(&position, XMVector3TransformCoord(XMLoadFloat3(&decoration.position), root));
      m_detailedObjects.push_back({ 11,7,9,position,decoration.scale,float(i) * 0.31f,colors[i % 4],false,true });
      m_detailedObjects.back().treeAttachment = true;
      position.y += decoration.scale * 0.96f;
      m_detailedObjects.push_back({ 0,10,9,position,0.028f,0,{ 0.85f,0.62f,0.19f,1 } });
      m_detailedObjects.back().treeAttachment = true;
    }
    const auto bulbTint = [](size_t index) {
      const XMFLOAT4 palette[] { { 1,.055f,.025f,1 },{ .12f,.55f,.08f,1 },{ .075f,.16f,.55f,1 },{ 1,.48f,.10f,1 } };
      uint32_t seed = uint32_t(index + 1) * 0x9e3779b9u;
      seed ^= seed >> 16;
      seed *= 0x85ebca6bu;
      seed ^= seed >> 13;
      return palette[seed & 3];
    };
    for (size_t i = 0; i < tree.bulbs.size(); ++i) {
      const auto& bulb = tree.bulbs[i];
      XMFLOAT3 position;
      XMStoreFloat3(&position, XMVector3TransformCoord(XMLoadFloat3(&bulb.position), root));
      XMFLOAT4 tint = bulbTint(i);
      tint.w = float(i) / float(tree.bulbs.size());
      m_detailedObjects.push_back({ 1,10,11,position,bulb.scale,0,tint });
      m_detailedObjects.back().treeAttachment = true;
    }
    for (int i = 0; i < 4; ++i) {
      const size_t bulbIndex = (i * tree.bulbs.size() + tree.bulbs.size() / 2) / 4;
      const auto& bulb = tree.bulbs[bulbIndex];
      m_vertexLightPhases[i] = float(bulbIndex) / float(tree.bulbs.size());
      m_vertexLightColors[i] = bulbTint(bulbIndex);
      XMStoreFloat3(&m_vertexLightPositions[i],XMVector3TransformCoord(XMLoadFloat3(&bulb.position),root));
    }
    for (const auto& original : m_objects) {
      if (!original.particle && original.mesh != 2) { continue; }
      Object copy = original;
      if (copy.mesh == 2) { copy.texture = 9; copy.tint = { 1,1,1,1 }; }
      m_detailedObjects.push_back(copy);
    }
    m_log << "detailed tree needles=" << tree.needleCount << " treeTriangles=" << triangles
      << " cardsTriangles=" << tree.cards.indices.size() / 3 << " objects=" << m_detailedObjects.size() << '\n';
  }

  void Lab::reloadShaders(bool injectError) {
    // Build a complete replacement before touching the working shaders.
    ShaderSet replacement;
    replacement.bytecode = compileAll(m_options.shaders, injectError);
    for (int i = 0; i < kVertexShaderCount; ++i) {
      check(m_device->CreateVertexShader(replacement.bytecode.vertex[i].words.data(), &replacement.vertex[i]), "CreateVertexShader");
    }
    for (int i = 0; i < kShaderCount; ++i) {
      check(m_device->CreatePixelShader(replacement.bytecode.pixel[i].words.data(), &replacement.pixel[i]), "CreatePixelShader");
    }
    m_shaders = std::move(replacement);
    ++m_generation;
    applyLightingTools();
    writeShaderManifest(m_shaders.bytecode, m_log, m_generation);
    m_message = "Shaders reloaded. All constant-table/comment metadata removed.\nInspect capture; no automatic success verdict.";
    m_log << "reload success generation=" << m_generation << '\n';
    m_log.flush();
    updatePanel();
  }

  void Lab::uploadMatrix(UINT reg, FXMMATRIX matrix) {
    XMFLOAT4X4 storage;
    XMStoreFloat4x4(&storage, m_state.transposed ? XMMatrixTranspose(matrix) : matrix);
    check(m_device->SetVertexShaderConstantF(reg, &storage._11, 4), "SetVertexShaderConstantF matrix");
  }

  void writeMatrix(std::ostream& out, FXMMATRIX matrix) {
    XMFLOAT4X4 storage;
    XMStoreFloat4x4(&storage, matrix);
    out << '[';
    const float* p = &storage._11;
    for (int i = 0; i < 16; ++i) { if (i) { out << ','; } out << p[i]; }
    out << ']';
  }

  void Lab::draw() {
    check(m_device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
      m_state.night ? D3DCOLOR_XRGB(0,0,0) : D3DCOLOR_XRGB(13,20,38), 1, 0), "Clear");
    check(m_device->BeginScene(), "BeginScene");
    check(m_device->SetVertexDeclaration(m_declaration.Get()), "SetVertexDeclaration");
    check(m_device->SetVertexShader(m_shaders.vertex[m_state.variant()].Get()), "SetVertexShader");
    m_device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    m_device->SetRenderState(D3DRS_ZENABLE, TRUE);
    m_device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    m_device->SetRenderState(D3DRS_LIGHTING, FALSE);
    m_device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    for (int sampler = 0; sampler < 3; ++sampler) {
      m_device->SetSamplerState(sampler, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
      m_device->SetSamplerState(sampler, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
      m_device->SetSamplerState(sampler, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
      m_device->SetSamplerState(sampler, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
      m_device->SetSamplerState(sampler, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    XMMATRIX camera = view(m_state), proj = projection(float(kWidth) / kHeight);
    const float colorControls[] { m_state.twinkle ? 1.f : 0.f,0,0,0 };
    check(m_device->SetVertexShaderConstantF(120,colorControls,1),"Set vertex color animation");
    check(m_device->SetPixelShaderConstantF(2,colorControls,1),"Set emission color animation");
    for (UINT i = 0; i < 4; ++i) {
      XMFLOAT3 p = attachmentPosition(m_vertexLightPositions[i]);
      if (m_state.largeOrigin) { p.x += 100000.f; }
      float position[] { p.x,p.y,p.z,1.f / (2.7f * 2.7f) };
      const auto& bulbColor = m_vertexLightColors[i];
      float color[] { bulbColor.x * .85f,bulbColor.y * .85f,bulbColor.z * .85f,m_vertexLightPhases[i] };
      check(m_device->SetVertexShaderConstantF(112 + i,position,1),"Set source vertex light position");
      check(m_device->SetVertexShaderConstantF(116 + i,color,1),"Set source vertex light color");
    }
    bool record = m_frame % 60 == 0;
    if (record) {
      m_truth << std::setprecision(9) << "{\"frame\":" << m_frame << ",\"effectTime\":" << m_state.time
        << ",\"cameraTime\":" << m_state.cameraTime << ",\"variant\":" << m_state.variant()
        << ",\"material\":" << m_state.material << ",\"detailed\":" << m_state.detailed
        << ",\"needleCards\":" << m_state.needleCards << ",\"night\":" << m_state.night
        << ",\"vertexLighting\":" << m_state.vertexLighting << ",\"shaderEmission\":" << m_state.shaderEmission
        << ",\"emissionShader\":" << m_state.emissionShader << ",\"emissionScale\":" << m_state.emissionScale
        << ",\"twinkle\":" << m_state.twinkle << ",\"view\":";
      writeMatrix(m_truth, camera);
      m_truth << ",\"projection\":";
      writeMatrix(m_truth, proj);
      m_truth << ",\"objects\":[";
    }
    bool first = true;
    const auto& objects = m_state.detailed ? m_detailedObjects : m_objects;
    for (size_t i = 0; i < objects.size(); ++i) {
      const Object& object = objects[i];
      if (m_state.detailed && ((object.mesh == 7 && m_state.needleCards) || (object.mesh == 8 && !m_state.needleCards))) { continue; }
      if (object.particle && !m_state.snow) { continue; }
      XMFLOAT3 position = object.position;
      if (object.treeAttachment) { position = attachmentPosition(position); }
      if (object.particle) { position.y = 6.f - std::fmod(float(m_state.time * 0.65 + i * 0.271), 6.f); }
      if (m_state.largeOrigin) { position.x += 100000.f; }
      XMMATRIX world = XMMatrixScaling(object.scale, object.scale, object.scale)
        * XMMatrixRotationY(object.rotation) * XMMatrixTranslation(position.x, position.y, position.z);
      if (object.particle) {
        XMMATRIX inverse = XMMatrixInverse(nullptr, camera);
        inverse.r[3] = XMVectorSet(0, 0, 0, 1);
        world = XMMatrixScaling(object.scale, object.scale, object.scale) * inverse
          * XMMatrixTranslation(position.x, position.y, position.z);
      }
      auto matrices = positionMatrices(m_state.cameraMode, world, camera, proj);
      UINT base = m_state.relocated ? 48 : 0;
      float zero[64] {};
      check(m_device->SetVertexShaderConstantF(base, zero, 16), "Clear unused shader registers");
      for (size_t j = 0; j < matrices.size(); ++j) { uploadMatrix(base + UINT(j) * 4, matrices[j]); }
      uploadMatrix(base + 12, world);
      float effect[] { float(m_state.time), object.deform && m_state.deformation ? object.sway : 0.f,
        m_state.night ? 1.f : 0.f,m_state.vertexLighting ? 1.f : 0.f };
      check(m_device->SetVertexShaderConstantF(96, effect, 1), "Set vertex effect constants");
      check(m_device->SetPixelShaderConstantF(0, &object.tint.x, 1), "Set tint constants");
      check(m_device->SetPixelShaderConstantF(1, effect, 1), "Set pixel effect constants");
      int effectIndex = object.ornament ? (m_state.material == 7 ? 9 : m_state.material) : object.effect;
      check(m_device->SetPixelShader(m_shaders.pixel[effectIndex].Get()), "SetPixelShader");
      check(m_device->SetTexture(0, m_textures[object.texture].Get()), "SetTexture 0");
      check(m_device->SetTexture(1, m_textures[1 - (object.texture % 2)].Get()), "SetTexture 1");
      check(m_device->SetTexture(2, m_textures[2].Get()), "SetTexture 2");
      m_device->SetRenderState(D3DRS_ZWRITEENABLE, !object.particle);
      m_device->SetRenderState(D3DRS_ALPHABLENDENABLE, object.particle);
      m_device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
      m_device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
      const Mesh& shape = m_meshes[object.mesh];
      check(m_device->SetStreamSource(0, shape.vertices.Get(), 0, sizeof(Vertex)), "SetStreamSource");
      check(m_device->SetIndices(shape.indices.Get()), "SetIndices");
      check(m_device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, shape.vertexCount, 0, shape.primitiveCount), "DrawIndexedPrimitive");
      if (record) {
        if (!first) { m_truth << ','; }
        first = false;
        m_truth << "{\"id\":" << i << ",\"effect\":" << effectIndex << ",\"world\":";
        writeMatrix(m_truth, world);
        m_truth << '}';
      }
    }
    if (record) { m_truth << "]}\n"; m_truth.flush(); }
    check(m_device->EndScene(), "EndScene");
    check(m_device->Present(nullptr, nullptr, nullptr, nullptr), "Present");
    if (m_options.screenshotFrame >= 0 && m_frame == uint64_t(m_options.screenshotFrame)) { screenshot("requested"); }
    if (m_options.smoke && (m_frame == 10 || m_frame == 70 || m_frame == 105 || m_frame == 145 || m_frame == 190)) {
      screenshot("smoke");
    }
    if (m_options.verifyVariants) { screenshot("variant"); }
    if (m_pendingScreenshot) {
      m_pendingScreenshot = false;
      try { screenshot("manual"); }
      catch (const std::exception& error) { m_message = error.what(); m_log << "ERROR " << m_message << '\n'; }
      updatePanel();
    }
  }

  void Lab::updatePanel() {
    if (!m_panel) { return; }
    SendDlgItemMessageW(m_panel, kCamera, CB_SETCURSEL, m_state.cameraMode, 0);
    SendDlgItemMessageW(m_panel, kMaterial, CB_SETCURSEL, m_state.material, 0);
    for (const auto& entry : std::array<std::pair<int, bool>, 12> {{
        { kDetailed,m_state.detailed }, { kNeedleCards,m_state.needleCards },
        { kNight,m_state.night },{ kVertexLighting,m_state.vertexLighting },{ kEmission,m_state.shaderEmission },
        { kTwinkle,m_state.twinkle },
        { kRelocate,m_state.relocated }, { kTranspose,m_state.transposed }, { kPath,m_state.cameraPath },
        { kDeform,m_state.deformation }, { kSnow,m_state.snow }, { kOrigin,m_state.largeOrigin } }}) {
      SendDlgItemMessageW(m_panel, entry.first, BM_SETCHECK, entry.second ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    SetDlgItemTextW(m_panel, kPause, m_state.paused ? L"Resume effects [Space]" : L"Pause effects [Space]");
    SetDlgItemTextW(m_panel, kRt, m_options.system ? L"System D3D9 (raster)" : m_state.raytracing ? L"RT on [R] - click for raster" : L"Raster [R] - click for RT");
    SetDlgItemTextW(m_panel, kCapture, m_state.capture ? L"Custom capture ON" : L"Custom capture OFF");
    EnableWindow(GetDlgItem(m_panel, kRt), !m_options.system);
    EnableWindow(GetDlgItem(m_panel, kCapture), !m_options.system);
    EnableWindow(GetDlgItem(m_panel, kNeedleCards), m_state.detailed);
    SendDlgItemMessageW(m_panel,kEmissionShader,CB_SETCURSEL,m_state.emissionShader,0);
    if (GetFocus() != GetDlgItem(m_panel,kEmissionScale)) {
      SetDlgItemTextW(m_panel,kEmissionScale,std::to_wstring(m_state.emissionScale).c_str());
    }
    std::ostringstream status;
    status << "Frame " << m_frame << " | effect time " << std::fixed << std::setprecision(3) << m_state.time
      << " | shader generation " << m_generation << "\r\n"
      << (m_state.detailed ? m_state.needleCards ? "Detailed fir: alpha needle cards" : "Detailed fir: 3D needle geometry" : "Simple diagnostic tree")
      << "\r\n" << m_message << "\r\nSession: " << m_options.output.string();
    SetWindowTextW(m_status, widen(status.str()).c_str());
  }

  void Lab::logState(const char* reason) {
    m_log << "state frame=" << m_frame << " reason=" << reason << " variant=" << m_state.variant()
      << " material=" << m_state.material << " time=" << std::setprecision(17) << m_state.time
      << " cameraTime=" << m_state.cameraTime << " rt=" << m_state.raytracing << " capture=" << m_state.capture
      << " detailed=" << m_state.detailed << " needleCards=" << m_state.needleCards
      << " night=" << m_state.night << " vertexLighting=" << m_state.vertexLighting
      << " shaderEmission=" << m_state.shaderEmission << " emissionShader=" << m_state.emissionShader
      << " emissionScale=" << m_state.emissionScale << " twinkle=" << m_state.twinkle << '\n';
    m_log.flush();
  }

  void Lab::saveState() {
    m_state.save(m_options.output / "reproduction.state");
    m_message = "Saved reproduction.state in this session. Shader source is not embedded; keep matching edits.";
  }

  void Lab::loadState() {
    State replacement = State::load(m_options.output / "reproduction.state");
    configure("rtx.enableRaytracing", replacement.raytracing);
    configure("rtx.worldSpaceCapture.enable", replacement.capture);
    m_state = replacement;
    applyLightingTools();
    m_accumulator = 0;
    m_message = "Reproduction restored. Detector rediscovery after shader-layout changes is itself under test.";
  }

  void Lab::command(int id, int notification) {
    if ((id == kCamera || id == kMaterial || id == kEmissionShader) && notification != CBN_SELCHANGE) { return; }
    switch (id) {
      case kCamera: m_state.cameraMode = int(SendDlgItemMessageW(m_panel, id, CB_GETCURSEL, 0, 0)); break;
      case kMaterial: m_state.material = int(SendDlgItemMessageW(m_panel, id, CB_GETCURSEL, 0, 0)); break;
      case kRelocate: m_state.relocated = !m_state.relocated; break;
      case kTranspose: m_state.transposed = !m_state.transposed; break;
      case kPause: m_state.paused = !m_state.paused; m_accumulator = 0; break;
      case kStep: m_state.paused = true; m_state.step(); m_accumulator = 0; break;
      case kPath: m_state.cameraPath = !m_state.cameraPath; break;
      case kDeform: m_state.deformation = !m_state.deformation; break;
      case kSnow: m_state.snow = !m_state.snow; break;
      case kDetailed: m_state.detailed = !m_state.detailed; break;
      case kNeedleCards: m_state.needleCards = !m_state.needleCards; break;
      case kNight: m_state.night = !m_state.night; applyLightingTools(); break;
      case kVertexLighting: m_state.vertexLighting = !m_state.vertexLighting; break;
      case kTwinkle: m_state.twinkle = !m_state.twinkle; break;
      case kEmission: m_state.shaderEmission = !m_state.shaderEmission; applyLightingTools(); break;
      case kEmissionShader:
        m_state.emissionShader = int(SendDlgItemMessageW(m_panel,id,CB_GETCURSEL,0,0));
        applyLightingTools(); break;
      case kEmissionScale: {
        if (notification != EN_KILLFOCUS) { return; }
        wchar_t text[64] {};
        GetDlgItemTextW(m_panel,id,text,64);
        wchar_t* end = nullptr;
        const float scale = std::wcstof(text,&end);
        if (end != text && *end == 0 && std::isfinite(scale) && scale >= 0 && scale <= 10000) {
          m_state.emissionScale = scale;
          applyLightingTools();
        } else { m_message = "Emission scale must be a finite number from 0 to 10000."; }
        break;
      }
      case kOrigin: m_state.largeOrigin = !m_state.largeOrigin; break;
      case kRt: configure("rtx.enableRaytracing", !m_state.raytracing); m_state.raytracing = !m_state.raytracing; break;
      case kCapture: configure("rtx.worldSpaceCapture.enable", !m_state.capture); m_state.capture = !m_state.capture; break;
      case kReload:
        try { reloadShaders(); }
        catch (const std::exception& error) {
          m_message = "Reload failed; previous shaders retained.\r\n" + std::string(error.what());
          m_log << "ERROR " << m_message << '\n';
        }
        break;
      case kReset: {
        bool rt = m_state.raytracing, capture = m_state.capture;
        m_state = State {};
        m_state.raytracing = rt; m_state.capture = capture;
        applyLightingTools();
        m_accumulator = 0;
        break;
      }
      case kSave: saveState(); break;
      case kLoad: loadState(); break;
      case kShot: m_pendingScreenshot = true; break;
      case kMarkPass: case kMarkFail: case kMarkUnknown: {
        std::ofstream out(m_options.output / "observations.csv", std::ios::app);
        out << m_frame << ',' << m_state.variant() << ',' << m_state.material << ',' << m_generation << ','
          << (id == kMarkPass ? "supported" : id == kMarkFail ? "failed" : "inconclusive") << ','
          << m_state.raytracing << ',' << m_state.capture << ',' << m_state.detailed << ',' << m_state.needleCards << ','
          << m_state.night << ',' << m_state.vertexLighting << ',' << m_state.shaderEmission << ','
          << m_state.emissionShader << ',' << m_state.emissionScale << ',' << m_state.twinkle << '\n';
        m_message = "Recorded manual observation. No automatic capture claim was made.";
        break;
      }
      default: return;
    }
    logState("control");
    updatePanel();
  }

  void Lab::screenshot(const std::string& label) {
    ComPtr<IDirect3DSurface9> backbuffer, staging;
    check(m_device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backbuffer), "GetBackBuffer");
    D3DSURFACE_DESC desc {};
    check(backbuffer->GetDesc(&desc), "Backbuffer description");
    check(m_device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &staging, nullptr), "Create screenshot staging");
    check(m_device->GetRenderTargetData(backbuffer.Get(), staging.Get()), "GetRenderTargetData");
    D3DLOCKED_RECT lock {};
    check(staging->LockRect(&lock, nullptr, D3DLOCK_READONLY), "Screenshot LockRect");
    fs::path path = m_options.output / (label + "_" + std::to_string(m_shot++) + "_frame" + std::to_string(m_frame) + ".bmp");
    BITMAPFILEHEADER file {};
    BITMAPINFOHEADER info {};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + desc.Width * desc.Height * 4;
    info.biSize = sizeof(info); info.biWidth = LONG(desc.Width); info.biHeight = -LONG(desc.Height);
    info.biPlanes = 1; info.biBitCount = 32; info.biCompression = BI_RGB;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&file), sizeof(file));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    DWORD first = *static_cast<const DWORD*>(lock.pBits);
    bool varied = false;
    std::vector<DWORD> pixels;
    if (m_options.verifyVariants) { pixels.reserve(size_t(desc.Width) * desc.Height); }
    for (UINT y = 0; y < desc.Height; ++y) {
      const char* row = static_cast<const char*>(lock.pBits) + y * lock.Pitch;
      out.write(row, desc.Width * 4);
      for (UINT x = 0; x < desc.Width; x += 13) {
        varied |= (reinterpret_cast<const DWORD*>(row)[x] & 0xffffff) != (first & 0xffffff);
      }
      if (m_options.verifyVariants) {
        auto colors = reinterpret_cast<const DWORD*>(row);
        pixels.insert(pixels.end(), colors, colors + desc.Width);
      }
    }
    check(staging->UnlockRect(), "Screenshot UnlockRect");
    require(bool(out), "Could not save screenshot");
    if (m_options.smoke && m_options.system) { require(varied, "Raster smoke image is uniform"); }
    if (m_options.verifyVariants) {
      if (m_referencePixels.empty()) { m_referencePixels = pixels; }
      require(pixels.size() == m_referencePixels.size(), "Variant image size changed");
      size_t different = 0;
      double error = 0;
      for (size_t i = 0; i < pixels.size(); ++i) {
        int largest = 0;
        for (int shift : { 0, 8, 16 }) {
          int delta = std::abs(int((pixels[i] >> shift) & 255) - int((m_referencePixels[i] >> shift) & 255));
          error += delta;
          largest = std::max(largest, delta);
        }
        different += largest > 8;
      }
      double meanError = error / (pixels.size() * 3);
      double changedFraction = double(different) / pixels.size();
      m_log << "variant=" << m_state.variant() << " RGB_mean_error=" << meanError << " changed_fraction=" << changedFraction << '\n';
      require(varied && meanError < 1.0 && changedFraction < 0.02, "Native camera variant changed the rendered scene");
    }
    m_message = "Saved " + path.filename().string();
    m_log << "screenshot " << path.string() << " nonuniform=" << varied << '\n';
  }

  void Lab::smokeEvents() {
    if (m_frame == 15) {
      unsigned generation = m_generation;
      auto original = m_shaders.vertex[0].Get();
      bool rejected = false;
      try { reloadShaders(true); } catch (const std::exception&) { rejected = true; }
      require(rejected && generation == m_generation && original == m_shaders.vertex[0].Get(),
        "Failed reload replaced working shaders");
      m_log << "PASS: failed reload retained shaders\n";
    }
    if (m_frame == 30) { reloadShaders(); }
    if (m_frame == 45) {
      m_state.paused = true;
      double before = m_state.time;
      command(kStep, 0);
      require(std::abs(m_state.time - before - kTick) < 1e-12, "Live step failed");
      saveState();
      State saved = m_state;
      m_state.time += 7;
      loadState();
      require(saved.time == m_state.time && saved.variant() == m_state.variant(), "Live state restore failed");
      m_log << "PASS: live step and reproduction restore\n";
      m_state.paused = false;
    }
    if (m_frame == 60) { configure("rtx.enableRaytracing", false); m_state.raytracing = false; }
    if (m_frame == 90) { configure("rtx.enableRaytracing", true); m_state.raytracing = true; }
    if (m_frame == 100) { configure("rtx.worldSpaceCapture.enable", false); m_state.capture = false; }
    if (m_frame == 110) { configure("rtx.worldSpaceCapture.enable", true); m_state.capture = true; }
    if (m_frame == 120) { m_state.relocated = true; m_state.transposed = true; m_state.material = 4; }
    if (m_frame == 125) { m_state.needleCards = true; }
    if (m_frame == 160) { m_state.cameraMode = 2; m_state.material = 6; m_state.cameraPath = true; }
    if (m_frame == 200) { m_state.cameraMode = 3; m_state.largeOrigin = true; }
    if (m_frame == 220) { m_state.detailed = false; }
    if (m_frame == 230) {
      configure("rtx.worldSpaceCapture.enable", false);
      m_state.capture = false;
      m_log << "Custom capture disabled: legacy reconstruction must be assessed separately\n";
    }
    if (m_frame % 10 == 0) { logState("smoke"); }
  }

  int Lab::run() {
    fs::create_directories(m_options.output);
    m_log.open(m_options.output / "session.log");
    m_truth.open(m_options.output / "ground_truth.jsonl");
    require(bool(m_log) && bool(m_truth), "Could not open session logs");
    // Relative mod searches and auto-saved config cannot pick up a game's working directory.
    fs::current_path(m_options.output);
    if (!m_options.loadState.empty()) { m_state = State::load(m_options.loadState); }
    if (m_options.captureOff) { m_state.capture = false; }
    if (m_options.raster || m_options.system) { m_state.raytracing = false; }
    if (m_options.verifyVariants) {
      m_state = State {};
      m_state.raytracing = false;
      m_state.paused = true;
      m_state.deformation = false;
      m_state.snow = false;
    }
    if (m_options.simple) { m_state.detailed = false; }
    if (m_options.needleCards) { m_state.needleCards = true; }
    if (m_options.daylight) { m_state.night = false; }
    if (m_options.noEmission) { m_state.shaderEmission = false; }
    if (m_options.noVertexLighting) { m_state.vertexLighting = false; }
    createWindows();
    createDevice();
    createScene();
    reloadShaders();
    logState("startup");
    auto previous = std::chrono::steady_clock::now();
    while (m_running && (!m_options.frames || m_frame < uint64_t(m_options.frames))) {
      MSG message {};
      while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if ((message.hwnd == m_panel || IsChild(m_panel, message.hwnd)) && IsDialogMessageW(m_panel, &message)) { continue; }
        TranslateMessage(&message); DispatchMessageW(&message);
      }
      if (!m_running) { break; }
      if (m_options.smoke) { smokeEvents(); }
      if (m_options.verifyVariants) {
        m_state.cameraMode = int(m_frame % 4);
        m_state.relocated = (m_frame & 4) != 0;
        m_state.transposed = (m_frame & 8) != 0;
        m_state.vertexLighting = (m_frame & 16) != 0;
        if (m_frame % 16 == 0) { m_referencePixels.clear(); }
      }
      auto now = std::chrono::steady_clock::now();
      double elapsed = std::min(std::chrono::duration<double>(now - previous).count(), 0.1);
      previous = now;
      if (!m_state.paused) {
        m_accumulator += m_options.smoke ? kTick : elapsed;
        while (m_accumulator >= kTick) { m_state.step(); m_accumulator -= kTick; }
      }
      m_state.cameraTime += m_options.smoke ? kTick : elapsed;
      HRESULT cooperative = m_device->TestCooperativeLevel();
      if (cooperative == D3DERR_DEVICELOST) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        continue;
      }
      if (cooperative == D3DERR_DEVICENOTRESET) {
        check(m_device->Reset(&m_present), "Reset after device loss");
      } else { check(cooperative, "TestCooperativeLevel"); }
      draw();
      ++m_frame;
      if (m_frame % 30 == 0) { updatePanel(); }
      if (!m_options.smoke) { std::this_thread::sleep_for(std::chrono::milliseconds(4)); }
    }
    m_state.save(m_options.output / "last.state");
    logState("shutdown");
    m_log << "PASS: app lifecycle, " << m_frame << " rendered frames. Capture correctness is unclassified.\n";
    m_log.flush();
    m_device->SetVertexShader(nullptr);
    m_device->SetPixelShader(nullptr);
    m_device->SetVertexDeclaration(nullptr);
    m_device->SetStreamSource(0, nullptr, 0, 0);
    m_device->SetIndices(nullptr);
    for (int i = 0; i < 3; ++i) { m_device->SetTexture(i, nullptr); }
    m_shaders = ShaderSet {};
    m_textures = {};
    m_meshes = {};
    m_declaration.Reset();
    if (m_remix.Shutdown) { m_remix.Shutdown(); }
    m_device.Reset();
    m_d3d.Reset();
    if (m_panel) { DestroyWindow(m_panel); }
    if (m_window) { DestroyWindow(m_window); }
    std::cout << "PASS: " << m_frame << " frames. Session: " << m_options.output.string() << '\n';
    return 0;
  }
}

int wmain(int argc, wchar_t** argv) {
  try {
    Options options = parseOptions(argc, argv);
    if (options.selfTest) { selfTest(options); return 0; }
    Lab app(std::move(options));
    return app.run();
  } catch (const std::exception& error) {
    std::cerr << "FAILED: " << error.what() << '\n';
    return 1;
  }
}
