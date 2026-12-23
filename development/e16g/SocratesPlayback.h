#pragma once
// Socrates AudioReach on little-endian arm64. APM owns graph and memory
// management. The endpoint client owns formats and PCM writes.
namespace socplay {
constexpr uint32_t client=0x2000, stream=0x4001, device=0x4002;
constexpr uint32_t streamContainer=0x5001, deviceContainer=0x5002, sink=0x6010;
constexpr uint32_t openBytes=568;
static_assert(AR_IID_PLAY_SHMEM==0x6001 && AR_IID_PLAY_DEC==0x6002 && AR_IID_PLAY_CNV==0x6003);
static_assert(GPR_HEADER_BYTES==24 && AR_APM_IID==1 && GPR_VERSION==0);
static_assert(__BYTE_ORDER__==__ORDER_LITTLE_ENDIAN__);
constexpr uint32_t perf=0x0800100e, direction=0x0800100f, scenario=0x08001010;
constexpr uint32_t caps=0x08001011, position=0x08001012, stack=0x08001013, domain=0x08001014;
constexpr uint32_t ports=0x08001015, gc=0x0b001001;
constexpr uint32_t rx=2, play=1, lowLatency=2;
constexpr uint32_t pcm=0x09001000, media=0x0800100c;
// One graph, two RX subgraphs. Each parameter length includes its zero
// padding. The last three links connect writer -> decoder -> converter -> I2S.
inline uint32_t openPacket(uint8_t *out, uint32_t n, uint32_t token) {
    constexpr uint32_t graph[] = {
        AR_APM_IID,0x08001001,96,0,2,
        stream,3,perf,4,lowLatency,direction,4,rx,scenario,4,play,
        device,3,perf,4,lowLatency,direction,4,rx,scenario,4,play,0,
        AR_APM_IID,0x08001000,128,0,2,
        streamContainer,4,caps,8,1,gc,position,4,1,stack,4,8192,domain,4,GPR_DOMAIN_ADSP,
        deviceContainer,4,caps,8,1,gc,position,4,4,stack,4,8192,domain,4,GPR_DOMAIN_ADSP,0,
        AR_APM_IID,0x08001002,64,0,2,
        stream,streamContainer,3,AR_MOD_WR_SHMEM,AR_IID_PLAY_SHMEM,
        AR_MOD_PCM_DEC,AR_IID_PLAY_DEC,AR_MOD_PCM_CNV,AR_IID_PLAY_CNV,
        device,deviceContainer,1,AR_MOD_I2S_SINK,sink,0,
        AR_APM_IID,0x08001003,104,0,4,
        AR_IID_PLAY_SHMEM,1,ports,8,0,1, AR_IID_PLAY_DEC,1,ports,8,1,1,
        AR_IID_PLAY_CNV,1,ports,8,1,1, sink,1,ports,8,1,0,0,
        AR_APM_IID,0x08001004,56,0,3,
        AR_IID_PLAY_SHMEM,1,AR_IID_PLAY_DEC,2, AR_IID_PLAY_DEC,1,AR_IID_PLAY_CNV,2,
        AR_IID_PLAY_CNV,1,sink,2,0
    };
    // Only this outgoing packet exceeds the generic GPR codec's 512 bytes.
    const uint32_t h[]={openBytes<<8 | ((GPR_HEADER_BYTES/4)<<4), GPR_DOMAIN_ADSP | (GPR_DOMAIN_APPS<<8),
                        AR_APM_IID, AR_APM_IID, token, AR_OP_GRAPH_OPEN,0,0,0,sizeof graph};
    static_assert(sizeof h + sizeof graph == openBytes);
    if(!out || n<openBytes) return 0;
    memcpy(out,h,sizeof h);
    memcpy(out+sizeof h,graph,sizeof graph);
    return openBytes;
}
inline uint32_t mapPacket(uint8_t *b,uint32_t n,uint32_t token,uint64_t address,uint32_t size) {
    if(!address || !size || (address&4095) || (size&4095) || address>UINT64_MAX-size)return 0;
    GprPacket p{};
    p.src_domain=GPR_DOMAIN_APPS; p.dst_domain=GPR_DOMAIN_ADSP;
    p.src_port=p.dst_port=AR_APM_IID; p.token=token; p.opcode=AR_OP_MEM_MAP;
    const uint32_t region[]={3u|(1u<<16),0,uint32_t(address),uint32_t(address>>32),size};
    return gpr_encode(b,n,&p,region,sizeof region);
}
inline uint32_t configSink(uint8_t *b,uint32_t n,uint32_t token) {
    // LPAIF secondary, SD1, internal WS. 48 kHz S16 stereo.
    const uint32_t i2s[]={0,1,2u|(1u<<16),0};
    const uint32_t format[]={48000,16u|(2u<<16),1,0}, factor[]={1,0};
    const ArParam params[]={
        {sink,0x08001019,sizeof i2s,reinterpret_cast<const uint8_t*>(i2s)},
        {sink,0x08001017,sizeof format,reinterpret_cast<const uint8_t*>(format)},
        {sink,0x08001018,sizeof factor,reinterpret_cast<const uint8_t*>(factor)}
    };
    return ar_set_cfg(b,n,client,token,AR_APM_IID,params,3);
}
inline uint32_t configSource(uint8_t *b,uint32_t n,uint32_t token) {
    // 20 bytes of PCM format including FL/FR padding, excluding its header.
    const uint32_t input[]={1,pcm,20,48000,16u|(1u<<16),16u|(15u<<16),1u|(2u<<16),0x0201};
    const ArParam p={AR_IID_PLAY_SHMEM,media,sizeof input,reinterpret_cast<const uint8_t*>(input)};
    return ar_set_cfg(b,n,client,token,AR_IID_PLAY_SHMEM,&p,1);
}
inline uint32_t control(uint8_t *b,uint32_t n,uint32_t token,uint32_t opcode) {
    const uint32_t pair[]={stream,device};
    return ar_graph_command_list(b,n,AR_APM_IID,token,opcode,pair,2);
}
}
namespace socplay {
inline uint32_t unmapPacket(uint8_t *b,uint32_t n,uint32_t token,uint32_t handle) {
    if(!handle)return 0;
    GprPacket p{};
    p.src_domain=GPR_DOMAIN_APPS; p.dst_domain=GPR_DOMAIN_ADSP;
    p.src_port=p.dst_port=AR_APM_IID; p.token=token; p.opcode=AR_OP_MEM_UNMAP;
    return gpr_encode(b,n,&p,&handle,sizeof handle);
}
}
