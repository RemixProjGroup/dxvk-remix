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

#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

#include <windows.h>

namespace dxvk::image_clipboard {

  constexpr uint32_t kOpenAttempts = 40;
  constexpr DWORD kOpenRetryMilliseconds = 50;

  enum class Result {
    Copied,
    // Another program kept the clipboard open all the time.
    Busy,
    Failed,
  };

  // Returns the CF_DIB content of an image: a header and bottom-up rows that are padded to 4 bytes.
  // The pixels are 24-bit BGR, top-down and without padding.
  inline std::vector<uint8_t> makeDib(uint32_t width, uint32_t height, const uint8_t* pPixels) {
    const size_t rowSize = size_t(width) * 3;
    const size_t paddedRowSize = (rowSize + 3) & ~size_t(3);

    BITMAPINFOHEADER header {};
    header.biSize = sizeof(header);
    header.biWidth = LONG(width);
    header.biHeight = LONG(height);
    header.biPlanes = 1;
    header.biBitCount = 24;
    header.biCompression = BI_RGB;
    header.biSizeImage = DWORD(paddedRowSize * height);

    std::vector<uint8_t> dib(sizeof(header) + paddedRowSize * height);
    std::memcpy(dib.data(), &header, sizeof(header));
    for (uint32_t y = 0; y < height; ++y) {
      std::memcpy(&dib[sizeof(header) + paddedRowSize * y], pPixels + rowSize * (height - 1 - y), rowSize);
    }
    return dib;
  }

  // Hands a copy of the data to the open clipboard, which then owns it.
  inline bool setData(UINT format, const std::vector<uint8_t>& data) {
    if (format == 0 || data.empty()) {
      return false;
    }
    const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, data.size());
    if (memory == nullptr) {
      return false;
    }
    void* pMemory = GlobalLock(memory);
    if (pMemory != nullptr) {
      std::memcpy(pMemory, data.data(), data.size());
      GlobalUnlock(memory);
      if (SetClipboardData(format, memory) != nullptr) {
        return true;
      }
    }
    GlobalFree(memory);
    return false;
  }

  // Replaces the content of the clipboard with an image, as the registered "PNG" format and as CF_DIB.
  // The PNG may be empty. It waits for up to two seconds while another program holds the clipboard, or until
  // stopping is set, so it does not belong on a render thread.
  inline Result copy(const std::vector<uint8_t>& dib, const std::vector<uint8_t>& png, const std::atomic<bool>& stopping) {
    // The clipboard needs an owner window of this thread. The content stays when the window is destroyed, so no
    // messages have to be handled.
    const HWND window = CreateWindowExW(0, L"STATIC", L"Remix Clipboard", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (window == nullptr) {
      return Result::Failed;
    }

    bool isOpen = OpenClipboard(window) != FALSE;
    for (uint32_t attempt = 1; !isOpen && attempt < kOpenAttempts && !stopping; ++attempt) {
      Sleep(kOpenRetryMilliseconds);
      isOpen = OpenClipboard(window) != FALSE;
    }

    Result result = Result::Busy;
    if (isOpen) {
      result = Result::Failed;
      if (EmptyClipboard()) {
        // Programs take the first format that they know, and some only know one of the two.
        const bool hasPng = setData(RegisterClipboardFormatW(L"PNG"), png);
        const bool hasDib = setData(CF_DIB, dib);
        if (hasPng || hasDib) {
          result = Result::Copied;
        }
      }
      CloseClipboard();
    }
    DestroyWindow(window);
    return result;
  }

}
