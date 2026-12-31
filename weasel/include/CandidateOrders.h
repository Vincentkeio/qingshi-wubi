#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace qingshi {
// Only a reordered menu needs translation. Never retain its keyboard
// shortcuts after the menu closes or its session is destroyed.
class CandidateOrders {
 public:
  void Update(uintptr_t session, std::vector<int> order, const char* keys) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (order.size() < 2) {
      pages_.erase(session);
      return;
    }
    pages_[session] = {std::move(order), keys ? keys : ""};
  }

  void Clear(uintptr_t session) { Update(session, {}, nullptr); }

  void Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    pages_.clear();
  }

  size_t Original(uintptr_t session, size_t index) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pages_.find(session);
    if (it == pages_.end() || index >= it->second.order.size())
      return index;
    return it->second.order[index];
  }

  // Called only for unmodified key-down events.
  bool Resolve(uintptr_t session, unsigned key, size_t& original) const {
    if (key != ' ' && (key < '1' || key > '9') && key != ';' && key != '\'')
      return false;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pages_.find(session);
    if (it == pages_.end())
      return false;
    const auto& page = it->second;
    size_t index = 0;
    if (key >= '1' && key <= '9')
      index = key - '1';
    else if (key != ' ')
      index = page.keys.find(static_cast<char>(key));
    if (index >= page.order.size())
      return false;
    original = page.order[index];
    return true;
  }

 private:
  struct Page {
    std::vector<int> order;
    std::string keys;
  };
  mutable std::mutex mutex_;
  std::map<uintptr_t, Page> pages_;
};
}  // namespace qingshi
