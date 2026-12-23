"""Exercise the shipping shutdown code with a simulated pair of W1C CS35L41s."""
from pathlib import Path
from subprocess import run
driver=Path('AudioProbe.cpp').read_text()
def part(a,b):
    return driver[driver.index(a):driver.index(b,driver.index(a))]
src=r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include "../SocratesAmp.h"
unsigned ticks, resetPins, starts, graphStops, releases;
bool graphOK, releaseOK, initOK, testing, faulted;
uint64_t nowMs(){return ticks;}
void IOSleep(unsigned ms){ticks+=ms;}
int native_audio_stats[16];
unsigned native_audio_amps[2][4];
unsigned resets[]={1,2};
struct {bool running;} gAudio;
void wr32(unsigned pin,unsigned off,unsigned value) {
    assert(off==4);
    if(value) {assert(graphStops && releases);resetPins&=~pin;}
    else resetPins|=pin;
}
void fail(int error){native_audio_stats[0]=-error;}

bool closeGraphs(){++graphStops;return graphOK;}
bool voteSpeaker;
struct {bool release(bool){assert(graphStops);++releases;return releaseOK;}} clocks;
struct Bus {
    unsigned delay=10, irq=socamp::pupDone|socamp::pdnDone, ctrl=0x21, raw=0, start=0;
    unsigned failRead=0, failWrite=0, disable=0;
    bool muted=false, pending=false, stuck=false;
    bool write(unsigned reg,unsigned v) {
        if(reg==failWrite)return false;
        if(reg==0x10010){irq&=~v;return true;}
        if(reg==0x6000){assert(v==socamp::mute);muted=true;return true;}
        if(reg==0x2014){
            assert(muted && v==0x20 && !(irq&socamp::pdnDone));
            start=ticks;pending=true;
            if(!stuck)ctrl=v;
            return true;
        }
        if(reg==0x2018){
            assert(!pending && !(ctrl&1) && !(irq&socamp::pdnDone) && v==0);
            ++disable;return true;
        }
        assert(false);return false;
    }
    bool read(unsigned reg,unsigned &v){
        if(reg==failRead)return false;
        if(reg==0x10010){
            if(pending && ticks-start>=delay){irq|=socamp::pdnDone;pending=false;}
            v=irq;return true;
        }
        if(reg==0x2014)v=ctrl;
        else if(reg==0x10090)v=raw;
        else if(reg==0x2018)v=0x21;
        else {assert(false);return false;}
        return true;
    }
    void wait(){++ticks;}
} amps[2];
bool setupAmps(){
    assert(!resetPins && graphStops && releases);
    ++starts;
    if(!initOK)return false;
    for(auto &a:amps){a.pending=false;a.ctrl=0;a.muted=true;}
    native_audio_stats[6]=3;
    return true;
}
''' +part('void silence()','// The DSP')+part('extern "C" {\n// code, side','bool waitUp(')+part('void stopOutput()','void handle(')+r'''
void init(){
    for(auto &a:amps)a={};
    for(auto &v:soc_amp_stop)v=0;
    for(auto &v:native_audio_stats)v=0;
    native_audio_stats[0]=60;
    native_audio_stats[7]=3;
    ticks=starts=graphStops=releases=resetPins=0;
    gAudio.running=graphOK=releaseOK=initOK=testing=true;
    faulted=false;
}
void check(int err){
    stopOutput();
    assert(!gAudio.running && graphStops==1 && releases==1 && ticks<=130);
    assert(faulted==(err!=0) && (err?resetPins==3:!resetPins));
    assert(native_audio_stats[0]==(err?-err:60));
    assert(!native_audio_stats[7]);
    assert(!native_audio_stats[14]);
}
int main(){
    unsigned cases=0;
    for(unsigned left : {0u, 1u, 29u, 30u, 45u, 99u, 100u, 101u, 500u}){
        for(unsigned right : {0u, 35u, 100u, 999u}){
            init();amps[0].delay=left;amps[1].delay=right;check(0);
            const unsigned pending=(left>100?1u:0u)|(right>100?2u:0u);
            assert(soc_amp_stop[2]==pending && starts==(pending!=0));
            assert(soc_amp_stop[0]==(pending?socamp::Late:socamp::Clean));
            assert(soc_amp_stop[8]==starts && soc_amp_stop[9]==!pending);
            assert(amps[0].muted && amps[1].muted);
            if(!pending)assert(amps[0].disable && amps[1].disable);
            ++cases;
        }
    }
    for(unsigned i=0;i<2;++i){
        init();amps[i].ctrl=0;amps[i].irq=0;check(0);assert(!starts);
        init();amps[i].failWrite=0x6000;check(71);
        init();amps[i].failWrite=0x2014;check(72);
        init();amps[i].failRead=0x10010;check(73);
        init();amps[i].failRead=0x10090;check(73);
        init();amps[i].irq|=0x8000;check(74);
        init();amps[i].raw=0x100;amps[i].delay=500;check(74);assert(!starts);
        init();amps[i].delay=500;amps[i].stuck=true;check(75);assert(!starts);
        init();amps[i].failWrite=0x2018;check(76);
        init();amps[i].delay=500;initOK=false;check(77);
        init();amps[i].delay=500;graphOK=false;check(64);assert(!starts);
        init();amps[i].delay=500;releaseOK=false;check(69);assert(!starts);
        cases+=12;
    }
    init();amps[0].delay=500;check(0);
    assert(!faulted && soc_amp_stop[8]==1);
    testing=false;
    for(unsigned n=0;n<25;n++){
        gAudio.running=true;
        for(auto &a:amps)a={};
        stopOutput();assert(!faulted && !resetPins);
    }
    assert(soc_amp_stop[9]==25 && native_audio_stats[14]==25*65536);
    printf("PASS %u dual-amp shutdown cases and 25 additional playback stops following recovery\n",cases);
}
'''
Path('tests').mkdir(exist_ok=True)
Path('tests/pair.cpp').write_text('#include <initializer_list>\n'+src)
run(['/usr/bin/clang++','-std=c++17','-fsanitize=address,undefined','-Wall','-Wextra','-Werror','tests/pair.cpp','-o','tests/pair'],check=True)
run(['tests/pair'],check=True)
