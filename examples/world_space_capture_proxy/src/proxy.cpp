// A d3d9.dll for Remix's world-space capture. It sits between a game and Remix, leaves the game's shaders on and does
// not convert draws to fixed function. It passes every call on and does two things on the way:
// it adds the names of the constants to shaders that lost them, and it logs which shaders the game draws with.
// README.md in this folder describes how to build, install and change it.

// The C declarations of the interfaces have the function table that the hooks patch.
#define CINTERFACE
#include <windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#define XXH_INLINE_ALL
#include "xxhash.h"

#include "constant_table.h"
#include "shader_names.h"

namespace {

  constexpr uint32_t kFramesPerReport = 600;
  constexpr size_t kShadersPerReport = 30;
  // A length no real shader reaches, so a broken one cannot be read without end.
  constexpr size_t kMaxShaderTokens = 1 << 20;
  // REMIXAPI_ERROR_CODE_GET_PROC_ADDRESS_FAILURE of remix_c.h.
  constexpr int kRemixApiNotFound = 4;

  struct VertexShader {
    uint64_t hash = 0;
    bool named = false;
    uint64_t draws = 0;
  };

  struct FrameCounts {
    uint32_t frames = 0;
    uint64_t draws = 0;
    uint64_t drawsWithoutVertexShader = 0;
    uint64_t drawsFromUserMemory = 0;
  };

  // Guards the state below. It is not held while a call is passed on.
  std::mutex g_mutex;
  FILE* g_pLog = nullptr;
  std::wstring g_folder;
  std::wstring g_dumpFolder;
  proxy::ShaderNames g_names;
  FrameCounts g_counts;
  // A new shader can get the address of a released one and then replaces its entry.
  std::unordered_map<void*, VertexShader> g_vertexShaders;
  VertexShader* g_pBoundVertexShader = nullptr;

  void writeLog(const char* pFormat, ...) {
    if (g_pLog == nullptr) {
      return;
    }
    va_list arguments;
    va_start(arguments, pFormat);
    std::vfprintf(g_pLog, pFormat, arguments);
    va_end(arguments);
    std::fputc('\n', g_pLog);
    // The last lines matter most when the game crashes.
    std::fflush(g_pLog);
  }

  // --------------------------------------------------------------------------------------------------------------
  // Loading Remix

  HMODULE g_real = nullptr;
  std::once_flag g_initialized;

