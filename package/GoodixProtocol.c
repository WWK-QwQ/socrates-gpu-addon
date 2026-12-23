// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure Goodix Berlin-D (GT9916R) SPI protocol implementation.
#include "GoodixProtocol.h"
#include <string.h>

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

int goodix_checksum_valid(const uint8_t *data, size_t len) {
    if (!data || len < GOODIX_CHECKSUM_SIZE) return 0;
    uint32_t sum = 0;
    for (size_t i = 0; i < len - GOODIX_CHECKSUM_SIZE; ++i) sum += data[i];
    return (uint16_t)(sum & 0xffffu) == rd_le16(data + len - GOODIX_CHECKSUM_SIZE);
}

int goodix_is_dummy(const uint8_t *data, size_t len) {
    if (!data || !len) return 1;
    for (size_t i = 0; i < len; ++i) {
        if (data[i] != 0x00u && data[i] != 0xffu) return 0;
    }
    return 1;
}

int goodix_parse_fw_version(const uint8_t raw[GOODIX_FW_VERSION_LEN], struct goodix_fw_version *out) {
    if (!raw || !out) return -22;
    memset(out, 0, sizeof(*out));
    if (goodix_is_dummy(raw, GOODIX_FW_VERSION_LEN)) return -19;
    memcpy(out->rom_pid, raw + 0, 6);
    out->rom_pid[6] = '\0';
    memcpy(out->rom_vid, raw + 6, 3);
    memcpy(out->patch_pid, raw + 10, 8);
    out->patch_pid[8] = '\0';
    memcpy(out->patch_vid, raw + 18, 4);
    out->sensor_id = raw[23] & 0x0fu;
    out->checksum_ok = goodix_checksum_valid(raw, GOODIX_FW_VERSION_LEN);
    return out->checksum_ok ? 0 : -74;
}

// Berlin ic_info: length, version, features, four channel counts, five
// counted LE16 tables, then misc. Never infer write addresses by scanning.
int goodix_parse_ic_info(const uint8_t *raw, size_t len, struct goodix_ic_info *out) {
    if (!raw || !out || len < 38u) return -22;
    memset(out, 0, sizeof(*out));
    if (goodix_is_dummy(raw, len)) return -19;
    uint16_t total = rd_le16(raw);
    out->length = total;
    if (total < 38u || total > len) return -74;
    if (!goodix_checksum_valid(raw, total)) return -74;
    out->config_id = rd_le32(raw + 2 + 4);
    out->config_version = raw[2 + 8];
    const size_t end = total - GOODIX_CHECKSUM_SIZE;
    size_t off = 2u + 16u + 10u + 4u;
    for (unsigned table = 0; table < 5; ++table) {
        if (off >= end) return -74;
        size_t count = raw[off++];
        if (count > (end - off) / 2u) return -74;
        off += count * 2u;
    }
    if (end - off < 52u) return -74;
    const uint8_t *misc = raw + off;
    uint32_t cmd = rd_le32(misc);
    uint32_t frame = rd_le32(misc + 24);
    uint32_t touch = rd_le32(misc + 44);
    if (touch < 0x10000u || touch > 0x40000u - GOODIX_HEADER_SIZE -
            GOODIX_MAX_TOUCH * GOODIX_POINT_SIZE - GOODIX_CHECKSUM_SIZE ||
        rd_le16(misc + 48) != GOODIX_HEADER_SIZE ||
        rd_le16(misc + 50) != GOODIX_POINT_SIZE) return -74;
    if (cmd < GOODIX_ADDR_IC_INFO + total || cmd > 0x40000u - 16u || rd_le16(misc + 4) < 16u ||
        touch < GOODIX_ADDR_IC_INFO + total ||
        (cmd < touch + GOODIX_HEADER_SIZE + GOODIX_MAX_TOUCH * GOODIX_POINT_SIZE +
            GOODIX_CHECKSUM_SIZE && touch < cmd + 16u)) return -74;
    out->cmd_addr = cmd;
    out->frame_data_addr = frame;
    out->touch_data_addr = touch;
    out->touch_data_head_len = GOODIX_HEADER_SIZE;
    out->point_struct_len = GOODIX_POINT_SIZE;
    out->valid = 1;
    return 0;
}

