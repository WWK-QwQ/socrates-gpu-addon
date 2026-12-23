/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef MODEM_SPLIT_LAYOUT_H
#define MODEM_SPLIT_LAYOUT_H

#include "QcomMdt.h"

/* A .mdt can carry the ELF header and the hash segment consecutively.
 * Report locations within this file only for those metadata pieces.
 * The caller reads other segments from their numbered split files. */
static inline int modem_mdt_inline_offset(const QcomMdtSplit *split,
    const QcomMdtImage *image, unsigned piece, uint64_t header_bytes,
    uint64_t *offset)
{
    if (!split || !image || !offset || piece >= split->count ||
        !split->piece[piece].size)
        return 0;
    const uint64_t size = split->piece[piece].size;
    if (piece == 0) {
        *offset = 0;
    } else if ((int)piece == image->hash) {
        if (image->header_size <= header_bytes &&
            header_bytes - image->header_size == size)
            *offset = image->header_size;
        else
            *offset = split->piece[piece].offset;
    } else {
        return 0;
    }
    return *offset <= header_bytes && size <= header_bytes - *offset;
}

#endif
