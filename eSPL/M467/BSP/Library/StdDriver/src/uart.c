/**************************************************************************//**
 * @file     uart.c
 * @version  V3.00
 * @brief    M460 series UART driver source file
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
*****************************************************************************/

#include <stdio.h>
#include "NuMicro.h"

/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup UART_Driver UART Driver
  @{
*/

/* eSPL patch 0024 (ERR_CL_M46X_055, 056, 057): result of the last UART_Open, UART_SetLineConfig,
   UART_SelectIrDAMode or UART_Read, and the receive error flags seen by the last UART_Read */
int32_t g_UART_i32ErrCode = UART_OK;     /* eSPL patch 0024 */
uint32_t g_UART_u32RxErrFlags = 0UL;     /* eSPL patch 0024 */

/* eSPL patch 0024 (ERR_CL_M46X_055): BAUD register value for u32Baud from UART_CLK u32Clk.
   Mode 2 (BRD = round(clk / baud) - 2) needs BRD >= UART_BAUD_MODE2_MIN_BRD (TRM baud rate table);
   mode 0 (16x) is used when the mode 2 divider is above 0xFFFF, or always with u32Mode0Only (IrDA).
   The achieved rate must be within UART_BAUD_TOL_PERMILLE of the request. */
static int32_t UART_CalcBaud(uint32_t u32Clk, uint32_t u32Baud, uint32_t u32Mode0Only, uint32_t *pu32Reg)   /* eSPL patch 0024 */
{
    uint64_t u64Div, u64Act, u64Err;                                                     /* eSPL patch 0024 */

    if((u32Clk == 0UL) || (u32Baud == 0UL))                                              /* eSPL patch 0024 */
    {
        return UART_ERR_BAUD;                                                            /* eSPL patch 0024 */
    }
    u64Div = ((uint64_t)u32Clk + (u32Baud / 2UL)) / u32Baud;                             /* eSPL patch 0024: BRD + 2, mode 2 */
    if((u32Mode0Only == 0UL) && (u64Div <= (0xFFFFULL + 2ULL)))                          /* eSPL patch 0024 */
    {
        if(u64Div < (UART_BAUD_MODE2_MIN_BRD + 2ULL))                                    /* eSPL patch 0024 */
        {
            return UART_ERR_BAUD;                                                        /* eSPL patch 0024 */
        }
        *pu32Reg = UART_BAUD_MODE2 | (uint32_t)(u64Div - 2ULL);                          /* eSPL patch 0024 */
        u64Act = (uint64_t)u32Clk / u64Div;                                              /* eSPL patch 0024 */
    }
    else
    {
        u64Div = ((uint64_t)u32Clk + ((uint64_t)u32Baud * 8ULL)) / ((uint64_t)u32Baud * 16ULL);   /* eSPL patch 0024: BRD + 2, mode 0 */
        if((u64Div < 2ULL) || (u64Div > (0xFFFFULL + 2ULL)))                             /* eSPL patch 0024 */
        {
            return UART_ERR_BAUD;                                                        /* eSPL patch 0024 */
        }
        *pu32Reg = UART_BAUD_MODE0 | (uint32_t)(u64Div - 2ULL);                          /* eSPL patch 0024 */
        u64Act = (uint64_t)u32Clk / (u64Div * 16ULL);                                    /* eSPL patch 0024 */
    }
    u64Err = (u64Act > u32Baud) ? (u64Act - u32Baud) : (u32Baud - u64Act);               /* eSPL patch 0024 */
    if((u64Err * 1000ULL) > ((uint64_t)u32Baud * UART_BAUD_TOL_PERMILLE))                /* eSPL patch 0024 */
    {
        return UART_ERR_BAUD;                                                            /* eSPL patch 0024 */
    }
    return UART_OK;                                                                      /* eSPL patch 0024 */
}

/* eSPL patch 0024 (ERR_CL_M46X_057): before a reconfiguration wait until the last byte has left
   the shifter (TXEMPTYF) and the receiver is idle (RXIDLE), reset both FIFOs (uart_reg.h FIFO
   notes), wait for the self-clearing reset bits and clear the receive error flags. Each wait is
   bounded (SystemCoreClock loop steps); a time-out before the FIFO reset leaves the UART unchanged. */
static int32_t UART_Quiesce(UART_T *uart)                                                /* eSPL patch 0024 */
{
    uint32_t u32Cnt;                                                                     /* eSPL patch 0024 */
    const uint32_t u32Busy = UART_FIFOSTS_TXEMPTYF_Msk | UART_FIFOSTS_RXIDLE_Msk;        /* eSPL patch 0024 */

    for(u32Cnt = SystemCoreClock; (uart->FIFOSTS & u32Busy) != u32Busy; u32Cnt--)       /* eSPL patch 0024 */
    {
        if(u32Cnt == 0UL)                                                                /* eSPL patch 0024 */
        {
            return UART_ERR_TIMEOUT;                                                     /* eSPL patch 0024 */
        }
    }
    uart->FIFO |= (UART_FIFO_RXRST_Msk | UART_FIFO_TXRST_Msk);                           /* eSPL patch 0024 */
    for(u32Cnt = SystemCoreClock; (uart->FIFO & (UART_FIFO_RXRST_Msk | UART_FIFO_TXRST_Msk)) != 0UL; u32Cnt--)   /* eSPL patch 0024 */
    {
        if(u32Cnt == 0UL)                                                                /* eSPL patch 0024 */
        {
            return UART_ERR_TIMEOUT;                                                     /* eSPL patch 0024 */
        }
    }
    uart->FIFOSTS = UART_RX_ERR_MSK | UART_FIFOSTS_TXOVIF_Msk;                           /* eSPL patch 0024: W1C */
    return UART_OK;                                                                      /* eSPL patch 0024 */
}

/** @addtogroup UART_EXPORTED_FUNCTIONS UART Exported Functions
  @{
*/

/**
 *    @brief        Clear UART specified interrupt flag
 *
 *    @param[in]    uart                The pointer of the specified UART module.
 *    @param[in]    u32InterruptFlag    The specified interrupt of UART module.
 *                                      - \ref UART_INTSTS_SWBEINT_Msk   : Single-wire Bit Error Detect Interrupt Indicator
 *                                      - \ref UART_INTSTS_LININT_Msk    : LIN Bus Interrupt Indicator
 *                                      - \ref UART_INTSTS_WKINT_Msk     : Wake-up Interrupt Indicator
 *                                      - \ref UART_INTSTS_BUFERRINT_Msk : Buffer Error Interrupt Indicator
 *                                      - \ref UART_INTSTS_MODEMINT_Msk  : Modem Status Interrupt Indicator
 *                                      - \ref UART_INTSTS_RLSINT_Msk    : Receive Line Status Interrupt Indicator
 *
 *    @return       None
 *
 *    @details      The function is used to clear UART specified interrupt flag.
 */

void UART_ClearIntFlag(UART_T* uart, uint32_t u32InterruptFlag)
{
    if(u32InterruptFlag & UART_INTSTS_SWBEINT_Msk)  /* Clear Single-wire Bit Error Detect Interrupt */
    {
        uart->INTSTS = UART_INTSTS_SWBEIF_Msk;
    }

    if(u32InterruptFlag & UART_INTSTS_RLSINT_Msk)   /* Clear Receive Line Status Interrupt */
    {
        uart->FIFOSTS = UART_FIFOSTS_BIF_Msk | UART_FIFOSTS_FEF_Msk | UART_FIFOSTS_PEF_Msk | UART_FIFOSTS_ADDRDETF_Msk;
    }

    if(u32InterruptFlag & UART_INTSTS_MODEMINT_Msk) /* Clear Modem Status Interrupt */
    {
        uart->MODEMSTS |= UART_MODEMSTS_CTSDETF_Msk;
    }

    if(u32InterruptFlag & UART_INTSTS_BUFERRINT_Msk)    /* Clear Buffer Error Interrupt */
    {
        uart->FIFOSTS = UART_FIFOSTS_RXOVIF_Msk | UART_FIFOSTS_TXOVIF_Msk;
    }

    if(u32InterruptFlag & UART_INTSTS_WKINT_Msk)    /* Clear Wake-up Interrupt */
    {
        uart->WKSTS = UART_WKSTS_CTSWKF_Msk  | UART_WKSTS_DATWKF_Msk  |
                      UART_WKSTS_RFRTWKF_Msk |UART_WKSTS_RS485WKF_Msk |
                      UART_WKSTS_TOUTWKF_Msk;
    }

    if(u32InterruptFlag & UART_INTSTS_LININT_Msk)   /* Clear LIN Bus Interrupt */
    {
        uart->INTSTS = UART_INTSTS_LINIF_Msk;
        uart->LINSTS = UART_LINSTS_BITEF_Msk    | UART_LINSTS_BRKDETF_Msk  |
                       UART_LINSTS_SLVSYNCF_Msk | UART_LINSTS_SLVIDPEF_Msk |
                       UART_LINSTS_SLVHEF_Msk   | UART_LINSTS_SLVHDETF_Msk ;
    }
}


/**
 *  @brief      Disable UART interrupt
 *
 *  @param[in]  uart The pointer of the specified UART module.
 *
 *  @return     None
 *
 *  @details    The function is used to disable UART interrupt.
 */
void UART_Close(UART_T* uart)
{
    uart->INTEN = 0ul;
}


/**
 *  @brief      Disable UART auto flow control function
 *
 *  @param[in]  uart The pointer of the specified UART module.
 *
 *  @return     None
 *
 *  @details    The function is used to disable UART auto flow control.
 */
void UART_DisableFlowCtrl(UART_T* uart)
{
    UART_ModifyINTEN(uart, 0UL, UART_INTEN_ATORTSEN_Msk | UART_INTEN_ATOCTSEN_Msk);   /* eSPL patch 0024 */
}


/**
 *    @brief        Disable UART specified interrupt
 *
 *    @param[in]    uart                The pointer of the specified UART module.
 *    @param[in]    u32InterruptFlag    The specified interrupt of UART module.
 *                                      - \ref UART_INTEN_TXENDIEN_Msk   : Transmitter Empty Interrupt
 *                                      - \ref UART_INTEN_ABRIEN_Msk     : Auto-baud Rate Interrupt
 *                                      - \ref UART_INTEN_SWBEIEN_Msk    : Single-wire Bit Error Detect Interrupt
 *                                      - \ref UART_INTEN_LINIEN_Msk     : Lin Bus interrupt
 *                                      - \ref UART_INTEN_WKIEN_Msk      : Wake-up interrupt
 *                                      - \ref UART_INTEN_BUFERRIEN_Msk  : Buffer Error interrupt
 *                                      - \ref UART_INTEN_RXTOIEN_Msk    : Rx Time-out Interrupt
 *                                      - \ref UART_INTEN_MODEMIEN_Msk   : MODEM Status Interrupt
 *                                      - \ref UART_INTEN_RLSIEN_Msk     : Receive Line Status Interrupt
 *                                      - \ref UART_INTEN_THREIEN_Msk    : Transmit Holding Register Empty Interrupt
 *                                      - \ref UART_INTEN_RDAIEN_Msk     : Receive Data Available Interrupt
 *
 *    @return       None
 *
 *    @details      The function is used to disable UART specified interrupt.
 */
void UART_DisableInt(UART_T*  uart, uint32_t u32InterruptFlag)
{
    /* Disable UART specified interrupt */
    UART_DISABLE_INT(uart, u32InterruptFlag);
}


/**
 *    @brief        Enable UART auto flow control function
 *
 *    @param[in]    uart    The pointer of the specified UART module.
 *
 *    @return       None
 *
 *    @details      The function is used to enable UART auto flow control.
 */
void UART_EnableFlowCtrl(UART_T* uart)
{
    /* Set RTS pin output is low level active */
    uart->MODEM |= UART_MODEM_RTSACTLV_Msk;

    /* Set CTS pin input is low level active */
    /* eSPL patch 0041 (ERR_CL_M46X_060): CTSDETF is write-1-to-clear; the vendor read-modify-write wrote
       a pending CTS change flag back as 1 and cleared it */
    uart->MODEMSTS = (uart->MODEMSTS & ~UART_MODEMSTS_CTSDETF_Msk) | UART_MODEMSTS_CTSACTLV_Msk;   /* eSPL patch 0041 */

    /* Set RTS and CTS auto flow control enable */
    UART_ModifyINTEN(uart, UART_INTEN_ATORTSEN_Msk | UART_INTEN_ATOCTSEN_Msk, 0UL);   /* eSPL patch 0024 */
}


/**
 *    @brief        Enable UART specified interrupt
 *
 *    @param[in]    uart                The pointer of the specified UART module.
 *    @param[in]    u32InterruptFlag    The specified interrupt of UART module:
 *                                      - \ref UART_INTEN_TXENDIEN_Msk   : Transmitter Empty Interrupt
 *                                      - \ref UART_INTEN_ABRIEN_Msk     : Auto-baud Rate Interrupt
 *                                      - \ref UART_INTEN_SWBEIEN_Msk    : Single-wire Bit Error Detect Interrupt
 *                                      - \ref UART_INTEN_LINIEN_Msk     : Lin Bus interrupt
 *                                      - \ref UART_INTEN_WKIEN_Msk      : Wake-up interrupt
 *                                      - \ref UART_INTEN_BUFERRIEN_Msk  : Buffer Error interrupt
 *                                      - \ref UART_INTEN_RXTOIEN_Msk    : Rx Time-out Interrupt
 *                                      - \ref UART_INTEN_MODEMIEN_Msk   : MODEM Status Interrupt
 *                                      - \ref UART_INTEN_RLSIEN_Msk     : Receive Line Status Interrupt
 *                                      - \ref UART_INTEN_THREIEN_Msk    : Transmit Holding Register Empty Interrupt
 *                                      - \ref UART_INTEN_RDAIEN_Msk     : Receive Data Available Interrupt
 *
 *    @return       None
 *
 *    @details      The function is used to enable UART specified interrupt.
 */
void UART_EnableInt(UART_T*  uart, uint32_t u32InterruptFlag)
{
    /* Enable UART specified interrupt */
    UART_ENABLE_INT(uart, u32InterruptFlag);
}


/**
 *    @brief        Open and set UART function
 *
 *    @param[in]    uart            The pointer of the specified UART module.
 *    @param[in]    u32baudrate     The baudrate of UART module.
 *
 *    @retval       UART_OK           Configured (eSPL patch 0024)
 *    @retval       UART_ERR_ARG      Unknown UART base or baud rate 0, nothing written (eSPL patch 0024)
 *    @retval       UART_ERR_BAUD     Baud rate not reachable within UART_BAUD_TOL_PERMILLE, nothing written (eSPL patch 0024)
 *    @retval       UART_ERR_TIMEOUT  TX not drained or RX not idle, nothing written (eSPL patch 0024)
 *
 *    @details      This function use to enable UART function and set baud-rate.
 *                  eSPL patch 0024 (ERR_CL_M46X_055, 057): the divider is range and error checked
 *                  before any write; the TX FIFO is drained, both FIFOs are reset and the receive
 *                  error flags are cleared before the new setting. The result is also stored in
 *                  g_UART_i32ErrCode.
 */
int32_t UART_Open(UART_T* uart, uint32_t u32baudrate)
{
    uint32_t u32UartClkSrcSel = 0ul, u32UartClkDivNum = 0ul;
    uint32_t au32ClkTbl[4] = {__HXT, 0ul, __LXT, __HIRC};
    uint32_t u32BaudDiv = 0ul;
    int32_t i32Ret;   /* eSPL patch 0024 */

    /* Get UART clock source selection and UART clock divider number */
    switch((uint32_t)uart)
    {
        case UART0_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL1 & CLK_CLKSEL1_UART0SEL_Msk) >> CLK_CLKSEL1_UART0SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV0 & CLK_CLKDIV0_UART0DIV_Msk) >> CLK_CLKDIV0_UART0DIV_Pos;
            break;
        case UART1_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL1 & CLK_CLKSEL1_UART1SEL_Msk) >> CLK_CLKSEL1_UART1SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV0 & CLK_CLKDIV0_UART1DIV_Msk) >> CLK_CLKDIV0_UART1DIV_Pos;
            break;
        case UART2_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART2SEL_Msk) >> CLK_CLKSEL3_UART2SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART2DIV_Msk) >> CLK_CLKDIV4_UART2DIV_Pos;
            break;
        case UART3_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART3SEL_Msk) >> CLK_CLKSEL3_UART3SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART3DIV_Msk) >> CLK_CLKDIV4_UART3DIV_Pos;
            break;
        case UART4_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART4SEL_Msk) >> CLK_CLKSEL3_UART4SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART4DIV_Msk) >> CLK_CLKDIV4_UART4DIV_Pos;
            break;
        case UART5_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART5SEL_Msk) >> CLK_CLKSEL3_UART5SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART5DIV_Msk) >> CLK_CLKDIV4_UART5DIV_Pos;
            break;
        case UART6_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART6SEL_Msk) >> CLK_CLKSEL3_UART6SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART6DIV_Msk) >> CLK_CLKDIV4_UART6DIV_Pos;
            break;
        case UART7_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART7SEL_Msk) >> CLK_CLKSEL3_UART7SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART7DIV_Msk) >> CLK_CLKDIV4_UART7DIV_Pos;
            break;
        case UART8_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL2 & CLK_CLKSEL2_UART8SEL_Msk) >> CLK_CLKSEL2_UART8SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV5 & CLK_CLKDIV5_UART8DIV_Msk) >> CLK_CLKDIV5_UART8DIV_Pos;
            break;
        case UART9_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL2 & CLK_CLKSEL2_UART9SEL_Msk) >> CLK_CLKSEL2_UART9SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV5 & CLK_CLKDIV5_UART9DIV_Msk) >> CLK_CLKDIV5_UART9DIV_Pos;
            break;
        default:
            g_UART_i32ErrCode = UART_ERR_ARG;   /* eSPL patch 0024 */
            return UART_ERR_ARG;                /* eSPL patch 0024 */
    }

    /* Get PLL/2 clock frequency if UART clock source selection is PLL/2 */
    if(u32UartClkSrcSel == 1ul)
    {
        au32ClkTbl[1] = CLK_GetPLLClockFreq()>>1;
    }

    /* eSPL patch 0024 (ERR_CL_M46X_055, 057): check the divider and quiesce before any write */
    i32Ret = (u32baudrate == 0ul) ? UART_ERR_ARG :                                                     /* eSPL patch 0024 */
             UART_CalcBaud((au32ClkTbl[u32UartClkSrcSel]) / (u32UartClkDivNum + 1ul), u32baudrate, 0UL, &u32BaudDiv);   /* eSPL patch 0024 */
    if(i32Ret == UART_OK)                                                                              /* eSPL patch 0024 */
    {
        i32Ret = UART_Quiesce(uart);                                                                   /* eSPL patch 0024 */
    }
    g_UART_i32ErrCode = i32Ret;                                                                        /* eSPL patch 0024 */
    if(i32Ret != UART_OK)                                                                              /* eSPL patch 0024 */
    {
        return i32Ret;                                                                                 /* eSPL patch 0024 */
    }

    /* Select UART function */
    uart->FUNCSEL = UART_FUNCSEL_UART;

    /* Set UART line configuration */
    uart->LINE = UART_WORD_LEN_8 | UART_PARITY_NONE | UART_STOP_BIT_1;

    /* Set UART Rx and RTS trigger level */
    uart->FIFO &= ~(UART_FIFO_RFITL_Msk | UART_FIFO_RTSTRGLV_Msk);

    /* Set UART baud rate */
    uart->BAUD = u32BaudDiv;   /* eSPL patch 0024: mode and divider from UART_CalcBaud */
    return UART_OK;            /* eSPL patch 0024 */
}


