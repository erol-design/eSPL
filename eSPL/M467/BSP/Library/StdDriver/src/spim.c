/**************************************************************************//**
 * @file    spim.c
 * @version V1.00
 * @brief   M460 series SPIM driver
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
*****************************************************************************/

#include <stdio.h>
#include <string.h>
#include "NuMicro.h"


/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup SPIM_Driver SPIM Driver
  @{
*/

/** @addtogroup SPIM_EXPORTED_FUNCTIONS SPIM Exported Functions
  @{
*/


/** @cond HIDDEN_SYMBOLS */


#define ENABLE_DEBUG    0

#if ENABLE_DEBUG
#define SPIM_DBGMSG   printf
#else
#define SPIM_DBGMSG(...)   do { } while (0)      /* disable debug */
#endif

static volatile uint8_t  g_Supported_List[] =
{
    MFGID_WINBOND,
    MFGID_MXIC,
    MFGID_EON,
    MFGID_ISSI,
    MFGID_SPANSION
};

/* eSPL patch 0009 (ERR_CL_M46X_079): the vendor comments name g_SPIM_i32ErrCode, but the
   variable did not exist. It holds the result of the last SPIM_IO_* / SPIM_DMA_* / erase call. */
int32_t g_SPIM_i32ErrCode = SPIM_OK;

static void  N_delay(int n);
static void SwitchNBitOutput(uint32_t u32NBit);
static void SwitchNBitInput(uint32_t u32NBit);
static int32_t spim_write(uint8_t pu8TxBuf[], uint32_t u32NTx);
static int32_t spim_read(uint8_t pu8RxBuf[], uint32_t u32NRx);
static void SPIM_WriteStatusRegister(uint8_t dataBuf[], uint32_t u32NTx, uint32_t u32NBit);
static int32_t SPIM_ReadStatusRegister(uint8_t dataBuf[], uint32_t u32NRx, uint32_t u32NBit);   /* eSPL patch 0057 */
static void SPIM_ReadStatusRegister2(uint8_t dataBuf[], uint32_t u32NRx, uint32_t u32NBit);
static void SPIM_WriteStatusRegister2(uint8_t dataBuf[], uint32_t u32NTx, uint32_t u32NBit);
static void SPIM_ReadStatusRegister3(uint8_t dataBuf[], uint32_t u32NRx, uint32_t u32NBit);
static void SPIM_ReadSecurityRegister(uint8_t dataBuf[], uint32_t u32NRx, uint32_t u32NBit);
static int spim_wait_write_done(uint32_t u32NBit);
static int32_t spim_set_write_enable(int isEn, uint32_t u32NBit);   /* eSPL patch 0057 */
static void spim_enable_spansion_quad_mode(int isEn);
static void spim_eon_set_qpi_mode(int isEn);
static void SPIM_SPANSION_4Bytes_Enable(int isEn, uint32_t u32NBit);
static int32_t SPIM_WriteInPageDataByIo(uint32_t u32Addr, int is4ByteAddr, uint32_t u32NTx, uint8_t pu8TxBuf[], uint8_t wrCmd,
                                        uint32_t u32NBitCmd, uint32_t u32NBitAddr, uint32_t u32NBitDat, int isSync);   /* eSPL patch 0009: was void */
static int32_t SPIM_WriteInPageDataByPageWrite(uint32_t u32Addr, int is4ByteAddr, uint32_t u32NTx,
        uint8_t pu8TxBuf[], uint32_t wrCmd, int isSync);
static int32_t spim_prepare(void);   /* eSPL patch 0030 */
static int32_t spim_dma_check(uint32_t u32Addr, uint32_t u32Cnt, const uint8_t pu8Buf[]);   /* eSPL patch 0030 */


/* eSPL patch 0030 (ERR_CL_M46X_084, 083, 148): common entry check of the DMA and DMM functions.
   1. TRM 6.29: after a direct memory mapping access wait at least 250 SPIM bus cycles before any SPIM
      register is changed. SPIM_CLK = HCLK / (2 * DIVIDER) (DIVIDER 0: HCLK); one loop step takes at
      least one CPU (= HCLK) cycle, so 250 * (2 * DIVIDER) steps are always long enough.
   2. SPIMEN still set (a transfer runs, or an earlier call timed out and left it running): nothing is
      written, SPIM_ERR_BUSY (spim_reg.h: no register write during a transfer). */
static int32_t spim_prepare(void)   /* eSPL patch 0030 */
{
    if (SPIM_GET_OP_MODE() == SPIM_CTL0_OPMODE_DIRECTMAP)   /* eSPL patch 0030 */
    {
        uint32_t u32Div = SPIM_GET_CLOCK_DIVIDER();   /* eSPL patch 0030 */
        uint32_t u32Loop = 250UL * ((u32Div == 0UL) ? 1UL : (2UL * u32Div));   /* eSPL patch 0030 */

        while (u32Loop-- > 0UL)   /* eSPL patch 0030 */
        {
            __NOP();   /* eSPL patch 0030 */
        }
    }
    if (SPIM_IS_BUSY())   /* eSPL patch 0030 */
    {
        g_SPIM_i32ErrCode = SPIM_ERR_BUSY;   /* eSPL patch 0030 */
        return SPIM_ERR_BUSY;   /* eSPL patch 0030 */
    }
    return SPIM_OK;   /* eSPL patch 0030 */
}

/* eSPL patch 0030 (ERR_CL_M46X_083): DMA arguments per spim_reg.h: SRAMADDR word-aligned, DMACNT a
   multiple of 4 in 1..0xFFFFFC; the device address word-aligned. */
static int32_t spim_dma_check(uint32_t u32Addr, uint32_t u32Cnt, const uint8_t pu8Buf[])   /* eSPL patch 0030 */
{
    if ((pu8Buf == NULL) || (((uintptr_t)pu8Buf & 3U) != 0U) || (u32Cnt == 0UL) ||   /* eSPL patch 0030 */
            ((u32Cnt & 3UL) != 0UL) || (u32Cnt > SPIM_DMACNT_DMACNT_Msk) || ((u32Addr & 3UL) != 0UL))   /* eSPL patch 0030 */
    {
        g_SPIM_i32ErrCode = SPIM_ERR_ARG;   /* eSPL patch 0030 */
        return SPIM_ERR_ARG;   /* eSPL patch 0030 */
    }
    return SPIM_OK;   /* eSPL patch 0030 */
}

static void  N_delay(int n)
{
    while (n-- > 0)
    {
        __NOP();
    }
}

static void SwitchNBitOutput(uint32_t u32NBit)
{
    switch (u32NBit)
    {
    case 1UL:
        SPIM_ENABLE_SING_OUTPUT_MODE();     /* 1-bit, Output. */
        break;

    case 2UL:
        SPIM_ENABLE_DUAL_OUTPUT_MODE();     /* 2-bit, Output. */
        break;

    case 4UL:
        SPIM_ENABLE_QUAD_OUTPUT_MODE();     /* 4-bit, Output. */
        break;

    default:
        break;
    }
}

static void SwitchNBitInput(uint32_t u32NBit)
{
    switch (u32NBit)
    {
    case 1UL:
        SPIM_ENABLE_SING_INPUT_MODE();      /* 1-bit, Input.  */
        break;

    case 2UL:
        SPIM_ENABLE_DUAL_INPUT_MODE();      /* 2-bit, Input.  */
        break;

    case 4UL:
        SPIM_ENABLE_QUAD_INPUT_MODE();      /* 4-bit, Input.  */
        break;

    default:
        break;
    }
}


/**
  * @brief      Write data to SPI slave.
  * @param      pu8TxBuf    Transmit buffer.
  * @param      u32NTx      Number of bytes to transmit.
  * @retval     SPIM_OK          SPIM operation OK.
  * @retval     SPIM_ERR_TIMEOUT SPIM operation abort due to timeout error.
  * @note       This function sets g_SPIM_i32ErrCode to SPIM_TIMEOUT_ERR if waiting SPIM time-out.
  */
static int32_t spim_write(uint8_t pu8TxBuf[], uint32_t u32NTx)
{
    uint32_t  buf_idx = 0UL;
    uint32_t u32TimeOutCount = 0UL;

    while (u32NTx)
    {
        uint32_t dataNum = 0UL, dataNum2;

        if (u32NTx >= 16UL)
        {
            dataNum = 4UL;
        }
        else if (u32NTx >= 12UL)
        {
            dataNum = 3UL;
        }
        else if (u32NTx >= 8UL)
        {
            dataNum = 2UL;
        }
        else if (u32NTx >= 4UL)
        {
            dataNum = 1UL;
        }

        dataNum2 = dataNum;
        while (dataNum2)
        {
            uint32_t tmp;

            memcpy(&tmp, &pu8TxBuf[buf_idx], 4U);
            buf_idx += 4UL;
            u32NTx -= 4UL;

            dataNum2 --;
            /*  *((__O uint32_t *) &SPIM->TX0 + dataNum2) = tmp; */
            SPIM->TX[dataNum2] = tmp;
        }

        if (dataNum)
        {
            SPIM_SET_OPMODE(SPIM_CTL0_OPMODE_IO);    /* Switch to Normal mode. */
            SPIM_SET_DATA_WIDTH(32UL);
            SPIM_SET_DATA_NUM(dataNum);
            SPIM_SET_GO();
            u32TimeOutCount = SPIM_TIMEOUT;
            SPIM_WAIT_FREE()
            {
                if(--u32TimeOutCount == 0) { g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT; return SPIM_ERR_TIMEOUT; }   /* eSPL patch 0009 */
            }
        }

        if (u32NTx && (u32NTx < 4UL))
        {
            uint32_t  rnm, tmp;

            rnm = u32NTx;
            memcpy(&tmp, &pu8TxBuf[buf_idx], u32NTx);
            buf_idx += u32NTx;
            u32NTx = 0UL;
            SPIM->TX[0] = tmp;

            SPIM_SET_OPMODE(SPIM_CTL0_OPMODE_IO);    /* Switch to Normal mode. */
            SPIM_SET_DATA_WIDTH(rnm * 8UL);
            SPIM_SET_DATA_NUM(1UL);
            SPIM_SET_GO();
            u32TimeOutCount = SPIM_TIMEOUT;
            SPIM_WAIT_FREE()
            {
                if(--u32TimeOutCount == 0) { g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT; return SPIM_ERR_TIMEOUT; }   /* eSPL patch 0009 */
            }
        }
    }

    return SPIM_OK;
}

/**
  * @brief      Read data from SPI slave.
  * @param      pu8TxBuf    Receive buffer.
  * @param      u32NRx      Size of receive buffer in bytes.
  * @retval     SPIM_OK          SPIM operation OK.
  * @retval     SPIM_ERR_TIMEOUT SPIM operation abort due to timeout error.
  * @note       This function sets g_SPIM_i32ErrCode to SPIM_TIMEOUT_ERR if waiting SPIM time-out.
  */
static int32_t spim_read(uint8_t pu8RxBuf[], uint32_t u32NRx)
{
    uint32_t  buf_idx = 0UL;
    uint32_t u32TimeOutCount = 0UL;

    while (u32NRx)
    {
        uint32_t dataNum = 0UL;   /* number of words */

        if (u32NRx >= 16UL)
        {
            dataNum = 4UL;
        }
        else if (u32NRx >= 12UL)
        {
            dataNum = 3UL;
        }
        else if (u32NRx >= 8UL)
        {
            dataNum = 2UL;
        }
        else if (u32NRx >= 4UL)
        {
            dataNum = 1UL;
        }

        if (dataNum)
        {
            SPIM_SET_OPMODE(SPIM_CTL0_OPMODE_IO);    /* Switch to Normal mode. */
            SPIM_SET_DATA_WIDTH(32UL);
            SPIM_SET_DATA_NUM(dataNum);
            SPIM_SET_GO();
            u32TimeOutCount = SPIM_TIMEOUT;
            SPIM_WAIT_FREE()
            {
                if(--u32TimeOutCount == 0) { g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT; return SPIM_ERR_TIMEOUT; }   /* eSPL patch 0009 */
            }
        }

        while (dataNum)
        {
            uint32_t tmp;

            tmp = SPIM->RX[dataNum-1UL];
            memcpy(&pu8RxBuf[buf_idx], &tmp, 4U);
            buf_idx += 4UL;
            dataNum --;
            u32NRx -= 4UL;
        }

        if (u32NRx && (u32NRx < 4UL))
        {
            uint32_t tmp;

            SPIM_SET_OPMODE(SPIM_CTL0_OPMODE_IO);    /* Switch to Normal mode. */
            SPIM_SET_DATA_WIDTH(u32NRx * 8UL);
            SPIM_SET_DATA_NUM(1UL);
            SPIM_SET_GO();
            u32TimeOutCount = SPIM_TIMEOUT;
            SPIM_WAIT_FREE()
            {
                if(--u32TimeOutCount == 0) { g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT; return SPIM_ERR_TIMEOUT; }   /* eSPL patch 0009 */
            }

            tmp = SPIM->RX[0];
            memcpy(&pu8RxBuf[buf_idx], &tmp, u32NRx);
            buf_idx += u32NRx;
            u32NRx = 0UL;
        }
    }

    return SPIM_OK;
}

/**
  * @brief      Issue Read Status Register #1 command.
  * @param      dataBuf     Receive buffer.
  * @param      u32NRx      Size of receive buffer.
  * @param      u32NBit     N-bit transmit/receive.
  * @retval     SPIM_OK          Status read (eSPL patch 0057)
  * @retval     SPIM_ERR_TIMEOUT Command or read timed out; dataBuf not valid (eSPL patch 0057, ERR_CL_M46X_172)
  */
static int32_t SPIM_ReadStatusRegister(uint8_t dataBuf[], uint32_t u32NRx, uint32_t u32NBit)   /* eSPL patch 0057 */
{
    uint8_t cmdBuf[] = {OPCODE_RDSR};            /* 1-byte Read Status Register #1 command. */
    int32_t i32Ret;                              /* eSPL patch 0057 */

    SPIM_SET_SS_EN(1);                          /* CS activated. */
    SwitchNBitOutput(u32NBit);
    i32Ret = spim_write(cmdBuf, sizeof (cmdBuf));   /* eSPL patch 0057: result kept (vendor dropped it) */
    if (i32Ret == SPIM_OK)                       /* eSPL patch 0057 */
    {
        SwitchNBitInput(u32NBit);
        i32Ret = spim_read(dataBuf, u32NRx);     /* eSPL patch 0057 */
    }
    SPIM_SET_SS_EN(0);                          /* CS deactivated. */
    return i32Ret;                               /* eSPL patch 0057 */
}

/**
  * @brief      Issue Write Status Register #1 command.
  * @param      dataBuf     Transmit buffer.
  * @param      u32NTx      Size of transmit buffer.
  * @param      u32NBit     N-bit transmit/receive.
  * @return     None.
  */
static void SPIM_WriteStatusRegister(uint8_t dataBuf[], uint32_t u32NTx, uint32_t u32NBit)
{
    uint8_t cmdBuf[] = {OPCODE_WRSR, 0x00U};     /* 1-byte Write Status Register #1 command + 1-byte data. */

    cmdBuf[1] = dataBuf[0];
    SPIM_SET_SS_EN(1);                          /* CS activated. */
    SwitchNBitOutput(u32NBit);
    spim_write(cmdBuf, sizeof (cmdBuf));
    SPIM_SET_SS_EN(0);                          /* CS deactivated. */
}

/**
  * @brief      Issue Read Status Register #2 command.
  * @param      dataBuf     Receive buffer.
  * @param      u32NRx      Size of receive buffer.
 * @param       u32NBit     N-bit transmit/receive.
  * @return     None.
  */
static void SPIM_ReadStatusRegister2(uint8_t dataBuf[], uint32_t u32NRx, uint32_t u32NBit)
{
    uint8_t cmdBuf[] = {OPCODE_RDSR2};           /* 1-byte Read Status Register #1 command. */

    SPIM_SET_SS_EN(1);                          /* CS activated.  */
    SwitchNBitOutput(u32NBit);
    spim_write(cmdBuf, sizeof (cmdBuf));
    SwitchNBitInput(u32NBit);
    spim_read(dataBuf, u32NRx);
    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */
}

/**
  * @brief      Issue Winbond Write Status Register command. This command write both Status Register-1
  *             and Status Register-2.
  * @param      dataBuf     Transmit buffer.
  * @param      u32NTx      Size of transmit buffer.
  * @param      u32NBit     N-bit transmit/receive.
  * @return     None.
  */
static void SPIM_WriteStatusRegister2(uint8_t dataBuf[], uint32_t u32NTx, uint32_t u32NBit)
{
    uint8_t cmdBuf[3] = {OPCODE_WRSR, 0U, 0U};

    cmdBuf[1] = dataBuf[0];
    cmdBuf[2] = dataBuf[1];

    SPIM_SET_SS_EN(1);                          /* CS activated.    */
    SwitchNBitOutput(u32NBit);
    spim_write(cmdBuf, sizeof (cmdBuf));
    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */
}

#if 0  /* not used */
/**
  * @brief      Issue Write Status Register #3 command.
  * @param      dataBuf     Transmit buffer.
  * @param      u32NTx      Size of transmit buffer.
  * @param      u32NBit     N-bit transmit/receive.
  * @return     None.
  */
static void SPIM_WriteStatusRegister3(uint8_t dataBuf[], uint32_t u32NTx, uint32_t u32NBit)
{
    uint8_t cmdBuf[] = {OPCODE_WRSR3, 0x00U};    /* 1-byte Write Status Register #2 command + 1-byte data. */
    cmdBuf[1] = dataBuf[0];

    SPIM_SET_SS_EN(1);                          /* CS activated. */
    SwitchNBitOutput(u32NBit);
    spim_write(cmdBuf, sizeof (cmdBuf));
    SPIM_SET_SS_EN(0);                          /* CS deactivated. */
}
#endif

/**
  * @brief      Issue Read Status Register #3 command.
  * @param      dataBuf     Receive buffer.
  * @param      u32NRx      Size of receive buffer.
  * @param      u32NBit     N-bit transmit/receive.
  * @return     None.
  */
static void SPIM_ReadStatusRegister3(uint8_t dataBuf[], uint32_t u32NRx, uint32_t u32NBit)
{
    uint8_t cmdBuf[] = {OPCODE_RDSR3};           /* 1-byte Read Status Register #1 command. */

    SPIM_SET_SS_EN(1);                          /* CS activated. */
    SwitchNBitOutput(u32NBit);
    spim_write(cmdBuf, sizeof (cmdBuf));
    SwitchNBitInput(u32NBit);
    spim_read(dataBuf, u32NRx);
    SPIM_SET_SS_EN(0);                          /* CS deactivated. */
}

#if 0  /* not used */
/**
  * @brief      Issue Write Security Register command.
  * @param      dataBuf     Transmit buffer.
  * @param      u32NTx      Size of transmit buffer.
  * @param      u32NBit     N-bit transmit/receive.
  * @return     None.
  */
static void SPIM_WriteSecurityRegister(uint8_t dataBuf[], uint32_t u32NTx, uint32_t u32NBit)
{
    uint8_t cmdBuf[] = {OPCODE_WRSCUR, 0x00U};   /* 1-byte Write Status Register #2 command + 1-byte data. */
    cmdBuf[1] = dataBuf[0];

    SPIM_SET_SS_EN(1);                          /* CS activated. */
    SwitchNBitOutput(u32NBit);
    spim_write(cmdBuf, sizeof (cmdBuf));
    SPIM_SET_SS_EN(0);                          /* CS deactivated. */
}
#endif

/**
  * @brief      Issue Read Security Register command.
  * @param      dataBuf     Receive buffer.
  * @param      u32NRx      Size of receive buffer.
  * @param      u32NBit     N-bit transmit/receive.
  * @return     None.
  */
static void SPIM_ReadSecurityRegister(uint8_t dataBuf[], uint32_t u32NRx, uint32_t u32NBit)
{
    uint8_t cmdBuf[] = {OPCODE_RDSCUR};          /* 1-byte Read Status Register #1 command. */

    SPIM_SET_SS_EN(1);                          /* CS activated. */
    SwitchNBitOutput(u32NBit);
    spim_write(cmdBuf, sizeof (cmdBuf));
    SwitchNBitInput(u32NBit);
    spim_read(dataBuf, u32NRx);
    SPIM_SET_SS_EN(0);                          /* CS deactivated. */
}

/**
  * @brief      Check if Erase/Write is done.
  * @return     0: Not done. 1: Done.
  */
/**
  * @brief      Wait until Erase/Write done.
  * @param      u32NBit     N-bit transmit/receive.
  * @return     0           SPIM write done.
  * @return     -1          WIP still set at the end of the loop, or a status read failed (eSPL patch 0057).
  * @note       eSPL patch 0057 (ERR_CL_M46X_172): a failed status read ends the wait with -1. The vendor code
  *             evaluated the status byte of a failed read (uninitialised) and could report "done".
  */
static int spim_wait_write_done(uint32_t u32NBit)
{
    uint32_t   count;
    int        ret = -1;
    uint8_t    status[1];                        /* eSPL patch 0057 */

    for (count = 0UL; count < SystemCoreClock/10UL; count++)
    {
        status[0] = SR_WIP;                      /* eSPL patch 0057: "busy" unless a read succeeds */
        if (SPIM_ReadStatusRegister(status, sizeof (status), u32NBit) != SPIM_OK)   /* eSPL patch 0057 */
        {
            break;                               /* eSPL patch 0057: ret stays -1 */
        }
        if ((status[0] & SR_WIP) == 0U)          /* eSPL patch 0057 */
        {
            ret = 0;
            break;
        }
    }
    if (ret != 0)
    {
        SPIM_DBGMSG("spim_wait_write_done time-out!!\n");
    }
    return ret;
}

/**
  * @brief      Issue Write Enable/disable command.
  * @param      isEn        Enable/disable.
  * @param      u32NBit     N-bit transmit/receive.
  * @retval     SPIM_OK          Command sent (eSPL patch 0057)
  * @retval     SPIM_ERR_TIMEOUT Command timed out (eSPL patch 0057, ERR_CL_M46X_172)
  */
static int32_t spim_set_write_enable(int isEn, uint32_t u32NBit)   /* eSPL patch 0057: was void */
{
    uint8_t cmdBuf[] = {0U};                     /* 1-byte Write Enable command. */
    int32_t i32Ret;                              /* eSPL patch 0057 */
    cmdBuf[0] = isEn ? OPCODE_WREN : OPCODE_WRDI;

    SPIM_SET_SS_EN(1);                          /* CS activated.   */
    SwitchNBitOutput(u32NBit);
    i32Ret = spim_write(cmdBuf, sizeof (cmdBuf));   /* eSPL patch 0057 */
    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */
    return i32Ret;                               /* eSPL patch 0057 */
}

/** @endcond HIDDEN_SYMBOLS */

/**
  * @brief      Get SPIM serial clock.
  * @return     SPI serial clock.
  * @details    This function calculates the serial clock of SPI in Hz.
  */
uint32_t SPIM_GetSClkFreq(void)
{
    uint32_t clkDiv = SPIM_GET_CLOCK_DIVIDER();

    return clkDiv ? SystemCoreClock / (clkDiv * 2U) : SystemCoreClock;
}

/**
  * @brief      Initialize SPIM flash.
  * @param      clrWP       Clear Write Protect or not.
  * @return     0    Success.
  * @return     -1   Unrecognized manufacture ID or failed on reading manufacture ID.
  * @return     -1   Also SPIMEN still set (g_SPIM_i32ErrCode = SPIM_ERR_BUSY), nothing sent (eSPL patch 0078, ERR_CL_M46X_307).
  */
int SPIM_InitFlash(int clrWP)
{
    uint8_t   idBuf[3];
    uint8_t   cmdBuf[1];
    uint32_t  i;
    int32_t   ret = -1;

    g_SPIM_i32ErrCode = SPIM_OK;                 /* eSPL patch 0057 */
    if (spim_prepare() != SPIM_OK)               /* eSPL patch 0078 (ERR_CL_M46X_307): DMM exit wait, busy check */
    {
        return -1;                               /* eSPL patch 0078: g_SPIM_i32ErrCode = SPIM_ERR_BUSY */
    }
    SPIM_SET_SS_ACTLVL(0);

    /*
     * Because not sure in SPI or QPI mode, do QPI reset and then SPI reset.
     */
    /* QPI Reset Enable */
    cmdBuf[0] = OPCODE_RSTEN;
    SPIM_SET_SS_EN(1);                          /* CS activated.    */
    SPIM_ENABLE_QUAD_OUTPUT_MODE();             /* 1-bit, Output.   */
    spim_write(cmdBuf, sizeof (cmdBuf));
    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */

    /* QPI Reset */
    cmdBuf[0] = OPCODE_RST;
    SPIM_SET_SS_EN(1);                          /* CS activated.    */
    SPIM_ENABLE_QUAD_OUTPUT_MODE();             /* 1-bit, Output.   */
    spim_write(cmdBuf, sizeof (cmdBuf));
    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */

    /* SPI ResetEnable */
    cmdBuf[0] = OPCODE_RSTEN;
    SPIM_SET_SS_EN(1);                          /* CS activated.    */
    SPIM_ENABLE_SING_OUTPUT_MODE();             /* 1-bit, Output.   */
    spim_write(cmdBuf, sizeof (cmdBuf));
    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */

    /* SPI Reset */
    cmdBuf[0] = OPCODE_RST;
    SPIM_SET_SS_EN(1);                          /* CS activated.    */
    SPIM_ENABLE_SING_OUTPUT_MODE();             /* 1-bit, Output.   */
    spim_write(cmdBuf, sizeof (cmdBuf));
    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */

    if (clrWP)
    {
        uint8_t dataBuf[] = {0x00U};

        spim_set_write_enable(1, 1UL);           /* Clear Block Protect. */
        SPIM_WriteStatusRegister(dataBuf, sizeof (dataBuf), 1U);
        spim_wait_write_done(1UL);
    }

    SPIM_ReadJedecId(idBuf, sizeof (idBuf), 1UL);

    /* printf("ID: 0x%x, 0x%x, px%x\n", idBuf[0], idBuf[1], idBuf[2]); */

    for (i = 0UL; i < sizeof(g_Supported_List)/sizeof(g_Supported_List[0]); i++)
    {
        if (idBuf[0] == g_Supported_List[i])
        {
            ret = 0;
        }
    }
    if (g_SPIM_i32ErrCode != SPIM_OK)            /* eSPL patch 0057 (ERR_CL_M46X_172): a transfer timed out */
    {
        ret = -1;                                /* eSPL patch 0057 */
    }
    if (ret != 0)
    {
        SPIM_DBGMSG("Flash initialize failed!! 0x%x\n", idBuf[0]);
    }
    return ret;
}

/**
  * @brief      Issue JEDEC ID command.
  * @param      idBuf       ID buffer.
  * @param      u32NRx      Size of ID buffer.
  * @param      u32NBit     N-bit transmit/receive.
  * @return     None.
  */
void SPIM_ReadJedecId(uint8_t idBuf[], uint32_t u32NRx, uint32_t u32NBit)
{
    uint8_t cmdBuf[] = { OPCODE_RDID };          /* 1-byte JEDEC ID command.  */

    SPIM_SET_SS_EN(1);                          /* CS activated.    */
    SwitchNBitOutput(u32NBit);
    spim_write(cmdBuf, sizeof (cmdBuf));
    SwitchNBitInput(u32NBit);
    spim_read(idBuf, u32NRx);
    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */
}

/** @cond HIDDEN_SYMBOLS */

static void spim_enable_spansion_quad_mode(int isEn)
{
    uint8_t cmdBuf[3];
    uint8_t dataBuf[1], status1;

    cmdBuf[0] = 0x5U;                            /* Read Status Register-1 */

    SPIM_SET_SS_EN(1);
    SwitchNBitOutput(1UL);
    spim_write(cmdBuf, 1UL);   /* eSPL patch 0030 (ERR_CL_M46X_148): bytes 1, 2 were not initialised */
    SwitchNBitInput(1UL);
    spim_read(dataBuf, sizeof (dataBuf));
    SPIM_SET_SS_EN(0);
    /* SPIM_DBGMSG("SR1 = 0x%x\n", dataBuf[0]); */

    status1 = dataBuf[0];

    cmdBuf[0] = 0x35U;                           /* Read Configuration Register-1 */

    SPIM_SET_SS_EN(1);
    SwitchNBitOutput(1UL);
    spim_write(cmdBuf, 1UL);   /* eSPL patch 0030 (ERR_CL_M46X_148): bytes 1, 2 were not initialised */
    SwitchNBitInput(1UL);
    spim_read(dataBuf, sizeof (dataBuf));
    SPIM_SET_SS_EN(0);
    /* SPIM_DBGMSG("CR1 = 0x%x\n", dataBuf[0]); */

    if (g_SPIM_i32ErrCode != SPIM_OK)            /* eSPL patch 0059 (ERR_CL_M46X_172): SR1 / CR1 not read */
    {
        return;                                  /* eSPL patch 0059: no register write from unread values */
    }
    if (spim_set_write_enable(1, 1UL) != SPIM_OK)   /* eSPL patch 0059 (ERR_CL_M46X_172) */
    {
        return;                                  /* eSPL patch 0059: no WRR after a failed WREN */
    }

    cmdBuf[0] =  0x1U;                           /* Write register   */
    cmdBuf[1] =  status1;

    if (isEn)
    {
        cmdBuf[2] = dataBuf[0] | 0x2U;           /* set QUAD         */
    }
    else
    {
        cmdBuf[2] = dataBuf[0] & ~0x2U;          /* clear QUAD       */
    }

    SPIM_SET_SS_EN(1);
    SwitchNBitOutput(1UL);
    spim_write(cmdBuf, 3UL);
    SPIM_SET_SS_EN(0);

    if (spim_wait_write_done(1UL) != 0)   /* eSPL patch 0030 (ERR_CL_M46X_148): WRR busy before the next command */
    {
        g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT;   /* eSPL patch 0030 */
    }

    spim_set_write_enable(0, 1UL);


    cmdBuf[0] = 0x35U;                           /* Read Configuration Register-1 */

    SPIM_SET_SS_EN(1);
    SwitchNBitOutput(1UL);
    spim_write(cmdBuf, 1UL);   /* eSPL patch 0030 (ERR_CL_M46X_148): bytes 1, 2 were not initialised */
    SwitchNBitInput(1UL);
    spim_read(dataBuf, sizeof (dataBuf));
    SPIM_SET_SS_EN(0);

    /* SPIM_DBGMSG("CR1 = 0x%x\n", dataBuf[0]); */
    N_delay(10000);
}

/** @endcond HIDDEN_SYMBOLS */

/**
  * @brief      Set Quad Enable/disable.
  * @param      isEn        Enable/disable.
  * @param      u32NBit     N-bit transmit/receive.
  * @retval     SPIM_OK          Quad enable bit written, or flash not handled (eSPL patch 0059)
  * @retval     SPIM_ERR_TIMEOUT JEDEC ID / status read, Write Enable, status write or busy wait timed out; the
  *                              steps after the failed one are not sent (eSPL patch 0059, ERR_CL_M46X_172)
  * @note       eSPL patch 0059: was void; g_SPIM_i32ErrCode is cleared at the start and holds the same result.
  */
int32_t SPIM_SetQuadEnable(int isEn, uint32_t u32NBit)   /* eSPL patch 0059: was void */
{
    uint8_t  idBuf[3];
    uint8_t  dataBuf[2];

    g_SPIM_i32ErrCode = SPIM_OK;                 /* eSPL patch 0059 */
    SPIM_ReadJedecId(idBuf, sizeof (idBuf), u32NBit);
    if (g_SPIM_i32ErrCode != SPIM_OK)            /* eSPL patch 0059: no switch on an unread ID */
    {
        return g_SPIM_i32ErrCode;                /* eSPL patch 0059 */
    }

    SPIM_DBGMSG("SPIM_SetQuadEnable - Flash ID is 0x%x\n", idBuf[0]);

    switch (idBuf[0])
    {
    case MFGID_WINBOND:                      /* Winbond SPI flash  */
        (void)SPIM_ReadStatusRegister(&dataBuf[0], 1UL, u32NBit);   /* eSPL patch 0059: error in g_SPIM_i32ErrCode */
        SPIM_ReadStatusRegister2(&dataBuf[1], 1UL, u32NBit);
        if (g_SPIM_i32ErrCode != SPIM_OK)        /* eSPL patch 0059: no status write from unread registers */
        {
            break;                               /* eSPL patch 0059 */
        }
        SPIM_DBGMSG("Status Register: 0x%x - 0x%x\n", dataBuf[0], dataBuf[1]);
        if (isEn)
        {
            dataBuf[1] |= SR2_QE;
        }
        else
        {
            dataBuf[1] &= ~SR2_QE;
        }

        if (spim_set_write_enable(1, u32NBit) != SPIM_OK)   /* Write Enable. eSPL patch 0059 (ERR_CL_M46X_172) */
        {
            break;                               /* eSPL patch 0059: no status write after a failed WREN */
        }
        SPIM_WriteStatusRegister2(dataBuf, sizeof (dataBuf), u32NBit);
        if ((g_SPIM_i32ErrCode == SPIM_OK) && (spim_wait_write_done(u32NBit) != 0))   /* eSPL patch 0059 */
        {
            g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT;   /* eSPL patch 0059 */
        }

        SPIM_ReadStatusRegister(&dataBuf[0], 1UL, u32NBit);
        SPIM_ReadStatusRegister2(&dataBuf[1], 1UL, u32NBit);
        SPIM_DBGMSG("Status Register: 0x%x - 0x%x\n", dataBuf[0], dataBuf[1]);
        break;

    case MFGID_MXIC:                         /* MXIC SPI flash.  */
    case MFGID_EON:
    case MFGID_ISSI:                         /* ISSI SPI flash.  */
        if (spim_set_write_enable(1, u32NBit) != SPIM_OK)   /* Write Enable. eSPL patch 0059 (ERR_CL_M46X_172) */
        {
            break;                               /* eSPL patch 0059: no status write after a failed WREN */
        }
        dataBuf[0] = isEn ? SR_QE : 0U;
        SPIM_WriteStatusRegister(dataBuf, sizeof (dataBuf), u32NBit);
        if ((g_SPIM_i32ErrCode == SPIM_OK) && (spim_wait_write_done(u32NBit) != 0))   /* eSPL patch 0059 */
        {
            g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT;   /* eSPL patch 0059 */
        }
        break;

    case MFGID_SPANSION:
        spim_enable_spansion_quad_mode(isEn);    /* eSPL patch 0059: errors in g_SPIM_i32ErrCode */
        break;

    default:
        break;
    }
    return g_SPIM_i32ErrCode;                    /* eSPL patch 0059 */
}

/**
  * @brief      Enter/exit QPI mode.
  * @param      isEn        Enable/disable.
  * @return     None.
  */
static void spim_eon_set_qpi_mode(int isEn)
{
    uint8_t cmdBuf[1];                           /* 1-byte command.  */

    uint8_t status[1];
    SPIM_ReadStatusRegister(status, sizeof (status), 1UL);
    SPIM_DBGMSG("Status: 0x%x\n", status[0]);

    if (isEn)                                    /* Assume in SPI mode. */
    {
        cmdBuf[0] = OPCODE_ENQPI;

        SPIM_SET_SS_EN(1);                      /* CS activated.    */
        SwitchNBitOutput(1UL);
        spim_write(cmdBuf, sizeof (cmdBuf));
        SPIM_SET_SS_EN(0);                      /* CS deactivated.  */
    }
    else                                         /* Assume in QPI mode. */
    {
        cmdBuf[0] = OPCODE_EXQPI;

        SPIM_SET_SS_EN(1);                      /* CS activated.    */
        SwitchNBitOutput(4UL);
        spim_write(cmdBuf, sizeof (cmdBuf));
        SPIM_SET_SS_EN(0);                      /* CS deactivated.  */
    }

    SPIM_ReadStatusRegister(status, sizeof (status), 1UL);
    SPIM_DBGMSG("Status: 0x%x\n", status[0]);
}


static void SPIM_SPANSION_4Bytes_Enable(int isEn, uint32_t u32NBit)
{
    uint8_t cmdBuf[2];
    uint8_t dataBuf[1];

    cmdBuf[0] = OPCODE_BRRD;
    SPIM_SET_SS_EN(1);                          /* CS activated.    */
    SwitchNBitOutput(u32NBit);
    spim_write(cmdBuf, 1UL);
    SwitchNBitInput(1UL);
    spim_read(dataBuf, 1UL);
    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */

    SPIM_DBGMSG("Bank Address register= 0x%x\n", dataBuf[0]);

    cmdBuf[0] =  OPCODE_BRWR;

    if (isEn)
    {
        cmdBuf[1] = dataBuf[0] | 0x80U;          /* set EXTADD       */
    }
    else
    {
        cmdBuf[1] = dataBuf[0] & ~0x80U;         /* clear EXTADD     */
    }

    SPIM_SET_SS_EN(1);                          /* CS activated.    */
    SwitchNBitOutput(1UL);
    spim_write(cmdBuf, 2UL);
    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */
}

/** @cond HIDDEN_SYMBOLS */

/**
  * @brief      Query 4-byte address mode enabled or not.
  * @param      u32NBit     N-bit transmit/receive.
  * @return     0: 4-byte address mode disabled. 1: 4-byte address mode enabled.
  */
int SPIM_Is4ByteModeEnable(uint32_t u32NBit)
{
    int  isEn = 0;
    int  isSupt = 0;
    uint8_t  idBuf[3] = {0U, 0U, 0U};            /* eSPL patch 0078 */
    uint8_t  dataBuf[1] = {0U};                  /* eSPL patch 0078 */

    /* eSPL patch 0078 (ERR_CL_M46X_306): the vendor decided on idBuf / dataBuf whatever the transfer
       result; a timed-out read now gives 0 (not enabled) with g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT. */
    g_SPIM_i32ErrCode = SPIM_OK;                 /* eSPL patch 0078 */
    SPIM_ReadJedecId(idBuf, sizeof (idBuf), u32NBit);
    if (g_SPIM_i32ErrCode != SPIM_OK)            /* eSPL patch 0078 */
    {
        return 0;                                /* eSPL patch 0078 */
    }

    /* Based on Flash size, check if 4-byte address mode is supported.  */
    switch (idBuf[0])
    {
    case MFGID_WINBOND:
    case MFGID_MXIC:
    case MFGID_EON:
        isSupt = (idBuf[2] < 0x19U) ? 0L : 1L;   /* 0x19 = 256 Mbit: first size above 16 MB (eSPL patch 0078 note) */
        break;

    case MFGID_ISSI:
        isSupt = (idBuf[2] < 0x49U) ? 0L : 1L;
        break;

    default:
        break;
    }

    if (isSupt != 0)
    {
        if (idBuf[0] == MFGID_WINBOND)
        {
            /* Winbond SPI flash. */
            SPIM_ReadStatusRegister3(dataBuf, sizeof (dataBuf), u32NBit);
            isEn = !! (dataBuf[0] & SR3_ADR);
        }
        else if ((idBuf[0] == MFGID_MXIC) || (idBuf[0] ==MFGID_EON))
        {
            /* MXIC/EON SPI flash. */
            SPIM_ReadSecurityRegister(dataBuf, sizeof (dataBuf), u32NBit);
            isEn = !! (dataBuf[0] & SCUR_4BYTE);
        }
        if (g_SPIM_i32ErrCode != SPIM_OK)        /* eSPL patch 0078: status register not read */
        {
            isEn = 0;                            /* eSPL patch 0078 */
        }
    }

    return isEn;
}

/** @endcond HIDDEN_SYMBOLS  */


/**
  * @brief      Enter/Exit 4-byte address mode.
  * @param      isEn        Enable/disable.
  * @param      u32NBit     N-bit transmit/receive.
  * @return     0           success
  *             -1          failed
  */
int SPIM_Enable_4Bytes_Mode(int isEn, uint32_t u32NBit)
{
    int  isSupt = 0L, ret = -1;
    uint8_t idBuf[3] = {0U, 0U, 0U};             /* eSPL patch 0078 */
    uint8_t cmdBuf[1];                           /* 1-byte Enter/Exit 4-Byte Mode command. */
    int32_t i32TimeOutCount = 0;

    g_SPIM_i32ErrCode = SPIM_OK;                 /* eSPL patch 0078 (ERR_CL_M46X_306) */
    SPIM_ReadJedecId(idBuf, sizeof (idBuf), u32NBit);
    if (g_SPIM_i32ErrCode != SPIM_OK)            /* eSPL patch 0078: ID not read, nothing sent */
    {
        return -1;                               /* eSPL patch 0078 */
    }

    /* Based on Flash size, check if 4-byte address mode is supported. */
    switch (idBuf[0])
    {
    case MFGID_WINBOND:
        /* eSPL patch 0078 (ERR_CL_M46X_306): vendor 0x16 (32 Mbit); SPIM_Is4ByteModeEnable, which the
           wait below polls, needs 0x19, so W25Q32 / 64 / 128 waited the whole time-out and returned -1.
           One limit for both: 0x19 (256 Mbit, first Winbond size above 16 MB). */
        isSupt = (idBuf[2] < 0x19U) ? 0L : 1L;   /* eSPL patch 0078 */
        break;
    case MFGID_MXIC:
    case MFGID_EON:
        isSupt = (idBuf[2] < 0x19U) ? 0L : 1L;
        break;

    case MFGID_ISSI:
        isSupt = (idBuf[2] < 0x49U) ? 0L : 1L;
        break;

    case MFGID_SPANSION:
        SPIM_SPANSION_4Bytes_Enable(isEn, u32NBit);
        isSupt = 1L;
        ret = 0L;
        break;

    default:
        break;
    }

    if ((isSupt) && (idBuf[0] != MFGID_SPANSION))
    {
        cmdBuf[0] = isEn ? OPCODE_EN4B : OPCODE_EX4B;

        SPIM_SET_SS_EN(1);                      /* CS activated.    */
        SwitchNBitOutput(u32NBit);
        if (spim_write(cmdBuf, sizeof (cmdBuf)) != SPIM_OK)   /* eSPL patch 0078 (ERR_CL_M46X_306) */
        {
            SPIM_SET_SS_EN(0);                  /* eSPL patch 0078 */
            return -1;                          /* eSPL patch 0078: command not sent */
        }
        SPIM_SET_SS_EN(0);                      /* CS deactivated.  */

        /*
         * FIXME: Per test, 4BYTE Indicator bit doesn't set after EN4B, which
         * doesn't match spec(MX25L25635E), so skip the check below.
         */
        ret = 0;
        if (idBuf[0] != MFGID_MXIC)
        {
            /*
             *  About over 100 instrucsions executed, just want to give
             *  a time-out about 1 seconds to avoid infinite loop
             */
            i32TimeOutCount = (SystemCoreClock)/100;

            if (isEn)
            {
                while ((i32TimeOutCount-- > 0) && !SPIM_Is4ByteModeEnable(u32NBit)) { }
            }
            else
            {
                while ((i32TimeOutCount-- > 0) && SPIM_Is4ByteModeEnable(u32NBit)) { }
            }
            if (i32TimeOutCount <= 0)
                ret = -1;
        }
    }
    return ret;
}


void SPIM_WinbondUnlock(uint32_t u32NBit)
{
    uint8_t   idBuf[3] = {0U, 0U, 0U};           /* eSPL patch 0078 */
    uint8_t   dataBuf[2] = {0U, 0U};             /* eSPL patch 0078: SR1, SR2 (SPIM_WriteStatusRegister2 sends these two) */

    g_SPIM_i32ErrCode = SPIM_OK;                 /* eSPL patch 0078 (ERR_CL_M46X_306) */
    SPIM_ReadJedecId(idBuf, sizeof (idBuf), u32NBit);
    if (g_SPIM_i32ErrCode != SPIM_OK)            /* eSPL patch 0078: ID not read, nothing written */
    {
        return;                                  /* eSPL patch 0078 */
    }

    if ((idBuf[0] != MFGID_WINBOND) || (idBuf[1] != 0x40) || (idBuf[2] != 0x16))
    {
        SPIM_DBGMSG("SPIM_WinbondUnlock - Not W25Q32, do nothing.\n");
        return;
    }

    SPIM_ReadStatusRegister(&dataBuf[0], 1UL, u32NBit);
    SPIM_ReadStatusRegister2(&dataBuf[1], 1UL, u32NBit);
    SPIM_DBGMSG("Status Register: 0x%x - 0x%x\n", dataBuf[0], dataBuf[1]);
    if (g_SPIM_i32ErrCode != SPIM_OK)            /* eSPL patch 0078: no status write from unread values */
    {
        return;                                  /* eSPL patch 0078 */
    }
    /* eSPL patch 0078 (ERR_CL_M46X_306): bit 6 of status register 2 is CMP (W25Q32 data sheet); CMP = 0 with
       BP = 0 removes the block protection. The vendor comment said "SR1 SEC bit"; the bit cleared was right. */
    dataBuf[1] &= (uint8_t)~0x40U;               /* eSPL patch 0078: SR2 CMP */

    if (spim_set_write_enable(1, u32NBit) != SPIM_OK)   /* eSPL patch 0078: no WRSR after a failed WREN */
    {
        return;                                  /* eSPL patch 0078 */
    }
    SPIM_WriteStatusRegister2(dataBuf, sizeof (dataBuf), u32NBit);
    spim_wait_write_done(u32NBit);

    SPIM_ReadStatusRegister(&dataBuf[0], 1UL, u32NBit);
    SPIM_ReadStatusRegister2(&dataBuf[1], 1UL, u32NBit);
    SPIM_DBGMSG("Status Register (after unlock): 0x%x - 0x%x\n", dataBuf[0], dataBuf[1]);
}

/**
  * @brief      Erase whole chip.
  * @param      u32NBit     N-bit transmit/receive.
  * @param      isSync      Block or not.
  * @retval     SPIM_OK          Command sent (and erase finished when isSync) (eSPL patch 0009)
  * @retval     SPIM_ERR_TIMEOUT Timed out (eSPL patch 0009)
  * @retval     SPIM_ERR_BUSY    SPIMEN still set; nothing sent (eSPL patch 0078, ERR_CL_M46X_307)
  */
int32_t SPIM_ChipErase(uint32_t u32NBit, int isSync)
{
    uint8_t cmdBuf[] = { OPCODE_CHIP_ERASE };    /* 1-byte Chip Erase command. */
    int32_t i32Ret;                              /* eSPL patch 0009 */

    g_SPIM_i32ErrCode = SPIM_OK;                 /* eSPL patch 0009 */
    if (spim_prepare() != SPIM_OK)               /* eSPL patch 0078 (ERR_CL_M46X_307) */
    {
        return SPIM_ERR_BUSY;                    /* eSPL patch 0078 */
    }
    i32Ret = spim_set_write_enable(1, u32NBit);  /* Write Enable. eSPL patch 0057: result kept */

    if (i32Ret == SPIM_OK)                       /* eSPL patch 0057 (ERR_CL_M46X_172): no erase after a failed WREN */
    {
        SPIM_SET_SS_EN(1);                          /* CS activated.    */
        SwitchNBitOutput(u32NBit);
        i32Ret = spim_write(cmdBuf, sizeof (cmdBuf));   /* eSPL patch 0009: result kept */
        SPIM_SET_SS_EN(0);                          /* CS deactivated.  */
    }

    if ((i32Ret == SPIM_OK) && isSync)           /* eSPL patch 0009 */
    {
        if (spim_wait_write_done(u32NBit) != 0)  /* eSPL patch 0009 */
        {
            g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT;   /* eSPL patch 0009 */
            i32Ret = SPIM_ERR_TIMEOUT;           /* eSPL patch 0009 */
        }
    }
    SPIM_INVALID_CACHE();                        /* eSPL patch 0009 (ERR_CL_M46X_080) */
    return i32Ret;                               /* eSPL patch 0009 */
}


/**
  * @brief      Erase one block.
  * @param      u32Addr         Block to erase which contains the u32Addr.
  * @param      is4ByteAddr     4-byte u32Address or not.
  * @param      u8ErsCmd        Erase command.
  * @param      u32NBit         N-bit transmit/receive.
  * @param      isSync      Block or not.
  * @retval     SPIM_OK          Command sent (and erase finished when isSync) (eSPL patch 0009)
  * @retval     SPIM_ERR_TIMEOUT Timed out (eSPL patch 0009)
  * @retval     SPIM_ERR_BUSY    SPIMEN still set; nothing sent (eSPL patch 0078, ERR_CL_M46X_307)
  */
int32_t SPIM_EraseBlock(uint32_t u32Addr, int is4ByteAddr, uint8_t u8ErsCmd, uint32_t u32NBit, int isSync)
{
    uint8_t  cmdBuf[16];
    uint32_t  buf_idx = 0UL;
    int32_t   i32Ret;                            /* eSPL patch 0009 */

    g_SPIM_i32ErrCode = SPIM_OK;                 /* eSPL patch 0009 */
    if (spim_prepare() != SPIM_OK)               /* eSPL patch 0078 (ERR_CL_M46X_307) */
    {
        return SPIM_ERR_BUSY;                    /* eSPL patch 0078 */
    }

    i32Ret = spim_set_write_enable(1, u32NBit);  /* Write Enable. eSPL patch 0057: result kept */

    cmdBuf[buf_idx++] = u8ErsCmd;

    if (is4ByteAddr)
    {
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 24);
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 16);
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 8);
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr & 0xFFUL);
    }
    else
    {
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 16);
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 8);
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr & 0xFFUL);
    }

    if (i32Ret == SPIM_OK)                  /* eSPL patch 0057 (ERR_CL_M46X_172): no erase after a failed WREN */
    {
        SPIM_SET_SS_EN(1);                      /* CS activated.    */
        SwitchNBitOutput(u32NBit);
        i32Ret = spim_write(cmdBuf, buf_idx);   /* eSPL patch 0009: result kept */
        SPIM_SET_SS_EN(0);                      /* CS deactivated.  */
    }

    if ((i32Ret == SPIM_OK) && isSync)           /* eSPL patch 0009 */
    {
        if (spim_wait_write_done(u32NBit) != 0)  /* eSPL patch 0009 */
        {
            g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT;   /* eSPL patch 0009 */
            i32Ret = SPIM_ERR_TIMEOUT;           /* eSPL patch 0009 */
        }
    }
    SPIM_INVALID_CACHE();                        /* eSPL patch 0009 (ERR_CL_M46X_080) */
    return i32Ret;                               /* eSPL patch 0009 */
}


