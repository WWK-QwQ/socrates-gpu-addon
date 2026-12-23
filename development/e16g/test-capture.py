"""Validate the actual capture packets and reject stale or malformed DMA completions."""
from pathlib import Path
import os
import subprocess

root = Path(os.environ["T"])
reference = Path("ref/qcom_aud_hw.c").read_text()
defs = reference[reference.index("#define APM_MODULE_INSTANCE_ID"):reference.index("/* CS35L43 Register Offsets")]
helpers = reference[reference.index("static uint32_t PutU32("):reference.index("static uint32_t PutProp(")]
helpers += reference[reference.index("static uint32_t PutProp("):].split("\n}",1)[0]+"\n}\n"
graph = reference[reference.index("static BOOLEAN TryCapGraphOpen("):reference.index("static VOID ArStopAndCloseCaptureGraph(")]
capture_defs = "\n".join(line for line in reference.splitlines() if line.startswith(("#define SG_CAP_", "#define CONT_CAP_", "#define MIID_CAP_")))
src = r'''
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "ShengAudioReach.h"
#include "../SocratesPlayback.h"
#include "../SocratesCapture.h"
#include "../ref/qcom_mic_hw.h"
#define FALSE false
#define TRUE true
#define BOOLEAN bool
#define QCOMAUD_SAMPLE_RATE 48000
#define ExAllocatePool2(x,size,y) calloc(1,size)
#define ExFreePoolWithTag(buf,x) free(buf)
#define RtlCopyMemory memcpy
#define RtlZeroMemory(p,n) memset(p,0,n)
#define QcomAudLogFmt(...) ((void)0)
struct GLINK_CTX { unsigned rsp_pay_len; uint32_t rsp_pay[1]; };
static uint32_t Le32(const uint32_t *p){return *p;}
constexpr uint64_t base=0x1d0000000ULL;
static unsigned count;
static bool GprSendSync(GLINK_CTX *g,unsigned dst,unsigned src,unsigned token,unsigned opcode,const void *body,unsigned size,unsigned) {
    unsigned char packet[568]={};
    unsigned len=0;
    switch(count++){
    case 0:len=socmic::openPacket(packet,sizeof packet,token);break;
    case 1:
        len=socplay::mapPacket(packet,sizeof packet,token,base+socmic::offset,socmic::mapBytes);
        g->rsp_pay_len=4;g->rsp_pay[0]=42;
        break;
    case 2:case 3:len=socmic::config(packet,sizeof packet,token,count==3);break;
    case 4:case 5:len=socmic::control(packet,sizeof packet,token,opcode);break;
    default:abort();
    }
    const uint32_t header[]={(size+24)<<8|0x60,0x302,src,dst,token,opcode};
    if (len!=size+24 || memcmp(packet,header,24))fprintf(stderr,"capture packet %u: %u, expected %u\n",count,len,size+24);
    assert(len==size+24 && !memcmp(packet,header,24));
    for(unsigned i=0;i<size;++i)if(packet[i+24]!=static_cast<const unsigned char*>(body)[i]){
        fprintf(stderr,"capture packet %u byte %u: got %x vs %x\n",count,i,packet[i+24],static_cast<const unsigned char*>(body)[i]);
        abort();
    }
    return true;
}
''' + defs + capture_defs + "\n" + helpers + graph + r'''
int main(){
    GLINK_CTX client{};
    uint32_t handle=0;
    assert(ArOpenAndStartCaptureGraph(&client,base+socmic::offset,socmic::mapBytes,&handle));
    assert(count==6 && handle==42);
    socmic::Queue q;
    q.nextToken+=2;
    ArAnswer a{};
    a.src_domain=GPR_DOMAIN_ADSP; a.dst_domain=GPR_DOMAIN_APPS;
    a.opcode=AR_OP_READ_DONE;a.src_port=socmic::reader;a.dst_port=socplay::client;
    a.token=q.oldest+1;a.address=q.address(base,a.token);a.handle=42;a.data_bytes=16;
    assert(q.receive(a,base,42)==1 && q.frames[q.oldest%socmic::slots]==0);
    assert(q.receive(a,base,42)==0);
    --a.token;a.address=q.address(base,a.token);a.data_bytes=socmic::bytes+4;
    assert(q.receive(a,base,42)==-1);
    a.data_bytes=3;assert(q.receive(a,base,42)==-1);
    a.data_bytes=16;a.handle=41;assert(q.receive(a,base,42)==0);
    a.handle=42;a.address+=4;assert(q.receive(a,base,42)==0);
    a.address-=4;assert(q.receive(a,base,42)==1);
    int16_t stereo[]={-32768,-32768,8,-8,4,6,5,9};
    int16_t mono[NATIVE_IOA2_RING_FRAMES]={};
    int32_t stats[8]={};
    q.publish(stereo,mono,4,NATIVE_IOA2_RING_FRAMES+2,stats);
    assert(mono[NATIVE_IOA2_RING_FRAMES-2]==-32768 && mono[0]==5 && mono[1]==7);
    assert(stats[3]==1 && stats[4]==16 && stats[5]==32768 && stats[7]==3);
    auto stale=a;
    q.reset();++q.nextToken;
    assert(q.receive(stale,base,42)==0);
    puts("PASS WoA capture packet comparison, DMA ordering, stale/malformed replies, ring wrap and PCM mix");
}
'''
Path("tests/capture.cpp").write_text(src)
subprocess.run(["/usr/bin/clang++","-std=c++17","-fsanitize=address,undefined","-I",str(root/"kits/sheng"),
                "-I",str(root/"drivers/NativeIOA2Audio/include"),"tests/capture.cpp",
                "tests/ShengGpr.o","tests/ShengAudioReach.o","-o","tests/capture"],check=True)
subprocess.run(["tests/capture"],check=True)