/**
 *    @brief        Read UART data
 *
 *    @param[in]    uart            The pointer of the specified UART module.
 *    @param[in]    pu8RxBuf        The buffer to receive the data of receive FIFO.
 *    @param[in]    u32ReadBytes    The read bytes number of data.
 *
 *    @return       u32Count Receive byte count
 *
 *    @details      The function is used to read Rx data from RX FIFO and the data will be stored in pu8RxBuf.
 *                  eSPL patch 0024 (ERR_CL_M46X_056): the FIFOSTS parity, framing, break and RX
 *                  overflow flags are collected with every byte, cleared at the end and reported:
 *                  g_UART_i32ErrCode = UART_ERR_LINE and g_UART_u32RxErrFlags = the flags (the data
 *                  is still returned, the caller discards the frame); otherwise UART_ERR_TIMEOUT when
 *                  fewer bytes than requested arrived, else UART_OK.
 */
uint32_t UART_Read(UART_T* uart, uint8_t pu8RxBuf[], uint32_t u32ReadBytes)
{
    uint32_t  u32Count, u32delayno;
    uint32_t  u32Exit = 0ul;
    uint32_t  u32Err = 0ul;   /* eSPL patch 0024 */

    for(u32Count = 0ul; u32Count < u32ReadBytes; u32Count++)
    {
        u32delayno = 0ul;

        while(uart->FIFOSTS & UART_FIFOSTS_RXEMPTY_Msk)   /* Check RX empty => failed */
        {
            u32delayno++;
            if(u32delayno >= 0x40000000ul)
            {
                u32Exit = 1ul;
                break;
            }
            else
            {
            }
        }

        if(u32Exit == 1ul)
        {
            break;
        }
        else
        {
            u32Err |= uart->FIFOSTS & UART_RX_ERR_MSK;   /* eSPL patch 0024: flags of this byte */
            pu8RxBuf[u32Count] = (uint8_t)uart->DAT; /* Get Data from UART RX  */
        }
    }

    u32Err |= uart->FIFOSTS & UART_RX_ERR_MSK;                                             /* eSPL patch 0024 */
    if(u32Err != 0ul)                                                                      /* eSPL patch 0024 */
    {
        uart->FIFOSTS = u32Err;                                                            /* eSPL patch 0024: W1C */
    }
    g_UART_u32RxErrFlags = u32Err;                                                         /* eSPL patch 0024 */
    g_UART_i32ErrCode = (u32Err != 0ul) ? UART_ERR_LINE :                                  /* eSPL patch 0024 */
                        ((u32Count < u32ReadBytes) ? UART_ERR_TIMEOUT : UART_OK);          /* eSPL patch 0024 */
    return u32Count;
}