  std::wstring getProxyFolder() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&getProxyFolder), &self);
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(self, path, MAX_PATH);
    const std::wstring file = path;
    return file.substr(0, file.find_last_of(L"\\/") + 1);
  }

  HMODULE getSystemModule() {
    static const HMODULE s_module = [] {
      wchar_t folder[MAX_PATH] = {};
      GetSystemDirectoryW(folder, MAX_PATH);
      // The full path, because "d3d9.dll" alone would find this file again.
      return LoadLibraryW((std::wstring(folder) + L"\\d3d9.dll").c_str());
    }();
    return s_module;
  }

  void initialize() {
    g_folder = getProxyFolder();
    g_pLog = _wfopen((g_folder + L"d3d9_proxy.log").c_str(), L"w");

    g_real = LoadLibraryW((g_folder + L"d3d9_remix.dll").c_str());
    if (g_real) {
      writeLog("Loaded d3d9_remix.dll");
    } else {
      writeLog("d3d9_remix.dll was not loaded (error %lu), so the game runs without Remix", GetLastError());
      g_real = getSystemModule();
    }

    std::ifstream names(g_folder + L"shader_names.txt");
    if (names) {
      for (const std::string& message : g_names.load(names)) {
        writeLog("shader_names.txt, %s", message.c_str());
      }
    } else {
      writeLog("There is no shader_names.txt, so shaders without a constant table stay as they are");
    }

    const std::wstring dumpFolder = g_folder + L"shader_dump";
    const DWORD attributes = GetFileAttributesW(dumpFolder.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
      g_dumpFolder = dumpFolder + L"\\";
      writeLog("Writing the bytecode of every shader to shader_dump");
    }
  }

  // Returns a function of the DLL behind the proxy, or of the system's d3d9.dll if that DLL does not have it.
  // The first call loads the DLL. DllMain must not do it, because it runs while Windows holds the loader lock.
  template<typename Function>
  Function* getRealFunction(const char* pName) {
    std::call_once(g_initialized, initialize);
    FARPROC function = g_real ? GetProcAddress(g_real, pName) : nullptr;
    if (function == nullptr && getSystemModule()) {
      function = GetProcAddress(getSystemModule(), pName);
    }
    return reinterpret_cast<Function*>(function);
  }

  // --------------------------------------------------------------------------------------------------------------
  // Shaders

  void dumpShader(bool pixelShader, uint64_t hash, const uint32_t* pCode, size_t tokenCount) {
    wchar_t name[32];
    swprintf(name, 32, L"%ls_%016llx.bin", pixelShader ? L"ps" : L"vs", static_cast<unsigned long long>(hash));
    if (FILE* pFile = _wfopen((g_dumpFolder + name).c_str(), L"wb")) {
      std::fwrite(pCode, sizeof(uint32_t), tokenCount, pFile);
      std::fclose(pFile);
    }
  }

  struct PreparedShader {
    // The game's bytecode, or namedCode.
    const DWORD* pCode = nullptr;
    std::vector<uint32_t> namedCode;
    uint64_t hash = 0;
    bool named = false;
  };

  // Adds the constant table if the shader has none and its names are known.
  PreparedShader prepareShader(bool pixelShader, const DWORD* pFunction) {
    PreparedShader shader;
    shader.pCode = pFunction;
    if (pFunction == nullptr) {
      return shader;
    }

    const uint32_t* pCode = reinterpret_cast<const uint32_t*>(pFunction);
    const size_t tokenCount = proxy::getShaderLength(pCode, kMaxShaderTokens);
    if (tokenCount == 0) {
      return shader;
    }

    // The same hash that Remix logs, taken over the whole bytecode. A constant table changes it.
    shader.hash = XXH3_64bits(pCode, tokenCount * sizeof(uint32_t));
    shader.named = proxy::hasConstantTable(pCode, tokenCount);

    std::lock_guard lock(g_mutex);
    const char* pStage = pixelShader ? "pixel" : "vertex";
    const uint32_t major = (pCode[0] >> 8) & 0xff;
    const uint32_t minor = pCode[0] & 0xff;
    const unsigned long long gameHash = shader.hash;

    if (!g_dumpFolder.empty()) {
      dumpShader(pixelShader, shader.hash, pCode, tokenCount);
    }

    if (shader.named) {
      writeLog("%s shader %016llx, model %u.%u: has a constant table", pStage, gameHash, major, minor);
      return shader;
    }

    const std::vector<proxy::ShaderConstant>* pConstants = g_names.find(pixelShader, shader.hash);
    if (pConstants) {
      shader.namedCode = proxy::addConstantTable(pCode, tokenCount, *pConstants);
    }
    if (shader.namedCode.empty()) {
      writeLog("%s shader %016llx, model %u.%u: no constant table, %s", pStage, gameHash, major, minor,
          pConstants ? "and none can be added" : "and no names for it");
      return shader;
    }

    shader.pCode = reinterpret_cast<const DWORD*>(shader.namedCode.data());
    shader.named = true;
    writeLog("%s shader %016llx, model %u.%u: added a constant table (%zu constants), Remix logs it as %016llx", pStage, gameHash,
        major, minor, pConstants->size(),
        static_cast<unsigned long long>(XXH3_64bits(shader.namedCode.data(), shader.namedCode.size() * sizeof(uint32_t))));
    return shader;
  }

  // --------------------------------------------------------------------------------------------------------------
  // Report

  // Counts by SetVertexShader, so a vertex shader that a state block sets is counted under the one before it.
  void countDraw(bool userMemory) {
    std::lock_guard lock(g_mutex);
    ++g_counts.draws;
    if (userMemory) {
      ++g_counts.drawsFromUserMemory;
    }
    if (g_pBoundVertexShader) {
      ++g_pBoundVertexShader->draws;
    } else {
      ++g_counts.drawsWithoutVertexShader;
    }
  }

  void countFrame() {
    std::lock_guard lock(g_mutex);
    if (++g_counts.frames < kFramesPerReport) {
      return;
    }

    const double frames = g_counts.frames;
    writeLog("Last %u frames: %.1f draws per frame, %.1f of them without a vertex shader and %.1f from user memory", g_counts.frames,
        g_counts.draws / frames, g_counts.drawsWithoutVertexShader / frames, g_counts.drawsFromUserMemory / frames);

    std::vector<VertexShader*> shaders;
    for (auto& entry : g_vertexShaders) {
      if (entry.second.draws > 0) {
        shaders.push_back(&entry.second);
      }
    }
    std::sort(shaders.begin(), shaders.end(), [](const VertexShader* pA, const VertexShader* pB) { return pA->draws > pB->draws; });

    for (size_t i = 0; i < shaders.size(); ++i) {
      if (i < kShadersPerReport) {
        writeLog("  vertex shader %016llx: %.1f draws per frame%s", static_cast<unsigned long long>(shaders[i]->hash),
            shaders[i]->draws / frames, shaders[i]->named ? "" : ", no names");
      }
      shaders[i]->draws = 0;
    }
    if (shaders.size() > kShadersPerReport) {
      writeLog("  and %zu more", shaders.size() - kShadersPerReport);
    }
    g_counts = {};
  }

  // --------------------------------------------------------------------------------------------------------------
  // Hooks

  // The functions the hooks replaced. One set is enough while all devices of the game come from the same DLL.
  decltype(IDirect3D9ExVtbl::CreateDevice) g_pCreateDevice;
  decltype(IDirect3D9ExVtbl::CreateDeviceEx) g_pCreateDeviceEx;
  decltype(IDirect3DDevice9ExVtbl::Present) g_pPresent;
  decltype(IDirect3DDevice9ExVtbl::PresentEx) g_pPresentEx;
  decltype(IDirect3DDevice9ExVtbl::CreateVertexShader) g_pCreateVertexShader;
  decltype(IDirect3DDevice9ExVtbl::CreatePixelShader) g_pCreatePixelShader;
  decltype(IDirect3DDevice9ExVtbl::SetVertexShader) g_pSetVertexShader;
  decltype(IDirect3DDevice9ExVtbl::DrawPrimitive) g_pDrawPrimitive;
  decltype(IDirect3DDevice9ExVtbl::DrawIndexedPrimitive) g_pDrawIndexedPrimitive;
  decltype(IDirect3DDevice9ExVtbl::DrawPrimitiveUP) g_pDrawPrimitiveUP;
  decltype(IDirect3DDevice9ExVtbl::DrawIndexedPrimitiveUP) g_pDrawIndexedPrimitiveUP;

  // Replaces a function in an interface's table, which all objects of the class share.
  template<typename Function>
  void hook(Function& slot, Function replacement, Function& original) {
    if (slot == replacement) {
      return;
    }
    DWORD protection = 0;
    VirtualProtect(&slot, sizeof(slot), PAGE_EXECUTE_READWRITE, &protection);
    original = slot;
    slot = replacement;
    VirtualProtect(&slot, sizeof(slot), protection, &protection);
  }

  HRESULT STDMETHODCALLTYPE hookPresent(IDirect3DDevice9Ex* pDevice, const RECT* pSource, const RECT* pDestination, HWND window,
                                        const RGNDATA* pDirtyRegion) {
    countFrame();
    return g_pPresent(pDevice, pSource, pDestination, window, pDirtyRegion);
  }

  HRESULT STDMETHODCALLTYPE hookPresentEx(IDirect3DDevice9Ex* pDevice, const RECT* pSource, const RECT* pDestination, HWND window,
                                          const RGNDATA* pDirtyRegion, DWORD flags) {
    countFrame();
    return g_pPresentEx(pDevice, pSource, pDestination, window, pDirtyRegion, flags);
  }

  HRESULT STDMETHODCALLTYPE hookCreateVertexShader(IDirect3DDevice9Ex* pDevice, const DWORD* pFunction,
                                                   IDirect3DVertexShader9** ppShader) {
    const PreparedShader shader = prepareShader(false, pFunction);
    const HRESULT result = g_pCreateVertexShader(pDevice, shader.pCode, ppShader);
    if (SUCCEEDED(result) && ppShader) {
      std::lock_guard lock(g_mutex);
      g_vertexShaders[*ppShader] = { shader.hash, shader.named, 0 };
    }
    return result;
  }

  HRESULT STDMETHODCALLTYPE hookCreatePixelShader(IDirect3DDevice9Ex* pDevice, const DWORD* pFunction,
                                                  IDirect3DPixelShader9** ppShader) {
    const PreparedShader shader = prepareShader(true, pFunction);
    return g_pCreatePixelShader(pDevice, shader.pCode, ppShader);
  }

  HRESULT STDMETHODCALLTYPE hookSetVertexShader(IDirect3DDevice9Ex* pDevice, IDirect3DVertexShader9* pShader) {
    {
      std::lock_guard lock(g_mutex);
      const auto entry = g_vertexShaders.find(pShader);
      g_pBoundVertexShader = entry != g_vertexShaders.end() ? &entry->second : nullptr;
    }
    return g_pSetVertexShader(pDevice, pShader);
  }

  HRESULT STDMETHODCALLTYPE hookDrawPrimitive(IDirect3DDevice9Ex* pDevice, D3DPRIMITIVETYPE type, UINT startVertex,
                                              UINT primitiveCount) {
    countDraw(false);
    return g_pDrawPrimitive(pDevice, type, startVertex, primitiveCount);
  }

  HRESULT STDMETHODCALLTYPE hookDrawIndexedPrimitive(IDirect3DDevice9Ex* pDevice, D3DPRIMITIVETYPE type, INT baseVertex,
                                                     UINT minVertex, UINT vertexCount, UINT startIndex, UINT primitiveCount) {
    countDraw(false);
    return g_pDrawIndexedPrimitive(pDevice, type, baseVertex, minVertex, vertexCount, startIndex, primitiveCount);
  }

  HRESULT STDMETHODCALLTYPE hookDrawPrimitiveUP(IDirect3DDevice9Ex* pDevice, D3DPRIMITIVETYPE type, UINT primitiveCount,
                                                const void* pVertices, UINT stride) {
    countDraw(true);
    return g_pDrawPrimitiveUP(pDevice, type, primitiveCount, pVertices, stride);
  }

  HRESULT STDMETHODCALLTYPE hookDrawIndexedPrimitiveUP(IDirect3DDevice9Ex* pDevice, D3DPRIMITIVETYPE type, UINT minVertex,
                                                       UINT vertexCount, UINT primitiveCount, const void* pIndices,
                                                       D3DFORMAT indexFormat, const void* pVertices, UINT stride) {
    countDraw(true);
    return g_pDrawIndexedPrimitiveUP(pDevice, type, minVertex, vertexCount, primitiveCount, pIndices, indexFormat, pVertices, stride);
  }

  void onDeviceCreated(HRESULT result, DWORD flags, IDirect3DDevice9Ex* pDevice, bool extended) {
    std::lock_guard lock(g_mutex);
    const char* pProcessing = (flags & D3DCREATE_HARDWARE_VERTEXPROCESSING) ? "hardware"
                            : (flags & D3DCREATE_MIXED_VERTEXPROCESSING) ? "mixed"
                            : "software";
    writeLog("CreateDevice%s returned %08lx, %s vertex processing", extended ? "Ex" : "", result, pProcessing);
    if (FAILED(result)) {
      return;
    }

    IDirect3DDevice9ExVtbl* pTable = pDevice->lpVtbl;
    hook(pTable->Present, &hookPresent, g_pPresent);
    hook(pTable->CreateVertexShader, &hookCreateVertexShader, g_pCreateVertexShader);
    hook(pTable->CreatePixelShader, &hookCreatePixelShader, g_pCreatePixelShader);
    hook(pTable->SetVertexShader, &hookSetVertexShader, g_pSetVertexShader);
    hook(pTable->DrawPrimitive, &hookDrawPrimitive, g_pDrawPrimitive);
    hook(pTable->DrawIndexedPrimitive, &hookDrawIndexedPrimitive, g_pDrawIndexedPrimitive);
    hook(pTable->DrawPrimitiveUP, &hookDrawPrimitiveUP, g_pDrawPrimitiveUP);
    hook(pTable->DrawIndexedPrimitiveUP, &hookDrawIndexedPrimitiveUP, g_pDrawIndexedPrimitiveUP);
    // Only the table of an extended device has this function.
    if (extended) {
      hook(pTable->PresentEx, &hookPresentEx, g_pPresentEx);
    }
  }

  HRESULT STDMETHODCALLTYPE hookCreateDevice(IDirect3D9Ex* pDirect3D, UINT adapter, D3DDEVTYPE type, HWND window, DWORD flags,
                                             D3DPRESENT_PARAMETERS* pParameters, IDirect3DDevice9** ppDevice) {
    const HRESULT result = g_pCreateDevice(pDirect3D, adapter, type, window, flags, pParameters, ppDevice);
    onDeviceCreated(result, flags, ppDevice ? reinterpret_cast<IDirect3DDevice9Ex*>(*ppDevice) : nullptr, false);
    return result;
  }

  HRESULT STDMETHODCALLTYPE hookCreateDeviceEx(IDirect3D9Ex* pDirect3D, UINT adapter, D3DDEVTYPE type, HWND window, DWORD flags,
                                               D3DPRESENT_PARAMETERS* pParameters, D3DDISPLAYMODEEX* pMode,
                                               IDirect3DDevice9Ex** ppDevice) {
    const HRESULT result = g_pCreateDeviceEx(pDirect3D, adapter, type, window, flags, pParameters, pMode, ppDevice);
    onDeviceCreated(result, flags, ppDevice ? *ppDevice : nullptr, true);
    return result;
  }

}

