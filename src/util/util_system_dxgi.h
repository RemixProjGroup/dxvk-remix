#pragma once

#include "./com/com_include.h"

namespace dxvk {

  // The factory exports of the system dxgi.dll.
  // A pointer is null when the module or the export could not be loaded.
  struct SystemDxgi {
    HRESULT (__stdcall* createFactory)(REFIID, void**) = nullptr;
    HRESULT (__stdcall* createFactory1)(REFIID, void**) = nullptr;
    HRESULT (__stdcall* createFactory2)(UINT, REFIID, void**) = nullptr;
  };

  // Loads dxgi.dll from System32 on the first call and returns its factory exports.
  // The game folder's dxgi.dll forwards to this module, so it must never be the one loaded here.
  // The first call loads a library, so it must not happen under the loader lock while another thread
  // waits for this function. DxvkInstance::getSharedInstance makes the first call before it creates the instance.
  const SystemDxgi& getSystemDxgi();

}
