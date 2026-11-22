/* SPDX-License-Identifier: MIT
 * Copyright (c) noknok
 *
 * noknok I2C bootloader - CH32V003 port (layout 2)
 * ============================================================================
 * Every value here is the one the V003 modules have shipped with since layout 2
 * (11 Sep 2026). Moving them out of the core files (DEV-124) did not change a
 * single byte of the V003 binaries: firmware/bin/noknok_stage0.bin and
 * noknok_stage1.bin rebuild bit-identical (checked with cmp).
 *
 * Flash map (16 KB, 64-byte fast pages):
 *   0x0000_0000  STAGE-0       1 KB     frozen
 *   0x0000_0400  STAGE-1       4 KB     field-updatable
 *   0x0000_1400  APPLICATION   11136 B  (also the stage-1 staging area)
 *   0x0000_3F80  CONTROL BLOCK 64 B
 *   0x0000_3FC0  APP METADATA  64 B
 * No-init RAM cells (top 16 B of the 2 KB RAM): 0x200007F0 handoff,
 * F4 stage-0 attempts, F8 app attempts, FC free.
 */
#ifndef BL_PORT_CH32V003_H
#define BL_PORT_CH32V003_H

#define BL_CHIP_NAME       "CH32V003"

/* ── Flash ─────────────────────────────────────────────────────────────────── */
#define BL_PAGE            64U            /* fast erase + program granularity  */
#define BL_FLASH_END       0x08004000U    /* 16 KB                             */
#define BL_CTRL_FLASH      0x08003F80U    /* stage-1 update control block      */
#define BL_META_FLASH      0x08003FC0U    /* app validity metadata             */
/* VERIFY rewrites the metadata with a 1 KB erase of the sector that holds it
 * (the original monolithic-bootloader code path, kept so the V003 binary stays
 * identical). Note: that sector also holds the top of the app region
 * (0x3C00-0x3F7F), so an app larger than 10 KB would lose its tail here. All
 * V003 apps are far below that today; see the follow-up in DEV-124. */
#define BL_META_ERASE_1K   0x08003C00U

/* ── Stage-1 image header (DEV-31 hardening E) ─────────────────────────────── */
#define BL_LAYOUT          2U             /* 1K stage-0 / 4K stage-1 / app@0x1400 */
#define BL_HDR_OFFSET      0x100U         /* header right after the vector table  */
/* no BL_TARGET: the V003 header is the original 16-byte one (magic, base,
 * layout, version). Layout 2 is a V003-only number, which keeps the other
 * families' images out (they use other layout ids). */

/* ── Application header (DEV-21 / ADR-005, stage-1 1.3.0) ───────────────────
 * Layout-2 apps from DEV-21 on carry 20 bytes {"NKA1", "V003", 2, version, type}
 * at app base + BL_HDR_OFFSET. Stage-1 is TOLERANT here (unlike the X035): an
 * image without the header installs as before, with module type 0. An image
 * whose header names another chip or layout is refused (error 9). */
#define BL_APP_TARGET      0x33303056U    /* "V003" little-endian               */
#define BL_APP_HDR_TYPE    1              /* word 4 of the app header = type    */

/* ── No-init RAM cells (top 16 B of RAM, reserved by every linker script) ──── */
#define BL_RAM_CELLS       0x200007F0U

/* ── Stage-1 I2C pins: PC1 = SDA, PC2 = SCL, default mapping, AF open-drain ── */
static inline void bl_i2c_pins_init(void)
{
    RCC->APB2PCENR |= RCC_APB2Periph_GPIOC;
    RCC->APB1PCENR |= RCC_APB1Periph_I2C1;

    GPIOC->CFGLR &= ~(0xF << (1 * 4)); GPIOC->CFGLR |= (0xF << (1 * 4));
    GPIOC->CFGLR &= ~(0xF << (2 * 4)); GPIOC->CFGLR |= (0xF << (2 * 4));
}
#define BL_I2C_CTLR2       48             /* peripheral clock 48 MHz           */

