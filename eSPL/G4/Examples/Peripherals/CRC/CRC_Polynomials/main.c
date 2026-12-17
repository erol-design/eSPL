/* SPDX-License-Identifier: MIT */
/* CRC_Polynomials: one CRC unit, six catalogue algorithms. Each algorithm computes the CRC of the
 * ASCII string "123456789" and is compared twice: with its published check value (Greg Cook CRC
 * catalogue) and with a bitwise software model of the same parameters.
 *
 *   name                width  poly        init        refin/refout  xorout      check
 *   CRC-8/SMBUS            8   0x07        0x00        no            0x00        0xF4
 *   CRC-8/MAXIM            8   0x31        0x00        yes           0x00        0xA1
 *   CRC-16/MODBUS         16   0x8005      0xFFFF      yes           0x0000      0x4B37
 *   CRC-16/CCITT-FALSE    16   0x1021      0xFFFF      no            0x0000      0x29B1
 *   CRC-32/ISO-HDLC       32   0x04C11DB7  0xFFFFFFFF  yes           0xFFFFFFFF  0xCBF43926
 *   CRC-32/MPEG-2         32   0x04C11DB7  0xFFFFFFFF  no            0x00000000  0x0376E6E7
 *
 * "refin" maps to CRC_REV_IN_BYTE (each input byte bit-reversed), "refout" to rev_out = 1 (the
 * whole result bit-reversed). The unit has no final XOR: xorout is applied in software after
 * CRC_GetResult (driver caller duty). Finally CRC-32/ISO-HDLC is computed again with 32-bit
 * feeds: the unit processes a 32-bit DR write from bit 31 down, so the first byte of the stream
 * goes into bits 31:24 ("1234" -> 0x31323334); REV_IN_BYTE still reverses each byte in place, so
 * two Feed32 plus one Feed8 for the ninth byte give the same CRC as nine Feed8 (a third of the bus
 * writes for long buffers).
 *
 * Shows: AHB clock first (RCC_EnablePeriphClock); CRC_Config switches polynomial size, init and
 * reversal between computations and restarts from init; CRC_GetResult masks to the polynomial
 * size; final XOR in software; byte order of word feeds; CRC_Reset to restart with the same
 * configuration. A mismatch prints FAIL and stops (Ex_Fatal). */
#include "ex_board.h"

typedef struct
{
    const char *name;
    uint32_t width; /* 8, 16 or 32 */
    uint32_t polysize;
    uint32_t polynomial;
    uint32_t init;
    uint32_t reflect; /* 1: refin and refout (all catalogue entries here reflect both or none) */
    uint32_t xorout;
    uint32_t check; /* catalogue check value of "123456789" */
} CrcCase;

static const uint8_t s_text[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};

static uint32_t Reflect(uint32_t value, uint32_t bits)
{
    uint32_t out = 0U;
    uint32_t i;

    for (i = 0U; i < bits; i++)
    {
        out = (out << 1U) | ((value >> i) & 1U);
    }
    return out;
}

/* Bitwise software model (Rocksoft parameter set), independent of the hardware unit. */
static uint32_t CrcSoftware(const CrcCase *c, const uint8_t *data, uint32_t length)
{
    const uint32_t top = 1UL << (c->width - 1U);
    const uint32_t mask = (c->width == 32U) ? 0xFFFFFFFFUL : ((1UL << c->width) - 1UL);
    uint32_t crc = c->init;
    uint32_t i;
    uint32_t b;

    for (i = 0U; i < length; i++)
    {
        uint32_t byte = (c->reflect != 0U) ? Reflect(data[i], 8U) : (uint32_t)data[i];

        crc ^= byte << (c->width - 8U);
        for (b = 0U; b < 8U; b++)
        {
            crc = ((crc & top) != 0U) ? ((crc << 1U) ^ c->polynomial) : (crc << 1U);
        }
        crc &= mask;
    }
    if (c->reflect != 0U)
    {
        crc = Reflect(crc, c->width);
    }
    return (crc ^ c->xorout) & mask;
}

static void ConfigCase(const CrcCase *c)
{
    CRC_ConfigTypeDef cfg;

    cfg.polysize = c->polysize;
    cfg.polynomial = c->polynomial;
    cfg.init = c->init;
    cfg.rev_in = (c->reflect != 0U) ? CRC_REV_IN_BYTE : CRC_REV_IN_NONE;
    cfg.rev_out = c->reflect;
    EX_CHECK(CRC_Config(&cfg)); /* also restarts from init */
}