/**
 *    @brief        Set UART line configuration
 *
 *    @param[in]    uart            The pointer of the specified UART module.
 *    @param[in]    u32baudrate     The baudrate of UART module.
 *                                  If u32baudrate = 0, UART baudrate will not change.
 *    @param[in]    u32data_width   The data length of UART module.
 *                                  - \ref UART_WORD_LEN_5
 *                                  - \ref UART_WORD_LEN_6
 *                                  - \ref UART_WORD_LEN_7
 *                                  - \ref UART_WORD_LEN_8
 *    @param[in]    u32parity       The parity setting (none/odd/even/mark/space) of UART module.
 *                                  - \ref UART_PARITY_NONE
 *                                  - \ref UART_PARITY_ODD
 *                                  - \ref UART_PARITY_EVEN
 *                                  - \ref UART_PARITY_MARK
 *                                  - \ref UART_PARITY_SPACE
 *    @param[in]    u32stop_bits    The stop bit length (1/1.5/2 bit) of UART module.
 *                                  - \ref UART_STOP_BIT_1
 *                                  - \ref UART_STOP_BIT_1_5
 *                                  - \ref UART_STOP_BIT_2
 *
 *    @retval       UART_OK           Configured (eSPL patch 0024)
 *    @retval       UART_ERR_ARG      Unknown UART base, nothing written (eSPL patch 0024)
 *    @retval       UART_ERR_BAUD     Baud rate not reachable within UART_BAUD_TOL_PERMILLE, nothing written (eSPL patch 0024)
 *    @retval       UART_ERR_TIMEOUT  TX not drained or RX not idle, nothing written (eSPL patch 0024)
 *
 *    @details      This function use to config UART line setting.
 *                  eSPL patch 0024 (ERR_CL_M46X_055, 057): divider checked before any write; the TX
 *                  FIFO is drained (the last bytes leave at the old rate), both FIFOs are reset and
 *                  the receive error flags cleared; only WLS, NSB, PBE, EPE and SPE of LINE are
 *                  changed (TXDINV, RXDINV, PSS, BCB kept). Result also in g_UART_i32ErrCode.
 */
