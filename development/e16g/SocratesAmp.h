// Socrates secondary MI2S, 48 kHz stereo, 16 bits. QUP2 SE0 only.
// No built-in tone. Start muted, require both devices, stop on any fault.
namespace socamp {
constexpr unsigned left=0x42, right=0x40, faults=0x800281c0u;
constexpr unsigned mute=0x8004u|(0x4cfu<<3), low=0x8004u|((2048u-24u*8u)<<3);
struct Reg { unsigned reg,mask,val; };
template<class Bus> bool identify(Bus &b, unsigned &id, unsigned &rev) {
    unsigned status,boot,irq;
    return b.read(0,id) && b.read(4,rev) && id==0x35a40 && (rev==0xb0 || rev==0xb2) &&
        b.read(0x1001c,boot) && (boot&2) && b.read(0x10018,status) && !(status&0x80000000u) &&
        b.read(0x10010,irq) && !(irq&faults);
}
template<class Bus> bool init(Bus &b, unsigned slot) {
    if (slot>1) return false;
    const Reg cfg[]={
        {0x6000,~0u,mute}, {0x242c,7u<<24,4u<<24},
        {0x3804,4,0}, {0x3810,0xffff,0x2424}, {0x3814,0xff03,0x7500}, {0x3808,127,64},
        {0x2c04,0x800,0x800}, {0x2c04,0x7e0,0x1b<<5}, {0x2c04,16,0}, {0x2c04,7,0},
        {0x2c04,0x800,0}, {0x2c04,16,16}, {0x2c0c,31,3}, {0x2d10,~0u,52|(84<<12)},
        {0x4808,~0u,0x10100200}, {0x480c,~0u,3}, {0x4820,63,slot}, {0x4840,63,16},
        {0x4800,~0u,1u<<16}, {0x4c00,~0u,8}, {0x6c04,0x7e0,0x400|(12<<5)}
    };
    // Socrates B0/B2 sequence. Always finish the key sequence, even on a failed write.
    const bool ok=b.write(0x40,0x55) && b.write(0x40,0xaa) &&
        b.write(0x4100,0) && b.write(0x4310,0) && b.write(0x4400,0) && b.write(0x381c,0x51);
    const bool key1=b.write(0x40,0xcc);
    const bool key2=b.write(0x40,0x33);
    if (!key1 || !key2 || !ok || !b.write(0x2bc1000,0)) return false;
    for (auto &r:cfg) {
        unsigned old=0;
        if (r.mask!=~0u && !b.read(r.reg,old)) return false;
        if (!b.write(r.reg,(old&~r.mask)|r.val)) return false;
    }
    return true;
}
constexpr unsigned pupDone=1u<<24, pdnDone=1u<<23;
template<class Bus> bool power(Bus &b) {
    unsigned irq=0,pll=0;
    unsigned blocks=0;
    if (!b.read(0x10010,irq) || (irq&faults) || !b.write(0x10010,pupDone|pdnDone) ||
        !b.read(0x2018,blocks) || !b.write(0x2018,(blocks&~0x31u)|0x21u) || !b.write(0x2014,1)) return false;
    for (unsigned n=0;n<30;n++) {
        if (!b.read(0x10010,irq) || (irq&faults) || !b.read(0x10018,pll)) return false;
        if (pll&0x80000010u) return false;
        if (irq&pupDone) {
            unsigned raw=0;
            if (!(pll&2) && !b.read(0x10098,raw)) return false;
            if ((pll|raw)&2) return b.write(0x10010,pupDone);
        }
        b.wait();
    }
    return false;
}
// CS35L41 IRQ1_STATUS1 is write-one-to-clear. Both amplifiers share
// the same DSP bit clock, which must remain voted until both are off.
enum StopCode : unsigned {
    Clean=0, Late=1, MuteIO=71, PowerIO=72, StatusIO=73, Unsafe=74,
    StillOn=75, DisableIO=76, InitFailed=77
};
struct StopReport {
    unsigned pending=0, irq[2]={}, ctrl[2]={}, elapsed=0, side=0;
};
template<class Bus, class Time> StopCode stopPair(Bus (&pair)[2], Time now, StopReport &r) {
    r={};
    for(unsigned i=0;i<2;++i) {
        r.side=i+1;
        if(!pair[i].write(0x6000,mute))return MuteIO;
    }
    for(unsigned i=0;i<5;++i)pair[0].wait();
    for(unsigned i=0;i<2;++i){
        r.side=i+1;
        auto &a=pair[i];
        if(!a.read(0x10010,r.irq[i]))return StatusIO;
        if(r.irq[i]&faults)return Unsafe;
        if(!a.read(0x2014,r.ctrl[i]))return PowerIO;
        if(!(r.ctrl[i]&1u))continue;
        if(!a.write(0x10010,pdnDone))return StatusIO;
        if(!a.write(0x2014,r.ctrl[i]&~1u))return PowerIO;
        r.pending|=1u<<i;
    }
    const auto start=now();
    for(unsigned n=0;r.pending && n<=100;++n){
        for(unsigned i=0;i<2;++i){
            if(!(r.pending&(1u<<i)))continue;
            r.side=i+1;
            if(!pair[i].read(0x10010,r.irq[i]))return StatusIO;
            if(r.irq[i]&faults)return Unsafe;
            if(r.irq[i]&pdnDone){
                if(!pair[i].write(0x10010,pdnDone))return StatusIO;
                r.pending&=~(1u<<i);
            }
        }
        r.elapsed=static_cast<unsigned>(now()-start);
        if(!r.pending || r.elapsed>=100 || n==100)break;
        pair[0].wait();
    }
    // Absence of an interrupt alone cannot establish that power is off.
    for(unsigned i=0;i<2;++i){
        r.side=i+1;
        auto &a=pair[i];
        unsigned raw=0,irq=0;
        if(!a.read(0x2014,r.ctrl[i]))return PowerIO;
        if(r.ctrl[i]&1u)return StillOn;
        if(!a.read(0x10010,irq) || !a.read(0x10090,raw))return StatusIO;
        r.irq[i]|=irq|(raw&faults);
        if((irq|raw)&faults)return Unsafe;
    }
    r.side=0;
    // A missed completion requires a muted hardware reset, never direct reuse.
    if(r.pending)return Late;
    for(unsigned i=0;i<2;++i){
        r.side=i+1;
        unsigned blocks=0;
        if(!pair[i].read(0x2018,blocks) || !pair[i].write(0x2018,blocks&~0x31u))return DisableIO;
    }
    r.side=0;
    return Clean;
}

}

struct PlaybackWatch {
    unsigned long long deadline=0, completed=0;
    void arm(unsigned long long now, unsigned long long done) {
        completed=done;
        deadline=now+500;
    }
    bool healthy(unsigned long long now, unsigned long long done, bool connected, unsigned queued) {
        if (!connected || !queued) return false;
        if (done!=completed) arm(now,done);
        return now<deadline;
    }
};
