"""Exercise the actual local ADSP enqueue routine used by this build."""
from pathlib import Path
import subprocess
s=Path('AdspProbe.cpp').read_text()
def cut(a,b):
    k=s.index(a)
    return s[k:s.index(b,k)]
text=r"""
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include "ShengAdsp.h"
#include "ShengAudioReach.h"
#include "../SocratesPlayback.h"
constexpr unsigned kQueue=8,kEvSend=1;
unsigned gClientLock,signals;
void IOLockLock(unsigned){assert(gClientLock++==0);}
void IOLockUnlock(unsigned){assert(--gClientLock==0);}
void wake(unsigned ev){assert(!gClientLock && ev==kEvSend);++signals;}
"""+cut("struct Message {","}  // namespace")+r"""
struct ShengAdspChannel {
 const char *name;
 unsigned head=0,count=0;
 Message queue[kQueue]{};
};
"""+cut('extern "C" int sheng_adsp_send(', 'extern "C" void sheng_battery_probe')+r"""
int main(){
    static_assert(sizeof(Message::data)==socplay::openBytes);
    uint8_t b[socplay::openBytes+1]{};
    const auto n=socplay::openPacket(b,sizeof b,1);
    ShengAdspChannel audio{"adsp_apps"},other{"PMIC_RTR_ADSP_APPS"};
    assert(n==568 && sheng_adsp_send(&audio,b,n+1)==-1 && !audio.count);
    assert(sheng_adsp_send(&other,b,n)==-1 && !other.count);
    assert(sheng_adsp_send(&other,b,560)==0 && other.count==1);
    audio.head=7;
    for(unsigned i=0;i<8;i++) {
        assert(sheng_adsp_send(&audio,b,n)==0);
        auto &m=audio.queue[(i+7)%8];
        assert(m.length==n && !memcmp(m.data,b,n));
    }
    assert(sheng_adsp_send(&audio,b,n)==-1 && audio.count==8 && signals==9);
    puts("PASS ADSP outbound audio 568, reject 569, non-audio 560, wrap and queue full");
}
"""
Path('tests/queue.cpp').write_text(text)
subprocess.run(['/usr/bin/clang++','-std=c++17','-fsanitize=address,undefined','-Wall','-Wextra','-Werror','-I','../unixnu/out/socrates/ios-27.0.1-24A446/socrates_ios27/tree/kits/sheng','tests/queue.cpp','-o','tests/queue'],check=True)
subprocess.run(['tests/queue'],check=True)
