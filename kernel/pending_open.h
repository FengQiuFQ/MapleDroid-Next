// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <unistd.h>

#include "lock.h"

namespace idroid {

// A locking open has a host fd before it can return one to the guest. Keep
// these stack reservations private to the parent across fork and spawn.
class PendingOpen {
 public:
  PendingOpen() = default;
  PendingOpen(const PendingOpen&) = delete;
  PendingOpen& operator=(const PendingOpen&) = delete;

  template <class Open>
  int start(Open open_file) {
    lock_.lock();
    fd_ = open_file();
    int error = errno;
    if (fd_ >= 0) {
      next_ = head_;
      head_ = this;
    }
    lock_.unlock();  // Never wait in flock with the fork snapshot locked.
    errno = error;
    return fd_;
  }

  void finish(bool failed) {
    Hold hold(lock_);
    auto** p = &head_;
    while (*p != this) p = &(*p)->next_;
    *p = next_;
    if (failed) close(fd_);  // No fork between removal and close.
  }

  static pid_t fork() {
    lock_.lock();
    pid_t child = ::fork();
    int error = errno;
    if (child == 0) {
      for (auto* p = head_; p; p = p->next_) close(p->fd_);
      head_ = nullptr;
    }
    lock_.unlock();
    errno = error;
    return child;
  }

 private:
  static inline Lock lock_;
  static inline PendingOpen* head_;
  PendingOpen* next_;
  int fd_;
};

}  // namespace idroid
