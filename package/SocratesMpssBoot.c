/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "SocratesMpssBoot.h"

static const uint32_t pas_ids[] = {SocratesMpssPasDtb, SocratesMpssPasModem};

static int fail(SocratesMpssBoot *boot, int error)
{
    boot->failed_at = boot->phase;
    boot->phase = SocratesMpssFailed;
    boot->error = error;
    /* The modem depends on the DTB. Do not tear its DTB down if shutdown of
     * the modem fails. The backend retains DSM, votes and mappings then. */
    for (int i = 1; i >= 0; --i) {
        if (!boot->initialized[i]) continue;
        if (boot->initialized[i] == SocratesMpssPasPending) {
            boot->cleanup_error = error;
            break;
        }
        boot->cleanup_error = boot->ops->shutdown_image(boot->context, pas_ids[i]);
        if (boot->cleanup_error) break;
        boot->initialized[i] = 0;
    }
    boot->ops->finish(boot->context, !boot->cleanup_error);
    return error;
}

static volatile uint32_t *smp2p_item(const SocratesMpssBoot *boot, uint16_t id)
{
    uint32_t at, size;
    if (qcom_smem_find(&boot->smem, &boot->partition, id, &at, &size) ||
        (at & 3) || size < QCOM_SMP2P_ITEM_BYTES ||
        at > boot->smem.size || size > boot->smem.size - at)
        return 0;
    return (volatile uint32_t *)(boot->smem.base + at);
}

static void sample_slave(SocratesMpssBoot *boot)
{
    boot->smp2p.in = smp2p_item(boot, SocratesMpssSmp2pIn);
    uint32_t changed;
    int kick = qcom_smp2p_service(&boot->smp2p, "slave-kernel", &boot->slave, &changed);
    kick |= qcom_smp2p_service(&boot->smp2p, "ipa", &boot->ipa_in, &changed);
    if ((changed & boot->ipa_in & SocratesMpssIpaClockQuery) && boot->ops->ipa_clock_enabled) {
        const uint32_t mask = SocratesMpssIpaClockValid | SocratesMpssIpaClockEnabled;
        const uint32_t reply = SocratesMpssIpaClockValid |
            (boot->ops->ipa_clock_enabled(boot->context) ? SocratesMpssIpaClockEnabled : 0);
        kick |= qcom_smp2p_update(&boot->smp2p, boot->ipa_entry, mask, reply);
    }
    if (kick) boot->ops->kick_smp2p(boot->context);
}

int socrates_mpss_boot_start(SocratesMpssBoot *boot, const SocratesMpssBootOps *ops,
                              void *context, const QcomSmem *smem, const QcomMdtImage images[2])
{
    if (!boot || !ops || !images || !smem || !ops->prepare || !ops->allocate ||
        !ops->kick_smp2p || !ops->kick_glink || !ops->power_on || !ops->start_image ||
        !ops->shutdown_image || !ops->finish)
        return -22;
    if (boot->phase != SocratesMpssIdle) return -16;

    for (unsigned i = 0; i < 2; ++i) {
        const int error = socrates_mpss_check_layout(&images[i], &socrates_mpss_firmware[i]);
        if (error) return error;
    }
    int error = qcom_smem_partition(smem, QCOM_SMEM_HOST_APPS, SocratesMpssPid, &boot->partition);
    if (error) return error;
    boot->smem = *smem;
    QcomSmp2p inbound = {0};
    inbound.in = smp2p_item(boot, SocratesMpssSmp2pIn);
    if (!qcom_smp2p_check_in(inbound.in, QCOM_SMEM_HOST_APPS, SocratesMpssPid)) {
        const int index = qcom_smp2p_find_in(&inbound, "slave-kernel");
        if (index >= 0 && (qcom_smp2p_in_value(&inbound, index) & SocratesMpssReady))
            return -16;
    }

    boot->ops = ops;
    boot->context = context;
    boot->phase = SocratesMpssPreparing;
    if ((error = ops->prepare(context))) return fail(boot, error);
    boot->phase = SocratesMpssSmp2p;
    error = ops->allocate(context, &boot->partition, SocratesMpssSmp2pOut, QCOM_SMP2P_ITEM_BYTES);
    if (error) return fail(boot, error);
    volatile uint32_t *out = smp2p_item(boot, SocratesMpssSmp2pOut);
    if (!out) return fail(boot, QcomSmemCorrupt);
    qcom_smp2p_init_out(&boot->smp2p, out, QCOM_SMEM_HOST_APPS, SocratesMpssPid);
    qcom_smp2p_add_entry(&boot->smp2p, "master-kernel");
    boot->ipa_entry = qcom_smp2p_add_entry(&boot->smp2p, "ipa");
    if (boot->ipa_entry < 0) return fail(boot, -5);
    ops->kick_smp2p(context);

    boot->phase = SocratesMpssPower;
    if ((error = ops->power_on(context))) return fail(boot, error);
    for (unsigned i = 0; i < 2; ++i) {
        boot->phase = i ? SocratesMpssModemImage : SocratesMpssDtb;
        error = ops->start_image(context, &socrates_mpss_firmware[i], &images[i], pas_ids[i], &boot->initialized[i]);
        if (error) return fail(boot, error);
    }
    boot->phase = SocratesMpssWaitReady;
    boot->wait_started = 0;
    return 0;
}

