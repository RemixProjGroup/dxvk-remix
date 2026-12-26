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
#include "d3d9_volume.h"

#include "client_memory_stats.h"
#include "util_bridge_assert.h"

/*
 * Direct3DVolume9_LSS Interface Implementation
 */

HRESULT Direct3DVolume9_LSS::QueryInterface(REFIID riid, LPVOID* ppvObj) {
  LogFunctionCall();
  if (ppvObj == nullptr) {
    return E_POINTER;
  }

  *ppvObj = nullptr;

  if (riid == __uuidof(IUnknown)
    || riid == __uuidof(IDirect3DVolume9)) {
    *ppvObj = bridge_cast<IDirect3DVolume9*>(this);
    AddRef();
    return S_OK;
  }

  return E_NOINTERFACE;
}

ULONG Direct3DVolume9_LSS::AddRef() {
  LogFunctionCall();
  // No push since we only care about the last Release call
  return D3DBase::AddRef();
}

ULONG Direct3DVolume9_LSS::Release() {
  LogFunctionCall();
  return D3DBase::Release();
}

void Direct3DVolume9_LSS::onDestroy() {
  // The standalone volumes use normal destroy command, however child volumes
  // are completely owned and managed by their parent container, and so only need
  // to be unlinked from x64 counterpart to prevent hash collisions at server side.
  const auto command = isStandalone() ? Commands::IDirect3DVolume9_Destroy :
    Commands::Bridge_UnlinkVolumeResource;

  ClientMessage { command, getId() };
}

HRESULT Direct3DVolume9_LSS::GetDevice(IDirect3DDevice9** ppDevice) {
  LogFunctionCall();
  m_pDevice->reportDevice(ppDevice);
  return S_OK;
}

HRESULT Direct3DVolume9_LSS::SetPrivateData(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) {
  LogFunctionCall();
  return m_privateData.setData(refguid, pData, SizeOfData, Flags);
}

HRESULT Direct3DVolume9_LSS::GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) {
  LogFunctionCall();
  return m_privateData.getData(refguid, pData, pSizeOfData);
}

HRESULT Direct3DVolume9_LSS::FreePrivateData(REFGUID refguid) {
  LogFunctionCall();
  return m_privateData.freeData(refguid);
}

HRESULT Direct3DVolume9_LSS::GetContainer(REFIID riid, void** ppContainer) {
  LogFunctionCall();
  return getParent()->QueryInterface(riid, ppContainer);
}

HRESULT Direct3DVolume9_LSS::GetDesc(D3DVOLUME_DESC* pDesc) {
  LogFunctionCall();
  *pDesc = m_desc;
  return S_OK;
}

HRESULT Direct3DVolume9_LSS::LockBox(D3DLOCKED_BOX* pLockedVolume, CONST D3DBOX* pBox, DWORD Flags) {
  LogFunctionCall();
  if (pLockedVolume == nullptr) {
    return D3DERR_INVALIDCALL;
  }
  // Store locked rect pointer locally so we can copy the data on unlock
  {
    BRIDGE_PARENT_DEVICE_LOCKGUARD();
    // D3D9 has one lock per volume at a time.
    if (m_lock) {
      return D3DERR_INVALIDCALL;
    }
    if (!lock(*pLockedVolume, pBox, Flags)) {
      std::stringstream ss;
      ss << "[Direct3DVolume9_LSS][LockBox] Failed!";
      Logger::err(ss.str());
      return E_FAIL;
    }
  }
  // Do nothing on lock on server side for now, all logic happens on unlock!
  return S_OK;
}

HRESULT Direct3DVolume9_LSS::UnlockBox() {
  LogFunctionCall();
  {
    BRIDGE_PARENT_DEVICE_LOCKGUARD();
    unlock();
  }
  return S_OK;
}

Direct3DVolume9_LSS::~Direct3DVolume9_LSS() {
  releaseShadow();
}

