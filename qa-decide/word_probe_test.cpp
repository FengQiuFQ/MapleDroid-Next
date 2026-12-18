// SPDX-License-Identifier: GPL-3.0-or-later
// Counts are confined to this fixture. No wrappers are linked into measured kernels.
#include <algorithm>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <string>
#include "word_probe.hpp"
static int clocks, usages;
static bool fail;
static std::vector<std::string> lines;
extern "C" int __wrap_clock_gettime(clockid_t, timespec* t) {
  ++clocks; errno=EIO; if (fail) return -1;
  t->tv_sec=0;t->tv_nsec=1000*clocks;return 0;
}
extern "C" int __wrap_getrusage(int who, rusage* u) {
  assert(who==RUSAGE_THREAD);++usages;errno=EIO;
  if(fail)return -1;
  *u={};u->ru_minflt=usages*3;u->ru_majflt=usages;return 0;
}
void idroid::logf(const char* f,...) {
 char b[2048];va_list a;va_start(a,f);vsnprintf(b,sizeof b,f,a);va_end(a);lines.emplace_back(b);errno=EBADF;
}
int main() {
 std::vector<std::pair<uint64_t,uint32_t>> words{{16384-16,1},{16384-4,2},{16384,3}};
 auto a=idroid::qa::word_geometry(words,4096);assert(a.valid && a.pages==2 && a.full_bytes==32768 && a.span_bytes==20 && a.full_host_pages==8 && a.span_host_pages==2);
 auto b=idroid::qa::word_geometry(words,16384);assert(b.valid && b.full_host_pages==b.span_host_pages && b.span_bytes==20);
 assert(!idroid::qa::word_geometry(words,65536).valid);
 for (const char* e:{"0","1"}) {
  setenv("IDROID_QA_WORDSPAN",e,1);clocks=usages=0;lines.clear();errno=ENOTTY;
  { idroid::qa::WordSpanProbe p(words); }
  assert(errno==ENOTTY);
  if(e[0]=='0'){assert(!clocks && !usages && lines.empty());}
  else {assert(clocks==4 && usages==2 && lines.size()==1);assert(lines[0].find("minflt=3 majflt=1")!=std::string::npos);}
 }
 words.clear();clocks=usages=0;lines.clear();
 {idroid::qa::WordSpanProbe p(words);}
 assert(!clocks && !usages && lines.size()==1 && lines[0].find("hit=0")!=std::string::npos && lines[0].find("cpu_ns=-1")!=std::string::npos);
 words={{0,0}};fail=true;clocks=usages=0;lines.clear();
 {idroid::qa::WordSpanProbe p(words);}
 assert(clocks==4 && usages==2 && lines.size()==1 && lines[0].find("cpu_ns=-1")!=std::string::npos);
 puts("word observer: fixed boundary calls, no-hit/disabled, real byte geometry and unknown failures verified");
}
