/* SPDX-License-Identifier: MIT
 * Copyright (c) noknok
 *
 * noknok Stage-1  v1.3.0 (CH32V003) / v1.0.0 (CH32X035)   |  Stack: cnlohr/ch32fun
 * ============================================================================
 * The real bootloader: re-flashes a module's APPLICATION over I2C, exactly as
 * the monolithic bootloader always did. What is new (DEV-31) is that stage-1 is
 * itself FIELD-UPDATABLE — it can receive its own replacement and hand it to
 * the frozen stage-0 below it to install.
 *
 * Relinked from 0x0000 to 0x0400. Derived from firmware/src/noknok_bootloader.c
 * (2132 B, hardware-validated Jun 2026); the app-flashing path is unchanged.
 *
 * Design spec: docs/stage0-design.md   ·   Jira: DEV-31
 *
 * ── Flash map (16 KB) ───────────────────────────────────────────────────────
 *   0x0000_0000  STAGE-0       1 KB     frozen; applies stage-1 updates
 *   0x0000_0400  STAGE-1       4 KB     this code — updatable via stage-0
 *   0x0000_1400  APPLICATION   ~10.9 KB flashed over I2C; also the STAGING area
 *   0x0000_3F80  CONTROL BLOCK 64 B     stage-1 update marker, read by stage-0
 *   0x0000_3FC0  METADATA      64 B     {magic, app_len, app_crc32, type}
 *
 * ── Boot decision (stage-0 has already run) ─────────────────────────────────
 *   1. handoff magic set in no-init RAM?  -> FLASH MODE (app requested update)
 *   2. else CRC32(app) == metadata.crc?   -> jump to app (normal boot)
 *   3. else                               -> FLASH MODE (blank/corrupt: safe)
 *
 * ── I2C (flash mode, address 0x7E) ──────────────────────────────────────────
 *   Master WRITE:
 *     [0x01]                              ERASE app region + metadata
 *     [0x02, offHi, offLo, <64 bytes>]    WRITE_CHUNK (program one 64 B page)
 *     [0x04, len(4 LE), crc32(4 LE)]      VERIFY app: CRC32 then write marker
 *     [0x06, len(4 LE), crc32(4 LE)]      VERIFY_STAGE1: CRC32 then arm update
 *     [0x05]                              BOOT (app, or reset to apply stage-1)
 *     [0xB1]                              GET_VERSION -> next read gives 5 bytes
 *     [0xB3]                              GET_UID -> next read gives the 8-byte chip UID
 *     [0xB4]                              GET_ID  -> next read gives [UID x8][TYPE][CRC8] (V003 only)
 *   Master READ:  [state, last_error], 5 version bytes after 0xB1, 8 UID bytes after 0xB3,
 *                 10 identity bytes after 0xB4 (ADR-005, V003 1.3.0).
 *
 * -- Module type (ADR-005, DEV-22; V003 only, see S1_IDENTITY) ---------------
 * A parked module must be able to say WHAT it is, so the brain can push the
 * right app even if it never enumerated on that brain. The type is word 3 of
 * the metadata page. VERIFY writes it together with magic/len/crc (from the
 * app header). ERASE wipes the metadata page on
 * purpose, so it remembers the type in RAM first and programs ONLY the type
 * word back: the magic stays blank, a half-loaded image is never booted.
 * Known window: a power cut between the last erase and that one page program
 * loses the type (0xB4 then reports 0; the brain falls back to its saved state).
 *
 * ── Watchdog contract (v1.2.0) ──────────────────────────────────────────────
 * jump_to_app() ARMS THE IWDG (~2 s) before handing over. An application that
 * never reaches its own iwdg_init() — wrong link address, early fault, anything
 * — is watchdog-reset, hardening C counts it, and after three strikes the
 * module parks here with error 7 instead of hanging silently. The IWDG cannot
 * be stopped, so every application MUST kick it (all layout-2 apps do).
 *
 * ── How a stage-1 update works ──────────────────────────────────────────────
 * The transfer is IDENTICAL to an application update — same ERASE, same
 * WRITE_CHUNK, same staging area. Only the closing command differs:
 *
 *   app update:      ERASE -> WRITE_CHUNK xN -> VERIFY(0x04)        -> BOOT
 *   stage-1 update:  ERASE -> WRITE_CHUNK xN -> VERIFY_STAGE1(0x06) -> BOOT
 *
 * VERIFY_STAGE1 CRC-checks the staged image and, only on a match, writes the
 * control block that tells stage-0 an update is pending. BOOT then resets, and
 * stage-0 does the install. The application is destroyed in the process (the
 * staging area IS the app region) and is re-pushed afterwards — deliberate, and
 * what avoids permanently reserving scratch flash on a 16 KB part.
 *
 * Nothing is armed until the CRC matches, so a failed or interrupted transfer
 * simply leaves no marker and the module boots this stage-1 unchanged.
 */

#include "ch32fun.h"
#include <string.h>
#include <stdint.h>
#include "bl_port.h"   /* chip port (DEV-124): flash map, pages, pins, LED, IWDG */

/* ═══════════════════════════════════════════════════════════════════════════
 * CONFIGURATION
 *
 * One core for every chip (DEV-124). The CH32V003 build is byte-identical to
 * v1.2.0 as validated in DEV-31. The CH32X035 build (noknok PicoHub power
 * manager, layout 3) differs only through ../port/port_ch32x035.h:
 *   - 256-byte flash pages: WRITE_CHUNK still carries 64 bytes (the protocol
 *     is the same for every module), so stage-1 collects four chunks in RAM
 *     and programs the page when its last chunk arrives (or at VERIFY);
 *   - control block 0xF400, metadata 0xF500, app region 0x1400..0xF3FF (56 KB);
 *   - image headers carry a target id; VERIFY refuses an application that is
 *     not an X035 image (error 9), VERIFY_STAGE1 a stage-1 that is not (8);
 *   - the reset flags are left for the app on the boot path (it needs the
 *     cold/warm distinction for the PD start-up);
 *   - LED PB12, I2C1 remapped to PC16/PC17, watchdog clock 46.9 kHz.
 * ═══════════════════════════════════════════════════════════════════════════ */

