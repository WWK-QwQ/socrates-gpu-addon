// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "NativeIOA2Audio.h"
// SocratesAudio capture: TX3 -> PCM encoder -> shared memory. GPR graph
// parameters include their 8-byte padding. Playback owns 4001/4002.
namespace socmic {
constexpr uint32_t stream=0x4011, device=0x4012, dma=0x6020, enc=0x6021, reader=0x6022;
constexpr uint32_t bytes=1920, slots=4, offset=32768, mapBytes=8192;
constexpr uint32_t openBytes=520;
static_assert(bytes*slots<=mapBytes && offset%16384==0);
inline uint32_t openPacket(uint8_t *out, uint32_t n, uint32_t token) {
    using namespace socplay;
    const uint32_t graph[]={
        AR_APM_IID,0x08001001,96,0,2,
        socmic::stream,3,perf,4,lowLatency,direction,4,1,scenario,4,2,
        socmic::device,3,perf,4,lowLatency,direction,4,1,scenario,4,2,0,
        AR_APM_IID,0x08001000,128,0,2,
        0x5011,4,caps,8,1,gc,position,4,1,stack,4,8192,domain,4,GPR_DOMAIN_ADSP,
        0x5012,4,caps,8,1,gc,position,4,4,stack,4,8192,domain,4,GPR_DOMAIN_ADSP,0,
        AR_APM_IID,0x08001002,56,0,2,
        socmic::device,0x5012,1,AR_MOD_CODEC_DMA_SOURCE,dma,
        socmic::stream,0x5011,2,AR_MOD_PCM_ENC,enc,AR_MOD_RD_SHMEM,reader,0,
        AR_APM_IID,0x08001003,80,0,3,
        dma,1,ports,8,0,1, enc,1,ports,8,1,1, reader,1,ports,8,1,0,0,
        AR_APM_IID,0x08001004,40,0,2,dma,1,enc,2,enc,1,reader,2,0
    };
    const uint32_t header[]={(socmic::openBytes<<8)|0x60,0x302,AR_APM_IID,AR_APM_IID,token,AR_OP_GRAPH_OPEN,0,0,0,sizeof graph};
    static_assert(sizeof header+sizeof graph==socmic::openBytes);
    if(!out || n<socmic::openBytes)return 0;
    memcpy(out,header,sizeof header);
    memcpy(out+sizeof header,graph,sizeof graph);
    return socmic::openBytes;
}
inline uint32_t config(uint8_t *b,uint32_t n,uint32_t token,bool source) {
    const uint32_t dev[]={0,0,0,112,
        dma,0x08001017,16,0,48000,16|(2u<<16),1,0,
        dma,0x08001018,8,0,1,0,
        dma,0x08001063,16,0,1,4,3,0,
        dma,0x08001176,8,0,0,0};
    const uint32_t fmt[]={0,0,0,72,
        enc,0x08001008,32,0,1,socplay::pcm,20,16|(1u<<16),16|(15u<<16),1|(1u<<16),2u<<16,0x0201,
        reader,0x08001007,8,0,1,0};
    static_assert(sizeof dev==128 && sizeof fmt==88);
    GprPacket p{};
    p.src_domain=GPR_DOMAIN_APPS;p.dst_domain=GPR_DOMAIN_ADSP;
    p.src_port=socplay::client;p.dst_port=AR_APM_IID;p.token=token;p.opcode=AR_OP_SET_CFG;
    return gpr_encode(b,n,&p,source?dev:fmt,source?sizeof dev:sizeof fmt);
}
inline uint32_t control(uint8_t *b,uint32_t n,uint32_t token,uint32_t op){
    const uint32_t pair[]={stream,device};
    return ar_graph_command_list(b,n,AR_APM_IID,token,op,pair,2);
}
inline uint32_t readPacket(uint8_t *b,uint32_t n,uint32_t token,uint64_t addr,uint32_t handle){
    if(!handle || !addr || (addr&63))return 0;
    GprPacket p{};
    p.src_domain=GPR_DOMAIN_APPS;p.dst_domain=GPR_DOMAIN_ADSP;
    p.src_port=socplay::client;p.dst_port=reader;p.token=token;p.opcode=AR_OP_READ;
    const uint32_t body[]={uint32_t(addr),uint32_t(addr>>32),handle,bytes,0,0,0,0};
    return gpr_encode(b,n,&p,body,sizeof body);
}
// Tokens never restart at zero between sessions. Hold out-of-order replies
// until contiguous. Never expose a DMA pointer supplied by the device.
struct Queue {
    uint32_t nextToken=0x80000000, oldest=0x80000000;
    uint32_t frames[slots]{};
    uint64_t position=0;
    bool latched=false;
    void reset() {
        oldest=nextToken;
        memset(frames,0,sizeof frames);
        position=0; latched=false;
    }
    uint64_t address(uint64_t base,uint32_t token) const { return base+offset+(token%slots)*bytes; }
    bool space() const {return nextToken-oldest<slots;}
    int receive(const ArAnswer &a,uint64_t base,uint32_t handle) {
        if(a.opcode!=AR_OP_READ_DONE || a.src_port!=reader || a.dst_port!=socplay::client ||
           a.src_domain!=GPR_DOMAIN_ADSP || a.dst_domain!=GPR_DOMAIN_APPS ||
           a.token-oldest>=nextToken-oldest || !handle || a.handle!=handle ||
           a.address!=address(base,a.token) || frames[a.token%slots])return 0;
        if(a.status || a.offset || !a.data_bytes || a.data_bytes>bytes || (a.data_bytes&3u))return -1;
        frames[a.token%slots]=a.data_bytes/4;
        return 1;
    }
    // The transport is stereo. The published HPMic endpoint is mono.
    // No samples leave the DMA staging buffer except into IOAudio2's ring.
    void publish(const volatile int16_t *src,int16_t *dst,uint32_t count,
                 uint64_t elapsed,volatile int32_t *stats) {
        if(!latched){position=elapsed>=count?elapsed-count:0;latched=true;}
        unsigned peak=0,sum=0,nz=0;
        for(uint32_t i=0;i<count;++i){
            const int32_t s=(int32_t(src[2*i])+int32_t(src[2*i+1]))/2;
            const unsigned mag=unsigned(s<0?-s:s);
            if(mag>peak)peak=mag;
            sum+=mag; nz+=mag!=0;
            __atomic_store_n(&dst[position%NATIVE_IOA2_RING_FRAMES],int16_t(s),__ATOMIC_RELAXED);
            ++position;
        }
        stats[3]=int32_t(uint32_t(stats[3])+1);
        stats[4]=int32_t(uint32_t(stats[4])+count*4);
        if(peak>uint32_t(stats[5]))stats[5]=int32_t(peak);
        stats[6]=int32_t(sum/count);
        stats[7]=int32_t(uint32_t(stats[7])+nz);
        frames[oldest%slots]=0; ++oldest;
    }
};
}
