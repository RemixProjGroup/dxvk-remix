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

// Checks the Remix API version rules in src/util/util_remix_api_version.h:
// - which client versions the runtime and the bridge client accept;
// - how much of remixapi_Interface InitializeLibrary writes for each accepted version;
// - which versions the bridge client keeps when several modules of one process initialise the API.

#include <cstdio>
#include <cstring>
#include <vector>

#define REMIX_WINAPI_NO_INCLUDE
#define REMIX_WINAPI_NO_LIBRARY_LOADER

#include "../../../src/util/util_remix_api_version.h"

namespace {
  using namespace remixapi_version;

  int g_failures = 0;
  constexpr uint64_t kRuntimeVersion = REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH);
  constexpr uint8_t kCanary = 0xCD;
  constexpr size_t kCanaryBytes = 64;

  // The 1.0 interface has 41 function pointers, and no later version may change that prefix.
  static_assert(kInterfaceSize1_0 == 41 * sizeof(void*), "The 1.0 interface prefix changed");

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  void testAccepted(uint64_t version, size_t clientBytes, const char* what) {
    check(isClientVersionCompatible(version, kRuntimeVersion), what);
    check(clientInterfaceSize(version) == clientBytes, what);

    // The copy InitializeLibrary makes must leave the bytes behind the client's interface untouched.
    const remixapi_Interface interf {};
    std::vector<uint8_t> buffer(sizeof(remixapi_Interface) + kCanaryBytes, kCanary);
    std::memcpy(buffer.data(), &interf, clientInterfaceSize(version));
    for (size_t i = clientBytes; i < buffer.size(); ++i) {
      if (buffer[i] != kCanary) {
        check(false, what);
        break;
      }
    }
  }

  void testRejected(uint64_t version, const char* what) {
    check(!isClientVersionCompatible(version, kRuntimeVersion), what);
  }

  void testVersions() {
    testAccepted(kRuntimeVersion, sizeof(remixapi_Interface), "a client at the runtime's version");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 0, 0), kInterfaceSize1_0, "a 1.0.0 client");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 0, 7), kInterfaceSize1_0, "a 1.0 client with a newer patch");
    testAccepted(REMIXAPI_VERSION_MAKE(0, 1000, 0), kInterfaceSize1_0, "a 0.1000.0 client");
    testAccepted(REMIXAPI_VERSION_MAKE(0, 1000, 1), kInterfaceSize1_0, "a 0.1000.1 client");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 1, 0), offsetof(remixapi_Interface, TakeIgnoredStructs) + sizeof(void*),
                 "a 1.1 client gets the discovery slots");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 2, 0), offsetof(remixapi_Interface, CreateMeshFromBuffers) + sizeof(void*),
                 "a 1.2 client gets the buffer mesh slots");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 3, 0), offsetof(remixapi_Interface, UpdateMeshFromBuffers) + sizeof(void*),
                 "a 1.3 client gets the deforming mesh slots");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 4, 0), offsetof(remixapi_Interface, DestroyInstances) + sizeof(void*),
                 "a 1.4 client gets the instance slots");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 5, 0), offsetof(remixapi_Interface, ImportD3D9TextureVNext) + sizeof(void*),
                 "a 1.5 client gets the D3D9 import slots");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 6, 0), offsetof(remixapi_Interface, ImportD3D9TextureVNext) + sizeof(void*),
                 "1.6 appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 7, 0), offsetof(remixapi_Interface, ImportD3D9TextureVNext) + sizeof(void*),
                 "1.7 appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 8, 0), offsetof(remixapi_Interface, ImportD3D9TextureVNext) + sizeof(void*),
                 "1.8 appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 9, 0), offsetof(remixapi_Interface, SetDistortionVolumes) + sizeof(void*),
                 "a 1.9 client gets the distortion volume slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 10, 0), offsetof(remixapi_Interface, SetDistortionVolumes) + sizeof(void*),
                 "1.10 appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 11, 0), offsetof(remixapi_Interface, SetDistortionVolumes) + sizeof(void*),
                 "1.11 appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 12, 0), offsetof(remixapi_Interface, SetDistortionVolumes) + sizeof(void*),
                 "1.12 appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 13, 0), offsetof(remixapi_Interface, SetDistortionVolumes) + sizeof(void*),
                 "1.13 appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 14, 0), offsetof(remixapi_Interface, SetDistortionVolumes) + sizeof(void*),
                 "1.14 (skipped) appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 15, 0), offsetof(remixapi_Interface, SetDistortionVolumes) + sizeof(void*),
                 "1.15 appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 16, 0), offsetof(remixapi_Interface, SetDistortionVolumes) + sizeof(void*),
                 "1.16 (reserved) appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 17, 0), offsetof(remixapi_Interface, DrawParticleBatch) + sizeof(void*),
                 "a 1.17 client gets the particle batch slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 18, 0), offsetof(remixapi_Interface, DrawParticleBatch) + sizeof(void*),
                 "1.18 (reserved) appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 19, 0), offsetof(remixapi_Interface, DrawParticleBatch) + sizeof(void*),
                 "1.19 appends no slot");
    testAccepted(REMIXAPI_VERSION_MAKE(1, 20, 0), offsetof(remixapi_Interface, DrawParticleBatch) + sizeof(void*),
                 "1.20 appends no slot");

    testRejected(REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR + 1, 0), "a client with a newer minor");
    testRejected(REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR + 1, 0, 0), "a client with a newer major");
    testRejected(REMIXAPI_VERSION_MAKE(0, 6, 4), "an NVIDIA 0.6.4 client");
    testRejected(REMIXAPI_VERSION_MAKE(0, 6, 12), "an NVIDIA 0.6.12 client");
    testRejected(REMIXAPI_VERSION_MAKE(0, 1003, 0), "a 0.1003.0 client from another fork");
  }

  // Two API clients in one process, as the bridge client records them (ClientVersionSet).
  void testClientVersionSet() {
    constexpr uint64_t kNew = REMIXAPI_VERSION_MAKE(1, 13, 0);
    constexpr uint64_t kOld = REMIXAPI_VERSION_MAKE(0, 1000, 1);
    constexpr uint64_t kOldest = REMIXAPI_VERSION_MAKE(0, 1000, 0);

    {
      ClientVersionSet set;
      check(!set.note(kNew), "a first caller is not older than anything");
      check(set.forwardingVersion() == kNew && set.layoutVersion() == kNew, "one caller: both versions are its own");
      check(!set.note(kNew), "the same caller again is not older");
      check(set.calls == 2, "every call is counted");
    }
    {
      // As seen with New Vegas RTX: a plugin built for an old header initialises after the wrapper.
      ClientVersionSet set;
      set.note(kNew);
      check(set.note(kOld), "an older caller after a newer one is reported");
      check(set.forwardingVersion() == kNew, "an older caller after a newer one keeps the newer forwarding version");
      check(set.layoutVersion() == kOld, "an older caller after a newer one sets the layout version");
    }
    {
      ClientVersionSet set;
      set.note(kOld);
      check(!set.note(kNew), "a newer caller after an older one is not reported");
      check(set.forwardingVersion() == kNew, "the order of the callers does not matter for forwarding");
      check(set.layoutVersion() == kOld, "the order of the callers does not matter for the layout");
    }
    {
      // A 0.1000.0 caller anywhere keeps the 0.6.4 OpaqueEXT copy for every caller, so its struct is never over-read.
      ClientVersionSet set;
      set.note(kOldest);
      set.note(kNew);
      check(set.layoutVersion() < REMIXAPI_VERSION_MAKE(0, 1000, 1), "a 0.1000.0 caller keeps the short OpaqueEXT layout");
      check(set.forwardingVersion() >= REMIXAPI_VERSION_MAKE(1, 6, 0), "a 0.1000.0 caller does not lower forwarding");
    }
    check(REMIXAPI_VERSION_MAKE(0, 1000, 9) < REMIXAPI_VERSION_MAKE(1, 0, 0), "0.1000.x orders before 1.0");
  }
}

int main() {
  testVersions();
  testClientVersionSet();
  if (g_failures != 0) {
    std::printf("%d failures\n", g_failures);
    return -1;
  }
  std::printf("test_remix_api_version: all passed\n");
  return 0;
}
