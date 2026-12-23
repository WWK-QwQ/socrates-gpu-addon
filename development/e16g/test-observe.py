"""Exercise shipping readbacks and log rows, including failed start safety paths."""
import subprocess
from pathlib import Path
d=Path('AudioProbe.cpp').read_text()
b=Path('BootLog.c').read_text()
s=Path('tests/cycle.cpp').read_text().split('int main(){')[0]
s=s.replace('void init(){m={{0,0x35a40}', 'unsigned readFail=0,wrong=0,writeFail=0; bool stale=false; void init(){m={{0x2018,0x1000},{0,0x35a40}')
s=s.replace('v=m[r];return true;', '''if(readFail && r==readFail)return false;
        v=m[r];
        if(wrong && r==wrong && (m[0x2014]&1))v^=1;
        if(stale && r==0x6000 && v==socamp::low)v=socamp::mute;
        return true;''')
s=s.replace('assert(m[0x2018]==0x21);','assert(m[0x2018]==0x1021);')
s=s.replace('if(r==0x10010||r==0x10018)', '''if(writeFail && r==writeFail)return false;
        if(r==0x2c04 || r==0x40 || r==0x4808 || r==0x4c00 || r==0x381c)assert(clockLive && graphLive);
        assert(r!=0x2024 && r!=0x6418 && r!=0x2034);
        if(r==0x10010||r==0x10018)''')
s+=d[d.index('bool checkToneVolume()'):d.index('// Use production clocks')]
s+='''
#define SOC_FILE_TEST 1
#include "../file-events.h"
volatile unsigned soc_discovery[3][4];
static size_t put(char *out,size_t at,size_t cap,const char *s,size_t len){
  const size_t sz=strlen(s);
  assert(sz+1<len && at+sz+2<cap);
  memcpy(out+at,s,sz);out[at+sz]='\\n';out[at+sz+1]=0;return at+sz+1;
}
void render(char *out,size_t cap){
  char row[240];size_t at=0;
'''
s+=b[b.index('    for(unsigned n=0;n<2;n++){\n        const volatile unsigned *s=soc_live'):b.index('  }\n  if (&boot_progress_ext_wide)')]
s+=b[b.index('    // Per UID in Speaker'):b.index('    // NativeIOA2 service counters')]
s+='''
}
int main(){
    for(auto &a:amps)a.init();
    assert(setupAmps());
    startOutput();
    assert(gAudio.running && checkToneVolume());
    for(unsigned n=0;n<2;n++){
        auto &s=soc_live[n];
        assert(s[0]==3 && !s[1] && s[6]==n && s[8]==8);
        assert(s[12]==socamp::mute && s[13]==socamp::low && s[14]==socamp::low);
    }
    assert(soc_file_kind("/Library/Ringtones/Departure-EncoreInfinitum.m4r")==1);
    assert(soc_file_kind("/System/Library/Ringtones/Daybreak-EncoreInfinitum.m4r")==1);
    assert(!soc_file_kind("/private/var/mobile/Ringtones/a.m4r"));
    assert(!soc_file_kind("/Library/Ringtones/folder/a.m4r"));
    assert(soc_file_kind("/Library/Audio/Tunings/AID8017/VAD/speaker_ringtone.austrip")==5);
    assert(soc_file_kind("/Library/Audio/Tunings/AID8017/VAD/speaker_general.dspg")==6);
    assert(!soc_file_kind("/Library/Audio/Tunings/AID8017/VAD/speaker_general_bottom.dspg"));
    soc_file_result(1,0);soc_file_result(1,2);soc_file_result(8,0);
    char text[1600]={};
    render(text,sizeof text);
    assert(strstr(text,"A5 ch=0 phase=3 err=0 pwr=1/1021")&&strstr(text,"A5 ch=1 phase=3"));
    assert(strstr(text,"vol=a67c/ba04/ba04") && strstr(text,"tone=1/1/2") && strstr(text,"actuator=1/0/0"));
    amps[1].stale=true;assert(!checkToneVolume() && soc_live[1][1]==0x6000);
    amps[1].stale=false;amps[0].readFail=0x6418;
    assert(!checkToneVolume() && soc_live[0][1]==0x80006418);
    amps[0].readFail=0;
    stopOutput();
    for(auto &a:amps)assert(a.m[0x2018]==0x1000 && a.m[0x6000]==socamp::mute);
    for(unsigned ch=0;ch<2;ch++)for(unsigned mode=0;mode<5;mode++){
        faulted=false;
        for(auto &a:amps){a=Bus{};a.init();}
        assert(setupAmps());
        auto &a=amps[ch];
        switch(mode){
          case 0:a.wrong=0x4c00;break;
          case 1:a.readFail=0x10098;break;
          case 2:a.stale=true;break;
          case 3:a.writeFail=0x4310;break;
          case 4:a.m[0x10090]=0x8000;break;
        }
        startOutput();
        assert(faulted && !gAudio.running && !clockLive && !graphLive && !pins[0] && !pins[1]);
        if(mode==3)assert(a.m[0x40]==0x33);
        unsigned errors[]={0x4c00,0x80010098,0x6000,0,0x10090};
        assert(soc_live[ch][1]==errors[mode]);
    }
    puts("PASS E16D two-channel readback, 10 start faults, stale mute, mid-tone bus error, GPIO reset, masked power, log rows, resource filters");
}
'''
Path('tests/observe.cpp').write_text(s)
tree=Path('../unixnu/out/socrates/ios-27.0.1-24A446/socrates_ios27/tree/kits/sheng')
subprocess.run(['/usr/bin/clang++','-std=c++17','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I',tree,'tests/observe.cpp','tests/ShengGpr.o','tests/ShengAudioReach.o','-o','tests/observe'],check=True)
subprocess.run(['tests/observe'],check=True)
