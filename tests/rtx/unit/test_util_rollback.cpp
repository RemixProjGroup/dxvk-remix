// When a scope that throws takes back what it registered (src/util/util_rollback.h).

#include "../../../src/util/util_rollback.h"

#include <iostream>
#include <set>
#include <stdexcept>

namespace {
  int g_failures = 0;

  void check(bool condition, const char* what) {
    if (!condition) {
      std::cerr << "FAILED: " << what << std::endl;
      ++g_failures;
    }
  }

  // Registers id and then fails or succeeds, as an API create does.
  bool create(std::set<int>& live, int id, bool fail) {
    try {
      const bool isNew = live.insert(id).second;
      dxvk::RollbackGuard undo { [&] {
        if (isNew) {
          live.erase(id);
        }
      } };
      if (fail) {
        throw std::runtime_error("out of memory");
      }
      undo.commit();
      return true;
    } catch (const std::exception&) {
      return false;
    }
  }
}

int main() {
  std::set<int> live;
  check(!create(live, 1, true), "a failed create reports the failure");
  check(live.count(1) == 0, "a failed create leaves nothing registered");
  check(create(live, 1, false), "the create works when it is tried again");
  check(live.count(1) == 1, "a create that worked stays registered");
  check(!create(live, 1, true), "a failed update reports the failure");
  check(live.count(1) == 1, "a failed update keeps the object that was live before");

  int runs = 0;
  {
    dxvk::RollbackGuard undo { [&] { ++runs; } };
  }
  check(runs == 1, "a scope that ends early without commit is undone once");

  if (g_failures == 0) {
    std::cout << "All rollback tests passed" << std::endl;
  }
  return g_failures == 0 ? 0 : 1;
}
