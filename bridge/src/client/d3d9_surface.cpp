/*
 * Copyright (c) 2022-2023, NVIDIA CORPORATION. All rights reserved.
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
#include "pch.h"

#include <new>

#include "d3d9_lss.h"
#include "d3d9_util.h"
#include "d3d9_surface.h"
#include "d3d9_texture.h"
#include "d3d9_cubetexture.h"

#include "client_memory_stats.h"
#include "d3d9_surfacebuffer_helper.h"
#include "util_bridge_assert.h"
#include "util_gdi.h"

Direct3DSurface9_LSS::Direct3DSurface9_LSS(BaseDirect3DDevice9Ex_LSS* const pDevice,
                                           const D3DSURFACE_DESC& desc, bool isBackBuffer)
  : Direct3DResource9_LSS((IDirect3DSurface9*)nullptr, pDevice)
  , m_bUseSharedHeap(GlobalOptions::getUseSharedHeapForTextures())
  , m_desc(desc)
  , m_isBackBuffer(isBackBuffer)
{
}

Direct3DSurface9_LSS::~Direct3DSurface9_LSS() {
  if (m_bUseSharedHeap) {
    if (m_bufferId != SharedHeap::kInvalidId) {
      SharedHeap::deallocate(m_bufferId);
    }
  } else if (m_shadow) {
    const auto surfaceSize =
      bridge_util::calcTotalSizeOfRect(m_desc.Width, m_desc.Height, m_desc.Format);

    const uint64_t total = ClientMemoryStats::surfaceShadowBytes.fetch_sub(surfaceSize) - surfaceSize;
    ClientMemoryStats::surfaceShadows.fetch_sub(1);
    Logger::trace(format_string("Releasing shadow of surface [%p] "
                                "(size: %zd, total surface shadow size: %llu)",
                                this, surfaceSize, total));
  }
}

HRESULT Direct3DSurface9_LSS::QueryInterface(REFIID riid, LPVOID* ppvObj) {
  LogFunctionCall();
  if (ppvObj == nullptr) {
    return E_POINTER;
  }

  *ppvObj = nullptr;

  if (riid == __uuidof(IUnknown)
    || riid == __uuidof(IDirect3DResource9)
    || riid == __uuidof(IDirect3DSurface9)) {
    *ppvObj = bridge_cast<IDirect3DSurface9*>(this);
    AddRef();
    return S_OK;
  }

  return E_NOINTERFACE;
}

ULONG Direct3DSurface9_LSS::AddRef() {
  LogFunctionCall();
  // No push since we only care about the last Release call
  return Direct3DResource9_LSS::AddRef();
}

ULONG Direct3DSurface9_LSS::Release() {
  LogFunctionCall();
  return Direct3DResource9_LSS::Release();
}

void Direct3DSurface9_LSS::onDestroy() {
  // The standalone surfaces use normal destroy command, however child surfaces
  // are completely owned and managed by their parent container, and so only need
  // to be unlinked from x64 counterpart to prevent hash collisions at server side.
  const auto command = isStandalone() ? Commands::IDirect3DSurface9_Destroy :
    Commands::Bridge_UnlinkResource;

  ClientMessage { command, getId() };
}

HRESULT Direct3DSurface9_LSS::GetContainer(REFIID riid, void** ppContainer) {
  LogFunctionCall();
  if (ppContainer == nullptr) {
    return D3DERR_INVALIDCALL;
  }
  return getParent()->QueryInterface(riid, ppContainer);
}

HRESULT Direct3DSurface9_LSS::GetDesc(D3DSURFACE_DESC* pDesc) {
  LogFunctionCall();

  if (pDesc == nullptr) {
    return D3DERR_INVALIDCALL;
  }
  (*pDesc) = m_desc;

  if (GlobalOptions::getSendReadOnlyCalls()) {
    // Add surface handle
    ClientMessage c(Commands::IDirect3DSurface9_GetDesc, getId());
    c.send_data(sizeof(D3DSURFACE_DESC), pDesc);
  }
  return S_OK;
}

HRESULT Direct3DSurface9_LSS::LockRect(D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags) {
  LogFunctionCall();
  if (pLockedRect == nullptr) {
    return D3DERR_INVALIDCALL;
  }
  // Store locked rect pointer locally so we can copy the data on unlock
  {
    BRIDGE_PARENT_DEVICE_LOCKGUARD();
    // D3D9 has one lock per surface at a time.
    if (m_lock) {
      return D3DERR_INVALIDCALL;
    }
    if (!lock(*pLockedRect, pRect, Flags)) {
      std::stringstream ss;
      ss << "[Direct3DSurface9_LSS][LockRect] Failed!";
      Logger::err(ss.str());
      return E_FAIL;
    }
  }

  // We send LockRect() calls to server in cases wherein backbuffer is used to capture the screenshot
  if (m_isBackBuffer && ClientOptions::getEnableBackbufferCapture() && !(Flags & D3DLOCK_DISCARD)) {
    DeviceBridge::ResponseTransaction responseTransaction;
    UID currentUID;
    {
      ClientMessage c(Commands::IDirect3DSurface9_LockRect, getId());
      currentUID = c.get_uid();
    }

    return copyServerSurfaceRawData(this, currentUID);
  }

  return S_OK;
}

HRESULT Direct3DSurface9_LSS::UnlockRect() {
  LogFunctionCall();
  {
    BRIDGE_PARENT_DEVICE_LOCKGUARD();
    return unlock();
  }
}

HRESULT Direct3DSurface9_LSS::GetDC(HDC* phdc) {
  LogFunctionCall();
  if (phdc == nullptr) {
    return D3DERR_INVALIDCALL;
  }
  D3DLOCKED_RECT lockedRect;
  HRESULT hr = LockRect(&lockedRect, nullptr, 0);
  if (FAILED(hr)) {
    return hr;
  }
  gdi::D3DKMT_CREATEDCFROMMEMORY createInfo;
  // In...
  createInfo.pMemory = lockedRect.pBits;
  createInfo.Format = m_desc.Format;
  createInfo.Width = m_desc.Width;
  createInfo.Height = m_desc.Height;
  createInfo.Pitch = lockedRect.Pitch;
  createInfo.hDeviceDc = CreateCompatibleDC(NULL);
  createInfo.pColorTable = nullptr;

  // Out...
  createInfo.hBitmap = nullptr;
  createInfo.hDc = nullptr;

  gdi::D3DKMTCreateDCFromMemory(&createInfo);
  DeleteDC(createInfo.hDeviceDc);

  // These should now be set...
  m_dcDesc.hDC = createInfo.hDc;
  m_dcDesc.hBitmap = createInfo.hBitmap;

  *phdc = m_dcDesc.hDC;
  return D3D_OK;
}

HRESULT Direct3DSurface9_LSS::ReleaseDC(HDC hdc) {
  LogFunctionCall();
  assert(m_dcDesc.hDC == hdc);
  gdi::D3DKMTDestroyDCFromMemory(&m_dcDesc);
  HRESULT hr = UnlockRect();
  if (FAILED(hr)) {
    return hr;
  }
  return hr;
}

bool Direct3DSurface9_LSS::lock(D3DLOCKED_RECT& lockedRect, const RECT* pRect, const DWORD& flags) {
  const RECT rect = resolveLockInfoRect(pRect, m_desc);
  lockedRect.Pitch = bridge_util::calcRowSize(m_desc.Width, m_desc.Format);
  const auto surfaceSize =
    bridge_util::calcTotalSizeOfRect(m_desc.Width, m_desc.Height, m_desc.Format);
  if (m_bUseSharedHeap) {
    auto discardBufId = SharedHeap::kInvalidId;
    const bool bDiscard = (flags & D3DLOCK_DISCARD) != 0;
    if (bDiscard || (m_bufferId == SharedHeap::kInvalidId)) {
      discardBufId = m_bufferId;
      m_bufferId = SharedHeap::allocate(surfaceSize);
    }
    if (m_bufferId == SharedHeap::kInvalidId) {
      return false;
    }
    lockedRect.pBits = getBufPtr(lockedRect.Pitch, rect);
    m_lock = LockInfo { lockedRect, rect, flags, m_bufferId, discardBufId };
  } else {
    if (!m_shadow) {
      m_shadow = allocateImageShadow(surfaceSize);
      if (!m_shadow) {
        Logger::err(format_string("Surface lock failed to allocate %zu bytes in the bridge client.", size_t(surfaceSize)));
        return false;
      }
      const uint64_t total = ClientMemoryStats::surfaceShadowBytes.fetch_add(surfaceSize) + surfaceSize;
      ClientMemoryStats::surfaceShadows.fetch_add(1);
      Logger::trace(format_string("Allocated a shadow for surface [%p] "
                                  "(size: %zd, total surface shadow size: %llu)",
                                  this, surfaceSize, total));
    }

    const size_t byteOffset = bridge_util::calcImageByteOffset(lockedRect.Pitch, rect, m_desc.Format);

    lockedRect.pBits = m_shadow.get() + byteOffset;
    m_lock = LockInfo { lockedRect, rect, flags };
  }
  return true;
}

HRESULT Direct3DSurface9_LSS::unlock() {
  // Some game engines may attempt to Unlock a non-locked resource "just in case"
  if (!m_lock) {
    return S_OK;
  }
  const LockInfo lockInfo = *m_lock;
  m_lock.reset();

  // Earlier uploads keep their own snapshots, so the discarded buffer can be retired here.
  if (lockInfo.discardBufId != SharedHeap::kInvalidId) {
    SharedHeap::deallocate(lockInfo.discardBufId);
  }

  if (lockInfo.flags & D3DLOCK_READONLY) {
    return S_OK;
  }

  const HRESULT result = sendDataToServer(lockInfo);
  if (!bridge_util::Config::useTransientUploads() || FAILED(result) || m_isBackBuffer || m_keepClientCopy ||
      m_bUseSharedHeap || !m_shadow) {
    return result;
  }

  // Video decoding updates only the changed pixels of the L8 and A8 planes even on a full lock.
  const RECT& rect = lockInfo.rect;
  const bool fullUpload = rect.left == 0 && rect.top == 0 &&
    rect.right == LONG(m_desc.Width) && rect.bottom == LONG(m_desc.Height);
  const bool videoPlane = m_desc.Format == D3DFMT_L8 || m_desc.Format == D3DFMT_A8;
  if (fullUpload && !videoPlane && !(m_desc.Usage & D3DUSAGE_DYNAMIC)) {
    const auto size = bridge_util::calcTotalSizeOfRect(m_desc.Width, m_desc.Height, m_desc.Format);
    m_shadow.reset();
    ClientMemoryStats::surfaceShadowBytes.fetch_sub(size);
    ClientMemoryStats::surfaceShadows.fetch_sub(1);
  }
  return result;
}

RECT Direct3DSurface9_LSS::resolveLockInfoRect(const RECT* const pRect, const D3DSURFACE_DESC& desc) {
  return (pRect != nullptr) ?
    RECT { pRect->left, pRect->top, pRect->right, pRect->bottom } :
    RECT { 0, 0, static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height) };
}

void* Direct3DSurface9_LSS::getBufPtr(const int pitch, const RECT& rect) {
  const size_t byteOffset = bridge_util::calcImageByteOffset(pitch, rect, m_desc.Format);
  void* const ptr = SharedHeap::getBuf(m_bufferId) + byteOffset;
  return ptr;
}

HRESULT Direct3DSurface9_LSS::sendDataToServer(const LockInfo& lockInfo) const {
  const auto dataFlag = m_bUseSharedHeap ? Commands::FlagBits::DataInSharedHeap : 0;
  const auto [width, height] = getRectDimensions(lockInfo.rect);
  if (bridge_util::perf::enabled()) {
    bridge_util::perf::noteUpload(bridge_util::calcTotalSizeOfRect(width, height, m_desc.Format));
  }
  const uint32_t numRows = bridge_util::calcStride((uint32_t) height, m_desc.Format);
  const size_t rowSize = bridge_util::calcRowSize(width, m_desc.Format);

  // The game may write the shared buffer again before the server reads it, so the upload sends a copy of the
  // locked rectangle's rows, packed.
  auto snapshotId = SharedHeap::kInvalidId;
  if (m_bUseSharedHeap) {
    snapshotId = SharedHeap::allocate(std::max<size_t>(rowSize * numRows, 1));
    if (snapshotId == SharedHeap::kInvalidId) {
      return E_OUTOFMEMORY;
    }
    uint8_t* const pSnapshot = SharedHeap::getBuf(snapshotId);
    for (uint32_t row = 0; row < numRows; ++row) {
      memcpy(pSnapshot + size_t(row) * rowSize,
             (const uint8_t*) lockInfo.lockedRect.pBits + size_t(row) * lockInfo.lockedRect.Pitch, rowSize);
    }
  }
  {
    ClientMessage c(Commands::IDirect3DSurface9_UnlockRect, getId(), dataFlag);
    c.send_data(sizeof(RECT), &lockInfo.rect);
    c.send_data(lockInfo.flags);
    c.send_data(m_desc.Format);
    if (m_bUseSharedHeap) {
      c.send_data(static_cast<uint32_t>(rowSize));
      c.send_data(snapshotId);
    } else {
      c.send_data(rowSize);
      // The server reads blobs until it has all rows, and writes them into the surface under one lock.
      // Blobs of at most one item let the command stream through the data queue (util_bridgecommand.h).
      const uint32_t rowsPerBlob = (uint32_t) std::max<size_t>(1, DeviceBridge::maxItemBytes() / rowSize);
      for (uint32_t row = 0; row < numRows;) {
        const uint32_t blobRows = std::min(rowsPerBlob, numRows - row);
        uint8_t* blobPacketPtr = c.begin_data_blob(size_t(blobRows) * rowSize);
        if (blobPacketPtr == nullptr) {
          return E_OUTOFMEMORY;
        }
        for (uint32_t r = 0; r < blobRows; ++r) {
          memcpy(blobPacketPtr + size_t(r) * rowSize,
                 (const uint8_t*) lockInfo.lockedRect.pBits + size_t(row + r) * lockInfo.lockedRect.Pitch, rowSize);
        }
        c.end_data_blob();
        row += blobRows;
      }
    }
  }

  if (snapshotId != SharedHeap::kInvalidId) {
    // The server frees the snapshot in command order, after the upload has read it.
    SharedHeap::deallocate(snapshotId);
  }
  return S_OK;
}

std::tuple<size_t, size_t> Direct3DSurface9_LSS::getRectDimensions(const RECT& rect) {
  return { rect.right  - rect.left,
           rect.bottom - rect.top  };
}