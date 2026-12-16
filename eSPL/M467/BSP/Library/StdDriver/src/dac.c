/**************************************************************************//**
 * @file     dac.c
 * @version  V1.00
 * @brief    DAC driver source file
 *
 * SPDX-License-Identifier: Apache-2.0
 * @copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
*****************************************************************************/
#include "NuMicro.h"

/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup DAC_Driver DAC Driver
  @{
*/

/** @addtogroup DAC_EXPORTED_FUNCTIONS DAC Exported Functions
  @{
*/

/**
  * @brief This function make DAC module be ready to convert.
  * @param[in] dac The pointer of the specified DAC module.
  * @param[in] u32Ch Not used.
  * @param[in] u32TrgSrc Decides the trigger source. Valid values are:
  *                      - \ref DAC_WRITE_DAT_TRIGGER             :Write DAC_DAT trigger
  *                      - \ref DAC_SOFTWARE_TRIGGER              :Software trigger
  *                      - \ref DAC_LOW_LEVEL_TRIGGER             :STDAC pin low level trigger
  *                      - \ref DAC_HIGH_LEVEL_TRIGGER            :STDAC pin high level trigger
  *                      - \ref DAC_FALLING_EDGE_TRIGGER          :STDAC pin falling edge trigger
  *                      - \ref DAC_RISING_EDGE_TRIGGER           :STDAC pin rising edge trigger
  *                      - \ref DAC_TIMER0_TRIGGER                :Timer 0 trigger
  *                      - \ref DAC_TIMER1_TRIGGER                :Timer 1 trigger
  *                      - \ref DAC_TIMER2_TRIGGER                :Timer 2 trigger
  *                      - \ref DAC_TIMER3_TRIGGER                :Timer 3 trigger
  *                      - \ref DAC_EPWM0_TRIGGER                 :EPWM0 trigger
  *                      - \ref DAC_EPWM1_TRIGGER                 :EPWM1 trigger
  * @return None
  * @note eSPL patch 0064 (ERR_CL_M46X_241): bits of u32TrgSrc outside ETRGSEL / TRGSEL / TRGEN are ignored;
  *       CTL is written once.
  * @details The DAC conversion can be started by writing DAC_DAT, software trigger or hardware trigger.
  *         When TRGEN (DAC_CTL[4]) is 0, the data conversion is started by writing DAC_DAT register.
  *         When TRGEN (DAC_CTL[4]) is 1, the data conversion is started by SWTRG (DAC_SWTRG[0]) is set to 1,
  *         external STDAC pin, timer event, or EPWM event.
  */
void DAC_Open(DAC_T *dac,
              uint32_t u32Ch,
              uint32_t u32TrgSrc)
{
    /* eSPL patch 0064 (ERR_CL_M46X_241): one masked write. The vendor code cleared the trigger fields
       and set them in a second read-modify-write (an interrupt between the two saw TRGEN 0 with DACEN
       set) and ORed u32TrgSrc unmasked (a wrong value set LALIGN, BYPASS or DMAEN). */
    const uint32_t u32TrgMsk = DAC_CTL_ETRGSEL_Msk | DAC_CTL_TRGSEL_Msk | DAC_CTL_TRGEN_Msk;  /* eSPL patch 0064 */
    (void)u32Ch;
    dac->CTL = (dac->CTL & ~u32TrgMsk) | (u32TrgSrc & u32TrgMsk) | DAC_CTL_DACEN_Msk;      /* eSPL patch 0064 */
}

/**
  * @brief Disable DAC analog power.
  * @param[in] dac The pointer of the specified DAC module.
  * @param[in] u32Ch Not used.
  * @return None
  * @details Disable DAC analog power for saving power consumption.
  */
void DAC_Close(DAC_T *dac, uint32_t u32Ch)
{
    (void)u32Ch;
    dac->CTL &= (~DAC_CTL_DACEN_Msk);
}

/**
  * @brief Set delay time for DAC to become stable.
  * @param[in] dac The pointer of the specified DAC module.
  * @param[in] u32Delay Decides the DAC conversion settling time, the range is from 0~(1023/PCLK1*1000000) micro seconds.
  * @return Real DAC conversion settling time (micro second, truncated; never below u32Delay); 0 only on error:
  *         the request does not fit into SETTLET (more than 1023 PCLK1 clocks), PCLK1 is 0 or u32Delay is 0
  *         (eSPL patch 0064, ERR_CL_M46X_243): TCTL is then not written (eSPL patch 0028).
  * @details For example, DAC controller clock speed is 160MHz and DAC conversion setting time is 1 us, SETTLET (DAC_TCTL[9:0]) value must be greater than 0xA0.
  * @note User needs to write appropriate value to meet DAC conversion settling time base on PCLK (APB clock) speed.
  */
uint32_t DAC_SetDelayTime(DAC_T *dac, uint32_t u32Delay)
{
    /* eSPL patch 0028 (ERR_CL_M46X_122): the vendor code computed PCLK1 * u32Delay in 32 bit (overflow
       above about 44 us at 96 MHz) and wrapped the result into the 10-bit SETTLET field (11 us at
       96 MHz gave 32 clocks). The clock count is now rounded up in 64 bit (the settling time is never
       shorter than requested); a request above 1023 clocks writes nothing and returns 0. */
    uint32_t u32Pclk = CLK_GetPCLK1Freq();                                               /* eSPL patch 0028 */
    uint64_t u64Clk = (((uint64_t)u32Pclk * u32Delay) + 999999ULL) / 1000000ULL;         /* eSPL patch 0028 */

    /* eSPL patch 0064 (ERR_CL_M46X_243): u32Delay 0 wrote SETTLET 0 and returned 0, the error value. A
       valid request now always returns at least u32Delay (the clock count is rounded up), so 0 means error. */
    if ((u32Pclk == 0UL) || (u32Delay == 0UL) || (u64Clk > DAC_TCTL_SETTLET_Msk))      /* eSPL patch 0028, 0064 */
    {
        return 0UL;                                                                      /* eSPL patch 0028 */
    }
    dac->TCTL = (uint32_t)u64Clk;                                                        /* eSPL patch 0028 */

    return ((dac->TCTL) * 1000000UL / u32Pclk);                                          /* eSPL patch 0028 */
}



/*@}*/ /* end of group DAC_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group DAC_Driver */

/*@}*/ /* end of group Standard_Driver */
