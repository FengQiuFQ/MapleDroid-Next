#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the production pipe wrapper with deterministic post-write interleavings."""

import pathlib
import subprocess
import tempfile


def main():
    source = pathlib.Path("kernel/bsd.cpp").read_text()
    start = source.index("bool pipe_reader_gone(int fd)")
    end = source.index("\nSys do_fcntl(", start)
    production = source[start:end]
    harness = r'''
#include <atomic>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

static volatile sig_atomic_t received;
static void caught(int signal) {
  if (signal == SIGPIPE) received = 1;
}

PRODUCTION

int main(int argc, char** argv) {
  assert(argc == 2);
  struct sigaction action{};
  action.sa_handler = caught;
  sigemptyset(&action.sa_mask);
  assert(sigaction(SIGPIPE, &action, nullptr) == 0);
  assert(sigaction(SIGUSR1, &action, nullptr) == 0);
  int pipefd[2], replacement[2];
  assert(pipe(pipefd) == 0 && pipe(replacement) == 0);
  // More than any default Linux pipe capacity: the write must block after progress.
  static char bytes[2 * 1024 * 1024];
  const bool external = strcmp(argv[1], "external") == 0;
  std::atomic<bool> returned{false}, reader_closed{false};
  pthread_t writer = pthread_self();
  std::thread reader([&] {
    char byte;
    assert(read(pipefd[0], &byte, 1) == 1);
    if (external) {
      // This SIGPIPE is external to write, and SIGUSR1 produces a short return.
      assert(pthread_kill(writer, SIGPIPE) == 0);
      assert(pthread_kill(writer, SIGUSR1) == 0);
      while (!returned.load(std::memory_order_acquire)) std::this_thread::yield();
    }
    assert(close(pipefd[0]) == 0);
    reader_closed.store(true, std::memory_order_release);
  });
  ssize_t result = pipe_write(pipefd[1], true, [&] {
    ssize_t n = write(pipefd[1], bytes, sizeof bytes);
    assert(n > 0 && n < static_cast<ssize_t>(sizeof bytes));
    if (external) {
      returned.store(true, std::memory_order_release);
      while (!reader_closed.load(std::memory_order_acquire)) std::this_thread::yield();
    } else {
      // The write has its original file description; only the numeric fd changes.
      assert(dup2(replacement[1], pipefd[1]) == pipefd[1]);
    }
    return n;
  }, [&](size_t n) { return n < sizeof bytes; });
  reader.join();
  close(pipefd[1]);
  close(replacement[0]);
  close(replacement[1]);
  const int expected = external ? 1 : 0;
  printf("%s: progress=%zd SIGPIPE=%d expected=%d\n", argv[1], result,
         static_cast<int>(received), expected);
  return received == expected ? 0 : 1;
}
'''
    with tempfile.TemporaryDirectory(prefix="pipe-sigpipe-") as directory:
        cpp = pathlib.Path(directory, "test.cpp")
        executable = pathlib.Path(directory, "test")
        cpp.write_text(harness.replace("PRODUCTION", production))
        subprocess.run(["c++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-pthread", str(cpp), "-o", str(executable)], check=True)
        failed = []
        for case in ("replace", "external"):
            try:
                result = subprocess.run([str(executable), case], timeout=10, check=False)
                if result.returncode:
                    failed.append(case)
            except subprocess.TimeoutExpired:
                failed.append(case + " (timeout)")
        if failed:
            raise SystemExit("pipe signal regression failed: " + ", ".join(failed))


if __name__ == "__main__":
    main()
