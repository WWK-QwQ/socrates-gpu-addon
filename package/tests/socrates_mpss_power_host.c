/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../SocratesMpssPlatform.h"

static void put16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
}

int main(void)
{
    const uint64_t low[] = {0xccf80000, 0x7d80000, 0, 0};
    const uint64_t kept[] = {0xd0000000, 0x14000, 0xd1000000, 0x280000};
    const uint64_t high = UINT64_C(0x180000000);
    assert(socrates_mpss_rmtfs_valid(low, sizeof low, kept, sizeof kept, high));
    assert(!socrates_mpss_rmtfs_valid(low, sizeof low, kept, 16, high));
    assert(!socrates_mpss_rmtfs_valid(low, sizeof low, kept, sizeof kept, 0xd1200000));
    assert(!socrates_mpss_rmtfs_valid(low, sizeof low - 1, kept, sizeof kept, high));
    const uint64_t short_run[] = {0xd1000000, 0x27c000};
    const uint64_t wrap[] = {0xd0000000, UINT64_MAX - 4095};
    const uint64_t overlap[] = {0xd1000000, 0x280000, 0xd1004000, 0x4000};
    assert(!socrates_mpss_rmtfs_valid(short_run, sizeof short_run, kept, sizeof kept, high));
    assert(!socrates_mpss_rmtfs_valid(wrap, sizeof wrap, kept, sizeof kept, high));
    assert(!socrates_mpss_rmtfs_valid(low, sizeof low, overlap, sizeof overlap, high));
    assert(!socrates_mpss_rmtfs_valid(overlap, sizeof overlap, kept, sizeof kept, high));
    const uint64_t all[] = {0xd0000000, 0x14000, 0xd1000000, 0x280000, 0xd1280000, 0x20000};
    const uint64_t partial[] = {0xd1000000, 0x290000};
    const uint64_t ipa[] = {0xd12a0000, 0x300000};
    const uint64_t ipa_overlap[] = {0xd12a0000, 0x300000, 0xd12b0000, 0x4000};
    assert(socrates_mpss_ipa_valid(low, sizeof low, ipa, sizeof ipa, high));
    assert(!socrates_mpss_ipa_valid(low, sizeof low, all, sizeof all, high));
    assert(!socrates_mpss_ipa_valid(low, sizeof low, ipa_overlap, sizeof ipa_overlap, high));
    assert(!socrates_mpss_ipa_valid(low, sizeof low, ipa, sizeof ipa, 0xd1400000));
    const uint64_t conflict[] = {0xd1280000, 0x20000, 0xd1290000, 0x4000};
    assert(socrates_mpss_rmtfs_valid(low, sizeof low, all, sizeof all, high));
    assert(socrates_mpss_metadata_valid(low, sizeof low, all, sizeof all, high));
    assert(!socrates_mpss_metadata_valid(low, sizeof low, kept, sizeof kept, high));
    assert(!socrates_mpss_metadata_valid(low, sizeof low, all, sizeof all, 0xd129c000));
    assert(!socrates_mpss_metadata_valid(partial, sizeof partial, all, sizeof all, high));
    assert(!socrates_mpss_metadata_valid(low, sizeof low, conflict, sizeof conflict, high));
    assert(!socrates_mpss_metadata_valid(wrap, sizeof wrap, all, sizeof all, high));
    uint8_t db[512] = {0};
    put16(db + 4, QCOM_CMD_DB_MAGIC & 0xffff);
    put16(db + 6, QCOM_CMD_DB_MAGIC >> 16);
    put16(db + 8, 3);
    put16(db + 12, 64);
    put16(db + 14, 2);
    const char *const names[] = {"cx.lvl", "mss.lvl"};
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t *entry = db + 144 + 24 * i;
        memcpy(entry, names[i], 7);
        put16(entry + 16, 0x100 + (uint16_t)i);
        put16(entry + 20, 8);
        put16(entry + 22, 16 * (uint16_t)i);
        uint8_t *levels = db + 208 + 16 * i;
        put16(levels + 2, 0x100);
        put16(levels + 4, i ? 0x140 : 0x180);
        put16(levels + 6, 0x1a0);
    }
    uint32_t addresses[2] = {0}, values[2] = {0};
    assert(socrates_mpss_power_plan(db, sizeof db, addresses, values) == 0);
    assert(addresses[0] == 0x100 && addresses[1] == 0x101 && values[0] == 3 && values[1] == 3);
    put16(db + 168 + 16, 0x100);
    assert(socrates_mpss_power_plan(db, sizeof db, addresses, values) == QcomRpmhCorrupt);
    put16(db + 168 + 16, 0x101);
    put16(db + 224 + 4, 0);
    values[0] = values[1] = 9;
    assert(socrates_mpss_power_plan(db, sizeof db, addresses, values) == QcomRpmhNoLevel);
    assert(values[0] == 9 && values[1] == 9);
    db[168] = 0;
    assert(socrates_mpss_power_plan(db, sizeof db, addresses, values) == QcomRpmhMissing);
    put16(db + 24, 5);
    put16(db + 26, 96);
    put16(db + 28, 120);
    put16(db + 30, 1);
    memcpy(db + 240, "IP0", 3);
    put16(db + 240 + 16, 0x100);
    put16(db + 240 + 18, 5);
    put16(db + 240 + 20, 8);
    put16(db + 264, 1000);
    SocratesMpssIpaClock clock = {0};
    assert(socrates_mpss_ipa_clock(db, sizeof db, &clock) == QcomRpmhOk);
    assert(clock.address == 0x50100 && clock.enable == 0x60000078 && clock.disable == 0x40000000);
    put16(db + 240 + 18, 3);
    assert(socrates_mpss_ipa_clock(db, sizeof db, &clock) == QcomRpmhCorrupt);
    put16(db + 240 + 18, 5);
    put16(db + 240 + 20, 7);
    assert(socrates_mpss_ipa_clock(db, sizeof db, &clock) == QcomRpmhCorrupt);
    put16(db + 240 + 20, 8);
    put16(db + 264, 0);
    assert(socrates_mpss_ipa_clock(db, sizeof db, &clock) == QcomRpmhCorrupt);
    put16(db + 264, 1);
    assert(socrates_mpss_ipa_clock(db, sizeof db, &clock) == QcomRpmhNoLevel);
    assert(clock.address == 0x50100 && clock.enable == 0x60000078 && clock.disable == 0x40000000);
    uint8_t noc_db[512] = {0};
    put16(noc_db + 4, QCOM_CMD_DB_MAGIC & 0xffff);
    put16(noc_db + 6, QCOM_CMD_DB_MAGIC >> 16);
    put16(noc_db + 8, 5);
    put16(noc_db + 12, 96);
    put16(noc_db + 14, 4);
    const char *const noc_names[] = {"SN3", "SN0", "SH1", "CN0"};
    const uint8_t vcd[] = {2, 2, 1, 0};
    for (unsigned i = 0; i < 4; ++i) {
        uint8_t *entry = noc_db + 144 + 24 * i;
        memcpy(entry, noc_names[i], 3);
        put16(entry + 16, (uint16_t)(0x100 + i));
        put16(entry + 18, 5);
        put16(entry + 20, 8);
        put16(entry + 22, (uint16_t)(8 * i));
        uint8_t *aux = noc_db + 240 + 8 * i;
        put16(aux + 2, 64);
        put16(aux + 4, 16);
        aux[6] = vcd[i];
    }
    SocratesIpaNocPlan noc = {0};
    assert(socrates_ipa_noc_plan(noc_db, sizeof noc_db, &noc) == 0);
    assert(noc.address[0] == 0x50103 && noc.address[1] == 0x50102);
    assert(noc.address[2] == 0x50100 && noc.address[3] == 0x50101);
    assert(noc.enable[0] == 0x60004001 && noc.idle[0] == noc.enable[0]);
    assert(noc.enable[1] == 0x60000001 && noc.idle[1] == noc.enable[1]);
    assert(noc.enable[2] == (0x20000000 | (144u << 14) | 453u));
    assert(noc.enable[3] == (noc.enable[2] | (1u << 30)));
    assert(!noc.idle[2] && noc.idle[3] == 0x60004001);
    put16(noc_db + 144 + 24 + 16, 0x100);
    assert(socrates_ipa_noc_plan(noc_db, sizeof noc_db, &noc) == QcomRpmhCorrupt);
    assert(noc.address[0] == 0x50103 && noc.address[3] == 0x50101);
    uint8_t reservation[] = {
        0, 0, 0xd0, 0xd4, 0, 0, 0, 0,
        0, 0, 0x30, 0x03, 0, 0, 0, 0,
    };
    assert(socrates_mpss_dsm_valid(reservation, sizeof reservation));
    assert(!socrates_mpss_dsm_valid(reservation, sizeof reservation - 1));
    reservation[10] = 0;
    assert(!socrates_mpss_dsm_valid(reservation, sizeof reservation));
    uint8_t request[SocratesMpssScmBytes], expected[SocratesMpssScmBytes] = {
        [2] = 0xd0, [3] = 0xd4, [10] = 0x30, [11] = 3,
        [64] = 3, [128] = 15, [132] = 6,
        [192] = 4, [200] = 0x80, [203] = 0x80, [208] = 24,
    };
    const uint64_t phys = 0x80000000;
    memset(request, 0xa5, sizeof request);
    assert(socrates_mpss_dsm_request(request, sizeof request, phys, 0) == 0);
    assert(!memcmp(request, expected, sizeof request));
    expected[64] = 15;
    expected[128] = 3;
    assert(socrates_mpss_dsm_request(request, sizeof request, phys, 1) == 0);
    assert(!memcmp(request, expected, sizeof request));
    assert(socrates_mpss_dsm_request(request, sizeof request, 0xd4d00000, 0) != 0);
    assert(socrates_mpss_dsm_request(request, sizeof request, phys + 1, 0) != 0);
    assert(socrates_mpss_dsm_request(request, sizeof request - 1, phys, 0) != 0);
    assert(!memcmp(request, expected, sizeof request));
    const uint64_t shared = 0xa1000000;
    const uint8_t share_expected[SocratesMpssScmBytes] = {
        [3] = 0xa1, [10] = 0x28,
        [64] = 3, [128] = 3, [132] = 6, [152] = 15, [156] = 6,
        [192] = 4, [200] = 0x80, [203] = 0x80, [208] = 48,
    };
    assert(socrates_mpss_rmtfs_request(request, sizeof request, phys, shared, 0) == 0);
    assert(!memcmp(request, share_expected, sizeof request));
    memcpy(expected, share_expected, sizeof expected);
    expected[68] = 15;
    expected[152] = expected[156] = 0;
    expected[192] = 8;
    expected[208] = 24;
    assert(socrates_mpss_rmtfs_request(request, sizeof request, phys, shared, 1) == 0);
    assert(!memcmp(request, expected, sizeof request));
    assert(socrates_mpss_rmtfs_request(request, sizeof request, phys, shared + 0x1000, 0) != 0);
    assert(socrates_mpss_rmtfs_request(request, sizeof request, phys, 0xffd84000, 0) != 0);
    assert(socrates_mpss_rmtfs_request(request, sizeof request, shared, shared, 1) != 0);
    assert(!memcmp(request, expected, sizeof request));
    puts("PASS MPSS RPMh rail and IPA clock/NoC plans, DSM handoff and DSM/RMTFS SCM request bytes");
    return 0;
}
