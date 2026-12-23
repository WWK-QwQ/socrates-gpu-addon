// SPDX-License-Identifier: BSD-2-Clause-Patent
// Socrates speaker playback only. Mode 1, QUP2 SE0, two independently reset CS35L41s.
#include "SocratesAmp.h"
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <libkern/c++/OSSharedPtr.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include "AppsSmmuLock.h"
#include <string.h>
extern "C" {
#include "ShengAdsp.h"
#include "ShengGpr.h"
#include "ShengAudioReach.h"
#include "ShengCs35l43.h"
#include "GeniI2c.h"
#include "TouchBoard.h"
#include "SmmuBypass.h"
#include "QcomRpmh.h"
#include "ShengAudioAbi.h"
}
#include <IOKit/IOService.h>
#include <libkern/OSKextLib.h>
#include <mach/kmod.h>

#include "SocratesPlayback.h"
#include "SocratesCapture.h"
#include "ref/qcom_mic_hw.h"
#include "SpeakerPCM.h"
#include "DisplayGate.h"
extern "C" {extern volatile int32_t native_audio_service[8];}
extern "C" bool sm8550_gcc_update32(volatile uint32_t *,uint32_t,uint32_t) __attribute__((weak_import));

extern "C" ShengAdspChannel *sheng_adsp_channel(const char *, uint32_t, uint32_t, int, const ShengAdspClient *, void *) __attribute__((weak_import));
extern "C" int sheng_adsp_send(ShengAdspChannel *, const void *, uint32_t) __attribute__((weak_import));
// [0] stage (see the list above, x10 for sub-steps, 60 serving; negative: the step that failed), [1] last DSP status, [2] DSP
// answers, [3] buffer map handle, [4] periods sent, [5] periods returned, [6] amplifiers identified (bit per amplifier),
// [7] amplifiers with the PLL locked, [8] amplifiers reporting errors, [9] SMMU result (bit per stream, or an error code << 8),
// [10] bus 0 engine (proto << 24 | clock config), [11] bus 1 engine, [12] last opcode received, [13] I2C failures,
// [14] output starts | stops << 16, [15] ms from start to serving
extern "C" {volatile int32_t native_audio_stats[16];}
extern "C" {volatile int32_t native_audio_passed;}   // buffer answers command() passed on to handle()
// Per amplifier: device id, revision, EINT1, EINT2 while playing.
extern "C" {volatile uint32_t native_audio_amps[CS35_AMPS][4];}
// The microphone path (audio bit 2, after the speaker graphs): [0] stage (positive progress, negative the step that failed), [1] last PRM
// status, [2] codec rail (bit 0 found, bit 1 voted), [3] TX SoundWire master version, [4] its link status, [5] device status register
// (2 bits per device number), [6] device 1 id bytes 5..4 | 3..0 low word, [7] high word, [8] the codec's efuse register, [9] its chip
// id registers, [10] TX macro MCLK control, [11] VA macro MCLK control, [12] master interrupt status, [13] component parameters,
// [14] reads that timed out, [15] ms the stage took
extern "C" {volatile int32_t native_mic_stats[16];}
// After the TX master start: TX macro 0x0/0x4/0x8/0x90, VA macro 0x0/0x4/0x80, master 0x4/0x18/0x1044/0x104c/0x5060/0x5064/0x5000, the TX
// SoundWire clock pin configuration, the slew register
extern "C" {volatile uint32_t native_mic_regs[16];}
extern "C" {volatile uint64_t native_audio_pa;}   // the DSP period buffer

