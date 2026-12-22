/* FMC driver, see Inc/m460_fmc.h and Docs/v0.1_FMC_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_fmc.h"
#include "m460_priv.h"

#define FMC_CMD_UID 0x04U
#define FMC_CMD_COMPANY_ID 0x0BU
#define FMC_CMD_PROGRAM32 0x21U
#define FMC_CMD_ERASE_PAGE 0x22U
#define FMC_CMD_PROGRAM64 0x61U
#define FMC_UPDATE_BITS (FMC_ISPCTL_ISPEN_Msk | FMC_ISPCTL_APUEN_Msk)
/* FMC_ISPCTL bits without the write-1-to-clear fail flag and the enables; bit 24 (interrupt enable,
 * TRM 6.5.6) has no name in the vendor header */
#define FMC_ISPCTL_KEEP                                                                            \
    (FMC_ISPCTL_BS_Msk | FMC_ISPCTL_CFGUEN_Msk | FMC_ISPCTL_LDUEN_Msk | FMC_ISPCTL_BL_Msk |        \
     (1UL << 24))
#define FMC_ERASED 0xFFFFFFFFU

static uint32_t FMC_ClockOn(void)
{
    return ((CLK->AHBCLK0 & CLK_AHBCLK0_ISPCKEN_Msk) != 0U) ? 1U : 0U;
}

/* 1 when a trigger will be accepted: lock open and the given FMC_ISPCTL bits set. */
static uint32_t FMC_Ready(uint32_t enables)
{
    return ((M460_RegistersUnlocked() != 0U) && ((FMC->ISPCTL & enables) == enables)) ? 1U : 0U;
}

static uint32_t FMC_Running(void)
{
    return FMC->ISPSTS & FMC_ISPSTS_ISPBUSY_Msk;
}

static void FMC_Trigger(uint32_t command, uint32_t address)
{
    FMC->ISPCMD = command;
    FMC->ISPADDR = address;
    FMC->ISPTRG = FMC_ISPTRG_ISPGO_Msk;
    __ISB(); /* nothing fetched before the trigger runs on (ERR_CL_M46X_145) */
}

