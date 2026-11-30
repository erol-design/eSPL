/* CRC calculation unit driver (Docs/v0.4B_CRC_WDG_CONTRACT.md, RM0433 Rev 9 section 21).
 * No static state, no waits. Register logic derived from RM0433 (the G4 CRC driver was the
 * structural model only). Every validation is SPL_REQUIRE (FULL only); the driver has no result
 * check (the unit has no status flags). All validations happen before the first register write.
 * The accumulation register CRC_DR is written by exactly one store per feed call, with the
 * width of the data (RM0433 21.4.1: narrow accesses to CRC_DR are the only narrow accesses this
 * library makes; the address is the register address, offset 0, naturally aligned). */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_crc.h"

#define CRC_POLYSIZE_MAX 3U
#define CRC_REV_IN_MAX 3U
#define CRC_REV_OUT_MAX 1U
#define CRC_CR_CONFIG (CRC_CR_REV_OUT | CRC_CR_REV_IN | CRC_CR_POLYSIZE)

/* Pure helpers (Tools/pure_checks.txt): arithmetic or plain register reads, no side effect. */

/* RCC_AHB4ENR.CRCEN (RM0433 8.7.43). */
static uint32_t Crc_ClockOn(void)
{
    return ((RCC->AHB4ENR & RCC_AHB4ENR_CRCEN) != 0U) ? 1U : 0U;
}

/* Value mask of a polynomial size code (RM0433 21.4.3); a code above 3 maps to 32 bit and is
 * rejected by the caller's own PARAM check. */
static uint32_t Crc_SizeMask(uint32_t polysize)
{
    uint32_t mask = 0xFFFFFFFFU;

    if (polysize == CRC_POLYSIZE_16)
    {
        mask = 0xFFFFU;
    }
    else if (polysize == CRC_POLYSIZE_8)
    {
        mask = 0xFFU;
    }
    else if (polysize == CRC_POLYSIZE_7)
    {
        mask = 0x7FU;
    }
    else
    {
        /* CRC_POLYSIZE_32 */
    }
    return mask;
}

SPL_Status CRC_Init(const CRC_InitTypeDef *cfg)
{
    uint32_t cr;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->polysize <= CRC_POLYSIZE_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->rev_in <= CRC_REV_IN_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->rev_out <= CRC_REV_OUT_MAX, SPL_ERR_PARAM);
    /* RM0433 21.3.3: even polynomials are not supported. */
    SPL_REQUIRE((cfg->polynomial & 1U) != 0U, SPL_ERR_PARAM);
    /* Library rule (no silent truncation): bits above the polynomial size are rejected. */
    SPL_REQUIRE((cfg->polynomial & ~Crc_SizeMask(cfg->polysize)) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->init & ~Crc_SizeMask(cfg->polysize)) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Crc_ClockOn() != 0U, SPL_ERR_STATE);
    /* RM0433 21.3.3: the application resets or reads DR before changing the polynomial. */
    (void)CRC->DR;
    CRC->POL = cfg->polynomial;
    cr = (cfg->polysize << CRC_CR_POLYSIZE_Pos) | (cfg->rev_in << CRC_CR_REV_IN_Pos) |
         (cfg->rev_out << CRC_CR_REV_OUT_Pos);
    CRC->CR = cr & CRC_CR_CONFIG; /* RESET = 0, reserved bits 0; CRC_IDR untouched */
    CRC->INIT = cfg->init;        /* the write also loads DR (RM0433 21.3.3) */
    return SPL_OK;
}

SPL_Status CRC_Start(void)
{
    SPL_REQUIRE(Crc_ClockOn() != 0U, SPL_ERR_STATE);
    /* KSM-34: RESET is a self-clearing trigger; the field bits are kept, a read RESET or a
     * reserved bit is never written back. */
    CRC->CR = (CRC->CR & CRC_CR_CONFIG) | CRC_CR_RESET;
    return SPL_OK;
}

SPL_Status CRC_Feed8(uint8_t data)
{
    SPL_REQUIRE(Crc_ClockOn() != 0U, SPL_ERR_STATE);
    *(volatile uint8_t *)&CRC->DR = data;
    return SPL_OK;
}

SPL_Status CRC_Feed16(uint16_t data)
{
    SPL_REQUIRE(Crc_ClockOn() != 0U, SPL_ERR_STATE);
    *(volatile uint16_t *)&CRC->DR = data;
    return SPL_OK;
}

SPL_Status CRC_Feed32(uint32_t data)
{
    SPL_REQUIRE(Crc_ClockOn() != 0U, SPL_ERR_STATE);
    CRC->DR = data;
    return SPL_OK;
}

SPL_Status CRC_FeedBytes(const uint8_t *data, uint32_t length)
{
    uint32_t i = 0U;
    uint32_t rev_in;
    volatile uint8_t *dr = (volatile uint8_t *)&CRC->DR;

    SPL_REQUIRE(data != NULL, SPL_ERR_PARAM); /* also for length 0: a NULL pointer is never valid */
    SPL_REQUIRE(Crc_ClockOn() != 0U, SPL_ERR_STATE);
    if (length >= 4U)
    {
        rev_in = (CRC->CR & CRC_CR_REV_IN) >> CRC_CR_REV_IN_Pos;
        if (rev_in <= CRC_REV_IN_BYTE)
        {
            /* Word path (Campaign 2 IMP-011): with REV_IN none / byte a 32-bit store whose bits 31:24 hold the first
             * byte is shifted in MSB first, so it equals four byte stores in address order (bench HW-056). The word
             * is built from byte loads: no alignment requirement, no pointer cast. REV_IN half word / word reflect
             * across bytes and keep the byte path. */
            for (; (length - i) >= 4U; i += 4U)
            {
                CRC->DR = ((uint32_t)data[i] << 24) | ((uint32_t)data[i + 1U] << 16) |
                          ((uint32_t)data[i + 2U] << 8) | (uint32_t)data[i + 3U];
            }
        }
    }
    for (; i < length; i++)
    {
        *dr = data[i]; /* byte stores in address order: byte order = address order */
    }
    return SPL_OK;
}

SPL_Status CRC_GetResult(uint32_t *result)
{
    SPL_REQUIRE(result != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Crc_ClockOn() != 0U, SPL_ERR_STATE);
    *result = CRC->DR & Crc_SizeMask((CRC->CR & CRC_CR_POLYSIZE) >> CRC_CR_POLYSIZE_Pos);
    return SPL_OK;
}
