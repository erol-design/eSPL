/* SPDX-License-Identifier: MIT */
/* CRC_Polynomials: one CRC unit, three standards. Computes CRC-8 (SMBus PEC), CRC-16/MODBUS and
 * CRC-16/CCITT-FALSE of the ASCII string 123456789 and compares each with its published check
 * value (Greg Cook CRC catalogue).
 *
 *   CRC-8          poly 0x07,   init 0x00,   no reflection,   check 0xF4
 *   CRC-16/MODBUS  poly 0x8005, init 0xFFFF, in + out reflect, check 0x4B37
 *   CRC-16/CCITT   poly 0x1021, init 0xFFFF, no reflection,   check 0x29B1
 *
 * Shows: CRC_Config switches polynomial size, init value and bit reversal between computations
 * (each CRC_Config also restarts from init); CRC_GetResult masks the result to the polynomial
 * size. None of the three needs a final XOR (the unit has none; see Basic/ex_crc.c for CRC-32). */
#include "ex_board.h"

typedef struct
{
    const char *name;
    uint32_t polysize;
    uint32_t polynomial;
    uint32_t init;
    uint32_t rev_in;
    uint8_t rev_out;
    uint32_t check;
} CrcCase;

static uint8_t RunCase(const CrcCase *c)
{
    static const char text[] = "123456789";
    CRC_ConfigTypeDef cfg;
    uint32_t crc = 0U;
    uint32_t i;

    cfg.polysize = c->polysize;
    cfg.polynomial = c->polynomial;
    cfg.init = c->init;
    cfg.rev_in = c->rev_in;
    cfg.rev_out = c->rev_out;
    EX_CHECK(CRC_Config(&cfg));
    for (i = 0U; text[i] != '\0'; i++)
    {
        EX_CHECK(CRC_Feed8((uint8_t)text[i]));
    }
    EX_CHECK(CRC_GetResult(&crc));

    Ex_Print(c->name);
    Ex_Print(" = ");
    Ex_PrintHex(crc);
    Ex_Print((crc == c->check) ? "  OK\r\n" : "  FAILED\r\n");
    return (crc == c->check) ? 1U : 0U;
}

int main(void)
{
    static const CrcCase cases[] = {
        {"CRC-8        ", (uint32_t)CRC_POLYSIZE_8, 0x07UL, 0x00UL, (uint32_t)CRC_REV_IN_NONE, 0U,
         0xF4UL},
        {"CRC-16/MODBUS", (uint32_t)CRC_POLYSIZE_16, 0x8005UL, 0xFFFFUL, (uint32_t)CRC_REV_IN_BYTE,
         1U, 0x4B37UL},
        {"CRC-16/CCITT ", (uint32_t)CRC_POLYSIZE_16, 0x1021UL, 0xFFFFUL, (uint32_t)CRC_REV_IN_NONE,
         0U, 0x29B1UL},
    };
    uint8_t all_ok = 1U;
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nCRC_Polynomials: three CRC standards of 123456789\r\n");
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_CRC));

    for (i = 0U; i < (sizeof(cases) / sizeof(cases[0])); i++)
    {
        if (RunCase(&cases[i]) == 0U)
        {
            all_ok = 0U;
        }
    }

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = all OK, fast blink = a check failed */
        Ex_DelayMs((all_ok != 0U) ? 1000U : 100U);
    }
}
