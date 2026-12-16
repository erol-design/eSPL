/**************************************************************************//**
 * @file     ecap.c
 * @version  V3.00
 * @brief    Enhanced Input Capture Timer (ECAP) driver source file
 *
 * SPDX-License-Identifier: Apache-2.0
 * @copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
*****************************************************************************/
#include "NuMicro.h"


/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup ECAP_Driver ECAP Driver
  @{
*/

/** @addtogroup ECAP_EXPORTED_FUNCTIONS ECAP Exported Functions
  @{
*/

/**
  * @brief      Enable ECAP function
  * @param[in]  ecap        The pointer of the specified ECAP module.
  * @param[in]  u32FuncMask Input capture function select
  *                         - \ref ECAP_DISABLE_COMPARE
  *                         - \ref ECAP_COMPARE_FUNCTION
  * @return     None
  * @details    This macro enable input capture function and select compare and reload function.
  */
void ECAP_Open(ECAP_T* ecap, uint32_t u32FuncMask)
{
    /* eSPL patch 0051 (ERR_CL_M46X_121): clear the compare function (CMPEN; the vendor comment said
       "input capture mode"), then enable capture with u32FuncMask masked to CMPEN (vendor: any bit
       of CTL0 could be set) */
    ecap->CTL0 = ecap->CTL0 & ~(ECAP_CTL0_CMPEN_Msk);

    /* Enable Input Capture and set mode */
    ecap->CTL0 |= ECAP_CTL0_CAPEN_Msk | (u32FuncMask & ECAP_CTL0_CMPEN_Msk);   /* eSPL patch 0051 */
}



/**
  * @brief      Disable ECAP function
  * @param[in]  ecap        The pointer of the specified ECAP module.
  * @return     None
  * @details    This macro disable input capture function.
  */
void ECAP_Close(ECAP_T* ecap)
{
    /* Disable Input Capture*/
    ecap->CTL0 &= ~ECAP_CTL0_CAPEN_Msk;
}

/**
  * @brief This macro is used to enable input channel interrupt
  * @param[in] ecap      Specify ECAP port
  * @param[in] u32Mask  The input channel Mask
  *                  - \ref ECAP_CTL0_CAPIEN0_Msk
  *                  - \ref ECAP_CTL0_CAPIEN1_Msk
  *                  - \ref ECAP_CTL0_CAPIEN2_Msk
  *                  - \ref ECAP_CTL0_OVIEN_Msk
  *                  - \ref ECAP_CTL0_CMPIEN_Msk
  * @return None
  * @details This macro will enable the input channel_n interrupt.
  */
/* eSPL patch 0035 (ERR_CL_M46X_119, 120): instance -> IRQ number; -1 for a pointer that is not
   ECAP0..3 (vendor: mapped to ECAP3). */
static int32_t ecap_irq(ECAP_T* ecap)                                   /* eSPL patch 0035 */
{
    if(ecap == (ECAP_T*)ECAP0) return (int32_t)ECAP0_IRQn;              /* eSPL patch 0035 */
    if(ecap == (ECAP_T*)ECAP1) return (int32_t)ECAP1_IRQn;              /* eSPL patch 0035 */
    if(ecap == (ECAP_T*)ECAP2) return (int32_t)ECAP2_IRQn;              /* eSPL patch 0035 */
    if(ecap == (ECAP_T*)ECAP3) return (int32_t)ECAP3_IRQn;              /* eSPL patch 0035 */
    return -1;                                                          /* eSPL patch 0035 */
}

#define ECAP_ALL_IEN_Msk (ECAP_CTL0_CAPIEN0_Msk | ECAP_CTL0_CAPIEN1_Msk | ECAP_CTL0_CAPIEN2_Msk |                           ECAP_CTL0_OVIEN_Msk | ECAP_CTL0_CMPIEN_Msk)  /* eSPL patch 0035 */

void ECAP_EnableINT(ECAP_T* ecap, uint32_t u32Mask)
{
    int32_t i32Irq = ecap_irq(ecap);                                    /* eSPL patch 0035 */

    if(i32Irq < 0)                                                      /* eSPL patch 0035: unknown instance, nothing written */
    {
        return;                                                         /* eSPL patch 0035 */
    }
    /* Enable input channel interrupt */
    ecap->CTL0 |= (u32Mask & ECAP_ALL_IEN_Msk);   /* eSPL patch 0080 (ERR_CL_M46X_344): interrupt enables only */

    /* Enable NVIC ECAP IRQ */
    NVIC_EnableIRQ((IRQn_Type)i32Irq);                                  /* eSPL patch 0035 */
}

/**
  * @brief This macro is used to disable input channel interrupt
  * @param[in] ecap      Specify ECAP port
  * @param[in] u32Mask  The input channel number
  *                  - \ref ECAP_CTL0_CAPIEN0_Msk
  *                  - \ref ECAP_CTL0_CAPIEN1_Msk
  *                  - \ref ECAP_CTL0_CAPIEN2_Msk
  *                  - \ref ECAP_CTL0_OVIEN_Msk
  *                  - \ref ECAP_CTL0_CMPIEN_Msk
  * @return None
  * @details This macro will disable the input channel_n interrupt.
  */
void ECAP_DisableINT(ECAP_T* ecap, uint32_t u32Mask)
{
    /* eSPL patch 0035 (ERR_CL_M46X_119, 120): the vendor if / if / if-else chain also disabled the
       ECAP3 IRQ for ECAP0 and ECAP1, and the NVIC line was disabled while other sources of the
       instance were still enabled. Now only the instance's own line, and only when no source is
       left. */
    int32_t i32Irq = ecap_irq(ecap);                                    /* eSPL patch 0035 */

    if(i32Irq < 0)                                                      /* eSPL patch 0035 */
    {
        return;                                                         /* eSPL patch 0035 */
    }
    /* Disable input channel interrupt */
    ecap->CTL0 &= ~(u32Mask & ECAP_ALL_IEN_Msk);  /* eSPL patch 0080 (ERR_CL_M46X_344) */

    if((ecap->CTL0 & ECAP_ALL_IEN_Msk) == 0UL)                          /* eSPL patch 0035 */
    {
        NVIC_DisableIRQ((IRQn_Type)i32Irq);                             /* eSPL patch 0035 */
    }
}

/*@}*/ /* end of group ECAP_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group ECAP_Driver */

/*@}*/ /* end of group Standard_Driver */

/*** (C) COPYRIGHT 2021 Nuvoton Technology Corp. ***/
