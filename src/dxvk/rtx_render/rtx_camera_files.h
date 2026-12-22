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

#include <string>
#include <vector>

// The free camera's files on disk. Names and paths are UTF-8.
namespace dxvk::camera_files {

  // Returns the folder rtx.freeCam.folder names, as an absolute path.
  std::string resolveFolder();

  // Returns the names of the files in the folder with this extension, sorted and without the extension.
  std::vector<std::string> list(const wchar_t* extension);

  bool exists(const std::string& fileName);

  // Returns false when the file does not exist or cannot be read.
  bool read(const std::string& fileName, std::string& text);

  // Replaces the file only once the new one is complete. Creates the folder when it is missing.
  bool write(const std::string& fileName, const std::string& text);

  // Returns the name without characters that a file name cannot hold.
  std::string cleanName(const std::string& name);

}
