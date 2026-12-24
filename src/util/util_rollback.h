#pragma once

#include <utility>

namespace dxvk {

  // Runs undo when the scope ends without commit(), so a throw after a registration leaves no half-registered object.
  // undo must not throw.
  template<typename Undo>
  class RollbackGuard {
  public:
    explicit RollbackGuard(Undo undo)
      : m_undo(std::move(undo)) { }

    RollbackGuard(const RollbackGuard&) = delete;
    RollbackGuard& operator = (const RollbackGuard&) = delete;

    ~RollbackGuard() {
      if (m_armed) {
        m_undo();
      }
    }

    void commit() {
      m_armed = false;
    }

  private:
    Undo m_undo;
    bool m_armed = true;
  };

}