/* ── Status LED: PD1 (SWIO), active-low. Stage-1 owns it (stage-0 never). ──── */
static inline void bl_led_init(void)
{
    RCC->APB2PCENR |= RCC_APB2Periph_GPIOD;
    GPIOD->CFGLR   &= ~(0xF << (1 * 4));
    GPIOD->CFGLR   |=  ((GPIO_Speed_10MHz | GPIO_CNF_OUT_PP) << (1 * 4));
    GPIOD->BSHR     =  (1 << 1);
}
static inline void bl_led_set(uint8_t on)
{
    if (on) GPIOD->BCR  = (1 << 1);
    else    GPIOD->BSHR = (1 << 1);
}
#define BL_LED_TICKS       1000000U       /* SysTick (HCLK/8) ticks per toggle */

/* ── Flashing Interface V3 (DEV-22, stage-1 1.3.0) ─────────────────────────────
 * PD1 is SWIO: while SDI is on, GPIO writes to it do nothing. In FLASH MODE
 * stage-1 leaves PD1 alone for BL_SWD_WINDOW_TICKS (~2 s, a plain SWD connect
 * works), then disables SDI (AFIO PCFR1 SWCFG = 0b100, volatile: SDI is back at
 * every power-up/reset) and drives the LED in per-state patterns.
 * The I2C slave runs from the first moment; only the LED waits for the window.
 * On the NORMAL BOOT path (valid app) the window is SHORT (BL_SWD_WINDOW_VALID_TICKS)
 * so products start fast; then SDI is disabled, PD1 gives one brief flash
 * ("booted") and is left driven OFF, and the app inherits PD1 as its status LED.
 * Christopher, 22 Nov 2026: SDI only at boot-up, PD1 = status LED while the
 * product runs, and above all no bricked module. Recovery paths that stay open:
 * the short window after every power-up, `minichlink -u` (power-cycle unbrick),
 * the full ~2 s window of a parked / invalid / 0xB0 module, and I2C OTA, which
 * never needs SWD. After an OTA the app starts with SDI already off (stage-1 sat
 * in flash mode past the window): SWD needs a power cycle then (kept as built).
 *
 * Bench caveat: the regression scripts read flash over SWD while stage-1 sits in
 * flash mode (i2c_regress.sh, run_swd_tests.sh). After the window that fails
 * by design. A test build with -DBL_V3_OFF keeps the 1.2.0 LED behaviour (SDI
 * never touched); the V3 behaviour itself is tested on the release build. */
#if !defined(BL_V3_OFF)
#define BL_SWD_WINDOW_TICKS 12000000U     /* 2 s at HCLK/8 = 6 MHz             */
#ifndef BL_SWD_WINDOW_VALID_TICKS
#define BL_SWD_WINDOW_VALID_TICKS 3000000U /* 0.5 s on a valid-app boot        */
#endif
#endif
#define BL_LED_SLOT_TICKS   600000U       /* 100 ms pattern slot               */
static inline void bl_sdi_disable(void)
{
    RCC->APB2PCENR |= RCC_APB2Periph_AFIO;
    AFIO->PCFR1 = (AFIO->PCFR1 & ~AFIO_PCFR1_SWCFG) | AFIO_PCFR1_SWCFG_DISABLE;
}

/* ── Watchdog armed before the app (stage-1 v1.2.0): LSI ~128 kHz / 64, reload
 *    4095 = ~2.05 s, the setting every layout-2 app uses. ─────────────────────── */
#define BL_IWDG_PSCR       4
#define BL_IWDG_RLDR       0xFFF

/* ── Reset flags: stage-1 reads and clears them on every boot (the app does not
 *    need the cause). ──────────────────────────────────────────────────────────── */
#define BL_RESET_FLAGS_FOR_APP 0

#endif
