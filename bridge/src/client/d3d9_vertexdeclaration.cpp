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
#include "d3d9_vertexdeclaration.h"

#include "pch.h"

#include "util_devicecommand.h"

HRESULT Direct3DVertexDeclaration9_LSS::QueryInterface(REFIID riid, LPVOID* ppvObj) {
  LogFunctionCall();
  if (ppvObj == nullptr) {
    return E_POINTER;
  }

  *ppvObj = nullptr;

  if (riid == __uuidof(IUnknown)
    || riid == __uuidof(IDirect3DVertexDeclaration9)) {
    *ppvObj = bridge_cast<IDirect3DVertexDeclaration9*>(this);
    AddRef();
    return S_OK;
  }

  return E_NOINTERFACE;
}

ULONG Direct3DVertexDeclaration9_LSS::AddRef() {
  LogFunctionCall();
  // No push since we only care about the last Release call
  return D3DBase::AddRef();
}

ULONG Direct3DVertexDeclaration9_LSS::Release() {
  LogFunctionCall();
  return D3DBase::Release();
}

void Direct3DVertexDeclaration9_LSS::onDestroy() {
  ClientMessage { Commands::IDirect3DVertexDeclaration9_Destroy, getId() };
}

HRESULT Direct3DVertexDeclaration9_LSS::GetDevice(IDirect3DDevice9** ppDevice) {
  LogFunctionCall();
  m_pDevice->reportDevice(ppDevice);
  return S_OK;
}

HRESULT Direct3DVertexDeclaration9_LSS::GetDeclaration(D3DVERTEXELEMENT9* pElement, UINT* pNumElements) {
  LogFunctionCall();

  if (pNumElements == nullptr)
    return D3DERR_INVALIDCALL;

  if (pElement != nullptr)
    memcpy(pElement, m_elements.data(), m_elements.size() * sizeof(D3DVERTEXELEMENT9));

  (*pNumElements) = m_elements.size();

  return S_OK;
}

std::vector<D3DVERTEXELEMENT9> Direct3DVertexDeclaration9_LSS::elementsFromFvf(DWORD fvf) {
  std::vector<D3DVERTEXELEMENT9> elements;
  WORD offset = 0;
  const auto add = [&](D3DDECLTYPE type, WORD size, D3DDECLUSAGE usage, BYTE usageIndex) {
    elements.push_back({ 0, offset, (BYTE) type, D3DDECLMETHOD_DEFAULT, (BYTE) usage, usageIndex });
    offset += size;
  };
  const auto addFloats = [&](uint32_t count, D3DDECLUSAGE usage, BYTE usageIndex) {
    add(D3DDECLTYPE(D3DDECLTYPE_FLOAT1 + count - 1), WORD(count * sizeof(float)), usage, usageIndex);
  };

  const DWORD position = fvf & D3DFVF_POSITION_MASK;
  switch (position) {
  case D3DFVF_XYZ:
    addFloats(3, D3DDECLUSAGE_POSITION, 0);
    break;
  case D3DFVF_XYZW:
    addFloats(4, D3DDECLUSAGE_POSITION, 0);
    break;
  case D3DFVF_XYZRHW:
    addFloats(4, D3DDECLUSAGE_POSITIONT, 0);
    break;
  case D3DFVF_XYZB1:
  case D3DFVF_XYZB2:
  case D3DFVF_XYZB3:
  case D3DFVF_XYZB4:
  case D3DFVF_XYZB5: {
    addFloats(3, D3DDECLUSAGE_POSITION, 0);
    // The last blend value holds the matrix indices when the format says so, and always as the fifth one.
    uint32_t weights = ((position - D3DFVF_XYZB1) >> 1) + 1;
    const bool indicesAsColor = (fvf & D3DFVF_LASTBETA_D3DCOLOR) != 0;
    const bool indicesAsBytes = (fvf & D3DFVF_LASTBETA_UBYTE4) != 0;
    const bool hasIndices = indicesAsColor || indicesAsBytes || position == D3DFVF_XYZB5;
    weights -= hasIndices ? 1 : 0;
    if (weights > 0) {
      addFloats(weights, D3DDECLUSAGE_BLENDWEIGHT, 0);
    }
    if (hasIndices) {
      const D3DDECLTYPE type = indicesAsColor
        ? D3DDECLTYPE_D3DCOLOR
        : (indicesAsBytes ? D3DDECLTYPE_UBYTE4 : D3DDECLTYPE_FLOAT1);
      add(type, sizeof(DWORD), D3DDECLUSAGE_BLENDINDICES, 0);
    }
    break;
  }
  default:
    break;
  }

  if (fvf & D3DFVF_NORMAL) {
    addFloats(3, D3DDECLUSAGE_NORMAL, 0);
  }
  if (fvf & D3DFVF_PSIZE) {
    addFloats(1, D3DDECLUSAGE_PSIZE, 0);
  }
  if (fvf & D3DFVF_DIFFUSE) {
    add(D3DDECLTYPE_D3DCOLOR, sizeof(DWORD), D3DDECLUSAGE_COLOR, 0);
  }
  if (fvf & D3DFVF_SPECULAR) {
    add(D3DDECLTYPE_D3DCOLOR, sizeof(DWORD), D3DDECLUSAGE_COLOR, 1);
  }

  const uint32_t numTexcoords = std::min<uint32_t>((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT, 8);
  for (uint32_t i = 0; i < numTexcoords; ++i) {
    // The two bits of D3DFVF_TEXCOORDSIZEn count 2, 3, 4 and 1 components.
    static constexpr uint32_t kComponents[] = { 2, 3, 4, 1 };
    addFloats(kComponents[(fvf >> (16 + i * 2)) & 3], D3DDECLUSAGE_TEXCOORD, (BYTE) i);
  }

  elements.push_back(D3DDECL_END());
  return elements;
}
