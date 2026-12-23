// E16F: provision the VirtualAudio preference before cfprefsd starts.
// Only create an absent file. Never rewrite an existing preferences domain.
volatile int soc_va_profile = -1;
static void
soc_va_provision(proc_t p, user_addr_t scratch)
{
    static const char path[] = "/private/var/mobile/Library/Preferences/com.apple.audio.virtualaudio.plist";
    static const char data[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!-- socrates E16F -->\n<plist version=\"1.0\"><dict>"
        "<key>ProductIDOverride</key><integer>8010</integer></dict></plist>\n";
    char tag[16] = {0};
    int mode = 0;
    if (!PE_parse_boot_argn("build-tag", tag, sizeof(tag)) || (strcmp(tag,"E16F") && strcmp(tag,"E16G")) ||
        !PE_parse_boot_argn("audio", &mode, sizeof(mode)) || mode != 1) return;

    vfs_context_t ctx = vfs_context_current();
    vnode_t vp = NULLVP;
    int err = vnode_open(path, FREAD | O_NOFOLLOW | O_NONBLOCK, 0, 0, &vp, ctx);
    if (!err) {
        int match = vnode_isreg(vp) && native_gpu_addon_equal(vp,
            (const uint8_t *)data, sizeof(data)-1, 0644, ctx);
        vnode_close(vp, FREAD, ctx);
        soc_va_profile = match ? 2 : -EEXIST;
        // Only remove our unmodified test file on explicit cleanup boot.
        int off = 0;
        if (match && PE_parse_boot_argn("va-off", &off, sizeof(off)) && off == 1) {
            struct unlink_args u = {.path = scratch + 0xc00};
            int32_t rc = 0;
            err = copyout(path, u.path, sizeof(path));
            if (!err) err = unlink(p, &u, &rc);
            soc_va_profile = err ? -err : 3;
        }
        return;
    }
    int off = 0;
    if (PE_parse_boot_argn("va-off", &off, sizeof(off)) && off == 1) {soc_va_profile=0; return;}
    if (err != ENOENT) {soc_va_profile = -err; return;}
    vp = NULLVP;
    err = vnode_open(path, O_CREAT | O_EXCL | FWRITE | O_NOFOLLOW, 0644, 0, &vp, ctx);
    if (err) {soc_va_profile = -err; return;}
    int resid = 0;
    err = vn_rdwr(UIO_WRITE, vp, (caddr_t)(uintptr_t)data, sizeof(data)-1, 0,
        UIO_SYSSPACE, IO_UNIT | IO_SYNC, vfs_context_ucred(ctx), &resid, p);
    if (!err && resid) err = EIO;
    if (!err) {
        struct vnode_attr va;
        VATTR_INIT(&va);
        VATTR_SET(&va, va_mode, 0644);
        VATTR_SET(&va, va_uid, 501);
        VATTR_SET(&va, va_gid, 501);
        err = vnode_setattr(vp, &va, ctx);
    }
    int closed = vnode_close(vp,FWRITE,ctx);
    if (!err) err = closed;
    if (err) {
        struct unlink_args u = {.path = scratch + 0xc00};
        int32_t rc = 0;
        if (!copyout(path,u.path,sizeof(path))) (void)unlink(p,&u,&rc);
    }
    soc_va_profile = err ? -err : 1;
}
