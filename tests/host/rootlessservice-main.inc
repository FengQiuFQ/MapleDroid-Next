// SPDX-License-Identifier: GPL-3.0-or-later
static const char *fixture = "ROOTLESS_FIXTURE_ROOT";
static void need(BOOL ok, const char *why) {
  if (!ok) { fprintf(stderr,"FAIL %s\n",why); exit(1); }
  printf("ok %s\n",why);
}
static NSString *loc(const char *leaf) {
  return [[NSString stringWithUTF8String:fixture] stringByAppendingPathComponent:[NSString stringWithUTF8String:leaf]];
}
static void put(NSString *path, NSString *contents) {
  need([NSFileManager.defaultManager createDirectoryAtPath:path.stringByDeletingLastPathComponent
       withIntermediateDirectories:YES attributes:nil error:nil], "fixture parent");
  need([contents writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nil], "fixture file");
  need(chmod(path.fileSystemRepresentation,0755)==0,"fixture executable");
}
static BOOL can_lock(void) {
  pid_t child=fork(); need(child>=0,"create independent Android lock observer");
  if (!child) {
    struct flock lock={.l_start=0,.l_len=1,.l_type=F_WRLCK,.l_whence=SEEK_SET};
    _exit(fcntl(g_activity_gate,F_SETLK,&lock)==0 ? 0 : 1);
  }
  int status=0; need(waitpid(child,&status,0)==child && WIFEXITED(status),"lock observer exits");
  return WEXITSTATUS(status)==0;
}
static void *worker(void *opaque) {
  (void)opaque;
  need(beginInstallActivity(),"begin concurrent package activity");
  return NULL;
}
static void *serve(void *opaque) {
  int fd=(int)(intptr_t)opaque;
  @autoreleasepool { prepare_socket(fd); handlePkgClient(fd); }
  return NULL;
}
static NSArray *request(NSArray<NSString *> *arguments) {
  int sockets[2]; need(socketpair(AF_UNIX,SOCK_STREAM,0,sockets)==0,"request socketpair");
  pthread_t thread; need(pthread_create(&thread,NULL,serve,(void *)(intptr_t)sockets[1])==0,"request worker");
  uint32_t header[]={kPkgMagic,(uint32_t)arguments.count};
  need(write_all(sockets[0],header,sizeof header)==0,"send request header");
  for (NSString *argument in arguments) {
    NSData *bytes=[argument dataUsingEncoding:NSUTF8StringEncoding]; uint32_t size=(uint32_t)bytes.length;
    need(write_all(sockets[0],&size,sizeof size)==0 && write_all(sockets[0],bytes.bytes,size)==0,"send argument");
  }
  shutdown(sockets[0],SHUT_WR);
  NSMutableArray *frames=[NSMutableArray array];
  uint8_t frame[5];
  while (pkgReadAll(sockets[0],frame,sizeof frame)) {
    uint32_t size; memcpy(&size,frame+1,4); need(size<1024*1024,"bounded reply");
    NSMutableData *data=[NSMutableData dataWithLength:size];
    need(!size || pkgReadAll(sockets[0],data.mutableBytes,size),"complete reply");
    [frames addObject:@[@(frame[0]),data]];
  }
  close(sockets[0]); need(pthread_join(thread,NULL)==0,"request worker done");
  return frames;
}
static int status(NSArray *frames, int tag) {
  for (NSArray *frame in frames) if ([frame[0] intValue]==tag) {
    NSData *data=frame[1]; int32_t code=-100;
    need(data.length==sizeof code,"status width"); memcpy(&code,data.bytes,sizeof code); return code;
  }
  return -100;
}
static int frames_before(NSArray *frames, int first, int last) {
  int a=-1,b=-1,i=0;
  for (NSArray *frame in frames) { if ([frame[0] intValue]==first) a=i; if ([frame[0] intValue]==last) b=i; ++i; }
  return a>=0 && b>a;
}
static pthread_t packageReader;
static BOOL claimProtected, claimBlocked;
static void *read_claim(void *unused) {
  (void)unused;
  int result=pthread_mutex_trylock(&g_install_lock);
  if (result == 0) {
    claimProtected=__atomic_load_n(&claimPhase,__ATOMIC_ACQUIRE)==2;
    claimBlocked=[g_packageBlocked containsObject:@"synthetic.claim"];
    __atomic_store_n(&claimAttempted,1,__ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_install_lock);
    return NULL;
  }
  __atomic_store_n(&claimAttempted,1,__ATOMIC_RELEASE);
  need(result==EBUSY,"package registration observes held IPA mutex");
  pthread_mutex_lock(&g_install_lock);
  claimProtected=__atomic_load_n(&claimPhase,__ATOMIC_ACQUIRE)==2;
  claimBlocked=[g_packageBlocked containsObject:@"synthetic.claim"];
  pthread_mutex_unlock(&g_install_lock);
  return NULL;
}
static void interleave_claim(void) {
  __atomic_store_n(&claimAttempted,0,__ATOMIC_RELEASE);
  need(pthread_create(&packageReader,NULL,read_claim,NULL)==0,"start package reconciliation inside IPA transaction");
  while (!__atomic_load_n(&claimAttempted,__ATOMIC_ACQUIRE)) usleep(100);
}
int main(void) {
  @autoreleasepool {
    claimHook=interleave_claim;
    for (int pass=0;pass<2;++pass) {
      g_packageBlocked=[NSSet set]; claimRetires=pass==0;
      processClaim(@"synthetic-entry",[NSMutableSet set]);
      need(pthread_join(packageReader,NULL)==0,"reconciliation completes after claim");
      need(claimProtected,"package registration waits through IPA journal retirement");
      need(claimBlocked==!claimRetires,"failed retirement publishes blocked ID before releasing package registration");
    }
    claimHook=NULL;
    pid_t cleanup=fork(); need(cleanup>=0,"create Assistant cleanup observer");
    if (!cleanup) {
      alarm(2); helperCleanup=YES; claimRetires=YES;
      processClaim(@"synthetic-entry",[NSMutableSet set]);
      _exit(0);
    }
    int cleaned=0;
    need(waitpid(cleanup,&cleaned,0)==cleanup && WIFEXITED(cleaned) && !WEXITSTATUS(cleaned),
         "Assistant cleanup retains the transaction without recursive locking");
    put(loc(".gate"),@""); g_activity_gate=open(loc(".gate").fileSystemRepresentation,O_RDWR);
    need(g_activity_gate>=0 && can_lock(),"idle installer permits Android stop check");
    need(beginInstallActivity(),"begin main inbox activity");
    pthread_t thread; need(pthread_create(&thread,NULL,worker,NULL)==0 && pthread_join(thread,NULL)==0,"concurrent activity joins");
    need(endInstallActivity(),"end main inbox activity");
    need(!can_lock(),"package worker must retain Android busy lease");
    need(endInstallActivity() && can_lock(),"last worker releases Android busy lease");
    need(!endInstallActivity(),"unbalanced release is reported");

    put(loc("jb/prep_bootstrap.sh"),@"exit 23\n");
    put(loc("jb/bin/sh"),@"not an executable format");
    need(!prepBootstrapOnce() && repaired==0 && helpers==0,"failed spawn does not publish preparation");
    unlink(loc("jb/bin/sh").fileSystemRepresentation);
    need(symlink("/bin/sh",loc("jb/bin/sh").fileSystemRepresentation)==0,"real bootstrap shell");
    need(!prepBootstrapOnce() && repaired==0 && helpers==0,"failed child remains retryable");
    put(loc("jb/prep_bootstrap.sh"),@"exit 0\n");
    need(prepBootstrapOnce() && repaired==1 && helpers==1,"successful retry must run preparation before publication");
    put(loc("jb/prep_bootstrap.sh"),@"exit 99\n");
    need(prepBootstrapOnce() && repaired==1 && helpers==1,"successful preparation is cached");

    int sockets[2]; need(socketpair(AF_UNIX,SOCK_STREAM,0,sockets)==0,"disconnect socketpair");
    prepare_socket(sockets[0]); // the accept path prepares a live socket, before a peer can disappear
    close(sockets[1]); // genuine peer disconnect, before either process can send
    // No Foundation work runs in this child; use SIG_DFL to catch the old fatal write.
    pid_t child=fork(); need(child>=0,"create disconnect writer");
    if (!child) {
      signal(SIGPIPE,SIG_DFL);
      _exit(pkgWriteAll(sockets[0],"reply",5) ? 2 : 0);
    }
    close(sockets[0]); int result=0;
    pid_t reaped=waitpid(child,&result,0);
    printf("disconnect writer: pid=%d status=%d signal=%d exit=%d\n",(int)reaped,result,
           WIFSIGNALED(result) ? WTERMSIG(result) : 0,WIFEXITED(result) ? WEXITSTATUS(result) : -1);
    need(reaped==child && WIFEXITED(result) && WEXITSTATUS(result)==0,
         "disconnected client must not terminate installer");

    put(loc("jb/usr/bin/apt-get"),[NSString stringWithFormat:@"#!/bin/sh\nprintf done >> '%@'\nprintf package-output\nexit 0\n",loc("transactions")]);
    registrationOK=NO;
    NSArray *reply=request(@[@"apt-get",@"install",@"synthetic.no-network"]);
    need(status(reply,'X')==0 && status(reply,'A')==1 && frames_before(reply,'A','X'),
         "package result must include independent app registration status");
    int calls=registrations;
    need(status(request(@[@"uicache"]),'X')==1 && registrations==calls+1,"uicache reports registration failure");
    registrationOK=YES;
    need(status(request(@[@"uicache"]),'X')==0,"registration retry succeeds");
    need([[NSString stringWithContentsOfFile:loc("transactions") encoding:NSUTF8StringEncoding error:nil] isEqual:@"done"],
         "registration retry does not replay the package transaction");

    put(loc("caller-data/readable"),@"preserve source"); put(loc("jb/tmp/.keep"),@"");
    NSString *outside=loc("caller-data/readable"), *destination=loc("jb/tmp/copied");
    // The real helpers run; only their absolute guest prefix is fixture-local.
    unlink(loc("jb/usr/bin/cp").fileSystemRepresentation); unlink(loc("jb/usr/bin/mv").fileSystemRepresentation);
    need(symlink("/bin/cp",loc("jb/usr/bin/cp").fileSystemRepresentation)==0 &&
         symlink("/bin/mv",loc("jb/usr/bin/mv").fileSystemRepresentation)==0,"real file helpers");
    need(status(request(@[@"mv",outside,destination]),'X')==1 && access(outside.fileSystemRepresentation,F_OK)==0,
         "mv must not remove a merely readable source");
    need(status(request(@[@"cp",outside,destination]),'X')==0 && access(outside.fileSystemRepresentation,F_OK)==0 &&
         [[NSData dataWithContentsOfFile:outside] isEqual:[NSData dataWithContentsOfFile:destination]],
         "cp preserves readable source and publishes in writable package scope");
    put(loc("other-app/private"),@"other app data");
    NSString *link=loc("caller-data/escape"), *denied=loc("jb/tmp/denied");
    need(symlink(loc("other-app/private").fileSystemRepresentation,link.fileSystemRepresentation)==0,
         "cross-container symlink fixture");
    need(status(request(@[@"cp",loc("other-app/private"),denied]),'X')==1 &&
         status(request(@[@"cp",link,denied]),'X')==1 && absent(denied),
         "copy source is bound to the authenticated container, including symlinks");

    put(loc("idroid/.keep"),@"");
    char *args[]={(char *)"ldrestart",NULL};
    need(run_direct_reboot_as_root("/var/jb/usr/bin/ldrestart",1,args)!=0,
         "restart without a boot session cannot acknowledge publication");
    put(loc("idroid/boot-session"),@"12345678-1234-1234-1234-123456789abc\n");
    need(run_direct_reboot_as_root("/var/jb/usr/bin/ldrestart",1,args)==0 &&
         [[NSString stringWithContentsOfFile:loc("idroid/reboot-request") encoding:NSUTF8StringEncoding error:nil] isEqual:@"12345678-1234-1234-1234-123456789abc\n"] &&
         resprings==0,"root helper must request a complete userspace restart");
    unlink(loc("idroid/reboot-request").fileSystemRepresentation);
    need(run_direct_reboot_as_root("/var/jb/usr/bin/sbreload",1,args)==0 && resprings==1 &&
         access(loc("idroid/reboot-request").fileSystemRepresentation,F_OK)!=0,"sbreload remains a respring");
    need(pkgRestartUserspace(),"authenticated server publishes the same restart request");
    close(g_activity_gate);
    puts("rootless service passed");
  }
  return 0;
}
