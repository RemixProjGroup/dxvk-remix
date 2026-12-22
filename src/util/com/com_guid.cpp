#include <mutex>
#include <string>
#include <unordered_set>

#include "com_guid.h"
#include "com_query_log.h"
#include "../log/log.h"
#include "../util_string.h"

std::ostream& operator << (std::ostream& os, REFIID guid) {
  os << std::hex << std::setfill('0')
     << std::setw(8) << guid.Data1 << '-';

  os << std::hex << std::setfill('0')
     << std::setw(4) << guid.Data2 << '-';

  os << std::hex << std::setfill('0')
     << std::setw(4) << guid.Data3 << '-';

  os << std::hex << std::setfill('0')
     << std::setw(2) << static_cast<short>(guid.Data4[0])
     << std::setw(2) << static_cast<short>(guid.Data4[1])
     << '-'
     << std::setw(2) << static_cast<short>(guid.Data4[2])
     << std::setw(2) << static_cast<short>(guid.Data4[3])
     << std::setw(2) << static_cast<short>(guid.Data4[4])
     << std::setw(2) << static_cast<short>(guid.Data4[5])
     << std::setw(2) << static_cast<short>(guid.Data4[6])
     << std::setw(2) << static_cast<short>(guid.Data4[7]);
  return os;
}

namespace dxvk {

  void logUnknownInterfaceQuery(const char* where, REFIID riid) {
    static std::mutex s_mutex;
    static std::unordered_set<std::string> s_logged;

    const std::string iid = str::format(riid);
    {
      std::lock_guard<std::mutex> lock(s_mutex);
      if (!s_logged.insert(std::string(where) + '|' + iid).second)
        return;
    }

    Logger::warn(str::format(where, ": Unknown interface query (logged once per interface and IID)"));
    Logger::warn(iid);
  }

}