int32_t UART_SetLineConfig(UART_T* uart, uint32_t u32baudrate, uint32_t u32data_width, uint32_t u32parity, uint32_t  u32stop_bits)
{
    uint32_t u32UartClkSrcSel = 0ul, u32UartClkDivNum = 0ul;
    uint32_t au32ClkTbl[4] = {__HXT, 0ul, __LXT, __HIRC};
    uint32_t u32BaudDiv = 0ul;
    int32_t i32Ret = UART_OK;   /* eSPL patch 0024 */

    /* Get UART clock source selection and UART clock divider number */
    switch((uint32_t)uart)
    {
        case UART0_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL1 & CLK_CLKSEL1_UART0SEL_Msk) >> CLK_CLKSEL1_UART0SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV0 & CLK_CLKDIV0_UART0DIV_Msk) >> CLK_CLKDIV0_UART0DIV_Pos;
            break;
        case UART1_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL1 & CLK_CLKSEL1_UART1SEL_Msk) >> CLK_CLKSEL1_UART1SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV0 & CLK_CLKDIV0_UART1DIV_Msk) >> CLK_CLKDIV0_UART1DIV_Pos;
            break;
        case UART2_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART2SEL_Msk) >> CLK_CLKSEL3_UART2SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART2DIV_Msk) >> CLK_CLKDIV4_UART2DIV_Pos;
            break;
        case UART3_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART3SEL_Msk) >> CLK_CLKSEL3_UART3SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART3DIV_Msk) >> CLK_CLKDIV4_UART3DIV_Pos;
            break;
        case UART4_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART4SEL_Msk) >> CLK_CLKSEL3_UART4SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART4DIV_Msk) >> CLK_CLKDIV4_UART4DIV_Pos;
            break;
        case UART5_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART5SEL_Msk) >> CLK_CLKSEL3_UART5SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART5DIV_Msk) >> CLK_CLKDIV4_UART5DIV_Pos;
            break;
        case UART6_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART6SEL_Msk) >> CLK_CLKSEL3_UART6SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART6DIV_Msk) >> CLK_CLKDIV4_UART6DIV_Pos;
            break;
        case UART7_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART7SEL_Msk) >> CLK_CLKSEL3_UART7SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART7DIV_Msk) >> CLK_CLKDIV4_UART7DIV_Pos;
            break;
        case UART8_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL2 & CLK_CLKSEL2_UART8SEL_Msk) >> CLK_CLKSEL2_UART8SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV5 & CLK_CLKDIV5_UART8DIV_Msk) >> CLK_CLKDIV5_UART8DIV_Pos;
            break;
        case UART9_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL2 & CLK_CLKSEL2_UART9SEL_Msk) >> CLK_CLKSEL2_UART9SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV5 & CLK_CLKDIV5_UART9DIV_Msk) >> CLK_CLKDIV5_UART9DIV_Pos;
            break;
        default:
            g_UART_i32ErrCode = UART_ERR_ARG;   /* eSPL patch 0024 */
            return UART_ERR_ARG;                /* eSPL patch 0024 */
    }

    /* Get PLL/2 clock frequency if UART clock source selection is PLL/2 */
    if(u32UartClkSrcSel == 1ul)
    {
        au32ClkTbl[1] = CLK_GetPLLClockFreq()>>1;
    }

    /* eSPL patch 0024 (ERR_CL_M46X_055, 057): check the divider and quiesce before any write */
    if(u32baudrate != 0ul)                                                                             /* eSPL patch 0024 */
    {
        i32Ret = UART_CalcBaud((au32ClkTbl[u32UartClkSrcSel]) / (u32UartClkDivNum + 1ul), u32baudrate, 0UL, &u32BaudDiv);   /* eSPL patch 0024 */
    }
    if(i32Ret == UART_OK)                                                                              /* eSPL patch 0024 */
    {
        i32Ret = UART_Quiesce(uart);                                                                   /* eSPL patch 0024 */
    }
    g_UART_i32ErrCode = i32Ret;                                                                        /* eSPL patch 0024 */
    if(i32Ret != UART_OK)                                                                              /* eSPL patch 0024 */
    {
        return i32Ret;                                                                                 /* eSPL patch 0024 */
    }

    /* Set UART baud rate */
    if(u32baudrate != 0ul)
    {
        uart->BAUD = u32BaudDiv;   /* eSPL patch 0024: mode and divider from UART_CalcBaud */
    }

    /* Set UART line configuration */
    uart->LINE = (uart->LINE & ~(UART_LINE_WLS_Msk | UART_LINE_NSB_Msk | UART_LINE_PBE_Msk |       /* eSPL patch 0024 */
                                 UART_LINE_EPE_Msk | UART_LINE_SPE_Msk)) |                         /* eSPL patch 0024 */
                 (u32data_width & UART_LINE_WLS_Msk) |                                             /* eSPL patch 0082 (ERR_CL_M46X_295): fields masked */
                 (u32parity & (UART_LINE_PBE_Msk | UART_LINE_EPE_Msk | UART_LINE_SPE_Msk)) |       /* eSPL patch 0082 */
                 (u32stop_bits & UART_LINE_NSB_Msk);                                               /* eSPL patch 0082 */
    return UART_OK;                                                                                /* eSPL patch 0024 */
}


