/**************************************************************************//**
 * @file     acmp.c
 * @version  V1.00
 * @brief    M480 series Analog Comparator(ACMP) driver source file
 *
 * SPDX-License-Identifier: Apache-2.0
 * @copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
*****************************************************************************/
#include "NuMicro.h"


/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup ACMP_Driver ACMP Driver
  @{
*/


/** @addtogroup ACMP_EXPORTED_FUNCTIONS ACMP Exported Functions
  @{
*/


/**
  * @brief  Configure the specified ACMP module
  *
  * @param[in]  acmp The pointer of the specified ACMP module
  * @param[in]  u32ChNum Comparator number.
  * @param[in]  u32NegSrc Comparator negative input selection.  Including:
  *                  - \ref ACMP_CTL_NEGSEL_PIN
  *                  - \ref ACMP_CTL_NEGSEL_CRV
  *                  - \ref ACMP_CTL_NEGSEL_VBG
  *                  - \ref ACMP_CTL_NEGSEL_DAC
  * @param[in]  u32HysSel The hysteresis function option. Including:
  *                  - \ref ACMP_CTL_HYSTERESIS_30MV
  *                  - \ref ACMP_CTL_HYSTERESIS_20MV
  *                  - \ref ACMP_CTL_HYSTERESIS_10MV
  *                  - \ref ACMP_CTL_HYSTERESIS_DISABLE
  *
  * @retval     ACMP_OK       Comparator enabled (eSPL patch 0045)
  * @retval     ACMP_ERR_ARG  u32ChNum above 1, u32NegSrc outside NEGSEL or u32HysSel outside HYSSEL, nothing
  *                           written (eSPL patch 0045, ERR_CL_M46X_123)
  *
  * @details    Configure hysteresis function, select the source of negative input and enable analog comparator.
  * @note       eSPL patch 0045: MODESEL = 2 (active mode); change it afterwards with ACMP_SET_POWER_MODE and wait
  *             the setup time of that mode (Contract in acmp.h).
  */
int32_t ACMP_Open(ACMP_T *acmp, uint32_t u32ChNum, uint32_t u32NegSrc, uint32_t u32HysSel)   /* eSPL patch 0045: was void */
{
    volatile int32_t delay;
    uint32_t u32Ie;   /* eSPL patch 0063 */

    if ((u32ChNum > 1UL) || ((u32NegSrc & ~ACMP_CTL_NEGSEL_Msk) != 0UL) ||   /* eSPL patch 0045: CTL[2] is past the array */
        ((u32HysSel & ~ACMP_CTL_HYSSEL_Msk) != 0UL))                         /* eSPL patch 0045 */
    {
        return ACMP_ERR_ARG;                                                 /* eSPL patch 0045 */
    }
    /* eSPL patch 0063 (ERR_CL_M46X_237): a re-open of a channel with ACMPIE set changed NEGSEL / HYSSEL /
       MODESEL with the interrupt enabled: the output toggling while the comparator settles raised an
       interrupt for a crossing that never happened. ACMPIE is held off during the change and the settle
       wait, the channel's ACMPIF (W1C) is cleared, then ACMPIE is restored. */
    u32Ie = acmp->CTL[u32ChNum] & ACMP_CTL_ACMPIE_Msk;                                          /* eSPL patch 0063 */
    acmp->CTL[u32ChNum] &= ~ACMP_CTL_ACMPIE_Msk;                                                /* eSPL patch 0063 */
    acmp->CTL[u32ChNum] = (acmp->CTL[u32ChNum] & (~(ACMP_CTL_NEGSEL_Msk | ACMP_CTL_HYSSEL_Msk | ACMP_CTL_MODESEL_Msk))) | (2 << ACMP_CTL_MODESEL_Pos) | (u32NegSrc | u32HysSel | ACMP_CTL_ACMPEN_Msk);

    /* Delay for analog macro stable */
    for(delay = SystemCoreClock / 0x40000; delay > 0; delay--) {}
    if(u32Ie != 0UL)                                                                            /* eSPL patch 0063 */
    {
        acmp->STATUS = (ACMP_STATUS_ACMPIF0_Msk << u32ChNum);                                   /* eSPL patch 0063: W1C, this channel only */
        acmp->CTL[u32ChNum] |= ACMP_CTL_ACMPIE_Msk;                                             /* eSPL patch 0063 */
    }
    return ACMP_OK;   /* eSPL patch 0045 */
}

/**
  * @brief  Close analog comparator
  *
  * @param[in]  acmp The pointer of the specified ACMP module
  * @param[in]  u32ChNum Comparator number.
  *
  * @retval     ACMP_OK       Disabled (eSPL patch 0045)
  * @retval     ACMP_ERR_ARG  u32ChNum above 1, nothing written (eSPL patch 0045)
  *
  * @details  This function will clear ACMPEN bit of ACMP_CTL register to disable analog comparator.
  */
int32_t ACMP_Close(ACMP_T *acmp, uint32_t u32ChNum)   /* eSPL patch 0045: was void */
{
    if (u32ChNum > 1UL)                               /* eSPL patch 0045 */
    {
        return ACMP_ERR_ARG;                          /* eSPL patch 0045 */
    }
    acmp->CTL[u32ChNum] &= (~ACMP_CTL_ACMPEN_Msk);
    return ACMP_OK;                                   /* eSPL patch 0045 */
}



/*@}*/ /* end of group ACMP_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group ACMP_Driver */

/*@}*/ /* end of group Standard_Driver */

/*** (C) COPYRIGHT 2016 Nuvoton Technology Corp. ***/

