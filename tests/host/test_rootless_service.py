# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only real installer service functions, sockets, children and locks.

Private application registration and peer lookup are dependency seams here;
installtxn separately checks real owner publication and image/helper hashes.
Only absolute guest fixture paths and those seams are substituted. The wire,
allowlist, spawn, wait, preparation cache and activity lease are production code.
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile


def between(source, first, after):
    start = source.index(first)
    return source[start:source.index(after, start)]


def run(command, path, expected=None):
    result = subprocess.run(command, capture_output=True, text=True, timeout=90)
    log = result.stdout + result.stderr
    path.write_text(log)
    print(path.name, 'exit', result.returncode, flush=True)
    print(log, flush=True)
    if expected is None:
        assert result.returncode == 0, path
    else:
        assert result.returncode != 0 and expected in log, path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    assert os.environ.get('GITHUB_ACTIONS') == 'true'
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    repo = Path.cwd()
    source = (repo / 'guest/installer/idroid-installd.m').read_text()
    helper = (repo / 'guest/installer/idroid-pkgclient.c').read_text()
    restart = (repo / 'guest/installer/reboot_request.h').read_text()
    # Exact function/range boundaries; no second implementation of these paths.
    activity = between(source, 'static bool installLock(', '// ---- Rootless bootstrap')
    claim = between(source, 'static void processClaim(', 'static BOOL scan(')
    helper_wrapper = between(source, 'static BOOL removeHelper(', 'static BOOL canRetireInstall(')
    cleanup_anchor = source.index('    if ([bundleID isEqual:@"dev.idroid.install"] && clipboardContainer(ws, bundleID) &&')
    cleanup_call = source[cleanup_anchor:source.index('      NSLog(', cleanup_anchor)]
    assert '!removeHelperLocked(@"dev.idroid.clip", @"Clip.app"))' in cleanup_call

    preparation = between(source, 'static BOOL prepBootstrapOnce(void) {', '// ---- Scoped, peer-authenticated')
    framing = between(source, 'static const char kPkgSock[]', 'static BOOL pkgVerifySileoBundleDir(')
    paths = between(source, 'static BOOL pkgHasDotDot(', 'static void pkgKillByExactPath(')
    execution = between(source, 'static BOOL pkgRestartUserspace(', 'static void watchPkgService(')
    direct = between(helper, 'static int request_userspace_restart(', 'static int verify_caller(')
    write = between(helper, 'static int write_all(', 'static int read_all(')
    socket_setup = between(source, '      int suppress = 1;', '      dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED')
    # Extract the exact checked setsockopt call, replacing only accept-loop control.
    socket_setup = socket_setup.replace('close(cfd);\n        continue;', 'abort();')
    prelude = '''// SPDX-License-Identifier: GPL-3.0-or-later
#import <Foundation/Foundation.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "guest/installer/pkg_spawn.h"
static int g_activity_gate = -1;
static pthread_mutex_t g_activity_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned g_activity_count;
static pthread_mutex_t g_install_lock = PTHREAD_MUTEX_INITIALIZER;
static NSSet *g_packageBlocked;
static int claimPhase, claimAttempted;
static BOOL claimRetires, claimDeferred, helperCleanup;
static BOOL assistantCleanup(void);
static void (*claimHook)(void);
static NSDictionary *installDictionary(NSString *p) { (void)p; return @{@"id":@"synthetic.claim"}; }
static NSString *installAndReport(NSString *p, NSString **name, NSSet *blocked, BOOL *deferred) {
  (void)p; (void)name; (void)blocked; *deferred=claimDeferred;
  __atomic_store_n(&claimPhase,1,__ATOMIC_RELEASE);
  if (claimHook) claimHook();
  if (helperCleanup && !assistantCleanup()) abort();
  return nil;
}
static BOOL retireInstall(NSString *p) { (void)p; __atomic_store_n(&claimPhase,2,__ATOMIC_RELEASE); return claimRetires; }
static void alert(NSString *title, NSString *detail) { (void)title; (void)detail; }
static int repaired, helpers, registrations, resprings;
static BOOL registrationOK;
static BOOL realDirectory(NSString *p) { struct stat st; return !lstat(p.fileSystemRepresentation,&st) && S_ISDIR(st.st_mode); }
static BOOL absent(NSString *p) { struct stat st; return lstat(p.fileSystemRepresentation,&st) && errno==ENOENT; }
static void repairDpkgStatusVirtualPackages(void) { ++repaired; }
static void ensureManagedHelpers(void) { ++helpers; }
static BOOL registerJBApps(void) { ++registrations; return registrationOK; }
static BOOL authenticatePkgPeer(int fd, BOOL *reboot, NSString **root) { (void)fd; *reboot=NO; *root=@"ROOTLESS_FIXTURE_ROOT/caller-data"; return YES; }
static void pkgRestartSpringBoard(void) { ++resprings; }
static void kill_userspace_as_root(void) { ++resprings; }
'''
    body = (repo / 'tests/host/rootlessservice-main.inc').read_text()
    failures = {
        'gate': 'package worker must retain Android busy lease',
        'prep': 'failed child remains retryable',
        'sigpipe': 'disconnected client must not terminate installer',
        'registration': 'package result must include independent app registration status',
        'mv': 'mv must not remove a merely readable source',
        'reboot': 'restart without a boot session cannot acknowledge publication',
        'ipa-window': 'package registration waits through IPA journal retirement',
        'helper-lock': 'Assistant cleanup retains the transaction without recursive locking',
    }
    with tempfile.TemporaryDirectory(prefix='rl-', dir='/tmp') as temporary:
        for control in ('candidate', *failures):
            # Each executable gets an independent, short absolute guest root.
            root = Path(temporary) / control
            root.mkdir()
            lease = activity
            prep = preparation
            wire = execution
            setup = socket_setup
            reboot = direct
            transaction = claim
            cleanup_name = 'removeHelperLocked'
            if control == 'gate':
                lease = lease.replace('--g_activity_count == 0', '(--g_activity_count, 1)')
            elif control == 'prep':
                anchor = '  pthread_mutex_unlock(&lock);\n  return ok;'
                assert prep.count(anchor) == 1
                prep = prep.replace(anchor, '  prepared = YES;\n' + anchor)
            elif control == 'sigpipe':
                setup = ''
            elif control == 'registration':
                anchor = "      pkgSendFrame(cfd, 'A', &syncStatus, sizeof syncStatus);"
                assert wire.count(anchor) == 1
                wire = wire.replace(anchor, '      (void)syncStatus;')
            elif control == 'mv':
                anchor = '''strcmp(cmd, "mv") == 0 ? pkgIsWritablePath(argv[posIdx[k]]) :
                pkgIsReadableSourcePath(argv[posIdx[k]], sourceRoot)'''
                assert wire.count(anchor) == 1
                wire = wire.replace(anchor, 'pkgIsReadableSourcePath(argv[posIdx[k]], sourceRoot)')
            elif control == 'reboot':
                reboot = reboot.replace('return request_userspace_restart();', 'kill_userspace_as_root(); return 0;')
            elif control == 'helper-lock':
                cleanup_name = 'removeHelper'
            elif control == 'ipa-window':
                transaction = transaction.replace('  pthread_mutex_lock(&g_install_lock);', '').replace(
                    '  pthread_mutex_unlock(&g_install_lock);', '')
            cleanup = ('static BOOL removeHelperLocked(NSString *ident, NSString *name) { '
                       '(void)ident; (void)name; return YES; }\n' + helper_wrapper +
                       'static BOOL assistantCleanup(void) { return ' + cleanup_name +
                       '(@"dev.idroid.clip", @"Clip.app"); }\n')
            code = '\n'.join((prelude, restart, cleanup, lease, prep, framing, paths, wire, write, reboot, transaction,
                               'static void prepare_socket(int cfd) {\n' + setup + '\n}', body))
            # Keep literal guest paths matched together; no operation reaches a
            # developer or runner rootless tree. /tmp is still the read-only source class.
            for old, new in (('/private/var/idroid', str(root / 'idroid')),
                             ('/private/var/jb', str(root / 'jb')),
                             ('/var/jb', str(root / 'jb'))):
                code = code.replace(old, new)
            code = code.replace('ROOTLESS_FIXTURE_ROOT', str(root))
            path = output / (control + '.m')
            path.write_text(code)
            executable = output / control
            run(['xcrun', '--sdk', 'macosx', 'clang', '-fobjc-arc', '-fblocks', '-Wno-unused-function',
                 '-Wno-unused-variable', '-I', str(repo), str(path), '-framework', 'Foundation',
                 '-o', str(executable)], output / (control + '-compile.log'))
            run([str(executable)], output / (control + '.log'), failures.get(control))
    print(f'real package service and {len(failures)} precise compiling behavior controls passed')


if __name__ == '__main__':
    main()
