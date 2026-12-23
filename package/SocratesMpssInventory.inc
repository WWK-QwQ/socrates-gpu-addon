// SPDX-License-Identifier: BSD-2-Clause-Patent
// Run on the ADSP owner thread, which also owns the firmware reader's FAT cache.
extern "C" {
volatile int32_t socrates_mpss_inventory[10];
}

static void socratesMpssInventory()
{
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("mpss-ro", &enabled, sizeof(enabled)) || enabled != 1) return;
    // One owner and one scratch buffer, off the kernel thread stack.
    static Image image;
    QcomSmemPartition partition{};
    const int smemStatus = qcom_smem_partition(&gSmem, QCOM_SMEM_HOST_APPS, SocratesMpssPid, &partition);
    socrates_mpss_inventory[7] = smemStatus;
    socrates_mpss_inventory[9] = -1;
    if (!smemStatus) {
        static const uint16_t ids[] = {SocratesMpssSmp2pIn, SocratesMpssSmp2pOut, SocratesMpssGlinkDescriptor,
                                       SocratesMpssGlinkTx, SocratesMpssGlinkRx};
        for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
            uint32_t at = 0, bytes = 0;
            if (qcom_smem_find(&gSmem, &partition, ids[i], &at, &bytes)) continue;
            socrates_mpss_inventory[8] |= 1 << i;
            if (i != 0 || (at & 3) || bytes < QCOM_SMP2P_ITEM_BYTES) continue;
            QcomSmp2p view{};
            view.in = reinterpret_cast<volatile uint32_t *>(gSmemW.va + at);
            view.local_pid = QCOM_SMEM_HOST_APPS;
            view.remote_pid = SocratesMpssPid;
            if (qcom_smp2p_check_in(view.in, view.local_pid, view.remote_pid)) continue;
            const int index = qcom_smp2p_find_in(&view, "slave-kernel");
            if (index >= 0) socrates_mpss_inventory[9] = int32_t(qcom_smp2p_in_value(&view, index));
        }
    }
    socrates_mpss_inventory[0] = 1;
    bool all = true;
    for (unsigned i = 0; i < 3; ++i) {
        const auto &firmware = socrates_mpss_firmware[i];
        int status = openImage(image, firmware.path);
        if (!status) {
            const int layout = socrates_mpss_check_layout(&image.mdt, &firmware);
            if (layout) status = 2000 - layout;
        }
        socrates_mpss_inventory[1 + i * 2] = status;
        socrates_mpss_inventory[2 + i * 2] = status ? 0 : int32_t(image.size / 1024);
        printf("socrates-mpss-inventory: %s result=%d size=%llu\n",
               firmware.path, status, status ? 0ULL : (unsigned long long)image.size);
        release(image);
        all &= status == 0;
    }
    socrates_mpss_inventory[0] = all ? 2 : -1;
}
