#pragma once
// Four silent periods prime the DSP. Two 220 ms tones separated by
// 80 ms of silence and a 40 ms tail. No change to gain or peak.
constexpr unsigned testPeriods=60;
inline int16_t testSample(unsigned n) {
    if(n<4*480 || n>=56*480 || (n>=26*480 && n<34*480)) return 0;
    const bool second=n>=34*480;
    n-=480*(second?34:4);
    const int cycle=second?64:48;
    const int p=(int(n)+cycle/4)%cycle;
    const int tri=(p<cycle/2?p:cycle-p)*(second?96:128)-1536;
    const unsigned tail=22*480-1-n;
    const unsigned fade=n<480?n:tail<480?tail:480;
    return int16_t(tri*int(fade)/480);
}
