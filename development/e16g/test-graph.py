"""Compare the actual encoder with the pinned WoA playback builder, offline only."""
import hashlib, os, subprocess
from pathlib import Path
t=Path(os.environ.get("TREE","../unixnu/out/socrates/ios-27.0.1-24A446/socrates_ios27/tree"))/"kits/sheng"
r=Path("ref/woa-playback.c").read_bytes()
assert hashlib.sha256(r).hexdigest()=="8abbfb6a3b47230ddbd1a43e9d86e2a2c1ff4c7b51aefde83df6d5a7c456d3e6"
r=r.decode()
ref=r[r.index("static uint32_t PutU32("):r.index("/* ===",r.index("static VOID ArStopAndCloseGraph("))]
defs=r[r.index("#define APM_MODULE_INSTANCE_ID"):r.index("/* CS35L43 Register Offsets")]
source=r"""
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "ShengAudioReach.h"
#include "../SocratesPlayback.h"
#define QCOMAUD_SAMPLE_RATE 48000
#define TRUE true
#define FALSE false
#define BOOLEAN bool
#define VOID void
#define ExAllocatePool2(x,size,y) calloc(1,size)
#define ExFreePoolWithTag(buf,x) free(buf)
#define RtlCopyMemory memcpy
#define RtlZeroMemory(p,n) memset(p,0,n)
#define QcomAudLogFmt(...) ((void)0)
struct GLINK_CTX { unsigned rsp_pay_len; uint32_t rsp_pay[1]; };
static uint32_t Le32(const uint32_t *p){return *p;}
static unsigned count=0;
static bool GprSendSync(GLINK_CTX *g,unsigned dst,unsigned src,unsigned token,unsigned opcode,const void *body,unsigned size,unsigned){
  constexpr uint64_t address=0x1d0000000ULL;
  unsigned char packet[600]={};
  unsigned len=0;
  switch(count++){
    case 0:len=socplay::openPacket(packet,sizeof packet,token);break;
    case 1:len=socplay::mapPacket(packet,sizeof packet,token,address,65536);g->rsp_pay_len=4;g->rsp_pay[0]=42;break;
    case 2:len=socplay::configSink(packet,sizeof packet,token);break;
    case 3:{const ArFormat fmt={48000,16,2};len=ar_config_playback_stream(packet,sizeof packet,socplay::client,token,&fmt);break;}
    case 4:len=socplay::configSource(packet,sizeof packet,token);break;
    case 5:case 6:case 7:case 8:len=socplay::control(packet,sizeof packet,token,opcode);break;
    case 9:len=socplay::unmapPacket(packet,sizeof packet,token,42);break;
    default:abort();
  }
  const uint32_t header[]={(size+24)<<8|0x60,0x302,src,dst,token,opcode};
  if(len!=size+24 || memcmp(packet,header,24))fprintf(stderr,"packet %u size=%u expected=%u\n",count,len,size+24);
  assert(len==size+24 && !memcmp(packet,header,24));
  for(unsigned i=0;i<size;i++)if(packet[i+24]!=static_cast<const unsigned char*>(body)[i]){
    fprintf(stderr,"packet %u offset %u got %x expected %x\n",count,i+24,packet[i+24],static_cast<const unsigned char*>(body)[i]);
    abort();
  }
  return true;
}
""" +defs+ref+r"""
int main(){
  GLINK_CTX g{};
  uint32_t handle=0;
  assert(ArOpenAndStartGraph(&g,0x1d0000000ULL,65536,&handle)&&handle==42);
  ArStopAndCloseGraph(&g,handle);
  assert(count==10);
  uint8_t p[568]={};
  for(unsigned n=0;n<568;n++)assert(!socplay::openPacket(p,n,9));
  assert(!socplay::openPacket(nullptr,568,9));
  assert(!socplay::mapPacket(p,568,9,0x1001,65536));
  assert(!socplay::mapPacket(p,568,9,0x1000,0));
  assert(!socplay::configSink(p,127,9)&&!socplay::configSource(p,87,9));
  assert(!socplay::control(p,71,9,AR_OP_GRAPH_START));
  assert(ar_write(p,568,socplay::client,9,0x1d0000000ULL,42,1920)==68);
  const uint32_t expected[]={0x4460,0x302,CLIENT_GPR_PORT,MIID_WR_SHMEM,9,DATA_CMD_WR_SH_MEM_EP_DATA_BUFFER_V2,
    0xd0000000,1,42,1920,0,0,0,0,0,0,0};
  assert(!memcmp(p,expected,sizeof expected));
  puts("PASS WoA-socrates 10 command packets, DMA write, truncated buffers and alignment");
}
"""
Path('tests').mkdir(exist_ok=True)
Path('tests/graph.cpp').write_text(source)
flags=['-fsanitize=address,undefined','-I',str(t),'-Wall','-Wextra','-Werror']
def run(*args):subprocess.run(args,check=True)
for name in ['ShengGpr','ShengAudioReach']:
    run('/usr/bin/clang','-std=c11',*flags,'-c',str(t/(name+'.c')),'-o','tests/'+name+'.o')
run('/usr/bin/clang++','-std=c++17',*flags,'tests/graph.cpp','tests/ShengGpr.o','tests/ShengAudioReach.o','-o','tests/graph')
run('tests/graph')
