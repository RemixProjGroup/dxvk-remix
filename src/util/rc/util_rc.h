#pragma once

#include <atomic>

namespace dxvk {
  
  /**
   * \brief Reference-counted object
   */
  class RcObject {
    
  public:
    
    /**
     * \brief Increments reference count
     * \returns New reference count
     */
    uint32_t incRef() {
      return ++m_refCount;
    }
    
    /**
     * \brief Decrements reference count
     * \returns New reference count
     */
    uint32_t decRef() {
      return --m_refCount;
    }

    /**
     * \brief Number of references
     *
     * Other threads can change it at any time. A caller that holds
     * every reference can rely on it, since only it can add more.
     */
    uint32_t refCount() const {
      return m_refCount.load();
    }

  private:
    
    std::atomic<uint32_t> m_refCount = { 0u };
    
  };
  
}