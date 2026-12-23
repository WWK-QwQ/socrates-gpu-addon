from pathlib import Path
import subprocess
s=Path('AudioProbe.cpp').read_text()
fn=s[s.index('void selfTestBeep()'):s.index('#include "capture.inc"')]
handle=s[s.index('void handle(const ArAnswer &a){'):s.index('// Snapshot TLMM')]
src=r'''
#include <cstdint>
#include <cassert>
#include "../Tone.h"
struct ArAnswer { unsigned opcode=1, token=0, handle=14; uint64_t address=0; int status=0; };
struct Audio {
    bool running=false;
    uint64_t next=0,done=0,dspAddr=0x1d0000000ULL;
    unsigned up=1,inFlight=0,handle=14,tokenBase=42;
} gAudio;
struct { uint64_t origin; } pcm{};
constexpr unsigned kInFlight=4, kPeriodFrames=480, kSlots=8,kPeriodBytes=1920;
constexpr unsigned NATIVE_IOA2_ROUTE_SPEAKER=0,AR_OP_WRITE_DONE=1;
int soc_tone[4],native_audio_stats[16],stops,mode;
bool testing, faulted;
unsigned soc_graph[12],samples;
void samplePads(){++samples;}
bool checkToneVolume(){return true;}
uint64_t tmMs;
uint64_t nowMs(){return tmMs;}
uint64_t mach_absolute_time(){return tmMs*19200;}
void native_ioa2_on_output_dma(unsigned,uint64_t,uint64_t){assert(false);}
void silence(){faulted=true;}
void fail(int n){native_audio_stats[0]=-n;}
bool idleForTest(){return mode!=1;}
bool active(){return mode!=2 || tmMs<30;}
bool ampHealthy(){return mode!=3;}
bool PE_parse_boot_argn(const char*,unsigned *v,unsigned){*v=mode==0?0:1;return true;}
void IOLog(const char*,...){}
void startOutput(){assert(testing);gAudio.running=true;}
void stopOutput(){gAudio.running=false;++stops;}
bool submit(uint64_t n){assert(n<testPeriods);if(mode==4)return false;++soc_tone[1];++gAudio.inFlight;return true;}
bool nextAnswer(ArAnswer &a,unsigned){
    tmMs+=10;
    a.token=gAudio.tokenBase+gAudio.done;
    a.address=gAudio.dspAddr+gAudio.done%kSlots*kPeriodBytes;
    if(mode==5)return false;
    if(mode==6)++a.token;
    if(mode==7)++a.address;
    if(mode==8)++a.handle;
    if(mode==9)a.status=11;
    return true;
}
''' +handle+fn+r'''
int main(){
  assert(testSample(0)==0 && testSample(60*480-1)==0 && testSample(60*480)==0);
  int peak=0;
  for(unsigned i=0;i<60*480;i++){
    int a=testSample(i);
    if(i<4*480 || (i>=26*480 && i<34*480) || i>=56*480)assert(a==0);
    if(i>6*480 && i<24*480)assert(a==testSample(i+48));
    if(i>36*480 && i<54*480)assert(a==testSample(i+64));
    if(a<0)a=-a;assert(a<=1536);if(a>peak)peak=a;
  }
  assert(peak==1536);
  int expected[]={0,3,3,-63,-66,-60,-60,-60,-60,-65,2};
  for(mode=0;mode<=10;mode++){
    for(int &i:soc_tone)i=0;
    faulted=false;gAudio={};tmMs=0;stops=0;
    selfTestBeep();
    assert(soc_tone[0]==expected[mode] && !testing && !gAudio.running);
    assert(stops==(mode>1) && tmMs<=750 && !native_audio_stats[5]);
    if(mode>=5 && mode<=9)assert(soc_tone[2]==0);
    if(mode==10)assert(soc_tone[1]==60 && soc_tone[2]==60 && samples==1 && soc_graph[11]==600);
  }
}
'''
Path('tests').mkdir(exist_ok=True)
Path('tests/tone.cpp').write_text(src)
subprocess.run(['/usr/bin/clang++','-std=c++17','-fsanitize=address,undefined','-Wall','-Wextra','-Werror','tests/tone.cpp','-o','tests/tone'],check=True)
subprocess.run(['tests/tone'],check=True)
print('PASS waveform and 11 simulated self-test paths, including stale token, address, handle and timeout')
