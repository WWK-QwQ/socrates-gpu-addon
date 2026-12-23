// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure Goodix Berlin-D (GT9916R) SPI protocol layer: no MMIO, no heap allocation.
// Register map and framing follow the public Linux goodix_berlin_core / goodix_berlin_spi specification.
#ifndef SOCRATES_GOODIX_PROTOCOL_H
#define SOCRATES_GOODIX_PROTOCOL_H
#include <stddef.h>
#include <stdint.h>

#define GOODIX_MAX_TOUCH 10
#define GOODIX_SPI_WRITE_FLAG 0xF0u
#define GOODIX_SPI_READ_FLAG  0xF1u
#define GOODIX_SPI_WRITE_PREFIX 5u              // 1 flag + 4 BE addr
#define GOODIX_SPI_READ_DUMMY_D 3u              // Berlin-D uses 3 dummy bytes (Berlin-A uses 4)
#define GOODIX_SPI_READ_PREFIX_D (1u + 4u + GOODIX_SPI_READ_DUMMY_D)

#define GOODIX_ADDR_BOOTOPTION 0x00010000u
#define GOODIX_ADDR_FW_VERSION 0x00010014u
#define GOODIX_ADDR_IC_INFO    0x00010070u

#define GOODIX_DEV_CONFIRM_VAL 0xAAu
#define GOODIX_FW_VERSION_LEN  28u
#define GOODIX_HEADER_SIZE     8u
#define GOODIX_POINT_SIZE      8u
#define GOODIX_CHECKSUM_SIZE   2u
#define GOODIX_EVENT_TOUCH     0x80u
#define GOODIX_EVENT_REQUEST   0x40u
#define GOODIX_REQ_RESET       3u
#define GOODIX_POINT_STYLUS_HOVER 1u
#define GOODIX_POINT_STYLUS       3u

// Largest single SPI transaction we perform: ic_info on GT9916R can exceed 256 bytes (up to ~512-1024 bytes).
#define GOODIX_MAX_XFER_DATA 1024u
#define GOODIX_MAX_XFER_BUF  (GOODIX_SPI_READ_PREFIX_D + GOODIX_MAX_XFER_DATA)

struct goodix_bus {
    void *ctx;
    int (*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len);
    void (*delay_ms)(void *ctx, unsigned ms);
};

struct goodix_fw_version {
    char rom_pid[7];
    uint8_t rom_vid[3];
    char patch_pid[9];
    uint8_t patch_vid[4];
    uint8_t sensor_id;
    int checksum_ok;
};

struct goodix_ic_info {
    uint16_t length;
    uint32_t config_id;
    uint8_t config_version;
    uint32_t cmd_addr;
    uint32_t frame_data_addr;
    uint32_t touch_data_addr;
    uint16_t touch_data_head_len;
    uint16_t point_struct_len;
    int valid;
};

struct goodix_contact {
    int id;     // 1..GOODIX_MAX_TOUCH
    int x;      // raw controller X (0..14399 on m11)
    int y;      // raw controller Y (0..31999 on m11)
    int w;      // contact width/major
};

struct goodix_frame {
    uint8_t status;
    uint8_t request_type;
    int header_ok;
    int payload_ok;
    int reset_requested;
    unsigned count;
    struct goodix_contact contacts[GOODIX_MAX_TOUCH];
    uint8_t raw_head[GOODIX_HEADER_SIZE];
};

// Pure helpers (exposed for host unit tests).
int goodix_checksum_valid(const uint8_t *data, size_t len);
int goodix_is_dummy(const uint8_t *data, size_t len);
int goodix_parse_fw_version(const uint8_t raw[GOODIX_FW_VERSION_LEN], struct goodix_fw_version *out);
int goodix_parse_ic_info(const uint8_t *raw, size_t len, struct goodix_ic_info *out);
int goodix_parse_event(const uint8_t *buf, size_t len, struct goodix_frame *out);
int goodix_scale_axis(int raw, int panel_max, int hid_max);

// Bus operations (use caller-supplied scratch buffer of at least GOODIX_MAX_XFER_BUF bytes for tx and rx).
int goodix_spi_read(const struct goodix_bus *bus, uint32_t addr, uint8_t *out, size_t len,
                    uint8_t *tx_scratch, uint8_t *rx_scratch);
int goodix_spi_write(const struct goodix_bus *bus, uint32_t addr, const uint8_t *data, size_t len,
                     uint8_t *tx_scratch, uint8_t *rx_scratch);
int goodix_dev_confirm(const struct goodix_bus *bus, uint8_t *tx_scratch, uint8_t *rx_scratch);
int goodix_read_fw_version(const struct goodix_bus *bus, struct goodix_fw_version *out,
                           uint8_t *tx_scratch, uint8_t *rx_scratch);
int goodix_read_ic_info(const struct goodix_bus *bus, struct goodix_ic_info *out,
                        uint8_t *tx_scratch, uint8_t *rx_scratch);
// Send a Goodix Berlin 16-byte command packet to cmd_addr.
int goodix_send_cmd_data(const struct goodix_bus *bus, uint32_t cmd_addr, uint8_t cmd,
                         const uint8_t *data, size_t data_len,
                         uint8_t *tx_scratch, uint8_t *rx_scratch, uint16_t *ack_out);
int goodix_send_cmd(const struct goodix_bus *bus, uint32_t cmd_addr, uint8_t cmd,
                    uint8_t *tx_scratch, uint8_t *rx_scratch, uint16_t *ack_out);
int goodix_enter_coord_mode(const struct goodix_bus *bus, struct goodix_ic_info *info,
                            uint8_t *tx, uint8_t *rx, uint16_t *ack);
// Read one touch event from touch_addr, decode contacts, and write 0x00 to touch_addr to clear status.
// Returns: 1 = valid touch frame decoded, 0 = no event (status == 0) or non-touch event, <0 = bus/checksum error.
int goodix_poll_frame(const struct goodix_bus *bus, uint32_t touch_addr, struct goodix_frame *out,
                      uint8_t *tx_scratch, uint8_t *rx_scratch);

#endif
