/*
 * Copyright (c) 2023, NVIDIA CORPORATION. All rights reserved.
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

#include "util_common.h"
#include "util_scopedlock.h"

#include "base.h"
#include <unordered_map>
#include <utility>
#include <vector>

// Specialize std::hash
namespace std {
  template<> struct hash<GUID> {
    size_t operator()(const GUID& guid) const noexcept {
      const std::uint64_t* p = reinterpret_cast<const std::uint64_t*>(&guid);
      std::hash<std::uint64_t> hash;
      return hash(p[0]) ^ hash(p[1]);
    }
  };
}


class PrivateDataFactory {
  // Holds one reference to an interface the game attached.
  class PrivateInterface {
    IUnknown* m_pInterface = nullptr;

  public:
    explicit PrivateInterface(IUnknown* pInterface)
      : m_pInterface(pInterface) {
      m_pInterface->AddRef();
    }

    PrivateInterface(PrivateInterface&& other) noexcept
      : m_pInterface(std::exchange(other.m_pInterface, nullptr)) {
    }

    PrivateInterface& operator=(PrivateInterface&& other) noexcept {
      std::swap(m_pInterface, other.m_pInterface);
      return *this;
    }

    ~PrivateInterface() {
      if (m_pInterface != nullptr) {
        m_pInterface->Release();
      }
    }

    IUnknown* get() const {
      return m_pInterface;
    }
  };

  std::unordered_map<GUID, std::vector<uint8_t>> m_privateData;
  std::unordered_map<GUID, PrivateInterface> m_privateInterfaces;

  // Writes the size of the data, and fails when the game's buffer is smaller than that.
  static HRESULT reportSize(DWORD size, const void* pData, DWORD* pSizeOfData) {
    const DWORD room = *pSizeOfData;
    *pSizeOfData = size;
    return (pData != nullptr && room < size) ? D3DERR_MOREDATA : S_OK;
  }

public:
  HRESULT setData(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) {
    if (pData == nullptr) {
      return D3DERR_INVALIDCALL;
    }
    // New data replaces data of either kind.
    if (Flags & D3DSPD_IUNKNOWN) {
      if (SizeOfData != sizeof(IUnknown*)) {
        return D3DERR_INVALIDCALL;
      }
      m_privateInterfaces.insert_or_assign(refguid, PrivateInterface(static_cast<IUnknown*>(const_cast<void*>(pData))));
      m_privateData.erase(refguid);
    } else {
      const uint8_t* const pBytes = static_cast<const uint8_t*>(pData);
      m_privateData.insert_or_assign(refguid, std::vector<uint8_t>(pBytes, pBytes + SizeOfData));
      m_privateInterfaces.erase(refguid);
    }
    return S_OK;
  }

  HRESULT getData(REFGUID refguid, void* pData, DWORD* pSizeOfData) {
    if (pSizeOfData == nullptr) {
      return D3DERR_INVALIDCALL;
    }

    const auto data = m_privateData.find(refguid);
    if (data != m_privateData.end()) {
      const HRESULT hresult = reportSize((DWORD) data->second.size(), pData, pSizeOfData);
      if (SUCCEEDED(hresult) && pData != nullptr) {
        memcpy(pData, data->second.data(), data->second.size());
      }
      return hresult;
    }

    const auto interfaceData = m_privateInterfaces.find(refguid);
    if (interfaceData != m_privateInterfaces.end()) {
      const HRESULT hresult = reportSize(sizeof(IUnknown*), pData, pSizeOfData);
      if (SUCCEEDED(hresult) && pData != nullptr) {
        IUnknown* const pInterface = interfaceData->second.get();
        pInterface->AddRef();
        memcpy(pData, &pInterface, sizeof(pInterface));
      }
      return hresult;
    }

    return D3DERR_NOTFOUND;
  }

  HRESULT freeData(REFGUID refguid) {
    if (m_privateData.count(refguid)) {
      m_privateData.erase(refguid);
      return S_OK;
    }

    if (m_privateInterfaces.count(refguid)) {
      m_privateInterfaces.erase(refguid);
      return S_OK;
    }

    return D3DERR_NOTFOUND;
  }
};