#define BL_I2C_ADDR        0x7E

/* Version reported by GET_VERSION (0xB1). BL_PROTOCOL_VERSION describes the
 * bootloader command set; the triple is this stage-1's own semver.
 * A module that ANSWERS 0xB1 at 0x7E is a stage-0/stage-1 module. The old
 * monolithic bootloader does not implement it, so silence means "old world" —
 * that is how the Conductor tells the two fleets apart. */
#define BL_PROTOCOL_VERSION 0x01
/* Each chip has its own stage-1 version line (CHANGELOG.md): the V003 build is
 * 1.2.0, the X035 build started at 1.0.0 (DEV-124). -D overrides are for test
 * images (e.g. a 1.0.1 to prove a stage-1 self-update). */
#if defined(BL_TARGET)
#ifndef S1_VERSION_MAJOR
#define S1_VERSION_MAJOR    1
#endif
#ifndef S1_VERSION_MINOR
#define S1_VERSION_MINOR    0   /* X035 1.0.0: first release (DEV-124). 1.1.0 was dropped (DEV-317) */
#endif
#ifndef S1_VERSION_PATCH
#define S1_VERSION_PATCH    0
#endif
#else
#ifndef S1_VERSION_MAJOR
#define S1_VERSION_MAJOR    1
#endif
#ifndef S1_VERSION_MINOR
#define S1_VERSION_MINOR    3   /* 1.3.0: 0xB4 GET_ID, type in the metadata, V3 SWD window + LED (DEV-22). 1.2.0: IWDG armed before the app; 0xB1 reports layout. 1.1.0: layout 2, app at 0x1400 */
#endif
#ifndef S1_VERSION_PATCH
#define S1_VERSION_PATCH    0
#endif
#endif

/* ADR-005 identity (0xB4 GET_ID, module type in the metadata kept across ERASE;
 * DEV-22): only ports whose app header carries a type word, i.e. the V003
 * (stage-1 1.3.0). The X035 has none: its 1.1.0 with a fixed type 0x07 was
 * dropped (DEV-317), so the X035 build compiles to the released 1.0.0. */
#if defined(BL_APP_HDR_TYPE)
#define S1_IDENTITY
#endif

/* Flash layout (flash-controller alias 0x08000000) */
#define STAGE1_BASE_FLASH  0x08000400U   /* where this code lives; 1 KB-aligned */
#define APP_BASE_EXEC      0x00001400U   /* moved from 0x1000 on 11 Sep 2026 */
#define APP_BASE_FLASH     0x08001400U   /* (layout 2) — stage-1 gets 4 KB   */

/* Two different lengths, deliberately:
 *   APP_REGION_LEN  how many bytes an APPLICATION may occupy. Stops at the
 *                   control block so an oversized app can never overwrite the
 *                   stage-1 update marker. Bounds WRITE_CHUNK and the CRC.
 *   APP_ERASE_LEN   how much ERASE actually clears — the whole 11 KB through
 *                   the end of flash, so the control block and the app metadata
 *                   are both wiped when a fresh image is loaded.
 * They differ by 128 B (the control block + metadata pages). Keeping them as
 * separate named constants makes that intentional rather than a rounding
 * accident in the erase loop. */
#define APP_REGION_LEN     (BL_CTRL_FLASH - APP_BASE_FLASH) /* V003 11136 B, X035 56 KB */
#define APP_ERASE_LEN      (BL_FLASH_END - APP_BASE_FLASH)  /* V003 11 KB, X035 57 KB  */
#define STAGE1_REGION_LEN  (APP_BASE_FLASH - STAGE1_BASE_FLASH)  /* 4 KB      */
#define META_FLASH         BL_META_FLASH            /* app validity marker      */
#define CTRL_FLASH         BL_CTRL_FLASH            /* stage-1 update control   */

/* Handoff cell: top 16 bytes of RAM, reserved by the linker (stack ends below) */
#define BL_MAGIC_CELL      (*(volatile uint32_t *)(BL_RAM_CELLS + 0U))   /* V003 0x200007F0 */
#define BL_MAGIC_ENTER     0x6E6B4231U             /* "nkB1" — stay in the BL   */

/* App boot-attempt counter (DEV-31 hardening C). No-init RAM, in the same
 * reserved 16 B as the handoff cell, so it survives a warm reset and nothing
 * else writes it. Stage-1 counts every jump to the application; the app clears
 * the cell the moment it has proved itself (I2C address assigned). If the count
 * reaches APP_MAX_ATTEMPTS — three consecutive WATCHDOG resets without the app
 * ever getting healthy — stage-1 stops booting it and parks in flash mode with
 * last_error = ERR_APP_UNHEALTHY, so the host can see why and push a good image.
 *
 * This is what turns "a broken app with a valid CRC is booted forever" into
 * "a broken app is booted three times, then the module waits for help". It
 * needs the app to run a watchdog, so a hang becomes a warm reset (the apps do).
 *
 * Only a reset CAUSED BY THE WATCHDOG continues the series (RCC_IWDGRSTF); any
 * other cause — power-on, software reset, SWD, NRST — starts a fresh one. So a
 * healthy app that simply never got assigned (no Conductor running, a quick
 * re-plug, a debugger reboot) is not mistaken for a crashing one. Found by the
 * first regression run: the SWD rig's reboots parked a good app. A 0xB0 reset
 * never counts — that path enters flash mode before jump_to_app() is reached. */
#define APP_ATTEMPT_CELL   (*(volatile uint32_t *)(BL_RAM_CELLS + 8U))   /* V003 0x200007F8 */
#define APP_ATTEMPT_TAG    0xA5000000U
#define APP_ATTEMPT_MASK   0xFF000000U
#define APP_MAX_ATTEMPTS   3U
#define ERR_APP_UNHEALTHY  7