// ----------------------------------------------------------------------------------------------------------------
// Exports, listed in d3d9.def

extern "C" {

  IDirect3D9* WINAPI Direct3DCreate9(UINT version) {
    const auto pReal = getRealFunction<decltype(Direct3DCreate9)>("Direct3DCreate9");
    IDirect3D9* pDirect3D = pReal ? pReal(version) : nullptr;
    if (pDirect3D) {
      std::lock_guard lock(g_mutex);
      // IDirect3D9Ex starts with the functions of IDirect3D9.
      hook(reinterpret_cast<IDirect3D9Ex*>(pDirect3D)->lpVtbl->CreateDevice, &hookCreateDevice, g_pCreateDevice);
    }
    return pDirect3D;
  }

  HRESULT WINAPI Direct3DCreate9Ex(UINT version, IDirect3D9Ex** ppDirect3D) {
    const auto pReal = getRealFunction<decltype(Direct3DCreate9Ex)>("Direct3DCreate9Ex");
    const HRESULT result = pReal ? pReal(version, ppDirect3D) : D3DERR_NOTAVAILABLE;
    if (SUCCEEDED(result)) {
      std::lock_guard lock(g_mutex);
      hook((*ppDirect3D)->lpVtbl->CreateDevice, &hookCreateDevice, g_pCreateDevice);
      hook((*ppDirect3D)->lpVtbl->CreateDeviceEx, &hookCreateDeviceEx, g_pCreateDeviceEx);
    }
    return result;
  }

  int WINAPI D3DPERF_BeginEvent(D3DCOLOR color, LPCWSTR pName) {
    static const auto pReal = getRealFunction<decltype(D3DPERF_BeginEvent)>("D3DPERF_BeginEvent");
    return pReal ? pReal(color, pName) : -1;
  }

  int WINAPI D3DPERF_EndEvent() {
    static const auto pReal = getRealFunction<decltype(D3DPERF_EndEvent)>("D3DPERF_EndEvent");
    return pReal ? pReal() : -1;
  }

  void WINAPI D3DPERF_SetMarker(D3DCOLOR color, LPCWSTR pName) {
    static const auto pReal = getRealFunction<decltype(D3DPERF_SetMarker)>("D3DPERF_SetMarker");
    if (pReal) {
      pReal(color, pName);
    }
  }

  void WINAPI D3DPERF_SetRegion(D3DCOLOR color, LPCWSTR pName) {
    static const auto pReal = getRealFunction<decltype(D3DPERF_SetRegion)>("D3DPERF_SetRegion");
    if (pReal) {
      pReal(color, pName);
    }
  }

  BOOL WINAPI D3DPERF_QueryRepeatFrame() {
    static const auto pReal = getRealFunction<decltype(D3DPERF_QueryRepeatFrame)>("D3DPERF_QueryRepeatFrame");
    return pReal ? pReal() : FALSE;
  }

  void WINAPI D3DPERF_SetOptions(DWORD options) {
    static const auto pReal = getRealFunction<decltype(D3DPERF_SetOptions)>("D3DPERF_SetOptions");
    if (pReal) {
      pReal(options);
    }
  }

  DWORD WINAPI D3DPERF_GetStatus() {
    static const auto pReal = getRealFunction<decltype(D3DPERF_GetStatus)>("D3DPERF_GetStatus");
    return pReal ? pReal() : 0;
  }

  // The next three are in the system's d3d9.dll but not in its header. D3DX uses the validator.

  void WINAPI DebugSetLevel() {
    static const auto pReal = getRealFunction<decltype(DebugSetLevel)>("DebugSetLevel");
    if (pReal) {
      pReal();
    }
  }

  void WINAPI DebugSetMute() {
    static const auto pReal = getRealFunction<decltype(DebugSetMute)>("DebugSetMute");
    if (pReal) {
      pReal();
    }
  }

  void* WINAPI Direct3DShaderValidatorCreate9() {
    static const auto pReal = getRealFunction<decltype(Direct3DShaderValidatorCreate9)>("Direct3DShaderValidatorCreate9");
    return pReal ? pReal() : nullptr;
  }

  // A plugin that uses the Remix API through the bridge looks for these two in d3d9.dll (bridge_remix_api.h).

  int WINAPI remixapi_InitializeLibrary(const void* pInfo, void* pInterface) {
    static const auto pReal = getRealFunction<decltype(remixapi_InitializeLibrary)>("remixapi_InitializeLibrary");
    return pReal ? pReal(pInfo, pInterface) : kRemixApiNotFound;
  }

  int WINAPI remixapi_RegisterCallbacks(void* pBeginScene, void* pEndScene, void* pPresent) {
    static const auto pReal = getRealFunction<decltype(remixapi_RegisterCallbacks)>("remixapi_RegisterCallbacks");
    return pReal ? pReal(pBeginScene, pEndScene, pPresent) : kRemixApiNotFound;
  }

}
