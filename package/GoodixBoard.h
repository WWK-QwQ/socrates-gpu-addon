// SPDX-License-Identifier: BSD-2-Clause-Patent
// socrates (Xiaomi Redmi K60 Pro, SM8550) Goodix GT9916R touch controller board facts.
// Every constant states its source; no hardware MMIO here.
#ifndef SOCRATES_GOODIX_BOARD_H
#define SOCRATES_GOODIX_BOARD_H
#include "TouchBoard.h"

// Confirmed from socrates recovery DT/log (porting.toml [input]):
//   GT9916R on SPI0 CS0 at 0xa90000 (SM8550 qup1_se4, wrapper geniqup@ac0000, SMMU SID 0xa3,
//   TLMM GPIO 44..47 func 1), 15 MHz maximum, IRQ GPIO 25, reset GPIO 24.
//   Touch data register 0x10308, header 8 bytes, 10 slots, panel range 14400 x 32000 (0.1 px).
#define GT_GPIO_RESET 24
#define GT_GPIO_IRQ TB_GPIO_IRQ                 // GPIO 25
#define GT_SPI_MODE 0                           // SPI mode 0 (CPOL=0, CPHA=0)
#define GT_SPI_MAX_HZ 15000000u                 // stock DTS: spi-max-frequency = <15000000>
#define GT_SPI_DEFAULT_HZ 8000000u              // conservative bring-up clock <= 15 MHz
#define GT_PANEL_MAX_X 14400                    // 1440 px * 10 (0x3840)
#define GT_PANEL_MAX_Y 32000                    // 3200 px * 10 (0x7d00)
#define GT_DEFAULT_TOUCH_ADDR 0x00010308u       // confirmed from socrates recovery ic_info

// NativeHidInput (drivers/ShengHidInput/NativeHidInput.cpp) normalizes native_touch_xs/ys
// against 30480 x 20320 to produce 0..32767 HID coordinates.
#define GT_HID_AXIS_X 30480
#define GT_HID_AXIS_Y 20320

#endif
