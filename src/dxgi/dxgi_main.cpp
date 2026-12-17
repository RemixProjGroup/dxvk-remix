#include <atomic>
#include <mutex>

#include "dxgi_factory.h"
#include "dxgi_include.h"

namespace dxvk {
  namespace {
    using PfnCreateDXGIFactory = HRESULT (WINAPI *)(REFIID, void**);
    using PfnCreateDXGIFactory2 = HRESULT (WINAPI *)(UINT, REFIID, void**);

    // Internal flag passed by graphics drivers querying the system DXGI runtime from inside Vulkan enumeration.
    constexpr UINT kDriverInternalFactoryFlag = 0x80000000u;

    struct SystemDxgiProcs {
      HMODULE module = nullptr;
      PfnCreateDXGIFactory createFactory = nullptr;
      PfnCreateDXGIFactory createFactory1 = nullptr;
      PfnCreateDXGIFactory2 createFactory2 = nullptr;
    };

    std::once_flag s_sysDxgiOnce;
    SystemDxgiProcs s_sysDxgi;
    thread_local uint32_t s_dxgiCreateDepth = 0;
    std::atomic<uint32_t> s_factoryInitInProgress { 0 };
    std::atomic<bool> s_factoryInitCompleted { false };

    const SystemDxgiProcs& systemDxgi() {
      std::call_once(s_sysDxgiOnce, []() {
        WCHAR sysDir[MAX_PATH] = {};
        if (!GetSystemDirectoryW(sysDir, MAX_PATH)) {
          return;
        }
        std::wstring path = std::wstring(sysDir) + L"\\dxgi.dll";
        s_sysDxgi.module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (s_sysDxgi.module != nullptr) {
          s_sysDxgi.createFactory = reinterpret_cast<PfnCreateDXGIFactory>(
            GetProcAddress(s_sysDxgi.module, "CreateDXGIFactory"));
          s_sysDxgi.createFactory1 = reinterpret_cast<PfnCreateDXGIFactory>(
            GetProcAddress(s_sysDxgi.module, "CreateDXGIFactory1"));
          s_sysDxgi.createFactory2 = reinterpret_cast<PfnCreateDXGIFactory2>(
            GetProcAddress(s_sysDxgi.module, "CreateDXGIFactory2"));
        }
      });
      return s_sysDxgi;
    }

    // Routes driver queries made while Vulkan enumerates physical devices to the system DXGI module.
    bool shouldBypassToSystemDxgi(UINT flags) {
      if (s_dxgiCreateDepth) {
        return true;
      }
      if (!s_factoryInitCompleted.load(std::memory_order_acquire) &&
          s_factoryInitInProgress.load(std::memory_order_acquire) > 0) {
        return true;
      }
      return (flags & kDriverInternalFactoryFlag) != 0;
    }

    class ScopedFactoryInitGuard {
    public:
      ScopedFactoryInitGuard() {
        ++s_dxgiCreateDepth;
        s_factoryInitInProgress.fetch_add(1, std::memory_order_acq_rel);
      }

      ~ScopedFactoryInitGuard() {
        s_factoryInitCompleted.store(true, std::memory_order_release);
        s_factoryInitInProgress.fetch_sub(1, std::memory_order_acq_rel);
        --s_dxgiCreateDepth;
      }
    };
  } // namespace
  
  // Defined for the whole unified module in d3d9_main.cpp; see there.
  
  HRESULT createDxgiFactory(UINT Flags, REFIID riid, void **ppFactory) {
    try {
      ScopedFactoryInitGuard guard;
      Com<DxgiFactory> factory = new DxgiFactory(Flags);
      HRESULT hr = factory->QueryInterface(riid, ppFactory);

      if (FAILED(hr)) {
        return hr;
      }
      
      return S_OK;
    } catch (const DxvkError& e) {
      Logger::err(e.message());
      return E_FAIL;
    }
  }
}

extern "C" {
  DLLEXPORT HRESULT __stdcall CreateDXGIFactory2(UINT Flags, REFIID riid, void **ppFactory) {
    if (dxvk::shouldBypassToSystemDxgi(Flags)) {
      const auto& sys = dxvk::systemDxgi();
      return sys.createFactory2 != nullptr ? sys.createFactory2(Flags, riid, ppFactory) : E_FAIL;
    }
    dxvk::Logger::warn("CreateDXGIFactory2: Ignoring flags");
    return dxvk::createDxgiFactory(Flags, riid, ppFactory);
  }

  DLLEXPORT HRESULT __stdcall CreateDXGIFactory1(REFIID riid, void **ppFactory) {
    if (dxvk::shouldBypassToSystemDxgi(0)) {
      const auto& sys = dxvk::systemDxgi();
      return sys.createFactory1 != nullptr ? sys.createFactory1(riid, ppFactory) : E_FAIL;
    }
    return dxvk::createDxgiFactory(0, riid, ppFactory);
  }
  
  DLLEXPORT HRESULT __stdcall CreateDXGIFactory(REFIID riid, void **ppFactory) {
    if (dxvk::shouldBypassToSystemDxgi(0)) {
      const auto& sys = dxvk::systemDxgi();
      return sys.createFactory != nullptr ? sys.createFactory(riid, ppFactory) : E_FAIL;
    }
    return dxvk::createDxgiFactory(0, riid, ppFactory);
  }

  DLLEXPORT HRESULT __stdcall DXGIDeclareAdapterRemovalSupport() {
    static bool enabled = false;

    if (std::exchange(enabled, true))
      return 0x887a0036; // DXGI_ERROR_ALREADY_EXISTS;

    dxvk::Logger::warn("DXGIDeclareAdapterRemovalSupport: Stub");
    return S_OK;
  }

  DLLEXPORT HRESULT __stdcall DXGIGetDebugInterface1(UINT Flags, REFIID riid, void **ppDebug) {
    static bool errorShown = false;

    if (!std::exchange(errorShown, true))
      dxvk::Logger::warn("DXGIGetDebugInterface1: Stub");

    return E_NOINTERFACE;
  }

}