/** @cond HIDDEN_SYMBOLS */

/**
  * @brief      Write data in the same page by I/O mode.
  * @param      u32Addr     Start u32Address to write.
  * @param      is4ByteAddr 4-byte u32Address or not.
  * @param      u32NTx      Number of bytes to write.
  * @param      pu8TxBuf    Transmit buffer.
  * @param      wrCmd       Write command.
  * @param      u32NBitCmd  N-bit transmit command.
  * @param      u32NBitAddr N-bit transmit u32Address.
  * @param      u32NBitDat  N-bit transmit/receive data.
  * @param      isSync      Block or not.
  * @retval     SPIM_OK          Written (eSPL patch 0009)
  * @retval     SPIM_ERR_TIMEOUT Controller or busy wait timed out (eSPL patch 0009)
  */
static int32_t SPIM_WriteInPageDataByIo(uint32_t u32Addr, int is4ByteAddr, uint32_t u32NTx, uint8_t pu8TxBuf[], uint8_t wrCmd,
                                        uint32_t u32NBitCmd, uint32_t u32NBitAddr, uint32_t u32NBitDat, int isSync)
{
    uint8_t   cmdBuf[16];
    uint32_t  buf_idx;
    int32_t   i32Ret;                            /* eSPL patch 0009 */

    if (spim_set_write_enable(1, u32NBitCmd) != SPIM_OK)   /* Write Enable. eSPL patch 0057 (ERR_CL_M46X_172) */
    {
        return SPIM_ERR_TIMEOUT;                 /* eSPL patch 0057: no program after a failed WREN */
    }

    SPIM_SET_SS_EN(1);                          /* CS activated.    */

    SwitchNBitOutput(u32NBitCmd);
    cmdBuf[0] = wrCmd;
    i32Ret = spim_write(cmdBuf, 1UL);            /* Write out command. eSPL patch 0009: result kept */

    buf_idx = 0UL;
    if (is4ByteAddr)
    {
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 24);
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 16);
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 8);
        cmdBuf[buf_idx++] = (uint8_t) u32Addr;
    }
    else
    {
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 16);
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 8);
        cmdBuf[buf_idx++] = (uint8_t) u32Addr;
    }

    if (i32Ret == SPIM_OK)                                   /* eSPL patch 0009 */
    {
        SwitchNBitOutput(u32NBitAddr);
        i32Ret = spim_write(cmdBuf, buf_idx);                /* Write out u32Address. */
    }
    if (i32Ret == SPIM_OK)                                   /* eSPL patch 0009 */
    {
        SwitchNBitOutput(u32NBitDat);
        i32Ret = spim_write(pu8TxBuf, u32NTx);               /* Write out data.  */
    }

    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */

    if ((i32Ret == SPIM_OK) && isSync)                       /* eSPL patch 0009 */
    {
        if (spim_wait_write_done(u32NBitCmd) != 0)           /* eSPL patch 0009 */
        {
            g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT;            /* eSPL patch 0009 */
            i32Ret = SPIM_ERR_TIMEOUT;                       /* eSPL patch 0009 */
        }
    }
    return i32Ret;                                           /* eSPL patch 0009 */
}

