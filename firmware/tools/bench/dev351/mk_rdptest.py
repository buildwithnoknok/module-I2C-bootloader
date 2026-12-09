# SPDX-FileCopyrightText: 2026 noknok (Christopher Houben)
# SPDX-License-Identifier: MIT
# Builds the DEV-351 test app source from the released Buzzer 3.6.0 source: adds 3 test commands.
#   0xE0            REPORT   next read returns 28 bytes (see build_report)
#   0xE1 gh gl      CLEAR    erase option bytes, wait gap ms, reprogram RDPR=5AA5 + saved USER/DATA/WRPR
#   0xE2 gh gl      SET      same but RDPR = 00FF (protected)
import sys
src = open(sys.argv[1]).read()
def rep(a, b, n=1):
    global src
    assert src.count(a) == n, (a, src.count(a))
    src = src.replace(a, b)

rep("#define TX_BUF_SIZE 10", "#define TX_BUF_SIZE 32")
rep("#define FW_VERSION_MAJOR 3\n#define FW_VERSION_MINOR 6\n#define FW_VERSION_PATCH 0",
    "#define FW_VERSION_MAJOR 9\n#define FW_VERSION_MINOR 9\n#define FW_VERSION_PATCH 1")
rep("static volatile uint8_t     id_pending = 0;",
    "static volatile uint8_t     rpt_pending = 0;\nstatic volatile uint8_t     id_pending = 0;")
# ISR: read path + write latch
rep("            else if (id_pending) {",
    "            else if (rpt_pending) { rpt_pending = 0; tx_len = 28; tx_idx = 1; I2C1->DATAR = tx_buf[0]; }\n            else if (id_pending) {")
