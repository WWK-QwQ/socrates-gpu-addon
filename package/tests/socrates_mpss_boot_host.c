/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../SocratesMpssBoot.h"

static _Alignas(8) uint8_t memory[0x16000];
static const QcomSmem smem = {memory, sizeof memory};
static SocratesMpssBoot boot;
static QcomMdtImage images[2];

typedef struct {
    unsigned prepared, powered, kicks, started, stopped, finished, configured;
    int fail_start, fail_stop, quiesced, ipa_clock;
} Fake;

static int prepare(void *context) { ++((Fake *)context)->prepared; return 0; }
static int power(void *context) { ++((Fake *)context)->powered; return 0; }
static void kick(void *context) { ++((Fake *)context)->kicks; }
static int allocate(void *context, const QcomSmemPartition *part, uint16_t id, uint32_t size)
{
    (void)context;
    const int result = qcom_smem_alloc(&smem, part, id, size);
    return result == QcomSmemExists ? 0 : result;
}
static int image(void *context, const SocratesMpssFirmware *region, const QcomMdtImage *mdt,
                 uint32_t pas, int *initialized)
{
    Fake *fake = context;
    const unsigned index = fake->started++;
    assert(index < 2 && mdt == &images[index]);
    assert(region->base == (index ? 0x8a800000 : 0x9b000000));
    assert(pas == (index ? SocratesMpssPasModem : SocratesMpssPasDtb));
    if (fake->fail_start == 2 + (int)index) {
        *initialized = SocratesMpssPasPending;
        return -60;
    }
    *initialized = 1;
    return index && fake->fail_start ? -5 : 0;
}
static int shutdown(void *context, uint32_t pas)
{
    Fake *fake = context;
    assert(pas == (fake->stopped++ ? SocratesMpssPasDtb : SocratesMpssPasModem));
    return fake->fail_stop ? -16 : 0;
}
static void finish(void *context, int quiesced)
{
    Fake *fake = context;
    ++fake->finished;
    fake->quiesced = quiesced;
}

static int configure(void *context, SocratesMpssLink *link)
{
    Fake *fake = context;
    assert(link->channel && !link->qrtr.hello_received);
    ++fake->configured;
    return 0;
}

static int ipa_clock_enabled(void *context) {return ((Fake *)context)->ipa_clock;}

static const SocratesMpssBootOps ops = {prepare, allocate, kick, kick, power, image, shutdown, finish,
                                      configure, ipa_clock_enabled};

static QcomSmp2p fresh(void)
{
    memset(&boot, 0, sizeof boot);
    memset(memory, 0, sizeof memory);
    const uint32_t toc = smem.size - 0x1000;
    const uint32_t base = 0x1000, size = 0x10000, hosts = SocratesMpssPid << 16;
    qcom_smem_write32(&smem, toc, 0x434f5424);
    qcom_smem_write32(&smem, toc + 4, 1);
    qcom_smem_write32(&smem, toc + 8, 1);
    qcom_smem_write32(&smem, toc + 32, base);
    qcom_smem_write32(&smem, toc + 36, size);
    qcom_smem_write32(&smem, toc + 44, hosts);
    qcom_smem_write32(&smem, base, 0x54525024);
    qcom_smem_write32(&smem, base + 4, hosts);
    qcom_smem_write32(&smem, base + 8, size);
    qcom_smem_write32(&smem, base + 12, 32);
    qcom_smem_write32(&smem, base + 16, size);
    QcomSmemPartition partition;
    assert(qcom_smem_partition(&smem, 0, SocratesMpssPid, &partition) == 0);
    assert(allocate(NULL, &partition, SocratesMpssSmp2pIn, QCOM_SMP2P_ITEM_BYTES) == 0);
    uint32_t at, bytes;
    assert(qcom_smem_find(&smem, &partition, SocratesMpssSmp2pIn, &at, &bytes) == 0);
    QcomSmp2p peer;
    qcom_smp2p_init_out(&peer, (volatile uint32_t *)(memory + at), 1, 0);
    assert(qcom_smp2p_add_entry(&peer, "slave-kernel") == 0);
    assert(qcom_smp2p_add_entry(&peer, "ipa") == 1);
    return peer;
}