/**
  * @brief      Write data in the same page by Page Write mode.
  * @param      u32Addr     Start u32Address to write.
  * @param      is4ByteAddr 4-byte u32Address or not.
  * @param      u32NTx      Number of bytes to write.
  * @param      pu8TxBuf    Transmit buffer.
  * @param      wrCmd       Write command.
  * @param      isSync      Block or not.
  * @retval     SPIM_OK          SPIM operation OK.
  * @retval     SPIM_ERR_TIMEOUT SPIM operation abort due to timeout error.
  * @note       This function sets g_SPIM_i32ErrCode to SPIM_TIMEOUT_ERR if waiting SPIM time-out.
  */
static int32_t SPIM_WriteInPageDataByPageWrite(uint32_t u32Addr, int is4ByteAddr, uint32_t u32NTx,
        uint8_t pu8TxBuf[], uint32_t wrCmd, int isSync)
{
    uint32_t u32TimeOutCount;

    if (spim_prepare() != SPIM_OK)   /* eSPL patch 0030 (ERR_CL_M46X_148): no write on top of a running transfer */
    {
        return SPIM_ERR_BUSY;   /* eSPL patch 0030 */
    }

    if ((wrCmd == CMD_QUAD_PAGE_PROGRAM_WINBOND) ||
            (wrCmd == CMD_QUAD_PAGE_PROGRAM_MXIC))
    {
        if (SPIM_SetQuadEnable(1, 1UL) != SPIM_OK)   /* Set Quad Enable. eSPL patch 0059 (ERR_CL_M46X_172) */
        {
            return g_SPIM_i32ErrCode;            /* eSPL patch 0059: no DMA after a failed quad setup */
        }
    }
    else if (wrCmd == CMD_QUAD_PAGE_PROGRAM_EON)
    {
        if (SPIM_SetQuadEnable(1, 1UL) != SPIM_OK)   /* Set Quad Enable. eSPL patch 0059 (ERR_CL_M46X_172) */
        {
            return g_SPIM_i32ErrCode;            /* eSPL patch 0059: no DMA after a failed quad setup */
        }
        spim_eon_set_qpi_mode(1);                /* Enter QPI mode.  */
        if (g_SPIM_i32ErrCode != SPIM_OK)        /* eSPL patch 0059: ENQPI timed out */
        {
            return g_SPIM_i32ErrCode;            /* eSPL patch 0059 */
        }
    }
    else
    {
        /* single-bit page program: no quad setup (eSPL patch 0059) */
    }

    SPIM_SET_OPMODE(SPIM_CTL0_OPMODE_PAGEWRITE);/* Switch to Page Write mode.   */
    SPIM_SET_SPIM_MODE(wrCmd);                  /* SPIM mode.       */
    SPIM_SET_4BYTE_ADDR_EN(is4ByteAddr);        /* Enable/disable 4-Byte Address.  */

    SPIM->SRAMADDR = (uint32_t) pu8TxBuf;        /* SRAM u32Address. */
    SPIM->DMACNT = u32NTx;                       /* Transfer length. */
    SPIM->FADDR = u32Addr;                       /* Flash u32Address.*/
    SPIM_SET_GO();                               /* Go.              */

    if (isSync)
    {
        u32TimeOutCount = SPIM_TIMEOUT;
        SPIM_WAIT_FREE()
        {
            if(--u32TimeOutCount == 0) { g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT; return SPIM_ERR_TIMEOUT; }   /* eSPL patch 0009 */
        }
    }

    if (wrCmd == CMD_QUAD_PAGE_PROGRAM_EON)
    {
        spim_eon_set_qpi_mode(0);                /* Exit QPI mode.   */
    }

    return SPIM_OK;
}

