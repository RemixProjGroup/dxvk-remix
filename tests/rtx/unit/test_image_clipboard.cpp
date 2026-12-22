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
// The clipboard copy of screenshots (rtx_image_clipboard.h).
// "copy" and "check" as the argument use the real clipboard and replace its content. Two runs in a row show that the
// image outlives the program. Without an argument the test leaves the clipboard alone.

#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_image_clipboard.h"

#pragma comment(lib, "user32")
#pragma comment(lib, "gdi32")

namespace {
  using namespace dxvk;

  constexpr uint32_t kWidth = 5;
  constexpr uint32_t kHeight = 3;

  int g_checks = 0;
  int g_failures = 0;

  void expect(bool condition, const char* what) {
    ++g_checks;
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  // Every byte of the image is different.
  std::vector<uint8_t> makePixels() {
    std::vector<uint8_t> pixels(kWidth * kHeight * 3);
    for (size_t i = 0; i < pixels.size(); ++i) {
      pixels[i] = uint8_t(i + 1);
    }
    return pixels;
  }

  const std::vector<uint8_t> kPng { 0x89, 'P', 'N', 'G', 1, 2, 3 };

  void testDib() {
    const std::vector<uint8_t> pixels = makePixels();
    const std::vector<uint8_t> dib = image_clipboard::makeDib(kWidth, kHeight, pixels.data());

    BITMAPINFOHEADER header;
    expect(dib.size() == sizeof(header) + 16 * kHeight, "rows are padded to 4 bytes");
    std::memcpy(&header, dib.data(), sizeof(header));
    expect(header.biSize == sizeof(header) && header.biBitCount == 24 && header.biPlanes == 1 && header.biCompression == BI_RGB, "header");
    expect(header.biWidth == LONG(kWidth) && header.biHeight == LONG(kHeight), "a positive height means bottom-up rows");
    expect(header.biSizeImage == 16 * kHeight, "image size");
    for (uint32_t y = 0; y < kHeight; ++y) {
      expect(std::memcmp(&dib[sizeof(header) + 16 * y], &pixels[15 * (kHeight - 1 - y)], 15) == 0, "rows are bottom-up");
      expect(dib[sizeof(header) + 16 * y + 15] == 0, "the padding is zero");
    }
  }

  void copyToClipboard() {
    const std::vector<uint8_t> dib = image_clipboard::makeDib(kWidth, kHeight, makePixels().data());
    std::atomic<bool> stopping { false };

    // Another thread holds the clipboard for a while, as another program would.
    HANDLE held = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread holder([held] {
      const HWND window = CreateWindowExW(0, L"STATIC", L"Holder", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
      expect(OpenClipboard(window) != FALSE, "the other thread opens the clipboard");
      SetEvent(held);
      Sleep(300);
      CloseClipboard();
      DestroyWindow(window);
    });
    WaitForSingleObject(held, INFINITE);
    expect(OpenClipboard(nullptr) == FALSE, "the clipboard is held");
    std::thread copier([&] {
      expect(image_clipboard::copy(dib, kPng, stopping) == image_clipboard::Result::Copied, "the copy waits for the clipboard");
    });
    copier.join();
    holder.join();

    // A copy that never gets the clipboard gives up.
    expect(OpenClipboard(nullptr) != FALSE, "open the clipboard");
    std::thread refused([&] {
      const DWORD start = GetTickCount();
      expect(image_clipboard::copy(dib, kPng, stopping) == image_clipboard::Result::Busy, "the copy gives up");
      expect(GetTickCount() - start < 4000, "the copy gives up soon");
      stopping = true;
      const DWORD restart = GetTickCount();
      expect(image_clipboard::copy(dib, kPng, stopping) == image_clipboard::Result::Busy, "the copy stops");
      expect(GetTickCount() - restart < 500, "the copy stops at once on shutdown");
    });
    refused.join();
    CloseClipboard();
  }

  void checkFormat(UINT format, const std::vector<uint8_t>& expected, const char* what) {
    const HANDLE memory = GetClipboardData(format);
    expect(memory != nullptr, what);
    if (memory != nullptr) {
      expect(GlobalSize(memory) >= expected.size() && std::memcmp(GlobalLock(memory), expected.data(), expected.size()) == 0, what);
      GlobalUnlock(memory);
    }
  }

  void checkClipboard() {
    expect(OpenClipboard(nullptr) != FALSE, "open the clipboard");
    checkFormat(CF_DIB, image_clipboard::makeDib(kWidth, kHeight, makePixels().data()), "the bitmap is on the clipboard");
    checkFormat(RegisterClipboardFormatW(L"PNG"), kPng, "the PNG is on the clipboard");
    expect(IsClipboardFormatAvailable(CF_BITMAP) != FALSE, "older programs get a bitmap");
    CloseClipboard();
  }
}

int main(int argc, char* argv[]) {
  const std::string mode = argc > 1 ? argv[1] : "";
  testDib();
  if (mode == "copy") {
    copyToClipboard();
  } else if (mode == "check") {
    checkClipboard();
  }
  std::printf("%d of %d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