/* Item 421 is modem-owned. Capture only the first printable line, before
 * shutdown can discard it. SMEM device accesses must be aligned words. */
static int capture_fatal(SocratesMpssBoot *boot)
{
    QcomSmemPartition global;
    const QcomSmem *mem = &boot->smem;
    uint32_t at = 0, bytes = 0;
    int rc = qcom_smem_partition(mem, QCOM_SMEM_HOST_GLOBAL, QCOM_SMEM_HOST_GLOBAL, &global);
    if (!rc) rc = qcom_smem_find(mem, &global, 421, &at, &bytes);
    if (rc) return rc;
    if ((at & 3) || !bytes || at > mem->size || bytes > mem->size - at ||
        ((uint64_t)bytes + 3u) / 4u * 4u > mem->size - at) return QcomSmemCorrupt;
    unsigned n = 0, digits = 0;
    uint32_t word = 0;
    while (n < bytes && n + 1 < sizeof boot->fatal_text) {
        if (!(n & 3)) word = qcom_smem_read32(mem, at + n);
        const unsigned ch = (word >> (8 * (n & 3))) & 255;
        if (ch < 32 || ch >= 127) break;
        boot->fatal_text[n++] = (char)ch;
        digits = ch >= '0' && ch <= '9' ? digits + 1 : 0;
        if (digits == 7) {
            for (unsigned i = n - 7; i < n; ++i) boot->fatal_text[i] = '*';
        } else if (digits > 7) boot->fatal_text[n - 1] = '*';
    }
    boot->fatal_text[n] = 0;
    return (int)n;
}

int socrates_mpss_boot_poll(SocratesMpssBoot *boot, uint64_t now_ms)
{
    if (!boot || boot->phase < SocratesMpssWaitReady) return -22;
    if (boot->phase == SocratesMpssFailed) return boot->error;
    if (!boot->wait_started) {
        boot->wait_started_ms = now_ms;
        boot->wait_started = 1;
    }
    sample_slave(boot);
    if (boot->slave & SocratesMpssFatal) {
        boot->fatal_status = capture_fatal(boot);
        return fail(boot, -5);
    }
    if (boot->phase == SocratesMpssWaitReady) {
        if (!(boot->slave & SocratesMpssReady)) {
            if (now_ms - boot->wait_started_ms >= 5000) return fail(boot, -60);
            return 0;
        }
        boot->phase = SocratesMpssGlink;
        int error = boot->ops->allocate(boot->context, &boot->partition, SocratesMpssGlinkDescriptor, 32);
        if (!error)
            error = boot->ops->allocate(boot->context, &boot->partition, SocratesMpssGlinkTx, SocratesMpssFifoBytes);
        if (!error)
            error = socrates_mpss_link_start(&boot->link, &boot->smem, boot->ops->kick_glink, boot->context);
        if (!error && boot->ops->configure_link)
            error = boot->ops->configure_link(boot->context, &boot->link);
        if (error) return fail(boot, error);
        boot->wait_started_ms = now_ms;
    }
    const int error = socrates_mpss_link_poll(&boot->link);
    if (error) return fail(boot, error);
    if (boot->link.qrtr.hello_received) {
        boot->phase = SocratesMpssOnline;
    } else if (boot->phase == SocratesMpssOnline) {
        boot->phase = SocratesMpssGlink;
        boot->wait_started_ms = now_ms;
    }
    if (boot->phase == SocratesMpssGlink && now_ms - boot->wait_started_ms >= 30000)
        return fail(boot, -60);
    return 0;
}
