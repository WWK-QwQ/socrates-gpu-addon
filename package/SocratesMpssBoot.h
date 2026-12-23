/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef SOCRATES_MPSS_BOOT_H
#define SOCRATES_MPSS_BOOT_H

#include "SocratesMpssLayout.h"
#include "SocratesMpssLink.h"
#include "QcomSmp2p.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SocratesMpssPasPending = -1,
    SocratesMpssPasDtb = 38,
    SocratesMpssPasModem = 4,
    SocratesMpssPasIpa = 15,
    SocratesMpssIpaClockQuery = 1,
    SocratesMpssIpaSetupReady = 2,
    SocratesMpssIpaClockValid = 1,
    SocratesMpssIpaClockEnabled = 2,
    SocratesMpssFatal = 1,
    SocratesMpssReady = 2,
    SocratesMpssStopAck = 8,
};

typedef enum {
    SocratesMpssIdle, SocratesMpssPreparing, SocratesMpssSmp2p, SocratesMpssPower,
    SocratesMpssDtb, SocratesMpssModemImage, SocratesMpssWaitReady,
    SocratesMpssGlink, SocratesMpssOnline, SocratesMpssFailed,
} SocratesMpssPhase;

typedef struct {
    /* After both images pass placement checks, reserve or assign DSM and
     * prepare the backend. All operations run on the same owner thread. */
    int (*prepare)(void *);
    /* SMEM allocation holds the hardware mutex and accepts existing items. */
    int (*allocate)(void *, const QcomSmemPartition *, uint16_t, uint32_t);
    void (*kick_smp2p)(void *);
    void (*kick_glink)(void *);
    int (*power_on)(void *);
    /* Use the normal PAS verification, load and authenticate/reset sequence.
     * Set initialized at successful PAS init, including on later failures.
     * Set SocratesMpssPasPending if the secure call never returned a final
     * result. The firmware can still reference the buffers until reset. */
    int (*start_image)(void *, const SocratesMpssFirmware *, const QcomMdtImage *,
                       uint32_t pas_id, int *initialized);
    /* Return success only when the PAS image has been shut down. */
    int (*shutdown_image)(void *, uint32_t pas_id);
    /* If all PAS images shut down, release only this owner's resources.
     * Otherwise retain hardware resources and mark the device for recovery. */
    void (*finish)(void *, int quiesced);
    /* Optional. Register services before the first poll can process HELLO. */
    int (*configure_link)(void *, SocratesMpssLink *);
    /* Optional. True if our IPA core clock vote completed. */
    int (*ipa_clock_enabled)(void *);
} SocratesMpssBootOps;

typedef struct {
    QcomSmem smem;
    QcomSmemPartition partition;
    QcomSmp2p smp2p;
    SocratesMpssLink link;
    const SocratesMpssBootOps *ops;
    void *context;
    SocratesMpssPhase phase, failed_at;
    int error, cleanup_error;
    int initialized[2];
    uint32_t slave, ipa_in;
    int ipa_entry;
    uint64_t wait_started_ms;
    int wait_started;
    int fatal_status;
    char fatal_text[128];
} SocratesMpssBoot;

/* Start once on a zeroed owner. images points to DTB and modem firmware
 * metadata in that order. Keep ops, context and SMEM alive through polling. */
int socrates_mpss_boot_start(SocratesMpssBoot *boot, const SocratesMpssBootOps *ops,
                              void *context, const QcomSmem *smem, const QcomMdtImage images[2]);

/* Pump on SMP2P or GLINK notification or a timer. Monotonic milliseconds.
 * Online means IPCRTR completed its HELLO, with service discovery continuing. */
int socrates_mpss_boot_poll(SocratesMpssBoot *boot, uint64_t now_ms);

#ifdef __cplusplus
}
#endif
#endif