#define META_MAGIC         0xB007C0DEU
#define CTRL_MAGIC         0x6E6B5530U             /* "nkU0" — update pending   */

/* ── Stage-1 image header (DEV-31 hardening E) ──────────────────────────────
 * 16 bytes at a FIXED offset of 0x100 from the image base, placed by stage1.ld
 * just past the vector table. VERIFY_STAGE1 reads the same offset in a STAGED
 * image and refuses to arm stage-0 unless it finds this header with the right
 * base and layout. That closes the "wrong file" failure: an application image,
 * a stage-1 built for a different MCU or a different flash layout, or plain
 * garbage with a matching CRC (the host computes the CRC over whatever it was
 * given) can no longer be installed as a bootloader. */
#define HDR_OFFSET         BL_HDR_OFFSET           /* V003 0x100, X035 0x200    */
#define HDR_MAGIC          0x31534B4EU             /* "NKS1" little-endian      */
#define HDR_LAYOUT         BL_LAYOUT               /* V003 2: 1K/4K/app@0x1400 (1 was 1K/3K/app@0x1000); X035 3 */

typedef struct {
    uint32_t magic;       /* HDR_MAGIC                                        */
    uint32_t base;        /* execution base this image is linked for          */
    uint32_t layout;      /* HDR_LAYOUT — flash map this image assumes        */
    uint32_t version;     /* (proto<<24)|(major<<16)|(minor<<8)|patch          */
#if defined(BL_TARGET)
    uint32_t target;      /* chip family, e.g. "X035" (DEV-124). The V003     */
#endif                    /* header predates it and stays 16 bytes.           */
} stage1_hdr_t;

__attribute__((section(".stage1_hdr"), used))
const stage1_hdr_t stage1_hdr = {
    HDR_MAGIC,
    0x00000400U,          /* == STAGE1_BASE_EXEC; literal so the header is a
                             plain constant, not something the linker relocates */
    HDR_LAYOUT,
    ((uint32_t)BL_PROTOCOL_VERSION << 24) | ((uint32_t)S1_VERSION_MAJOR << 16) |
    ((uint32_t)S1_VERSION_MINOR   <<  8) |  (uint32_t)S1_VERSION_PATCH,
#if defined(BL_TARGET)
    BL_TARGET,
#endif
};

#define ERR_NOT_STAGE1     8       /* VERIFY_STAGE1: staged image has no valid header */

/* ── Application image header (DEV-124 chip-family guard; DEV-21/22 type) ──────────────────
 * Ports with a target id also require it in every APPLICATION image: 16 bytes
 * {"NKA1", target, layout, version} at the same fixed offset from the app base
 * (placed by the app's linker script). VERIFY refuses an image without it with
 * error 9, before the metadata is written, so an image built for another chip
 * (a V003 module app, or any file with a matching CRC) is never booted.
 *
 * V003 (DEV-21): the header is 20 bytes, word 4 = module type, and it is
 * OPTIONAL - no "NKA1" = an older app, installed as before with type 0. A
 * header that names another chip or layout is refused with error 9. */
#define APP_HDR_MAGIC      0x31414B4EU             /* "NKA1" little-endian      */
#define ERR_WRONG_APP      9
#define CMD_GET_ID         0xB4   /* ADR-005: next read = [UID x8][TYPE][CRC8]      */
typedef struct {
    uint32_t magic, target, layout, version;
    uint32_t type;        /* V003 only (BL_APP_HDR_TYPE); X035 headers are 16 B */
} app_hdr_t;
#if defined(BL_TARGET)
#define APP_TARGET         BL_TARGET
#define APP_HDR_LEN        16U
#else
#define APP_TARGET         BL_APP_TARGET
#define APP_HDR_LEN        20U
#endif

/* Protocol commands */
#define CMD_ERASE          0x01
#define CMD_WRITE_CHUNK    0x02
#define CMD_VERIFY         0x04
#define CMD_BOOT           0x05
#define CMD_VERIFY_STAGE1  0x06
#define CMD_GET_VERSION    0xB1
#define CMD_GET_UID        0xB3   /* DEV-31 hardening D: next read = 8-byte chip UID */
#define UID_ADDR           ((const volatile uint8_t *)0x1FFFF7E8U)   /* ESIG, 8 bytes */

/* Status states */
#define ST_IDLE            0
#define ST_BUSY            1
#define ST_READY           2
#define ST_ERROR           3

#define PAGE_BYTES         64     /* WRITE_CHUNK payload: the same on every chip  */
#define PAGE_WORDS         16
#define FPAGE_BYTES        BL_PAGE              /* flash page: V003 64, X035 256  */
#define FPAGE_WORDS        (FPAGE_BYTES / 4U)

/* ═══════════════════════════════════════════════════════════════════════════
 * FLASH STRUCTURES
 * ═══════════════════════════════════════════════════════════════════════════ */

typedef struct {
    uint32_t magic;
    uint32_t app_len;
    uint32_t app_crc32;
    uint32_t type;          /* module type, ADR-005 (0xFFFFFFFF = written by <= 1.2.0) */
} meta_t;

/* Read by stage-0. Field order is a frozen contract — see docs/stage0-design.md. */
typedef struct {
    uint32_t magic;         /* CTRL_MAGIC = a stage-1 update is pending */
    uint32_t staging_addr;
    uint32_t stage1_len;
    uint32_t stage1_crc32;
    uint32_t app_base;      /* bounds the stage-1 region for stage-0    */
} ctrl_t;

#define META  ((const meta_t *)META_FLASH)
#define CTRL  ((const volatile ctrl_t *)CTRL_FLASH)

/* ═══════════════════════════════════════════════════════════════════════════
 * STATE
 * ═══════════════════════════════════════════════════════════════════════════ */

