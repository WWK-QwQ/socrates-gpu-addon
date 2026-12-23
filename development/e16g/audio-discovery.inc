// IOAudio2 discovery by audiomxd. No property values or process data persisted.
extern "C" {
volatile unsigned soc_discovery[3][4];
void proc_selfname(char *, int);
}
static void soc_note_audio(IORegistryEntry *entry, unsigned what) {
    if (!entry->metaCast("IOAudio2Device")) return;
    char proc[17]={};
    proc_selfname(proc,sizeof(proc));
    if (strcmp(proc,"audiomxd")) return;
    OSObject *value=entry->copyProperty("device UID");
    OSString *uid=OSDynamicCast(OSString,value);
    const char *names[]={"Speaker","Receiver","HPMic","Actuator"};
    for (unsigned i=0;uid && i<4;i++)
        if(uid->isEqualTo(names[i])) __atomic_fetch_add(&soc_discovery[what][i],1u,__ATOMIC_RELAXED);
    if(value)value->release();
}