/** @endcond HIDDEN_SYMBOLS */

/**
  * @brief      Write data to SPI Flash by sending commands manually (I/O mode).
  * @param      u32Addr: Start u32Address to write.
  * @param      is4ByteAddr: 4-byte u32Address or not.
  * @param      u32NTx: Number of bytes to write.
  * @param      pu8TxBuf: Transmit buffer.
  * @param      wrCmd: Write command.
  * @param      u32NBitCmd: N-bit transmit command.
  * @param      u32NBitAddr: N-bit transmit u32Address.
  * @param      u32NBitDat: N-bit transmit/receive data.
  * @retval     SPIM_OK          All bytes written (eSPL patch 0009)
  * @retval     SPIM_ERR_TIMEOUT A page timed out; later pages are not written (eSPL patch 0009)
  * @note       eSPL patch 0009 (ERR_CL_M46X_079, 080): the vendor function returned void and lost
  *             time-outs; the SPIM cache is invalidated after the write (also after a failure),
  *             as the CDINVAL note in spim_reg.h requires.
  * @retval     SPIM_ERR_BUSY    SPIMEN still set; nothing written (eSPL patch 0078, ERR_CL_M46X_307)
  */
int32_t SPIM_IO_Write(uint32_t u32Addr, int is4ByteAddr, uint32_t u32NTx, uint8_t pu8TxBuf[], uint8_t wrCmd,
                      uint32_t u32NBitCmd, uint32_t u32NBitAddr, uint32_t u32NBitDat)
{
    uint32_t  pageOffset, toWr;
    uint32_t  buf_idx = 0UL;
    int32_t   i32Ret = SPIM_OK;                  /* eSPL patch 0009 */

    g_SPIM_i32ErrCode = SPIM_OK;                 /* eSPL patch 0009 */
    if (spim_prepare() != SPIM_OK)               /* eSPL patch 0078 (ERR_CL_M46X_307) */
    {
        return SPIM_ERR_BUSY;                    /* eSPL patch 0078 */
    }
    pageOffset = u32Addr % 256UL;
    toWr = 256UL - pageOffset;                   /* eSPL patch 0009: one loop for first and later pages */

    while ((u32NTx != 0UL) && (i32Ret == SPIM_OK))
    {
        if (toWr > u32NTx)
        {
            toWr = u32NTx;
        }
        i32Ret = SPIM_WriteInPageDataByIo(u32Addr, is4ByteAddr, toWr, &pu8TxBuf[buf_idx],
                                          wrCmd, u32NBitCmd, u32NBitAddr, u32NBitDat, 1);
        u32Addr += toWr;                         /* Advance indicator.  */
        u32NTx -= toWr;
        buf_idx += toWr;
        toWr = 256UL;
    }

    SPIM_INVALID_CACHE();                        /* eSPL patch 0009 (ERR_CL_M46X_080) */
    return i32Ret;
}