int main(void)
{
    QcomSmp2p peer = fresh();
    Fake fake = {0};
    assert(socrates_mpss_boot_start(&boot, &ops, &fake, &smem, images) != 0 && !fake.prepared);
    for (unsigned i = 0; i < 2; ++i) {
        images[i].count = 1;
        images[i].segment[0].load = 1;
        images[i].segment[0].address = socrates_mpss_firmware[i].base;
        images[i].segment[0].memory_size = 4096;
    }
    qcom_smp2p_update(&peer, 0, SocratesMpssReady, SocratesMpssReady);
    assert(socrates_mpss_boot_start(&boot, &ops, &fake, &smem, images) == -16 && !fake.prepared);
    qcom_smp2p_update(&peer, 0, SocratesMpssReady, 0);
    assert(socrates_mpss_boot_start(&boot, &ops, &fake, &smem, images) == 0);
    assert(boot.phase == SocratesMpssWaitReady && fake.started == 2 && fake.powered == 1);
    assert(socrates_mpss_boot_poll(&boot, 9000) == 0);
    qcom_smp2p_update(&peer, 0, SocratesMpssReady, SocratesMpssReady);
    assert(socrates_mpss_boot_poll(&boot, 9001) == 0 && boot.phase == SocratesMpssGlink);
    assert(boot.link.channel && fake.kicks == 2 && fake.configured == 1);
    assert(socrates_mpss_boot_poll(&boot, 39001) == -60);
    assert(fake.stopped == 2 && fake.finished == 1 && fake.quiesced);
    assert(socrates_mpss_boot_poll(&boot, 40000) == -60 && fake.finished == 1);

    fresh();
    fake = (Fake){0};
    assert(socrates_mpss_boot_start(&boot, &ops, &fake, &smem, images) == 0);
    assert(socrates_mpss_boot_poll(&boot, 0) == 0);
    assert(socrates_mpss_boot_poll(&boot, 4999) == 0);
    assert(socrates_mpss_boot_poll(&boot, 5000) == -60);
    assert(boot.failed_at == SocratesMpssWaitReady && fake.stopped == 2 && fake.quiesced);

    peer = fresh();
    fake = (Fake){0};
    assert(socrates_mpss_boot_start(&boot, &ops, &fake, &smem, images) == 0);
    qcom_smp2p_update(&peer, 0, SocratesMpssFatal | SocratesMpssReady, SocratesMpssFatal | SocratesMpssReady);
    assert(socrates_mpss_boot_poll(&boot, 1) == -5);
    assert(boot.failed_at == SocratesMpssWaitReady && !boot.link.channel && fake.quiesced && !fake.configured);

    assert(boot.fatal_status == QcomSmemNoPartition && !boot.fatal_text[0]);
    peer = fresh();
    fake = (Fake){0};
    assert(socrates_mpss_boot_start(&boot, &ops, &fake, &smem, images) == 0);
    const uint32_t toc = smem.size - 0x1000, global = 0x11000;
    qcom_smem_write32(&smem, toc + 8, 2);
    qcom_smem_write32(&smem, toc + 80, global);
    qcom_smem_write32(&smem, toc + 84, 0x4000);
    qcom_smem_write32(&smem, toc + 92, 0xfffefffe);
    qcom_smem_write32(&smem, global, 0x54525024);
    qcom_smem_write32(&smem, global + 4, 0xfffefffe);
    qcom_smem_write32(&smem, global + 8, 0x4000);
    qcom_smem_write32(&smem, global + 12, 32);
    qcom_smem_write32(&smem, global + 16, 0x4000);
    QcomSmemPartition part;
    uint32_t addr, size;
    assert(!qcom_smem_partition(&smem, 0xfffe, 0xfffe, &part));
    assert(!qcom_smem_alloc(&smem, &part, 421, 256));
    assert(!qcom_smem_find(&smem, &part, 421, &addr, &size) && size == 256);
    strcpy((char *)memory + addr, "rmtfs.c:23 err 123456789\nsecond line");
    qcom_smp2p_update(&peer, 0, 0x107, 0x107);
    assert(socrates_mpss_boot_poll(&boot, 2) == -5);
    memset(memory + addr, 0, size);
    assert(!strcmp(boot.fatal_text, "rmtfs.c:23 err *********"));
    assert(boot.fatal_status == (int)strlen(boot.fatal_text) && fake.quiesced && fake.stopped == 2);
    puts("PASS MPSS fatal SMEM 421 snapshot, privacy filtering and missing partition");

    for (int index = 0; index < 2; ++index) {
        fresh();
        fake = (Fake){.fail_start = 2 + index};
        assert(socrates_mpss_boot_start(&boot, &ops, &fake, &smem, images) == -60);
        assert(boot.phase == SocratesMpssFailed && boot.cleanup_error == -60);
        assert(fake.stopped == 0 && fake.finished == 1 && !fake.quiesced);
        assert(boot.initialized[index] == SocratesMpssPasPending);
        if (index) assert(boot.initialized[0] == 1);
    }
    fresh();
    fake = (Fake){.fail_start = 1, .fail_stop = 1};
    assert(socrates_mpss_boot_start(&boot, &ops, &fake, &smem, images) == -5);
    assert(boot.phase == SocratesMpssFailed && boot.failed_at == SocratesMpssModemImage);
    assert(fake.stopped == 1 && fake.finished == 1 && !fake.quiesced && boot.cleanup_error == -16);
    peer = fresh();
    fake = (Fake){.ipa_clock = 1};
    assert(socrates_mpss_boot_start(&boot, &ops, &fake, &smem, images) == 0);
    qcom_smp2p_update(&peer, 1, SocratesMpssIpaSetupReady, SocratesMpssIpaSetupReady);
    assert(socrates_mpss_boot_poll(&boot, 1) == 0 && boot.ipa_in == SocratesMpssIpaSetupReady);
    assert(qcom_smp2p_out_value(&boot.smp2p, boot.ipa_entry) == 0 && fake.kicks == 1);
    qcom_smp2p_update(&peer, 1, SocratesMpssIpaClockQuery, SocratesMpssIpaClockQuery);
    assert(socrates_mpss_boot_poll(&boot, 2) == 0);
    assert(qcom_smp2p_out_value(&boot.smp2p, boot.ipa_entry) ==
           (SocratesMpssIpaClockValid | SocratesMpssIpaClockEnabled));
    assert(fake.kicks == 2);
    assert(socrates_mpss_boot_poll(&boot, 3) == 0 && fake.kicks == 2);

    peer = fresh();
    fake = (Fake){0};
    assert(socrates_mpss_boot_start(&boot, &ops, &fake, &smem, images) == 0);
    qcom_smp2p_update(&peer, 1, SocratesMpssIpaClockQuery, SocratesMpssIpaClockQuery);
    assert(socrates_mpss_boot_poll(&boot, 1) == 0);
    assert(qcom_smp2p_out_value(&boot.smp2p, boot.ipa_entry) == SocratesMpssIpaClockValid);
    assert(fake.kicks == 2);
    puts("PASS Socrates MPSS boot placement, PAS order, ready-to-GLINK, IPA clock query, timeout and cleanup");
    return 0;
}
