#pragma once
#include "NativeIOA2Core.h"
struct SpeakerPCM {
    NativeIOA2Slew slew{};
    NativeIOA2Timebase timebase{};
    uint64_t origin=0;
    static constexpr unsigned lag=1440;
    unsigned pull(volatile int16_t *ring,int16_t *out,unsigned frames,uint64_t hardware,unsigned volume) const {
        const int32_t gain=native_ioa2_volume_q15(volume);
        unsigned peak=0;
        for(unsigned n=0;n<frames;n++,hardware++){
            if(hardware<lag){*out++=0;*out++=0;continue;}
            const uint64_t hw=hardware-lag;
            const uint64_t sample=native_ioa2_slew_hw_to_sample_frames(hw,&slew);
            const unsigned at=(sample%NATIVE_IOA2_RING_FRAMES)*2;
            const bool consumed=sample!=native_ioa2_slew_hw_to_sample_frames(hw+1,&slew);
            for(unsigned i=at;i<at+2;i++){
                const int32_t v=int32_t(ring[i])*gain/32768;
                const unsigned mag=v<0?-v:v;
                if(mag>peak)peak=mag;
                *out++=static_cast<int16_t>(v);
                if(consumed)ring[i]=0;
            }
        }
        return peak;
    }
};
