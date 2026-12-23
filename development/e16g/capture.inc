// HPMic owns the capture graph while recording. Run it on the existing GPR
// worker so there is one consumer of DSP replies.
extern "C" { volatile int32_t native_mic_capture[8]; }
struct Capture {
    Region mmio[6];
    QCOM_MIC_CTX codec{};
    socmic::Queue queue;
    uint32_t map=0, epoch=0, attempted=0;
    bool opened=false, started=false, blocked=false;
    int dmaError=0;
    uint64_t progress=0, anchor=0;
} mic;

bool micWanted() {
    return __atomic_load_n(&speaker.mic_running,__ATOMIC_ACQUIRE)!=0;
}
uint32_t micEpoch() {
    return __atomic_load_n(&speaker.input_epoch,__ATOMIC_ACQUIRE);
}
bool micActive() {
    return micWanted() && micEpoch()==mic.epoch;
}
bool micReply(uint32_t bytes,const uint8_t *packet,uint32_t operation,
              uint32_t source=AR_APM_IID,uint32_t special=0) {
    if(!send(packet,bytes)){native_mic_capture[1]=-66;return false;}
    const uint64_t until=nowMs()+500;
    while(nowMs()<until){
        ArAnswer a{};
        if(!nextAnswer(a,20))continue;
        if(a.opcode==AR_OP_WRITE_DONE){handle(a);continue;}
        if(a.opcode==AR_OP_READ_DONE){micCompletion(a);continue;}
        if(a.token!=gAudio.token || a.src_port!=source ||
           a.src_domain!=GPR_DOMAIN_ADSP || a.dst_domain!=GPR_DOMAIN_APPS)continue;
        if(special && a.opcode==special){
            if(operation==AR_OP_MEM_MAP)mic.map=a.handle;
            native_mic_capture[1]=int32_t(a.status);
            return !a.status && (operation!=AR_OP_MEM_MAP || mic.map);
        }
        if(a.opcode!=GPR_OP_BASIC_RESULT || a.result_opcode!=operation)continue;
        if(special && !a.status)continue;
        native_mic_capture[1]=int32_t(a.status);
        return !a.status;
    }
    native_mic_capture[1]=-60;
    return false;
}
int micVote(void *,uint32_t id,uint32_t hz,int on) {
    uint8_t packet[96];
    const auto token=++gAudio.token;
    const auto length=id==QMIC_PRM_CLK_TX_MCLK
        ? ar_prm_clock(packet,sizeof packet,7,token,id,on?hz:0)
        : ar_prm_vote(packet,sizeof packet,7,token,id==QMIC_PRM_CLK_MACRO?AR_HW_MACRO:AR_HW_DCODEC,on);
    const bool ok=micReply(length,packet,on?AR_OP_PRM_REQUEST:AR_OP_PRM_RELEASE,
        AR_PRM_IID,on?AR_OP_PRM_REQUEST_DONE:AR_OP_PRM_RELEASE_DONE);
    native_mic_stats[1]=native_mic_capture[1];
    return ok?0:-1;
}
bool micRail() {
    constexpr size_t size=0x20000;
    Region database,rsc;
    if(!mapRegion(0x81c60000,size,database) || !mapRegion(0x17a20000,0x10000,rsc))return false;
    auto *copy=static_cast<uint8_t *>(IOMallocData(size));
    if(!copy)return false;
    for(uint32_t i=0;i<size;i+=4){
        const uint32_t word=rd32(database.va,i);
        memcpy(copy+i,&word,4);
    }
    QcomRpmhResource rail{};
    const int rc=qcom_cmd_db_find(copy,size,"ldob15",&rail);
    IOFreeData(copy,size);
    if(rc)return false;
    AppsSmmuLock lock;
    if(!lock.ready())return false;
    const auto layout=qcom_rsc_layout(rd32(rsc.va,0));
    const uintptr_t base=rsc.va+0xd00;
    const uint32_t addr[]={rail.address+8,rail.address,rail.address+4};
    const uint32_t val[]={7,1800,1};
    QcomRpmhWrite writes[16];
    auto n=qcom_rpmh_active_request(&layout,2,addr,val,3,writes,16);
    if(!n)return false;
    for(unsigned i=0;i<n;++i)wr32(base,writes[i].offset,writes[i].value);
    const auto deadline=nowMs()+80;
    while(!(rd32(base,layout.irq_status)&4) && nowMs()<deadline)IOSleep(1);
    const bool done=rd32(base,layout.irq_status)&4;
    n=qcom_rpmh_finish(&layout,2,writes,16);
    for(unsigned i=0;i<n;++i)wr32(base,writes[i].offset,writes[i].value);
    return done;
}
bool micCodec() {
    const uint64_t addr[]={QMIC_PA_TLMM+tb_tlmm_ctl(QMIC_WCD9380_RST_GPIO),QMIC_PA_LPI_TLMM,
        QMIC_PA_LPI_SLEW,QMIC_PA_VA_MACRO,QMIC_PA_TX_MACRO,QMIC_PA_SWR_TX};
    const uint32_t size[]={0x1000,QMIC_SZ_LPI_TLMM,QMIC_SZ_LPI_SLEW,
        QMIC_SZ_VA_MACRO,QMIC_SZ_TX_MACRO,QMIC_SZ_SWR_TX};
    for(unsigned i=0;i<6;++i)
        if(!mic.mmio[i].va && !mapRegion(addr[i],size[i],mic.mmio[i]))return false;
    if(!micRail())return false;
    native_mic_stats[2]=3;
    QCOM_MIC_IO io{};
    io.rd32=[](void *,int r,uint32_t off){return rd32(mic.mmio[r].va,r==QMIC_REG_TLMM?off-QMIC_WCD9380_RST_GPIO*0x1000:off);};
    io.wr32=[](void *,int r,uint32_t off,uint32_t val){wr32(mic.mmio[r].va,r==QMIC_REG_TLMM?off-QMIC_WCD9380_RST_GPIO*0x1000:off,val);};
    io.delay_us=[](void *,uint32_t us){IODelay(us);};
    io.delay_ms=[](void *,uint32_t ms){IOSleep(ms);};
    io.prm_clk=micVote;
    qcom_mic_init_ctx(&mic.codec,&io);
    const int result=qcom_mic_hw_start(&mic.codec);
    native_mic_stats[3]=int32_t(mic.codec.swrm_version);
    native_mic_stats[5]=mic.codec.wcd_dev_num;
    native_mic_stats[8]=mic.codec.wcd_efuse_id;
    if(result)native_mic_capture[1]=result;
    return result==0;
}
bool micControl(uint32_t op) {
    uint8_t packet[96];
    return micReply(socmic::control(packet,sizeof packet,++gAudio.token,op),packet,op);
}
void micStop(int finalStage) {
    const int status=native_mic_capture[1];
    if(mic.started)micControl(AR_OP_GRAPH_STOP);
    mic.started=false;
    const bool closed=!mic.opened || micControl(AR_OP_GRAPH_CLOSE);
    mic.opened=false;
    bool unmapped=false;
    if(closed && mic.map){
        uint8_t packet[32];
        unmapped=micReply(socplay::unmapPacket(packet,sizeof packet,++gAudio.token,mic.map),
                          packet,AR_OP_MEM_UNMAP);
    }
    if(!closed || (mic.map && !unmapped))mic.blocked=true;
    // Close the analog capture even after a DSP error. Keep the DMA region
    // reserved if the DSP failed to acknowledge release.
    qcom_mic_hw_shutdown(&mic.codec);
    if(mic.codec.wcd_dev_num && mic.mmio[0].va)wr32(mic.mmio[0].va,4,0);
    if(!mic.blocked)memset(gAudio.bufferVa+socmic::offset,0,socmic::mapBytes);
    mic.map=0;
    mic.queue.reset();
    mic.dmaError=0;
    if(gAudio.running)playback.arm(nowMs(),gAudio.done);
    memset(speaker.mic_ring,0,NATIVE_IOA2_RING_FRAMES*sizeof(int16_t));
    native_mic_capture[1]=status;
    native_mic_capture[0]=mic.blocked?-17:finalStage;
    native_mic_stats[0]=native_mic_capture[0];
    IOLog("soc-mic: stage=%d status=%d reads=%d\n",native_mic_capture[0],status,native_mic_capture[3]);
}
int micStart() {
    mic.attempted=mic.epoch=micEpoch();
    mic.anchor=__atomic_load_n(&speaker.mic_anchor_host,__ATOMIC_ACQUIRE);
    native_mic_stats[0]=1;
    native_mic_capture[0]=1;
    if(!micCodec())return -1;
    if(!micActive())return 8;
    uint8_t packet[socmic::openBytes];
    mic.opened=true; // Cover a command accepted by the DSP whose reply was lost.
    if(!micReply(socmic::openPacket(packet,sizeof packet,++gAudio.token),packet,AR_OP_GRAPH_OPEN))return -2;
    const auto address=gAudio.dspAddr+socmic::offset;
    if(!micReply(socplay::mapPacket(packet,sizeof packet,++gAudio.token,address,socmic::mapBytes),
                 packet,AR_OP_MEM_MAP,AR_APM_IID,AR_OP_MEM_MAP_DONE)){mic.blocked=true;return -3;}
    const bool sources[]={true,false};
    for(bool source : sources){
        if(!micReply(socmic::config(packet,sizeof packet,++gAudio.token,source),packet,AR_OP_SET_CFG))
            return source?-4:-5;
    }
    if(!micActive())return 8;
    if(!micControl(AR_OP_GRAPH_PREPARE))return -6;
    if(!micActive())return 8;
    mic.started=true;
    if(!micControl(AR_OP_GRAPH_START))return -7;
    mic.progress=nowMs();
    native_mic_stats[0]=7;
    native_mic_capture[0]=7;
    return 0;
}
void micPump() {
    if(mic.dmaError){native_mic_capture[1]=mic.dmaError;micStop(-9);return;}
    while(micActive() && mic.queue.space()){
        uint8_t packet[64];
        auto token=mic.queue.nextToken;
        if(!send(packet,socmic::readPacket(packet,sizeof packet,token,mic.queue.address(gAudio.dspAddr,token),mic.map))){
            native_mic_capture[1]=-66; micStop(-8); return;
        }
        ++mic.queue.nextToken;
        native_mic_capture[2]=int32_t(uint32_t(native_mic_capture[2])+1);
    }
    if(nowMs()-mic.progress>=500){native_mic_capture[1]=-60;micStop(-10);}
}

void micCompletion(const ArAnswer &a) {
    if(mic.started && micActive()){
        const int done=mic.queue.receive(a,gAudio.dspAddr,mic.map);
        if(done<0){mic.dmaError=a.status?int32_t(a.status):-22;return;}
        while(micActive()){
            const auto frames=mic.queue.frames[mic.queue.oldest%socmic::slots];
            if(!frames)break;
            const auto displacement=mic.queue.address(gAudio.dspAddr,mic.queue.oldest)-gAudio.dspAddr;
            const auto *input=reinterpret_cast<const volatile int16_t *>(gAudio.bufferVa+displacement);
            const auto now=mach_absolute_time();
            __asm__ volatile("dmb oshld" ::: "memory");
            mic.queue.publish(input,speaker.mic_ring,frames,
                native_ioa2_ticks_to_frames(now>=mic.anchor?now-mic.anchor:0,&pcm.timebase),native_mic_capture);
            if(micActive())native_ioa2_on_input_dma(mic.queue.position,now);
            mic.progress=nowMs();
        }
    }
}
