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

#include <stddef.h>
#include <stdint.h>

// The C header refuses to compile for 32-bit targets, but the bridge client only needs its types.
#if _WIN64 != 1
#define REMIX_ALLOW_X86
#endif
#include <remix/remix_c.h>
#if _WIN64 != 1
#undef REMIX_ALLOW_X86
#endif

// Version rules of the Remix API, shared by the runtime, the bridge client and the unit tests.
// See the Extensibility section of documentation/RemixSDK.md for the rules every API change follows.
namespace remixapi_version {

// The minor version of the 0.x header that came before 1.0. Its interface table and structs are the same as 1.0's.
constexpr uint64_t kPreReleaseMinor = 1000;

// Returns true when the runtime can serve a client built against clientVersion.
// A client with the runtime's major version works when its minor version is not newer than the runtime's.
// A 1.x runtime also serves 0.1000.x clients.
// Every other 0.x client, such as NVIDIA dxvk-remix 0.6.x, uses another layout and is rejected.
constexpr bool isClientVersionCompatible(uint64_t clientVersion, uint64_t runtimeVersion) {
  if (REMIXAPI_VERSION_GET_MAJOR(runtimeVersion) == 1 &&
      REMIXAPI_VERSION_GET_MAJOR(clientVersion) == 0 &&
      REMIXAPI_VERSION_GET_MINOR(clientVersion) == kPreReleaseMinor) {
    return true;
  }
  if (REMIXAPI_VERSION_GET_MAJOR(clientVersion) != REMIXAPI_VERSION_GET_MAJOR(runtimeVersion)) {
    return false;
  }
  return REMIXAPI_VERSION_GET_MINOR(clientVersion) <= REMIXAPI_VERSION_GET_MINOR(runtimeVersion);
}

// The size in bytes of the interface of 0.1000.x and 1.0.x clients, which ends with GetGameValue.
constexpr size_t kInterfaceSize1_0 = offsetof(remixapi_Interface, GetGameValue) + sizeof(PFN_remixapi_GetGameValue);

// Returns the size in bytes of the remixapi_Interface prefix that a client of the given version allocates.
// Every minor version that appends a function pointer adds a branch here. A version that appends none gets the
// interface of the version before it.
// 1.10 to 1.16 append no slot, and 1.17 appends DrawParticleBatch. 1.14 to 1.16 are versions of the Fallout 4 alpha
// line (its structs are not on dev); dev goes from 1.13 to 1.17 so both lines put DrawParticleBatch in the same slot.
constexpr size_t clientInterfaceSize(uint64_t clientVersion) {
  if (clientVersion < REMIXAPI_VERSION_MAKE(1, 1, 0)) {
    return kInterfaceSize1_0;
  }
  if (clientVersion < REMIXAPI_VERSION_MAKE(1, 2, 0)) {
    return offsetof(remixapi_Interface, QueryFormatSupport);
  }
  if (clientVersion < REMIXAPI_VERSION_MAKE(1, 3, 0)) {
    return offsetof(remixapi_Interface, CreateHostBuffer);
  }
  if (clientVersion < REMIXAPI_VERSION_MAKE(1, 4, 0)) {
    return offsetof(remixapi_Interface, SetSceneConventions);
  }
  if (clientVersion < REMIXAPI_VERSION_MAKE(1, 5, 0)) {
    return offsetof(remixapi_Interface, ImportD3D9Buffer);
  }
  if (clientVersion < REMIXAPI_VERSION_MAKE(1, 9, 0)) {
    return offsetof(remixapi_Interface, SetDistortionVolumes);
  }
  if (clientVersion < REMIXAPI_VERSION_MAKE(1, 17, 0)) {
    return offsetof(remixapi_Interface, DrawParticleBatch);
  }
  return sizeof(remixapi_Interface);
}

// The versions that the remixapi_InitializeLibrary calls of one process passed. The 32-bit bridge client serves every
// caller in the process from one set of globals and cannot tell callers apart per call, so it keeps two versions:
// - forwardingVersion(), the newest caller's: which extension structs the client forwards and what QueryStructSupport
//   and QueryFormatSupport answer. A caller never chains a struct newer than its header, so forwarding the newer
//   structs costs an older caller nothing, and a newer caller keeps what it asked for whatever order the callers
//   initialise in. Before, the last call won: a plugin built against an old header that initialised after a newer
//   one made the bridge drop the newer one's structs (New Vegas RTX: every surface lost its normal maps).
// - layoutVersion(), the oldest caller's: how the client reads a struct whose size changed between versions, so it
//   never reads past the end of an older caller's struct.
struct ClientVersionSet {
  uint64_t highest = 0;
  uint64_t lowest = 0;
  uint32_t calls = 0;

  // Records an accepted remixapi_InitializeLibrary call. Returns true when the version is older than the newest one
  // seen before, the case that used to lower the bridge's version for every caller.
  bool note(uint64_t version) {
    const bool older = calls != 0 && version < highest;
    if (calls == 0 || version < lowest) {
      lowest = version;
    }
    if (calls == 0 || version > highest) {
      highest = version;
    }
    ++calls;
    return older;
  }

  uint64_t forwardingVersion() const {
    return highest;
  }

  uint64_t layoutVersion() const {
    return lowest;
  }
};

static_assert(offsetof(remixapi_Interface, QueryStructSupport) == kInterfaceSize1_0, "The 1.1 slots follow GetGameValue");
static_assert(offsetof(remixapi_Interface, DrawParticleBatch) == offsetof(remixapi_Interface, SetDistortionVolumes) + sizeof(void*),
              "1.17 appends DrawParticleBatch after the 1.9 slot");
static_assert(sizeof(remixapi_Interface) == offsetof(remixapi_Interface, DrawParticleBatch) + sizeof(void*),
              "Add a branch to clientInterfaceSize for the new interface");

}
