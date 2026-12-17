// SPDX-License-Identifier: GPL-3.0-or-later

// QA-only process limits and pidfd_open errno injection, never shipped in the PR.
#include <errno.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(int argc, char** argv) {
  if (argc < 5) return 2;
  unsigned long cap = strtoul(argv[1], NULL, 10);
  if (cap) {
    struct rlimit limit = {cap, cap};
    if (setrlimit(RLIMIT_NOFILE, &limit)) { perror("QA setrlimit"); return 2; }
  }
  int error = 0;
  if (!strcmp(argv[2], "ENOSYS")) error = ENOSYS;
  else if (!strcmp(argv[2], "EPERM")) error = EPERM;
  else if (!strcmp(argv[2], "EINVAL")) error = EINVAL;
  else if (strcmp(argv[2], "native")) return 2;
  if (error) {
    struct sock_filter filter[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_pidfd_open, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned)error),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog program = {sizeof filter / sizeof filter[0], filter};
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
        prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program)) {
      perror("QA seccomp"); return 2;
    }
  }
  execvp(argv[3], argv + 3);
  perror("QA execvp");
  return 2;
}
