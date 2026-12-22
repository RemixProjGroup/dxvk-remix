#pragma once

#include "com_include.h"

namespace dxvk {

  /**
   * \brief Logs an unknown QueryInterface IID once
   *
   * Writes "<where>: Unknown interface query" and the IID the first time
   * this IID is queried on this interface; later queries of the same pair
   * write nothing. Some games query the same unknown IID every frame
   * (Fallout 4: ~145k lines in 6 minutes), which filled the log.
   * Its own header, so the d3d11 and dxgi front ends that call it are
   * the only files that include it.
   * \param [in] where The interface name, e.g. "D3D11Texture1D::QueryInterface"
   * \param [in] riid The IID that was queried
   */
  void logUnknownInterfaceQuery(const char* where, REFIID riid);

}