static void Report(const char *name, uint32_t hw, uint32_t check, uint32_t sw)
{
    Ex_Print(name);
    Ex_Print(" = ");
    Ex_PrintHex(hw);
    Ex_Print(" (check ");
    Ex_PrintHex(check);
    Ex_Print(", software ");
    Ex_PrintHex(sw);
    if ((hw != check) || (sw != check))
    {
        Ex_Print(")  FAIL\r\n");
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    Ex_Print(")  PASS\r\n");
}

static void RunBytes(const CrcCase *c)
{
    uint32_t crc = 0U;
    uint32_t i;

    ConfigCase(c);
    for (i = 0U; i < sizeof(s_text); i++)
    {
        EX_CHECK(CRC_Feed8(s_text[i]));
    }
    EX_CHECK(CRC_GetResult(&crc));
    crc ^= c->xorout; /* the unit has no final XOR */
    Report(c->name, crc, c->check, CrcSoftware(c, s_text, sizeof(s_text)));
}

/* Word feeds: first stream byte in bits 31:24 of each word. */
static uint32_t FeedWords(const CrcCase *c)
{
    uint32_t crc = 0U;
    uint32_t word0 = ((uint32_t)s_text[0] << 24U) | ((uint32_t)s_text[1] << 16U) |
                     ((uint32_t)s_text[2] << 8U) | (uint32_t)s_text[3];
    uint32_t word1 = ((uint32_t)s_text[4] << 24U) | ((uint32_t)s_text[5] << 16U) |
                     ((uint32_t)s_text[6] << 8U) | (uint32_t)s_text[7];

    EX_CHECK(CRC_Feed32(word0));
    EX_CHECK(CRC_Feed32(word1));
    EX_CHECK(CRC_Feed8(s_text[8])); /* the access size selects the width of this step */
    EX_CHECK(CRC_GetResult(&crc));
    return crc ^ c->xorout;
}

static void RunWords(const CrcCase *c)
{
    uint32_t sw = CrcSoftware(c, s_text, sizeof(s_text));

    ConfigCase(c);
    Report("CRC-32/ISO-HDLC Feed32 x2 + Feed8 ", FeedWords(c), c->check, sw);
    /* Same configuration again: CRC_Reset only reloads DR from INIT (no new CRC_Config). */
    EX_CHECK(CRC_Reset());
    Report("same after CRC_Reset              ", FeedWords(c), c->check, sw);
}

int main(void)
{
    static const CrcCase cases[6] = {
        {"CRC-8/SMBUS       ", 8U, CRC_POLYSIZE_8, 0x07UL, 0x00UL, 0U, 0x00UL, 0xF4UL},
        {"CRC-8/MAXIM       ", 8U, CRC_POLYSIZE_8, 0x31UL, 0x00UL, 1U, 0x00UL, 0xA1UL},
        {"CRC-16/MODBUS     ", 16U, CRC_POLYSIZE_16, 0x8005UL, 0xFFFFUL, 1U, 0x0000UL, 0x4B37UL},
        {"CRC-16/CCITT-FALSE", 16U, CRC_POLYSIZE_16, 0x1021UL, 0xFFFFUL, 0U, 0x0000UL, 0x29B1UL},
        {"CRC-32/ISO-HDLC   ", 32U, CRC_POLYSIZE_32, 0x04C11DB7UL, 0xFFFFFFFFUL, 1U, 0xFFFFFFFFUL,
         0xCBF43926UL},
        {"CRC-32/MPEG-2     ", 32U, CRC_POLYSIZE_32, 0x04C11DB7UL, 0xFFFFFFFFUL, 0U, 0x00000000UL,
         0x0376E6E7UL},
    };
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nCRC_Polynomials: six CRC algorithms of \"123456789\"\r\n");
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_CRC)); /* caller duty: AHB clock before any call */

    for (i = 0U; i < (sizeof(cases) / sizeof(cases[0])); i++)
    {
        RunBytes(&cases[i]);
    }
    RunWords(&cases[4]); /* CRC-32/ISO-HDLC */
    Ex_Print("all PASS\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink: every check passed (a FAIL stops in Ex_Fatal) */
        Ex_DelayMs(1000U);
    }
}
