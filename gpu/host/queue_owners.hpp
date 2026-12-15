// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <tuple>
#include <vector>

namespace idroid {

// Host::lock_ protects the queues and both views. A Client's address, id and context
// are stable while it owns queues. Never retain a pointer into its moving queue vector.
template <class Client>
class QueueOwners {
 public:
  // Preserve clients_ order on interrupts, including when an older client gets
  // its first queue late. Neither hot path allocates or visits queue-less clients.
  const std::vector<Client*>& clients() const { return clients_; }

  void added(Client& c) {
    if (c.queues.size() != 1) return;
    clients_.insert(std::lower_bound(clients_.begin(), clients_.end(), &c, by_id), &c);
    contexts_.insert(std::lower_bound(contexts_.begin(), contexts_.end(), &c, by_context), &c);
  }

  void removed(Client& c) {
    if (!c.queues.empty()) return;
    clients_.erase(std::lower_bound(clients_.begin(), clients_.end(), &c, by_id));
    contexts_.erase(std::lower_bound(contexts_.begin(), contexts_.end(), &c, by_context));
  }

  bool still_runs(uint32_t context, uint64_t queue, uint64_t seqno) const {
    // Context numbers wrap. Keep the original first-match order even when
    // several clients have the same context or a queue create is still pending.
    auto it = contexts_.begin();
    if (contexts_.size() > 1)
      it = std::lower_bound(it, contexts_.end(), context,
                            [](const Client* c, uint32_t key) { return c->context < key; });
    for (; it != contexts_.end() && (*it)->context == context; ++it)
      for (const auto& q : (*it)->queues)
        if (q.create.obj_id == queue) return q.completed < seqno;
    return false;
  }

 private:
  static bool by_id(const Client* a, const Client* b) { return a->id < b->id; }

  static bool by_context(const Client* a, const Client* b) {
    return std::tie(a->context, a->id) < std::tie(b->context, b->id);
  }

  std::vector<Client*> clients_, contexts_;
};

}  // namespace idroid
