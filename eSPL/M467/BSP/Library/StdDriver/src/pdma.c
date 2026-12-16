/**************************************************************************//**
 * @file     pdma.c
 * @version  V1.00
 * @brief    PDMA driver source file
 *
 * SPDX-License-Identifier: Apache-2.0
 * @copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
*****************************************************************************/
#include "NuMicro.h"


/* eSPL patch 0005 (ERR_CL_M46X_046): channel type per controller; the vendor table was shared by
   PDMA0 and PDMA1, so a peripheral channel on one controller blocked PDMA_Trigger on the other. */
static uint8_t au8ChSelect[2][PDMA_CH_MAX];
#define PDMA_IDX(pdma) (((pdma) == PDMA1) ? 1UL : 0UL)   /* eSPL patch 0005 */

int32_t g_PDMA_i32ErrCode = PDMA_OK;   /*!< eSPL patch 0005: result of the last checked call */

/* eSPL patch 0005 (ERR_CL_M46X_047): count 0 or > 65536 disables the channel (CHCTL bit), so
   neither a request nor a trigger can start a wrong transfer, and reports PDMA_ERR_COUNT. */
static int32_t PDMA_CheckCount(PDMA_T * pdma, uint32_t u32Ch, uint32_t u32TransCount)
{
    if((u32TransCount == 0UL) || (u32TransCount > PDMA_MAX_TRANS_CNT))
    {
        (pdma)->CHCTL &= ~(1UL << u32Ch);
        g_PDMA_i32ErrCode = PDMA_ERR_COUNT;
        return PDMA_ERR_COUNT;
    }
    g_PDMA_i32ErrCode = PDMA_OK;
    return PDMA_OK;
}

/* eSPL patch 0022 (ERR_CL_M46X_048): clear the transfer done, abort, alignment and request time-out
   flags of the channels in u32Mask (write-1-to-clear, only these bits written). */
static void PDMA_ClearChFlags(PDMA_T * pdma, uint32_t u32Mask)
{
    u32Mask &= 0xFFFFUL;
    (pdma)->TDSTS = u32Mask;
    (pdma)->ABTSTS = u32Mask;
    (pdma)->ALIGN = u32Mask;
    (pdma)->INTSTS = (u32Mask << 8);   /* REQTOFn, bit 8 + n */
}

/* eSPL patch 0022 (ERR_CL_M46X_050): descriptor word aligned and in the 64 KB window of SCATBA
   (next link address = SCATBA[31:16] + NEXT offset). On reject the channel is disabled. */
static int32_t PDMA_CheckDesc(PDMA_T * pdma, uint32_t u32Ch, uint32_t u32DescAddr)
{
    if(((u32DescAddr & 3UL) != 0UL) ||
       (((u32DescAddr ^ (pdma)->SCATBA) & PDMA_SCATBA_SCATBA_Msk) != 0UL))
    {
        (pdma)->CHCTL &= ~(1UL << u32Ch);
        g_PDMA_i32ErrCode = PDMA_ERR_ARG;
        return PDMA_ERR_ARG;
    }
    g_PDMA_i32ErrCode = PDMA_OK;
    return PDMA_OK;
}

/* eSPL patch 0040 (ERR_CL_M46X_052): channel 16..31 indexed DSCT[] / the channel table out of range;
   arguments with bits outside their CTL field changed other fields. Reports PDMA_ERR_ARG. */
static int32_t PDMA_ArgErr(void)   /* eSPL patch 0040 */
{   /* eSPL patch 0040 */
    g_PDMA_i32ErrCode = PDMA_ERR_ARG;   /* eSPL patch 0040 */
    return PDMA_ERR_ARG;   /* eSPL patch 0040 */
}   /* eSPL patch 0040 */

