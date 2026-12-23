/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "../ModemSplitLayout.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    QcomMdtSplit split = {0};
    QcomMdtImage image = {0};
    split.count = 3;
    split.piece[0].size = 148;
    split.piece[1].offset = 4096;
    split.piece[1].size = 256;
    split.piece[2].offset = 8192;
    split.piece[2].size = 64;
    image.header_size = 148;
    image.hash = 1;
    uint64_t offset = UINT64_MAX;
    assert(modem_mdt_inline_offset(&split, &image, 0, 404, &offset) && offset == 0);
    assert(modem_mdt_inline_offset(&split, &image, 1, 404, &offset) && offset == 148);
    assert(modem_mdt_inline_offset(&split, &image, 1, 4352, &offset) && offset == 4096);
    assert(!modem_mdt_inline_offset(&split, &image, 1, 403, &offset));
    assert(!modem_mdt_inline_offset(&split, &image, 0, 147, &offset));
    assert(!modem_mdt_inline_offset(&split, &image, 2, 9000, &offset));
    assert(!modem_mdt_inline_offset(&split, &image, 3, 9000, &offset));
    puts("PASS packed and positioned MDT metadata, truncated metadata, external load segments");
}