/**
  * @brief      Read data from SPI Flash by sending commands manually (I/O mode).
  * @param      u32Addr     Start u32Address to read.
  * @param      is4ByteAddr 4-byte u32Address or not.
  * @param      u32NRx      Number of bytes to read.
  * @param      pu8RxBuf    Receive buffer.
  * @param      rdCmd       Read command.
  * @param      u32NBitCmd  N-bit transmit command.
  * @param      u32NBitAddr N-bit transmit u32Address.
  * @param      u32NBitDat  N-bit transmit/receive data.
  * @param      u32NDummy   Number of dummy bytes following address.
  * @retval     SPIM_OK          Read complete (eSPL patch 0009)
  * @retval     SPIM_ERR_TIMEOUT Timed out; the receive buffer content is not valid (eSPL patch 0009)
  * @retval     SPIM_ERR_BUSY    SPIMEN still set; nothing done (eSPL patch 0078, ERR_CL_M46X_307)
  */
int32_t SPIM_IO_Read(uint32_t u32Addr, int is4ByteAddr, uint32_t u32NRx, uint8_t pu8RxBuf[], uint8_t rdCmd,
                     uint32_t u32NBitCmd, uint32_t u32NBitAddr, uint32_t u32NBitDat, int u32NDummy)
{
    uint8_t   cmdBuf[16];
    uint32_t  buf_idx;
    int32_t   i32Ret;                       /* eSPL patch 0009 */

    g_SPIM_i32ErrCode = SPIM_OK;            /* eSPL patch 0009 */
    if (spim_prepare() != SPIM_OK)          /* eSPL patch 0078 (ERR_CL_M46X_307) */
    {
        return SPIM_ERR_BUSY;               /* eSPL patch 0078 */
    }
    SPIM_SET_SS_EN(1);                      /* CS activated.    */

    cmdBuf[0] = rdCmd;
    SwitchNBitOutput(u32NBitCmd);
    i32Ret = spim_write(cmdBuf, 1UL);       /* Write out command. eSPL patch 0009: result kept */

    buf_idx = 0UL;
    if (is4ByteAddr)
    {
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 24);
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 16);
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 8);
        cmdBuf[buf_idx++] = (uint8_t) u32Addr;
    }
    else
    {
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 16);
        cmdBuf[buf_idx++] = (uint8_t) (u32Addr >> 8);
        cmdBuf[buf_idx++] = (uint8_t) u32Addr;
    }
    if (i32Ret == SPIM_OK)                           /* eSPL patch 0009 */
    {
        SwitchNBitOutput(u32NBitAddr);
        i32Ret = spim_write(cmdBuf, buf_idx);        /* Write out u32Address. */
    }

    buf_idx = 0UL;
    while ((u32NDummy-- > 0) && (buf_idx < sizeof(cmdBuf)))   /* eSPL patch 0009: bounded by cmdBuf */
    {
        cmdBuf[buf_idx++] = 0x00U;
    }

    if (i32Ret == SPIM_OK)                           /* eSPL patch 0009 */
    {
        /* Same bit mode as above. */
        i32Ret = spim_write(cmdBuf, buf_idx);        /* Write out dummy bytes. */
    }
    if (i32Ret == SPIM_OK)                           /* eSPL patch 0009 */
    {
        SwitchNBitInput(u32NBitDat);
        i32Ret = spim_read(pu8RxBuf, u32NRx);        /* Read back data.  */
    }

    SPIM_SET_SS_EN(0);                          /* CS deactivated.  */
    return i32Ret;                                   /* eSPL patch 0009 */
}