static volatile uint8_t  bl_state   = ST_IDLE;
static volatile uint8_t  last_error = 0;

static volatile uint8_t  pend_erase  = 0;
static volatile uint8_t  pend_write  = 0;
static volatile uint8_t  pend_verify = 0;
static volatile uint8_t  pend_vs1    = 0;
static volatile uint8_t  pend_boot   = 0;

#define RX_BUF_SIZE  70           /* WRITE_CHUNK = 3 + 64 = 67 bytes */
static volatile uint8_t  rx_buf[RX_BUF_SIZE];
static volatile uint8_t  rx_len = 0;

#if defined(S1_IDENTITY)
static volatile uint8_t  tx_buf[10];
#else
static volatile uint8_t  tx_buf[8];
#endif
static volatile uint8_t  tx_idx = 0;
static volatile uint8_t  tx_len = 2;   /* 2 = [state,err]; 5 after GET_VERSION; 8 after GET_UID; 10 after GET_ID */
static volatile uint8_t  version_pending = 0;
static volatile uint8_t  uid_pending     = 0; /* set in ISR on 0xB3; next read returns the UID */
#if defined(S1_IDENTITY)
static volatile uint8_t  id_pending      = 0; /* set in ISR on 0xB4; next read returns the identity */

/* Module type this module reports in 0xB4 (ADR-005). Kept in RAM so the ISR
 * never reads flash: set at flash-mode start from the metadata, updated by
 * VERIFY, and deliberately KEPT across ERASE (that is the point). */
static volatile uint8_t  mod_type = 0;
static uint8_t           xfer     = 0; /* V3 LED: a transfer is in progress  */
#endif

/* ═══════════════════════════════════════════════════════════════════════════
 * CRC32  (standard zlib: poly 0xEDB88320, init 0xFFFFFFFF, final XOR)
 * ═══════════════════════════════════════════════════════════════════════════ */

static uint32_t crc32_buf(const uint8_t *data, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFU;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t b = 0; b < 8; b++)
            crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320U : (crc >> 1);
    }
    return ~crc;
}

#if defined(S1_IDENTITY)
/* CRC-8 (poly 0x07, init 0) - the same checksum every module app puts on its
 * 0x7F enumeration reply, so 0xB4 here is byte-for-byte the same format. */
static uint8_t crc8(const volatile uint8_t *data, uint8_t len)
{
    uint8_t crc = 0;
    for (uint8_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t b = 0; b < 8; b++)
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
    }
    return crc;
}
#endif

/* ═══════════════════════════════════════════════════════════════════════════
 * FLASH
 * ═══════════════════════════════════════════════════════════════════════════ */

static void flash_unlock(void)
{
    FLASH->KEYR     = FLASH_KEY1;
    FLASH->KEYR     = FLASH_KEY2;
    FLASH->MODEKEYR = FLASH_KEY1;
    FLASH->MODEKEYR = FLASH_KEY2;
}

static void flash_erase_1k(uint32_t addr)
{
    FLASH->CTLR  = FLASH_CTLR_PER;
    FLASH->ADDR  = addr;
    FLASH->CTLR  = FLASH_CTLR_PER | FLASH_CTLR_STRT;
    while (FLASH->STATR & FLASH_STATR_BSY);
    FLASH->STATR = FLASH_STATR_EOP;
    FLASH->CTLR  = 0;
}

/* Fast page erase (FTER): one flash page, V003 64 B — bench-validated DEV-31
 * (1664 erases, zero failures) — X035 256 B. Lets us rewrite the control block
 * without disturbing the metadata page next to it in the same 1 KB sector. */
static void flash_erase_page(uint32_t addr)
{
    FLASH->CTLR  = FLASH_CTLR_PAGE_ER;
    FLASH->ADDR  = addr;
    FLASH->CTLR  = FLASH_CTLR_PAGE_ER | FLASH_CTLR_STRT;
    while (FLASH->STATR & FLASH_STATR_BSY);
    FLASH->STATR = FLASH_STATR_EOP;
    FLASH->CTLR  = 0;
}

static void flash_erase_app(void)
{
    for (uint32_t off = 0; off < APP_ERASE_LEN; off += 1024)
        flash_erase_1k(APP_BASE_FLASH + off);
}

static void flash_program_page(uint32_t addr, const uint32_t *words)
{
    FLASH->CTLR = FLASH_CTLR_PAGE_PG;
    FLASH->CTLR = FLASH_CTLR_BUF_RST | FLASH_CTLR_PAGE_PG;
    while (FLASH->STATR & FLASH_STATR_BSY);
    FLASH->ADDR = addr;

    volatile uint32_t *dst = (volatile uint32_t *)addr;
    for (uint8_t i = 0; i < FPAGE_WORDS; i++) {     /* V003 16, X035 64 words */
        dst[i]      = words[i];
        FLASH->CTLR = FLASH_CTLR_PAGE_PG | FLASH_CTLR_BUF_LOAD;
        while (FLASH->STATR & FLASH_STATR_BSY);
    }
    FLASH->CTLR  = FLASH_CTLR_PAGE_PG | FLASH_CTLR_STRT;
    while (FLASH->STATR & FLASH_STATR_BSY);
    FLASH->STATR = FLASH_STATR_EOP;
    FLASH->CTLR  = 0;
}

#if defined(S1_IDENTITY)
static void flash_write_meta(uint32_t app_len, uint32_t app_crc, uint32_t type)
#else
static void flash_write_meta(uint32_t app_len, uint32_t app_crc)
#endif
{
    uint32_t words[FPAGE_WORDS];
    memset(words, 0xFF, sizeof(words));
    words[0] = META_MAGIC;
    words[1] = app_len;
    words[2] = app_crc;
#if defined(S1_IDENTITY)
    words[3] = type;                    /* ADR-005: survives in 0xB4 */
#endif
#if defined(BL_META_ERASE_1K)
    flash_erase_1k(BL_META_ERASE_1K);   /* V003: the 1 KB sector (see port) */
#else
    flash_erase_page(META_FLASH);       /* its own page, nothing else in it */
#endif
    flash_program_page(META_FLASH, words);
}