SPL_Status FMC_EnableUpdate(void)
{
    SPL_REQUIRE(FMC_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    FMC->ISPCTL = (FMC->ISPCTL & FMC_ISPCTL_KEEP) | FMC_UPDATE_BITS;
    if ((FMC->ISPCTL & FMC_UPDATE_BITS) != FMC_UPDATE_BITS)
    {
        return SPL_ERR_HW; /* enable bits not taken */
    }
    return SPL_OK;
}

SPL_Status FMC_DisableUpdate(void)
{
    uint32_t keep;

    SPL_REQUIRE(FMC_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    if (FMC_Running() != 0U)
    {
        return SPL_BUSY; /* operation running */
    }
    keep = FMC->ISPCTL & FMC_ISPCTL_KEEP;
    FMC->ISPCTL = keep;
    if ((FMC->ISPCTL & FMC_UPDATE_BITS) != 0U)
    {
        return SPL_ERR_HW; /* flash still writable */
    }
    return SPL_OK;
}

#if (M460_APROM_BYTES != 0x00040000U) && (M460_APROM_BYTES != 0x00080000U) &&                      \
    (M460_APROM_BYTES != 0x00100000U)
#error "M460_APROM_BYTES: 0x00040000U, 0x00080000U or 0x00100000U"
#endif

SPL_Status FMC_StartPageErase(uint32_t address)
{
    SPL_REQUIRE(FMC_ClockOn() != 0U, SPL_ERR_STATE);
    if (((address % FMC_PAGE_BYTES) != 0U) || (address >= FMC_APROM_LIMIT))
    {
        return SPL_ERR_PARAM; /* not an APROM page */
    }
    if (FMC_Running() != 0U)
    {
        return SPL_BUSY; /* operation running */
    }
    if ((FMC_Ready(FMC_UPDATE_BITS) == 0U) ||
        ((FMC->ISPSTS & (FMC_ERROR_ISP | FMC_ERROR_CONFLICT)) != 0U))
    {
        return SPL_ERR_STATE; /* the trigger would be ignored, or an old error would be taken */
    }
    FMC_Trigger(FMC_CMD_ERASE_PAGE, address);
    return SPL_OK;
}

SPL_Status FMC_StartProgram(uint32_t address, uint32_t data)
{
    SPL_REQUIRE(FMC_ClockOn() != 0U, SPL_ERR_STATE);
    if (((address % 4U) != 0U) || (address >= FMC_APROM_LIMIT))
    {
        return SPL_ERR_PARAM; /* not an APROM word */
    }
    if (FMC_Running() != 0U)
    {
        return SPL_BUSY; /* operation running */
    }
    if ((FMC_Ready(FMC_UPDATE_BITS) == 0U) || ((FMC->ISPSTS & FMC_ERRORS_ALL) != 0U) ||
        (M460_FLASH_WORD(address) != FMC_ERASED))
    {
        return SPL_ERR_STATE; /* ignored trigger, old error, or target not erased */
    }
    FMC->ISPDAT = data;
    FMC_Trigger(FMC_CMD_PROGRAM32, address);
    return SPL_OK;
}

SPL_Status FMC_StartProgram64(uint32_t address, uint32_t dataLow, uint32_t dataHigh)
{
    SPL_REQUIRE(FMC_ClockOn() != 0U, SPL_ERR_STATE);
    if (((address % 8U) != 0U) || (address >= FMC_APROM_LIMIT))
    {
        return SPL_ERR_PARAM; /* not an APROM double word */
    }
    if (FMC_Running() != 0U)
    {
        return SPL_BUSY; /* operation running */
    }
    if ((FMC_Ready(FMC_UPDATE_BITS) == 0U) || ((FMC->ISPSTS & FMC_ERRORS_ALL) != 0U) ||
        (M460_FLASH_WORD(address) != FMC_ERASED) || (M460_FLASH_WORD(address + 4U) != FMC_ERASED))
    {
        return SPL_ERR_STATE; /* ignored trigger, old error, or target not erased */
    }
    FMC->MPDAT0 = dataLow;
    FMC->MPDAT1 = dataHigh;
    FMC_Trigger(FMC_CMD_PROGRAM64, address);
    return SPL_OK;
}

SPL_Status FMC_StartUidRead(uint32_t index)
{
    SPL_REQUIRE(FMC_ClockOn() != 0U, SPL_ERR_STATE);
    if (index >= FMC_UID_WORDS)
    {
        return SPL_ERR_PARAM; /* not a word of the unique id */
    }
    if (FMC_Running() != 0U)
    {
        return SPL_BUSY; /* operation running */
    }
    if ((FMC_Ready(FMC_ISPCTL_ISPEN_Msk) == 0U) || ((FMC->ISPSTS & FMC_ERRORS_ALL) != 0U))
    {
        return SPL_ERR_STATE; /* the trigger would be ignored, or an old error would be taken */
    }
    FMC->ISPDAT = 0U;
    FMC_Trigger(FMC_CMD_UID, index * 4U);
    return SPL_OK;
}

SPL_Status FMC_GetResult(void)
{
    uint32_t status;

    SPL_REQUIRE(FMC_ClockOn() != 0U, SPL_ERR_STATE);
    status = FMC->ISPSTS;
    if ((status & FMC_ISPSTS_ISPBUSY_Msk) != 0U)
    {
        return SPL_BUSY; /* operation running */
    }
    if ((status & FMC_ERRORS_ALL) != 0U)
    {
        return SPL_ERR_HW; /* refused, disturbed or not verified */
    }
    return SPL_OK;
}

SPL_Status FMC_GetData(uint32_t *data)
{
    SPL_Status status;

    SPL_REQUIRE(data != NULL, SPL_ERR_PARAM);
    status = FMC_GetResult();
    if (status == SPL_OK)
    {
        *data = FMC->ISPDAT;
    }
    return status;
}

SPL_Status FMC_ReadErrors(uint32_t *errors)
{
    SPL_REQUIRE(errors != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(FMC_ClockOn() != 0U, SPL_ERR_STATE);
    *errors = FMC->ISPSTS & FMC_ERRORS_ALL;
    return SPL_OK;
}

SPL_Status FMC_ClearErrors(void)
{
    SPL_REQUIRE(FMC_ClockOn() != 0U, SPL_ERR_STATE);
    if (FMC_Running() != 0U)
    {
        return SPL_BUSY; /* operation running */
    }
    if (FMC_Ready(FMC_ISPCTL_ISPEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* protected flag and trigger */
    }
    FMC->ISPSTS = FMC_ERROR_ISP | FMC_ERROR_CONFLICT; /* write-1-to-clear: direct write */
    if ((FMC->ISPSTS & (FMC_ERROR_ISP | FMC_ERROR_CONFLICT)) != 0U)
    {
        return SPL_ERR_HW; /* the clear did not take (CCL-2 rerun FL-08) */
    }
    if ((FMC->ISPSTS & FMC_ERROR_VERIFY) != 0U)
    {
        FMC_Trigger(FMC_CMD_COMPANY_ID, 0U); /* the only way besides a page erase */
    }
    return SPL_OK;
}