/**
 *    @brief        Set Rx timeout count
 *
 *    @param[in]    uart    The pointer of the specified UART module.
 *    @param[in]    u32TOC  Rx timeout counter, 0 .. 255 (TRM: 40 .. 255 recommended).
 *
 *    @retval       UART_OK       set (eSPL patch 0041)
 *    @retval       UART_ERR_ARG  u32TOC above 255, nothing written (eSPL patch 0041)
 *
 *    @details      This function use to set Rx timeout count.
 *                  eSPL patch 0041 (ERR_CL_M46X_061): TOIC is 8 bits; a larger value went into DLY
 *                  (TX delay) and gave a shorter time-out. Returns int32_t (was void).
 */
int32_t UART_SetTimeoutCnt(UART_T* uart, uint32_t u32TOC)   /* eSPL patch 0041 */
{
    if(u32TOC > (UART_TOUT_TOIC_Msk >> UART_TOUT_TOIC_Pos))   /* eSPL patch 0041 */
    {   /* eSPL patch 0041 */
        g_UART_i32ErrCode = UART_ERR_ARG;   /* eSPL patch 0041 */
        return UART_ERR_ARG;   /* eSPL patch 0041 */
    }   /* eSPL patch 0041 */
    /* Set time-out interrupt comparator */
    uart->TOUT = (uart->TOUT & ~UART_TOUT_TOIC_Msk) | (u32TOC);

    /* Set time-out counter enable */
    UART_ModifyINTEN(uart, UART_INTEN_TOCNTEN_Msk, 0UL);   /* eSPL patch 0024 */
    g_UART_i32ErrCode = UART_OK;   /* eSPL patch 0041 */
    return UART_OK;   /* eSPL patch 0041 */
}


