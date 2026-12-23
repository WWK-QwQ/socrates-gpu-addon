/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "../SocratesMpssLayout.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    const SocratesMpssFirmware *region = &socrates_mpss_firmware[0];
    QcomMdtImage image = { .count = 2, .file_size = 4096 };
    image.segment[0] = (QcomMdtSegment){ .address = region->base, .memory_size = 4096, .load = 1 };
    image.segment[1] = (QcomMdtSegment){ .address = region->base + 4096, .memory_size = 4096, .load = 1 };
    assert(socrates_mpss_check_layout(&image, region) == QcomMdtOk);
    --image.segment[1].address;
    assert(socrates_mpss_check_layout(&image, region) == QcomMdtBadHeaders);
    image.segment[1].address = region->base + region->size - 4096;
    assert(socrates_mpss_check_layout(&image, region) == QcomMdtOk);
    ++image.segment[1].memory_size;
    assert(socrates_mpss_check_layout(&image, region) == QcomMdtOutside);
    --image.segment[1].memory_size;
    image.segment[1].file_size = 1;
    image.segment[1].file_offset = image.file_size;
    assert(socrates_mpss_check_layout(&image, region) == QcomMdtOutside);
    image.segment[1].file_size = 0;
    image.relocatable = 1;
    image.min_address = 0x100000;
    image.segment[0].address = image.min_address;
    image.segment[1].address = image.min_address + 4096;
    assert(socrates_mpss_check_layout(&image, region) == QcomMdtOk);
    image.segment[0].load = image.segment[1].load = 0;
    assert(socrates_mpss_check_layout(&image, region) == QcomMdtNoSegments);
    region = &socrates_mpss_firmware[SocratesMpssIpaImage];
    assert(region->base == 0x9b090000 && region->size == 0xa000);
    image.count = 1;
    image.segment[0].load = 1;
    image.segment[0].memory_size = 0x9000;
    assert(socrates_mpss_check_layout(&image, region) == QcomMdtOk);
    image.segment[0].memory_size = 0xa001;
    assert(socrates_mpss_check_layout(&image, region) == QcomMdtOutside);
    puts("PASS Socrates MPSS load placement, overlap, bounds, truncation and relocation");
}