# the report is built by process_command; its reads must not rebuild tx_buf. Mark it ready:
code = r'''
/* ===== DEV-351 TEST CODE (bench only, never shipped) ===== */
static uint8_t  t_op_stage = 0, t_op_err = 0;
static uint32_t crc32_range(uint32_t a, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < n; i++) {
        c ^= *(volatile const uint8_t *)(a + i);
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}
static void put32(int o, uint32_t v) { for (int i = 0; i < 4; i++) tx_buf[o + i] = (uint8_t)(v >> (8 * i)); }
static void put16(int o, uint16_t v) { tx_buf[o] = (uint8_t)v; tx_buf[o + 1] = (uint8_t)(v >> 8); }
/* 28 bytes: 0 OBR(4) 4 RDPR 6 USER 8 DATA0 10 DATA1 12 WRPR0 14 WRPR1 (u16 each, raw halfwords at 0x1FFFF800)
 *           16 crc32(0x0000..0x03FF stage-0) 20 crc32(0x0400..0x13FF stage-1) 24 STATR 25 op_stage 26 op_err 27 0xE0 */
static void build_report(void)
{
    put32(0, FLASH->OBR);
    put16(4, OB->RDPR); put16(6, OB->USER); put16(8, OB->Data0); put16(10, OB->Data1);
    put16(12, OB->WRPR0); put16(14, OB->WRPR1);
    put32(16, crc32_range(0x00000000u, 0x400)); iwdg_kick();
    put32(20, crc32_range(0x00000400u, 0x1000)); iwdg_kick();
    tx_buf[24] = (uint8_t)FLASH->STATR; tx_buf[25] = t_op_stage; tx_buf[26] = t_op_err; tx_buf[27] = 0xE0;
    tx_len = 28; tx_idx = 0;
}
static int fl_wait(void)
{
    uint32_t t = 0;
    while (FLASH->STATR & FLASH_STATR_BSY) { if (++t > 2000000u) return 1; iwdg_kick(); }
    uint32_t s = FLASH->STATR;
    FLASH->STATR = FLASH_STATR_EOP;
    return (s & FLASH_STATR_WRPRTERR) ? 2 : 0;
}
static void delay_ms_kick(uint32_t ms)
{
    uint32_t t0 = ms_tick;
    while ((ms_tick - t0) < ms) iwdg_kick();
}
/* Erase option bytes, wait gap_ms, then program them back with RDPR = want. */
static void ob_rewrite(uint16_t want_rdpr, uint32_t gap_ms)
{
    uint16_t usr = OB->USER, d0 = OB->Data0, d1 = OB->Data1, w0 = OB->WRPR0, w1 = OB->WRPR1;
    t_op_stage = 1; t_op_err = 0;
    FLASH->KEYR = 0x45670123; FLASH->KEYR = 0xCDEF89AB;
    FLASH->OBKEYR = 0x45670123; FLASH->OBKEYR = 0xCDEF89AB;
    FLASH->CTLR |= FLASH_CTLR_OPTWRE;
    FLASH->CTLR |= FLASH_CTLR_OPTER; FLASH->CTLR |= FLASH_CTLR_STRT;
    t_op_err |= fl_wait();
    FLASH->CTLR &= ~FLASH_CTLR_OPTER;
    t_op_stage = 2;                       /* erased: option bytes blank right now */
    if (gap_ms) delay_ms_kick(gap_ms);
    t_op_stage = 3;
    FLASH->CTLR |= FLASH_CTLR_OPTPG;
    OB->RDPR = want_rdpr;  t_op_err |= (fl_wait() << 2);
    OB->USER = usr;        t_op_err |= (fl_wait() << 4);
    OB->Data0 = d0;        t_op_err |= (fl_wait() << 6);
    OB->Data1 = d1;        fl_wait();
    OB->WRPR0 = w0;        fl_wait();
    OB->WRPR1 = w1;        fl_wait();
    FLASH->CTLR &= ~FLASH_CTLR_OPTPG;
    FLASH->CTLR &= ~FLASH_CTLR_OPTWRE;
    FLASH->CTLR |= FLASH_CTLR_LOCK;
    t_op_stage = 4;                       /* done */
}
/* ===== end test code ===== */

static void process_command(void)
{
'''
rep("\nstatic void process_command(void)\n{\n", code)
rep("    else if (cmd == CMD_ENTER_BOOTLOADER)\n    {",
    "    else if (cmd == 0xE0) { build_report(); rpt_pending = 1; }\n"
    "    else if (cmd == 0xE1 && rx_len >= 3) ob_rewrite(0x5AA5, ((uint32_t)rx_buf[1] << 8) | rx_buf[2]);\n"
    "    else if (cmd == 0xE2 && rx_len >= 3) ob_rewrite(0x00FF, ((uint32_t)rx_buf[1] << 8) | rx_buf[2]);\n"
    "    else if (cmd == 0xE3 && rx_len >= 3 && !(FLASH->OBR & FLASH_OBR_RDPRT)) ob_restore_default();\n"
    "    else if (cmd == CMD_ENTER_BOOTLOADER)\n    {")
# 0xE3: write the known-good option bytes (a55a f708 ff00 ff00 ff00 ff00) - ONLY when the chip is unprotected
rep("/* ===== end test code ===== */",
    "static void ob_restore_default(void)\n{\n"
    "    FLASH->KEYR = 0x45670123; FLASH->KEYR = 0xCDEF89AB;\n"
    "    FLASH->OBKEYR = 0x45670123; FLASH->OBKEYR = 0xCDEF89AB;\n"
    "    FLASH->CTLR |= FLASH_CTLR_OPTWRE;\n"
    "    FLASH->CTLR |= FLASH_CTLR_OPTER; FLASH->CTLR |= FLASH_CTLR_STRT; t_op_err = fl_wait();\n"
    "    FLASH->CTLR &= ~FLASH_CTLR_OPTER; FLASH->CTLR |= FLASH_CTLR_OPTPG;\n"
    "    OB->RDPR = 0x5AA5; fl_wait(); OB->USER = 0x08F7; fl_wait(); OB->Data0 = 0x00FF; fl_wait();\n"
    "    OB->Data1 = 0x00FF; fl_wait(); OB->WRPR0 = 0x00FF; fl_wait(); OB->WRPR1 = 0x00FF; fl_wait();\n"
    "    FLASH->CTLR &= ~FLASH_CTLR_OPTPG; FLASH->CTLR &= ~FLASH_CTLR_OPTWRE; FLASH->CTLR |= FLASH_CTLR_LOCK;\n"
    "    t_op_stage = 5;\n}\n/* ===== end test code ===== */")
open(sys.argv[2], "w").write(src)
