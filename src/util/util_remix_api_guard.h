#pragma once

// Keeps C++ exceptions inside the runtime. The Remix API is a C interface, so an exception that leaves one of its
// functions ends the host's process.

#include <remix/remix_c.h>

namespace dxvk {
  namespace remix_api {

    // Logs the exception that is being handled. Call it only from a catch block.
    // Returns the error code that the API function reports for it.
    remixapi_ErrorCode reportFailedCall(const char* function) noexcept;

  } // namespace remix_api
} // namespace dxvk

// The handler of an exported API function whose body is a function try block.
#define REMIXAPI_CATCH(function) \
  catch (...) { return dxvk::remix_api::reportFailedCall(function); }
