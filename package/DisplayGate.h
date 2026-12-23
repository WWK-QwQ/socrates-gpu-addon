#pragma once
extern "C" {
extern volatile unsigned native_legacy_swapstat[16];
extern volatile unsigned native_legacy_swap_accepted_count;
}
static inline bool displayLive(){
    return native_legacy_swapstat[7] || native_legacy_swapstat[9] ||
           native_legacy_swapstat[10] || native_legacy_swap_accepted_count;
}
