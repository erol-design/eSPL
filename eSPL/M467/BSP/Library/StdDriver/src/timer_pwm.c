/**************************************************************************//**
 * @file     timer_pwm.c
 * @version  V3.00
 * @brief    Timer PWM Controller(Timer PWM) driver source file
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
 *****************************************************************************/
#include "NuMicro.h"


/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup TIMER_PWM_Driver TIMER PWM Driver
  @{
*/

/** @addtogroup TIMER_PWM_EXPORTED_FUNCTIONS TIMER PWM Exported Functions
  @{
*/

/**
  * @brief      Set PWM Counter Clock Source
  *
  * @param[in]  timer           The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32CntClkSrc    PWM counter clock source, could be one of following source
  *                                 - \ref TPWM_CNTR_CLKSRC_TMR_CLK
  *                                 - \ref TPWM_CNTR_CLKSRC_TIMER0_INT
  *                                 - \ref TPWM_CNTR_CLKSRC_TIMER1_INT
  *                                 - \ref TPWM_CNTR_CLKSRC_TIMER2_INT
  *                                 - \ref TPWM_CNTR_CLKSRC_TIMER3_INT
  *
  * @return     None
  *
  * @details    This function is used to set PWM counter clock source.
  */
void TPWM_SetCounterClockSource(TIMER_T *timer, uint32_t u32CntClkSrc)
{
    (timer)->PWMCLKSRC = ((timer)->PWMCLKSRC & ~TIMER_PWMCLKSRC_CLKSRC_Msk) | u32CntClkSrc;
}

/**
  * @brief      Configure PWM Output Frequency and Duty Cycle
  *
  * @param[in]  timer           The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32Frequency    Target generator frequency.
  * @param[in]  u32DutyCycle    Target generator duty cycle percentage. Valid range are between 0~100. 10 means 10%, 20 means 20%...
  *
  * @return     Nearest frequency clock in nano second
  * @retval     0  Error, nothing written (eSPL patch 0025): counter clock not TMRx_CLK or TMRx_CLK
  *                unknown (TMx pin), frequency 0, above clock / 2 or below what prescaler 4096 and
  *                period 65536 reach, duty cycle above 100
  *
  * @details    This API is used to configure PWM output frequency and duty cycle in up count type and auto-reload operation mode.
  * @note       This API is only available if Timer PWM counter clock source is from TMRx_CLK.
  *             eSPL patch 0025 (ERR_CL_M46X_066, 152): the clock is TMRx_CLK from TMRxSEL
  *             (TIMER_GetModuleClock), not PCLK; the arguments are range checked.
  */
uint32_t TPWM_ConfigOutputFreqAndDuty(TIMER_T *timer, uint32_t u32Frequency, uint32_t u32DutyCycle)
{
    uint32_t u32PWMClockFreq, u32TargetFreq;
    uint32_t u32Prescaler = 0x1000UL, u32Period = 0UL, u32CMP;

    /* eSPL patch 0025 (ERR_CL_M46X_066, 152): counter clock is TMRx_CLK selected by TMRxSEL;
       a TIMERn event as counter clock has no known rate */
    if((timer->PWMCLKSRC & TIMER_PWMCLKSRC_CLKSRC_Msk) != TPWM_CNTR_CLKSRC_TMR_CLK)   /* eSPL patch 0025 */
    {
        return 0UL;                                                                    /* eSPL patch 0025 */
    }
    u32PWMClockFreq = TIMER_GetModuleClock(timer);                                     /* eSPL patch 0025 */
    if((u32PWMClockFreq == 0UL) || (u32Frequency == 0UL) || (u32DutyCycle > 100UL))    /* eSPL patch 0025 */
    {
        return 0UL;                                                                    /* eSPL patch 0025 */
    }

    /* Calculate u16PERIOD and u16PSC */
    for(u32Prescaler = 1UL; u32Prescaler <= 0x1000UL; u32Prescaler++)
    {
        u32Period = (u32PWMClockFreq / u32Prescaler) / u32Frequency;

        /* If target u32Period is larger than 0x10000, need to use a larger prescaler */
        /* eSPL patch 0080 (ERR_CL_M46X_292): at most 0xFFFF counts (vendor 0x10000: 100 % duty gave CMPDAT 0x10000,
           cut to 0 in the 16-bit register: output off), as BPWM patch 0063. */
        if(u32Period <= 0xFFFFUL)   /* eSPL patch 0080 */
        {
            break;
        }
    }
    /* eSPL patch 0025 (ERR_CL_M46X_066): loop left with prescaler 0x1001 (frequency too low) or
       period below 2 (frequency above clock / 2, period 0 divided by zero below) */
    if((u32Prescaler > 0x1000UL) || (u32Period < 2UL))                                /* eSPL patch 0025 */
    {
        return 0UL;                                                                    /* eSPL patch 0025 */
    }
    /* Store return value here 'cos we're gonna change u32Prescaler & u32Period to the real value to fill into register */
    u32TargetFreq = (u32PWMClockFreq / u32Prescaler) / u32Period;

    /* Set PWM to up count type */
    timer->PWMCTL = (timer->PWMCTL & ~TIMER_PWMCTL_CNTTYPE_Msk) | (TPWM_UP_COUNT << TIMER_PWMCTL_CNTTYPE_Pos);

    /* Set PWM to auto-reload mode */
    timer->PWMCTL = (timer->PWMCTL & ~TIMER_PWMCTL_CNTMODE_Msk) | TPWM_AUTO_RELOAD_MODE;

    /* Convert to real register value */
    TPWM_SET_PRESCALER(timer, (u32Prescaler - 1UL));

    TPWM_SET_PERIOD(timer, (u32Period - 1UL));
    if(u32DutyCycle)
    {
        u32CMP = (u32DutyCycle * u32Period) / 100UL;
    }
    else
    {
        u32CMP = 0UL;
    }

    TPWM_SET_CMPDAT(timer, u32CMP);

    return (u32TargetFreq);
}

/**
  * @brief      Enable Dead-Time Function
  *
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32DTCount  Dead-Time duration in PWM clock count, valid values are between 0x0~0xFFF, but 0x0 means there is no Dead-Time insertion.
  *
  * @retval     TIMER_OK       Written (eSPL patch 0042)
  * @retval     TIMER_ERR_ARG  u32DTCount above 0xFFF, nothing written (eSPL patch 0042, ERR_CL_M46X_068)
  *
  * @details    This function is used to enable Dead-Time function and counter source is the same as Timer PWM clock source.
  * @note       The register write-protection function should be disabled before using this function.
  */
int32_t TPWM_EnableDeadTime(TIMER_T *timer, uint32_t u32DTCount)   /* eSPL patch 0042: was void */
{
    if (u32DTCount > (TIMER_PWMDTCTL_DTCNT_Msk >> TIMER_PWMDTCTL_DTCNT_Pos))   /* eSPL patch 0042: 0x1000 reached DTEN / DTCKSEL */
    {
        return TIMER_ERR_ARG;                                                   /* eSPL patch 0042 */
    }
    timer->PWMDTCTL = TIMER_PWMDTCTL_DTEN_Msk | u32DTCount;
    return TIMER_OK;                                                            /* eSPL patch 0042 */
}

/**
  * @brief      Enable Dead-Time Function
  *
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32DTCount  Dead-Time duration in PWM clock count, valid values are between 0x0~0xFFF, but 0x0 means there is no Dead-Time insertion.
  *
  * @retval     TIMER_OK       Written (eSPL patch 0042)
  * @retval     TIMER_ERR_ARG  u32DTCount above 0xFFF, nothing written (eSPL patch 0042, ERR_CL_M46X_068)
  *
  * @details    This function is used to enable Dead-Time function and counter source is the Timer PWM clock source with prescale.
  * @note       The register write-protection function should be disabled before using this function.
  */
int32_t TPWM_EnableDeadTimeWithPrescale(TIMER_T *timer, uint32_t u32DTCount)   /* eSPL patch 0042: was void */
{
    if (u32DTCount > (TIMER_PWMDTCTL_DTCNT_Msk >> TIMER_PWMDTCTL_DTCNT_Pos))   /* eSPL patch 0042 */
    {
        return TIMER_ERR_ARG;                                                   /* eSPL patch 0042 */
    }
    timer->PWMDTCTL = TIMER_PWMDTCTL_DTCKSEL_Msk | TIMER_PWMDTCTL_DTEN_Msk | u32DTCount;
    return TIMER_OK;                                                            /* eSPL patch 0042 */
}

/**
  * @brief      Disable Dead-Time Function
  *
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  *
  * @return     None
  *
  * @details    This function is used to disable Dead-time of selected channel.
  * @note       The register write-protection function should be disabled before using this function.
  */
void TPWM_DisableDeadTime(TIMER_T *timer)
{
    timer->PWMDTCTL = 0x0UL;
}

/**
  * @brief      Enable PWM Counter
  *
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  *
  * @return     None
  *
  * @details    This function is used to enable PWM generator and start counter counting.
  */
void TPWM_EnableCounter(TIMER_T *timer)
{
    timer->PWMCTL |= TIMER_PWMCTL_CNTEN_Msk;
}

/**
  * @brief      Disable PWM Generator
  *
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  *
  * @return     None
  *
  * @details This function is used to disable PWM counter immediately by clear CNTEN (TIMERx_PWMCTL[0]) bit.
  */
void TPWM_DisableCounter(TIMER_T *timer)
{
    timer->PWMCTL &= ~TIMER_PWMCTL_CNTEN_Msk;
}

/**
  * @brief      Enable Trigger ADC
  *
  * @param[in]  timer           The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32Condition    The condition to trigger EADC. It could be one of following conditions:
  *                                 - \ref TPWM_TRIGGER_EADC_AT_ZERO_POINT
  *                                 - \ref TPWM_TRIGGER_EADC_AT_PERIOD_POINT
  *                                 - \ref TPWM_TRIGGER_EADC_AT_ZERO_OR_PERIOD_POINT
  *                                 - \ref TPWM_TRIGGER_EADC_AT_COMPARE_UP_COUNT_POINT
  *                                 - \ref TPWM_TRIGGER_EADC_AT_COMPARE_DOWN_COUNT_POINT
  *
  * @retval     TIMER_OK       Written (eSPL patch 0042)
  * @retval     TIMER_ERR_ARG  bits outside TRGSEL or TRGSEL above 4 (reserved), nothing written (eSPL patch 0042, ERR_CL_M46X_068)
  *
  * @details    This function is used to enable specified counter compare event to trigger EADC.
  */
int32_t TPWM_EnableTriggerADC(TIMER_T *timer, uint32_t u32Condition)   /* eSPL patch 0042: was void */
{
    if (((u32Condition & ~TIMER_PWMTRGCTL_TRGSEL_Msk) != 0UL) ||                  /* eSPL patch 0042 */
        (u32Condition > TPWM_TRIGGER_EADC_AT_COMPARE_DOWN_COUNT_POINT))            /* eSPL patch 0042 */
    {
        return TIMER_ERR_ARG;                                                      /* eSPL patch 0042 */
    }
    timer->PWMTRGCTL = TIMER_PWMTRGCTL_TRGEADC_Msk | u32Condition;
    return TIMER_OK;                                                               /* eSPL patch 0042 */
}

/**
  * @brief      Disable Trigger ADC
  *
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  *
  * @return     None
  *
  * @details    This function is used to disable counter compare event to trigger ADC.
  */
void TPWM_DisableTriggerADC(TIMER_T *timer)
{
    timer->PWMTRGCTL = 0x0UL;
}

/**
  * @brief      Enable Fault Brake Function
  *
  * @param[in]  timer           The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32CH0Level     PWMx_CH0 output level while fault brake event occurs. Valid value is one of following setting
  *                                 - \ref TPWM_OUTPUT_TOGGLE
  *                                 - \ref TPWM_OUTPUT_NOTHING
  *                                 - \ref TPWM_OUTPUT_LOW
  *                                 - \ref TPWM_OUTPUT_HIGH
  * @param[in]  u32CH1Level     PWMx_CH1 output level while fault brake event occurs. Valid value is one of following setting
  *                                 - \ref TPWM_OUTPUT_TOGGLE
  *                                 - \ref TPWM_OUTPUT_NOTHING
  *                                 - \ref TPWM_OUTPUT_LOW
  *                                 - \ref TPWM_OUTPUT_HIGH
  * @param[in]  u32BrakeSource  Fault brake source, combination of following source
  *                                 - \ref TPWM_BRAKE_SOURCE_EDGE_ACMP0
  *                                 - \ref TPWM_BRAKE_SOURCE_EDGE_ACMP1
  *                                 - \ref TPWM_BRAKE_SOURCE_EDGE_BKPIN
  *                                 - \ref TPWM_BRAKE_SOURCE_EDGE_SYS_CSS
  *                                 - \ref TPWM_BRAKE_SOURCE_EDGE_SYS_BOD
  *                                 - \ref TPWM_BRAKE_SOURCE_EDGE_SYS_COR
  *                                 - \ref TPWM_BRAKE_SOURCE_EDGE_SYS_RAM
  *                                 - \ref TPWM_BRAKE_SOURCE_LEVEL_ACMP0
  *                                 - \ref TPWM_BRAKE_SOURCE_LEVEL_ACMP1
  *                                 - \ref TPWM_BRAKE_SOURCE_LEVEL_BKPIN
  *                                 - \ref TPWM_BRAKE_SOURCE_LEVEL_SYS_CSS
  *                                 - \ref TPWM_BRAKE_SOURCE_LEVEL_SYS_BOD
  *                                 - \ref TPWM_BRAKE_SOURCE_LEVEL_SYS_COR
  *                                 - \ref TPWM_BRAKE_SOURCE_LEVEL_SYS_RAM
  *
  * @retval     TIMER_OK       Sources and brake actions read back as written (eSPL patch 0025)
  * @retval     TIMER_ERR_ARG  Brake level above 3, nothing written (eSPL patch 0025); a source bit outside the
  *                            TPWM_BRAKE_SOURCE_* set, nothing written (eSPL patch 0080, ERR_CL_M46X_293)
  * @retval     TIMER_ERR_FAIL Unlock failed or PWMBRKCTL / PWMFAILBRK read back differs (eSPL patch 0025)
  *
  * @details    This function is used to enable fault brake function.
  * @note       eSPL patch 0025 (ERR_CL_M46X_067): PWMBRKCTL is write protected; the function unlocks
  *             with SYS_UnlockRegSave when locked, reads back and restores the lock state. Sources
  *             are added to the enabled ones (PWMFAILBRK and PWMBRKCTL source bits are not cleared).
  */
int32_t TPWM_EnableFaultBrake(TIMER_T *timer, uint32_t u32CH0Level, uint32_t u32CH1Level, uint32_t u32BrakeSource)
{
    uint32_t u32Locked, u32Fail, u32Brk;   /* eSPL patch 0025 */
    int32_t i32Ret = TIMER_OK;             /* eSPL patch 0025 */

    if((u32CH0Level > 3UL) || (u32CH1Level > 3UL) ||                                 /* eSPL patch 0025 */
       ((u32BrakeSource & ~TPWM_BRAKE_SOURCE_VALID_Msk) != 0UL))                     /* eSPL patch 0080 (ERR_CL_M46X_293): reserved bits */
    {
        return TIMER_ERR_ARG;                                                        /* eSPL patch 0025 */
    }
    if(SYS_UnlockRegSave(&u32Locked) != SYS_UNLOCK_OK)                               /* eSPL patch 0025 */
    {
        SYS_RestoreRegLock(u32Locked);                                               /* eSPL patch 0025 */
        return TIMER_ERR_FAIL;                                                       /* eSPL patch 0025 */
    }
    u32Fail = (u32BrakeSource >> 16) & 0xFUL;                                        /* eSPL patch 0025 */
    u32Brk = (u32BrakeSource & 0xFFFFUL) | (u32CH0Level << TIMER_PWMBRKCTL_BRKAEVEN_Pos) | (u32CH1Level << TIMER_PWMBRKCTL_BRKAODD_Pos);   /* eSPL patch 0025 */
    timer->PWMFAILBRK |= u32Fail;                                                    /* eSPL patch 0025 */
    timer->PWMBRKCTL = (timer->PWMBRKCTL & ~(TIMER_PWMBRKCTL_BRKAEVEN_Msk | TIMER_PWMBRKCTL_BRKAODD_Msk)) | u32Brk;   /* eSPL patch 0025 */
    if(((timer->PWMFAILBRK & u32Fail) != u32Fail) ||                                 /* eSPL patch 0025 */
       ((timer->PWMBRKCTL & (u32Brk | TIMER_PWMBRKCTL_BRKAEVEN_Msk | TIMER_PWMBRKCTL_BRKAODD_Msk)) != u32Brk))   /* eSPL patch 0025 */
    {
        i32Ret = TIMER_ERR_FAIL;                                                     /* eSPL patch 0025 */
    }
    SYS_RestoreRegLock(u32Locked);                                                   /* eSPL patch 0025 */
    return i32Ret;                                                                   /* eSPL patch 0025 */
}

/**
  * @brief      Enable Fault Brake Interrupt
  *
  * @param[in]  timer           The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32IntSource    Interrupt source, could be one of following source
  *                                 - \ref TPWM_BRAKE_EDGE
  *                                 - \ref TPWM_BRAKE_LEVEL
  *
  * @return     None
  *
  * @details    This function is used to enable fault brake interrupt.
  * @note       The register write-protection function should be disabled before using this function.
  */
void TPWM_EnableFaultBrakeInt(TIMER_T *timer, uint32_t u32IntSource)
{
    timer->PWMINTEN1 |= u32IntSource;
}

/**
  * @brief      Disable Fault Brake Interrupt
  *
  * @param[in]  timer           The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32IntSource    Interrupt source, could be one of following source
  *                                 - \ref TPWM_BRAKE_EDGE
  *                                 - \ref TPWM_BRAKE_LEVEL
  *
  * @return     None
  *
  * @details    This function is used to disable fault brake interrupt.
  * @note       The register write-protection function should be disabled before using this function.
  */
void TPWM_DisableFaultBrakeInt(TIMER_T *timer, uint32_t u32IntSource)
{
    timer->PWMINTEN1 &= ~u32IntSource;
}

/**
  * @brief      Indicate Fault Brake Interrupt Flag
  *
  * @param[in]  timer           The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32IntSource    Interrupt source, could be one of following source
  *                                 - \ref TPWM_BRAKE_EDGE
  *                                 - \ref TPWM_BRAKE_LEVEL
  *
  * @return     Fault brake interrupt flag of specified source
  * @retval     0       Fault brake interrupt did not occurred
  * @retval     1       Fault brake interrupt occurred
  *
  * @details    This function is used to indicate fault brake interrupt flag occurred or not of selected source.
  */
/* eSPL patch 0007 (ERR_CL_M46X_065): the arguments TPWM_BRAKE_EDGE (0x1) / TPWM_BRAKE_LEVEL (0x100)
   are masks; the vendor code used them as shift counts (edge: bits 1-2, level: shift by 256,
   undefined). Edge flags BRKEIF0/1 are bits 0-1, level flags BRKLIF0/1 bits 8-9. */
static uint32_t TPWM_BrakeFlagMask(uint32_t u32IntSource)
{
    uint32_t u32Mask = 0UL;

    if(u32IntSource & TPWM_BRAKE_EDGE)
    {
        u32Mask |= (0x3UL << TIMER_PWMINTSTS1_BRKEIF0_Pos);
    }
    if(u32IntSource & TPWM_BRAKE_LEVEL)
    {
        u32Mask |= (0x3UL << TIMER_PWMINTSTS1_BRKLIF0_Pos);
    }
    return u32Mask;
}

uint32_t TPWM_GetFaultBrakeIntFlag(TIMER_T *timer, uint32_t u32IntSource)
{
    return ((timer->PWMINTSTS1 & TPWM_BrakeFlagMask(u32IntSource))? 1UL : 0UL);   /* eSPL patch 0007 */
}

/**
  * @brief      Clear Fault Brake Interrupt Flags
  *
  * @param[in]  timer           The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32IntSource    Interrupt source, could be one of following source
  *                                 - \ref TPWM_BRAKE_EDGE
  *                                 - \ref TPWM_BRAKE_LEVEL
  *
  * @return     None
  *
  * @details    This function is used to clear fault brake interrupt flags of selected source.
  * @note       The register write-protection function should be disabled before using this function.
  */
void TPWM_ClearFaultBrakeIntFlag(TIMER_T *timer, uint32_t u32IntSource)
{
    timer->PWMINTSTS1 = TPWM_BrakeFlagMask(u32IntSource);   /* eSPL patch 0007 */
}

/**
  * @brief      Enable Load Mode of Selected Channel
  *
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32LoadMode  Timer PWM counter loading mode, could be one of following mode
  *                             - \ref TPWM_LOAD_MODE_PERIOD
  *                             - \ref TPWM_LOAD_MODE_IMMEDIATE
  *                             - \ref TPWM_LOAD_MODE_CENTER
  *
  * @retval     TIMER_OK       Written (eSPL patch 0042)
  * @retval     TIMER_ERR_ARG  not one of the three TPWM_LOAD_MODE_* values, nothing written (eSPL patch 0042, ERR_CL_M46X_068)
  *
  * @details    This function is used to enable load mode of selected channel.
  * @note       The default loading mode is period loading mode.
  */
int32_t TPWM_SetLoadMode(TIMER_T *timer, uint32_t u32LoadMode)   /* eSPL patch 0042: was void */
{
    if ((u32LoadMode != TPWM_LOAD_MODE_PERIOD) && (u32LoadMode != TPWM_LOAD_MODE_IMMEDIATE) &&   /* eSPL patch 0042 */
        (u32LoadMode != TPWM_LOAD_MODE_CENTER))                                                  /* eSPL patch 0042 */
    {
        return TIMER_ERR_ARG;                                                                    /* eSPL patch 0042 */
    }
    timer->PWMCTL = (timer->PWMCTL & ~(TIMER_PWMCTL_IMMLDEN_Msk | TIMER_PWMCTL_CTRLD_Msk)) | u32LoadMode;
    return TIMER_OK;                                                                             /* eSPL patch 0042 */
}

/**
  * @brief      Enable Brake Pin Noise Filter Function
  *
  * @param[in]  timer           The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32BrakePinSrc  The external brake pin source, could be one of following source
  *                                 - \ref TPWM_TM_BRAKE0
  *                                 - \ref TPWM_TM_BRAKE1
  *                                 - \ref TPWM_TM_BRAKE2
  *                                 - \ref TPWM_TM_BRAKE3
  * @param[in]  u32DebounceCnt  This value controls the real debounce sample time.
  *                             The target debounce sample time is (debounce sample clock period) * (u32DebounceCnt).
  * @param[in]  u32ClkSrcSel    Brake pin detector debounce clock source, could be one of following source
  *                                 - \ref TPWM_BKP_DBCLK_PCLK_DIV_1
  *                                 - \ref TPWM_BKP_DBCLK_PCLK_DIV_2
  *                                 - \ref TPWM_BKP_DBCLK_PCLK_DIV_4
  *                                 - \ref TPWM_BKP_DBCLK_PCLK_DIV_8
  *                                 - \ref TPWM_BKP_DBCLK_PCLK_DIV_16
  *                                 - \ref TPWM_BKP_DBCLK_PCLK_DIV_32
  *                                 - \ref TPWM_BKP_DBCLK_PCLK_DIV_64
  *                                 - \ref TPWM_BKP_DBCLK_PCLK_DIV_128
  *
  * @retval     TIMER_OK       Written (eSPL patch 0042)
  * @retval     TIMER_ERR_ARG  pin source above 3, debounce count or clock selection above 7, nothing written (eSPL patch 0042, ERR_CL_M46X_068)
  *
  * @details    This function is used to enable external brake pin detector noise filter function.
  */
int32_t TPWM_EnableBrakePinDebounce(TIMER_T *timer, uint32_t u32BrakePinSrc, uint32_t u32DebounceCnt, uint32_t u32ClkSrcSel)   /* eSPL patch 0042: was void */
{
    if ((u32BrakePinSrc > (TIMER_PWMBNF_BKPINSRC_Msk >> TIMER_PWMBNF_BKPINSRC_Pos)) ||   /* eSPL patch 0042 */
        (u32DebounceCnt > (TIMER_PWMBNF_BRKFCNT_Msk >> TIMER_PWMBNF_BRKFCNT_Pos)) ||     /* eSPL patch 0042 */
        (u32ClkSrcSel > (TIMER_PWMBNF_BRKNFSEL_Msk >> TIMER_PWMBNF_BRKNFSEL_Pos)))       /* eSPL patch 0042 */
    {
        return TIMER_ERR_ARG;                                                             /* eSPL patch 0042 */
    }
    timer->PWMBNF = (timer->PWMBNF & ~(TIMER_PWMBNF_BKPINSRC_Msk | TIMER_PWMBNF_BRKFCNT_Msk | TIMER_PWMBNF_BRKNFSEL_Msk)) |
                    (u32BrakePinSrc << TIMER_PWMBNF_BKPINSRC_Pos) |
                    (u32DebounceCnt << TIMER_PWMBNF_BRKFCNT_Pos) |
                    (u32ClkSrcSel << TIMER_PWMBNF_BRKNFSEL_Pos) | TIMER_PWMBNF_BRKNFEN_Msk;
    return TIMER_OK;   /* eSPL patch 0042 */
}

/**
  * @brief      Disable Brake Pin Noise Filter Function
  *
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  *
  * @return     None
  *
  * @details    This function is used to disable external brake pin detector noise filter function.
  */
void TPWM_DisableBrakePinDebounce(TIMER_T *timer)
{
    timer->PWMBNF &= ~TIMER_PWMBNF_BRKNFEN_Msk;
}


/**
  * @brief      Enable Brake Pin Inverse Function
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @return     None
  * @details    This function is used to enable PWM brake pin inverse function.
  */
void TPWM_EnableBrakePinInverse(TIMER_T *timer)
{
    timer->PWMBNF |= TIMER_PWMBNF_BRKPINV_Msk;
}

/**
  * @brief      Disable Brake Pin Inverse Function
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @return     None
  * @details    This function is used to disable PWM brake pin inverse function.
  */
void TPWM_DisableBrakePinInverse(TIMER_T *timer)
{
    timer->PWMBNF &= ~TIMER_PWMBNF_BRKPINV_Msk;
}

/**
  * @brief      Set Brake Pin Source
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32BrakePinNum  Brake pin selection. One of the following:
  *                                 - \ref TPWM_TM_BRAKE0
  *                                 - \ref TPWM_TM_BRAKE1
  *                                 - \ref TPWM_TM_BRAKE2
  *                                 - \ref TPWM_TM_BRAKE3
  * @retval     TIMER_OK       Written (eSPL patch 0042)
  * @retval     TIMER_ERR_ARG  u32BrakePinNum above 3, nothing written (eSPL patch 0042, ERR_CL_M46X_068)
  * @details This function is used to set PWM brake pin source.
  */
int32_t TPWM_SetBrakePinSource(TIMER_T *timer, uint32_t u32BrakePinNum)   /* eSPL patch 0042: was void */
{
    if (u32BrakePinNum > (TIMER_PWMBNF_BKPINSRC_Msk >> TIMER_PWMBNF_BKPINSRC_Pos))   /* eSPL patch 0042 */
    {
        return TIMER_ERR_ARG;                                                         /* eSPL patch 0042 */
    }
    timer->PWMBNF = (((timer)->PWMBNF & ~TIMER_PWMBNF_BKPINSRC_Msk) | (u32BrakePinNum << TIMER_PWMBNF_BKPINSRC_Pos));
    return TIMER_OK;                                                                  /* eSPL patch 0042 */
}

/**
  * @brief      Enable Interrupt Flag Accumulator
  * @param[in]  timer           The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32IntFlagCnt   Interrupt flag counter. Valid values are between 0~65535.
  * @param[in]  u32IntAccSrc    Interrupt flag accumulator source selection.
  *                                 - \ref TPWM_IFA_ZERO_POINT
  *                                 - \ref TPWM_IFA_PERIOD_POINT
  *                                 - \ref TPWM_IFA_COMPARE_UP_COUNT_POINT
  *                                 - \ref TPWM_IFA_COMPARE_DOWN_COUNT_POINT
  * @retval     TIMER_OK       Written (eSPL patch 0042)
  * @retval     TIMER_ERR_ARG  u32IntFlagCnt above 0xFFFF or u32IntAccSrc above 3, nothing written (eSPL patch 0042, ERR_CL_M46X_068)
  * @details    This function is used to enable interrupt flag accumulator.
  */
int32_t TPWM_EnableAcc(TIMER_T *timer, uint32_t u32IntFlagCnt, uint32_t u32IntAccSrc)   /* eSPL patch 0042: was void */
{
    if ((u32IntFlagCnt > (TIMER_PWMIFA_IFACNT_Msk >> TIMER_PWMIFA_IFACNT_Pos)) ||   /* eSPL patch 0042 */
        (u32IntAccSrc > (TIMER_PWMIFA_IFASEL_Msk >> TIMER_PWMIFA_IFASEL_Pos)))      /* eSPL patch 0042 */
    {
        return TIMER_ERR_ARG;                                                        /* eSPL patch 0042 */
    }
    timer->PWMIFA = (((timer)->PWMIFA & ~(TIMER_PWMIFA_IFACNT_Msk | TIMER_PWMIFA_IFASEL_Msk | TIMER_PWMIFA_STPMOD_Msk))
                        | (TIMER_PWMIFA_IFAEN_Msk | (u32IntFlagCnt << TIMER_PWMIFA_IFACNT_Pos) | (u32IntAccSrc << TIMER_PWMIFA_IFASEL_Pos)));
    return TIMER_OK;   /* eSPL patch 0042 */
}

/**
  * @brief      Disable Interrupt Flag Accumulator
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @return     None
  * @details    This function is used to disable interrupt flag accumulator.
  */
void TPWM_DisableAcc(TIMER_T *timer)
{
    timer->PWMIFA &= ~TIMER_PWMIFA_IFAEN_Msk;
}

/**
  * @brief      Enable Interrupt Flag Accumulator Interrupt Function
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @return     None
  * @details    This function is used to enable interrupt flag accumulator interrupt.
  */
void TPWM_EnableAccInt(TIMER_T *timer)
{
    timer->PWMAINTEN |= TIMER_PWMAINTEN_IFAIEN_Msk;
}

/**
  * @brief      Disable Interrupt Flag Accumulator Interrupt Function
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @return     None
  * @details    This function is used to disable interrupt flag accumulator interrupt.
  */
void TPWM_DisableAccInt(TIMER_T *timer)
{
    timer->PWMAINTEN &= ~TIMER_PWMAINTEN_IFAIEN_Msk;
}

/**
  * @brief      Clear Interrupt Flag Accumulator Interrupt Flag
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @return     None
  * @details    This function is used to clear interrupt flag accumulator interrupt.
  */
void TPWM_ClearAccInt(TIMER_T *timer)
{
    timer->PWMAINTSTS = TIMER_PWMAINTSTS_IFAIF_Msk;
}

/**
  * @brief      Get Interrupt Flag Accumulator Interrupt Flag
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @retval     0   Accumulator interrupt did not occur
  * @retval     1   Accumulator interrupt occurred
  * @details    This function is used to get interrupt flag accumulator interrupt.
  */
uint32_t TPWM_GetAccInt(TIMER_T *timer)
{
    return (((timer)->PWMAINTSTS & TIMER_PWMAINTSTS_IFAIF_Msk)? 1UL : 0UL);
}

/**
  * @brief      Enable Accumulator Interrupt Trigger PDMA
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @return     None
  * @details    This function is used to enable accumulator interrupt trigger PDMA transfer.
  */
void TPWM_EnableAccPDMA(TIMER_T *timer)
{
    timer->PWMAPDMACTL |= TIMER_PWMAPDMACTL_APDMAEN_Msk;
}

/**
  * @brief      Disable Accumulator Interrupt Trigger PDMA
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @return     None
  * @details    This function is used to disable accumulator interrupt trigger PDMA transfer.
  */
void TPWM_DisableAccPDMA(TIMER_T *timer)
{
    timer->PWMAPDMACTL &= ~TIMER_PWMAPDMACTL_APDMAEN_Msk;
}

/**
  * @brief      Enable Interrupt Flag Accumulator Stop Mode
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @return     None
  * @details    This function is used to enable interrupt flag accumulator event to stop PWM counting.
  */
void TPWM_EnableAccStopMode(TIMER_T *timer)
{
    timer->PWMIFA |= TIMER_PWMIFA_STPMOD_Msk;
}

/**
  * @brief      Disable Interrupt Flag Accumulator Stop Mode
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @return     None
  * @details    This function is used to disable interrupt flag accumulator event to stop PWM counting.
  */
void TPWM_DisableAccStopMode(TIMER_T *timer)
{
    timer->PWMIFA &= ~TIMER_PWMIFA_STPMOD_Msk;
}

/**
  * @brief      Enable External Event Trigger Counter Action
  * @param[in]  timer               The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @param[in]  u32ExtEventSrc      External event source selection.
  *                                 - \ref TPWM_EXT_TGR_PIN_INT0
  *                                 - \ref TPWM_EXT_TGR_PIN_INT1
  *                                 - \ref TPWM_EXT_TGR_PIN_INT2
  *                                 - \ref TPWM_EXT_TGR_PIN_INT3
  *                                 - \ref TPWM_EXT_TGR_PIN_INT4
  *                                 - \ref TPWM_EXT_TGR_PIN_INT5
  *                                 - \ref TPWM_EXT_TGR_PIN_INT6
  *                                 - \ref TPWM_EXT_TGR_PIN_INT7
  * @param[in]  u32CounterAction    Counter action selection.
  *                                 - \ref TPWM_EXT_TGR_COUNTER_RESET
  *                                 - \ref TPWM_EXT_TGR_COUNTER_START
  *                                 - \ref TPWM_EXT_TGR_COUNTER_RESET_AND_START
  * @retval     TIMER_OK       Written (eSPL patch 0080)
  * @retval     TIMER_ERR_ARG  Source above 7 or action above 2, nothing written (eSPL patch 0080, ERR_CL_M46X_293)
  * @details    This function is used to enable external event to trigger the counter specified action.
  */
int32_t TPWM_EnableExtEventTrigger(TIMER_T *timer, uint32_t u32ExtEventSrc, uint32_t u32CounterAction)   /* eSPL patch 0080: int32_t */
{
    /* eSPL patch 0080 (ERR_CL_M46X_293): source 0..7, action 0..2 (vendor: shifted unmasked into the neighbour
       fields; action 3 is reserved). */
    if((u32ExtEventSrc > TPWM_EXT_TGR_PIN_INT7) || (u32CounterAction > TPWM_EXT_TGR_COUNTER_RESET_AND_START))   /* eSPL patch 0080 */
    {
        return TIMER_ERR_ARG;                                                                                /* eSPL patch 0080 */
    }
    timer->PWMEXTETCTL = (((timer)->PWMEXTETCTL & ~(TIMER_PWMEXTETCTL_EXTTRGS_Msk | TIMER_PWMEXTETCTL_CNTACTS_Msk))
                        | (TIMER_PWMEXTETCTL_EXTETEN_Msk | (u32ExtEventSrc << TIMER_PWMEXTETCTL_EXTTRGS_Pos) | (u32CounterAction << TIMER_PWMEXTETCTL_CNTACTS_Pos)));
    return TIMER_OK;                                                                                         /* eSPL patch 0080 */
}

/**
  * @brief      Disable External Event Trigger Counter Action
  * @param[in]  timer       The pointer of the specified Timer module. It could be TIMER0, TIMER1, TIMER2, TIMER3.
  * @return     None
  * @details    This function is used to disable external event to trigger counter action.
  */
void TPWM_DisableExtEventTrigger(TIMER_T *timer)
{
    timer->PWMEXTETCTL &= ~TIMER_PWMEXTETCTL_EXTETEN_Msk;
}

/*@}*/ /* end of group TIMER_PWM_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group TIMER_PWM_Driver */

/*@}*/ /* end of group Standard_Driver */
