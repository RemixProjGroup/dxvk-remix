#include <atomic>
#include <iterator>
#include <string>

#include "thread.h"
#include "util_likely.h"
#include "log/log.h"
#include "util_string.h"

#ifdef _WIN32

namespace dxvk {

  thread::thread(ThreadProc&& proc)
  : m_data(new ThreadData(std::move(proc))) {
    m_data->handle = ::CreateThread(nullptr, 0x100000,
      thread::threadProc, m_data, STACK_SIZE_PARAM_IS_A_RESERVATION,
      &m_data->id);

    if (!m_data->handle) {
      delete m_data;
      throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "Failed to create thread");
    }
  }


  thread::~thread() {
    if (joinable())
      std::terminate();
  }


  void thread::join() {
    if (!joinable())
      throw std::system_error(std::make_error_code(std::errc::invalid_argument), "Thread not joinable");

    if (get_id() == this_thread::get_id())
      throw std::system_error(std::make_error_code(std::errc::resource_deadlock_would_occur), "Cannot join current thread");

    if(::WaitForSingleObjectEx(m_data->handle, INFINITE, FALSE) == WAIT_FAILED)
      throw std::system_error(std::make_error_code(std::errc::invalid_argument), "Joining thread failed");

    detach();
  }


  void thread::set_priority(ThreadPriority priority) {
    int32_t value;
    switch (priority) {
      default:
      case ThreadPriority::Normal: value = THREAD_PRIORITY_NORMAL; break;
      case ThreadPriority::Lowest: value = THREAD_PRIORITY_LOWEST; break;
    }

    if (m_data)
      ::SetThreadPriority(m_data->handle, int32_t(value));
  }


  uint32_t thread::hardware_concurrency() {
    const DWORD activeCount = ::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (activeCount) {
      return static_cast<uint32_t>(activeCount);
    }
    SYSTEM_INFO info = { };
    ::GetSystemInfo(&info);
    return info.dwNumberOfProcessors ? static_cast<uint32_t>(info.dwNumberOfProcessors) : 1u;
  }


  namespace {
    // Where the last exception that leaves a thread's procedure was thrown. Filled before the stack is unwound.
    struct ThrowStack {
      void* frames[40] = { };
      USHORT count = 0;
    };
    thread_local ThrowStack t_throwStack;

#if defined(_MSC_VER)
    // Runs while the throwing functions are still on the stack. The exception goes on to the handler in threadProc.
    LONG captureThrowStack() {
      t_throwStack.count = ::RtlCaptureStackBackTrace(0, DWORD(std::size(t_throwStack.frames)), t_throwStack.frames, nullptr);
      return EXCEPTION_CONTINUE_SEARCH;
    }

    // Has no objects to unwind, as __try asks for.
    void runThreadProc(ThreadProc& proc) {
      __try {
        proc();
      } __except (captureThrowStack()) {
      }
    }
#else
    void runThreadProc(ThreadProc& proc) {
      proc();
    }
#endif

    // The thread's number and the name env::setThreadName gave it.
    std::string describeThread() {
      using GetThreadDescriptionProc = HRESULT (WINAPI *)(HANDLE, PWSTR*);
      const auto getDescription = reinterpret_cast<GetThreadDescriptionProc>(
        ::GetProcAddress(::GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"));
      std::string name = "unnamed";
      PWSTR wideName = nullptr;
      if (getDescription != nullptr && SUCCEEDED(getDescription(::GetCurrentThread(), &wideName)) && wideName != nullptr) {
        if (wideName[0] != L'\0') {
          name = str::fromws(wideName);
        }
        ::LocalFree(wideName);
      }
      return str::format(name, " (", ::GetCurrentThreadId(), ")");
    }

    // Each address as its module and the offset in it, which the module's debug symbols turn into a line.
    std::string describeThrowStack() {
      std::string text;
      for (USHORT i = 0; i < t_throwStack.count; ++i) {
        HMODULE module = nullptr;
        char path[MAX_PATH] = { };
        const auto address = reinterpret_cast<uintptr_t>(t_throwStack.frames[i]);
        if (::GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                 static_cast<LPCSTR>(t_throwStack.frames[i]), &module) && module != nullptr) {
          ::GetModuleFileNameA(module, path, MAX_PATH - 1);
        }
        const std::string full = path;
        const size_t slash = full.find_last_of("\\/");
        text += str::format(i != 0 ? " < " : "", module == nullptr ? std::string("?") : full.substr(slash == std::string::npos ? 0 : slash + 1),
                            "+0x", std::hex, address - reinterpret_cast<uintptr_t>(module), std::dec);
      }
      return text.empty() ? std::string("unknown") : text;
    }
  }


  DWORD WINAPI thread::threadProc(void* arg) {
    auto data = reinterpret_cast<ThreadData*>(arg);
    DWORD exitCode = 0;

    // The thread ends here, so whoever waits for its work waits forever. The log has to say which one it was and why.
    try {
      runThreadProc(data->proc);
    } catch (const std::exception& e) {
      Logger::err(str::format("Thread ", describeThread(), " caught exception and ends: ", e.what(), " | thrown at ", describeThrowStack()));
      exitCode = 1;
    } catch (...) {
      Logger::err(str::format("Thread ", describeThread(), " caught unknown exception and ends | thrown at ", describeThrowStack()));
      exitCode = 1;
    }

    data->decRef();
    return exitCode;
  }

}


namespace dxvk::this_thread {

  bool isInModuleDetachment() {
    using PFN_RtlDllShutdownInProgress = BOOLEAN (WINAPI *)();

    static auto RtlDllShutdownInProgress = reinterpret_cast<PFN_RtlDllShutdownInProgress>(
      ::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress"));

    return RtlDllShutdownInProgress();
  }

}

#else

namespace dxvk::this_thread {
  
  static std::atomic<uint32_t> g_threadCtr = { 0u };
  static thread_local uint32_t g_threadId  = 0u;
  
  // This implementation returns thread ids unique to the current instance.
  // ie. if you use this across multiple .so's then you might get conflicting ids.
  //
  // This isn't an issue for us, as it is only used by the spinlock implementation,
  // but may be for you if you use this elsewhere.
  uint32_t get_id() {
    if (unlikely(!g_threadId))
      g_threadId = ++g_threadCtr;

    return g_threadId;
  }

}

#endif