/**
  * @brief      Write data to SPI Flash by Page Write mode.
  * @param      u32Addr     Start address to write.
  * @param      is4ByteAddr 4-byte address or not.
  * @param      u32NTx      Number of bytes to write.
  * @param      pu8TxBuf    Transmit buffer.
  * @param      wrCmd       Write command.
  * @retval     SPIM_OK          All bytes written (eSPL patch 0009)
  * @retval     SPIM_ERR_TIMEOUT A page timed out; later pages are not written (eSPL patch 0009)
  * @retval     SPIM_ERR_ARG     Buffer NULL or not word-aligned, length 0, not a multiple of 4 or above 0xFFFFFC,
  *                              address not word-aligned; nothing written (eSPL patch 0057, ERR_CL_M46X_173).
  * @retval     SPIM_ERR_BUSY    SPIMEN still set (transfer running); nothing written (eSPL patch 0030).
  * @note       eSPL patch 0009 (ERR_CL_M46X_079, 080): result returned, SPIM cache invalidated.
  */
int32_t SPIM_DMA_Write(uint32_t u32Addr, int is4ByteAddr, uint32_t u32NTx, uint8_t pu8TxBuf[], uint32_t wrCmd)
{
    uint32_t   pageOffset, toWr;
    uint32_t   buf_idx = 0UL;
    int32_t    i32Ret = SPIM_OK;                 /* eSPL patch 0009 */

    g_SPIM_i32ErrCode = SPIM_OK;                 /* eSPL patch 0009 */
    if (spim_dma_check(u32Addr, u32NTx, pu8TxBuf) != SPIM_OK)   /* eSPL patch 0057 (ERR_CL_M46X_173) */
    {
        return SPIM_ERR_ARG;                     /* eSPL patch 0057: nothing written */
    }
    pageOffset = u32Addr % 256UL;
    toWr = 256UL - pageOffset;                   /* eSPL patch 0009: one loop for first and later pages */

    while ((u32NTx != 0UL) && (i32Ret == SPIM_OK))
    {
        if (toWr > u32NTx)
        {
            toWr = u32NTx;
        }
        i32Ret = SPIM_WriteInPageDataByPageWrite(u32Addr, is4ByteAddr, toWr, &pu8TxBuf[buf_idx], wrCmd, 1);
        u32Addr += toWr;                         /* Advance indicator. */
        u32NTx -= toWr;
        buf_idx += toWr;
        toWr = 256UL;
    }

    SPIM_INVALID_CACHE();                        /* eSPL patch 0009 (ERR_CL_M46X_080) */
    return i32Ret;
}