/**
 *    @brief        Select and configure IrDA function
 *
 *    @param[in]    uart            The pointer of the specified UART module.
 *    @param[in]    u32Buadrate     The baudrate of UART module.
 *    @param[in]    u32Direction    The direction of UART module in IrDA mode:
 *                                  - \ref UART_IRDA_TXEN
 *                                  - \ref UART_IRDA_RXEN
 *
 *    @retval       UART_OK        Configured (eSPL patch 0024)
 *    @retval       UART_ERR_ARG   Unknown UART base, nothing written (eSPL patch 0024)
 *    @retval       UART_ERR_BAUD  Mode 0 divider out of range or baud error above UART_BAUD_TOL_PERMILLE, nothing written (eSPL patch 0024)
 *
 *    @details      The function is used to configure IrDA relative settings. It consists of TX or RX mode and baudrate.
 *                  eSPL patch 0024 (ERR_CL_M46X_055): the mode 0 divider is checked before any write
 *                  (vendor: FUNCSEL switched, BAUD silently kept). u32Buadrate 0 keeps BAUD.
 */
int32_t UART_SelectIrDAMode(UART_T* uart, uint32_t u32Buadrate, uint32_t u32Direction)
{
    uint32_t u32UartClkSrcSel = 0ul, u32UartClkDivNum = 0ul;
    uint32_t au32ClkTbl[4] = {__HXT, 0ul, __LXT, __HIRC};
    uint32_t u32BaudDiv = 0ul;
    int32_t i32Ret = UART_OK;   /* eSPL patch 0024 */

    /* Get UART clock source selection and UART clock divider number */
    switch((uint32_t)uart)
    {
        case UART0_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL1 & CLK_CLKSEL1_UART0SEL_Msk) >> CLK_CLKSEL1_UART0SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV0 & CLK_CLKDIV0_UART0DIV_Msk) >> CLK_CLKDIV0_UART0DIV_Pos;
            break;
        case UART1_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL1 & CLK_CLKSEL1_UART1SEL_Msk) >> CLK_CLKSEL1_UART1SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV0 & CLK_CLKDIV0_UART1DIV_Msk) >> CLK_CLKDIV0_UART1DIV_Pos;
            break;
        case UART2_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART2SEL_Msk) >> CLK_CLKSEL3_UART2SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART2DIV_Msk) >> CLK_CLKDIV4_UART2DIV_Pos;
            break;
        case UART3_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART3SEL_Msk) >> CLK_CLKSEL3_UART3SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART3DIV_Msk) >> CLK_CLKDIV4_UART3DIV_Pos;
            break;
        case UART4_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART4SEL_Msk) >> CLK_CLKSEL3_UART4SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART4DIV_Msk) >> CLK_CLKDIV4_UART4DIV_Pos;
            break;
        case UART5_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART5SEL_Msk) >> CLK_CLKSEL3_UART5SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART5DIV_Msk) >> CLK_CLKDIV4_UART5DIV_Pos;
            break;
        case UART6_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART6SEL_Msk) >> CLK_CLKSEL3_UART6SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART6DIV_Msk) >> CLK_CLKDIV4_UART6DIV_Pos;
            break;
        case UART7_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL3 & CLK_CLKSEL3_UART7SEL_Msk) >> CLK_CLKSEL3_UART7SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV4 & CLK_CLKDIV4_UART7DIV_Msk) >> CLK_CLKDIV4_UART7DIV_Pos;
            break;
        case UART8_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL2 & CLK_CLKSEL2_UART8SEL_Msk) >> CLK_CLKSEL2_UART8SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV5 & CLK_CLKDIV5_UART8DIV_Msk) >> CLK_CLKDIV5_UART8DIV_Pos;
            break;
        case UART9_BASE:
            u32UartClkSrcSel = (CLK->CLKSEL2 & CLK_CLKSEL2_UART9SEL_Msk) >> CLK_CLKSEL2_UART9SEL_Pos;
            u32UartClkDivNum = (CLK->CLKDIV5 & CLK_CLKDIV5_UART9DIV_Msk) >> CLK_CLKDIV5_UART9DIV_Pos;
            break;
        default:
            g_UART_i32ErrCode = UART_ERR_ARG;   /* eSPL patch 0024 */
            return UART_ERR_ARG;                /* eSPL patch 0024 */
    }

    /* Get PLL/2 clock frequency if UART clock source selection is PLL/2 */
    if(u32UartClkSrcSel == 1ul)
    {
        au32ClkTbl[1] = CLK_GetPLLClockFreq()>>1;
    }

    /* eSPL patch 0024 (ERR_CL_M46X_055): IrDA needs mode 0; check before any write */
    if(u32Buadrate != 0ul)                                                                             /* eSPL patch 0024 */
    {
        i32Ret = UART_CalcBaud((au32ClkTbl[u32UartClkSrcSel]) / (u32UartClkDivNum + 1ul), u32Buadrate, 1UL, &u32BaudDiv);   /* eSPL patch 0024 */
    }
    /* eSPL patch 0082 (ERR_CL_M46X_295): quiesce before FUNCSEL / BAUD change, as UART_Open and
       UART_SetLineConfig (vendor switched a running UART: the byte in transfer was corrupted) */
    if(i32Ret == UART_OK)                                                                              /* eSPL patch 0082 */
    {
        i32Ret = UART_Quiesce(uart);                                                                   /* eSPL patch 0082 */
    }
    g_UART_i32ErrCode = i32Ret;                                                                        /* eSPL patch 0024 */
    if(i32Ret != UART_OK)                                                                              /* eSPL patch 0024 */
    {
        return i32Ret;                                                                                 /* eSPL patch 0024 */
    }

    /* Select IrDA function mode */
    uart->FUNCSEL = UART_FUNCSEL_IrDA;   /* eSPL patch 0024: moved after the checks */

    /* Set UART IrDA baud rate in mode 0 */
    if(u32Buadrate != 0ul)
    {
        uart->BAUD = u32BaudDiv;   /* eSPL patch 0024: mode 0 and divider from UART_CalcBaud */
    }

    /* Configure IrDA relative settings */
    if(u32Direction == UART_IRDA_RXEN)
    {
        uart->IRDA |= UART_IRDA_RXINV_Msk;     /* Rx signal is inverse */
        uart->IRDA &= ~UART_IRDA_TXEN_Msk;
    }
    else
    {
        uart->IRDA &= ~UART_IRDA_TXINV_Msk;    /* Tx signal is not inverse */
        uart->IRDA |= UART_IRDA_TXEN_Msk;
    }
    return UART_OK;   /* eSPL patch 0024 */
}


