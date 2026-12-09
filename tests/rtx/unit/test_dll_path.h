/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#pragma once

#include <windows.h>

#include <filesystem>
#include <string>

// The path of a DLL a unit test loads (d3d9.dll, a USD plugin), so the test also runs without its arguments, for
// example started by hand or by a runner that does not read meson's test list. In order:
// - argv[index], as `meson test` passes it;
// - the module of the same file name already loaded in this process (a test linked with d3d9.dll);
// - builtPath, the target's path in the build tree, which tests/rtx/unit/meson.build compiles in, if it exists;
// - the file of the same name next to the test executable.
// Returns builtPath when none of them is found, so the caller's load fails with that path in its message.
namespace test_dll_path {
  inline std::string find(int argc, const char* const* argv, int index, const char* builtPath) {
    if (index < argc && argv[index] != nullptr && argv[index][0] != '\0') {
      return argv[index];
    }
    const std::filesystem::path built(builtPath);
    const std::string fileName = built.filename().string();

    char path[MAX_PATH];
    if (HMODULE loaded = GetModuleHandleA(fileName.c_str())) {
      const DWORD length = GetModuleFileNameA(loaded, path, MAX_PATH);
      if (length > 0 && length < MAX_PATH) {
        return path;
      }
    }

    std::error_code error;
    if (std::filesystem::exists(built, error)) {
      return built.string();
    }

    const DWORD length = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
      const std::filesystem::path besideTest = std::filesystem::path(path).parent_path() / fileName;
      if (std::filesystem::exists(besideTest, error)) {
        return besideTest.string();
      }
    }
    return built.string();
  }
}
