// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>

#include "lock.h"

namespace idroid {

// A locking open has a host fd before it can return one to the guest. Keep
// these stack reservations private to the parent across fork and spawn.
class PendingOpen {
 public:
  PendingOpen() = default;
  PendingOpen(const PendingOpen&) = delete;
  PendingOpen& operator=(const PendingOpen&) = delete;

  ~PendingOpen() {
    if (fd_ >= 0) finish(true);
  }

  // The caller has deferred O_TRUNC and made any creation exclusive. Pin
  // existing objects before deciding whether the actual open may wait for
  // a peer. Never reopen a mutable guest name after classifying it.
  int start(const char* path, int flags, mode_t mode = 0) {
    if (flags & O_NONBLOCK) return reserve(path, flags, mode);
    PendingOpen pin;
    char proc[64];
    if (!(flags & O_CREAT)) {
      int ref = pin.reserve(path, O_PATH | O_CLOEXEC | (flags & (O_NOFOLLOW | O_DIRECTORY)), 0);
      if (ref < 0) return -1;
      struct stat st;
      if (fstat(ref, &st) < 0) return -1;
      if (S_ISLNK(st.st_mode)) {
        errno = ELOOP;
        return -1;
      }
      snprintf(proc, sizeof proc, "/proc/self/fd/%d", ref);
      path = proc;
      flags &= ~O_NOFOLLOW;  // Already enforced on the pinned name.
      if (!S_ISREG(st.st_mode)) {
        // A FIFO may need a writer created by fork. Only its O_PATH pin
        // is reserved while we wait; the FIFO itself takes no flock.
        int fd = ::open(path, flags);
        if (fd < 0) return -1;
        Hold hold(lock_);
        return track(fd);
      }
    }
    int fd = reserve(path, flags, mode);
    if (fd >= 0 && fcntl(fd, F_SETFL, flags) < 0) {
      finish(true);  // A failed start must leave no reservation for a retry.
      return -1;
    }
    return fd;
  }

  // An implicit O_EXCL found a peer's file. If it vanished before we
  // could pin it, try creating once more. A second collision gets one
  // last lookup: churn or a dangling symlink must not keep us spinning.
  int after_exists(const char* path, int flags, mode_t mode, bool& created) {
    created = false;
    int fd = start(path, flags & ~O_CREAT);
    if (fd >= 0 || errno != ENOENT) return fd;
    fd = start(path, flags | O_EXCL, mode);
    if (fd < 0 && errno == EEXIST) return start(path, flags & ~O_CREAT);
    created = fd >= 0;
    return fd;
  }

  void finish(bool failed) {
    int error = errno;
    lock_.lock();
    auto** p = &head_;
    while (*p != this) p = &(*p)->next_;
    *p = next_;
    if (failed) close(fd_);  // No fork between removal and close.
    fd_ = -1;
    lock_.unlock();
    errno = error;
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
  int track(int fd) {
    fd_ = fd;
    next_ = head_;
    head_ = this;
    return fd;
  }

  int reserve(const char* path, int flags, mode_t mode) {
    lock_.lock();
    int fd = ::open(path, flags | O_NONBLOCK, mode);
    int error = errno;
    if (fd >= 0) track(fd);
    lock_.unlock();  // Never wait in flock with the fork snapshot locked.
    errno = error;
    return fd;
  }

  static inline Lock lock_;
  static inline PendingOpen* head_;
  PendingOpen* next_;
  int fd_ = -1;
};

}  // namespace idroid
