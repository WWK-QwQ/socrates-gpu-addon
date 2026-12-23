// Count only system ringtone and audio resources. No file names or contents logged.
volatile unsigned soc_audio_files[8][3];
static unsigned soc_file_kind(const char *path) {
    const char *p = path;
    if (!strncmp(p,"/System/",8)) p+=7;
    if (!strncmp(p,"/Library/Ringtones/",19)) {
        const char *leaf=p+19;
        size_t n=strlen(leaf);
        return n>4 && !strchr(leaf,'/') && !strcmp(leaf+n-4,".m4r") ? 1 : 0;
    }
    if (strncmp(p,"/Library/Audio/",15)) return 0;
    p+=15;
    if (!strcmp(p,"Plug-Ins/HAL/VirtualAudio.plugin/VirtualAudio")) return 2;
    if (!strcmp(p,"Tunings/AID8017/VAD/graph_configurations.plist")) return 3;
    if (!strncmp(p,"Tunings/AID8017/HAL/speaker_hal.",sizeof("Tunings/AID8017/HAL/speaker_hal.")-1)) return 4;
    if (!strncmp(p,"Tunings/AID8017/VAD/speaker_ringtone.",sizeof("Tunings/AID8017/VAD/speaker_ringtone.")-1)) return 5;
    if (!strncmp(p,"Tunings/AID8017/VAD/speaker_general.",sizeof("Tunings/AID8017/VAD/speaker_general.")-1)) return 6;
    if (!strncmp(p,"Tunings/AID8017/VAD/speaker_local_systemsound.",sizeof("Tunings/AID8017/VAD/speaker_local_systemsound.")-1)) return 7;
    if (!strncmp(p,"Tunings/AID8017/VAD/actuator_general.",sizeof("Tunings/AID8017/VAD/actuator_general.")-1)) return 8;
    return 0;
}
static void soc_file_result(unsigned kind,int result) {
    if (!kind || kind>8) return;
    volatile unsigned *v=soc_audio_files[kind-1];
    if (result) __atomic_store_n(v+2,(unsigned)result,__ATOMIC_RELAXED);
    __atomic_fetch_add(v+(result!=0),1u,__ATOMIC_RELAXED);
}
#ifndef SOC_FILE_TEST
static __attribute__((noinline)) unsigned soc_file_probe(vfs_context_t ctx,struct nameidata *ndp) {
    if (!UIO_SEG_IS_USER_SPACE(ndp->ni_segflg)) return 0;
    const char *p=vfs_context_proc(ctx)->p_name;
    if (strcmp(p,"audiomxd") && strcmp(p,"mediaserverd") && strcmp(p,"mediaplaybackd") &&
        strcmp(p,"Preferences") && strcmp(p,"SpringBoard") && strcmp(p,"AudioConverterService") &&
        strcmp(p,"coreaudiod") && strcmp(p,"ToneLibraryService") && strcmp(p,"systemsoundserverd")) return 0;
    char path[144];
    vm_size_t n=0;
    if (copyinstr(ndp->ni_dirp,path,sizeof(path),&n)) return 0;
    return soc_file_kind(path);
}
#endif
