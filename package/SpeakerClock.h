#pragma once
// Socrates PRM client 7. LPASS_CORE (0x0800102b) differs from RSC_HW_CORE.
static inline uint32_t speakerVote(uint8_t *buf,uint32_t size,uint32_t token,bool clock,bool on){
    if(clock)return ar_prm_clock(buf,size,7,token,0x102,on?1536000:0);
    GprPacket packet{};
    packet.dst_domain=GPR_DOMAIN_ADSP;packet.src_domain=GPR_DOMAIN_APPS;
    packet.src_port=7;packet.dst_port=AR_PRM_IID;packet.token=token;
    packet.opcode=on?AR_OP_PRM_REQUEST:AR_OP_PRM_RELEASE;
    const uint32_t payload[]={0,0,0,20,AR_PRM_IID,0x0800102b,4,0,1};
    return gpr_encode(buf,size,&packet,payload,sizeof(payload));
}
struct SpeakerClock {
    bool core=false,bit=false;
    template<class Vote> int acquire(Vote vote){
        if(core||bit||!vote(false,true))return 67;
        core=true;
        if(!vote(true,true)){release(vote);return 68;}
        bit=true;
        return 0;
    }
    template<class Vote> bool release(Vote vote){
        if(bit){if(!vote(true,false))return false;bit=false;}
        if(core){if(!vote(false,false))return false;core=false;}
        return true;
    }
};
