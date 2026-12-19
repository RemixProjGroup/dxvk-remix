#include <array>
#include <atomic>
#include <string>

#include "dxgi_factory.h"
#include "dxgi_include.h"

#include "../dxvk/dxvk_instance.h"

namespace dxvk {
  
  // Defined for the whole unified module in d3d9_main.cpp; see there.
  
  // Creates the factory with the system DXGI, loaded by its full path so that the
  // game folder's dxgi.dll, which forwards to this module, is not picked again.
  HRESULT createSystemDxgiFactory(UINT Flags, REFIID riid, void **ppFactory) {
    using PFN_CreateFactory2 = HRESULT (__stdcall*)(UINT, REFIID, void**);

    static const PFN_CreateFactory2 pCreateFactory2 = [] () -> PFN_CreateFactory2 {
      std::array<wchar_t, MAX_PATH> systemDir = { };
      const UINT length = ::GetSystemDirectoryW(systemDir.data(), static_cast<UINT>(systemDir.size()));

      if (length == 0 || length >= systemDir.size()) {
        return nullptr;
      }

      const std::wstring path = std::wstring(systemDir.data(), length) + L"\\dxgi.dll";
      const HMODULE module = ::LoadLibraryW(path.c_str());

      if (module == nullptr) {
        return nullptr;
      }

      return reinterpret_cast<PFN_CreateFactory2>(::GetProcAddress(module, "CreateDXGIFactory2"));
    }();

    if (pCreateFactory2 == nullptr) {
      return E_FAIL;
    }

    return pCreateFactory2(Flags, riid, ppFactory);
  }

  HRESULT createDxgiFactory(UINT Flags, REFIID riid, void **ppFactory) {
    // A Vulkan layer or driver can ask for DXGI while the shared Vulkan instance is still
    // being created on this thread, such as from inside vkEnumeratePhysicalDevices.
    // The DXVK factory would wait for that instance forever, so the system DXGI serves the call.
    if (DxvkInstance::isBuildingSharedInstance()) {
      static std::atomic<bool> logged = { false };

      if (!logged.exchange(true)) {
        Logger::warn("CreateDXGIFactory: called while the Vulkan instance is being created (by a Vulkan layer or driver), using the system DXGI for this call");
      }

      return createSystemDxgiFactory(Flags, riid, ppFactory);
    }

    try {
      Com<DxgiFactory> factory = new DxgiFactory(Flags);
      HRESULT hr = factory->QueryInterface(riid, ppFactory);

      if (FAILED(hr))
        return hr;
      
      return S_OK;
    } catch (const DxvkError& e) {
      Logger::err(e.message());
      return E_FAIL;
    }
  }
}

extern "C" {
  DLLEXPORT HRESULT __stdcall CreateDXGIFactory2(UINT Flags, REFIID riid, void **ppFactory) {
    dxvk::Logger::warn("CreateDXGIFactory2: Ignoring flags");
    return dxvk::createDxgiFactory(Flags, riid, ppFactory);
  }

  DLLEXPORT HRESULT __stdcall CreateDXGIFactory1(REFIID riid, void **ppFactory) {
    return dxvk::createDxgiFactory(0, riid, ppFactory);
  }
  
  DLLEXPORT HRESULT __stdcall CreateDXGIFactory(REFIID riid, void **ppFactory) {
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