int goodix_parse_event(const uint8_t *buf, size_t len, struct goodix_frame *out) {
    if (!buf || !out || len < GOODIX_HEADER_SIZE) return -22;
    memset(out, 0, sizeof(*out));
    memcpy(out->raw_head, buf, GOODIX_HEADER_SIZE);
    out->status = buf[0];
    out->request_type = buf[2];
    if (out->status == 0) return 0;
    if (!goodix_checksum_valid(buf, GOODIX_HEADER_SIZE)) return -74;
    out->header_ok = 1;
    if (!(out->status & GOODIX_EVENT_TOUCH) && (out->status & GOODIX_EVENT_REQUEST) &&
        out->request_type == GOODIX_REQ_RESET) {
        out->reset_requested = 1;
    }
    if (!(out->status & GOODIX_EVENT_TOUCH)) return 0;
    unsigned touch_num = (unsigned)(out->request_type & 0x0fu);
    if (touch_num > GOODIX_MAX_TOUCH) return -74;
    if (touch_num == 0) {
        out->payload_ok = 1;
        out->count = 0;
        return 1;
    }
    size_t need = GOODIX_HEADER_SIZE + (size_t)touch_num * GOODIX_POINT_SIZE + GOODIX_CHECKSUM_SIZE;
    if (len < need) return -22;
    if (!goodix_checksum_valid(buf + GOODIX_HEADER_SIZE, (size_t)touch_num * GOODIX_POINT_SIZE + GOODIX_CHECKSUM_SIZE)) {
        return -74;
    }
    out->payload_ok = 1;
    unsigned count = 0;
    for (unsigned i = 0; i < touch_num; ++i) {
        const uint8_t *t = buf + GOODIX_HEADER_SIZE + (size_t)i * GOODIX_POINT_SIZE;
        uint8_t ptype = t[0] & 0x0fu;
        if (ptype == GOODIX_POINT_STYLUS || ptype == GOODIX_POINT_STYLUS_HOVER) continue;
        unsigned id = (unsigned)((t[0] >> 4) & 0x0fu);
        if (id >= GOODIX_MAX_TOUCH) continue;
        out->contacts[count].id = (int)(id + 1u);
        out->contacts[count].x = (int)rd_le16(t + 2);
        out->contacts[count].y = (int)rd_le16(t + 4);
        out->contacts[count].w = (int)rd_le16(t + 6);
        ++count;
    }
    out->count = count;
    return 1;
}

int goodix_scale_axis(int raw, int panel_max, int hid_max) {
    if (panel_max <= 1 || hid_max <= 1) return 0;
    if (raw < 0) raw = 0;
    if (raw >= panel_max) raw = panel_max - 1;
    int64_t denom = panel_max - 1;
    return (int)(((int64_t)raw * (hid_max - 1) + denom / 2) / denom);
}

int goodix_spi_read(const struct goodix_bus *bus, uint32_t addr, uint8_t *out, size_t len,
                    uint8_t *tx_scratch, uint8_t *rx_scratch) {
    if (!bus || !bus->xfer || !out || !len || len > GOODIX_MAX_XFER_DATA || !tx_scratch || !rx_scratch) return -22;
    size_t total = GOODIX_SPI_READ_PREFIX_D + len;
    tx_scratch[0] = GOODIX_SPI_READ_FLAG;
    wr_be32(tx_scratch + 1, addr);
    memset(tx_scratch + 5, 0xff, GOODIX_SPI_READ_DUMMY_D);
    memset(tx_scratch + GOODIX_SPI_READ_PREFIX_D, 0x00, len);
    int rc = bus->xfer(bus->ctx, tx_scratch, rx_scratch, total);
    if (rc) return rc;
    memcpy(out, rx_scratch + GOODIX_SPI_READ_PREFIX_D, len);
    return 0;
}

