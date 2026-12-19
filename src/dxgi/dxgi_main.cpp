#include <atomic>

#include "dxgi_factory.h"
#include "dxgi_include.h"

#include "../dxvk/dxvk_instance.h"
#include "../util/util_system_dxgi.h"

namespace dxvk {
  
  // Defined for the whole unified module in d3d9_main.cpp; see there.

  namespace {
    // Graphics drivers set this flag when they create a DXGI factory for their own use.
    constexpr UINT kDriverInternalFactoryFlag = 0x80000000u;

    // Returns true when the call must go to the system DXGI instead of a DXVK factory.
    bool useSystemDxgi(UINT flags) {
      // A Vulkan layer or driver can ask for DXGI while the shared Vulkan instance is still
      // being created on this thread, such as from inside vkCreateInstance or vkEnumeratePhysicalDevices.
      // The DXVK factory would wait for that instance forever.
      if (DxvkInstance::isBuildingSharedInstance()) {
        static std::atomic<bool> logged = { false };

        if (!logged.exchange(true)) {
          Logger::warn("CreateDXGIFactory: called while the Vulkan instance is being created (by a Vulkan layer or driver), using the system DXGI for this call");
        }

        return true;
      }

      if (flags & kDriverInternalFactoryFlag) {
        static std::atomic<bool> logged = { false };

        if (!logged.exchange(true)) {
          Logger::warn("CreateDXGIFactory2: called with the driver-internal flag 0x80000000, using the system DXGI for such calls");
        }

        return true;
      }

      return false;
    }

    template<typename Fn, typename... Args>
    HRESULT callSystemDxgi(Fn pCreate, Args... args) {
      if (pCreate == nullptr) {
        return E_FAIL;
      }

      return pCreate(args...);
    }
  }

  HRESULT createDxgiFactory(UINT Flags, REFIID riid, void **ppFactory) {
    try {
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
    if (dxvk::useSystemDxgi(Flags)) {
      return dxvk::callSystemDxgi(dxvk::getSystemDxgi().createFactory2, Flags, riid, ppFactory);
    }

    dxvk::Logger::warn("CreateDXGIFactory2: Ignoring flags");
    return dxvk::createDxgiFactory(Flags, riid, ppFactory);
  }

  DLLEXPORT HRESULT __stdcall CreateDXGIFactory1(REFIID riid, void **ppFactory) {
    if (dxvk::useSystemDxgi(0)) {
      return dxvk::callSystemDxgi(dxvk::getSystemDxgi().createFactory1, riid, ppFactory);
    }

    return dxvk::createDxgiFactory(0, riid, ppFactory);
  }
  
  DLLEXPORT HRESULT __stdcall CreateDXGIFactory(REFIID riid, void **ppFactory) {
    if (dxvk::useSystemDxgi(0)) {
      return dxvk::callSystemDxgi(dxvk::getSystemDxgi().createFactory, riid, ppFactory);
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