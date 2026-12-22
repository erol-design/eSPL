/* CRC driver, see Inc/m460_crc.h and Docs/v0.1_CRC_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_crc.h"
#include "m460_priv.h"

#define CRC_MODE_8 1U
#define CRC_MODE_16 2U
#define CRC_MODE_32 3U

/* Value of CRC_CTL.CRCMODE, 0: width not supported. */
static uint32_t CRC_Mode(uint32_t width)
{
    uint32_t mode = 0U;

    if (width == 8U)
    {
        mode = CRC_MODE_8;
    }
    else if (width == 16U)
    {
        mode = CRC_MODE_16;
    }
    else if (width == 32U)
    {
        mode = CRC_MODE_32;
    }
    else
    {
        mode = 0U;
    }
    return mode;
}

/* Ones in the valid bits of a mode. */
static uint32_t CRC_ValueMask(uint32_t mode)
{
    return 0xFFFFFFFFU >> ((mode == CRC_MODE_8) ? 24U : ((mode == CRC_MODE_16) ? 16U : 0U));
}

SPL_Status CRC_StructInit(CRC_InitTypeDef *config)
{
    SPL_REQUIRE(config != NULL, SPL_ERR_PARAM);
    config->width = 32U;
    config->polynomial = 0x04C11DB7U;
    config->seed = 0xFFFFFFFFU;
    config->reflectIn = 1U;
    config->reflectOut = 1U;
    config->invertOut = 1U;
    return SPL_OK;
}

SPL_Status CRC_Init(const CRC_InitTypeDef *config)
{
    uint32_t mode;
    uint32_t mask;
    uint32_t control;

    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_CRCCKEN_Msk) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(config != NULL, SPL_ERR_PARAM);
    mode = CRC_Mode(config->width);
    mask = CRC_ValueMask(mode);
    if ((mode == 0U) || (config->polynomial > mask) || ((config->polynomial & 1U) == 0U) ||
        (config->seed > mask) || (config->reflectIn > 1U) || (config->reflectOut > 1U) ||
        (config->invertOut > 1U))
    {
        return SPL_ERR_PARAM; /* a checksum nobody else calculates */
    }
    /* DATLEN = 0: each write to DAT takes its low byte. */
    control = (mode << CRC_CTL_CRCMODE_Pos) | CRC_CTL_CRCEN_Msk;
    control |= (uint32_t)config->reflectIn << CRC_CTL_DATREV_Pos;
    control |= (uint32_t)config->reflectOut << CRC_CTL_CHKSREV_Pos;
    control |= (uint32_t)config->invertOut << CRC_CTL_CHKSFMT_Pos;
    CRC->SEED = config->seed;
    CRC->POLYNOMIAL = config->polynomial;
    CRC->CTL = control;
    if ((CRC->CTL != control) || (CRC->POLYNOMIAL != config->polynomial))
    {
        CRC->CTL = 0U;     /* CRC_Update and CRC_GetValue: STATE */
        return SPL_ERR_HW; /* another algorithm */
    }
    CRC->CTL = control | CRC_CTL_CHKSINIT_Msk;
    return SPL_OK;
}

SPL_Status CRC_Restart(void)
{
    uint32_t control;

    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_CRCCKEN_Msk) != 0U, SPL_ERR_STATE);
    control = CRC->CTL;
    if ((control & CRC_CTL_CRCEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* no algorithm set */
    }
    CRC->CTL = control | CRC_CTL_CHKSINIT_Msk;
    return SPL_OK;
}

SPL_Status CRC_Update(const void *data, uint32_t length)
{
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t n;

    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_CRCCKEN_Msk) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((data != NULL) || (length == 0U), SPL_ERR_PARAM);
    if ((CRC->CTL & CRC_CTL_CRCEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* the bytes would be ignored */
    }
    for (n = 0U; n < length; n++)
    {
        CRC->DAT = bytes[n];
    }
    return SPL_OK;
}

SPL_Status CRC_GetValue(uint32_t *value)
{
    uint32_t control;

    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_CRCCKEN_Msk) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    control = CRC->CTL;
    if ((control & CRC_CTL_CRCEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* nothing calculated */
    }
    *value = CRC->CHECKSUM & CRC_ValueMask(control >> CRC_CTL_CRCMODE_Pos);
    return SPL_OK;
}
