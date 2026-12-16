/**************************************************************************//**
 * @file     qei.c
 * @version  V3.00
 * @brief    Enhanced Quadrature Encoder Interface (EQEI) driver source file
 *
 * SPDX-License-Identifier: Apache-2.0
 * @copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
*****************************************************************************/
#include "NuMicro.h"


/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup EQEI_Driver EQEI Driver
  @{
*/

/** @addtogroup EQEI_EXPORTED_FUNCTIONS EQEI Exported Functions
  @{
*/

/* eSPL patch 0035 (ERR_CL_M46X_120): instance -> IRQ number, -1 for an unknown pointer */
static int32_t eqei_irq(EQEI_T* eqei)                                   /* eSPL patch 0035 */
{
    if(eqei == (EQEI_T*)EQEI0) return (int32_t)EQEI0_IRQn;              /* eSPL patch 0035 */
    if(eqei == (EQEI_T*)EQEI1) return (int32_t)EQEI1_IRQn;              /* eSPL patch 0035 */
    if(eqei == (EQEI_T*)EQEI2) return (int32_t)EQEI2_IRQn;              /* eSPL patch 0035 */
    if(eqei == (EQEI_T*)EQEI3) return (int32_t)EQEI3_IRQn;              /* eSPL patch 0035 */
    return -1;                                                          /* eSPL patch 0035 */
}

/**
  * @brief      Close EQEI function
  * @param[in]  eqei         The pointer of the specified EQEI module.
  * @return     None
  * @details    This function reset EQEI configuration and stop EQEI counting.
  */
void EQEI_Close(EQEI_T* eqei)
{
    int32_t i32Irq = eqei_irq(eqei);   /* eSPL patch 0080 */

    /* Reset EQEI configuration */
    eqei->CTL = (uint32_t)0;
    /* eSPL patch 0080 (ERR_CL_M46X_345): CTL2 interrupt enables and the NVIC line were left on (a pending phase
       error / unit time interrupt still entered the handler after the close). CTL2 counting mode is kept. */
    eqei->CTL2 &= ~(EQEI_CTL2_PHEIEN_Msk | EQEI_CTL2_UTIEIEN_Msk);   /* eSPL patch 0080 */
    if(i32Irq >= 0)                                                   /* eSPL patch 0080 */
    {
        NVIC_DisableIRQ((IRQn_Type)i32Irq);                           /* eSPL patch 0080 */
    }
}

/**
  * @brief      Disable EQEI interrupt
  * @param[in]  eqei         The pointer of the specified EQEI module.
  * @param[in]  u32IntSel   Interrupt type selection.
  *                         - \ref EQEI_CTL_DIRIEN_Msk   : Direction change interrupt
  *                         - \ref EQEI_CTL_OVUNIEN_Msk  : Counter overflow or underflow interrupt
  *                         - \ref EQEI_CTL_CMPIEN_Msk   : Compare-match interrupt
  *                         - \ref EQEI_CTL_IDXIEN_Msk   : Index detected interrupt
  * @return     None
  * @details    This function disable EQEI specified interrupt.
  */
void EQEI_DisableInt(EQEI_T* eqei, uint32_t u32IntSel)
{
    /* eSPL patch 0035 (ERR_CL_M46X_120): the NVIC line is disabled only when no interrupt source
       of the instance (CTL DIRIEN / OVUNIEN / CMPIEN / IDXIEN, CTL2 PHEIEN / UTIEIEN) is left
       (vendor: always, e.g. disabling overflow stopped the index interrupt); an unknown pointer
       is ignored (vendor: EQEI3). */
    int32_t i32Irq = eqei_irq(eqei);                                    /* eSPL patch 0035 */

    if(i32Irq < 0)                                                      /* eSPL patch 0035 */
    {
        return;                                                         /* eSPL patch 0035 */
    }
    /* Disable EQEI specified interrupt */
    EQEI_DISABLE_INT(eqei, u32IntSel);

    if(((eqei->CTL & (EQEI_CTL_DIRIEN_Msk | EQEI_CTL_OVUNIEN_Msk | EQEI_CTL_CMPIEN_Msk | EQEI_CTL_IDXIEN_Msk)) == 0UL) &&
       ((eqei->CTL2 & (EQEI_CTL2_PHEIEN_Msk | EQEI_CTL2_UTIEIEN_Msk)) == 0UL))   /* eSPL patch 0035 */
    {
        NVIC_DisableIRQ((IRQn_Type)i32Irq);                             /* eSPL patch 0035 */
    }
}

/**
  * @brief      Enable EQEI interrupt
  * @param[in]  eqei         The pointer of the specified EQEI module.
  * @param[in]  u32IntSel   Interrupt type selection.
  *                         - \ref EQEI_CTL_DIRIEN_Msk   : Direction change interrupt
  *                         - \ref EQEI_CTL_OVUNIEN_Msk  : Counter overflow or underflow interrupt
  *                         - \ref EQEI_CTL_CMPIEN_Msk   : Compare-match interrupt
  *                         - \ref EQEI_CTL_IDXIEN_Msk   : Index detected interrupt
  * @return     None
  * @details    This function enable EQEI specified interrupt.
  */
void EQEI_EnableInt(EQEI_T* eqei, uint32_t u32IntSel)
{
    int32_t i32Irq = eqei_irq(eqei);                                    /* eSPL patch 0035 */

    if(i32Irq < 0)                                                      /* eSPL patch 0035: unknown instance, nothing written */
    {
        return;                                                         /* eSPL patch 0035 */
    }
    /* Enable EQEI specified interrupt */
    EQEI_ENABLE_INT(eqei, u32IntSel);

    /* Enable NVIC EQEI IRQ */
    NVIC_EnableIRQ((IRQn_Type)i32Irq);                                  /* eSPL patch 0035 */
}

/**
  * @brief      Open EQEI in specified mode and enable input
  * @param[in]  eqei         The pointer of the specified EQEI module.
  * @param[in]  u32Mode     EQEI counting mode.
  *                         - \ref EQEI_CTL_X4_FREE_COUNTING_MODE
  *                         - \ref EQEI_CTL_X2_FREE_COUNTING_MODE
  *                         - \ref EQEI_CTL_X4_COMPARE_COUNTING_MODE
  *                         - \ref EQEI_CTL_X2_COMPARE_COUNTING_MODE
  *                         - \ref EQEI_CTL_PHASE_COUNTING_MODE_TYPE1
  *                         - \ref EQEI_CTL_PHASE_COUNTING_MODE_TYPE2
  *                         - \ref EQEI_CTL_DIRECTIONAL_COUNTING_MODE
  * @param[in]  u32Value    The counter maximum value in compare-counting mode.
  * @return     None
  * @details    This function set EQEI in specified mode and enable input.
  */
void EQEI_Open(EQEI_T* eqei, uint32_t u32Mode, uint32_t u32Value)
{
    /* Set EQEI function configuration */
    /* Set EQEI counting mode */
    /* Enable IDX, QEA and QEB input to EQEI controller */
    eqei->CTL = (eqei->CTL & (~EQEI_CTL_MODE_Msk)) | ((u32Mode) | EQEI_CTL_CHAEN_Msk | EQEI_CTL_CHBEN_Msk | EQEI_CTL_IDXEN_Msk);

    /* Set EQEI maximum count value in in compare-counting mode */
    eqei->CNTMAX = u32Value;
}

/**
  * @brief      Start EQEI function
  * @param[in]  eqei     The pointer of the specified EQEI module.
  * @return     None
  * @details    This function enable EQEI function and start EQEI counting.
  */
void EQEI_Start(EQEI_T* eqei)
{
    /* Enable EQEI controller function */
    eqei->CTL |= EQEI_CTL_QEIEN_Msk;
}

/**
  * @brief      Stop EQEI function
  * @param[in]  eqei     The pointer of the specified EQEI module.
  * @return     None
  * @details    This function disable EQEI function and stop EQEI counting.
  */
void EQEI_Stop(EQEI_T* eqei)
{
    /* Disable EQEI controller function */
    eqei->CTL &= (~EQEI_CTL_QEIEN_Msk);
}


/*@}*/ /* end of group EQEI_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group EQEI_Driver */

/*@}*/ /* end of group Standard_Driver */

/*** (C) COPYRIGHT 2021 Nuvoton Technology Corp. ***/
