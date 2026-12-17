// SPDX-License-Identifier: GPL-3.0-or-later

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>

extern ssize_t __pwritev_nocancel(int, const struct iovec *, int, off_t);

static volatile sig_atomic_t received;
static void caught(int sig) {
  if (sig == SIGPIPE) received = 1;
}

// Read one byte to prove the writer made progress. Keep the reader alive
// until the writer returns, so only the child's kill can generate SIGPIPE.
static int interrupted_writev(void) {
  static char data[2 * 1024 * 1024];
  int p[2], done[2];
  struct sigaction sa = {.sa_handler = caught};
  sigemptyset(&sa.sa_mask);
  sigset_t set, old;
  sigemptyset(&set);
  sigaddset(&set, SIGPIPE);
  if (pipe(p) || pipe(done) || fcntl(p[1], F_SETNOSIGPIPE, 1) ||
      sigaction(SIGPIPE, &sa, NULL) || sigaction(SIGUSR1, &sa, NULL) ||
      sigprocmask(SIG_BLOCK, &set, &old)) return 1;
  pid_t writer = getpid(), child = fork();
  if (child < 0) return 1;
  if (child == 0) {
    close(p[1]);
    close(done[1]);
    char c;
    if (read(p[0], &c, 1) != 1 || kill(writer, SIGPIPE) || kill(writer, SIGUSR1)) _exit(1);
    struct pollfd ack = {done[0], POLLIN, 0};
    _exit(poll(&ack, 1, 3000) == 1 && read(done[0], &c, 1) == 0 ? 0 : 1);
  }
  close(p[0]);
  close(done[0]);
  struct iovec v[] = {{data, 1}, {data + 1, sizeof data - 1}};
  ssize_t n = writev(p[1], v, 2);
  close(done[1]);
  close(p[1]);
  int status;
  if (waitpid(child, &status, 0) != child || status ||
      sigprocmask(SIG_SETMASK, &old, NULL)) return 1;
  return n <= 0 || n >= (ssize_t)sizeof data || !received;
}

int main(void) {
  char name[] = "/tmp/idroid_pwritev_XXXXXX";
  int fd = mkstemp(name);
  if (fd < 0 || unlink(name) || write(fd, "abcdefgh", 8) != 8) return 1;
  struct iovec pieces[] = {{"X", 1}, {"", 0}, {"YZ", 2}};
  char result[8];
  if (pwritev(fd, pieces, 3, 1) != 3 || __pwritev_nocancel(fd, pieces, 3, 5) != 3 ||
      lseek(fd, 0, SEEK_CUR) != 8 || pread(fd, result, sizeof result, 0) != sizeof result ||
      memcmp(result, "aXYZeXYZ", sizeof result)) return 1;
  if (pwritev(-1, pieces, 3, 0) != -1 || errno != EBADF) return 1;
  close(fd);
  if (interrupted_writev()) return 1;
  puts("done");
  return 0;
}