/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup PDMA_Driver PDMA Driver
  @{
*/


/** @addtogroup PDMA_EXPORTED_FUNCTIONS PDMA Exported Functions
  @{
*/

/**
 * @brief       PDMA Open
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 *
 * @param[in]   u32Mask     Channel enable bits.
 *
 * @return      None
 *
 * @details     This function enable the PDMA channels.
 */
void PDMA_Open(PDMA_T * pdma,uint32_t u32Mask)
{
    uint32_t i;

    for(i = 0UL; i < (int)PDMA_CH_MAX; i++)
    {
        if((1 << i) & u32Mask)
        {
            (pdma)->DSCT[i].CTL = 0UL;
            au8ChSelect[PDMA_IDX(pdma)][i] = (uint8_t)PDMA_MEM;   /* eSPL patch 0005 */
        }
    }

    PDMA_ClearChFlags(pdma, u32Mask);   /* eSPL patch 0022: no stale TD / abort / time-out flag at the first enable */
    (pdma)->CHCTL |= u32Mask;
}

/**
 * @brief       PDMA Close
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 *
 * @return      None
 *
 * @details     This function disable all PDMA channels.
 */
void PDMA_Close(PDMA_T * pdma)
{
    (pdma)->CHCTL = 0UL;
}

/**
 * @brief       Close PDMA channels (eSPL patch 0022)
 *
 * @param[in]   pdma        The pointer of the specified PDMA module
 * @param[in]   u32Mask     Channels to close (bit n = channel n)
 *
 * @return      None
 *
 * @details     ERR_CL_M46X_048: PDMA_Close disables every channel of the controller (CHCTL = 0), also
 *              the channels of other drivers. This function disables only the channels in u32Mask
 *              (CHCTL, INTEN, TOUTEN, TOUTIEN bits) and clears their TD, abort, alignment and time-out
 *              flags. An active transfer is stopped first with PDMA_STOP (vendor macro). CHRST is not
 *              used: its self-clearing behaviour is not documented (board item).
 */
void PDMA_CloseChannel(PDMA_T * pdma, uint32_t u32Mask)
{
    u32Mask &= 0xFFFFUL;                   /* eSPL patch 0022 */
    (pdma)->CHCTL &= ~u32Mask;             /* eSPL patch 0022 */
    (pdma)->INTEN &= ~u32Mask;             /* eSPL patch 0022 */
    (pdma)->TOUTEN &= ~u32Mask;            /* eSPL patch 0022 */
    (pdma)->TOUTIEN &= ~u32Mask;           /* eSPL patch 0022 */
    PDMA_ClearChFlags(pdma, u32Mask);      /* eSPL patch 0022 */
}

/**
 * @brief       Set the first scatter-gather descriptor (eSPL patch 0022, used by PDMA_SET_SCATTER_DESC)
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 * @param[in]   u32Ch           The selected channel
 * @param[in]   u32DescAddr     Descriptor address: word aligned, same 64 KB window as pdma->SCATBA
 *
 * @return      NEXT value written; 0 and g_PDMA_i32ErrCode = PDMA_ERR_ARG when rejected (channel disabled)
 */
uint32_t PDMA_SetScatterDesc(PDMA_T * pdma, uint32_t u32Ch, uint32_t u32DescAddr)
{
    if(u32Ch >= PDMA_CH_MAX)   /* eSPL patch 0040 */
    {   /* eSPL patch 0040 */
        (void)PDMA_ArgErr();   /* eSPL patch 0040 */
        return 0UL;   /* eSPL patch 0040 */
    }   /* eSPL patch 0040 */
    if(PDMA_CheckDesc(pdma, u32Ch, u32DescAddr) != PDMA_OK)   /* eSPL patch 0022 */
    {
        return 0UL;                                            /* eSPL patch 0022 */
    }
    (pdma)->DSCT[u32Ch].NEXT = u32DescAddr - ((pdma)->SCATBA);   /* eSPL patch 0022 */
    return (pdma)->DSCT[u32Ch].NEXT;                             /* eSPL patch 0022 */
}

/**
 * @brief       Set PDMA Transfer Count
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 * @param[in]   u32Ch           The selected channel
 * @param[in]   u32Width        Data width. Valid values are
 *                - \ref PDMA_WIDTH_8
 *                - \ref PDMA_WIDTH_16
 *                - \ref PDMA_WIDTH_32
 * @param[in]   u32TransCount   Transfer count
 *
 * @return      None
 *
 * @details     This function set the selected channel data width and transfer count.
 */
void PDMA_SetTransferCnt(PDMA_T * pdma,uint32_t u32Ch, uint32_t u32Width, uint32_t u32TransCount)
{
    if((u32Ch >= PDMA_CH_MAX) || ((u32Width != PDMA_WIDTH_8) && (u32Width != PDMA_WIDTH_16) && (u32Width != PDMA_WIDTH_32)))   /* eSPL patch 0040 */
    {   /* eSPL patch 0040 */
        (void)PDMA_ArgErr();   /* eSPL patch 0040 */
        return;   /* eSPL patch 0040 */
    }   /* eSPL patch 0040 */
    if(PDMA_CheckCount(pdma, u32Ch, u32TransCount) != PDMA_OK)   /* eSPL patch 0005 */
    {
        return;                                                    /* eSPL patch 0005 */
    }
    (pdma)->DSCT[u32Ch].CTL &= ~(PDMA_DSCT_CTL_TXCNT_Msk | PDMA_DSCT_CTL_TXWIDTH_Msk);
    (pdma)->DSCT[u32Ch].CTL |= (u32Width | ((u32TransCount - 1UL) << PDMA_DSCT_CTL_TXCNT_Pos));
}

/**
 * @brief       Set transfer count only (eSPL patch 0005, used by PDMA_SET_TRANS_CNT)
 * @param[in]   pdma            The pointer of the specified PDMA module
 * @param[in]   u32Ch           The selected channel
 * @param[in]   u32TransCount   Transfer count, 1 .. 65536
 * @return      New DSCT CTL value; 0 when the count was rejected (channel disabled, PDMA_ERR_COUNT)
 */
uint32_t PDMA_SetTransCnt(PDMA_T * pdma, uint32_t u32Ch, uint32_t u32TransCount)
{
    if(u32Ch >= PDMA_CH_MAX)   /* eSPL patch 0040 */
    {   /* eSPL patch 0040 */
        (void)PDMA_ArgErr();   /* eSPL patch 0040 */
        return 0UL;   /* eSPL patch 0040 */
    }   /* eSPL patch 0040 */
    if(PDMA_CheckCount(pdma, u32Ch, u32TransCount) != PDMA_OK)
    {
        return 0UL;
    }
    (pdma)->DSCT[u32Ch].CTL = ((pdma)->DSCT[u32Ch].CTL & ~PDMA_DSCT_CTL_TXCNT_Msk) |
                              ((u32TransCount - 1UL) << PDMA_DSCT_CTL_TXCNT_Pos);
    return (pdma)->DSCT[u32Ch].CTL;
}

/**
 * @brief       Set PDMA Stride Mode
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 * @param[in]   u32Ch           The selected channel
 * @param[in]   u32DestLen      Destination stride count, 0 .. 0xFFFF
 * @param[in]   u32SrcLen       Source stride count, 0 .. 0xFFFF
 * @param[in]   u32TransCount   Transfer count, 0 .. 0xFFFF
 *
 * @return      None
 *
 * @details     This function set the selected stride mode.
 *              Contract (eSPL patch 0082, ERR_CL_M46X_323): a value above 0xFFFF writes nothing and sets
 *              g_PDMA_i32ErrCode = PDMA_ERR_ARG (vendor: the source length spilled into the destination field).
 */
void PDMA_SetStride(PDMA_T * pdma,uint32_t u32Ch, uint32_t u32DestLen, uint32_t u32SrcLen, uint32_t u32TransCount)
{
    /* eSPL patch 0022 (ERR_CL_M46X_049): STRIDE[6]; channel 6..15 wrote past the array */
    if(u32Ch >= PDMA_STRIDE_CH_NUM)
    {
        g_PDMA_i32ErrCode = PDMA_ERR_ARG;   /* eSPL patch 0022 */
        return;                             /* eSPL patch 0022 */
    }
    if((u32DestLen > 0xFFFFUL) || (u32SrcLen > 0xFFFFUL) || (u32TransCount > 0xFFFFUL))   /* eSPL patch 0082 (ERR_CL_M46X_323) */
    {
        g_PDMA_i32ErrCode = PDMA_ERR_ARG;   /* eSPL patch 0082 */
        return;                             /* eSPL patch 0082 */
    }
    g_PDMA_i32ErrCode = PDMA_OK;            /* eSPL patch 0022 */
    (pdma)->DSCT[u32Ch].CTL |= PDMA_DSCT_CTL_STRIDEEN_Msk;
    (pdma)->STRIDE[u32Ch].ASOCR = (u32DestLen << 16) | u32SrcLen;
    (pdma)->STRIDE[u32Ch].STCR = u32TransCount;
}

/**
 * @brief       Set PDMA Repeat
 *
 * @param[in]   pdma                The pointer of the specified PDMA module
 * @param[in]   u32Ch               The selected channel
 * @param[in]   u32DestInterval     Destination address interval count, 0 .. 0xFFFF
 * @param[in]   u32SrcInterval      Source address interval count, 0 .. 0xFFFF
 * @param[in]   u32RepeatCount      Repeat count, 0 .. 0xFFFF
 *
 * @return      None
 *
 * @details     This function set the selected repeat.
 *              Contract (eSPL patch 0082, ERR_CL_M46X_323): a value above 0xFFFF writes nothing and sets
 *              g_PDMA_i32ErrCode = PDMA_ERR_ARG (vendor: the source interval spilled into the destination field).
 */
void PDMA_SetRepeat(PDMA_T * pdma,uint32_t u32Ch, uint32_t u32DestInterval, uint32_t u32SrcInterval, uint32_t u32RepeatCount)
{
    /* eSPL patch 0022 (ERR_CL_M46X_049): REPEAT[2]; channel 2..15 wrote past the array */
    if(u32Ch >= PDMA_REPEAT_CH_NUM)
    {
        g_PDMA_i32ErrCode = PDMA_ERR_ARG;   /* eSPL patch 0022 */
        return;                             /* eSPL patch 0022 */
    }
    if((u32DestInterval > 0xFFFFUL) || (u32SrcInterval > 0xFFFFUL) || (u32RepeatCount > 0xFFFFUL))   /* eSPL patch 0082 (ERR_CL_M46X_323) */
    {
        g_PDMA_i32ErrCode = PDMA_ERR_ARG;   /* eSPL patch 0082 */
        return;                             /* eSPL patch 0082 */
    }
    g_PDMA_i32ErrCode = PDMA_OK;            /* eSPL patch 0022 */
    (pdma)->DSCT[u32Ch].CTL |= PDMA_DSCT_CTL_STRIDEEN_Msk;
    (pdma)->REPEAT[u32Ch].AICTL =((u32DestInterval)<<16) | (u32SrcInterval);
    (pdma)->REPEAT[u32Ch].RCNT = u32RepeatCount;
}

/**
 * @brief       Set PDMA Transfer Address
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 * @param[in]   u32Ch           The selected channel
 * @param[in]   u32SrcAddr      Source address
 * @param[in]   u32SrcCtrl      Source control attribute. Valid values are
 *                - \ref PDMA_SAR_INC
 *                - \ref PDMA_SAR_FIX
 * @param[in]   u32DstAddr      destination address
 * @param[in]   u32DstCtrl      destination control attribute. Valid values are
 *                - \ref PDMA_DAR_INC
 *                - \ref PDMA_DAR_FIX
 *
 * @return      None
 *
 * @details     This function set the selected channel source/destination address and attribute.
 */
void PDMA_SetTransferAddr(PDMA_T * pdma,uint32_t u32Ch, uint32_t u32SrcAddr, uint32_t u32SrcCtrl, uint32_t u32DstAddr, uint32_t u32DstCtrl)
{
    if((u32Ch >= PDMA_CH_MAX) || ((u32SrcCtrl != PDMA_SAR_INC) && (u32SrcCtrl != PDMA_SAR_FIX)) ||   /* eSPL patch 0040 */
       ((u32DstCtrl != PDMA_DAR_INC) && (u32DstCtrl != PDMA_DAR_FIX)))   /* eSPL patch 0040 */
    {   /* eSPL patch 0040 */
        (void)PDMA_ArgErr();   /* eSPL patch 0040 */
        return;   /* eSPL patch 0040 */
    }   /* eSPL patch 0040 */
    g_PDMA_i32ErrCode = PDMA_OK;   /* eSPL patch 0040 */
    (pdma)->DSCT[u32Ch].SA = u32SrcAddr;
    (pdma)->DSCT[u32Ch].DA = u32DstAddr;
    (pdma)->DSCT[u32Ch].CTL &= ~(PDMA_DSCT_CTL_SAINC_Msk | PDMA_DSCT_CTL_DAINC_Msk);
    (pdma)->DSCT[u32Ch].CTL |= (u32SrcCtrl | u32DstCtrl);
}

/**
 * @brief       Set PDMA Transfer Mode
  *
 * @param[in]   pdma            The pointer of the specified PDMA module
 * @param[in]   u32Ch           The selected channel
 * @param[in]   u32Peripheral   The selected peripheral. Valid values are
 *                - \ref PDMA_MEM
 *                - \ref PDMA_USB_TX
 *                - \ref PDMA_USB_RX
 *                - \ref PDMA_UART0_TX
 *                - \ref PDMA_UART0_RX
 *                - \ref PDMA_UART1_TX
 *                - \ref PDMA_UART1_RX
 *                - \ref PDMA_UART2_TX
 *                - \ref PDMA_UART2_RX
 *                - \ref PDMA_UART3_TX
 *                - \ref PDMA_UART3_RX
 *                - \ref PDMA_UART4_TX
 *                - \ref PDMA_UART4_RX
 *                - \ref PDMA_UART5_TX
 *                - \ref PDMA_UART5_RX
 *                - \ref PDMA_USCI0_TX
 *                - \ref PDMA_USCI0_RX
 *                - \ref PDMA_QSPI0_TX
 *                - \ref PDMA_QSPI0_RX
 *                - \ref PDMA_SPI0_TX
 *                - \ref PDMA_SPI0_RX
 *                - \ref PDMA_SPI1_TX
 *                - \ref PDMA_SPI1_RX
 *                - \ref PDMA_SPI2_TX
 *                - \ref PDMA_SPI2_RX
 *                - \ref PDMA_SPI3_TX
 *                - \ref PDMA_SPI3_RX
 *                - \ref PDMA_QSPI1_TX
 *                - \ref PDMA_QSPI1_RX
 *                - \ref PDMA_EPWM0_P1_RX
 *                - \ref PDMA_EPWM0_P2_RX
 *                - \ref PDMA_EPWM0_P3_RX
 *                - \ref PDMA_EPWM1_P1_RX
 *                - \ref PDMA_EPWM1_P2_RX
 *                - \ref PDMA_EPWM1_P3_RX
 *                - \ref PDMA_I2C0_TX
 *                - \ref PDMA_I2C0_RX
 *                - \ref PDMA_I2C1_TX
 *                - \ref PDMA_I2C1_RX
 *                - \ref PDMA_I2C2_TX
 *                - \ref PDMA_I2C2_RX
 *                - \ref PDMA_I2S0_TX
 *                - \ref PDMA_I2S0_RX
 *                - \ref PDMA_TMR0
 *                - \ref PDMA_TMR1
 *                - \ref PDMA_TMR2
 *                - \ref PDMA_TMR3
 *                - \ref PDMA_EADC0_RX
 *                - \ref PDMA_DAC0_TX
 *                - \ref PDMA_DAC1_TX
 *                - \ref PDMA_EPWM0_CH0_TX
 *                - \ref PDMA_EPWM0_CH1_TX
 *                - \ref PDMA_EPWM0_CH2_TX
 *                - \ref PDMA_EPWM0_CH3_TX
 *                - \ref PDMA_EPWM0_CH4_TX
 *                - \ref PDMA_EPWM0_CH5_TX
 *                - \ref PDMA_EPWM1_CH0_TX
 *                - \ref PDMA_EPWM1_CH1_TX
 *                - \ref PDMA_EPWM1_CH2_TX
 *                - \ref PDMA_EPWM1_CH3_TX
 *                - \ref PDMA_EPWM1_CH4_TX
 *                - \ref PDMA_EPWM1_CH5_TX
 *                - \ref PDMA_UART6_TX
 *                - \ref PDMA_UART6_RX
 *                - \ref PDMA_UART7_TX
 *                - \ref PDMA_UART7_RX
 *                - \ref PDMA_EADC1_RX
 *                - \ref PDMA_ACMP0
 *                - \ref PDMA_ACMP1
 *                - \ref PDMA_PSIO_TX
 *                - \ref PDMA_PSIO_RX
 *                - \ref PDMA_I2C3_TX
 *                - \ref PDMA_I2C3_RX
 *                - \ref PDMA_I2C4_TX
 *                - \ref PDMA_I2C4_RX
 *                - \ref PDMA_I2S1_TX
 *                - \ref PDMA_I2S1_RX
 *                - \ref PDMA_EINT0
 *                - \ref PDMA_EINT1
 *                - \ref PDMA_EINT2
 *                - \ref PDMA_EINT3
 *                - \ref PDMA_EINT4
 *                - \ref PDMA_EINT5
 *                - \ref PDMA_EINT6
 *                - \ref PDMA_EINT7
 *                - \ref PDMA_UART8_TX
 *                - \ref PDMA_UART8_RX
 *                - \ref PDMA_UART9_TX
 *                - \ref PDMA_UART9_RX
 *                - \ref PDMA_EADC2_RX
 *                - \ref PDMA_ACMP2
 *                - \ref PDMA_ACMP3
 * @param[in]   u32ScatterEn    Scatter-gather mode enable
 * @param[in]   u32DescAddr     Scatter-gather descriptor address
 *
 * @return      None
 *
 * @details     This function set the selected channel transfer mode. Include peripheral setting.
 */
void PDMA_SetTransferMode(PDMA_T * pdma,uint32_t u32Ch, uint32_t u32Peripheral, uint32_t u32ScatterEn, uint32_t u32DescAddr)
{
    if((u32Ch >= PDMA_CH_MAX) || (u32Peripheral > PDMA_REQSRC_MAX))   /* eSPL patch 0040 */
    {   /* eSPL patch 0040 */
        (void)PDMA_ArgErr();   /* eSPL patch 0040 */
        return;   /* eSPL patch 0040 */
    }   /* eSPL patch 0040 */
    au8ChSelect[PDMA_IDX(pdma)][u32Ch] = (uint8_t)u32Peripheral;   /* eSPL patch 0005 */
    switch(u32Ch)
    {
    case 0UL:
        (pdma)->REQSEL0_3 = ((pdma)->REQSEL0_3 & ~PDMA_REQSEL0_3_REQSRC0_Msk) | u32Peripheral;
        break;
    case 1UL:
        (pdma)->REQSEL0_3 = ((pdma)->REQSEL0_3 & ~PDMA_REQSEL0_3_REQSRC1_Msk) | (u32Peripheral << PDMA_REQSEL0_3_REQSRC1_Pos);
        break;
    case 2UL:
        (pdma)->REQSEL0_3 = ((pdma)->REQSEL0_3 & ~PDMA_REQSEL0_3_REQSRC2_Msk) | (u32Peripheral << PDMA_REQSEL0_3_REQSRC2_Pos);
        break;
    case 3UL:
        (pdma)->REQSEL0_3 = ((pdma)->REQSEL0_3 & ~PDMA_REQSEL0_3_REQSRC3_Msk) | (u32Peripheral << PDMA_REQSEL0_3_REQSRC3_Pos);
        break;
    case 4UL:
        (pdma)->REQSEL4_7 = ((pdma)->REQSEL4_7 & ~PDMA_REQSEL4_7_REQSRC4_Msk) | u32Peripheral;
        break;
    case 5UL:
        (pdma)->REQSEL4_7 = ((pdma)->REQSEL4_7 & ~PDMA_REQSEL4_7_REQSRC5_Msk) | (u32Peripheral << PDMA_REQSEL4_7_REQSRC5_Pos);
        break;
    case 6UL:
        (pdma)->REQSEL4_7 = ((pdma)->REQSEL4_7 & ~PDMA_REQSEL4_7_REQSRC6_Msk) | (u32Peripheral << PDMA_REQSEL4_7_REQSRC6_Pos);
        break;
    case 7UL:
        (pdma)->REQSEL4_7 = ((pdma)->REQSEL4_7 & ~PDMA_REQSEL4_7_REQSRC7_Msk) | (u32Peripheral << PDMA_REQSEL4_7_REQSRC7_Pos);
        break;
    case 8UL:
        (pdma)->REQSEL8_11 = ((pdma)->REQSEL8_11 & ~PDMA_REQSEL8_11_REQSRC8_Msk) | u32Peripheral;
        break;
    case 9UL:
        (pdma)->REQSEL8_11 = ((pdma)->REQSEL8_11 & ~PDMA_REQSEL8_11_REQSRC9_Msk) | (u32Peripheral << PDMA_REQSEL8_11_REQSRC9_Pos);
        break;
    case 10UL:
        (pdma)->REQSEL8_11 = ((pdma)->REQSEL8_11 & ~PDMA_REQSEL8_11_REQSRC10_Msk) | (u32Peripheral << PDMA_REQSEL8_11_REQSRC10_Pos);
        break;
    case 11UL:
        (pdma)->REQSEL8_11 = ((pdma)->REQSEL8_11 & ~PDMA_REQSEL8_11_REQSRC11_Msk) | (u32Peripheral << PDMA_REQSEL8_11_REQSRC11_Pos);
        break;
    case 12UL:
        (pdma)->REQSEL12_15 = ((pdma)->REQSEL12_15 & ~PDMA_REQSEL12_15_REQSRC12_Msk) | u32Peripheral;
        break;
    case 13UL:
        (pdma)->REQSEL12_15 = ((pdma)->REQSEL12_15 & ~PDMA_REQSEL12_15_REQSRC13_Msk) | (u32Peripheral << PDMA_REQSEL12_15_REQSRC13_Pos);
        break;
    case 14UL:
        (pdma)->REQSEL12_15 = ((pdma)->REQSEL12_15 & ~PDMA_REQSEL12_15_REQSRC14_Msk) | (u32Peripheral << PDMA_REQSEL12_15_REQSRC14_Pos);
        break;
    case 15UL:
        (pdma)->REQSEL12_15 = ((pdma)->REQSEL12_15 & ~PDMA_REQSEL12_15_REQSRC15_Msk) | (u32Peripheral << PDMA_REQSEL12_15_REQSRC15_Pos);
        break;
    default:
        break;
    }

    g_PDMA_i32ErrCode = PDMA_OK;   /* eSPL patch 0022 */
    if(u32ScatterEn)
    {
        if(PDMA_CheckDesc(pdma, u32Ch, u32DescAddr) != PDMA_OK)   /* eSPL patch 0022 (ERR_CL_M46X_050) */
        {
            return;                                                /* eSPL patch 0022 */
        }
        (pdma)->DSCT[u32Ch].CTL = ((pdma)->DSCT[u32Ch].CTL & ~PDMA_DSCT_CTL_OPMODE_Msk) | PDMA_OP_SCATTER;
        (pdma)->DSCT[u32Ch].NEXT = u32DescAddr - ((pdma)->SCATBA);
    }
    else
    {
        (pdma)->DSCT[u32Ch].CTL = ((pdma)->DSCT[u32Ch].CTL & ~PDMA_DSCT_CTL_OPMODE_Msk) | PDMA_OP_BASIC;
    }
}

/**
 * @brief       Set PDMA Burst Type and Size
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 * @param[in]   u32Ch           The selected channel
 * @param[in]   u32BurstType    Burst mode or single mode. Valid values are
 *                - \ref PDMA_REQ_SINGLE
 *                - \ref PDMA_REQ_BURST
 * @param[in]   u32BurstSize    Set the size of burst mode. Valid values are
 *                - \ref PDMA_BURST_128
 *                - \ref PDMA_BURST_64
 *                - \ref PDMA_BURST_32
 *                - \ref PDMA_BURST_16
 *                - \ref PDMA_BURST_8
 *                - \ref PDMA_BURST_4
 *                - \ref PDMA_BURST_2
 *                - \ref PDMA_BURST_1
 *
 * @return      None
 *
 * @details     This function set the selected channel burst type and size.
 */
void PDMA_SetBurstType(PDMA_T * pdma,uint32_t u32Ch, uint32_t u32BurstType, uint32_t u32BurstSize)
{
    if((u32Ch >= PDMA_CH_MAX) || ((u32BurstType & ~PDMA_DSCT_CTL_TXTYPE_Msk) != 0UL) ||   /* eSPL patch 0040 */
       ((u32BurstSize & ~PDMA_DSCT_CTL_BURSIZE_Msk) != 0UL))   /* eSPL patch 0040 */
    {   /* eSPL patch 0040 */
        (void)PDMA_ArgErr();   /* eSPL patch 0040 */
        return;   /* eSPL patch 0040 */
    }   /* eSPL patch 0040 */
    g_PDMA_i32ErrCode = PDMA_OK;   /* eSPL patch 0040 */
    (pdma)->DSCT[u32Ch].CTL &= ~(PDMA_DSCT_CTL_TXTYPE_Msk | PDMA_DSCT_CTL_BURSIZE_Msk);
    (pdma)->DSCT[u32Ch].CTL |= (u32BurstType | u32BurstSize);
}

/**
 * @brief       Enable timeout function
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 *
 * @param[in]   u32Mask         Channel enable bits.
 *
 * @return      None
 *
 * @details     This function enable timeout function of the selected channel(s).
 */
void PDMA_EnableTimeout(PDMA_T * pdma,uint32_t u32Mask)
{
    (pdma)->TOUTEN |= u32Mask;
}

/**
 * @brief       Disable timeout function
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 *
 * @param[in]   u32Mask         Channel enable bits.
 *
 * @return      None
 *
 * @details     This function disable timeout function of the selected channel(s).
 */
void PDMA_DisableTimeout(PDMA_T * pdma,uint32_t u32Mask)
{
    (pdma)->TOUTEN &= ~u32Mask;
}

/**
 * @brief       Set PDMA Timeout Count
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 * @param[in]   u32Ch           The selected channel,
 * @param[in]   u32OnOff        Enable/disable time out function
 * @param[in]   u32TimeOutCnt   Timeout count, 0 .. 0xFFFF
 *
 * @return      None
 *
 * @details     This function set the timeout count.
 *              Contract (eSPL patch 0082, ERR_CL_M46X_323): a count above 0xFFFF writes nothing (no
 *              TOUTEN change) and sets g_PDMA_i32ErrCode = PDMA_ERR_ARG (vendor: on an even channel the upper
 *              half went into the odd channel's TOC).
 */
void PDMA_SetTimeOut(PDMA_T * pdma,uint32_t u32Ch, uint32_t u32OnOff, uint32_t u32TimeOutCnt)
{
    /* eSPL patch 0022 (ERR_CL_M46X_049): channel >= 16 ignored the counter but set TOUTEN */
    if(u32Ch >= PDMA_CH_MAX)
    {
        g_PDMA_i32ErrCode = PDMA_ERR_ARG;   /* eSPL patch 0022 */
        return;                             /* eSPL patch 0022 */
    }
    if(u32TimeOutCnt > 0xFFFFUL)            /* eSPL patch 0082 (ERR_CL_M46X_323) */
    {
        g_PDMA_i32ErrCode = PDMA_ERR_ARG;   /* eSPL patch 0082 */
        return;                             /* eSPL patch 0082 */
    }
    g_PDMA_i32ErrCode = PDMA_OK;            /* eSPL patch 0022 */
    switch(u32Ch)
    {
    case 0UL:
        (pdma)->TOC0_1 = ((pdma)->TOC0_1 & ~PDMA_TOC0_1_TOC0_Msk) | u32TimeOutCnt;
        break;
    case 1UL:
        (pdma)->TOC0_1 = ((pdma)->TOC0_1 & ~PDMA_TOC0_1_TOC1_Msk) | (u32TimeOutCnt << PDMA_TOC0_1_TOC1_Pos);
        break;
    case 2UL:
        (pdma)->TOC2_3 = ((pdma)->TOC2_3 & ~PDMA_TOC2_3_TOC2_Msk) | u32TimeOutCnt;
        break;
    case 3UL:
        (pdma)->TOC2_3 = ((pdma)->TOC2_3 & ~PDMA_TOC2_3_TOC3_Msk) | (u32TimeOutCnt << PDMA_TOC2_3_TOC3_Pos);
        break;
    case 4UL:
        (pdma)->TOC4_5 = ((pdma)->TOC4_5 & ~PDMA_TOC4_5_TOC4_Msk) | u32TimeOutCnt;
        break;
    case 5UL:
        (pdma)->TOC4_5 = ((pdma)->TOC4_5 & ~PDMA_TOC4_5_TOC5_Msk) | (u32TimeOutCnt << PDMA_TOC4_5_TOC5_Pos);
        break;
    case 6UL:
        (pdma)->TOC6_7 = ((pdma)->TOC6_7 & ~PDMA_TOC6_7_TOC6_Msk) | u32TimeOutCnt;
        break;
    case 7UL:
        (pdma)->TOC6_7 = ((pdma)->TOC6_7 & ~PDMA_TOC6_7_TOC7_Msk) | (u32TimeOutCnt << PDMA_TOC6_7_TOC7_Pos);
        break;
    case 8UL:
        (pdma)->TOC8_9 = ((pdma)->TOC8_9 & ~PDMA_TOC8_9_TOC8_Msk) | u32TimeOutCnt;
        break;
    case 9UL:
        (pdma)->TOC8_9 = ((pdma)->TOC8_9 & ~PDMA_TOC8_9_TOC9_Msk) | (u32TimeOutCnt << PDMA_TOC8_9_TOC9_Pos);
        break;
    case 10UL:
        (pdma)->TOC10_11 = ((pdma)->TOC10_11 & ~PDMA_TOC10_11_TOC10_Msk) | u32TimeOutCnt;
        break;
    case 11UL:
        (pdma)->TOC10_11 = ((pdma)->TOC10_11 & ~PDMA_TOC10_11_TOC11_Msk) | (u32TimeOutCnt << PDMA_TOC10_11_TOC11_Pos);
        break;
    case 12UL:
        (pdma)->TOC12_13 = ((pdma)->TOC12_13 & ~PDMA_TOC12_13_TOC12_Msk) | u32TimeOutCnt;
        break;
    case 13UL:
        (pdma)->TOC12_13 = ((pdma)->TOC12_13 & ~PDMA_TOC12_13_TOC13_Msk) | (u32TimeOutCnt << PDMA_TOC12_13_TOC13_Pos);
        break;
    case 14UL:
        (pdma)->TOC14_15 = ((pdma)->TOC14_15 & ~PDMA_TOC14_15_TOC14_Msk) | u32TimeOutCnt;
        break;
    case 15UL:
        (pdma)->TOC14_15 = ((pdma)->TOC14_15 & ~PDMA_TOC14_15_TOC15_Msk) | (u32TimeOutCnt << PDMA_TOC14_15_TOC15_Pos);
        break;
    default:
        break;
    }

    if (u32OnOff)
    {
        (pdma)->TOUTEN |= (1UL << u32Ch);
    }
    else
    {
        (pdma)->TOUTEN &= ~(1UL << u32Ch);
    }
}

/**
 * @brief       Trigger PDMA
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 * @param[in]   u32Ch           The selected channel
 *
 * @return      None
 *
 * @details     This function trigger the selected channel.
 */
void PDMA_Trigger(PDMA_T * pdma,uint32_t u32Ch)
{
    if(u32Ch >= PDMA_CH_MAX)   /* eSPL patch 0040 */
    {   /* eSPL patch 0040 */
        (void)PDMA_ArgErr();   /* eSPL patch 0040 */
        return;   /* eSPL patch 0040 */
    }   /* eSPL patch 0040 */
    /* eSPL patch 0005: table per controller; a skipped trigger (peripheral channel, or channel
       disabled by a rejected count) is reported, the vendor code skipped it silently. */
    if((au8ChSelect[PDMA_IDX(pdma)][u32Ch] == PDMA_MEM) && (((pdma)->CHCTL & (1UL << u32Ch)) != 0UL))
    {
        (pdma)->SWREQ = (1UL << u32Ch);
        g_PDMA_i32ErrCode = PDMA_OK;           /* eSPL patch 0005 */
    }
    else
    {
        g_PDMA_i32ErrCode = PDMA_ERR_CHANNEL;  /* eSPL patch 0005 */
    }
}

/**
 * @brief       Enable Interrupt
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 * @param[in]   u32Ch           The selected channel
 * @param[in]   u32Mask         The Interrupt Type. Valid values are
 *                - \ref PDMA_INT_TRANS_DONE
 *                - \ref PDMA_INT_TEMPTY
 *                - \ref PDMA_INT_TIMEOUT
 *
 * @return      None
 *
 * @details     This function enable the selected channel interrupt.
 */
void PDMA_EnableInt(PDMA_T * pdma,uint32_t u32Ch, uint32_t u32Mask)
{
    if(u32Ch >= PDMA_CH_MAX)   /* eSPL patch 0040 */
    {   /* eSPL patch 0040 */
        (void)PDMA_ArgErr();   /* eSPL patch 0040 */
        return;   /* eSPL patch 0040 */
    }   /* eSPL patch 0040 */
    g_PDMA_i32ErrCode = PDMA_OK;   /* eSPL patch 0040 */
    if(u32Mask & PDMA_INT_TRANS_DONE)
    {
        (pdma)->INTEN |= (1UL << u32Ch);
    }
    if(u32Mask & PDMA_INT_TEMPTY)
    {
        (pdma)->DSCT[u32Ch].CTL &= ~PDMA_DSCT_CTL_TBINTDIS_Msk;
    }
    if(u32Mask & PDMA_INT_TIMEOUT)
    {
        (pdma)->TOUTIEN |= (1UL << u32Ch);
    }
}

/**
 * @brief       Disable Interrupt
 *
 * @param[in]   pdma            The pointer of the specified PDMA module
 * @param[in]   u32Ch           The selected channel
 * @param[in]   u32Mask         The Interrupt Type. Valid values are
 *                - \ref PDMA_INT_TRANS_DONE
 *                - \ref PDMA_INT_TEMPTY
 *                - \ref PDMA_INT_TIMEOUT
 *
 * @return      None
 *
 * @details     This function disable the selected channel interrupt.
 * @note        The transfer done interrupt is disabled when table empty interrupt is disabled(PDMA_INT_TEMPTY).
 */
void PDMA_DisableInt(PDMA_T * pdma,uint32_t u32Ch, uint32_t u32Mask)
{
    if(u32Ch >= PDMA_CH_MAX)   /* eSPL patch 0040 */
    {   /* eSPL patch 0040 */
        (void)PDMA_ArgErr();   /* eSPL patch 0040 */
        return;   /* eSPL patch 0040 */
    }   /* eSPL patch 0040 */
    g_PDMA_i32ErrCode = PDMA_OK;   /* eSPL patch 0040 */

    if(u32Mask & PDMA_INT_TRANS_DONE)
    {
        (pdma)->INTEN &= ~(1UL << u32Ch);
    }
    if(u32Mask & PDMA_INT_TEMPTY)
    {
        (pdma)->DSCT[u32Ch].CTL |= PDMA_DSCT_CTL_TBINTDIS_Msk;
    }
    if(u32Mask & PDMA_INT_TIMEOUT)
    {
        (pdma)->TOUTIEN &= ~(1UL << u32Ch);
    }

}

/**
 * @brief       Stop a channel and wait for the current transfer to end (eSPL patch 0040)
 *
 * @param[in]   pdma        The pointer of the specified PDMA module
 * @param[in]   u32Ch       The selected channel, 0 .. 15
 *
 * @retval      PDMA_OK          paused, CHENn and REQSTSn cleared
 * @retval      PDMA_ERR_ARG     channel >= 16, nothing written
 * @retval      PDMA_ERR_TIMEOUT REQSTSn still set after SystemCoreClock + 1 reads
 *
 * @details     ERR_CL_M46X_052: PDMA_STOP is the same write as PDMA_PAUSE and returns while the
 *              current transfer may still run (TRM: REQSTSn clears after the current transfer). This
 *              function writes PAUSE and polls PDMA_TRGSTS.REQSTSn. The descriptor keeps the remaining
 *              count: before the channel is used again the caller sets count, addresses and mode again
 *              (PDMA_SetTransferCnt / PDMA_SetTransferAddr / PDMA_SetTransferMode) or closes it with
 *              PDMA_CloseChannel. CHRST is not used (self-clearing not documented, as 0022).
 */
int32_t PDMA_StopChannel(PDMA_T * pdma, uint32_t u32Ch)   /* eSPL patch 0040 */
{   /* eSPL patch 0040 */
    uint32_t u32Cnt;   /* eSPL patch 0040 */

    if(u32Ch >= PDMA_CH_MAX)   /* eSPL patch 0040 */
    {   /* eSPL patch 0040 */
        return PDMA_ArgErr();   /* eSPL patch 0040 */
    }   /* eSPL patch 0040 */
    (pdma)->PAUSE = (1UL << u32Ch);   /* eSPL patch 0040 */
    for(u32Cnt = SystemCoreClock; ((pdma)->TRGSTS & (1UL << u32Ch)) != 0UL; u32Cnt--)   /* eSPL patch 0040 */
    {   /* eSPL patch 0040 */
        if(u32Cnt == 0UL)   /* eSPL patch 0040 */
        {   /* eSPL patch 0040 */
            g_PDMA_i32ErrCode = PDMA_ERR_TIMEOUT;   /* eSPL patch 0040 */
            return PDMA_ERR_TIMEOUT;   /* eSPL patch 0040 */
        }   /* eSPL patch 0040 */
    }   /* eSPL patch 0040 */
    g_PDMA_i32ErrCode = PDMA_OK;   /* eSPL patch 0040 */
    return PDMA_OK;   /* eSPL patch 0040 */
}   /* eSPL patch 0040 */

/*@}*/ /* end of group PDMA_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group PDMA_Driver */

/*@}*/ /* end of group Standard_Driver */

