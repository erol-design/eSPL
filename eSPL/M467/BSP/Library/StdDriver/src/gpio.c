/**************************************************************************//**
 * @file     gpio.c
 * @version  V3.00
 * @brief    M460 series GPIO driver source file
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
*****************************************************************************/

#include "NuMicro.h"

int32_t g_GPIO_i32ErrCode = GPIO_OK;   /* eSPL patch 0039: result of the last checked call */

/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup GPIO_Driver GPIO Driver
  @{
*/

/** @addtogroup GPIO_EXPORTED_FUNCTIONS GPIO Exported Functions
  @{
*/

/**
 * @brief       Set GPIO operation mode
 *
 * @param[in]   port        GPIO port. It could be \ref PA, \ref PB, \ref PC, \ref PD, \ref PE, \ref PF, \ref PG, \ref PH, \ref PI or \ref PJ.
 * @param[in]   u32PinMask  The single or multiple pins of specified GPIO port. \n
 *                          It could be BIT0 ~ BIT15 for PA, PB, PE, PG and PH GPIO port. \n
 *                          It could be BIT0 ~ BIT14 for PC and PD GPIO port. \n
 *                          It could be BIT0 ~ BIT11 for PF GPIO port. \n
 *                          It could be BIT6 ~ BIT15 for PI GPIO port. \n
 *                          It could be BIT0 ~ BIT13 for PJ GPIO port. 
 * @param[in]   u32Mode     Operation mode. It could be
 *                          - \ref GPIO_MODE_INPUT
 *                          - \ref GPIO_MODE_OUTPUT
 *                          - \ref GPIO_MODE_OPEN_DRAIN
 *                          - \ref GPIO_MODE_QUASI
 *
 * @return      None
 *
 * @details     This function is used to set specified GPIO operation mode.
 */
void GPIO_SetMode(GPIO_T *port, uint32_t u32PinMask, uint32_t u32Mode)
{
    uint32_t u32Idx;

    /* eSPL patch 0039 (ERR_CL_M46X_043): a mode above 3 changed the neighbour pin's field */
    if((u32Mode > GPIO_MODE_QUASI) || ((u32PinMask & ~GPIO_PIN_MASK_ALL) != 0UL))   /* eSPL patch 0039 */
    {
        g_GPIO_i32ErrCode = GPIO_ERR_ARG;   /* eSPL patch 0039 */
        return;                             /* eSPL patch 0039 */
    }
    g_GPIO_i32ErrCode = GPIO_OK;            /* eSPL patch 0039 */
    for(u32Idx = 0ul; u32Idx < GPIO_PIN_MAX; u32Idx++)
    {
        if((u32PinMask & (1ul << u32Idx)) == (1ul << u32Idx))
        {
            port->MODE = (port->MODE & ~(0x3ul << (u32Idx << 1))) | (u32Mode << (u32Idx << 1));
        }
    }
}

/**
 * @brief       Enable GPIO interrupt
 *
 * @param[in]   port            GPIO port. It could be \ref PA, \ref PB, \ref PC, \ref PD, \ref PE, \ref PF, \ref PG, \ref PH, \ref PI or \ref PJ.
 * @param[in]   u32Pin          The pin of specified GPIO port. \n
 *                              It could be 0 ~ 15 for PA, PB, PE, PG and PH GPIO port. \n
 *                              It could be 0 ~ 14 for PC and PD GPIO port. \n
 *                              It could be 0 ~ 11 for PF GPIO port. \n
 *                              It could be 6 ~ 15 for PI GPIO port. \n
 *                              It could be 0 ~ 13 for PJ GPIO port.
 * @param[in]   u32IntAttribs   The interrupt attribute of specified GPIO pin. It could be
 *                              - \ref GPIO_INT_RISING
 *                              - \ref GPIO_INT_FALLING
 *                              - \ref GPIO_INT_BOTH_EDGE
 *                              - \ref GPIO_INT_HIGH
 *                              - \ref GPIO_INT_LOW
 *
 * @return      None
 *
 * @details     This function is used to enable specified GPIO pin interrupt.
 */
void GPIO_EnableInt(GPIO_T *port, uint32_t u32Pin, uint32_t u32IntAttribs)
{
    /* eSPL patch 0039 (ERR_CL_M46X_043): pin 16 set the rising-edge enable of pin 0 (INTEN[16]);
       attribute bits outside GPIO_INT_* changed other pins */
    if((u32Pin >= GPIO_PIN_MAX) || ((u32IntAttribs & ~GPIO_INT_ATTR_MSK) != 0UL))   /* eSPL patch 0039 */
    {
        g_GPIO_i32ErrCode = GPIO_ERR_ARG;   /* eSPL patch 0039 */
        return;                             /* eSPL patch 0039 */
    }
    g_GPIO_i32ErrCode = GPIO_OK;            /* eSPL patch 0039 */
    /* Configure interrupt mode of specified pin */
    port->INTTYPE = (port->INTTYPE & ~(1ul << u32Pin)) | (((u32IntAttribs >> 24) & 0xFFUL) << u32Pin);

    /* Enable interrupt function of specified pin */
    port->INTEN = (port->INTEN & ~(0x00010001ul << u32Pin)) | ((u32IntAttribs & 0xFFFFFFUL) << u32Pin);
}


/**
 * @brief       Disable GPIO interrupt
 *
 * @param[in]   port        GPIO port. It could be \ref PA, \ref PB, \ref PC, \ref PD, \ref PE, \ref PF, \ref PG, \ref PH, \ref PI or \ref PJ.
 * @param[in]   u32Pin      The pin of specified GPIO port. \n
 *                          It could be 0 ~ 15 for PA, PB, PE, PG and PH GPIO port. \n
 *                          It could be 0 ~ 14 for PC and PD GPIO port. \n
 *                          It could be 0 ~ 11 for PF GPIO port. \n
 *                          It could be 6 ~ 15 for PI GPIO port. \n
 *                          It could be 0 ~ 13 for PJ GPIO port.
 *
 * @return      None
 *
 * @details     This function is used to disable specified GPIO pin interrupt.
 */
void GPIO_DisableInt(GPIO_T *port, uint32_t u32Pin)
{
    if(u32Pin >= GPIO_PIN_MAX)              /* eSPL patch 0039 (ERR_CL_M46X_043) */
    {
        g_GPIO_i32ErrCode = GPIO_ERR_ARG;   /* eSPL patch 0039 */
        return;                             /* eSPL patch 0039 */
    }
    g_GPIO_i32ErrCode = GPIO_OK;            /* eSPL patch 0039 */
    /* Configure interrupt mode of specified pin */
    port->INTTYPE &= ~(1UL << u32Pin);

    /* Disable interrupt function of specified pin */
    port->INTEN &= ~((0x00010001UL) << u32Pin);

    /* eSPL patch 0037 (ERR_CL_M46X_158): a latched INTSRC bit requests the port interrupt even with
       INTEN 0 (board 2026-12-06); cleared (W1C) so a later NVIC enable does not run the ISR for this pin */
    port->INTSRC = (1UL << u32Pin);                                                  /* eSPL patch 0037 */
}

/**
 * @brief       Set GPIO slew rate control
 *
 * @param[in]   port        GPIO port. It could be \ref PA, \ref PB, \ref PC, \ref PD, \ref PE, \ref PF, \ref PG, \ref PH, \ref PI or \ref PJ.
 * @param[in]   u32PinMask  The single or multiple pins of specified GPIO port. \n
 *                          It could be BIT0 ~ BIT15 for PA, PB, PE, PG and PH GPIO port. \n
 *                          It could be BIT0 ~ BIT14 for PC and PD GPIO port. \n
 *                          It could be BIT0 ~ BIT11 for PF GPIO port. \n
 *                          It could be BIT6 ~ BIT15 for PI GPIO port. \n
 *                          It could be BIT0 ~ BIT13 for PJ GPIO port.
 * @param[in]   u32Mode     Slew rate mode. It could be
 *                          - \ref GPIO_SLEWCTL_NORMAL
 *                          - \ref GPIO_SLEWCTL_HIGH
 *                          - \ref GPIO_SLEWCTL_FAST
 *
 * @return      None
 *
 * @details     This function is used to set specified GPIO slew rate control.
 */
void GPIO_SetSlewCtl(GPIO_T *port, uint32_t u32PinMask, uint32_t u32Mode)
{
    uint32_t u32Idx;

    /* eSPL patch 0039 (ERR_CL_M46X_043): 11 is reserved, above 3 changed the neighbour pin */
    if((u32Mode > GPIO_SLEWCTL_FAST) || ((u32PinMask & ~GPIO_PIN_MASK_ALL) != 0UL))   /* eSPL patch 0039 */
    {
        g_GPIO_i32ErrCode = GPIO_ERR_ARG;   /* eSPL patch 0039 */
        return;                             /* eSPL patch 0039 */
    }
    g_GPIO_i32ErrCode = GPIO_OK;            /* eSPL patch 0039 */
    for(u32Idx = 0ul; u32Idx < GPIO_PIN_MAX; u32Idx++)
    {
        if(u32PinMask & (1ul << u32Idx))
        {
            port->SLEWCTL = (port->SLEWCTL & ~(0x3ul << (u32Idx << 1))) | (u32Mode << (u32Idx << 1));
        }
    }
}

/**
 * @brief       Set GPIO Pull-up and Pull-down control
 *
 * @param[in]   port        GPIO port. It could be \ref PA, \ref PB, \ref PC, \ref PD, \ref PE, \ref PF, \ref PG, \ref PH, \ref PI or \ref PJ.
 * @param[in]   u32PinMask  The single or multiple pins of specified GPIO port. \n
 *                          It could be BIT0 ~ BIT15 for PA, PB, PE, PG and PH GPIO port. \n
 *                          It could be BIT0 ~ BIT14 for PC and PD GPIO port. \n
 *                          It could be BIT0 ~ BIT11 for PF GPIO port. \n
 *                          It could be BIT6 ~ BIT15 for PI GPIO port. \n
 *                          It could be BIT0 ~ BIT13 for PJ GPIO port.
 * @param[in]   u32Mode     The pin mode of specified GPIO pin. It could be
 *                          - \ref GPIO_PUSEL_DISABLE
 *                          - \ref GPIO_PUSEL_PULL_UP
 *                          - \ref GPIO_PUSEL_PULL_DOWN
 *
 * @return      None
 *
 * @details     This function is used to set specified GPIO pull-up and pull-down control.
 */
void GPIO_SetPullCtl(GPIO_T *port, uint32_t u32PinMask, uint32_t u32Mode)
{
    uint32_t u32Idx;

    /* eSPL patch 0039 (ERR_CL_M46X_043): 11 is reserved, above 3 changed the neighbour pin */
    if((u32Mode > GPIO_PUSEL_PULL_DOWN) || ((u32PinMask & ~GPIO_PIN_MASK_ALL) != 0UL))   /* eSPL patch 0039 */
    {
        g_GPIO_i32ErrCode = GPIO_ERR_ARG;   /* eSPL patch 0039 */
        return;                             /* eSPL patch 0039 */
    }
    g_GPIO_i32ErrCode = GPIO_OK;            /* eSPL patch 0039 */
    for(u32Idx = 0ul; u32Idx < GPIO_PIN_MAX; u32Idx++)
    {
        if(u32PinMask & (1ul << u32Idx))
        {
            port->PUSEL = (port->PUSEL & ~(0x3ul << (u32Idx << 1))) | (u32Mode << (u32Idx << 1));
        }
    }
}

/**
 * @brief       Enable GPIO interrupt after clearing a stale pending flag (eSPL patch 0021)
 *
 * @param[in]   port            GPIO port, as GPIO_EnableInt
 * @param[in]   u32Pin          The pin of the port, 0 ~ 15
 * @param[in]   u32IntAttribs   As GPIO_EnableInt
 *
 * @return      None
 *
 * @details     ERR_CL_M46X_042: GPIO_EnableInt does not clear Px_INTSRC (write-1-to-clear, reset value
 *              undefined); an edge seen before the enable can run the handler at once. This function
 *              clears the pin's INTSRC bit (a write of that bit only, other pins untouched) and then
 *              calls GPIO_EnableInt. GPIO_EnableInt itself is unchanged: whether INTSRC latches while
 *              INTEN is 0 is not verified on the board yet.
 */
void GPIO_EnableIntClearPending(GPIO_T *port, uint32_t u32Pin, uint32_t u32IntAttribs)
{
    if(u32Pin >= GPIO_PIN_MAX)              /* eSPL patch 0039 (ERR_CL_M46X_043) */
    {
        g_GPIO_i32ErrCode = GPIO_ERR_ARG;   /* eSPL patch 0039 */
        return;                             /* eSPL patch 0039 */
    }
    port->INTSRC = (1UL << u32Pin);              /* eSPL patch 0021 */
    GPIO_EnableInt(port, u32Pin, u32IntAttribs); /* eSPL patch 0021 */
}

/**
 * @brief       Set the de-bounce clock and wait for the clock switch (eSPL patch 0039)
 *
 * @param[in]   port        GPIO port, PA .. PJ
 * @param[in]   u32ClkSrc   GPIO_DBCTL_DBCLKSRC_HCLK or GPIO_DBCTL_DBCLKSRC_LIRC
 * @param[in]   u32ClkSel   GPIO_DBCTL_DBCLKSEL_1 .. GPIO_DBCTL_DBCLKSEL_32768
 * @param[in]   u32IClkOn   GPIO_DBCTL_ICLK_ON or GPIO_DBCTL_ICLK_OFF
 *
 * @retval      GPIO_OK          DBCTL written, DBCLKBUSY cleared
 * @retval      GPIO_ERR_ARG     argument outside its field, nothing written
 * @retval      GPIO_ERR_TIMEOUT DBCLKBUSY still set after SystemCoreClock + 1 reads (de-bounce
 *                               clock not running, e.g. LIRC off); DBCTL is written
 *
 * @details     ERR_CL_M46X_045: GPIO_SET_DEBOUNCE_TIME always sets ICLKON (edge detection clock on
 *              for every pin, more current in low-power modes) and returns while DBCLKBUSY is set
 *              (TRM: de-bounce works only after the clock switch is done). This function takes ICLKON
 *              as an argument and polls DBCLKBUSY; the result is also in g_GPIO_i32ErrCode.
 */
int32_t GPIO_SetDebounceTime(GPIO_T *port, uint32_t u32ClkSrc, uint32_t u32ClkSel, uint32_t u32IClkOn)   /* eSPL patch 0039 */
{   /* eSPL patch 0039 */
    uint32_t u32Cnt;   /* eSPL patch 0039 */

    if(((u32ClkSrc & ~GPIO_DBCTL_DBCLKSRC_Msk) != 0UL) || ((u32ClkSel & ~GPIO_DBCTL_DBCLKSEL_Msk) != 0UL) ||   /* eSPL patch 0039 */
       ((u32IClkOn & ~GPIO_DBCTL_ICLKON_Msk) != 0UL))   /* eSPL patch 0039 */
    {   /* eSPL patch 0039 */
        g_GPIO_i32ErrCode = GPIO_ERR_ARG;   /* eSPL patch 0039 */
        return GPIO_ERR_ARG;   /* eSPL patch 0039 */
    }   /* eSPL patch 0039 */
    port->DBCTL = u32IClkOn | u32ClkSrc | u32ClkSel;   /* eSPL patch 0039 */
    for(u32Cnt = SystemCoreClock; (port->DBCTL & GPIO_DBCTL_DBCLKBUSY_Msk) != 0UL; u32Cnt--)   /* eSPL patch 0039 */
    {   /* eSPL patch 0039 */
        if(u32Cnt == 0UL)   /* eSPL patch 0039 */
        {   /* eSPL patch 0039 */
            g_GPIO_i32ErrCode = GPIO_ERR_TIMEOUT;   /* eSPL patch 0039 */
            return GPIO_ERR_TIMEOUT;   /* eSPL patch 0039 */
        }   /* eSPL patch 0039 */
    }   /* eSPL patch 0039 */
    g_GPIO_i32ErrCode = GPIO_OK;   /* eSPL patch 0039 */
    return GPIO_OK;   /* eSPL patch 0039 */
}   /* eSPL patch 0039 */

/**@}*/ /* end of group GPIO_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group GPIO_Driver */

/*@}*/ /* end of group Standard_Driver */
