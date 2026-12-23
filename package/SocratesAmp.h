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
        {0x2c04,0x800,0x800}, {0x2c04,0x7e0,0x1b<<5}, {0x2c04,0x17,0},
        {0x2c04,0x800,0}, {0x2c04,16,16}, {0x2c0c,31,3}, {0x2d10,~0u,52|(84<<12)},
        {0x4808,~0u,0x10100200}, {0x480c,3,3}, {0x4820,63,slot}, {0x4840,63,16},
        {0x4800,~0u,1u<<16}, {0x4c00,127,8}, {0x6c04,0x7e0,0x400|(12<<5)}
    };
    if (!b.write(0x40,0x55) || !b.write(0x40,0xaa)) return false;
    const unsigned clear[]={0x4100,0x4310,0x4400,0x2bc20e0,0x2bc2020,0x2018,0x6c04,0x4c28,0x4c2c};
    bool ok=true;
    for (auto reg:clear) if (!b.write(reg,0)) {ok=false;break;}
    ok=ok && b.write(0x381c,0x51);
    if (!b.write(0x40,0xcc) || !b.write(0x40,0x33) || !ok || !b.write(0x2bc1000,0)) return false;
    for (auto &r:cfg) {
        unsigned old=0;
        if (r.mask!=~0u && !b.read(r.reg,old)) return false;
        if (!b.write(r.reg,(old&~r.mask)|r.val)) return false;
    }
    return true;
}
template<class Bus> bool power(Bus &b) {
    unsigned irq=0,pll=0;
    if (!b.write(0x10010,0x1800000) || !b.write(0x2018,0x21) || !b.write(0x2014,1)) return false;
    for (unsigned n=0;n<30;n++) {
        if (!b.read(0x10010,irq) || (irq&faults) || !b.read(0x10018,pll)) return false;
        if (pll&0x80000010u) return false;
        if (irq&0x1000000) {
            unsigned raw=0;
            if (!(pll&2) && !b.read(0x10098,raw)) return false;
            if ((pll|raw)&2) return true;
        }
        b.wait();
    }
    return false;
}
template<class Bus> bool off(Bus &b) {
    if (!b.write(0x2014,0)) return false;
    for (unsigned n=0;n<30;n++) {
        unsigned irq=0;
        if (!b.read(0x10010,irq)) return false;
        if (irq&0x800000) return b.write(0x2018,0);
        b.wait();
    }
    return false;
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
