/**************************************************************************//**
 * @file     sys.c
 * @version  V3.00
 * @brief    M460 series SYS driver source file
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
 *****************************************************************************/

#include "NuMicro.h"

#ifdef __cplusplus
extern "C"
{
#endif

/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup SYS_Driver SYS Driver
  @{
*/

/** @addtogroup SYS_EXPORTED_FUNCTIONS SYS Exported Functions
  @{
*/

/**
  * @brief      Clear reset source
  * @param[in]  u32Src is system reset source. Including :
  *             - \ref SYS_RSTSTS_CPULKRF_Msk
  *             - \ref SYS_RSTSTS_CPURF_Msk
  *             - \ref SYS_RSTSTS_HRESETRF_Msk
  *             - \ref SYS_RSTSTS_MCURF_Msk
  *             - \ref SYS_RSTSTS_BODRF_Msk
  *             - \ref SYS_RSTSTS_LVRF_Msk
  *             - \ref SYS_RSTSTS_WDTRF_Msk
  *             - \ref SYS_RSTSTS_PINRF_Msk
  *             - \ref SYS_RSTSTS_PORF_Msk
  * @return     None
  * @details    This function clear the selected system reset source.
  */
void SYS_ClearResetSrc(uint32_t u32Src)
{
    SYS->RSTSTS = u32Src;
}

/**
  * @brief      Get Brown-out detector output status
  * @param      None
  * @retval     0 System voltage is higher than BODVL setting or BODEN is 0.
  * @retval     1 System voltage is lower than BODVL setting.
  * @details    This function get Brown-out detector output status.
  */
uint32_t SYS_GetBODStatus(void)
{
    return ((SYS->BODCTL & SYS_BODCTL_BODOUT_Msk) >> SYS_BODCTL_BODOUT_Pos);
}

/**
  * @brief      Get reset status register value
  * @param      None
  * @return     Reset source
  * @details    This function get the system reset status register value.
  */
uint32_t SYS_GetResetSrc(void)
{
    return (SYS->RSTSTS);
}

/**
  * @brief      Check if register is locked or not
  * @param      None
  * @retval     0 Write-protection function is disabled.
  * @retval     1 Write-protection function is enabled.
  * @details    This function check register write-protection bit setting.
  */
uint32_t SYS_IsRegLocked(void)
{
    return SYS->REGLCTL & 1UL ? 0UL : 1UL;
}

/**
  * @brief      Get product ID
  * @param      None
  * @return     Product ID
  * @details    This function get product ID.
  */
uint32_t  SYS_ReadPDID(void)
{
    return SYS->PDID;
}

/**
  * @brief      Reset chip with chip reset
  * @param      None
  * @return     None
  * @details    This function reset chip with chip reset.
  *             The register write-protection function should be disabled before using this function.
  */
void SYS_ResetChip(void)
{
    SYS->IPRST0 |= SYS_IPRST0_CHIPRST_Msk;
}

/**
  * @brief      Reset chip with CPU reset
  * @param      None
  * @return     None
  * @details    This function reset CPU with CPU reset.
  *             The register write-protection function should be disabled before using this function.
  */
void SYS_ResetCPU(void)
{
    SYS->IPRST0 |= SYS_IPRST0_CPURST_Msk;
}

/**
  * @brief      Reset selected module
  * @param[in]  u32ModuleIndex is module index. Including :
  *             - \ref PDMA0_RST
  *             - \ref PDMA1_RST
  *             - \ref EBI_RST
  *             - \ref EMAC0_RST
  *             - \ref SDH0_RST
  *             - \ref SDH1_RST
  *             - \ref CRC_RST
  *             - \ref CCAP_RST
  *             - \ref HSUSBD_RST
  *             - \ref HBI_RST
  *             - \ref CRPT_RST
  *             - \ref KS_RST
  *             - \ref SPIM_RST
  *             - \ref HSUSBH_RST
  *             - \ref CANFD0_RST
  *             - \ref CANFD1_RST
  *             - \ref CANFD2_RST
  *             - \ref CANFD3_RST
  *             - \ref GPIO_RST
  *             - \ref TMR0_RST
  *             - \ref TMR1_RST
  *             - \ref TMR2_RST
  *             - \ref TMR3_RST
  *             - \ref ACMP01_RST
  *             - \ref ACMP23_RST
  *             - \ref I2C0_RST
  *             - \ref I2C1_RST
  *             - \ref I2C2_RST
  *             - \ref I2C3_RST
  *             - \ref I2C4_RST
  *             - \ref QSPI0_RST
  *             - \ref QSPI1_RST
  *             - \ref SPI0_RST
  *             - \ref SPI1_RST
  *             - \ref SPI2_RST
  *             - \ref SPI3_RST
  *             - \ref SPI4_RST
  *             - \ref SPI5_RST
  *             - \ref SPI6_RST
  *             - \ref SPI7_RST
  *             - \ref SPI8_RST
  *             - \ref SPI9_RST
  *             - \ref SPI10_RST
  *             - \ref UART0_RST
  *             - \ref UART1_RST
  *             - \ref UART2_RST
  *             - \ref UART3_RST
  *             - \ref UART4_RST
  *             - \ref UART5_RST
  *             - \ref UART6_RST
  *             - \ref UART7_RST
  *             - \ref UART8_RST
  *             - \ref UART9_RST
  *             - \ref OTG_RST
  *             - \ref USBD_RST
  *             - \ref EADC0_RST
  *             - \ref EADC1_RST
  *             - \ref EADC2_RST
  *             - \ref I2S0_RST
  *             - \ref I2S1_RST
  *             - \ref HSOTG_RST
  *             - \ref TRNG_RST
  *             - \ref SC0_RST
  *             - \ref SC1_RST
  *             - \ref SC2_RST
  *             - \ref USCI0_RST
  *             - \ref PSIO_RST
  *             - \ref DAC_RST
  *             - \ref EPWM0_RST
  *             - \ref EPWM1_RST
  *             - \ref BPWM0_RST
  *             - \ref BPWM1_RST
  *             - \ref EQEI0_RST
  *             - \ref EQEI1_RST
  *             - \ref EQEI2_RST
  *             - \ref EQEI3_RST
  *             - \ref ECAP0_RST
  *             - \ref ECAP1_RST
  *             - \ref ECAP2_RST
  *             - \ref ECAP3_RST
  *             - \ref EADC1_RST
  *             - \ref KPI_RST
  * @retval     0            Reset bit raised and released (eSPL patch 0074)
  * @retval     SYS_ERR_ARG  Index names no IPRST0..3 module bit (or CHIPRST / CPURST); nothing written (eSPL patch 0074)
  * @retval     SYS_ERR_LOCK Unlock failed or the reset bit did not read back set; reset not done (eSPL patch 0074)
  * @details    This function reset selected module.
  *             eSPL patch 0074 (ERR_CL_M46X_294, 304, 324, 330): IPRST0..3 are write protected. The vendor
  *             function wrote them without a lock check: while locked the reset was silently skipped,
  *             and the index was used as offset / shift without a bound. The function now unlocks with
  *             SYS_UnlockRegSave when locked, checks that the reset bit reads back set, releases it and
  *             restores the lock state; the result was void and callers that ignore it compile unchanged.
  * @note       eSPL patch 0038 (ERR_CL_M46X_135), Contract: the function returns as soon as the reset
  *             bit is released; it does not wait for the module. Board 2026-12-06 (M467_EthTest,
  *             HCLK 200 MHz): the first EMAC register read right after SYS_ResetModule(EMAC0_RST)
  *             returned 0 (MACVER), a read a few cycles later the real value. Code that resets a
  *             module and accesses it at once enables the module clock before the reset and polls a
  *             register with a known non-zero value (EMAC: MACVER) with a time-out before the first
  *             access. ETH_Init does not reset the EMAC; the rule belongs to the start-up code.
  */
int32_t SYS_ResetModule(uint32_t u32ModuleIndex)   /* eSPL patch 0074: was void */
{
    uint32_t u32Off = u32ModuleIndex >> 24UL;                               /* eSPL patch 0074 */
    uint32_t u32Bit = u32ModuleIndex & 0x00ffffffUL;                        /* eSPL patch 0074 */
    uint32_t u32tmpVal, u32Locked;                                          /* eSPL patch 0074 */
    volatile uint32_t *pu32Rst;                                             /* eSPL patch 0074 */
    int32_t i32Ret = 0;                                                     /* eSPL patch 0074 */

    /* eSPL patch 0074: byte offsets from IPRST0 of IPRST0 / 1 / 2 / 3 (0x08 / 0x0C / 0x10 / 0x20);
       IPRST0 bits 0 / 1 are CHIPRST / CPURST (SYS_ResetChip / SYS_ResetCPU), not module resets */
    if(((u32Off != 0x0UL) && (u32Off != 0x4UL) && (u32Off != 0x8UL) && (u32Off != 0x18UL)) ||   /* eSPL patch 0074 */
       (u32Bit > 31UL) || ((u32Off == 0x0UL) && (u32Bit < 2UL)))                                   /* eSPL patch 0074 */
    {
        return SYS_ERR_ARG;                                                 /* eSPL patch 0074 */
    }
    if(SYS_UnlockRegSave(&u32Locked) != SYS_UNLOCK_OK)                      /* eSPL patch 0074 */
    {
        SYS_RestoreRegLock(u32Locked);                                      /* eSPL patch 0074 */
        return SYS_ERR_LOCK;                                                /* eSPL patch 0074 */
    }
    pu32Rst = (volatile uint32_t *)((uint32_t)&SYS->IPRST0 + u32Off);       /* eSPL patch 0074 */
    u32tmpVal = 1UL << u32Bit;                                              /* eSPL patch 0074 */

    /* Generate reset signal to the corresponding module */
    *pu32Rst |= u32tmpVal;                                                  /* eSPL patch 0074 */
    if((*pu32Rst & u32tmpVal) == 0UL)                                       /* eSPL patch 0074: write ignored */
    {
        i32Ret = SYS_ERR_LOCK;                                              /* eSPL patch 0074 */
    }

    /* Release corresponding module from reset state */
    *pu32Rst &= ~u32tmpVal;                                                 /* eSPL patch 0074 */
    SYS_RestoreRegLock(u32Locked);                                          /* eSPL patch 0074 */
    return i32Ret;                                                          /* eSPL patch 0074 */
}

/**
  * @brief      Enable and configure Brown-out detector function
  * @param[in]  i32Mode is reset or interrupt mode. Including :
  *             - \ref SYS_BODCTL_BOD_RST_EN
  *             - \ref SYS_BODCTL_BOD_INTERRUPT_EN
  * @param[in]  u32BODLevel is Brown-out voltage level. Including :
  *             - \ref SYS_BODCTL_BODVL_3_0V
  *             - \ref SYS_BODCTL_BODVL_2_8V
  *             - \ref SYS_BODCTL_BODVL_2_6V
  *             - \ref SYS_BODCTL_BODVL_2_4V
  *             - \ref SYS_BODCTL_BODVL_2_2V
  *             - \ref SYS_BODCTL_BODVL_2_0V
  *             - \ref SYS_BODCTL_BODVL_1_8V
  *             - \ref SYS_BODCTL_BODVL_1_6V
  * @return     None
  * @details    This function configure Brown-out detector reset or interrupt mode, enable Brown-out function and set Brown-out voltage level.
  *             The register write-protection function should be disabled before using this function.
  */
void SYS_EnableBOD(int32_t i32Mode, uint32_t u32BODLevel)
{
    /* Enable Brown-out Detector function */
    /* Enable Brown-out interrupt or reset function */
    /* Select Brown-out Detector threshold voltage */
    /* eSPL patch 0018 (ERR_CL_M46X_018): BODIF is write-1-to-clear; written back as 0 so a pending
       brown-out interrupt is not cleared (vendor: read-modify-write cleared it). */
    SYS->BODCTL = (SYS->BODCTL & ~(SYS_BODCTL_BODIF_Msk | SYS_BODCTL_BODRSTEN_Msk | SYS_BODCTL_BODVL_Msk)) |   /* eSPL patch 0018 */
                  ((uint32_t)i32Mode) | (u32BODLevel) | (SYS_BODCTL_BODEN_Msk);
}

/**
  * @brief      Disable Brown-out detector function
  * @param      None
  * @return     None
  * @details    This function disable Brown-out detector function.
  *             The register write-protection function should be disabled before using this function.
  */
void SYS_DisableBOD(void)
{
    SYS->BODCTL = SYS->BODCTL & ~(SYS_BODCTL_BODIF_Msk | SYS_BODCTL_BODEN_Msk);   /* eSPL patch 0018: BODIF (W1C) masked */
}

/**
  * @brief      Set Power Level
  * @param[in]  u32PowerLevel is power level setting. Including :
  *             - \ref SYS_PLCTL_PLSEL_PL0  : Supports system clock up to 200MHz.
  *             - \ref SYS_PLCTL_PLSEL_PL1  : Supports system clock up to 180MHz.
  * @retval      0  Power level setting success.
  * @retval     -1  Power level setting failed.
  * @retval     SYS_ERR_PL_HCLK  PL1 requested while HCLK is above 180 MHz; nothing changed (eSPL patch 0018)
  * @retval     SYS_ERR_ARG      Level is neither PL0 nor PL1; nothing written (eSPL patch 0074)
  * @retval     SYS_ERR_LOCK     Unlock failed or PLSEL did not read back the requested level (eSPL patch 0074)
  * @details    This function select power level.
  *             eSPL patch 0018 (ERR_CL_M46X_019): PL1 is refused while HCLK > 180 MHz (the limit
  *             CLK_SetHCLK uses); lower HCLK first. The vendor code accepted it.
  *             eSPL patch 0074 (ERR_CL_M46X_294): PLCTL is write protected; the vendor code wrote it
  *             without a lock check and returned 0 with the level unchanged while locked. The function
  *             unlocks with SYS_UnlockRegSave when locked, reads PLSEL back and restores the lock state.
  */
int32_t SYS_SetPowerLevel(uint32_t u32PowerLevel)
{
    uint32_t u32TimeOutCnt = 0;
    uint32_t u32Locked;                                          /* eSPL patch 0074 */
    int32_t i32Ret = 0;                                          /* eSPL patch 0074 */

    if((u32PowerLevel != SYS_PLCTL_PLSEL_PL0) && (u32PowerLevel != SYS_PLCTL_PLSEL_PL1))   /* eSPL patch 0074 */
    {
        return SYS_ERR_ARG;                                      /* eSPL patch 0074 */
    }

    SystemCoreClockUpdate();                                     /* eSPL patch 0018: HCLK from the registers */
    if((u32PowerLevel == SYS_PLCTL_PLSEL_PL1) && (SystemCoreClock > FREQ_180MHZ))   /* eSPL patch 0018 */
    {
        return SYS_ERR_PL_HCLK;                                  /* eSPL patch 0018 */
    }

    /* Wait for power level change busy flag is cleared */
    u32TimeOutCnt = SystemCoreClock; /* 1 second time-out */
    while(SYS->PLSTS & SYS_PLSTS_PLCBUSY_Msk)
    {
        if(--u32TimeOutCnt == 0) return -1;
    }

    if(SYS_UnlockRegSave(&u32Locked) != SYS_UNLOCK_OK)          /* eSPL patch 0074 */
    {
        SYS_RestoreRegLock(u32Locked);                           /* eSPL patch 0074 */
        return SYS_ERR_LOCK;                                     /* eSPL patch 0074 */
    }

    /* Set power voltage level */
    SYS->PLCTL = (SYS->PLCTL & (~SYS_PLCTL_PLSEL_Msk)) | (u32PowerLevel);

    /* Wait for power level change busy flag is cleared */
    u32TimeOutCnt = SystemCoreClock; /* 1 second time-out */
    while(SYS->PLSTS & SYS_PLSTS_PLCBUSY_Msk)
    {
        if(--u32TimeOutCnt == 0)                                 /* eSPL patch 0074: lock restored on every exit */
        {
            i32Ret = -1;                                         /* eSPL patch 0074 */
            break;                                               /* eSPL patch 0074 */
        }
    }
    if((i32Ret == 0) && ((SYS->PLCTL & SYS_PLCTL_PLSEL_Msk) != u32PowerLevel))   /* eSPL patch 0074 */
    {
        i32Ret = SYS_ERR_LOCK;                                   /* eSPL patch 0074: write ignored */
    }
    SYS_RestoreRegLock(u32Locked);                               /* eSPL patch 0074 */
    return i32Ret;                                               /* eSPL patch 0074 */
}

/**
  * @brief      Set Reference Voltage
  * @param[in]  u32VRefCTL is reference voltage setting. Including :
  *             - \ref SYS_VREFCTL_VREF_PIN
  *             - \ref SYS_VREFCTL_VREF_1_6V
  *             - \ref SYS_VREFCTL_VREF_2_0V
  *             - \ref SYS_VREFCTL_VREF_2_5V
  *             - \ref SYS_VREFCTL_VREF_3_0V
  * @retval     0            Written (eSPL patch 0045)
  * @retval     SYS_ERR_ARG  Not one of the five codes above (reserved VREFCTL value or bits outside the field),
  *                          nothing written (eSPL patch 0045, ERR_CL_M46X_147)
  * @details    This function select reference voltage.
  *             The register write-protection function should be disabled before using this function.
  * @note       eSPL patch 0045: the internal reference needs up to 2 ms (4.7 uF) to settle (DS 8.5.6).
  */
int32_t SYS_SetVRef(uint32_t u32VRefCTL)   /* eSPL patch 0045: was void */
{
    if ((u32VRefCTL != SYS_VREFCTL_VREF_PIN) && (u32VRefCTL != SYS_VREFCTL_VREF_1_6V) &&   /* eSPL patch 0045 */
        (u32VRefCTL != SYS_VREFCTL_VREF_2_0V) && (u32VRefCTL != SYS_VREFCTL_VREF_2_5V) &&   /* eSPL patch 0045 */
        (u32VRefCTL != SYS_VREFCTL_VREF_3_0V))                                            /* eSPL patch 0045 */
    {
        return SYS_ERR_ARG;                                                               /* eSPL patch 0045 */
    }
    /* Set reference voltage */
    SYS->VREFCTL = (SYS->VREFCTL & (~SYS_VREFCTL_VREFCTL_Msk)) | (u32VRefCTL);
    return 0;   /* eSPL patch 0045 */
}

/*@}*/ /* end of group SYS_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group SYS_Driver */

/*@}*/ /* end of group Standard_Driver */

#ifdef __cplusplus
}
#endif