/* Arm a stage-1 update for stage-0. Written ONLY after the staged image has
 * passed its CRC — until this lands, nothing is pending. */
static void flash_write_ctrl(uint32_t len, uint32_t crc)
{
    uint32_t words[FPAGE_WORDS];
    memset(words, 0xFF, sizeof(words));
    words[0] = CTRL_MAGIC;
    words[1] = APP_BASE_FLASH;    /* staging_addr — the app region */
    words[2] = len;
    words[3] = crc;
    words[4] = APP_BASE_FLASH;    /* app_base — bounds the stage-1 region */
    /* Descriptor CRC over words 0-4 (the 20 bytes as they sit in flash).
     * Stage-0 recomputes this and refuses the update on mismatch, so a
     * corrupt or half-written control block can never drive an erase. */
    words[5] = crc32_buf((const uint8_t *)words, 20);
    flash_erase_page(CTRL_FLASH); /* one page: leaves the metadata alone */
    flash_program_page(CTRL_FLASH, words);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * APP VALIDITY
 * ═══════════════════════════════════════════════════════════════════════════ */

static int app_is_valid(void)
{
    if (META->magic != META_MAGIC)        return 0;
    if (META->app_len == 0)               return 0;
    if (META->app_len > APP_REGION_LEN)   return 0;
    uint32_t crc = crc32_buf((const uint8_t *)APP_BASE_FLASH, META->app_len);
    return (crc == META->app_crc32);
}

#if defined(S1_IDENTITY)
/* The type this module last had installed (ADR-005): metadata word 3; for
 * metadata written by stage-1 <= 1.2.0 (word 3 blank) the installed app's
 * header (DEV-21 apps carry it); else 0. */
static uint8_t known_type(void)
{
    uint32_t t = META->type;
    if (t <= 0xFFU) return (uint8_t)t;
    const volatile app_hdr_t *a = (const volatile app_hdr_t *)(APP_BASE_FLASH + HDR_OFFSET);
    if (a->magic == APP_HDR_MAGIC && a->target == APP_TARGET &&
        a->layout == HDR_LAYOUT && a->type <= 0xFFU)
        return (uint8_t)a->type;
    return 0;
}
#endif

static int stage1_update_pending(void)
{
    return CTRL->magic == CTRL_MAGIC;
}

static uint32_t app_attempts(void)
{
    uint32_t c = APP_ATTEMPT_CELL;
    return ((c & APP_ATTEMPT_MASK) == APP_ATTEMPT_TAG) ? (c & 0xFFU) : 0U;
}

static void jump_to_app(void)
{
    /* Count this attempt. The app clears the cell once it is healthy. */
    APP_ATTEMPT_CELL = APP_ATTEMPT_TAG | (app_attempts() + 1U);

    /* Arm the independent watchdog BEFORE handing over (v1.2.0).
     * Hardening C only works if a broken app produces a WATCHDOG reset — and
     * an app that faults before its own iwdg_init() (wrong link address, early
     * crash) never starts one, so it hung silently and needed SWD (12 Sep 2026,
     * a layout-2 image on a layout-1 buzzer). Now the watchdog is already
     * running when the app starts; if the app never kicks it, the chip resets
     * with IWDGRSTF, stage-1 counts the strike, and after three it parks.
     *
     * Same setting the apps use: LSI ~128 kHz / 64, reload 4095 = ~2.05 s.
     * The app must reach its first kick within that; ours do in < 300 ms
     * (iwdg_init() is the first call after SystemInit, then a short startup
     * cue, then the main loop). PSCR/RLDR stay writable after start, so the
     * app's own iwdg_init() simply re-configures the running watchdog. We wait
     * for the PVU/RVU update flags to clear so that re-configuration is never
     * ignored (a write while an update is pending is dropped); bounded, so a
     * dead LSI can never keep us from booting the app. Cannot be
     * stopped except by reset: an app without a kick is parked after ~6 s —
     * that is the "watchdog mandatory" rule, enforced. */
    IWDG->CTLR = 0x5555;  IWDG->PSCR = BL_IWDG_PSCR;  /* /64                  */
    IWDG->CTLR = 0x5555;  IWDG->RLDR = BL_IWDG_RLDR;  /* ~2 s (port: V003 4095
                                                         at ~128 kHz, X035 1465
                                                         at 46.9 kHz)          */
    IWDG->CTLR = 0xCCCC;                        /* start (LSI starts itself)  */
    for (uint32_t i = 0; i < 20000U && (IWDG->STATR & (IWDG_PVU | IWDG_RVU)); i++);

    __disable_irq();
    RCC->APB1PRSTR |=  RCC_APB1Periph_I2C1;
    RCC->APB1PRSTR &= ~RCC_APB1Periph_I2C1;
    asm volatile("jr %0" :: "r"(APP_BASE_EXEC));
    while (1);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * STATUS LED  (port: V003 PD1/SWIO active-low, X035 PB12 active-low)
 * ═══════════════════════════════════════════════════════════════════════════ */

static void led_init(void)
{
    bl_led_init();
}

static inline void led_set(uint8_t on)
{
    bl_led_set(on);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * I2C SLAVE  (pins from the port: V003 PC1/PC2, X035 PC16/PC17 remapped)
 * ═══════════════════════════════════════════════════════════════════════════ */

static void i2c_slave_init(uint8_t addr)
{
    bl_i2c_pins_init();

    I2C1->CTLR1 |=  I2C_CTLR1_SWRST;
    I2C1->CTLR1 &= ~I2C_CTLR1_SWRST;

    I2C1->CTLR2  = BL_I2C_CTLR2;
    I2C1->CKCFGR = 240;
    I2C1->OADDR1 = ((uint16_t)addr << 1);

    I2C1->CTLR2 |= I2C_CTLR2_ITEVTEN | I2C_CTLR2_ITBUFEN | I2C_CTLR2_ITERREN;
    I2C1->CTLR1 |= I2C_CTLR1_ACK | I2C_CTLR1_PE;

    NVIC_EnableIRQ(I2C1_EV_IRQn);
    NVIC_EnableIRQ(I2C1_ER_IRQn);
}

void I2C1_EV_IRQHandler(void) __attribute__((interrupt));
void I2C1_EV_IRQHandler(void)
{
    uint32_t star1 = I2C1->STAR1;
    uint32_t star2 = I2C1->STAR2;   /* reading STAR2 clears ADDR */

    if (star1 & I2C_STAR1_ADDR) {
        rx_len = 0;
        I2C1->CTLR1 |= I2C_CTLR1_ACK;
        if (star2 & I2C_STAR2_TRA) {              /* master is reading */
            if (version_pending) {
                version_pending = 0;
                tx_buf[0] = BL_PROTOCOL_VERSION;
                tx_buf[1] = S1_VERSION_MAJOR;
                tx_buf[2] = S1_VERSION_MINOR;
                tx_buf[3] = S1_VERSION_PATCH;
                /* 5th byte (v1.2.0): the flash layout this stage-1 runs, straight
                 * from the image header — so the host never has to infer the
                 * layout from the version number. Apps still answer 4 bytes;
                 * only the bootloader's 0xB1 is 5. A pre-1.2.0 stage-1 clocks
                 * out 0x00 here (TXE pads past tx_len), so 0 = "did not say". */
                tx_buf[4] = (uint8_t)stage1_hdr.layout;
                tx_len    = 5;
#if defined(S1_IDENTITY)
            } else if (id_pending) {
                /* ADR-005: the same 10 bytes an app sends at 0x7F during
                 * enumeration, with the type remembered across ERASE. */
                id_pending = 0;
                for (uint8_t i = 0; i < 8; i++) tx_buf[i] = UID_ADDR[i];
                tx_buf[8] = mod_type;
                tx_buf[9] = crc8(tx_buf, 9);
                tx_len    = 10;
#endif
            } else if (uid_pending) {
                /* Same 8 bytes, same order, as the app's enumeration reply —
                 * so the host can match a module parked here to the type it
                 * enumerated as, and push the right application. */
                uid_pending = 0;
                for (uint8_t i = 0; i < 8; i++) tx_buf[i] = UID_ADDR[i];
                tx_len = 8;
            } else {
                tx_buf[0] = bl_state;
                tx_buf[1] = last_error;
                tx_len    = 2;
            }
            tx_idx      = 1;
            I2C1->DATAR = tx_buf[0];
        }
        return;
    }

    if (star1 & I2C_STAR1_RXNE) {
        uint8_t b = (uint8_t)I2C1->DATAR;
        if (rx_len < RX_BUF_SIZE) rx_buf[rx_len++] = b;
        return;
    }

    if (star1 & I2C_STAR1_TXE) {
        I2C1->DATAR = (tx_idx < tx_len) ? tx_buf[tx_idx++] : 0x00;
        return;
    }

    if (star1 & I2C_STAR1_STOPF) {
        I2C1->CTLR1 |= I2C_CTLR1_PE;   /* clears STOPF */

        if (rx_len >= 1) {
            switch (rx_buf[0]) {
            case CMD_ERASE:
                bl_state = ST_BUSY; pend_erase = 1;
                break;
            case CMD_WRITE_CHUNK:
                if (rx_len == 3 + PAGE_BYTES) { bl_state = ST_BUSY; pend_write = 1; }
                else { bl_state = ST_ERROR; last_error = 1; }
                break;
            case CMD_VERIFY:
                if (rx_len == 1 + 8) { bl_state = ST_BUSY; pend_verify = 1; }
                else { bl_state = ST_ERROR; last_error = 2; }
                break;
            case CMD_VERIFY_STAGE1:
                if (rx_len == 1 + 8) { bl_state = ST_BUSY; pend_vs1 = 1; }
                else { bl_state = ST_ERROR; last_error = 2; }
                break;
            case CMD_BOOT:
                pend_boot = 1;
                break;
            case CMD_GET_VERSION:
                version_pending = 1;
                break;
            case CMD_GET_UID:
                uid_pending = 1;
                break;
#if defined(S1_IDENTITY)
            case CMD_GET_ID:
                id_pending = 1;     /* latched here, never via the main loop */
                break;
#endif
            default:
                break;
            }
        }
        I2C1->CTLR1 |= I2C_CTLR1_ACK;
        return;
    }
}

void I2C1_ER_IRQHandler(void) __attribute__((interrupt));
void I2C1_ER_IRQHandler(void)
{
    I2C1->STAR1 &= ~(I2C_STAR1_BERR | I2C_STAR1_ARLO |
                     I2C_STAR1_AF   | I2C_STAR1_OVR);
    I2C1->CTLR1 |= I2C_CTLR1_ACK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * COMMAND PROCESSING  (main loop; flash ops keep state = BUSY)
 * ═══════════════════════════════════════════════════════════════════════════ */

#if FPAGE_BYTES == PAGE_BYTES
/* One chunk = one flash page (V003): program it straight away. */
static void do_write_chunk(void)
{
    uint32_t offset = ((uint32_t)rx_buf[1] << 8) | rx_buf[2];
    if (offset + PAGE_BYTES > APP_REGION_LEN) {
        bl_state = ST_ERROR; last_error = 3; return;
    }
    uint32_t words[PAGE_WORDS];
    memcpy(words, (const void *)&rx_buf[3], PAGE_BYTES);
    flash_program_page(APP_BASE_FLASH + offset, words);
    bl_state = ST_READY;
}
static inline void page_flush(void) { }
static inline void page_forget(void) { }
#else
/* The flash page is bigger than a chunk (X035: 256 B = 4 chunks). Chunks are
 * collected in a RAM page buffer and the page is programmed ONCE, when the
 * chunk that ends it arrives, when a chunk for another page arrives, or at
 * VERIFY / VERIFY_STAGE1 (the image's last, partial page). The host sends
 * chunks in ascending order, so every page is programmed exactly once onto
 * erased flash; gaps stay 0xFF, the erased value. Nothing about the protocol
 * changes: the brain sends the same 64-byte WRITE_CHUNKs to every module. */
#define NO_PAGE 0xFFFFFFFFU
static uint32_t page_buf[FPAGE_WORDS];
static uint32_t page_off = NO_PAGE;     /* app-relative offset of the buffered page */

static void page_flush(void)
{
    if (page_off != NO_PAGE) {
        flash_program_page(APP_BASE_FLASH + page_off, page_buf);
        page_off = NO_PAGE;
    }
}
static void page_forget(void) { page_off = NO_PAGE; }   /* ERASE: drop it */

static void do_write_chunk(void)
{
    uint32_t offset = ((uint32_t)rx_buf[1] << 8) | rx_buf[2];
    if (offset + PAGE_BYTES > APP_REGION_LEN || (offset & (PAGE_BYTES - 1U))) {
        bl_state = ST_ERROR; last_error = 3; return;
    }
    uint32_t page = offset & ~(FPAGE_BYTES - 1U);
    if (page != page_off) {
        page_flush();
        memset(page_buf, 0xFF, sizeof(page_buf));
        page_off = page;
    }
    memcpy((uint8_t *)page_buf + (offset - page), (const void *)&rx_buf[3], PAGE_BYTES);
    if (offset - page == FPAGE_BYTES - PAGE_BYTES) page_flush();   /* page complete */
    bl_state = ST_READY;
}
#endif

/* ERASE: the erase loop wipes the whole app region, the control block and the
 * metadata page (APP_ERASE_LEN runs to the end of flash, on purpose).
 * S1_IDENTITY (DEV-22): the module type is in RAM (mod_type), so afterwards
 * program ONLY the type word back into the blank metadata page. The magic stays
 * 0xFFFFFFFF, so app_is_valid() is false until VERIFY: a half-loaded image
 * never boots. */
static void do_erase(void)
{
    page_forget();
    flash_erase_app();
#if defined(S1_IDENTITY)
    if (mod_type) {
        uint32_t words[FPAGE_WORDS];
        memset(words, 0xFF, sizeof(words));
        words[3] = mod_type;
        flash_program_page(META_FLASH, words);
    }
    xfer     = 1;
#endif
    bl_state = ST_READY;
}

/* Shared by VERIFY and VERIFY_STAGE1: both CRC the staging area. */
static int staged_crc_ok(uint32_t *len_out, uint32_t max_len)
{
    page_flush();                   /* X035: the last, partial page */
    uint32_t len = (uint32_t)rx_buf[1] | ((uint32_t)rx_buf[2] << 8) |
                   ((uint32_t)rx_buf[3] << 16) | ((uint32_t)rx_buf[4] << 24);
    uint32_t crc = (uint32_t)rx_buf[5] | ((uint32_t)rx_buf[6] << 8) |
                   ((uint32_t)rx_buf[7] << 16) | ((uint32_t)rx_buf[8] << 24);

    if (len == 0 || len > max_len) { bl_state = ST_ERROR; last_error = 4; return 0; }

    if (crc32_buf((const uint8_t *)APP_BASE_FLASH, len) != crc) {
        bl_state = ST_ERROR; last_error = 5; return 0;
    }
    *len_out = len;
    return 1;
}

static void do_verify(void)
{
    uint32_t len;
    if (!staged_crc_ok(&len, APP_REGION_LEN)) return;

    /* Chip-family guard (DEV-124): the CRC proves the bytes arrived as sent,
     * not that they are an app for THIS chip and flash layout. No metadata is
     * written for a foreign image, so it is never booted; the module stays in
     * flash mode and the host can push the right one. */
    const volatile app_hdr_t *a =
        (const volatile app_hdr_t *)(APP_BASE_FLASH + HDR_OFFSET);
#if defined(BL_TARGET)
    /* X035: the header is mandatory. */
    if (len < HDR_OFFSET + APP_HDR_LEN || a->magic != APP_HDR_MAGIC ||
        a->target != APP_TARGET || a->layout != HDR_LAYOUT) {
        bl_state = ST_ERROR; last_error = ERR_WRONG_APP; return;
    }
#else
    /* V003 (DEV-21): optional; a header for another chip or layout is refused. */
    int has_hdr = (len >= HDR_OFFSET + APP_HDR_LEN) && a->magic == APP_HDR_MAGIC;
    if (has_hdr && (a->target != APP_TARGET || a->layout != HDR_LAYOUT)) {
        bl_state = ST_ERROR; last_error = ERR_WRONG_APP; return;
    }
#endif

#if defined(S1_IDENTITY)
    uint8_t type = 0;                     /* V003 app without a header: type 0 */
    if (has_hdr && a->type <= 0xFFU) type = (uint8_t)a->type;
#endif

    uint32_t crc = (uint32_t)rx_buf[5] | ((uint32_t)rx_buf[6] << 8) |
                   ((uint32_t)rx_buf[7] << 16) | ((uint32_t)rx_buf[8] << 24);
#if defined(S1_IDENTITY)
    flash_write_meta(len, crc, type);
    mod_type = type;
    xfer     = 0;
#else
    flash_write_meta(len, crc);
#endif
    APP_ATTEMPT_CELL = 0;         /* a freshly installed app gets a clean slate */
    bl_state = ST_READY;
}

/* Arm a stage-1 self-update. The staged image must fit the stage-1 region,
 * which is bounded by the application base. */
static void do_verify_stage1(void)
{
    uint32_t len;
    if (!staged_crc_ok(&len, STAGE1_REGION_LEN)) return;

    /* CRC matched — so the host sent what it meant to. Now: is it actually a
     * stage-1 for THIS layout? Read the header at the fixed offset. */
    const volatile stage1_hdr_t *h =
        (const volatile stage1_hdr_t *)(APP_BASE_FLASH + HDR_OFFSET);
    if (len < HDR_OFFSET + sizeof(stage1_hdr_t) ||
        h->magic  != HDR_MAGIC ||
        h->base   != 0x00000400U ||
#if defined(BL_TARGET)
        h->target != BL_TARGET ||
#endif
        h->layout != HDR_LAYOUT) {
        bl_state = ST_ERROR; last_error = ERR_NOT_STAGE1; return;
    }

    uint32_t crc = (uint32_t)rx_buf[5] | ((uint32_t)rx_buf[6] << 8) |
                   ((uint32_t)rx_buf[7] << 16) | ((uint32_t)rx_buf[8] << 24);
    flash_write_ctrl(len, crc);
    bl_state = ST_READY;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * MAIN
 * ═══════════════════════════════════════════════════════════════════════════ */

int main(void)
{
    SystemInit();

    uint32_t magic = BL_MAGIC_CELL;
    BL_MAGIC_CELL  = 0;                   /* consume the handoff flag */

    /* Hardening C: the attempt series only continues across watchdog resets.
     * Read the cause, clear the flags so the next boot sees only its own. */
    uint32_t cause = RCC->RSTSCKR;
#if !BL_RESET_FLAGS_FOR_APP
    RCC->RSTSCKR   = cause | RCC_RMVF;
#endif
    /* (X035: the flags stay for the app, which clears them at every start —
     *  so an IWDG flag here is always from the reset that just happened.) */
    if (!(cause & RCC_IWDGRSTF))
        APP_ATTEMPT_CELL = 0;             /* not a crash: fresh series */

    uint8_t app_unhealthy = 0;
    if (magic != BL_MAGIC_ENTER && app_is_valid()) {
        if (app_attempts() < APP_MAX_ATTEMPTS)
            jump_to_app();                /* never returns */
        /* Valid app, but it has crashed its way back here APP_MAX_ATTEMPTS
         * times without ever clearing the counter. Stop booting it: park in
         * flash mode and say why, so the host can push a good image. */
        app_unhealthy = 1;
    }

    /* ── FLASH MODE ── */
#if BL_RESET_FLAGS_FOR_APP
    /* Staying here: clear the flags now, so an app installed later starts as a
     * WARM start — the Pico is running from the buck by then and must not be
     * rebooted by the app's cold-start PD sequence (port_ch32x035.h). */
    RCC->RSTSCKR = cause | RCC_RMVF;
#endif
    flash_unlock();
#if defined(S1_IDENTITY)
    mod_type = known_type();
#endif
#if !defined(BL_SWD_WINDOW_TICKS)
    led_init();                           /* V3 ports: only after the SWD window */
#endif
    i2c_slave_init(BL_I2C_ADDR);
    bl_state = ST_IDLE;
    if (app_unhealthy) {
        /* Visible on the first READ_STATUS. Any command clears it, so a normal
         * ERASE -> WRITE -> VERIFY -> BOOT proceeds unhindered. */
        bl_state = ST_ERROR; last_error = ERR_APP_UNHEALTHY;
    }

    __enable_irq();

#if defined(BL_TARGET)
    uint32_t led_tick = 0;                /* X035: as released in 1.0.0 */
#else
    uint32_t led_tick = SysTick->CNT;     /* V003: the SWD window starts now */
#endif
#if defined(BL_SWD_WINDOW_TICKS)
    uint8_t  led_live = 0;                /* 0 = still in the SWD window */
    uint8_t  slot     = 0;
#else
    uint8_t  led_on   = 0;
#endif

    while (1)
    {
        if (pend_erase)  { pend_erase = 0; do_erase(); }
        if (pend_write)  { pend_write = 0; do_write_chunk(); }
        if (pend_verify) { pend_verify = 0; do_verify(); }
        if (pend_vs1)    { pend_vs1 = 0; do_verify_stage1(); }
        if (pend_boot)   {
            pend_boot = 0;
            /* A pending stage-1 update outranks booting the app — the app region
             * holds the staged image anyway. Reset so stage-0 installs it. */
            if (stage1_update_pending()) { Delay_Ms(5); NVIC_SystemReset(); }
            else if (app_is_valid())     { Delay_Ms(5); jump_to_app(); }
            else { bl_state = ST_ERROR; last_error = 6; }
        }

        uint32_t now = SysTick->CNT;
#if defined(BL_SWD_WINDOW_TICKS)
        /* Flashing Interface V3 (DEV-22). First ~2 s: PD1 untouched, SDI live,
         * a plain SWD connect works. Then SDI off and per-state LED patterns
         * over a 2 s frame of 20 x 100 ms slots (bit n = slot n on):
         *   error / parked (state 3)  fast blink 5 Hz
         *   transfer since ERASE      slow pulse 1 Hz
         *   waiting, no valid app     double blink every 2 s
         * The I2C status at 0x7E stays the authoritative channel. */
        if (!led_live) {
            if ((uint32_t)(now - led_tick) > BL_SWD_WINDOW_TICKS) {
                bl_sdi_disable();
                led_init();
                led_live = 1;
                led_tick = now;
            }
        } else if ((uint32_t)(now - led_tick) >= BL_LED_SLOT_TICKS) {
            led_tick += BL_LED_SLOT_TICKS;
            if (++slot >= 20) slot = 0;
            uint32_t pat = (bl_state == ST_ERROR) ? 0x55555U
                         : xfer                   ? 0x07C1FU
                         :                          0x00005U;
            led_set((pat >> slot) & 1U);
        }
#else
        if ((uint32_t)(now - led_tick) > BL_LED_TICKS) {
            led_tick = now;
            led_on  ^= 1;
            led_set(led_on);
        }
#endif
    }
}
