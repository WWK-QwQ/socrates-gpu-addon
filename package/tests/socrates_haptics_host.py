"""Run the board actuator against simulated SPMI registers and a deterministic timer."""
from pathlib import Path
import subprocess,tempfile
package = Path(__file__).resolve().parents[1]
src = (package / 'AudioProbe.cpp').read_text()
model=src.split('struct SocratesActuator {',1)[1].split('SocratesActuator actuator;',1)[0]
pre=r'''
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
struct Region {uintptr_t va=0;};
using IOLock=int;
using thread_call_t=int*;
using thread_call_param_t=void*;
constexpr unsigned kMillisecondScale=1;
#include "BootResetCore.h"
#include "BoardClock.h"
uint32_t core[0x3000/4]{}, owners[0x4000/4]{};
uint8_t regs[2][256]{};
volatile uint32_t native_haptics_stats[20]{};
bool failPlay=false, failStop=false, failDisable=false;
unsigned writes=0;
uint64_t now=0, deadline=0;
uint64_t nowMs(){return now;}
bool mapRegion(uintptr_t addr,unsigned,Region &r){
    r.va=addr==0xc400000 ? reinterpret_cast<uintptr_t>(core) :
         addr==0xc42d000 ? reinterpret_cast<uintptr_t>(owners) : 1;
    return true;
}
IOLock lock{};
IOLock* IOLockAlloc(){return &lock;}
void IOLockFree(IOLock*){}
void IOLockLock(IOLock*){}
void IOLockUnlock(IOLock*){}

void clock_interval_to_deadline(unsigned ms,unsigned,uint64_t *value){*value=now+ms;}
void (*callback)(void*,void*)=nullptr;
void *cookie=nullptr;
thread_call_t thread_call_allocate(void(*cb)(void*,void*),void*arg){callback=cb; cookie=arg; return &lock;}
void IOSleep(unsigned ms){
    const auto end=now+ms;
    while(deadline && deadline<=end){
        now=deadline;
        deadline=0;
        callback(cookie,nullptr);
    }
    now=end;
}
void thread_call_enter_delayed(thread_call_t,uint64_t value){deadline=value;}
#define IOLog(...) (void)0
int mockRead(volatile uint32_t*,const br_arbiter*,int apid,uint8_t reg,uint8_t *value){*value=regs[apid][reg];return 0;}
int mockWrite(volatile uint32_t*,int apid,uint8_t reg,uint8_t value){
    ++writes;
    if(apid==0 && ((reg==0x4c && value==9 && failStop) ||
                   (reg==0x46 && value==0 && failDisable)))return 1;
    regs[apid][reg]=value;
    return apid==0 && reg==0x4c && value==0x89 && failPlay;
}
#define br_read8 mockRead
#define br_write8 mockWrite
'''
post=r'''
int main(){
    using A=SocratesActuator;
    A a;
    core[0]=0x70000000;
    core[BR_FEATURES/4]=2;
    core[BR_APID_MAP/4]=0x7f0<<8;
    core[BR_APID_MAP/4+1]=0x7f1<<8;
    owners[1]=1;
    assert(A::start(&a)==ENXIO && writes==0);
    owners[1]=0;
    assert(A::start(&a)==ENXIO && writes==0);
    regs[0][A::kRevision]=regs[1][A::kRevision]=4;
    regs[0][A::kHardwareConfig]=3;
    regs[0][A::kPower]=3;
    regs[0][A::kSwr]=0xe1;
#if SOCRATES_HAPTICS_SELFTEST
    assert(A::start(&a)==0 && !a.playing && !a.armed);
    assert(native_haptics_stats[17]==3 && native_haptics_stats[16]==2);
    assert(native_haptics_stats[3]==2 && native_haptics_stats[4]==2 && native_haptics_stats[15]==48);
    assert(now==246);
    puts("PASS: 2 boot taps of 48ms, 150ms apart, HPWR read twice, disarmed");
#else
    assert(A::start(&a)==0 && a.vmaxCode==28 && writes==0);
    A::arm(&a);
    regs[0][A::kFaultStatus]=1;
    A::submitAmplitude(&a,96);
    assert(!a.playing && writes==0);
    regs[0][A::kFaultStatus]=0;
    A::arm(&a);
    A::submitAmplitude(&a,2);
    A::submitAmplitude(&a,0);
    assert(a.playing && deadline==8 && regs[0][A::kVmax]==28 &&
        regs[0][A::kPeriodHigh]==4 && regs[0][A::kPeriodLow]==118 &&
        regs[1][A::kAmplitude]==96 && regs[0][A::kPlay]==0x89);
    assert(regs[0][A::kSwr]==1 && regs[0][A::kPriority]==0x10);
    IOSleep(19);
    assert(a.playing && deadline==20 && native_haptics_stats[16]==1);
    IOSleep(1);
    assert(!a.playing && regs[0][A::kPlay]==9 && regs[1][A::kAmplitude]==0);
    A::submitAmplitude(&a,127);
    IOSleep(10);
    A::submitAmplitude(&a,0);
    IOSleep(3);
    A::submitAmplitude(&a,64);
    assert(regs[1][A::kAmplitude]==127);
    IOSleep(10);
    A::submitAmplitude(&a,64);
    assert(a.playing && regs[1][A::kAmplitude]==64);
    IOSleep(29);
    assert(a.playing);
    IOSleep(1);
    assert(!a.playing);
    A::submitAmplitude(&a,64);
    A::cancel(&a);
    assert(!a.playing && regs[0][A::kPlay]==9);
    failPlay=true;
    A::arm(&a);
    A::submitAmplitude(&a,64);
    assert(!a.playing && !a.armed && regs[0][A::kPlay]==9);
    failPlay=false;
    A::arm(&a);
    A::submitAmplitude(&a,64);
    failStop=failDisable=true;
    A::cancel(&a);
    assert(a.playing && !a.armed && regs[1][A::kAmplitude]==0);
    IOSleep(8);
    assert(a.playing && deadline==now+30);
    failStop=failDisable=false;
    IOSleep(30);
    assert(!a.playing && regs[0][A::kPlay]==9);
    A::arm(&a);
    A::submitAmplitude(&a,100);
    regs[0][A::kFaultStatus]=4;
    IOSleep(8);
    assert(!a.playing && !a.armed && native_haptics_stats[6]==4);
    puts("PASS: ownership, revision, fault refusal, routing, short tap, peak hold, watchdog, cancel, stop retry, mid-pulse fault");
#endif
}
'''
with tempfile.TemporaryDirectory() as d:
    p=Path(d)/'test.cpp'; p.write_text(pre+'\nstruct SocratesActuator {'+model+post)
    out=Path(d)/'test'
    for boot in ('0','1'):
        subprocess.run(['clang++','-DSOCRATES_HAPTICS_SELFTEST='+boot,'-std=c++17','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I',str(package),str(p),'-o',str(out)],check=True)
        subprocess.run([str(out)],check=True)
