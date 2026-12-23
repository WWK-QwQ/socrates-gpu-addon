/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef SOCRATES_RMTFS_H
#define SOCRATES_RMTFS_H

#include "QcomQrtr.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {SocratesRmtfsFiles = 4, SocratesRmtfsService = 14, SocratesRmtfsReplyBytes = 25};
typedef struct {
    uint8_t *snapshot;
    uint32_t bytes, handle, window, open_port; /* open_port is diagnostic only */
} SocratesRmtfsFile;

/* Metadata for the last request only. No paths, NV bytes or raw messages. */
typedef struct {
    const char *reason;
    uint32_t message, file, window, count, index, length, direction, address, sectors;
    uint32_t fields[4];
    int reused, implicit_sync, switched_port;
} SocratesRmtfsTrace;

typedef struct {
    SocratesRmtfsFile files[SocratesRmtfsFiles];
    volatile uint8_t *shared;
    uint32_t base, bytes, next_handle;
    uint32_t peer_node, session;
    int bound;
    SocratesRmtfsTrace trace;
} SocratesRmtfs;

/* Partition names indexed in the same order as files. */
extern const char *const socrates_rmtfs_partitions[SocratesRmtfsFiles];
void socrates_rmtfs_reset(SocratesRmtfs *service);
/* The MPSS link increments session on BYE, disconnect or a change of peer.
 * Check the sender before retiring a session, so a foreign packet cannot
 * revoke the modem's open handles.
 * Serialized owner-thread API. Source ports route replies and can change
 * within one modem session. Writes update the in-memory snapshot only. */
uint32_t socrates_rmtfs_request(SocratesRmtfs *service, const QcomQrtr *router, uint32_t session,
                              uint32_t node, uint32_t port, const uint8_t *request,
                              uint32_t length, uint8_t reply[SocratesRmtfsReplyBytes]);

#ifdef __cplusplus
}
#endif
#endif
