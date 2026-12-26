#include "rtx_shader_status.h"

#include <chrono>
#include <fstream>
#include <string>

#include "../../util/log/log.h"
#include "../../util/util_env.h"
#include "../../util/util_filesys.h"
#include "../../util/util_string.h"

namespace dxvk {

  namespace {
    constexpr auto kPollInterval = std::chrono::milliseconds(50);
    // How often the count in the file is renewed while pipelines compile.
    constexpr uint64_t kRenewMs = 1000;

    std::filesystem::path statusPath() {
      const std::filesystem::path logs = util::RtxFileSys::isInitialized()
        ? util::RtxFileSys::path(util::RtxFileSys::Logs) : std::filesystem::path("rtx-remix/logs");
      return logs / "shader-status.txt";
    }
  }

  ShaderStatusFile::ShaderStatusFile(std::function<uint32_t()> pending)
    : m_pending(std::move(pending))
    , m_path(statusPath()) {
    std::error_code error;
    std::filesystem::create_directories(m_path.parent_path(), error);
    // Written here as well, so the last run's answer is gone before the game goes on.
    write(str::format("compiling ", m_pending()));
    m_thread = dxvk::thread([this] { run(); });
  }

  ShaderStatusFile::~ShaderStatusFile() {
    {
      std::lock_guard<dxvk::mutex> lock(m_mutex);
      m_stop = true;
    }
    m_wake.notify_all();
    if (m_thread.joinable()) {
      m_thread.join();
    }
    std::error_code error;
    std::filesystem::remove(m_path, error);
  }

  bool ShaderStatusFile::write(const std::string& line) const {
    std::ofstream file(m_path, std::ios::trunc);
    file << line << "\n";
    file.close();
    return file.good();
  }

  void ShaderStatusFile::run() {
    env::setThreadName("rtx-shader-status");

    const auto start = std::chrono::steady_clock::now();
    ShaderStatusTracker tracker;
    uint64_t changedMs = 0;
    uint64_t writtenMs = 0;
    bool written = false;

    std::unique_lock<dxvk::mutex> lock(m_mutex);
    while (!m_stop) {
      const uint64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
      const uint32_t pending = m_pending();

      if (tracker.update(nowMs, pending)) {
        Logger::info(tracker.ready()
          ? str::format("[ShaderStatus] ready, all shaders compiled after ", (nowMs - changedMs) / 1000, " s")
          : str::format("[ShaderStatus] compiling again, ", pending, " pipelines"));
        changedMs = nowMs;
        written = false;
      }
      if (!written || (!tracker.ready() && nowMs - writtenMs >= kRenewMs)) {
        written = write(tracker.ready() ? std::string("ready") : str::format("compiling ", pending));
        writtenMs = nowMs;
      }

      m_wake.wait_for(lock, kPollInterval);
    }
  }

}