/**
 *    @brief        Select and configure RS485 function
 *
 *    @param[in]    uart        The pointer of the specified UART module.
 *    @param[in]    u32Mode     The operation mode(NMM/AUD/AAD).
 *                              - \ref UART_ALTCTL_RS485NMM_Msk
 *                              - \ref UART_ALTCTL_RS485AUD_Msk
 *                              - \ref UART_ALTCTL_RS485AAD_Msk
 *    @param[in]    u32Addr     The RS485 address, 0 .. 255.
 *
 *    @retval       UART_OK       set (eSPL patch 0041)
 *    @retval       UART_ERR_ARG  mode bits other than NMM / AUD / AAD or address above 255, nothing written (eSPL patch 0041)
 *
 *    @details      The function is used to set RS485 relative setting.
 *                  eSPL patch 0041 (ERR_CL_M46X_061): ADDRMV is 8 bits; mode bits outside the three RS-485
 *                  bits changed other ALTCTL fields. Returns int32_t (was void).
 */
int32_t UART_SelectRS485Mode(UART_T* uart, uint32_t u32Mode, uint32_t u32Addr)   /* eSPL patch 0041 */
{
    if(((u32Mode & ~(UART_ALTCTL_RS485NMM_Msk | UART_ALTCTL_RS485AUD_Msk | UART_ALTCTL_RS485AAD_Msk)) != 0UL) ||   /* eSPL patch 0041 */
       (u32Addr > (UART_ALTCTL_ADDRMV_Msk >> UART_ALTCTL_ADDRMV_Pos)))   /* eSPL patch 0041 */
    {   /* eSPL patch 0041 */
        g_UART_i32ErrCode = UART_ERR_ARG;   /* eSPL patch 0041 */
        return UART_ERR_ARG;   /* eSPL patch 0041 */
    }   /* eSPL patch 0041 */
    /* Select UART RS485 function mode */
    uart->FUNCSEL = UART_FUNCSEL_RS485;

    /* Set RS485 configuration */
    uart->ALTCTL &= ~(UART_ALTCTL_RS485NMM_Msk | UART_ALTCTL_RS485AUD_Msk | UART_ALTCTL_RS485AAD_Msk | UART_ALTCTL_ADDRMV_Msk);
    uart->ALTCTL |= (u32Mode | (u32Addr << UART_ALTCTL_ADDRMV_Pos));
    g_UART_i32ErrCode = UART_OK;   /* eSPL patch 0041 */
    return UART_OK;   /* eSPL patch 0041 */
}


