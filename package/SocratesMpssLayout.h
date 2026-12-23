/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef SOCRATES_MPSS_LAYOUT_H
#define SOCRATES_MPSS_LAYOUT_H

#include "QcomMdt.h"

typedef struct {
    const char *path;
    uint64_t base;
    uint64_t size;
} SocratesMpssFirmware;

enum {SocratesMpssIpaImage = 2};

/* Keep these ranges consistent with socrates-mpss-reserved.dtsi. */
static const SocratesMpssFirmware socrates_mpss_firmware[] = {
    {"modem:modem_dtb", 0x9b000000, 0x80000},
    {"modem:modem",     0x8a800000, 0x10800000},
    {"modem:ipa_fws",   0x9b090000, 0xa000},
};

/* Qualify load placement before any future loader touches reserved memory. */
static inline int socrates_mpss_check_layout(const QcomMdtImage *image,
                                             const SocratesMpssFirmware *region)
{
    if (!image || !region || !image->count || image->count > QCOM_MDT_MAX_SEGMENTS)
        return QcomMdtBadHeaders;
    unsigned loads = 0;
    for (unsigned i = 0; i < image->count; ++i) {
        const QcomMdtSegment *segment = &image->segment[i];
        if (!segment->load) continue;
        uint64_t offset;
        const int error = qcom_mdt_place(image, i, region->base, region->size, &offset);
        if (error) return error;
        ++loads;
        for (unsigned j = 0; j < i; ++j) {
            if (!image->segment[j].load) continue;
            uint64_t other;
            if (qcom_mdt_place(image, j, region->base, region->size, &other))
                return QcomMdtOutside;
            if (offset < other + image->segment[j].memory_size &&
                other < offset + segment->memory_size)
                return QcomMdtBadHeaders;
        }
    }
    return loads ? QcomMdtOk : QcomMdtNoSegments;
}
#endif