bool Direct3DVolume9_LSS::lock(D3DLOCKED_BOX& lockedVolume, const D3DBOX* const pBox, const DWORD flags) {
  const D3DBOX box = resolveLockInfoBox(pBox, m_desc);
  // The pitches are in bytes, rows of blocks for compressed formats, with no padding between rows and slices.
  const size_t rowPitch = bridge_util::calcRowSize(m_desc.Width, m_desc.Format);
  const size_t slicePitch = rowPitch * bridge_util::calcStride(m_desc.Height, m_desc.Format);
  if (!m_shadow) {
    const size_t size = slicePitch * m_desc.Depth;
    m_shadow = allocateImageShadow(size);
    if (!m_shadow) {
      Logger::err(format_string("Volume lock failed to allocate %zu bytes in the bridge client.", size));
      return false;
    }
    m_shadowSize = size;
    ClientMemoryStats::surfaceShadowBytes.fetch_add(size);
    ClientMemoryStats::surfaceShadows.fetch_add(1);
  }
  const RECT rect { LONG(box.Left), LONG(box.Top), LONG(box.Right), LONG(box.Bottom) };
  lockedVolume.RowPitch = (INT) rowPitch;
  lockedVolume.SlicePitch = (INT) slicePitch;
  lockedVolume.pBits = m_shadow.get() + box.Front * slicePitch +
    bridge_util::calcImageByteOffset((int32_t) rowPitch, rect, m_desc.Format);
  m_lock = LockInfo { lockedVolume, box, flags };
  return true;
}

void Direct3DVolume9_LSS::unlock() {
  // Some game engines may attempt to Unlock a non-locked resource "just in case"
  if (!m_lock) {
    return;
  }
  const LockInfo lockInfo = *m_lock;
  m_lock.reset();

  if (lockInfo.flags & D3DLOCK_READONLY) {
    return;
  }
  sendDataToServer(lockInfo);

  const D3DBOX& box = lockInfo.box;
  const bool fullUpload = box.Left == 0 && box.Top == 0 && box.Front == 0 &&
    box.Right == m_desc.Width && box.Bottom == m_desc.Height && box.Back == m_desc.Depth;
  if (bridge_util::Config::useTransientUploads() && fullUpload &&
      !(m_desc.Usage & D3DUSAGE_DYNAMIC)) {
    releaseShadow();
  }
}

void Direct3DVolume9_LSS::releaseShadow() {
  if (!m_shadow) {
    return;
  }
  m_shadow.reset();
  ClientMemoryStats::surfaceShadowBytes.fetch_sub(m_shadowSize);
  ClientMemoryStats::surfaceShadows.fetch_sub(1);
}

void Direct3DVolume9_LSS::sendDataToServer(const LockInfo& lockInfo) const {
  const D3DLOCKED_BOX& lockedVolume = lockInfo.lockedVolume;
  const auto [width, height, depth] = getBoxDimensions(lockInfo.box);
  const uint32_t rowSize = (uint32_t) bridge_util::calcRowSize((uint32_t) width, m_desc.Format);
  const uint32_t numRows = (uint32_t) bridge_util::calcStride((uint32_t) height, m_desc.Format);
  const uint64_t totalRows = uint64_t(numRows) * depth;
  if (rowSize == 0 || totalRows == 0) {
    return;
  }

  ClientMessage c(Commands::IDirect3DVolume9_UnlockBox, getId());
  c.send_data(sizeof(D3DBOX), &lockInfo.box);
  c.send_data(lockInfo.flags);

  // The rows of all slices of the box follow in order and packed, in blobs of whole rows of at most one item each.
  // The server writes them into the volume under one lock.
  c.send_many(rowSize, numRows, (uint32_t) depth);
  const uint64_t rowsPerBlob = std::max<uint64_t>(1, DeviceBridge::maxItemBytes() / rowSize);
  for (uint64_t row = 0; row < totalRows && gbBridgeRunning;) {
    const uint64_t blobRows = std::min(rowsPerBlob, totalRows - row);
    uint8_t* const pBlob = c.begin_data_blob(size_t(blobRows) * rowSize);
    if (pBlob == nullptr) {
      return;
    }
    for (uint64_t r = 0; r < blobRows; ++r) {
      const uint64_t slice = (row + r) / numRows;
      const uint64_t rowInSlice = (row + r) % numRows;
      memcpy(pBlob + size_t(r) * rowSize,
             static_cast<const uint8_t*>(lockedVolume.pBits) + size_t(slice) * lockedVolume.SlicePitch +
               size_t(rowInSlice) * lockedVolume.RowPitch,
             rowSize);
    }
    c.end_data_blob();
    row += blobRows;
  }
}

D3DBOX Direct3DVolume9_LSS::resolveLockInfoBox(const D3DBOX* const pBox, const D3DVOLUME_DESC& desc) {
  return (pBox != nullptr) ? *pBox : D3DBOX { 0, 0, desc.Width, desc.Height, 0, desc.Depth };
}

std::tuple<size_t, size_t, size_t> Direct3DVolume9_LSS::getBoxDimensions(const D3DBOX& box) {
  return { box.Right  - box.Left,
           box.Bottom - box.Top,
           box.Back   - box.Front };
}