/**
  * @brief      Read data from SPI Flash by Page Read mode.
  * @param      u32Addr     Start address to read.
  * @param      is4ByteAddr 4-byte u32Address or not.
  * @param      u32NRx      Number of bytes to read.
  * @param      pu8RxBuf    Receive buffer.
  * @param      u32RdCmd    Read command.
  * @param      isSync      Block or not.
  * @retval     SPIM_OK          SPIM operation OK.
  * @retval     SPIM_ERR_TIMEOUT SPIM operation abort due to timeout error.
  * @retval     SPIM_ERR_ARG     Buffer NULL or not word-aligned, length 0, not a multiple of 4 or above
  *                              0xFFFFFC, address not word-aligned; nothing written (eSPL patch 0030).
  * @retval     SPIM_ERR_BUSY    SPIMEN still set (transfer running); nothing written (eSPL patch 0030).
  * @note       This function sets g_SPIM_i32ErrCode to SPIM_TIMEOUT_ERR if waiting SPIM time-out.
  * @note       eSPL patch 0030 (ERR_CL_M46X_083, Contract): with isSync = 0 the function returns while the DMA
  *             runs; the buffer must stay valid (no stack buffer of the caller) until SPIM_IS_BUSY() reads 0,
  *             and the caller applies its own time-out. The buffer must be in memory the SPIM DMA reaches
  *             (SRAM); the address range of the device is not checked.
  */
