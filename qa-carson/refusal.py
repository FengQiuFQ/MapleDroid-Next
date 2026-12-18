# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay real lookup, key and storage code. Mock the synchronous device and count work."""
from pathlib import Path
import subprocess as sp, os, sys
old=Path(sys.argv[1]).read_text()
new=Path(sys.argv[2]).read_text()
vg=Path(sys.argv[3])
outdir=Path(sys.argv[4])
outdir.mkdir(parents=True,exist_ok=True)

def section(s,a,b):
    p=s.index(a)
    return s[p:s.index(b,p)]
def cls(s,name):
    admission=section(s,'      c.calls++;','    }\n    const auto began')
    hashkey=section(s,'  bool pipeline_refusal_key(', '  // A pipeline the device would not make:')
    fields=section(s,'  struct RefusedPipeline {','  std::map<uint64_t, std::unique_ptr<Client>>')
    lookup=section(s,'        uint64_t refusal_key = 0;', '        // The answers the client waits for')
    store=section(s,'        if (!deferred && reply_type == RGFX_EVT_PIPELINE_REFLECTION && r == kIOReturnSuccess)', '        if (r != kIOReturnSuccess) return r;')
    admission=admission.replace('c.calls++;','')
    hashkey=hashkey.replace('uint64_t h =','hashes++; uint64_t h =').replace('for (size_t i = 0; i < n;', 'bytes+=n; for (size_t i = 0; i < n;')
    hashkey=hashkey.replace('[&h]', '[&h,this]')
    lookup=lookup.replace('auto it = refused_pipelines_.find','lookups++; auto it = refused_pipelines_.find')
    return 'struct '+name+' {\n'+hashkey+fields+r"""
 std::mutex lock_,post_lock_;
 std::atomic<uint64_t> hashes{},bytes{},lookups{},posts{};
 uint64_t seqno_=0;
 void pipeline_refused(int,uint32_t,const uint8_t*,uint64_t,uint32_t){}
 int submit(uint32_t type,uint64_t obj_id,const uint8_t* struct_in,uint64_t size, uint32_t cap,
            std::vector<uint8_t>&struct_out,uint64_t*out,int rc,uint32_t status,int shorty,bool wait){
   struct{uint32_t struct_out_max;}rq{cap};
   struct{int name=0;unsigned refusal_cache_hits=0;} c;
   [[maybe_unused]] bool check_refusals=false;
   const bool defer_asked=false, deferred=false, shared_asked=false;
   const bool pipeline=rgfxSubmitIsPipelineCreate(type);
   {std::lock_guard<std::mutex> admit(lock_);
""" +admission+'\n}\n'+lookup+r"""
    auto& reply=struct_out;
    const uint32_t reply_type=RGFX_EVT_PIPELINE_REFLECTION;
    const int r=rc;
    if(wait) {go++;while(go<2)std::this_thread::yield();}
    ++posts;
    RgfxPipelineReflection re{};
    {std::lock_guard<std::mutex> l(post_lock_); re.header.seqno=++seqno_;}
    out[0]=re.header.seqno;
    re.obj_id=obj_id;
    re.status=status;
    reply.resize(sizeof re+16);
    memcpy(reply.data(),&re,sizeof re);
    if(shorty)reply.resize(7);
""" +store+r"""
    if(r!=0)return r;
    reply.resize(std::min<size_t>({reply.size(),cap,kLifecycleReplyMax}));
    return 0;
 }
};
"""
prog=r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <random>
#include <unordered_map>
#include <vector>
#include "RgfxSubmitGate.hpp"
constexpr int kIOReturnSuccess=0;
constexpr size_t kLifecycleReplyMax=128;
constexpr bool g_verbose=true;
std::atomic<int> go{};
"""+cls(old,'A')+cls(new,'B')+r"""
constexpr uint32_t R=RGFX_CMD_RENDER_PIPELINE_CREATE,C=RGFX_CMD_COMPUTE_PIPELINE_CREATE,M=RGFX_CMD_MESH_RENDER_PIPELINE_CREATE;
template<typename T>
auto trial(T&t,uint32_t kind,uint64_t id,int desc,int cap=128,int rc=0,int status=0,int shorty=0,bool wait=false,size_t len=2048){
  std::vector<uint8_t> data(len,0);
  memcpy(data.data(),&kind,4);memcpy(data.data()+sizeof(RgfxMsgHeader),&id,8);
  data.back()=desc;
  std::vector<uint8_t> answer;
  uint64_t out=0;
  auto result=t.submit(kind,id,data.data(),len,cap,answer,&out,rc,status,shorty,wait);
  return std::make_tuple(result,out,answer);
}
template<typename T> void expire(T&t){
  for(auto&kv:t.refused_pipelines_)kv.second.at-=std::chrono::seconds(40);
}
template<typename T>void race(T&t){
  go=0;
  auto run=[&](int i){trial(t,R,i,1,128,0,2,0,true);};
  std::thread t0(run,1),t1(run,2);
  t0.join();t1.join();
  assert(t.refused_pipelines_.size()==1&&t.posts==2);
  auto [r,id,v]=trial(t,R,3,1);
  RgfxPipelineReflection got{};
  assert(v.size()>=sizeof got);
  memcpy(&got,v.data(),sizeof got);
  assert(r==0&&id==3&&got.status==2&&got.header.seqno==3&&got.obj_id==3&&t.posts==2);
}
int main(){
 A a;B b;
 assert(sizeof(RgfxRenderPipelineCreate)<2048);
 std::mt19937 rng(154);
 unsigned count=0;
 auto check=[&](auto...args){
   auto x=trial(a,args...),y=trial(b,args...);
   assert(x==y&&a.posts==b.posts&&a.refused_pipelines_.size()==b.refused_pipelines_.size());
   for(auto& kv:a.refused_pipelines_)assert(b.refused_pipelines_.at(kv.first).reply==kv.second.reply);
   count++;
 };
 for(int i=0;i<199;i++)check(R,i,1);
 printf("199 synthetic successes, 2048B descriptor: hashes %llu -> %llu, lookups %llu -> %llu, bytes %llu -> %llu\n",
   (unsigned long long)a.hashes,(unsigned long long)b.hashes,(unsigned long long)a.lookups,(unsigned long long)b.lookups,(unsigned long long)a.bytes,(unsigned long long)b.bytes);
 assert(a.hashes==199&&a.lookups==199&&b.hashes==0&&b.lookups==0);
 for(auto k:{R,C}){
   check(k,81,7,128,1,1);check(k,82,7,128,0,1,1);
   check(M,83,7,128,0,1);check(k,84,7,128,0,1,0,false,24);
   assert(b.refused_pipelines_.empty());
   check(k,85,7,12,0,1);
   assert(b.refused_pipelines_.size()==1);
   auto posts=b.posts.load();
   for(unsigned cap:{0,1,17,68,80,128,1024})check(k,86+cap,7,cap);
   assert(b.posts==posts);
   check(k,87,9);assert(b.posts==posts+1);
   expire(a);expire(b);
   check(k,88,7);
   assert(b.posts==posts+2&&b.refused_pipelines_.empty());
 }
 for(int i=0;i<10000;i++){
   if(i%170==0){expire(a);expire(b);}
   check((i%5==1)?C:(i%5==2)?M:R,i+111,rng()%151,rng()%192,rng()%13==1,rng()%6==1,rng()%41==1);
 }
 for(int i=0;i<50;i++){A u;B v;race(u);race(v);}
 printf("%u reply/cache comparisons + 50 paired races passed\n", count);
}
"""
cpp=outdir/'replay-refusal.cpp'
cpp.write_text(prog)
flags=['-std=c++17','-O1','-g','-Wall','-Wextra','-Werror','-pthread',
       '-fsanitize=address,undefined','-fno-omit-frame-pointer',
       '-I',str(vg/'crates/reims-vgpu-graphics/include'),'-I',str(vg/'guest/kext/src')]
binary=outdir/'refusal'
sp.run([os.environ.get('CXX','c++'),*flags,str(cpp),'-o',str(binary)],check=True,timeout=90)
sp.run([str(binary)],check=True,timeout=60)
