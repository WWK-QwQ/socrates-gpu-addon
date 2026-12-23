import os, shlex, json, subprocess, shutil
from pathlib import Path
ROOT=Path(os.environ['TREE'])
out=Path.cwd()
dev=Path(os.environ['DEVELOPER_DIR'])
d=ROOT/'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
kits=ROOT/'kits/sheng'
store=ROOT/'build/sheng-source-storage'
def run(cmd,**kw):subprocess.run(cmd,check=True,**kw)
src=(ROOT/'scripts/build-gop-legacy-display-27.py').read_text()
exec(src[src.index('r = json.loads((ROOT / '):src.index('def compile_c(')])
# The 568-byte joint GRAPH_OPEN is the only packet above 560.
# Extend only the private transmit slot. Keep the public API, receive
# buffers, GLINK limits and other clients unchanged.
adsp=(kits/'AdspProbe.cpp').read_text()
assert adsp.count("SHENG_ADSP_MAX_MESSAGE")==2
adsp=adsp.replace('data[SHENG_ADSP_MAX_MESSAGE]', 'data[568u]').replace('if (length > SHENG_ADSP_MAX_MESSAGE) return -1;', 'if (length > sizeof(Message::data) || (length > SHENG_ADSP_MAX_MESSAGE && strcmp(c->name, "adsp_apps"))) return -1;')
(out/'AdspProbe.cpp').write_text(adsp)
compile_cpp(out/'AdspProbe.cpp',out/'AdspProbe.o',('-iquote',str(kits)))
# Compile the portable SoundWire codec implementation with the kernel flags.
exec(src[src.index('def compile_c('):src.index('def compile_cpp_asm(')])
compile_c(out/'SocratesCodec.c',out/'SocratesCodec.o')
compile_cpp(out/'AudioProbe.cpp'  ,out/'AudioProbe.o',('-iquote',str(kits),'-DSHENG_NATIVE_IOA2_AUDIO=1','-I',str(ROOT/'drivers/NativeIOA2Audio/include')))
cmd=json.loads((store/'BootLog.command.json').read_text())
cmd[cmd.index(str(kits/'BootLog.c'))]=str(out/'BootLog.c')
for opt,name in [('-o','BootLog.o'),('-MF','BootLog.d')]:
    cmd[cmd.index(opt)+1]=str(out/name)
run(cmd+['-iquote',str(kits)],cwd=d/'osfmk/DEVELOPMENT')
# Count attempts and successful opens independently of IOAudio2 start and DMA.
recipe=json.loads((d/'iokit/DEVELOPMENT/IOUserClient.cpo.json').read_text().strip().rstrip(','))
source=Path(recipe['file'])
s=source.read_text()
a=s.index('is_io_service_open_extended(\n')
b=s.index('/* Routine io_service_close */',a)
t=s[a:b]
def once(t,k,v):
    assert t.count(k)==1,k
    return t.replace(k,v)
k='CHECK( IOService, _service, service );'
t=once(t,k,k+'''
    extern volatile unsigned soc_ioa2_open[6];
    const bool isAudio = service->metaCast("IOAudio2Device") != nullptr;
    if (isAudio) __atomic_fetch_add(&soc_ioa2_open[0], 1u, __ATOMIC_RELAXED);''')
t=once(t,'*result = res;', '''*result = res;
    if (isAudio && !err && !res && client) {
        __atomic_fetch_add(&soc_ioa2_open[1], 1u, __ATOMIC_RELAXED);
        OSObject *value = service->copyProperty("device UID");
        OSString *uid = OSDynamicCast(OSString, value);
        const char *names[] = {"Speaker","Receiver","HPMic","Actuator"};
        for (unsigned i=0; uid && i<4; ++i)
            if(uid->isEqualTo(names[i])) __atomic_fetch_add(&soc_ioa2_open[2+i], 1u, __ATOMIC_RELAXED);
        if(value) value->release();
    }''')
