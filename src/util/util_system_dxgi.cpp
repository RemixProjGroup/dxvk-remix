#include <array>
#include <string>

#include "util_system_dxgi.h"
#include "util_string.h"
#include "./log/log.h"

namespace dxvk {

  const SystemDxgi& getSystemDxgi() {
    static const SystemDxgi exports = [] {
      SystemDxgi result;

      std::array<wchar_t, MAX_PATH> systemDir = { };
      const UINT length = ::GetSystemDirectoryW(systemDir.data(), static_cast<UINT>(systemDir.size()));

      if (length == 0 || length >= systemDir.size()) {
        Logger::err("System DXGI: GetSystemDirectoryW failed");
        return result;
      }

      // The full path keeps an already loaded dxgi.dll of the same name, the game folder's forwarder, from being returned.
      // LOAD_LIBRARY_SEARCH_SYSTEM32 makes its dependencies come from System32 too.
      const std::wstring path = std::wstring(systemDir.data(), length) + L"\\dxgi.dll";
      const HMODULE module = ::LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);

      if (module == nullptr) {
        Logger::err(str::format("System DXGI: loading dxgi.dll from System32 failed, error ", ::GetLastError()));
        return result;
      }

      result.createFactory = reinterpret_cast<decltype(result.createFactory)>(::GetProcAddress(module, "CreateDXGIFactory"));
      result.createFactory1 = reinterpret_cast<decltype(result.createFactory1)>(::GetProcAddress(module, "CreateDXGIFactory1"));
      result.createFactory2 = reinterpret_cast<decltype(result.createFactory2)>(::GetProcAddress(module, "CreateDXGIFactory2"));
      return result;
    }();

    return exports;
  }

}
