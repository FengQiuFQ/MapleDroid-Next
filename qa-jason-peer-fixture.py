# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
text=Path("kernel/gpu.cpp").read_text()
def function(name):
 a=text.index("bool "+name+"(");b=text.index("{",a);at=b+1;level=1
 while level:
  level+=(text[at]=="{")-(text[at]=="}");at+=1
 return text[a:at]
a=text.index("    const int pfd = pidfd::open(peer.pid);");b=text.index("\n  }\n  ::close(fd);",a)
setup=text[a:b]
source=r"""#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include "pidfd.h"
#include "fileport.h"
using namespace idroid;
bool g_present=false;
std::string g_host;
int g_host_pidfd=-1;
pid_t g_host_pid=-1;
"""+function("has_host")+"\nvoid adopt_peer(pid_t pid) { ucred peer{}; peer.pid=pid; g_host_pid=pid;\n"+setup+"\n}\n"+r"""
int main(){
 alarm(10);
 assert(!has_host());g_present=true;assert(!has_host());
 int ends[2];assert(pipe(ends)==0);
 pid_t host=fork();assert(host>=0);
 if(host==0){close(ends[1]);char c;while(read(ends[0],&c,1)<0&&errno==EINTR){};_exit(0);}
 close(ends[0]);g_host="@fixture-host";adopt_peer(host);
 assert(g_host_pidfd>=fileport::kPrivate);
 assert(fcntl(g_host_pidfd,F_GETFD)&FD_CLOEXEC);assert(has_host());
 pid_t guest=fork();assert(guest>=0);
 if(guest==0){for(int fd=3;fd<1024;fd++)close(fd);assert(has_host());_exit(0);}
 int status=0;assert(waitpid(guest,&status,0)==guest&&status==0);
 close(ends[1]);assert(waitpid(host,&status,0)==host&&status==0);assert(!has_host());
 close(g_host_pidfd);g_host_pidfd=-1;
 assert(pipe(ends)==0);host=fork();assert(host>=0);
 if(host==0){close(ends[1]);char c;while(read(ends[0],&c,1)<0&&errno==EINTR){};_exit(0);}
 close(ends[0]);g_host_pid=host;assert(has_host());
 close(ends[1]);assert(waitpid(host,&status,0)==host&&status==0);assert(!has_host());
 puts("C016 actual has_host/private-pidfd setup: live, inherited, dead and PID fallback passed");
}
"""
Path("build/jason-c016/peer-life.cpp").write_text(source)
