/**************************************************************************//**
 * @file     eadc.c
 * @version  V2.00
 * @brief    EADC driver source file
 *
 * SPDX-License-Identifier: Apache-2.0
 * @copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
*****************************************************************************/
#include "NuMicro.h"

/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup EADC_Driver EADC Driver
  @{
*/

/** @addtogroup EADC_EXPORTED_FUNCTIONS EADC Exported Functions
  @{
*/

/* eSPL patch 0053 (ERR_CL_M46X_160): pending recalibration requests, bit n = EADCn */
static uint32_t s_u32EadcCalRequest = 0UL;                         /* eSPL patch 0053 */

static uint32_t EADC_CalRequestBit(EADC_T *eadc)                   /* eSPL patch 0053 */
{                                                                  /* eSPL patch 0053 */
    return (eadc == EADC0) ? 1UL : ((eadc == EADC1) ? 2UL : ((eadc == EADC2) ? 4UL : 0UL));   /* eSPL patch 0053 */
}                                                                  /* eSPL patch 0053 */

/**
  * @brief Request a new calibration at the next EADC_Open (eSPL patch 0053).
  * @param[in] eadc The pointer of the specified EADC module.
  * @details Clears CALSR.CALIF (works only while the EADC is enabled) and keeps the request, so the next
  *          EADC_Open calibrates also after EADC_Close. Not reentrant with EADC_Open.
  */
void EADC_RequestCalibration(EADC_T *eadc)                         /* eSPL patch 0053 */
{                                                                  /* eSPL patch 0053 */
    s_u32EadcCalRequest |= EADC_CalRequestBit(eadc);               /* eSPL patch 0053 */
    eadc->CALSR = EADC_CALSR_CALIF_Msk;                            /* eSPL patch 0053: W1C, ignored while ADCEN = 0 */
}                                                                  /* eSPL patch 0053 */

/**
  * @brief This function make EADC_module be ready to convert.
  * @param[in] eadc The pointer of the specified EADC module.
  * @param[in] u32InputMode Decides the input mode.
  *                       - \ref EADC_CTL_DIFFEN_SINGLE_END      :Single end input mode.
  *                       - \ref EADC_CTL_DIFFEN_DIFFERENTIAL    :Differential input type.
  * @retval 0                EADC operation OK.
  * @retval EADC_TIMEOUT_ERR EADC operation abort due to timeout error.
  * @retval EADC_CAL_ERR     EADC has calibration error.
  * @retval EADC_CLKDIV_ERR  EADC clock frequency is configured error.
  * @details This function is used to set analog input mode and enable A/D Converter.
  *         Before starting A/D conversion function, ADCEN bit (EADC_CTL[0]) should be set to 1.
  * @note This API will reset and calibrate EADC if EADC never be calibrated after chip power on.
  * @note This function retrun EADC_TIMEOUT_ERR if CALIF(CALSR[16]) is not set to 1.
  * @note eSPL patch 0027 (ERR_CL_M46X_146, Contract): EADC_Open does not stop triggers, PDMA requests or
  *       pending conversions left by earlier code (bootloader, earlier open). Reset the module first
  *       (SYS_ResetModule(EADCx_RST)) when its state is not known. EADC_CLKDIV_ERR: EADC_CLK above PCLK1.
  * @note eSPL patch 0043 (ERR_CL_M46X_072, Contract): calibration runs only once per CALIF; call
  *       EADC_REQUEST_CALIBRATION(eadc) before EADC_Open to calibrate again.
  * @note eSPL patch 0064 (ERR_CL_M46X_242, Contract): every error return leaves the converter disabled
  *       (ADCEN 0; was: set after EADC_TIMEOUT_ERR / EADC_CAL_ERR / EADC_CLKDIV_ERR); u32InputMode outside
  *       DIFFEN -> EADC_ERR_ARG, nothing written. The calibration restores only the fields it changed
  *       (APB1DIV, EADCxSEL, EADCxDIV), so an interrupt that changes other CLKSEL0 / PCLKDIV / CLKDIV fields
  *       meanwhile keeps its change. Contract (069): PCLK1 = HCLK during the calibration for every APB1
  *       peripheral; run EADC_Open before APB1 peripherals start, or accept the clock step.
  */
int32_t EADC_Open(EADC_T *eadc, uint32_t u32InputMode)
{
    uint32_t u32Delay = SystemCoreClock >> 4;
    uint32_t u32ClkSel0Backup, u32ClkDivBackup, u32PclkDivBackup, u32RegLockBackup = 0, u32EadcClk;   /* eSPL patch 0027 */
    uint32_t u32SelMsk = 0UL, u32DivMsk = 0UL;   /* eSPL patch 0064: fields changed by the calibration */
    int32_t i32CalResult = 0;   /* eSPL patch 0008 */
    uint32_t u32CalReq = s_u32EadcCalRequest & EADC_CalRequestBit(eadc);   /* eSPL patch 0053 */

    if ((u32InputMode & ~EADC_CTL_DIFFEN_Msk) != 0UL)   /* eSPL patch 0064 (ERR_CL_M46X_242): was ORed into CTL unmasked */
    {
        return EADC_ERR_ARG;                            /* eSPL patch 0064 */
    }

    eadc->CTL &= (~EADC_CTL_DIFFEN_Msk);

    eadc->CTL |= (u32InputMode | EADC_CTL_ADCEN_Msk);

    /* Do calibration for EADC to decrease the effect of electrical random noise. */
    if (((eadc->CALSR & EADC_CALSR_CALIF_Msk) == 0) || (u32CalReq != 0UL))   /* eSPL patch 0053 */
    {
        /* Must reset ADC before ADC calibration */
        eadc->CTL |= EADC_CTL_ADCRST_Msk;
        while((eadc->CTL & EADC_CTL_ADCRST_Msk) == EADC_CTL_ADCRST_Msk)
        {
            if (--u32Delay == 0)
            {
                eadc->CTL &= ~EADC_CTL_ADCEN_Msk;   /* eSPL patch 0064 (ERR_CL_M46X_242) */
                return EADC_TIMEOUT_ERR;
            }
        }

        /* Registers backup */
        u32ClkSel0Backup = CLK->CLKSEL0;
        u32PclkDivBackup = CLK->PCLKDIV;

        u32RegLockBackup = SYS_IsRegLocked();

        /* Unlock protected registers */
        if (SYS_UnlockReg() != SYS_UNLOCK_OK)   /* eSPL patch 0008: clock writes would be ignored */
        {
            eadc->CTL &= ~EADC_CTL_ADCEN_Msk;   /* eSPL patch 0064 (ERR_CL_M46X_242) */
            return EADC_CAL_ERR;                /* eSPL patch 0008 */
        }

        /* Set EADC clock is less than 2*PCLK to do calibration correctly. */
        if (eadc == EADC0)
        {
            u32ClkDivBackup = CLK->CLKDIV0;
            u32SelMsk = CLK_CLKSEL0_EADC0SEL_Msk; u32DivMsk = CLK_CLKDIV0_EADC0DIV_Msk;   /* eSPL patch 0064 (ERR_CL_M46X_242) */
            CLK->CLKDIV0 = (CLK->CLKDIV0 & ~CLK_CLKDIV0_EADC0DIV_Msk) | (2 << CLK_CLKDIV0_EADC0DIV_Pos);
            CLK->CLKSEL0 = (CLK->CLKSEL0 & ~CLK_CLKSEL0_EADC0SEL_Msk) | CLK_CLKSEL0_EADC0SEL_HCLK;
        }
        else if (eadc == EADC1)
        {
            u32ClkDivBackup = CLK->CLKDIV2;
            u32SelMsk = CLK_CLKSEL0_EADC1SEL_Msk; u32DivMsk = CLK_CLKDIV2_EADC1DIV_Msk;   /* eSPL patch 0064 (ERR_CL_M46X_242) */
            CLK->CLKDIV2 = (CLK->CLKDIV2 & ~CLK_CLKDIV2_EADC1DIV_Msk) | (2 << CLK_CLKDIV2_EADC1DIV_Pos);
            CLK->CLKSEL0 = (CLK->CLKSEL0 & ~CLK_CLKSEL0_EADC1SEL_Msk) | CLK_CLKSEL0_EADC1SEL_HCLK;
        }
        else if (eadc == EADC2)
        {
            u32ClkDivBackup = CLK->CLKDIV5;
            u32SelMsk = CLK_CLKSEL0_EADC2SEL_Msk; u32DivMsk = CLK_CLKDIV5_EADC2DIV_Msk;   /* eSPL patch 0064 (ERR_CL_M46X_242) */
            CLK->CLKDIV5 = (CLK->CLKDIV5 & ~CLK_CLKDIV5_EADC2DIV_Msk) | (2 << CLK_CLKDIV5_EADC2DIV_Pos);
            CLK->CLKSEL0 = (CLK->CLKSEL0 & ~CLK_CLKSEL0_EADC2SEL_Msk) | CLK_CLKSEL0_EADC2SEL_HCLK;
        }
        CLK->PCLKDIV = (CLK->PCLKDIV & ~CLK_PCLKDIV_APB1DIV_Msk);

        eadc->CALSR = EADC_CALSR_CALIF_Msk;  /* Clear Calibration Finish Interrupt Flag; eSPL patch 0064 (ERR_CL_M46X_242): W1C write, was |= */
        if ((eadc->CALSR & EADC_CALSR_CALIF_Msk) != 0UL)   /* eSPL patch 0053: a stale CALIF would end the wait at once */
        {                                                  /* eSPL patch 0053 */
            i32CalResult = EADC_CAL_ERR;                   /* eSPL patch 0053: no calibration, request stays pending */
        }                                                  /* eSPL patch 0053 */
        /* eSPL patch 0043 (ERR_CL_M46X_072): bits [19:16] = 2 is CALSEL "Calibrate MSB-1" in eadc_reg.h;
           the vendor code gives no reason for it (question to Nuvoton open), kept unchanged. */
        eadc->CALCTL = (eadc->CALCTL & ~(0x000F0000))|0x00020000;
        if (i32CalResult == 0) { eadc->CALCTL |= EADC_CALCTL_CAL_Msk; }   /* eSPL patch 0053: Enable Calibration function */

        u32Delay = SystemCoreClock >> 4;
        while((i32CalResult == 0) && ((eadc->CALSR & EADC_CALSR_CALIF_Msk) != EADC_CALSR_CALIF_Msk))   /* eSPL patch 0053 */
        {
            if (--u32Delay == 0)
            {
                /* eSPL patch 0008 (ERR_CL_M46X_069): the vendor code returned here and left
                   PCLK1 = HCLK, the EADC clock changed and the registers unlocked. */
                i32CalResult = EADC_CAL_ERR;   /* eSPL patch 0008 */
                break;                         /* eSPL patch 0008 */
            }
        }

        if (i32CalResult == 0)                             /* eSPL patch 0053 */
        {                                                  /* eSPL patch 0053 */
            s_u32EadcCalRequest &= ~EADC_CalRequestBit(eadc);   /* eSPL patch 0053: request served */
        }                                                  /* eSPL patch 0053 */

        /* Restore registers */
        /* eSPL patch 0064 (ERR_CL_M46X_242): only the changed fields are put back (vendor: whole registers,
           an interrupt that changed another field during the calibration lost its change) */
        CLK->PCLKDIV = (CLK->PCLKDIV & ~CLK_PCLKDIV_APB1DIV_Msk) | (u32PclkDivBackup & CLK_PCLKDIV_APB1DIV_Msk);   /* eSPL patch 0064 (ERR_CL_M46X_242) */
        CLK->CLKSEL0 = (CLK->CLKSEL0 & ~u32SelMsk) | (u32ClkSel0Backup & u32SelMsk);   /* eSPL patch 0064 (ERR_CL_M46X_242) */
        if (eadc == EADC0)
        {
            CLK->CLKDIV0 = (CLK->CLKDIV0 & ~u32DivMsk) | (u32ClkDivBackup & u32DivMsk);   /* eSPL patch 0064 (ERR_CL_M46X_242) */
        }
        else if (eadc == EADC1)
        {
            CLK->CLKDIV2 = (CLK->CLKDIV2 & ~u32DivMsk) | (u32ClkDivBackup & u32DivMsk);   /* eSPL patch 0064 (ERR_CL_M46X_242) */
        }
        else if (eadc == EADC2)
        {
            CLK->CLKDIV5 = (CLK->CLKDIV5 & ~u32DivMsk) | (u32ClkDivBackup & u32DivMsk);   /* eSPL patch 0064 (ERR_CL_M46X_242) */
        }
        if (u32RegLockBackup)
        {
            /* Lock protected registers */
            SYS_LockReg();
        }
        if (i32CalResult != 0)        /* eSPL patch 0008 */
        {
            eadc->CTL &= ~EADC_CTL_ADCEN_Msk;   /* eSPL patch 0064 (ERR_CL_M46X_242) */
            return i32CalResult;      /* eSPL patch 0008: clocks and lock state restored */
        }
    }

    /* Check EADC clock frequency must not faster than PCLK */
    /* eSPL patch 0027 (ERR_CL_M46X_070): the vendor code compared the APB1DIV code (power of two)
       with the linear EADCxDIV value and ignored the EADC clock source; the frequencies are
       compared now. EADC_CLK = source / (EADCxDIV + 1), source from EADCxSEL (clk_reg.h). */
    u32EadcClk = EADC_GetModuleClockFreq(eadc);                    /* eSPL patch 0027 */
    if ((u32EadcClk == 0UL) || (u32EadcClk > CLK_GetPCLK1Freq()))  /* eSPL patch 0027 */
    {
        eadc->CTL &= ~EADC_CTL_ADCEN_Msk;   /* eSPL patch 0064 (ERR_CL_M46X_242) */
        return EADC_CLKDIV_ERR;                                    /* eSPL patch 0027 */
    }

    return 0;
}

/**
  * @brief Get the EADC module clock frequency (eSPL patch 0027).
  * @param[in] eadc The pointer of the specified EADC module.
  * @return EADC_CLK in Hz from EADCxSEL and EADCxDIV; 0 for a reserved source or unknown module.
  */
uint32_t EADC_GetModuleClockFreq(EADC_T *eadc)                     /* eSPL patch 0027 */
{
    uint32_t u32Sel, u32Div, u32Src;                               /* eSPL patch 0027 */

    if (eadc == EADC0)                                             /* eSPL patch 0027 */
    {
        u32Sel = (CLK->CLKSEL0 & CLK_CLKSEL0_EADC0SEL_Msk) >> CLK_CLKSEL0_EADC0SEL_Pos;   /* eSPL patch 0027 */
        u32Div = (CLK->CLKDIV0 & CLK_CLKDIV0_EADC0DIV_Msk) >> CLK_CLKDIV0_EADC0DIV_Pos;   /* eSPL patch 0027 */
    }
    else if (eadc == EADC1)                                        /* eSPL patch 0027 */
    {
        u32Sel = (CLK->CLKSEL0 & CLK_CLKSEL0_EADC1SEL_Msk) >> CLK_CLKSEL0_EADC1SEL_Pos;   /* eSPL patch 0027 */
        u32Div = (CLK->CLKDIV2 & CLK_CLKDIV2_EADC1DIV_Msk) >> CLK_CLKDIV2_EADC1DIV_Pos;   /* eSPL patch 0027 */
    }
    else if (eadc == EADC2)                                        /* eSPL patch 0027 */
    {
        u32Sel = (CLK->CLKSEL0 & CLK_CLKSEL0_EADC2SEL_Msk) >> CLK_CLKSEL0_EADC2SEL_Pos;   /* eSPL patch 0027 */
        u32Div = (CLK->CLKDIV5 & CLK_CLKDIV5_EADC2DIV_Msk) >> CLK_CLKDIV5_EADC2DIV_Pos;   /* eSPL patch 0027 */
    }
    else                                                           /* eSPL patch 0027 */
    {
        return 0UL;                                                /* eSPL patch 0027 */
    }

    if (u32Sel == 0UL)                                             /* eSPL patch 0027: PLLFN/2 */
    {
        u32Src = CLK_GetPLLFNClockFreq() >> 1;                     /* eSPL patch 0027 */
    }
    else if (u32Sel == 1UL)                                        /* eSPL patch 0027: PLL/2 */
    {
        u32Src = CLK_GetPLLClockFreq() >> 1;                       /* eSPL patch 0027 */
    }
    else if (u32Sel == 2UL)                                        /* eSPL patch 0027: HCLK */
    {
        u32Src = CLK_GetHCLKFreq();                                /* eSPL patch 0027 */
    }
    else                                                           /* eSPL patch 0027: reserved */
    {
        u32Src = 0UL;                                              /* eSPL patch 0027 */
    }

    return u32Src / (u32Div + 1UL);                                /* eSPL patch 0027 */
}

/**
  * @brief Disable EADC_module.
  * @param[in] eadc The pointer of the specified EADC module.
  * @return None
  * @details Clear ADCEN bit (EADC_CTL[0]) to disable A/D converter analog circuit power consumption.
  */
void EADC_Close(EADC_T *eadc)
{
    eadc->CTL &= ~EADC_CTL_ADCEN_Msk;
}

/**
  * @brief Configure the sample control logic module.
  * @param[in] eadc The pointer of the specified EADC module.
  * @param[in] u32ModuleNum Decides the sample module number, valid value are from 0 to 15.
  * @param[in] u32TriggerSrc Decides the trigger source. Valid values are:
  *                            - \ref EADC_SOFTWARE_TRIGGER              : Disable trigger
  *                            - \ref EADC_FALLING_EDGE_TRIGGER          : STADC pin falling edge trigger
  *                            - \ref EADC_RISING_EDGE_TRIGGER           : STADC pin rising edge trigger
  *                            - \ref EADC_FALLING_RISING_EDGE_TRIGGER   : STADC pin both falling and rising edge trigger
  *                            - \ref EADC_ADINT0_TRIGGER                : EADC ADINT0 interrupt EOC pulse trigger
  *                            - \ref EADC_ADINT1_TRIGGER                : EADC ADINT1 interrupt EOC pulse trigger
  *                            - \ref EADC_TIMER0_TRIGGER                : Timer0 overflow pulse trigger
  *                            - \ref EADC_TIMER1_TRIGGER                : Timer1 overflow pulse trigger
  *                            - \ref EADC_TIMER2_TRIGGER                : Timer2 overflow pulse trigger
  *                            - \ref EADC_TIMER3_TRIGGER                : Timer3 overflow pulse trigger
  *                            - \ref EADC_EPWM0TG0_TRIGGER              : EPWM0TG0 trigger
  *                            - \ref EADC_EPWM0TG1_TRIGGER              : EPWM0TG1 trigger
  *                            - \ref EADC_EPWM0TG2_TRIGGER              : EPWM0TG2 trigger
  *                            - \ref EADC_EPWM0TG3_TRIGGER              : EPWM0TG3 trigger
  *                            - \ref EADC_EPWM0TG4_TRIGGER              : EPWM0TG4 trigger
  *                            - \ref EADC_EPWM0TG5_TRIGGER              : EPWM0TG5 trigger
  *                            - \ref EADC_EPWM1TG0_TRIGGER              : EPWM1TG0 trigger
  *                            - \ref EADC_EPWM1TG1_TRIGGER              : EPWM1TG1 trigger
  *                            - \ref EADC_EPWM1TG2_TRIGGER              : EPWM1TG2 trigger
  *                            - \ref EADC_EPWM1TG3_TRIGGER              : EPWM1TG3 trigger
  *                            - \ref EADC_EPWM1TG4_TRIGGER              : EPWM1TG4 trigger
  *                            - \ref EADC_EPWM1TG5_TRIGGER              : EPWM1TG5 trigger
  *                            - \ref EADC_BPWM0TG_TRIGGER               : BPWM0TG trigger
  *                            - \ref EADC_BPWM1TG_TRIGGER               : BPWM1TG trigger
  * @param[in] u32Channel Specifies the sample module channel, valid value are from 0 to 15.
  * @retval EADC_ERR_ARG u32ModuleNum above 15, trigger bits outside EXTFEN / EXTREN / TRGSEL or TRGSEL above 0x15, channel outside CHSEL, nothing written (eSPL patch 0043, ERR_CL_M46X_073)
  * @retval 0 Written (eSPL patch 0043)
  * @details Each of ADC control logic modules 0~15 which is configurable for ADC converter channel EADC_CH0~15 and trigger source.
  *         sample module 16~18 is fixed for ADC channel 16, 17, 18 input sources as band-gap voltage, temperature sensor, and battery power (VBAT).
  */
int32_t EADC_ConfigSampleModule(EADC_T *eadc, \
                             uint32_t u32ModuleNum, \
                             uint32_t u32TriggerSrc, \
                             uint32_t u32Channel)   /* eSPL patch 0043: was void */
{
    if ((u32ModuleNum > 15UL) ||                                                                         /* eSPL patch 0043: SCTL[16..18] fixed channel */
        ((u32TriggerSrc & ~(EADC_SCTL_EXTFEN_Msk | EADC_SCTL_EXTREN_Msk | EADC_SCTL_TRGSEL_Msk)) != 0UL) ||   /* eSPL patch 0043 */
        ((u32TriggerSrc & EADC_SCTL_TRGSEL_Msk) > EADC_BPWM1TG_TRIGGER) ||                                 /* eSPL patch 0043 */
        ((u32Channel & ~EADC_SCTL_CHSEL_Msk) != 0UL))                                                      /* eSPL patch 0043 */
    {
        return EADC_ERR_ARG;                                                                             /* eSPL patch 0043 */
    }
    eadc->SCTL[u32ModuleNum] &= ~(EADC_SCTL_EXTFEN_Msk | EADC_SCTL_EXTREN_Msk | EADC_SCTL_TRGSEL_Msk | EADC_SCTL_CHSEL_Msk);
    eadc->SCTL[u32ModuleNum] |= (u32TriggerSrc | u32Channel);
    return 0;   /* eSPL patch 0043 */
}


/**
  * @brief Set trigger delay time.
  * @param[in] eadc The pointer of the specified EADC module.
  * @param[in] u32ModuleNum Decides the sample module number, valid value are from 0 to 15.
  * @param[in] u32TriggerDelayTime Decides the trigger delay time, valid range are between 0~0xFF.
  * @param[in] u32DelayClockDivider Decides the trigger delay clock divider. Valid values are:
    *                                - \ref EADC_SCTL_TRGDLYDIV_DIVIDER_1    : Trigger delay clock frequency is ADC_CLK/1
    *                                - \ref EADC_SCTL_TRGDLYDIV_DIVIDER_2    : Trigger delay clock frequency is ADC_CLK/2
    *                                - \ref EADC_SCTL_TRGDLYDIV_DIVIDER_4    : Trigger delay clock frequency is ADC_CLK/4
    *                                - \ref EADC_SCTL_TRGDLYDIV_DIVIDER_16   : Trigger delay clock frequency is ADC_CLK/16
  * @retval EADC_ERR_ARG u32ModuleNum above 15, delay above 0xFF or divider bits outside TRGDLYDIV, nothing written (eSPL patch 0043, ERR_CL_M46X_073)
  * @retval 0 Written (eSPL patch 0043)
  * @details User can configure the trigger delay time by setting TRGDLYCNT (EADC_SCTLn[15:8], n=0~15) and TRGDLYDIV (EADC_SCTLn[7:6], n=0~15).
  *         Trigger delay time = (u32TriggerDelayTime) x Trigger delay clock period.
  */
int32_t EADC_SetTriggerDelayTime(EADC_T *eadc, \
                              uint32_t u32ModuleNum, \
                              uint32_t u32TriggerDelayTime, \
                              uint32_t u32DelayClockDivider)   /* eSPL patch 0043: was void */
{
    if ((u32ModuleNum > 15UL) ||                                                                /* eSPL patch 0043 */
        (u32TriggerDelayTime > (EADC_SCTL_TRGDLYCNT_Msk >> EADC_SCTL_TRGDLYCNT_Pos)) ||          /* eSPL patch 0043 */
        ((u32DelayClockDivider & ~EADC_SCTL_TRGDLYDIV_Msk) != 0UL))                              /* eSPL patch 0043 */
    {
        return EADC_ERR_ARG;                                                                    /* eSPL patch 0043 */
    }
    eadc->SCTL[u32ModuleNum] &= ~(EADC_SCTL_TRGDLYDIV_Msk | EADC_SCTL_TRGDLYCNT_Msk);
    eadc->SCTL[u32ModuleNum] |= ((u32TriggerDelayTime << EADC_SCTL_TRGDLYCNT_Pos) | u32DelayClockDivider);
    return 0;   /* eSPL patch 0043 */
}

/**
  * @brief Set ADC extend sample time.
  * @param[in] eadc The pointer of the specified EADC module.
  * @param[in] u32ModuleNum Decides the sample module number, valid value are from 0 to 18.
  * @param[in] u32ExtendSampleTime Decides the extend sampling time, the range is from 0~255 ADC clock. Valid value are from 0 to 0xFF.
  * @retval EADC_ERR_ARG u32ModuleNum above 18 or extend time above 0xFF, nothing written (eSPL patch 0043, ERR_CL_M46X_073)
  * @retval 0 Written (eSPL patch 0043)
  * @details When A/D converting at high conversion rate, the sampling time of analog input voltage may not enough if input channel loading is heavy,
  *         user can extend A/D sampling time after trigger source is coming to get enough sampling time.
  */
int32_t EADC_SetExtendSampleTime(EADC_T *eadc, uint32_t u32ModuleNum, uint32_t u32ExtendSampleTime)   /* eSPL patch 0043: was void */
{
    if ((u32ModuleNum > 18UL) || (u32ExtendSampleTime > (EADC_SCTL_EXTSMPT_Msk >> EADC_SCTL_EXTSMPT_Pos)))   /* eSPL patch 0043 */
    {
        return EADC_ERR_ARG;                                                                                /* eSPL patch 0043 */
    }
    eadc->SCTL[u32ModuleNum] &= ~EADC_SCTL_EXTSMPT_Msk;

    eadc->SCTL[u32ModuleNum] |= (u32ExtendSampleTime << EADC_SCTL_EXTSMPT_Pos);
    return 0;   /* eSPL patch 0043 */
}

/*@}*/ /* end of group EADC_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group EADC_Driver */

/*@}*/ /* end of group Standard_Driver */