s=s[:a]+t+s[b:]
s='extern "C" {volatile unsigned soc_ioa2_open[6];}\n'+s
anchor='static OSObject *\nIOCopyPropertyCompatible('
s=once(s,anchor,(out/'audio-discovery.inc').read_text()+'\n'+anchor)
anchor='obj = regEntry->copyProperty(name);'
s=once(s,anchor,anchor+'\n    if (obj && !strcmp(name,"device UID")) soc_note_audio(regEntry,0);')
a=s.index('is_io_registry_entry_get_properties_bin_buf(\n')
b=s.index('/* Routine io_registry_entry_get_properties_bin */',a)
s=s[:a]+once(s[a:b],'return err;', 'soc_note_audio(entry,err?2u:1u);\n    return err;')+s[b:]
files=(d/'link.filelist').read_text()
def compile_one(recipe,s,obj):
    global files
    original=Path(recipe['file'])
    outsrc=out/original.name
    outsrc.write_text(s)
    it=iter(recipe['arguments'])
    cmd=[]
    for arg in it:
        if arg==recipe['file']:cmd.append(str(outsrc))
        elif arg in ('-MF','-MT','-MJ','-o'):
            next(it)
            if arg=='-o':cmd.extend([arg,str(out/obj)])
        elif arg not in ('-MD','-MP'):cmd.append(arg)
    run(cmd+['-iquote',str(original.parent)],cwd=recipe['directory'])
    files=once(files,str(Path(recipe['directory'])/obj),str(out/obj))
compile_one(recipe,s,'IOUserClient.cpo')
vfs=json.loads((d/'bsd/DEVELOPMENT/vfs_syscalls.o.json').read_text().strip().rstrip(','))
s=Path(vfs['file']).read_text()
anchor='static int\nopen1at(vfs_context_t ctx, struct nameidata *ndp, int uflags,'
# Insert after the forward declaration, immediately before the definition.
i=s.rindex(anchor)
s=s[:i]+'#include "file-events.h"\n'+s[i:]
key='return open1(ctx, ndp, uflags, vap, fp_init, initarg, retval, authfd);'
s=once(s,key,'const unsigned kind=soc_file_probe(ctx,ndp);\n    const int result=open1(ctx, ndp, uflags, vap, fp_init, initarg, retval, authfd);\n    soc_file_result(kind,result);\n    return result;')
compile_one(vfs,s,'vfs_syscalls.o')
kern=json.loads((d/'bsd/DEVELOPMENT/kern_exec.o.json').read_text().strip().rstrip(','))
s=Path(kern['file']).read_text()
anchor='static void\nnative_gestalt_cache_drop('
s=once(s,anchor,'#include "audio-prefs.inc"\n'+anchor)
anchor='native_gestalt_cache_drop(p, scratch);'
s=once(s,anchor,anchor+'\n\tsoc_va_provision(p, scratch);')
compile_one(kern,s,'kern_exec.o')
(out/'link.filelist').write_text(files)
args=shlex.split(next(d.glob('*.link/*linkarguments')).read_text())
archives=next(d.glob('*.link/*linkarchives')).read_text()
for old,obj in [(store/'libShengSourceStorage.a','BootLog.o'),(ROOT/'build/native-legacy-display/libNativeLegacyDisplay.late.a','AudioProbe.o')]:
    dest=out/old.name
    shutil.copyfile(old,dest)
    run(['xcrun','ar','rs',dest,out/obj])
    assert subprocess.check_output(['xcrun','ar','t',dest],text=True).splitlines().count(obj)==1
    if obj=='AudioProbe.o':
        run(['xcrun','ar','rs',dest,out/'AdspProbe.o',out/'SocratesCodec.o'])
        assert subprocess.check_output(['xcrun','ar','t',dest],text=True).splitlines().count('AdspProbe.o')==1
    archives=once(archives,str(old),str(dest))
archives=shlex.split(archives)
args=args[:args.index('-lcc_kext')]
cmd=[str(dev/'Toolchains/XcodeDefault.xctoolchain/usr/bin/clang'),'-isysroot',str(dev/'Platforms/iPhoneOS.platform/Developer/SDKs/iPhoneOS.sdk'),*args,'-Wl,-add_split_seg_info','-Wl,-kernel','-Wl,-alias_list,all-alias.exp','-Wl,-sectcreate,__LINKINFO,__symbolsets,symbolsets.plist','-Wl,-segprot,__LINKINFO,r--,r--','-filelist',str(out/'link.filelist'),'lastkerneldataconst.o','lastkernelconstructor.o','nonlto.o','version.o','-o',str(out/'native.noctf'),'-lcc_kext',*archives]
run(cmd,cwd=d)