int goodix_spi_write(const struct goodix_bus *bus, uint32_t addr, const uint8_t *data, size_t len,
                     uint8_t *tx_scratch, uint8_t *rx_scratch) {
    if (!bus || !bus->xfer || !data || !len || len > GOODIX_MAX_XFER_DATA || !tx_scratch || !rx_scratch) return -22;
    size_t total = GOODIX_SPI_WRITE_PREFIX + len;
    tx_scratch[0] = GOODIX_SPI_WRITE_FLAG;
    wr_be32(tx_scratch + 1, addr);
    memcpy(tx_scratch + GOODIX_SPI_WRITE_PREFIX, data, len);
    return bus->xfer(bus->ctx, tx_scratch, rx_scratch, total);
}

int goodix_dev_confirm(const struct goodix_bus *bus, uint8_t *tx_scratch, uint8_t *rx_scratch) {
    uint8_t tx[8], rx[8];
    memset(tx, GOODIX_DEV_CONFIRM_VAL, sizeof(tx));
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        int rc = goodix_spi_write(bus, GOODIX_ADDR_BOOTOPTION, tx, sizeof(tx), tx_scratch, rx_scratch);
        if (rc) return rc;
        rc = goodix_spi_read(bus, GOODIX_ADDR_BOOTOPTION, rx, sizeof(rx), tx_scratch, rx_scratch);
        if (rc) return rc;
        if (memcmp(tx, rx, sizeof(tx)) == 0) return 0;
        if (bus->delay_ms) bus->delay_ms(bus->ctx, 5);
    }
    return -19;
}

int goodix_read_fw_version(const struct goodix_bus *bus, struct goodix_fw_version *out,
                           uint8_t *tx_scratch, uint8_t *rx_scratch) {
    uint8_t raw[GOODIX_FW_VERSION_LEN];
    int rc = goodix_spi_read(bus, GOODIX_ADDR_FW_VERSION, raw, sizeof(raw), tx_scratch, rx_scratch);
    if (rc) return rc;
    return goodix_parse_fw_version(raw, out);
}

int goodix_read_ic_info(const struct goodix_bus *bus, struct goodix_ic_info *out,
                        uint8_t *tx_scratch, uint8_t *rx_scratch) {
    uint8_t hdr[2];
    int rc = goodix_spi_read(bus, GOODIX_ADDR_IC_INFO, hdr, sizeof(hdr), tx_scratch, rx_scratch);
    if (rc) return rc;
    uint16_t length = rd_le16(hdr);
    if (length < 38u || length > GOODIX_MAX_XFER_DATA) return -74;
    uint8_t raw[GOODIX_MAX_XFER_DATA];
    rc = goodix_spi_read(bus, GOODIX_ADDR_IC_INFO, raw, length, tx_scratch, rx_scratch);
    if (rc) return rc;
    return goodix_parse_ic_info(raw, length, out);
}

int goodix_send_cmd_data(const struct goodix_bus *bus, uint32_t cmd_addr, uint8_t cmd,
                         const uint8_t *data, size_t data_len,
                         uint8_t *tx_scratch, uint8_t *rx_scratch, uint16_t *ack_out) {
    if (!bus || !cmd_addr || data_len > 10u || (data_len && !data)) return -22;
    // Goodix Berlin struct goodix_ts_cmd (16 bytes): {state=0, ack=0, len=4+data_len, cmd, data..., checksum_lo, checksum_hi}
    uint8_t pkt[16];
    memset(pkt, 0, sizeof(pkt));
    pkt[2] = (uint8_t)(4u + data_len);
    pkt[3] = cmd;
    for (size_t i = 0; i < data_len; ++i) pkt[4u + i] = data[i];
    uint16_t sum = 0;
    for (size_t i = 2u; i < 4u + data_len; ++i) sum = (uint16_t)(sum + pkt[i]);
    pkt[4u + data_len] = (uint8_t)(sum & 0xffu);
    pkt[5u + data_len] = (uint8_t)(sum >> 8);

    for (unsigned retry = 0; retry < 6u; ++retry) {
        int rc = goodix_spi_write(bus, cmd_addr, pkt, sizeof(pkt), tx_scratch, rx_scratch);
        if (rc) return rc;
        uint8_t st[16];
        for (unsigned i = 0; i < 6u; ++i) {
            rc = goodix_spi_read(bus, cmd_addr, st, sizeof(st), tx_scratch, rx_scratch);
            if (rc) return rc;
            if (ack_out) *ack_out = (uint16_t)((uint16_t)st[0] << 8 | st[1]);
            if (st[1] == 0x80u) {
                if (bus->delay_ms) bus->delay_ms(bus->ctx, 40);
                return 0;
            }
            if (bus->delay_ms) bus->delay_ms(bus->ctx, st[1] == 0x03u ? 11 : 1);
            if (st[1] == 0x02u || st[1] == 0x00u) continue;
            break;
        }
    }
    return -110;
}

