/**************************************************************************//**
 * @file     wdt.c
 * @version  V3.00
 * @brief    Watchdog Timer(WDT) driver source file
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
 *****************************************************************************/
#include "NuMicro.h"


/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup WDT_Driver WDT Driver
  @{
*/

/** @addtogroup WDT_EXPORTED_FUNCTIONS WDT Exported Functions
  @{
*/

/**
  * @brief      Initialize WDT and start counting
  *
  * @param[in]  u32TimeoutInterval  Time-out interval period of WDT module. Valid values are:
  *                                 - \ref WDT_TIMEOUT_2POW4
  *                                 - \ref WDT_TIMEOUT_2POW6
  *                                 - \ref WDT_TIMEOUT_2POW8
  *                                 - \ref WDT_TIMEOUT_2POW10
  *                                 - \ref WDT_TIMEOUT_2POW12
  *                                 - \ref WDT_TIMEOUT_2POW14
  *                                 - \ref WDT_TIMEOUT_2POW16
  *                                 - \ref WDT_TIMEOUT_2POW18
  *                                 - \ref WDT_TIMEOUT_2POW20
  * @param[in]  u32ResetDelay       Configure WDT time-out reset delay period. Valid values are:
  *                                 - \ref WDT_RESET_DELAY_1026CLK
  *                                 - \ref WDT_RESET_DELAY_130CLK
  *                                 - \ref WDT_RESET_DELAY_18CLK
  *                                 - \ref WDT_RESET_DELAY_3CLK
  * @param[in]  u32EnableReset      Enable WDT time-out reset system function. Valid values are TRUE and FALSE.
  * @param[in]  u32EnableWakeup     Enable WDT time-out wake-up system function. Valid values are TRUE and FALSE.
  *
  * @retval     WDT_OK              WDT operation OK.
  * @retval     WDT_ERR_TIMEOUT     WDT operation abort due to timeout error.
  * @retval     WDT_FAIL            Invalid interval / delay value, or read back differs (eSPL patch 0004, 0020).
  *
  * @details    This function makes WDT module start counting with different time-out interval, reset delay period and choose to \n
  *             enable or disable WDT time-out reset system or wake-up system.
  * @note       Please make sure that Register Write-Protection Function has been disabled before using this function.
  */
int32_t WDT_Open(uint32_t u32TimeoutInterval,
              uint32_t u32ResetDelay,
              uint32_t u32EnableReset,
              uint32_t u32EnableWakeup)
{
    uint32_t u32TimeOutCnt = WDT_TIMEOUT;
    uint32_t u32Ctl;   /* eSPL patch 0020 */

    /* eSPL patch 0020 (ERR_CL_M46X_036): the enables are TRUE / FALSE; the vendor code shifted them
       unmasked (8 landed on WKEN, 2 on RSTF). Any non-zero value now means enabled. ICEDEBUG is
       kept as set before the call (vendor cleared it; reset value 0, so default behaviour is unchanged). */
    if(((u32TimeoutInterval & ~WDT_CTL_TOUTSEL_Msk) != 0UL) || (u32TimeoutInterval > WDT_TIMEOUT_2POW20) ||
       ((u32ResetDelay & ~WDT_ALTCTL_RSTDSEL_Msk) != 0UL))
    {
        return WDT_FAIL;   /* eSPL patch 0020: not a WDT_TIMEOUT_* / WDT_RESET_DELAY_* value, nothing written */
    }
    u32EnableReset = (u32EnableReset != 0UL) ? 1UL : 0UL;     /* eSPL patch 0020 */
    u32EnableWakeup = (u32EnableWakeup != 0UL) ? 1UL : 0UL;   /* eSPL patch 0020 */
    u32Ctl = u32TimeoutInterval | WDT_CTL_WDTEN_Msk |   /* eSPL patch 0020 */
             (u32EnableReset << WDT_CTL_RSTEN_Pos) | (u32EnableWakeup << WDT_CTL_WKEN_Pos);   /* eSPL patch 0020 */

    WDT->ALTCTL = u32ResetDelay;

    WDT->CTL = u32Ctl | (WDT->CTL & WDT_CTL_ICEDEBUG_Msk);   /* eSPL patch 0020 */

    while((WDT->CTL & WDT_CTL_SYNC_Msk) == WDT_CTL_SYNC_Msk) /* Wait enable WDTEN bit completed, it needs 2 * WDT_CLK. */
    {
        if(--u32TimeOutCnt == 0) return WDT_ERR_TIMEOUT;
    }

    /* eSPL patch 0004 (ERR_CL_M46X_034): CTL and ALTCTL are write-protected; with SYS_REGLCTL
       locked the writes above are ignored, SYNC never sets and the vendor code returned WDT_OK
       for a watchdog that does not run. Read back and compare with the request. */
    if(((WDT->CTL & (WDT_CTL_TOUTSEL_Msk | WDT_CTL_WDTEN_Msk | WDT_CTL_RSTEN_Msk | WDT_CTL_WKEN_Msk)) !=
        u32Ctl) ||   /* eSPL patch 0020: normalised request */
       ((WDT->ALTCTL & WDT_ALTCTL_RSTDSEL_Msk) != u32ResetDelay))
    {
        return WDT_FAIL;   /* eSPL patch 0004 */
    }

    return WDT_OK;
}

/**@}*/ /* end of group WDT_EXPORTED_FUNCTIONS */

/**@}*/ /* end of group WDT_Driver */

/**@}*/ /* end of group Standard_Driver */