/**
 *    @brief        Select and configure LIN function
 *
 *    @param[in]    uart            The pointer of the specified UART module.
 *    @param[in]    u32Mode         The LIN direction :
 *                                  - \ref UART_ALTCTL_LINTXEN_Msk
 *                                  - \ref UART_ALTCTL_LINRXEN_Msk
 *    @param[in]    u32BreakLength  The break field length value BRKFL, 0 .. 15 (length = BRKFL + 1).
 *
 *    @retval       UART_OK       set (eSPL patch 0041)
 *    @retval       UART_ERR_ARG  mode bits other than LINTXEN / LINRXEN or break length above 15, nothing written (eSPL patch 0041)
 *
 *    @details      The function is used to set LIN relative setting.
 *                  eSPL patch 0041 (ERR_CL_M46X_061): BRKFL is 4 bits. Returns int32_t (was void).
 */
int32_t UART_SelectLINMode(UART_T* uart, uint32_t u32Mode, uint32_t u32BreakLength)   /* eSPL patch 0041 */
{
    if(((u32Mode & ~(UART_ALTCTL_LINTXEN_Msk | UART_ALTCTL_LINRXEN_Msk)) != 0UL) ||   /* eSPL patch 0041 */
       (u32BreakLength > (UART_ALTCTL_BRKFL_Msk >> UART_ALTCTL_BRKFL_Pos)))   /* eSPL patch 0041 */
    {   /* eSPL patch 0041 */
        g_UART_i32ErrCode = UART_ERR_ARG;   /* eSPL patch 0041 */
        return UART_ERR_ARG;   /* eSPL patch 0041 */
    }   /* eSPL patch 0041 */
    /* Select LIN function mode */
    uart->FUNCSEL = UART_FUNCSEL_LIN;

    /* Select LIN function setting : Tx enable, Rx enable and break field length */
    uart->ALTCTL &= ~(UART_ALTCTL_LINTXEN_Msk | UART_ALTCTL_LINRXEN_Msk | UART_ALTCTL_BRKFL_Msk);
    uart->ALTCTL |= (u32Mode | (u32BreakLength << UART_ALTCTL_BRKFL_Pos));
    g_UART_i32ErrCode = UART_OK;   /* eSPL patch 0041 */
    return UART_OK;   /* eSPL patch 0041 */
}


/**
 *    @brief        Write UART data
 *
 *    @param[in]    uart            The pointer of the specified UART module.
 *    @param[in]    pu8TxBuf        The buffer to send the data to UART transmission FIFO.
 *    @param[out]   u32WriteBytes   The byte number of data.
 *
 *    @return       u32Count transfer byte count
 *
 *    @details      The function is to write data into TX buffer to transmit data by UART.
 */
uint32_t UART_Write(UART_T* uart, uint8_t pu8TxBuf[], uint32_t u32WriteBytes)
{
    uint32_t  u32Count, u32delayno;
    uint32_t  u32Exit = 0ul;

    for(u32Count = 0ul; u32Count != u32WriteBytes; u32Count++)
    {
        u32delayno = 0ul;
        while(uart->FIFOSTS & UART_FIFOSTS_TXFULL_Msk)   /* Wait Tx not full or Time-out manner */
        {
            u32delayno++;
            if(u32delayno >= 0x40000000ul)
            {
                u32Exit = 1ul;
                break;
            }
            else
            {
            }
        }

        if(u32Exit == 1ul)
        {
            break;
        }
        else
        {
            uart->DAT = pu8TxBuf[u32Count];    /* Send UART Data from buffer */
        }
    }

    /* eSPL patch 0041 (ERR_CL_M46X_059): a short write (TX FIFO full for the whole per-byte wait) is reported */
    g_UART_i32ErrCode = (u32Count < u32WriteBytes) ? UART_ERR_TIMEOUT : UART_OK;   /* eSPL patch 0041 */
    return u32Count;
}

/**
 *    @brief        Wait until the transmitter is empty, bounded (eSPL patch 0041)
 *
 *    @param[in]    uart        The pointer of the specified UART module.
 *    @param[in]    u32Polls    Re-reads of FIFOSTS after the first one (FIFOSTS read at most u32Polls + 1 times)
 *
 *    @retval       UART_OK           TXEMPTYF set (TX FIFO and shifter empty)
 *    @retval       UART_ERR_TIMEOUT  still transmitting after the budget (CTS inactive with auto flow control,
 *                                    UART clock off)
 *
 *    @details      ERR_CL_M46X_059: UART_WAIT_TX_EMPTY has no bound. The result is also in g_UART_i32ErrCode.
 */
int32_t UART_WaitTxEmpty(UART_T* uart, uint32_t u32Polls)   /* eSPL patch 0041 */
{   /* eSPL patch 0041 */
    while((uart->FIFOSTS & UART_FIFOSTS_TXEMPTYF_Msk) == 0UL)   /* eSPL patch 0041 */
    {   /* eSPL patch 0041 */
        if(u32Polls == 0UL)   /* eSPL patch 0041 */
        {   /* eSPL patch 0041 */
            g_UART_i32ErrCode = UART_ERR_TIMEOUT;   /* eSPL patch 0041 */
            return UART_ERR_TIMEOUT;   /* eSPL patch 0041 */
        }   /* eSPL patch 0041 */
        u32Polls--;   /* eSPL patch 0041 */
    }   /* eSPL patch 0041 */
    g_UART_i32ErrCode = UART_OK;   /* eSPL patch 0041 */
    return UART_OK;   /* eSPL patch 0041 */
}   /* eSPL patch 0041 */

/**
 *    @brief        Select Single Wire mode function
 *
 *    @param[in]    uart        The pointer of the specified UART module.
 *
 *    @return       None
 *
 *    @details      The function is used to select Single Wire mode.
 */
void UART_SelectSingleWireMode(UART_T *uart)
{
    /* Select UART Single Wire function mode */
    uart->FUNCSEL = ((uart->FUNCSEL & (~UART_FUNCSEL_FUNCSEL_Msk)) | UART_FUNCSEL_SINGLE_WIRE);
}

/*@}*/ /* end of group UART_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group UART_Driver */

/*@}*/ /* end of group Standard_Driver */