namespace {
constexpr uint32_t kIntentSize = 512, kIntentCount = 20, kRing = 16, kMessage = 128;
constexpr uint32_t kPort = socplay::client;                   // PCM and format client, separate from APM and PRM
constexpr uint32_t kRate = SHENG_AUDIO_RATE, kChannels = SHENG_AUDIO_OUT_CHANNELS, kPeriodFrames = SHENG_AUDIO_PERIOD_FRAMES;
constexpr uint32_t kPeriodBytes = kPeriodFrames * kChannels * 2, kSlots = 8, kBufferBytes = 64 * 1024;
constexpr uint64_t kGcc = 0x00100000ULL, kTlmm = 0x0f100000ULL, kSmmu = 0x15000000ULL;
constexpr uint64_t kSe[2] = {0x00a94000ULL, 0x00880000ULL};
// GCC (gcc-sm8550.c): vote registers and bits, branch halt registers, the engines' DFS clock sources.
constexpr uint32_t kVote2 = 0x52010, kVote2Bits = 0x1fu;
constexpr uint32_t kHalts[] = {0x233cc, 0x233d0, 0x233d4, 0x23004, 0x1e004};
constexpr uint32_t kRcg[2] = {0x18628, 0x1e010};
// TLMM pins: secondary MI2S (function 1, 8 mA), I2C (function 2, pull-up), amplifier reset.
constexpr unsigned kI2sPins[] = {121, 122, 123, 124}, kI2cPins[] = {0,1};
uintptr_t resets[2];
bool faulted;
PlaybackWatch playback;
constexpr uint16_t kStreams[] = {0x1001, 0x1081, 0x1061};
// GENI I2C at 400 kHz from 19.2 MHz (i2c-qcom-geni.c): divider 2, high 5, low 11, cycle 22.
constexpr uint32_t kSclCounters = 5u << 20 | 11u << 10 | 22u, kClkCfg = 2u << 4 | 1u;

constexpr uint32_t kInFlight=4;
static_assert(kChannels==2 && kPeriodFrames==480 && kRate==48000);
static_assert(kInFlight*kPeriodFrames+SpeakerPCM::lag==NATIVE_IOA2_DEFAULT_OUT_LATENCY_FRAMES);
NativeIOA2SharedState speaker{};
#include "Tone.h"
bool testing=false;
extern "C" {
volatile unsigned soc_graph[12]; // last setup step, last error step/status, handle, starts, closes, pin mux, clock/data samples, ms
volatile int32_t soc_tone[4]; // result, submitted, completed, DSP status
void soc_audio_routes(unsigned *v) {
    v[0]=__atomic_load_n(&speaker.speaker_starts,__ATOMIC_RELAXED);
    v[1]=__atomic_load_n(&speaker.receiver_starts,__ATOMIC_RELAXED);
    v[2]=__atomic_load_n(&speaker.mic_starts,__ATOMIC_RELAXED);
    v[3]=__atomic_load_n(&speaker.actuator_starts,__ATOMIC_RELAXED);
    v[4]=__atomic_load_n(&speaker.wanted_route,__ATOMIC_ACQUIRE);
}
}
SpeakerPCM pcm{};

struct Region {OSSharedPtr<IOMemoryMap> keep; uintptr_t va = 0;};
bool mapRegion(uint64_t phys, uint64_t length, Region &region, IOOptionBits cache = kIOMapInhibitCache) {
    const uint64_t pageMask = uint64_t(PAGE_SIZE) - 1u;
    const uint64_t offset = phys & pageMask;
    const uint64_t span = (length + offset + pageMask) & ~pageMask;
    IODeviceMemory *memory = IODeviceMemory::withRange(phys - offset, span);
    if (!memory) return false;
    region.keep = OSSharedPtr<IOMemoryMap>(memory->map(kIOMapAnywhere | cache), OSNoRetain);
    memory->release();
    region.va = region.keep ? static_cast<uintptr_t>(region.keep->getVirtualAddress() + offset) : 0;
    return region.va != 0;
}
uint32_t rd32(uintptr_t base, uint32_t reg) {return *reinterpret_cast<volatile uint32_t *>(base + reg);}
void wr32(uintptr_t base, uint32_t reg, uint32_t value) {
    *reinterpret_cast<volatile uint32_t *>(base + reg) = value;
    __asm__ volatile("dsb sy" ::: "memory");
}
void cacheClean(const void *p, size_t len) {
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const size_t line = 4u << ((ctr >> 16) & 15);
    for (uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~(line - 1), end = reinterpret_cast<uintptr_t>(p) + len; a < end; a += line)
        __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}
uint32_t ioRd(void *ctx, uint32_t reg) {return rd32(reinterpret_cast<uintptr_t>(ctx), reg);}
void ioWr(void *ctx, uint32_t reg, uint32_t value) {wr32(reinterpret_cast<uintptr_t>(ctx), reg, value);}
uint32_t smmuRd(void *ctx, unsigned o) {return rd32(reinterpret_cast<uintptr_t>(ctx), o);}
void smmuWr(void *ctx, unsigned o, uint32_t v) {wr32(reinterpret_cast<uintptr_t>(ctx), o, v);}
int32_t smmuErrorCode(const char *e) {
    static const char *const names[] = {"SMMU AArch64 stage 1 unsupported", "DMA exceeds SMMU address width", "unsupported SMMU geometry",
        "conflicting stream mapping", "reserved context bank is not a bypass bank", "no free stream-match group",
        "SMMU bypass bank readback", "SMMU stream context readback", "SMMU stream mapping readback", "no free context bank", "bad window",
        "SMMU window bank readback", "SMMU window stream readback"};
    for (unsigned i = 0; i < sizeof names / sizeof *names; ++i) if (strcmp(e, names[i]) == 0) return static_cast<int32_t>(i) + 1;
    return 99;
}
uint64_t nowMs() {uint64_t ns; absolutetime_to_nanoseconds(mach_absolute_time(), &ns); return ns / 1000000;}
void fail(int step) {
    native_audio_stats[0] = -step;
    IOLog("soc-au: FAIL step=%d dsp=%d amps=%x/%x/%x i2cf=%d\n", step, native_audio_stats[1],
          native_audio_stats[6], native_audio_stats[7], native_audio_stats[8], native_audio_stats[13]);
}
void stage(int step) {native_audio_stats[0] = step;}

struct Audio {
    Region gccLow, gcc18, gcc1e, gcc23, gccVote, smmu, se[2];
    Region pins[16];
    unsigned pinCount;
    GeniI2c bus[2];
    OSSharedPtr<IOBufferMemoryDescriptor> buffer;
    uint8_t *bufferVa;
    uint64_t bufferPa;
    Region low;
    uint64_t dspAddr;   // the buffer as the DSP takes it
    ShengAdspChannel *channel;
    IOLock *lock;
    IOSimpleLock *ringLock;
    struct {uint32_t length; uint8_t data[kMessage];} ring[kRing];
    uint32_t ringHead, ringCount, token, handle;
    volatile uint32_t up;