int goodix_send_cmd(const struct goodix_bus *bus, uint32_t cmd_addr, uint8_t cmd,
                    uint8_t *tx_scratch, uint8_t *rx_scratch, uint16_t *ack_out) {
    return goodix_send_cmd_data(bus, cmd_addr, cmd, NULL, 0, tx_scratch, rx_scratch, ack_out);
}

int goodix_enter_coord_mode(const struct goodix_bus *bus, struct goodix_ic_info *info,
                            uint8_t *tx, uint8_t *rx, uint16_t *ack) {
    if (!info) return -22;
    memset(info, 0, sizeof(*info));
    if (ack) *ack = 0;
    int rc = goodix_read_ic_info(bus, info, tx, rx);
    if (rc) return rc;
    const uint8_t zero = 0;
    // socrates M11 THP firmware: brl_set_coor_mode disables raw capture
    // before enabling coordinate reports. Each command needs its own ACK.
    rc = goodix_send_cmd_data(bus, info->cmd_addr, 0x90u, &zero, 1u, tx, rx, ack);
    if (rc) return rc;
    if (ack) *ack = 0;
    const uint8_t enable = 0x81u;
    return goodix_send_cmd_data(bus, info->cmd_addr, 0x91u, &enable, 1u, tx, rx, ack);
}

int goodix_poll_frame(const struct goodix_bus *bus, uint32_t touch_addr, struct goodix_frame *out,
                      uint8_t *tx_scratch, uint8_t *rx_scratch) {
    if (!bus || !out) return -22;
    uint8_t buf[GOODIX_HEADER_SIZE + GOODIX_MAX_TOUCH * GOODIX_POINT_SIZE + GOODIX_CHECKSUM_SIZE];
    const size_t initial_len = GOODIX_HEADER_SIZE + 2u * GOODIX_POINT_SIZE + GOODIX_CHECKSUM_SIZE; // 26 bytes
    int rc = goodix_spi_read(bus, touch_addr, buf, initial_len, tx_scratch, rx_scratch);
    if (rc) return rc;
    if (buf[0] == 0) {
        memset(out, 0, sizeof(*out));
        memcpy(out->raw_head, buf, GOODIX_HEADER_SIZE);
        return 0;
    }
    size_t have = initial_len;
    if (goodix_checksum_valid(buf, GOODIX_HEADER_SIZE) && (buf[0] & GOODIX_EVENT_TOUCH)) {
        unsigned touch_num = (unsigned)(buf[2] & 0x0fu);
        if (touch_num > 2u && touch_num <= GOODIX_MAX_TOUCH) {
            size_t extra = (size_t)(touch_num - 2u) * GOODIX_POINT_SIZE;
            rc = goodix_spi_read(bus, touch_addr + (uint32_t)initial_len, buf + initial_len, extra,
                                 tx_scratch, rx_scratch);
            if (rc) {
                uint8_t zero = 0;
                (void)goodix_spi_write(bus, touch_addr, &zero, 1, tx_scratch, rx_scratch);
                return rc;
            }
            have += extra;
        }
    }
    int parsed = goodix_parse_event(buf, have, out);
    // Always acknowledge/clear status register after observing non-zero status.
    uint8_t zero = 0;
    (void)goodix_spi_write(bus, touch_addr, &zero, 1, tx_scratch, rx_scratch);
    return parsed;
}
