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
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "rtx_camera_files.h"
#include "rtx_free_camera.h"
#include "../../util/log/log.h"
#include "../../util/util_env.h"
#include "../../util/util_string.h"

namespace dxvk::camera_files {

  namespace {
    constexpr uintmax_t kMaxFileSize = 64 * 1024 * 1024;

    std::filesystem::path folderPath() {
      // The bridge looks up the game's executable through a process snapshot, so the folder is looked up once.
      static const std::filesystem::path s_exeFolder = std::filesystem::path(str::tows(env::getExePath().c_str())).parent_path();
      const std::string& option = RtFreeCamera::folder();
      const std::filesystem::path path = option.empty() ? std::filesystem::path(L"CameraPaths") : std::filesystem::path(str::tows(option.c_str()));
      return (path.is_relative() ? s_exeFolder / path : path).lexically_normal();
    }

    std::filesystem::path filePath(const std::string& fileName) {
      return folderPath() / str::tows(fileName.c_str());
    }
  }

  std::string resolveFolder() {
    return str::fromws(folderPath().c_str());
  }

  std::vector<std::string> list(const wchar_t* extension) {
    std::vector<std::string> names;
    std::error_code error;
    for (std::filesystem::directory_iterator it(folderPath(), error), end; !error && it != end; it.increment(error)) {
      std::error_code typeError;
      if (it->path().extension() == extension && it->is_regular_file(typeError)) {
        names.push_back(str::fromws(it->path().stem().c_str()));
      }
    }
    std::sort(names.begin(), names.end());
    return names;
  }

  bool exists(const std::string& fileName) {
    std::error_code error;
    return std::filesystem::exists(filePath(fileName), error);
  }

  bool read(const std::string& fileName, std::string& text) {
    const std::filesystem::path path = filePath(fileName);
    std::error_code error;
    const uintmax_t size = std::filesystem::file_size(path, error);
    if (error || size > kMaxFileSize) {
      return false;
    }
    std::ifstream file(path, std::ios::binary);
    text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return file.good() || file.eof();
  }

  bool write(const std::string& fileName, const std::string& text) {
    const std::filesystem::path path = filePath(fileName);
    std::filesystem::path temporaryPath = path;
    temporaryPath += L".new";

    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    {
      std::ofstream file(temporaryPath, std::ios::binary | std::ios::trunc);
      file.write(text.data(), static_cast<std::streamsize>(text.size()));
      file.close();
      if (!file) {
        Logger::warn(str::format("[Free camera] could not write ", str::fromws(temporaryPath.c_str())));
        std::filesystem::remove(temporaryPath, error);
        return false;
      }
    }
    std::filesystem::rename(temporaryPath, path, error);
    if (error) {
      Logger::warn(str::format("[Free camera] could not replace ", str::fromws(path.c_str()), ": ", error.message()));
      std::filesystem::remove(temporaryPath, error);
      return false;
    }
    return true;
  }

  std::string cleanName(const std::string& name) {
    std::string result;
    for (const char c : name) {
      const bool isForbidden = static_cast<unsigned char>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos;
      result.push_back(isForbidden ? '_' : c);
    }
    // Windows drops dots and spaces at the end of a name.
    while (!result.empty() && (result.back() == '.' || result.back() == ' ')) {
      result.pop_back();
    }
    return result;
  }

}