    bool graphOpen, prepareSent;
    bool running;
    uint64_t next,done;
    uint32_t inFlight,epoch,tokenBase;
};
Audio gAudio;

// DSP thread: copy and wake, nothing else.
void dspState(void *, int up) {
    native_audio_service[4]=up?1:0;
    __atomic_store_n(&gAudio.up, up ? 1u : 0u, __ATOMIC_RELEASE);
    IOLockWakeup(gAudio.lock, &gAudio.ringCount, false);
}
void dspReceive(void *, const uint8_t *data, uint32_t length) {
    IOSimpleLockLock(gAudio.ringLock);
    if (gAudio.ringCount < kRing) {
        auto &slot = gAudio.ring[(gAudio.ringHead + gAudio.ringCount) % kRing];
        slot.length = length < kMessage ? length : kMessage;
        memcpy(slot.data, data, slot.length);
        gAudio.ringCount++;
    }
    IOSimpleLockUnlock(gAudio.ringLock);
    IOLockWakeup(gAudio.lock, &gAudio.ringCount, false);
}
// The next answer, waiting up to ms; false on timeout.
bool nextAnswer(ArAnswer &a, uint32_t ms) {
    const uint64_t end = nowMs() + ms;
    for (;;) {
        uint8_t data[kMessage];
        uint32_t length = 0;
        IOSimpleLockLock(gAudio.ringLock);
        if (gAudio.ringCount) {
            auto &slot = gAudio.ring[gAudio.ringHead];
            length = slot.length;
            memcpy(data, slot.data, length);
            gAudio.ringHead = (gAudio.ringHead + 1) % kRing;
            gAudio.ringCount--;
        }
        IOSimpleLockUnlock(gAudio.ringLock);
        if (length) {
            if (ar_parse(data, length, &a) == ArBad) {
                if (nowMs() >= end) return false;
                continue;
            }
            native_audio_stats[2] = native_audio_stats[2] + 1;
            native_audio_stats[12] = (int32_t)a.opcode;
            return true;
        }
        const uint64_t now = nowMs();
        if (now >= end) return false;
        uint64_t deadline;
        clock_interval_to_deadline((uint32_t)(end - now), kMillisecondScale, &deadline);
        IOLockLock(gAudio.lock);
        if (!gAudio.ringCount) IOLockSleepDeadline(gAudio.lock, &gAudio.ringCount, deadline, THREAD_UNINT);
        IOLockUnlock(gAudio.lock);
    }
}
bool send(const uint8_t *packet, uint32_t length) {return length && sheng_adsp_send(gAudio.channel, packet, length) == 0;}
// Ignore stale control replies, especially across successive SET_CFGs.
void handle(const ArAnswer &a);
void micCompletion(const ArAnswer &a);
bool command(uint32_t length, const uint8_t *packet, uint32_t opcode, unsigned step) {
    soc_graph[0]=step;
    native_audio_stats[1]=-60;
    const uint32_t token=gAudio.token;
    if (!length || !send(packet,length)) {native_audio_stats[1]=-66;return false;}
    const auto start=nowMs();
    for (;;) {
        const auto elapsed=nowMs()-start;
        ArAnswer a{};
        if(elapsed>=2000 || !nextAnswer(a,uint32_t(2000-elapsed)))return false;
        if(a.opcode==AR_OP_WRITE_DONE){handle(a);native_audio_passed=native_audio_passed+1;continue;}
        if(a.opcode==AR_OP_READ_DONE){micCompletion(a);continue;}
        if(a.token!=token)continue;
        if(a.opcode==AR_OP_MEM_MAP_DONE && opcode==AR_OP_MEM_MAP){
            if(!a.handle){native_audio_stats[1]=-53;return false;}
            gAudio.handle=a.handle;
            soc_graph[3]=a.handle;
            native_audio_stats[3]=(int32_t)a.handle;
            native_audio_stats[1]=0;
            return true;
        }
        if(a.opcode==GPR_OP_BASIC_RESULT && a.result_opcode==opcode){
            if(opcode==AR_OP_MEM_MAP && a.status==0)continue;
            native_audio_stats[1]=(int32_t)a.status;
            return a.status==0;
        }
    }
}

// One I2C transfer on bus b, waiting by polling (20 us steps, 20 ms per stage of the timeout ladder).
bool transfer(unsigned b, uint8_t address, const Cs35Action &act, uint32_t *value) {
    GeniI2c &g = gAudio.bus[b];
    g.address = address;
    const int started = act.read_length ? geni_i2c_start_read_bytes(&g, act.bytes, act.length, act.read_length)
                                        : geni_i2c_start_write_bytes(&g, act.bytes, act.length);
    if (started) {native_audio_stats[13]=native_audio_stats[13]+1;return false;}
    for (int stageLeft = 3; stageLeft > 0; ) {
        for (unsigned i = 0; i < 1000; ++i) {
            const int r = geni_i2c_poll(&g);
            if (r == GeniDone) {if (value) *value = cs35_wire_value(g.rx); return true;}
            if (r == GeniFailed) {native_audio_stats[13] = native_audio_stats[13] + 1; return false;}
            IODelay(20);
        }
        const int r = geni_i2c_timeout(&g);
        if (r != GeniPending) break;
        --stageLeft;
    }
    native_audio_stats[13] = native_audio_stats[13] + 1;
    return false;
}
struct Amp {
    uint8_t addr;
    bool read(unsigned reg,unsigned &v) {
        Cs35Action a={};
        pack(a.bytes,reg); a.length=4; a.read_length=4;
        return transfer(1,addr,a,&v);
    }
    static void pack(uint8_t *buf,unsigned v) {
        for (int i=0;i<4;i++) buf[i]=(uint8_t)(v>>(24-8*i));
    }
    bool write(unsigned reg,unsigned v) {
        Cs35Action a={};
        pack(a.bytes,reg); pack(a.bytes+4,v); a.length=8;
        return transfer(1,addr,a,nullptr);
    }
    void wait() {IOSleep(1);}
};
Amp amps[2]={{socamp::left},{socamp::right}};
void silence() {
    for (auto p:resets) if (p) wr32(p,4,0);
    native_audio_stats[7]=0;
    faulted=true;
    native_audio_stats[8]=3;
}
// The DSP's audio streams in pass-through (the bypass bank the storage and touch drivers share). Programming a translating context for
// them reset the board every time (i496 to i502, whatever bank or table): the hypervisor does not let the kernel translate them.
bool setupSmmu() {
    if (!mapRegion(kSmmu, TB_APPS_SMMU_SIZE, gAudio.smmu)) return false;
    struct smmu_io io = {reinterpret_cast<void *>(gAudio.smmu.va), smmuRd, smmuWr};
    AppsSmmuLock smmuGuard;
    if (!smmuGuard.ready()) return false;
    int32_t result = 0;
    for (unsigned i = 0; i < sizeof kStreams / sizeof *kStreams; ++i) {
        struct smmu_plan plan = smmu_plan_bypass(&io, kStreams[i], gAudio.bufferPa, kBufferBytes);
        const char *e = plan.error ? plan.error : smmu_configure_bypass(&io, &plan, kStreams[i]);
        if (!e) result |= 1 << i;
        else if (!(result >> 8)) result |= smmuErrorCode(e) << 8;
    }
    native_audio_stats[9] = result;
    return (result & 1) != 0;
}

// The DSP takes 32-bit buffer addresses (its client hands it 32-bit IOVAs; i491 to i495: a buffer above 4 GiB was refused with status 1),
// and every page the kernel owns lies above 4 GiB. The buffer is 64 KiB of low DRAM the UEFI memory map leaves conventional and nothing
// uses after boot (the gap 0xCCF80000 to 0xD8000000; audio-pa moves it), mapped write-combined (normal non-cacheable: memset and
// memcpy need normal memory). The DSP takes it as address | stream index << 32: index 1 of the audio streams (0x1001 & 0xf), as its
// client sends it; i491 to i495 sent a 36-bit address, whose upper word the DSP read as stream 8 and refused with status 1.
extern "C" unsigned long gPhysBase;
constexpr uint64_t kLowBuffer = 0xd0000000ULL;
bool setupBuffer() {
    uint64_t pa = kLowBuffer;
    if (gPhysBase < pa + kBufferBytes) return false;

    if ((pa & 0xfff) || pa + kBufferBytes > 0x100000000ULL || !mapRegion(pa, kBufferBytes, gAudio.low, kIOMapWriteCombineCache)) return false;
    gAudio.bufferPa = pa;
    gAudio.dspAddr = pa | 1ull << 32;
    gAudio.bufferVa = reinterpret_cast<uint8_t *>(gAudio.low.va);
    native_audio_pa = gAudio.bufferPa;
    memset(gAudio.bufferVa, 0, kBufferBytes);
    return true;
}

bool setupPins() {
    auto pin = [](unsigned gpio) -> uintptr_t {
        if (gAudio.pinCount >= 16 || !mapRegion(kTlmm + tb_tlmm_ctl(gpio), 0x1000, gAudio.pins[gAudio.pinCount])) return 0;
        return gAudio.pins[gAudio.pinCount++].va;
    };
    for (unsigned g : kI2sPins) if (!pin(g)) return false;
    for (unsigned g : kI2cPins) {uintptr_t p = pin(g); if (!p) return false; wr32(p, 0, 2u << 2 | 0u << 6 | 3u);}
    resets[0]=pin(182); resets[1]=pin(183);
    const uintptr_t select=pin(68);
    if (!resets[0] || !resets[1] || !select) return false;
    auto output=[](uintptr_t p,uint32_t cfg){
        const unsigned eg=(rd32(p,0)&0x800)?0x1000:0;
        wr32(p,4,0); wr32(p,0,eg|cfg);
    };
    for(auto p:resets) output(p,0x3c0);
    output(select,0x200);
    IOSleep(5);
    for(auto p:resets) wr32(p,4,2);
    IOSleep(20);
    return true;
}

bool setupClocks() {
    if (!mapRegion(kGcc, 0x1000, gAudio.gccLow) || !mapRegion(kGcc + 0x18000, 0x1000, gAudio.gcc18) ||
        !mapRegion(kGcc + 0x1e000, 0x1000, gAudio.gcc1e) || !mapRegion(kGcc + 0x23000, 0x1000, gAudio.gcc23) ||
        !mapRegion(kGcc + 0x52000, 0x1000, gAudio.gccVote)) return false;
    wr32(gAudio.gccVote.va, TB_GCC_GPLL0_ENABLE & 0xfff, rd32(gAudio.gccVote.va, TB_GCC_GPLL0_ENABLE & 0xfff) | 1u);
    for (unsigned i = 0; i < 10000 && !(rd32(gAudio.gccLow.va, TB_GCC_GPLL0_MODE) & (1u << 31)); ++i) IODelay(10);
    if (sm8550_gcc_update32) {
        if (!sm8550_gcc_update32(reinterpret_cast<volatile uint32_t *>(gAudio.gccVote.va + (kVote2 & 0xfff)),0,kVote2Bits)) return false;
    } else wr32(gAudio.gccVote.va, kVote2 & 0xfff, rd32(gAudio.gccVote.va, kVote2 & 0xfff) | kVote2Bits);
    auto halt = [](uint32_t reg) -> uint32_t {
        const uintptr_t page = (reg >> 12) == 0x18 ? gAudio.gcc18.va : (reg >> 12) == 0x1e ? gAudio.gcc1e.va : gAudio.gcc23.va;
        return rd32(page, reg & 0xfff);
    };
    bool ok = false;
    for (unsigned i = 0; i < 2000 && !ok; ++i) {
        ok = true;
        for (uint32_t reg : kHalts) {const uint32_t v = halt(reg); if ((v & TB_CBCR_CLK_OFF) && !(v & 2u)) ok = false;}
        if (!ok) IODelay(10);
    }
    return ok;   // never touch an engine without running clocks
}

// Brings one engine to I2C at 400 kHz if the boot loader left it unconfigured, then hands it to the transfer core.
bool setupBus(unsigned b) {
    if (!mapRegion(kSe[b], TB_SE_SIZE, gAudio.se[b])) return false;
    const uintptr_t se = gAudio.se[b].va;
    const uintptr_t rcg = (b == 0 ? gAudio.gcc18.va : gAudio.gcc1e.va) + (kRcg[b] & 0xfff);
    unsigned level = 0xff;
    for (unsigned l = 0; l < TB_DFS_LEVELS && level == 0xff; ++l) {
        const uint64_t hz = tb_dfs_level_hz(rd32(rcg, TB_RCG_PERF_CFG(l)), rd32(rcg, TB_RCG_PERF_M(l)), rd32(rcg, TB_RCG_PERF_N(l)));
        if (hz == 19200000ULL) level = l;
    }
    const uint32_t proto = (rd32(se, GENI_FW_REVISION) >> 8) & 0xff;
    native_audio_stats[10 + b] = (int32_t)(proto << 24 | (rd32(se, GENI_CLK_CFG) & 0xffffff));
    if (proto != GENI_PROTO_I2C) return false;
    if (!(rd32(se, GENI_CLK_CFG) & 1u) || !rd32(se, GENI_SCL_COUNTERS)) {
        if (level == 0xff) return false;
        wr32(se, 0x28, rd32(se, 0x28) | 0x7fu);             // clock gating controls on
        wr32(se, 0xe30, rd32(se, 0xe30) | 0xfu);            // DMA clock gating controls on
        wr32(se, 0x24, 0x7fu);                              // default output control
        wr32(se, 0x20, 1u);                                 // force default
        wr32(se, 0xe18, 0);                                 // no GSI events
        wr32(se, 0x7c, level);
        wr32(se, GENI_CLK_CFG, kClkCfg);
        wr32(se, GENI_SCL_COUNTERS, kSclCounters);
    }
    const GeniIo io = {ioRd, ioWr, reinterpret_cast<void *>(se)};
    uint32_t config = 0;
    if (geni_i2c_prepare(&gAudio.bus[b], &io, 0x40, &config)) return false;
    native_audio_stats[10 + b] = (int32_t)config;
    return true;
}

bool setupAmps() {
    for (unsigned n=0;n<2;n++) {
        unsigned id=0,rev=0;
        bool ok=socamp::identify(amps[n],id,rev);
        native_audio_amps[n][0]=id; native_audio_amps[n][1]=rev;
        if (!ok) return false;
        native_audio_stats[6]=native_audio_stats[6]|(1<<n);
    }
    // No ASP, PLL or boost programming until the graph has started.
    for (auto &a:amps) if (!a.write(0x6000,socamp::mute)) return false;
    return true;
}
bool ampHealthy() {
    for (unsigned i=0;i<2;i++) {
        unsigned irq,pll;
        if (!amps[i].read(0x10010,irq) || !amps[i].read(0x10018,pll)) return false;
        native_audio_amps[i][2]=irq;native_audio_amps[i][3]=pll;
        if ((irq&socamp::faults) || (pll&0x80000010u)) return false;
    }
    return true;
}
extern "C" {
// code, side (1/2), pending mask, IRQ1 L/R, control L/R, wait ms,
// recovery count, successful shutdown count, service ready, last timeout mask
volatile unsigned soc_amp_stop[12];
}
void resetPairLow(){
    for(auto p:resets)if(p)wr32(p,4,0);
    native_audio_stats[7]=0;
}
bool powerDownAmps() {
    if(faulted)return false;
    socamp::StopReport r{};
    const auto result=socamp::stopPair(amps,nowMs,r);
    soc_amp_stop[1]=r.side;
    soc_amp_stop[2]=r.pending;
    soc_amp_stop[3]=r.irq[0];soc_amp_stop[4]=r.irq[1];
    soc_amp_stop[5]=r.ctrl[0];soc_amp_stop[6]=r.ctrl[1];
    soc_amp_stop[7]=r.elapsed;
    soc_amp_stop[0]=result;
    if(result==socamp::Clean){
        native_audio_stats[7]=0;
        soc_amp_stop[9]=soc_amp_stop[9]+1;
        return false;
    }
    if(result==socamp::Late){
        soc_amp_stop[11]=r.pending;
        resetPairLow();
        return true;
    }
    silence();
    fail(static_cast<int>(result));
    return false;
}
void restoreMutedPair(){
    // Only after a clean graph stop and clock release. Do not retry a
    // protection trip, I2C error, or unreadable power state.
    IOSleep(5);
    for(auto p:resets)wr32(p,4,2);
    IOSleep(20);
    native_audio_stats[6]=0;
    bool ok=setupAmps();
    for(auto &a:amps){
        unsigned ctrl=0,irq=0,raw=0;
        if(!ok || !a.read(0x2014,ctrl) || (ctrl&1u) ||
           !a.read(0x10010,irq) || !a.read(0x10090,raw) ||
           ((irq|raw)&socamp::faults)){ok=false;break;}
    }
    if(!ok){
        soc_amp_stop[0]=socamp::InitFailed;
        silence();fail(77);return;
    }
    soc_amp_stop[8]=soc_amp_stop[8]+1;
}
bool waitUp(uint32_t ms) {
    const uint64_t end = nowMs() + ms;
    while (!__atomic_load_n(&gAudio.up, __ATOMIC_ACQUIRE)) {
        if (nowMs() >= end) return false;
        IOSleep(10);
    }
    return true;
}

// Asks until the framework manager says ready (status 1), 100 ms apart, at most 100 times.
bool dspReady() {
    uint8_t b[GPR_MAX_PACKET];
    for (unsigned query = 0; query < 100; ++query) {
        const GprPacket q = {.dst_domain = GPR_DOMAIN_ADSP, .src_domain = GPR_DOMAIN_APPS, .src_port = kPort, .dst_port = GPR_PORT_APM,
                             .token = ++gAudio.token, .opcode = GPR_OP_APM_GET_SPF_STATE};
        if (send(b, gpr_encode(b, sizeof b, &q, nullptr, 0))) {
            const uint64_t end = nowMs() + 1000;
            ArAnswer a;
            while (nowMs() < end && nextAnswer(a, 1000)) {
                if (a.opcode == GPR_OP_APM_SPF_STATE) {native_audio_stats[1] = (int32_t)a.status; if (a.status == 1) return true; break;}
                if (a.opcode == GPR_OP_BASIC_RESULT && a.result_opcode == GPR_OP_APM_GET_SPF_STATE) {native_audio_stats[1] = (int32_t)a.status; break;}
            }
        }
        IOSleep(100);
    }
    fail(51);
    return false;
}


bool idleForTest(){
    return !__atomic_load_n(&speaker.speaker_running,__ATOMIC_ACQUIRE) &&
           !__atomic_load_n(&speaker.receiver_running,__ATOMIC_ACQUIRE) &&
           !__atomic_load_n(&speaker.mic_running,__ATOMIC_ACQUIRE);
}
bool requested(){
    if(testing)return idleForTest();
    return __atomic_load_n(&speaker.speaker_running,__ATOMIC_ACQUIRE)!=0 &&
        __atomic_load_n(&speaker.wanted_route,__ATOMIC_ACQUIRE)==NATIVE_IOA2_ROUTE_SPEAKER;
}
bool active(){
    return requested() && gAudio.epoch==__atomic_load_n(&speaker.output_epoch,__ATOMIC_ACQUIRE);
}
bool submit(uint64_t n) {
    uint8_t b[GPR_MAX_PACKET];
    const uint32_t slot = (uint32_t)(n % kSlots);
    int16_t *dst = reinterpret_cast<int16_t *>(gAudio.bufferVa + slot * kPeriodBytes);

    if(testing){
        for(unsigned i=0;i<kPeriodFrames;i++)
            dst[2*i]=dst[2*i+1]=testSample((unsigned)n*kPeriodFrames+i);
    } else {
        const unsigned vol=__atomic_load_n(&speaker.speaker_volume,__ATOMIC_ACQUIRE);
        const int32_t peak=(int32_t)pcm.pull(speaker.speaker_ring,dst,kPeriodFrames,pcm.origin+n*kPeriodFrames,vol);
        native_audio_service[7]=peak;
        if(peak>native_audio_service[6])native_audio_service[6]=peak;
    }
    if(!active())return false;
    cacheClean(dst, kPeriodBytes);
    if (!send(b, ar_write(b, sizeof b, kPort, gAudio.tokenBase+(uint32_t)n, gAudio.dspAddr + slot * kPeriodBytes, gAudio.handle, kPeriodBytes))) return false;
    if(testing)soc_tone[1]=soc_tone[1]+1;
    else native_audio_stats[4] = native_audio_stats[4] + 1;
    gAudio.inFlight++;
    return true;
}

bool graphs(uint32_t opcode) {
    uint8_t b[GPR_MAX_PACKET];
    return command(socplay::control(b,sizeof b,++gAudio.token,opcode),b,opcode,
                   opcode==AR_OP_GRAPH_PREPARE?6:opcode==AR_OP_GRAPH_START?7:opcode==AR_OP_GRAPH_STOP?8:9);
}
bool closeGraphs(){
    if(!gAudio.graphOpen)return true;
    bool ok=true;
    if(gAudio.prepareSent && !graphs(AR_OP_GRAPH_STOP))ok=false;
    if(!graphs(AR_OP_GRAPH_CLOSE))return false;
    gAudio.graphOpen=gAudio.prepareSent=false;
    if(gAudio.handle){
        uint8_t b[32];
        if(!command(socplay::unmapPacket(b,sizeof b,++gAudio.token,gAudio.handle),b,AR_OP_MEM_UNMAP,10))return false;
        gAudio.handle=0;
    }
    soc_graph[5]=soc_graph[5]+1;
    return ok;
}
// LPASS and BCLK are already on. Restore just the audio mux bits, after
// the vote, in case firmware changed the pad state while playback was idle.
bool connectPlayback(){
    unsigned ready=0;
    for(unsigned i=0;i<4;++i){
        const uintptr_t p=gAudio.pins[i].va;
        if(!p)return false;
        constexpr unsigned mask=0x13ffu, cfg=(1u<<2)|(3u<<6);
        wr32(p,0,(rd32(p,0)&~mask)|cfg);
        if((rd32(p,0)&mask)==cfg)ready|=1u<<i;
    }
    soc_graph[6]=ready;
    IODelay(100);
    if(ready!=15){soc_graph[0]=11;return false;}
    uint8_t b[socplay::openBytes];
    const ArFormat f={kRate,16,kChannels};
    if(!command(socplay::openPacket(b,sizeof b,++gAudio.token),b,AR_OP_GRAPH_OPEN,1))return false;
    gAudio.graphOpen=true;
    if(!command(socplay::mapPacket(b,sizeof b,++gAudio.token,gAudio.dspAddr,socmic::offset),b,AR_OP_MEM_MAP,2) ||
       !command(socplay::configSink(b,sizeof b,++gAudio.token),b,AR_OP_SET_CFG,3) ||
       !command(ar_config_playback_stream(b,sizeof b,kPort,++gAudio.token,&f),b,AR_OP_SET_CFG,4) ||
       !command(socplay::configSource(b,sizeof b,++gAudio.token),b,AR_OP_SET_CFG,5))return false;
    gAudio.prepareSent=true;
    if(!graphs(AR_OP_GRAPH_PREPARE) || !graphs(AR_OP_GRAPH_START))return false;
    soc_graph[4]=soc_graph[4]+1;
    return true;
}
// Last per-channel start, retained across stop. Phase 3 = verified after unmute.
// Capture failed register and value; bit 31 of err indicates a bus failure.
extern "C" {volatile unsigned soc_live[2][17];}
bool checkLive(unsigned n, bool audible) {
    using socamp::Reg;
    const Reg check[]={
        {0x2014,1,1}, {0x2018,0x31,0x21}, {0x4800,1u<<16,1u<<16},
        {0x4808,0x3f3f0700,0x10100200}, {0x4820,63,n}, {0x4840,63,16},
        {0x4c00,127,8}, {0x6c04,0x7e0,0x400|(12<<5)},
        {0x10098,0,0}, {0x10090,socamp::faults,0},
        {0x6000,0xbfff,audible?socamp::low:socamp::mute}
    };
    auto *s=soc_live[n];
    for(unsigned i=0;i<sizeof(check)/sizeof(*check);++i){
        const auto &r=check[i];
        unsigned v=0;
        if(!amps[n].read(r.reg,v)){s[1]=r.reg|0x80000000u;return false;}
        s[i+2+(i==10 && audible)]=v;
        if((v&r.mask)!=r.val){s[1]=r.reg;return false;}
    }
    s[0]=audible?3:2;
    return true;
}
bool powerUpAmps() {
    for(auto &s:soc_live)for(auto &v:s)v=0;
    for(unsigned n=0;n<2;++n){
        soc_live[n][0]=1;
        if(!socamp::init(amps[n],n) || !socamp::power(amps[n]) || !checkLive(n,false))return false;
    }
    // Never unmute one channel while the other is still configuring.
    if (!ampHealthy()) return false;
    native_audio_stats[7]=3;
    for(unsigned n=0;n<2;++n)
        if(!amps[n].write(0x6000,socamp::low) || !checkLive(n,true))return false;
    return ampHealthy();
}
#include "SpeakerClock.h"
SpeakerClock clocks;
bool voteSpeaker(bool bit,bool on){
    uint8_t b[GPR_MAX_PACKET];
    const uint32_t token=++gAudio.token;
    const uint32_t len=speakerVote(b,sizeof b,token,bit,on);
    native_audio_stats[1]=-60;
    if(!send(b,len))return false;
    const auto start=nowMs();
    for(;;){
        const auto elapsed=nowMs()-start;
        ArAnswer a{};
        if(elapsed>=2000 || !nextAnswer(a,(uint32_t)(2000-elapsed)))return false;
        if(a.opcode==AR_OP_READ_DONE){micCompletion(a);continue;}
        if(a.token!=token || a.src_port!=AR_PRM_IID)continue;
        if(a.opcode!=(on?AR_OP_PRM_REQUEST_DONE:AR_OP_PRM_RELEASE_DONE) &&
           !(a.opcode==GPR_OP_BASIC_RESULT && a.result_opcode==(on?AR_OP_PRM_REQUEST:AR_OP_PRM_RELEASE)))continue;
        native_audio_stats[1]=(int32_t)a.status;
        return !a.status;
    }
}
void startOutput() {
    if (gAudio.running || faulted || !requested()) return;
    gAudio.epoch=__atomic_load_n(&speaker.output_epoch,__ATOMIC_ACQUIRE);
    const int rc=clocks.acquire(voteSpeaker);
    if(rc){silence();fail(rc);return;}
    auto abortStart=[](int error){
        const auto status=native_audio_stats[1];
        if(error){
            soc_graph[1]=soc_graph[0]; soc_graph[2]=unsigned(status);
            silence();
        }
        if(!closeGraphs() && !error)error=64;
        if(!clocks.release(voteSpeaker) && !error)error=69;
        if(error){silence();fail(error);}
        native_audio_stats[1]=status;
    };
    for (auto &a:amps) if (!a.write(0x10018,0x12)) {abortStart(60);return;}
    if(!connectPlayback()){abortStart(61);return;}
    if(!active()){abortStart(0);return;}
    if(!powerUpAmps()){abortStart(62);return;}
    if(!active()){
        const bool reset=powerDownAmps();
        abortStart(0);
        if(reset && !faulted)restoreMutedPair();
        return;
    }
    const auto anchor=__atomic_load_n(&speaker.speaker_anchor_host,__ATOMIC_ACQUIRE);
    const auto now=mach_absolute_time();
    pcm.origin=native_ioa2_ticks_to_frames(now>=anchor?now-anchor:0,&pcm.timebase);
    gAudio.tokenBase+=(uint32_t)gAudio.next+1;
    gAudio.next=gAudio.done=0;
    gAudio.inFlight=0;
    playback.arm(nowMs(),0);
    gAudio.running=true;
    if(!testing)native_audio_stats[14]=native_audio_stats[14]+1;
}
void stopOutput(){
    gAudio.running=false;
    const bool needsReset=powerDownAmps();
    if(!closeGraphs()){silence();fail(64);}
    if(!clocks.release(voteSpeaker)){silence();fail(69);}
    if(needsReset && !faulted)restoreMutedPair();
    if(!testing)native_audio_stats[14]=native_audio_stats[14]+0x10000;
}
void handle(const ArAnswer &a){
    if(!gAudio.running || a.opcode!=AR_OP_WRITE_DONE || !gAudio.inFlight)return;
    // Late replies from a stopped graph cannot release a live DMA slot.
    if(a.token!=gAudio.tokenBase+(uint32_t)gAudio.done || a.handle!=gAudio.handle ||
       a.address!=gAudio.dspAddr+(gAudio.done%kSlots)*kPeriodBytes)return;
    if(a.status){native_audio_stats[1]=(int32_t)a.status;silence();fail(65);return;}
    if(testing)soc_tone[2]=soc_tone[2]+1;
    else native_audio_stats[5]=native_audio_stats[5]+1;
    gAudio.inFlight--;
    gAudio.done++;
    if(!testing && active())native_ioa2_on_output_dma(NATIVE_IOA2_ROUTE_SPEAKER,pcm.origin+gAudio.done*kPeriodFrames,mach_absolute_time());
}
// Snapshot TLMM input-level transitions once while tone 1 is queued.
// These are only a hint: an output-only pad need not expose its input.
void samplePads(){
    unsigned prev[4]={},edges[4]={};
    for(unsigned k=0;k<=192;k++){
        for(unsigned i=0;i<4;i++){
            const unsigned bit=rd32(gAudio.pins[i].va,4)&1;
            if(k && prev[i]!=bit)edges[i]++;
            prev[i]=bit;
        }
        if(k!=192)IODelay(1);
    }
    for(unsigned i=0;i<4;i++)soc_graph[7+i]=edges[i];
}
bool checkToneVolume(){
    for(unsigned n=0;n<2;n++){
        unsigned v=0;
        if(!amps[n].read(0x6000,v)){soc_live[n][1]=0x80006000u;return false;}
        soc_live[n][14]=v;
        // Observe the analog mute and error volume; never force or clear either.
        unsigned out=0,ev=0;
        if(!amps[n].read(0x2024,out)){soc_live[n][1]=0x80002024u;return false;}
        if(!amps[n].read(0x6418,ev)){soc_live[n][1]=0x80006418u;return false;}
        soc_live[n][15]=out;
        soc_live[n][16]=ev;
        if((v&0xbfff)!=socamp::low){soc_live[n][1]=0x6000;return false;}
    }
    return true;
}
// Use production clocks, amp protection, DMA queue and strict completion checks.
// No fabricated iOS starts, timestamps or rendered frames.
void selfTestBeep() {
    unsigned enabled=0;
    if(!PE_parse_boot_argn("audio-test",&enabled,sizeof enabled) || enabled!=1)return;
    if(faulted || !idleForTest()){soc_tone[0]=3;return;}
    testing=true;
    soc_tone[0]=1;
    startOutput();
    const auto began=nowMs(), end=began+750;
    int status=0;
    while(gAudio.running && !faulted && gAudio.done<testPeriods){
        if(!active()){status=3;break;}
        if(nowMs()>=end){status=-60;break;}
        if(!__atomic_load_n(&gAudio.up,__ATOMIC_ACQUIRE) || !ampHealthy()){
            silence();fail(63);break;
        }
        while(gAudio.inFlight<kInFlight && gAudio.next<testPeriods){
            if(!submit(gAudio.next)){status=active()?-66:3;break;}
            ++gAudio.next;
        }
        if(status)break;
        ArAnswer a{};
        const auto previous=gAudio.done;
        if(nextAnswer(a,20))handle(a);
        if(gAudio.done==12 && previous!=12 && !faulted && active()){
            samplePads();
            if(!checkToneVolume()){silence();fail(63);break;}
        }
    }
    if(!status)status=faulted?native_audio_stats[0]:(gAudio.running && gAudio.done==testPeriods?2:3);
    soc_graph[11]=unsigned(nowMs()-began);
    soc_tone[3]=native_audio_stats[1];
    if(gAudio.running)stopOutput();
    if(faulted)status=native_audio_stats[0]<0?native_audio_stats[0]:-63;
    testing=false;
    soc_tone[0]=status;
    IOLog("soc-au: test=%d sent=%d done=%d dsp=%d\n",status,soc_tone[1],soc_tone[2],soc_tone[3]);
}
#include "capture.inc"
void serve(){
    uint64_t check=0;
    while(!faulted){
        soc_amp_stop[10]=1;
        native_audio_service[2]=(int32_t)__atomic_load_n(&speaker.speaker_volume,__ATOMIC_ACQUIRE);
        if(gAudio.running && !active()){stopOutput();continue;}
        if(mic.started && !micActive()){micStop(8);continue;}
        if(!mic.started && !mic.blocked && micWanted() && micEpoch()!=mic.attempted){
            if(const int status=micStart())micStop(status);
            if(gAudio.running)playback.arm(nowMs(),gAudio.done);
        }
        if(requested() && !gAudio.running){startOutput();continue;}
        if(mic.started)micPump();
        if(!gAudio.running && !mic.started){IOSleep(8);continue;}
        while(gAudio.inFlight<kInFlight && active()){
            if(!submit(gAudio.next)){if(active()){silence();fail(66);}break;}
            ++gAudio.next;
        }
        if(faulted)break;
        ArAnswer a;
        if(nextAnswer(a,mic.started?10:20)){
            if(a.opcode==AR_OP_READ_DONE)micCompletion(a);
            else handle(a);
        }
        const uint64_t now=nowMs();
        if(!faulted && active() && now>=check){
            check=now+100;
            if(!playback.healthy(now,gAudio.done,__atomic_load_n(&gAudio.up,__ATOMIC_ACQUIRE),gAudio.inFlight) || !ampHealthy()){
                silence();fail(63);
            }
        }
    }
    soc_amp_stop[10]=0;
    if(mic.started)micStop(-18);
    if(gAudio.running){gAudio.running=false;closeGraphs();}
    const int status=native_audio_stats[1];
    clocks.release(voteSpeaker);
    native_audio_stats[1]=status;
}
extern "C" {extern volatile unsigned e78_audio[6];}
void audioThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "audio");
    const uint64_t start = nowMs();
    // Publish after root mount. Defer panel-dependent hardware work until display is live.
    stage(4);
    while(!__atomic_load_n(&e78_audio[0],__ATOMIC_ACQUIRE)) IOSleep(50);
    stage(10);

    NativeIOA2Config cfg{};
    native_ioa2_config_init_defaults(&cfg);
    cfg.endpoint_mask=NATIVE_IOA2_EP_ALL;
    cfg.initial_route=NATIVE_IOA2_ROUTE_SPEAKER;
    cfg.receiver_channels=1;
    cfg.mic_channels=1;
    static const NativeIOA2ActuatorOps actOps = {
        nullptr,
        [](void *) -> int { return 0; },
        nullptr, nullptr, nullptr
    };
    cfg.enable_actuator=true;
    cfg.actuator_ops=&actOps;
    cfg.speaker_channels=kChannels;
    cfg.service_counters=native_audio_service;
    mach_timebase_info_data_t tb{};
    clock_timebase_info(&tb);
    if(!native_ioa2_timebase_init(kRate,tb.numer,tb.denom,&pcm.timebase)){fail(9);return;}
    if(pcm.timebase.ticks_num==400*pcm.timebase.ticks_den)native_ioa2_config_set_slew_19_2mhz(&cfg);
    pcm.slew.enabled=cfg.enable_zts_slew;
    for(unsigned i=0;i<3;i++)pcm.slew.cum_extra[i]=cfg.zts_slew_cum_extra[i];
    if(native_ioa2_audio_publish_into(&cfg,&speaker)||!speaker.speaker_ring||!speaker.receiver_ring||!speaker.mic_ring){fail(59);return;}
    e78_audio[5]=displayLive()?0:1;
    stage(12);
    while(!displayLive()) IOSleep(100);
    IOSleep(1500);
    if (!setupBuffer()) {fail(10); return;}
    if (!setupSmmu()) {fail(11); return;}
    stage(20);
    if (!setupPins()) {fail(20); return;}
    stage(30);
    if (!setupClocks()) {silence();fail(30);return;}
    if (!setupBus(1)) {silence();fail(31);return;}
    stage(40);
    if (!setupAmps()) {silence();fail(40);return;}
    stage(50);
    if (!waitUp(60000)) {fail(50); return;}
    stage(51);
    if (!dspReady()) return;
    native_audio_stats[15] = (int32_t)(nowMs() - start);
    stage(60);
    IOLog("soc-au: READY st=60 amps=%x pub=%d ms=%d\n", native_audio_stats[6], native_audio_service[0], native_audio_stats[15]);
    selfTestBeep();

    serve();
}
}
extern "C" void sheng_audio_probe(void) {
    unsigned mode = 0;
    if (!PE_parse_boot_argn("audio", &mode, sizeof mode) || mode != 1 || native_audio_stats[0]) return;
    native_audio_stats[0] = 1;
    if (!sheng_adsp_channel || !sheng_adsp_send) {fail(1); return;}
    gAudio.lock = IOLockAlloc();
    gAudio.ringLock = IOSimpleLockAlloc();
    if (!gAudio.lock || !gAudio.ringLock) {fail(2); return;}
    static const ShengAdspClient client = {dspState, dspReceive};
    gAudio.channel = sheng_adsp_channel("adsp_apps", kIntentSize, kIntentCount, 1, &client, nullptr);
    if (!gAudio.channel) {fail(49); return;}
    thread_t thread;
    if (kernel_thread_start(audioThread, nullptr, &thread) != KERN_SUCCESS) {fail(3); return;}
    thread_deallocate(thread);
}

// 16K board bridge stubs for socrates dual CS35L41 audio
extern "C" {
volatile unsigned e78_audio[6] = {1, 0, 0, 0, 0, 0};
volatile uint32_t sheng_audio_mic_active;
IOBufferMemoryDescriptor *sheng_audio_memory(uint32_t) { return nullptr; }
int sheng_audio_request(uint32_t) { return -19; }
}