int32_t SPIM_DMA_Read(uint32_t u32Addr, int is4ByteAddr, uint32_t u32NRx, uint8_t pu8RxBuf[],
                   uint32_t u32RdCmd, int isSync)
{
    uint32_t u32TimeOutCount;

    g_SPIM_i32ErrCode = SPIM_OK;   /* eSPL patch 0030 */
    if (spim_dma_check(u32Addr, u32NRx, pu8RxBuf) != SPIM_OK)   /* eSPL patch 0030 (ERR_CL_M46X_083) */
    {
        return SPIM_ERR_ARG;   /* eSPL patch 0030 */
    }
    if (spim_prepare() != SPIM_OK)   /* eSPL patch 0030 (ERR_CL_M46X_083, 084): idle, DMM wait */
    {
        return SPIM_ERR_BUSY;   /* eSPL patch 0030 */
    }

    SPIM_SET_OPMODE(SPIM_CTL0_OPMODE_PAGEREAD); /* Switch to Page Read mode. */
    SPIM_SET_SPIM_MODE(u32RdCmd);               /* SPIM mode.       */
    SPIM_SET_4BYTE_ADDR_EN(is4ByteAddr);        /* Enable/disable 4-Byte Address. */

    SPIM->SRAMADDR = (uint32_t) pu8RxBuf;        /* SRAM u32Address. */
    SPIM->DMACNT = u32NRx;                       /* Transfer length. */
    SPIM->FADDR = u32Addr;                       /* Flash u32Address.*/
    SPIM_SET_GO();                              /* Go.              */

    if (isSync)
    {
        u32TimeOutCount = SPIM_TIMEOUT;
        SPIM_WAIT_FREE()                       /* Wait for DMA done.  */
        {
            if(--u32TimeOutCount == 0) { g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT; return SPIM_ERR_TIMEOUT; }   /* eSPL patch 0009 */
        }
    }

    return SPIM_OK;
}

/**
  * @brief      Enter Direct Map mode.
  * @param      is4ByteAddr     4-byte u32Address or not.
  * @param      u32RdCmd        Read command.
  * @param      u32IdleIntvl    Idle interval.
  * @retval     SPIM_OK          Mode set (eSPL patch 0030).
  * @retval     SPIM_ERR_BUSY    SPIMEN still set; nothing written (eSPL patch 0030).
  * @note       eSPL patch 0030 (ERR_CL_M46X_084): returns int32_t (was void); when the controller is in DMM
  *             mode the function first waits 250 SPIM bus cycles (TRM 6.29).
  */
int32_t SPIM_EnterDirectMapMode(int is4ByteAddr, uint32_t u32RdCmd, uint32_t u32IdleIntvl)   /* eSPL patch 0030 */
{
    g_SPIM_i32ErrCode = SPIM_OK;                /* eSPL patch 0030 */
    if (spim_prepare() != SPIM_OK)              /* eSPL patch 0030 */
    {
        return SPIM_ERR_BUSY;                   /* eSPL patch 0030 */
    }
    SPIM_SET_4BYTE_ADDR_EN(is4ByteAddr);        /* Enable/disable 4-byte u32Address. */
    SPIM_SET_SPIM_MODE(u32RdCmd);               /* SPIM mode.       */
    SPIM_SET_IDL_INTVL(u32IdleIntvl);            /* Idle interval.   */
    SPIM_SET_OPMODE(SPIM_CTL0_OPMODE_DIRECTMAP);   /* Switch to Direct Map mode.     */
    return SPIM_OK;                             /* eSPL patch 0030 */
}

/**
  * @brief      Exit Direct Map mode.
  * @retval     SPIM_OK          Normal I/O mode set (eSPL patch 0030).
  * @retval     SPIM_ERR_BUSY    SPIMEN still set; nothing written (eSPL patch 0030).
  * @note       eSPL patch 0030 (ERR_CL_M46X_084): waits 250 SPIM bus cycles after the last DMM access before
  *             OPMODE is changed (TRM 6.29); returns int32_t (was void).
  */
int32_t SPIM_ExitDirectMapMode(void)            /* eSPL patch 0030 */
{
    g_SPIM_i32ErrCode = SPIM_OK;                /* eSPL patch 0030 */
    if (spim_prepare() != SPIM_OK)              /* eSPL patch 0030 */
    {
        return SPIM_ERR_BUSY;                   /* eSPL patch 0030 */
    }
    SPIM_SET_OPMODE(SPIM_CTL0_OPMODE_IO);       /* Switch back to Normal mode.  */
    return SPIM_OK;                             /* eSPL patch 0030 */
}

/**
  * @brief      DMA write without flash protocol, for PSRAM (eSPL patch 0030, ERR_CL_M46X_081, 082).
  * @param      u32Addr     Start address in the device, word-aligned.
  * @param      is4ByteAddr 4-byte address or not.
  * @param      u32NTx      Number of bytes, a multiple of 4, 4..0xFFFFFC.
  * @param      pu8TxBuf    Source buffer in SRAM, word-aligned.
  * @param      wrCmd       Write command in CMDCODE form (e.g. CMD_NORMAL_PAGE_PROGRAM 0x02, CMD_QUAD_PAGE_PROGRAM_MXIC
  *                         0x38 = TYPE_2: command 1-bit, address and data 4-bit).
  * @param      u32PageSize Largest burst in bytes, a power of two 4..0x1000000; no DMA transfer crosses a
  *                         multiple of it. Take the device page / wrap size and the longest burst that keeps the
  *                         chip select low time (PSRAM tCEM) at the SCLK used, from the device datasheet.
  * @retval     SPIM_OK          All bytes sent.
  * @retval     SPIM_ERR_ARG     Argument outside the rules above; nothing written.
  * @retval     SPIM_ERR_FAIL    DMMCTL continuous read (CREN) or burst wrap (BWEN) enabled (TRM: disable both
  *                              before DMA write mode); nothing written.
  * @retval     SPIM_ERR_BUSY    SPIMEN still set; nothing written.
  * @retval     SPIM_ERR_TIMEOUT A burst timed out; later bursts are not sent, SPIMEN may still be set.
  * @details    Unlike SPIM_DMA_Write / SPIM_IO_Write (flash: 256-byte pages, WREN, status register poll, and for
  *             0x32 / 0x38 / 0x40 SPIM_SetQuadEnable with JEDEC ID read and status register writes) this function
  *             only programs DMA write mode (TRM 6.29 steps 2-8) per burst and waits for SPIMEN = 0. The SPIM
  *             cache is invalidated at the end, also after a failure. Synchronous only.
  */
int32_t SPIM_DMA_WriteRaw(uint32_t u32Addr, int is4ByteAddr, uint32_t u32NTx, uint8_t pu8TxBuf[], uint32_t wrCmd,   /* eSPL patch 0030 */
                          uint32_t u32PageSize)   /* eSPL patch 0030 */
{
    uint32_t u32ToWr, u32TimeOutCount, u32Idx = 0UL;   /* eSPL patch 0030 */
    int32_t  i32Ret = SPIM_OK;   /* eSPL patch 0030 */

    g_SPIM_i32ErrCode = SPIM_OK;   /* eSPL patch 0030 */
    if ((spim_dma_check(u32Addr, u32NTx, pu8TxBuf) != SPIM_OK) || (u32PageSize < 4UL) ||   /* eSPL patch 0030 */
            (u32PageSize > (SPIM_DMACNT_DMACNT_Msk + 1UL)) || ((u32PageSize & (u32PageSize - 1UL)) != 0UL))   /* eSPL patch 0030 */
    {
        g_SPIM_i32ErrCode = SPIM_ERR_ARG;   /* eSPL patch 0030 */
        return SPIM_ERR_ARG;   /* eSPL patch 0030 */
    }
    if ((SPIM->DMMCTL & (SPIM_DMMCTL_CREN_Msk | SPIM_DMMCTL_BWEN_Msk)) != 0UL)   /* eSPL patch 0030 */
    {
        g_SPIM_i32ErrCode = SPIM_ERR_FAIL;   /* eSPL patch 0030 */
        return SPIM_ERR_FAIL;   /* eSPL patch 0030 */
    }
    if (spim_prepare() != SPIM_OK)   /* eSPL patch 0030 */
    {
        return SPIM_ERR_BUSY;   /* eSPL patch 0030 */
    }

    while ((u32NTx != 0UL) && (i32Ret == SPIM_OK))   /* eSPL patch 0030 */
    {
        u32ToWr = u32PageSize - (u32Addr & (u32PageSize - 1UL));   /* eSPL patch 0030 */
        if (u32ToWr > u32NTx)   /* eSPL patch 0030 */
        {
            u32ToWr = u32NTx;   /* eSPL patch 0030 */
        }
        SPIM_SET_OPMODE(SPIM_CTL0_OPMODE_PAGEWRITE);   /* eSPL patch 0030 */
        SPIM_SET_SPIM_MODE(wrCmd);   /* eSPL patch 0030 */
        SPIM_SET_4BYTE_ADDR_EN(is4ByteAddr);   /* eSPL patch 0030 */
        SPIM->SRAMADDR = (uint32_t)(uintptr_t)&pu8TxBuf[u32Idx];   /* eSPL patch 0030 */
        SPIM->DMACNT = u32ToWr;   /* eSPL patch 0030 */
        SPIM->FADDR = u32Addr;   /* eSPL patch 0030 */
        SPIM_SET_GO();   /* eSPL patch 0030 */
        u32TimeOutCount = SPIM_TIMEOUT;   /* eSPL patch 0030 */
        SPIM_WAIT_FREE()   /* eSPL patch 0030 */
        {
            if (--u32TimeOutCount == 0UL)   /* eSPL patch 0030 */
            {
                g_SPIM_i32ErrCode = SPIM_ERR_TIMEOUT;   /* eSPL patch 0030 */
                i32Ret = SPIM_ERR_TIMEOUT;   /* eSPL patch 0030 */
                break;   /* eSPL patch 0030 */
            }
        }
        u32Addr += u32ToWr;   /* eSPL patch 0030 */
        u32NTx -= u32ToWr;   /* eSPL patch 0030 */
        u32Idx += u32ToWr;   /* eSPL patch 0030 */
    }

    SPIM_INVALID_CACHE();   /* eSPL patch 0030 */
    return i32Ret;   /* eSPL patch 0030 */
}


/*@}*/ /* end of group SPIM_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group SPIM_Driver */

/*@}*/ /* end of group Standard_Driver */
