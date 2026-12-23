"""Drive actual power-up, power-down and recovery over virtual CS35L41 register files."""
from pathlib import Path
import subprocess, os
t=Path(os.environ.get("TREE","../unixnu/out/socrates/ios-27.0.1-24A446/socrates_ios27/tree"))/"kits/sheng"
d=Path('AudioProbe.cpp').read_text()
def pick(a,b):
    idx=d.index(a)
    return d[idx:d.index(b,idx)]
s=r'''
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <map>
#include <cstring>
#include "ShengAudioReach.h"
#include "../SocratesPlayback.h"
#include "../SocratesAmp.h"
unsigned pins[2], resets[]={1,2}, native_audio_amps[2][4];
int native_audio_stats[16];
bool faulted, testing=true, graphLive, clockLive;
unsigned mux[4];
unsigned rd32(unsigned p,unsigned){return mux[p-10];}
unsigned tick=0;
void IOSleep(unsigned t){tick+=t;}
uint64_t nowMs(){return tick;}
uint64_t mach_absolute_time(){return tick*19200ULL;}
void IODelay(unsigned){}
void fail(int s){native_audio_stats[0]=-s;}
struct Bus{
    bool miss=false, bad=false;
    std::map<unsigned,unsigned> m;
    void init(){m={{0,0x35a40},{4,0xb2},{0x1001c,2}};}
    void wait(){tick++;}
    bool read(unsigned r,unsigned &v){v=m[r];return true;}
    bool write(unsigned r,unsigned v){
        if(r==0x10010||r==0x10018){m[r]&=~v;return true;}
        if(r==0x2014){
            assert(clockLive && graphLive && m[0x6000]==socamp::mute);
            if(v&1){
                assert(m[0x2018]==0x21);
                m[0x10010]|=socamp::pupDone;
                if(bad)m[0x10010]|=0x8000;
                m[0x10018]=2;
            }else if(!miss)m[0x10010]|=socamp::pdnDone;
        }
        if(r==0x6000 && v!=socamp::mute){
            assert(v==socamp::low && !faulted && graphLive && clockLive);
            assert(m[0x2014]==1 && !(m[0x10010]&socamp::pupDone));
        }
        m[r]=v;return true;
    }
}amps[2];
void wr32(unsigned p,unsigned offset,unsigned value){
    if(!offset){assert(clockLive && p>=10 && p<14);mux[p-10]=value;return;}
    if(value){assert(!graphLive&&!clockLive);amps[p-1].init();}
    pins[p-1]=value;
}
struct {
    bool running=false, graphOpen=false, prepareSent=false;
    uint32_t token=0, handle=0;
    uint64_t dspAddr=0x1d0000000ULL;
    struct {unsigned va;} pins[4]={{10},{11},{12},{13}};
    unsigned epoch=0,tokenBase=0,next=0,done=0,inFlight=0;
}gAudio;
struct {unsigned output_epoch=1;uint64_t speaker_anchor_host=0;}speaker;
struct {uint64_t origin, timebase;}pcm;
unsigned native_ioa2_ticks_to_frames(uint64_t,uint64_t*){return 0;}
PlaybackWatch playback;
unsigned soc_graph[12], badStep, timeOutStep, count, cancelStep;
unsigned lastOp,token;
int native_audio_passed;
namespace socmic { constexpr uint32_t offset=32768; }
void micCompletion(const ArAnswer&){assert(false);}
constexpr uint32_t kPort=socplay::client,kRate=48000,kChannels=2;
void handle(const ArAnswer&){assert(false);}
bool send(const uint8_t* b,unsigned size){
    assert(clockLive && size>=24 && size<=568);
    memcpy(&token,b+16,4);memcpy(&lastOp,b+20,4);
    assert(token==gAudio.token);
    if(lastOp==AR_OP_GRAPH_OPEN)assert(!graphLive && size==568 && !gAudio.handle);
    if(lastOp==AR_OP_GRAPH_START)assert(gAudio.handle==123 && !graphLive);
    count=0;
    return true;
}
bool nextAnswer(ArAnswer& a,unsigned timeout){
    if(soc_graph[0]==timeOutStep){tick+=timeout;return false;}
    assert(++count<=2);
    a.token=count==1?token-1:token;
    a.opcode=GPR_OP_BASIC_RESULT;a.result_opcode=lastOp;
    if(count==1||soc_graph[0]==badStep){a.status=4;return true;}
    if(lastOp==AR_OP_MEM_MAP){a.opcode=AR_OP_MEM_MAP_DONE;a.handle=123;}
    if(lastOp==AR_OP_GRAPH_START)graphLive=true;
    if(lastOp==AR_OP_GRAPH_STOP || lastOp==AR_OP_GRAPH_CLOSE)graphLive=false;
    return true;
}
bool requested(){return true;}
bool active(){return !cancelStep || soc_graph[0]!=cancelStep;}
bool voteSpeaker;
struct {
 int acquire(bool){assert(!clockLive);clockLive=true;return 0;}
 bool release(bool){assert(!graphLive);clockLive=false;return true;}
} clocks;
''' +pick('bool command(uint32_t','// One I2C transfer')+pick('bool graphs(uint32_t','bool powerUpAmps()')+pick('void silence()','// The DSP')+pick('bool setupAmps()','bool waitUp(')+pick('bool powerUpAmps()', '#include "SpeakerClock.h"')+pick('void startOutput()', 'void handle(')+r'''
int main(){
    for(auto &a:amps)a.init();
    assert(setupAmps());
    for(unsigned i=0;i<26;i++){
        testing=i==0;
        amps[0].miss=testing;
        startOutput();
        assert(!faulted && gAudio.running && native_audio_stats[7]==3);
        gAudio.next=gAudio.done=20;
        stopOutput();
        assert(!faulted && !gAudio.running && !native_audio_stats[7]);
        assert(!clockLive && !graphLive && pins[0]==2 && pins[1]==2);
        assert(soc_amp_stop[8]==1 && soc_amp_stop[9]==i);
        for(auto &a:amps)assert(a.m[0x6000]==socamp::mute && !a.m[0x2014]);
    }
    assert(native_audio_stats[14]==25*(65536+1));
    amps[1].bad=true;
    startOutput();
    assert(faulted && !gAudio.running && !pins[0] && !pins[1]);
    startOutput();assert(!gAudio.running && native_audio_stats[0]==-62);
    assert(soc_graph[4]==27 && soc_graph[5]==27);
    assert(mux[0]==0xc4 && mux[3]==0xc4 && !gAudio.handle);
    amps[1].bad=false;
    for(unsigned step=1;step<=7;step++){
        for(unsigned timeout=0;timeout<2;timeout++){
            faulted=false;
            for(auto &a:amps)a.init();
            assert(setupAmps());
            badStep=timeout?0:step;timeOutStep=timeout?step:0;
            startOutput();
            assert(faulted && !clockLive && !graphLive && !gAudio.running);
            assert(soc_graph[1]==step && !pins[0] && !pins[1] && !gAudio.handle);
            assert(native_audio_stats[1]==(timeout?-60:4));
        }
    }
    faulted=false;badStep=timeOutStep=0;cancelStep=7;
    for(auto &a:amps)a.init();
    assert(setupAmps());startOutput();
    assert(!faulted && !clockLive && !graphLive && !gAudio.running && !gAudio.handle);
    puts("PASS muted recovery, 25 graph/amp cycles, stale replies, fault lockout, 14 setup errors/timeouts, cancellation");
}
'''
Path('tests').mkdir(exist_ok=True)
Path('tests/cycle.cpp').write_text(s)
subprocess.run(['/usr/bin/clang++','-std=c++17','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I',str(t),'tests/cycle.cpp','tests/ShengGpr.o','tests/ShengAudioReach.o','-o','tests/cycle'],check=True)
subprocess.run(['tests/cycle'],check=True)
