/****************************************************************************
 * @file     canfd.c
 * @version  V1.00
 * @brief    CAN FD driver source file
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
 *****************************************************************************/

#include "NuMicro.h"
#include "string.h"

/*******************************************************************************
 * Definitions
 ******************************************************************************/

/* Minimum number of time quanta in a bit. */
#define MIN_TIME_QUANTA    9ul
/* Maximum number of time quanta in a bit. */
#define MAX_TIME_QUANTA    20ul
/* Number of receive FIFOs (1 - 2) */
#define CANFD_NUM_RX_FIFOS  2ul

/*CANFD max nominal bit rate*/
#define MAX_NOMINAL_BAUDRATE (1000000UL)

/* Tx Event FIFO Element ESI(Error State Indicator)  */
#define TX_FIFO_E0_EVENT_ESI_Pos   (31)
#define TX_FIFO_E0_EVENT_ESI_Msk   (0x1ul << TX_FIFO_E0_EVENT_ESI_Pos)

/* Tx Event FIFO Element XTD(Extended Identifier)    */
#define TX_FIFO_E0_EVENT_XTD_Pos   (30)
#define TX_FIFO_E0_EVENT_XTD_Msk   (0x1ul << TX_FIFO_E0_EVENT_XTD_Pos)

/* Tx Event FIFO Element RTR(Remote Transmission Request)    */
#define TX_FIFO_E0_EVENT_RTR_Pos   (29)
#define TX_FIFO_E0_EVENT_RTR_Msk   (0x1ul << TX_FIFO_E0_EVENT_RTR_Pos)

/* Tx Event FIFO Element ID(Identifier)    */
#define TX_FIFO_E0_EVENT_ID_Pos    (0)
#define TX_FIFO_E0_EVENT_ID_Msk    (0x1FFFFFFFul << TX_FIFO_E0_EVENT_ID_Pos)

/* Tx Event FIFO Element MM(Message Marker)    */
#define TX_FIFO_E1_EVENT_MM_Pos    (24)
#define TX_FIFO_E1_EVENT_MM_Msk    (0xFFul << TX_FIFO_E1_EVENT_MM_Pos)

/* Tx Event FIFO Element ET(Event Type)    */
#define TX_FIFO_E1_EVENT_ET_Pos    (22)
#define TX_FIFO_E1_EVENT_ET_Msk    (0x3ul << TX_FIFO_E1_EVENT_ET_Pos)

/* Tx Event FIFO Element FDF(FD Format)    */
#define TX_FIFO_E1_EVENT_FDF_Pos    (21)
#define TX_FIFO_E1_EVENT_FDF_Msk    (0x1ul << TX_FIFO_E1_EVENT_FDF_Pos)

/* Tx Event FIFO Element BRS(Bit Rate Switch)    */
#define TX_FIFO_E1_EVENT_BRS_Pos    (20)
#define TX_FIFO_E1_EVENT_BRS_Msk    (0x1ul << TX_FIFO_E1_EVENT_BRS_Pos)

/* Tx Event FIFO Element DLC(Data Length Code)    */
#define TX_FIFO_E1_EVENT_DLC_Pos    (16)
#define TX_FIFO_E1_EVENT_DLC_Msk    (0xFul << TX_FIFO_E1_EVENT_DLC_Pos)

/* Tx Event FIFO Element TXTS(Tx Timestamp)    */
#define TX_FIFO_E1A_EVENT_TXTS_Pos  (0)
#define TX_FIFO_E1A_EVENT_TXTS_Msk  (0xFFFFul << TX_FIFO_E1A_EVENT_TXTS_Pos)

/* Tx Event FIFO Element MM(Message Marker)    */
#define TX_FIFO_E1B_EVENT_MM_Pos    (8)
#define TX_FIFO_E1B_EVENT_MM_Msk    (0xFFul << TX_FIFO_E1B_EVENT_MM_Pos)

/* Tx Event FIFO Element TSC(Timestamp Captured)    */
#define TX_FIFO_E1B_EVENT_TSC_Pos   (4)
#define TX_FIFO_E1B_EVENT_TSC_Msk   (0x1ul << TX_FIFO_E1B_EVENT_TSC_Pos)

/* Tx Event FIFO Element TXTSP(Tx Timestamp Pointer) */
#define TX_FIFO_E1B_EVENT_TXTSP_Pos (0)
#define TX_FIFO_E1B_EVENT_TXTSP_Msk (0xFul << TX_FIFO_E1B_EVENT_TXTSP_Pos)

/* Rx Buffer and FIFO Element ESI2(Error State Indicator)    */
#define RX_BUFFER_AND_FIFO_R0_ELEM_ESI_Pos  (31)
#define RX_BUFFER_AND_FIFO_R0_ELEM_ESI_Msk  (0x1ul << RX_BUFFER_AND_FIFO_R0_ELEM_ESI_Pos)

/* Rx Buffer and FIFO Element XTD(Extended Identifier)    */
#define RX_BUFFER_AND_FIFO_R0_ELEM_XTD_Pos  (30)
#define RX_BUFFER_AND_FIFO_R0_ELEM_XTD_Msk  (0x1ul << RX_BUFFER_AND_FIFO_R0_ELEM_XTD_Pos)

/* Rx Buffer and FIFO Element RTR(Remote Transmission Request)    */
#define RX_BUFFER_AND_FIFO_R0_ELEM_RTR_Pos  (29)
#define RX_BUFFER_AND_FIFO_R0_ELEM_RTR_Msk  (0x1ul << RX_BUFFER_AND_FIFO_R0_ELEM_RTR_Pos)

/* Rx Buffer and FIFO Element ID(Identifier)    */
#define RX_BUFFER_AND_FIFO_R0_ELEM_ID_Pos  (0)
#define RX_BUFFER_AND_FIFO_R0_ELEM_ID_Msk  (0x1FFFFFFFul << RX_BUFFER_AND_FIFO_R0_ELEM_ID_Pos)

/* Rx Buffer and FIFO Element ANMF(Accepted Non-matching Frame)    */
#define RX_BUFFER_AND_FIFO_R1_ELEM_ANMF_Pos  (31)
#define RX_BUFFER_AND_FIFO_R1_ELEM_ANMF_Msk  (0x1ul << RX_BUFFER_AND_FIFO_R1_ELEM_ANMF_Pos)

/* Rx Buffer and FIFO Element FIDX(Filter Index)    */
#define RX_BUFFER_AND_FIFO_R1_ELEM_FIDX_Pos  (24)
#define RX_BUFFER_AND_FIFO_R1_ELEM_FIDX_Msk  (0x7Ful << RX_BUFFER_AND_FIFO_R1_ELEM_FIDX_Pos)

/* Rx Buffer and FIFO Element FDF(FD Format)    */
#define RX_BUFFER_AND_FIFO_R1_ELEM_FDF_Pos  (21)
#define RX_BUFFER_AND_FIFO_R1_ELEM_FDF_Msk  (0x1ul << RX_BUFFER_AND_FIFO_R1_ELEM_FDF_Pos)

/* Rx Buffer and FIFO Element BRS(Bit Rate Switch)    */
#define RX_BUFFER_AND_FIFO_R1_ELEM_BRS_Pos  (20)
#define RX_BUFFER_AND_FIFO_R1_ELEM_BRS_Msk  (0x1ul << RX_BUFFER_AND_FIFO_R1_ELEM_BRS_Pos)

/* Rx Buffer and FIFO Element DLC(Data Length Code)    */
#define RX_BUFFER_AND_FIFO_R1_ELEM_DLC_Pos  (16)
#define RX_BUFFER_AND_FIFO_R1_ELEM_DLC_Msk  (0xFul << RX_BUFFER_AND_FIFO_R1_ELEM_DLC_Pos)

/* Rx Buffer and FIFO Element RXTS(Rx Timestamp)    */
#define RX_BUFFER_AND_FIFO_R1_ELEM_RXTS_Pos  (0)
#define RX_BUFFER_AND_FIFO_R1_ELEM_RXTS_Msk  (0xFFFFul << RX_BUFFER_AND_FIFO_R1_ELEM_RXTS_Pos)

/* Tx Buffer Element ESI(Error State Indicator)    */
#define TX_BUFFER_T0_ELEM_ESI_Pos  (31)
#define TX_BUFFER_T0_ELEM_ESI_Msk  (0x1ul << TX_BUFFER_T0_ELEM_ESI_Pos)

/* Tx Buffer Element XTD(Extended Identifier)    */
#define TX_BUFFER_T0_ELEM_XTD_Pos  (30)
#define TX_BUFFER_T0_ELEM_XTD_Msk (0x1ul << TX_BUFFER_T0_ELEM_XTD_Pos)

/* Tx Buffer RTR(Remote Transmission Request)    */
#define TX_BUFFER_T0_ELEM_RTR_Pos  (29)
#define TX_BUFFER_T0_ELEM_RTR_Msk  (0x1ul << TX_BUFFER_T0_ELEM_RTR_Pos)

/* Tx Buffer Element ID(Identifier)    */
#define TX_BUFFER_T0_ELEM_ID_Pos  (0)
#define TX_BUFFER_T0_ELEM_ID_Msk  (0x1FFFFFFFul << TX_BUFFER_T0_ELEM_ID_Pos)

/* Tx Buffer Element MM(Message Marker)    */
#define TX_BUFFER_T1_ELEM_MM1_Pos  (24)
#define TX_BUFFER_T1_ELEM_MM1_Msk  (0xFFul << TX_BUFFER_T1_ELEM_MM1_Pos)

/* Tx Buffer Element EFC(Event FIFO Control)    */
#define TX_BUFFER_T1_ELEM_EFC_Pos  (23)
#define TX_BUFFER_T1_ELEM_EFC_Msk  (0x1ul << TX_BUFFER_T1_ELEM_EFC_Pos)

/* Tx Buffer Element TSCE(Time Stamp Capture Enable for TSU)    */
#define TX_BUFFER_T1_ELEM_TSCE_Pos  (22)
#define TX_BUFFER_T1_ELEM_TSCE_Msk  (0x1ul << TX_BUFFER_T1_ELEM_TSCE_Pos)

/* Tx Buffer Element FDF(FD Format)    */
#define TX_BUFFER_T1_ELEM_FDF_Pos  (21)
#define TX_BUFFER_T1_ELEM_FDF_Msk  (0x1ul << TX_BUFFER_T1_ELEM_FDF_Pos)

/* Tx Buffer Element BRS(Bit Rate Switch)    */
#define TX_BUFFER_T1_ELEM_BRS_Pos  (20)
#define TX_BUFFER_T1_ELEM_BRS_Msk  (0x1ul << TX_BUFFER_T1_ELEM_BRS_Pos)

/* Tx Buffer Element DLC(Data Length Code)    */
#define TX_BUFFER_T1_ELEM_DLC_Pos  (16)
#define TX_BUFFER_T1_ELEM_DLC_Msk  (0xFul << TX_BUFFER_T1_ELEM_DLC_Pos)

/* Tx Buffer Element MM(Message Marker)    */
#define TX_BUFFER_T1_ELEM_MM0_Pos  (8)
#define TX_BUFFER_T1_ELEM_MM0_Msk  (0xFFul << TX_BUFFER_T1_ELEM_MM0_Pos)

#define CANFD_RXFS_RFL CANFD_RXF0S_RF0L_Msk

/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup CANFD_Driver CAN_FD Driver
  @{
*/

/** @addtogroup CANFD_EXPORTED_FUNCTIONS CAN_FD Exported Functions
  @{
*/

static void CANFD_InitRxFifo(CANFD_T *canfd, uint32_t u32RxFifoNum, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize, uint32_t u32FifoWM, E_CANFD_DATA_FIELD_SIZE eFifoSize);
static void CANFD_InitRxDBuf(CANFD_T *canfd, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize, E_CANFD_DATA_FIELD_SIZE eRxBufSize);
static void CANFD_InitTxDBuf(CANFD_T *canfd, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize, E_CANFD_DATA_FIELD_SIZE eTxBufSize);
static void CANFD_InitTxEvntFifo(CANFD_T *canfd, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize, uint32_t u32FifoWaterLvl);
static void CANFD_ConfigSIDFC(CANFD_T *canfd, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize);
static void CANFD_ConfigXIDFC(CANFD_T *canfd, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize);

/** @cond HIDDEN_SYMBOLS */
/**
  * @brief      Returns module clock of specified CAN FD interface
  *
  * @param[in]  psCanfd      The pointer of CAN FD module.
  *
  * @return     Module clock of specified CAN FD interface.
  */
static uint32_t CANFD_GetSourceClock(CANFD_T *psCanfd)
{
    uint32_t u32ClkSrc = 0, u32ClkFreq = __HIRC;

    /* Get CAN FD module clock source and divider */
    if (psCanfd == (CANFD_T *)CANFD0)
    {
        u32ClkSrc = CLK_GetModuleClockSource(CANFD0_MODULE);
    }
#ifdef CANFD1
    else if(psCanfd == (CANFD_T *)CANFD1)
    {
        u32ClkSrc = CLK_GetModuleClockSource(CANFD1_MODULE);
    }
#endif
#ifdef CANFD2
    else if(psCanfd == (CANFD_T *)CANFD2)
    {
        u32ClkSrc = CLK_GetModuleClockSource(CANFD2_MODULE);
    }
#endif
#ifdef CANFD3
    else if(psCanfd == (CANFD_T *)CANFD3)
    {
        u32ClkSrc = CLK_GetModuleClockSource(CANFD3_MODULE);
    }
#endif
    else
    {
        u32ClkFreq = 0UL;
    }

    if(u32ClkFreq != 0UL)
    {
        /* Get CAN FD module clock */
        if(u32ClkSrc == 0UL)
        {
            u32ClkFreq = __HXT;
        }
        else if(u32ClkSrc == 1UL)
        {
            u32ClkFreq = CLK_GetPLLClockFreq() / 2;
        }
        else if(u32ClkSrc == 2UL)
        {
            u32ClkFreq = CLK_GetHCLKFreq();
        }
        else
        {
            u32ClkFreq = __HIRC;
        }
    }

    return u32ClkFreq;
}

/* eSPL patch 0031 (ERR_CL_M46X_136): CAN needs the tolerance of a crystal (about 0.5 % at
   500 kbit/s); an RC oscillator (+-2 % over temperature) gives error frames and bus-off.
   Returns 1 when the CAN clock comes from HXT, from the PLL fed by HXT, or from HCLK fed by one
   of those; 0 for HIRC, PLL fed by HIRC and HCLK from an RC (or LXT). Unknown instance: 1,
   CANFD_Open reports CANFD_ERR_PARAM for it. */
static uint32_t CANFD_IsCrystalClock(CANFD_T *psCanfd)                              /* eSPL patch 0031 */
{                                                                                    /* eSPL patch 0031 */
    uint32_t u32ClkSrc;                                                              /* eSPL patch 0031 */
    uint32_t u32PllFromHxt = ((CLK->PLLCTL & CLK_PLLCTL_PLLSRC_Msk) == 0UL) ? 1UL : 0UL; /* eSPL patch 0031 */
    uint32_t u32HclkSel = CLK->CLKSEL0 & CLK_CLKSEL0_HCLKSEL_Msk;                    /* eSPL patch 0031 */
                                                                                     /* eSPL patch 0031 */
    if (psCanfd == (CANFD_T *)CANFD0)                                                /* eSPL patch 0031 */
        u32ClkSrc = CLK_GetModuleClockSource(CANFD0_MODULE);                         /* eSPL patch 0031 */
    else if (psCanfd == (CANFD_T *)CANFD1)                                           /* eSPL patch 0031 */
        u32ClkSrc = CLK_GetModuleClockSource(CANFD1_MODULE);                         /* eSPL patch 0031 */
    else if (psCanfd == (CANFD_T *)CANFD2)                                           /* eSPL patch 0031 */
        u32ClkSrc = CLK_GetModuleClockSource(CANFD2_MODULE);                         /* eSPL patch 0031 */
    else if (psCanfd == (CANFD_T *)CANFD3)                                           /* eSPL patch 0031 */
        u32ClkSrc = CLK_GetModuleClockSource(CANFD3_MODULE);                         /* eSPL patch 0031 */
    else                                                                             /* eSPL patch 0031 */
        return 1UL;                                                                  /* eSPL patch 0031 */
                                                                                     /* eSPL patch 0031 */
    if (u32ClkSrc == 0UL)                                                            /* eSPL patch 0031: HXT */
        return 1UL;                                                                  /* eSPL patch 0031 */
    if (u32ClkSrc == 1UL)                                                            /* eSPL patch 0031: PLL/2 */
        return u32PllFromHxt;                                                        /* eSPL patch 0031 */
    if (u32ClkSrc == 2UL)                                                            /* eSPL patch 0031: HCLK */
    {                                                                                /* eSPL patch 0031 */
        if (u32HclkSel == CLK_CLKSEL0_HCLKSEL_HXT)                                   /* eSPL patch 0031 */
            return 1UL;                                                              /* eSPL patch 0031 */
        if (u32HclkSel == CLK_CLKSEL0_HCLKSEL_PLL)                                   /* eSPL patch 0031 */
            return u32PllFromHxt;                                                    /* eSPL patch 0031 */
        return 0UL;                                                                  /* eSPL patch 0031 */
    }                                                                                /* eSPL patch 0031 */
    return 0UL;                                                                      /* eSPL patch 0031: HIRC */
}                                                                                    /* eSPL patch 0031 */

/* eSPL patch 0031 (ERR_CL_M46X_093): the element counts and start addresses must fit the 1 KB
   message RAM of the instance (CANFD_SRAM_SIZE); the vendor code memset past it. Element size
   in Open: filters 4 / 8 bytes, buffers and FIFOs 72 bytes (64-byte data field), Tx events 8.
   Overlapping user regions are not detected. Returns 1 when the layout fits. */
static uint32_t CANFD_RegionFits(uint32_t u32Start, uint32_t u32Count, uint32_t u32Size)   /* eSPL patch 0031 */
{                                                                                    /* eSPL patch 0031 */
    if (u32Count == 0UL)                                                             /* eSPL patch 0031 */
        return 1UL;                                                                  /* eSPL patch 0031 */
    if (((u32Start & 3UL) != 0UL) || (u32Start >= CANFD_SRAM_SIZE))                  /* eSPL patch 0031 */
        return 0UL;                                                                  /* eSPL patch 0031 */
    return ((u32Count * u32Size) <= (CANFD_SRAM_SIZE - u32Start)) ? 1UL : 0UL;       /* eSPL patch 0031 */
}                                                                                    /* eSPL patch 0031 */

static uint32_t CANFD_CheckRamLayout(const CANFD_FD_T *psCanfdStr)                   /* eSPL patch 0031 */
{                                                                                    /* eSPL patch 0031 */
    const CANFD_ELEM_SIZE_T *psSize = &psCanfdStr->sElemSize;                        /* eSPL patch 0031 */
    const CANFD_RAM_PART_T *psAddr = &psCanfdStr->sMRamStartAddr;                    /* eSPL patch 0031 */
    uint32_t u32Bytes;                                                               /* eSPL patch 0031 */
                                                                                     /* eSPL patch 0031 */
    if ((psSize->u32SIDFC > CANFD_MAX_11_BIT_FTR_ELEMS) || (psSize->u32XIDFC > CANFD_MAX_29_BIT_FTR_ELEMS) || /* eSPL patch 0031 */
        (psSize->u32TxBuf > CANFD_MAX_TX_BUF_ELEMS) || (psSize->u32RxBuf > CANFD_MAX_RX_BUF_ELEMS) ||          /* eSPL patch 0031 */
        (psSize->u32RxFifo0 > CANFD_MAX_RX_FIFO0_ELEMS) || (psSize->u32RxFifo1 > CANFD_MAX_RX_FIFO1_ELEMS) ||  /* eSPL patch 0031 */
        (psSize->u32TxEventFifo > CANFD_MAX_TX_EVNT_FIFO_ELEMS))                    /* eSPL patch 0031 */
        return 0UL;                                                                  /* eSPL patch 0031 */
    u32Bytes = (psSize->u32SIDFC * sizeof(CANFD_STD_FILTER_T)) + (psSize->u32XIDFC * sizeof(CANFD_EXT_FILTER_T)) + /* eSPL patch 0031 */
               ((psSize->u32TxBuf + psSize->u32RxBuf + psSize->u32RxFifo0 + psSize->u32RxFifo1) * sizeof(CANFD_BUF_T)) + /* eSPL patch 0031 */
               (psSize->u32TxEventFifo * 8UL);                                       /* eSPL patch 0031 */
    if (u32Bytes > CANFD_SRAM_SIZE)                                                  /* eSPL patch 0031 */
        return 0UL;                                                                  /* eSPL patch 0031 */
    return CANFD_RegionFits(psAddr->u32SIDFC_FLSSA, psSize->u32SIDFC, sizeof(CANFD_STD_FILTER_T)) & /* eSPL patch 0031 */
           CANFD_RegionFits(psAddr->u32XIDFC_FLESA, psSize->u32XIDFC, sizeof(CANFD_EXT_FILTER_T)) & /* eSPL patch 0031 */
           CANFD_RegionFits(psAddr->u32TXBC_TBSA, psSize->u32TxBuf, sizeof(CANFD_BUF_T)) &          /* eSPL patch 0031 */
           CANFD_RegionFits(psAddr->u32RXBC_RBSA, psSize->u32RxBuf, sizeof(CANFD_BUF_T)) &          /* eSPL patch 0031 */
           CANFD_RegionFits(psAddr->u32RXF0C_F0SA, psSize->u32RxFifo0, sizeof(CANFD_BUF_T)) &       /* eSPL patch 0031 */
           CANFD_RegionFits(psAddr->u32RXF1C_F1SA, psSize->u32RxFifo1, sizeof(CANFD_BUF_T)) &       /* eSPL patch 0031 */
           CANFD_RegionFits(psAddr->u32TXEFC_EFSA, psSize->u32TxEventFifo, 8UL);                    /* eSPL patch 0031 */
}                                                                                    /* eSPL patch 0031 */

/* eSPL patch 0031 (ERR_CL_M46X_096): TDCO is in mtq (CAN clock periods), the vendor code wrote
   the DTSEG1 register value (tq - 1). SSP offset = data prescaler x TSEG1 (both in their real
   values) = (DBRP + 1) x (DTSEG1 + 1) mtq. */
/* eSPL patch 0037 (ERR_CL_M46X_159): the SSP belongs at the data sample point, which is the sync
   segment (1 tq) plus TSEG1 after the bit start: (DBRP + 1) x (DTSEG1 + 2) mtq. */
static uint32_t CANFD_GetTdcOffset(CANFD_T *psCanfd)                                 /* eSPL patch 0031 */
{                                                                                    /* eSPL patch 0031 */
    uint32_t u32Dbtp = psCanfd->DBTP;                                                /* eSPL patch 0031 */
    return (((u32Dbtp & CANFD_DBTP_DBRP_Msk) >> CANFD_DBTP_DBRP_Pos) + 1UL) *         /* eSPL patch 0031 */
           (((u32Dbtp & CANFD_DBTP_DTSEG1_Msk) >> CANFD_DBTP_DTSEG1_Pos) + 2UL);     /* eSPL patch 0037 */
}                                                                                    /* eSPL patch 0031 */
/* eSPL patch 0031: TDCO and TDCF are 7-bit fields, TDCF = TDCO + 1 must fit too */
#define CANFD_TDCO_MAX  126UL                                                        /* eSPL patch 0031 */

/* eSPL patch 0031 (ERR_CL_M46X_138): INIT is synchronised to the CAN clock; protected registers
   may be written only after INIT reads back as 1. Returns CANFD_OK or CANFD_ERR_TIMEOUT. */
static int32_t CANFD_WaitInit(CANFD_T *psCanfd)                                      /* eSPL patch 0031 */
{                                                                                    /* eSPL patch 0031 */
    uint32_t u32TimeOutCnt = CANFD_TIMEOUT;                                          /* eSPL patch 0031 */
    while ((psCanfd->CCCR & CANFD_CCCR_INIT_Msk) == 0UL)                             /* eSPL patch 0031 */
    {                                                                                /* eSPL patch 0031 */
        if (--u32TimeOutCnt == 0UL)                                                  /* eSPL patch 0031 */
            return CANFD_ERR_TIMEOUT;                                                /* eSPL patch 0031 */
    }                                                                                /* eSPL patch 0031 */
    return CANFD_OK;                                                                 /* eSPL patch 0031 */
}                                                                                    /* eSPL patch 0031 */
/** @endcond HIDDEN_SYMBOLS */

/* eSPL patch 0046 (ERR_CL_M46X_098, Contract): the read is repeated up to CANFD_READ_REG_TIMEOUT (48) times
   while it returns 0 (vendor workaround, reason not documented by Nuvoton); a register that is legitimately
   0 (TXBRP, NDAT1, IR) costs 48 reads. Kept: removing it changes the vendor read behaviour on the target. */
uint32_t CANFD_ReadReg(__I uint32_t* pu32RegAddr)
{
    uint32_t u32ReadReg;
    uint32_t u32TimeOutCnt = CANFD_READ_REG_TIMEOUT;
    u32ReadReg = 0UL;

    do
    {
        u32ReadReg = inpw(pu32RegAddr);
        if (--u32TimeOutCnt == 0UL)
        {
            break;
        }
    }
    while (u32ReadReg == 0UL);

    return u32ReadReg;
}

/**
 * @brief       Gets the CAN FD interface Nominal bit rate.
 *
 * @param[in]   psCanfd      The pointer of CAN FD module.
 *
 * @return      Nominal bit rate of specified CAN FD interface.
 * @details     Gets the CAN FD interface Nominal bit rate.
 */
uint32_t CANFD_GetNominalBitRate(CANFD_T *psCanfd)
{
    uint8_t u8NtSeg1 = 0UL;
    uint8_t u8NtSeg2 = 0UL;
    uint16_t u16Tq = 0UL;
    uint32_t u32BitRate = 0UL;
    uint32_t u32CanfdClk = 0UL;
    uint32_t u32CanfdDiv = 0UL;

    u32CanfdClk = CANFD_GetSourceClock(psCanfd);

    if (psCanfd == (CANFD_T *)CANFD0)
    {
        u32CanfdDiv = ((CLK->CLKDIV5 & CLK_CLKDIV5_CANFD0DIV_Msk) >> CLK_CLKDIV5_CANFD0DIV_Pos) + 1;
    }
    else if (psCanfd == (CANFD_T *)CANFD1)
    {
        u32CanfdDiv = ((CLK->CLKDIV5 & CLK_CLKDIV5_CANFD1DIV_Msk) >> CLK_CLKDIV5_CANFD1DIV_Pos) + 1;
    }
    else if (psCanfd == (CANFD_T *)CANFD2)
    {
        u32CanfdDiv = ((CLK->CLKDIV5 & CLK_CLKDIV5_CANFD2DIV_Msk) >> CLK_CLKDIV5_CANFD2DIV_Pos) + 1;
    }
    else if (psCanfd == (CANFD_T *)CANFD3)
    {
        u32CanfdDiv = ((CLK->CLKDIV5 & CLK_CLKDIV5_CANFD3DIV_Msk) >> CLK_CLKDIV5_CANFD3DIV_Pos) + 1;
    }
    else
    {
        return 0UL;
    }

    u32CanfdClk = u32CanfdClk / u32CanfdDiv;
    u16Tq = ((psCanfd->NBTP & CANFD_NBTP_NBRP_Msk) >> CANFD_NBTP_NBRP_Pos) + 1 ;
    u8NtSeg1 = ((psCanfd->NBTP & CANFD_NBTP_NTSEG1_Msk) >> CANFD_NBTP_NTSEG1_Pos);
    u8NtSeg2 = ((psCanfd->NBTP & CANFD_NBTP_NTSEG2_Msk) >> CANFD_NBTP_NTSEG2_Pos);
    u32BitRate = (u32CanfdClk / u16Tq) / (u8NtSeg1 + u8NtSeg2 + 3);

    return u32BitRate;
}

/**
 * @brief       Gets the CAN FD interface Data bit rate.
 *
 * @param[in]   psCanfd      The pointer of CAN FD module.
 *
 * @return      Data bit rate of specified CAN FD interface.
 * @details     Gets the CAN FD interface Data bit rate.
 *              If CAN FD interface is in CAN mode, this function will return 0. Because data bit rate is only valid in CAN FD mode.
 */
uint32_t CANFD_GetDataBitRate(CANFD_T *psCanfd)
{
    uint8_t u8Tq = 0UL;
    uint8_t u8NtSeg1 = 0UL;
    uint8_t u8NtSeg2 = 0UL;
    uint32_t u32BitRate = 0UL;
    uint32_t u32CanfdClk = 0UL;
    uint32_t u32CanfdDiv = 0UL;

    if ((psCanfd->CCCR & CANFD_CCCR_FDOE_Msk) == 0UL)
        return 0UL;

    u32CanfdClk = CANFD_GetSourceClock(psCanfd);

    if (psCanfd == (CANFD_T *)CANFD0)
    {
        u32CanfdDiv = ((CLK->CLKDIV5 & CLK_CLKDIV5_CANFD0DIV_Msk) >> CLK_CLKDIV5_CANFD0DIV_Pos) + 1;
    }
    else if (psCanfd == (CANFD_T *)CANFD1)
    {
        u32CanfdDiv = ((CLK->CLKDIV5 & CLK_CLKDIV5_CANFD1DIV_Msk) >> CLK_CLKDIV5_CANFD1DIV_Pos) + 1;
    }
    else if (psCanfd == (CANFD_T *)CANFD2)
    {
        u32CanfdDiv = ((CLK->CLKDIV5 & CLK_CLKDIV5_CANFD2DIV_Msk) >> CLK_CLKDIV5_CANFD2DIV_Pos) + 1;
    }
    else if (psCanfd == (CANFD_T *)CANFD3)
    {
        u32CanfdDiv = ((CLK->CLKDIV5 & CLK_CLKDIV5_CANFD3DIV_Msk) >> CLK_CLKDIV5_CANFD3DIV_Pos) + 1;
    }
    else
    {
        return 0UL;
    }

    u32CanfdClk = u32CanfdClk / u32CanfdDiv;
    u8Tq = ((psCanfd->DBTP & CANFD_DBTP_DBRP_Msk) >> CANFD_DBTP_DBRP_Pos) + 1 ;
    u8NtSeg1 = ((psCanfd->DBTP & CANFD_DBTP_DTSEG1_Msk) >> CANFD_DBTP_DTSEG1_Pos);
    u8NtSeg2 = ((psCanfd->DBTP & CANFD_DBTP_DTSEG2_Msk) >> CANFD_DBTP_DTSEG2_Pos);
    u32BitRate = (u32CanfdClk / u8Tq) / (u8NtSeg1 + u8NtSeg2 + 3);

    return u32BitRate;
}

/**
 * @brief       Calculates the CAN FD RAM buffer address.
 *
 * @param[in]   psConfigAddr  CAN FD element star address structure.
 * @param[in]   psConfigSize  CAN FD element size structure.
 *
 * @return      None.
 *
 * @details     Calculates the CAN FD RAM buffer address.
 */
static void CANFD_CalculateRamAddress(CANFD_RAM_PART_T *psConfigAddr, CANFD_ELEM_SIZE_T *psConfigSize)
{
    uint32_t u32RamAddrOffset = 0;

    /* Get the Standard Message ID Filter element address */
    if (psConfigSize->u32SIDFC > 0)
    {
        psConfigAddr->u32SIDFC_FLSSA = 0;
        u32RamAddrOffset += psConfigSize->u32SIDFC * sizeof(CANFD_STD_FILTER_T);
    }

    /* Get the Extended Message ID Filter element address */
    if (psConfigSize->u32XIDFC > 0)
    {
        psConfigAddr->u32XIDFC_FLESA = u32RamAddrOffset;
        u32RamAddrOffset += psConfigSize->u32XIDFC * sizeof(CANFD_EXT_FILTER_T);
    }

    /* Get the Tx Buffer element address */
    if (psConfigSize->u32TxBuf > 0)
    {
        psConfigAddr->u32TXBC_TBSA = u32RamAddrOffset;
        u32RamAddrOffset += psConfigSize->u32TxBuf * sizeof(CANFD_BUF_T);
    }

    /* Get the Rx Buffer element address */
    if (psConfigSize->u32RxBuf > 0)
    {
        psConfigAddr->u32RXBC_RBSA = u32RamAddrOffset;
        u32RamAddrOffset += psConfigSize->u32RxBuf * sizeof(CANFD_BUF_T);
    }

    /* Get the Rx FIFO0 element address */
    if (psConfigSize->u32RxFifo0 > 0)
    {
        psConfigAddr->u32RXF0C_F0SA = u32RamAddrOffset;
        u32RamAddrOffset += psConfigSize->u32RxFifo0 * sizeof(CANFD_BUF_T);
    }

    /* Get the Rx FIFO1 element address */
    if (psConfigSize->u32RxFifo1 > 0)
    {
        psConfigAddr->u32RXF1C_F1SA = u32RamAddrOffset;
        u32RamAddrOffset += psConfigSize->u32RxFifo1 * sizeof(CANFD_BUF_T);
    }

    /* Get the TX Event FIFO element address */
    if (psConfigSize->u32TxEventFifo > 0)
    {
        psConfigAddr->u32TXEFC_EFSA = u32RamAddrOffset;
    }
}

/**
 * @brief       Get the default configuration structure.
 *
 * @param[in]   psConfig       Pointer to CAN FD configuration structure.
 * @param[in]   u8OpMode       Setting the CAN FD Operating mode.
 *
 * @return      None.
 *
 * @details     This function initializes the CAN FD configure structure to default value.
 *              The default value are:
 *              sNormBitRate.u32BitRate   = 500000bps;
 *              u32DataBaudRate     = 0(CAN mode) or 1000000(CAN FD mode);
 *              u32MRamSize         = 1024 bytes (256 words);
 *              bEnableLoopBack     = FALSE;
 *              bBitRateSwitch      = FALSE(CAN Mode) or TRUE(CAN FD Mode);
 *              bFDEn               = FALSE(CAN Mode) or TRUE(CAN FD Mode);
*/
void CANFD_GetDefaultConfig(CANFD_FD_T *psConfig, uint8_t u8OpMode)
{
    if (psConfig->sElemSize.u32UserDef == 0)
        memset(psConfig, 0, sizeof(CANFD_FD_T));

    psConfig->sBtConfig.sNormBitRate.u32BitRate = 500000;

    if (u8OpMode == CANFD_OP_CAN_MODE)
    {
        psConfig->sBtConfig.sDataBitRate.u32BitRate = 0;
        psConfig->sBtConfig.bFDEn = FALSE;
        psConfig->sBtConfig.bBitRateSwitch = FALSE;
    }
    else
    {
        psConfig->sBtConfig.sDataBitRate.u32BitRate = 1000000;
        psConfig->sBtConfig.bFDEn = TRUE;
        psConfig->sBtConfig.bBitRateSwitch = TRUE;
    }

    /* Disable the Internal Loopback mode */
    psConfig->sBtConfig.bEnableLoopBack = FALSE;
    /* Get the CAN FD memory size (number of byte) */
    psConfig->u32MRamSize  = CANFD_SRAM_SIZE;

    if (psConfig->sElemSize.u32UserDef == 0)
    {
        /* CAN FD Standard message ID elements as 12 elements */
        psConfig->sElemSize.u32SIDFC = 12;
        /* CAN FD Extended message ID elements as 10 elements */
        psConfig->sElemSize.u32XIDFC = 10;
        /* CAN FD TX Buffer elements as 3 elements */
        psConfig->sElemSize.u32TxBuf = 3;
        /* CAN FD RX Buffer elements as 3 elements */
        psConfig->sElemSize.u32RxBuf = 3;
        /* CAN FD RX FIFO0 elements as 3 elements */
        psConfig->sElemSize.u32RxFifo0 = 3;
        /* CAN FD RX FIFO1 elements as 3 elements */
        psConfig->sElemSize.u32RxFifo1 = 3;
        /* CAN FD TX Event FOFI elements as 3 elements */
        psConfig->sElemSize.u32TxEventFifo = 3;
    }
    /*Calculates the CAN FD RAM buffer address*/
    CANFD_CalculateRamAddress(&psConfig->sMRamStartAddr, &psConfig->sElemSize);
}


/**
 * @brief       Encode the Data Length Code.
 *
 * @param[in]   u8NumberOfBytes  Number of bytes in a message.
 *
 * @return      Data Length Code.
 *
 * @details     Converts number of bytes in a message into a Data Length Code.
 */
static uint8_t CANFD_EncodeDLC(uint8_t u8NumberOfBytes)
{
    if (u8NumberOfBytes <= 8) return u8NumberOfBytes;
    else if (u8NumberOfBytes <= 12) return 9;
    else if (u8NumberOfBytes <= 16) return 10;
    else if (u8NumberOfBytes <= 20) return 11;
    else if (u8NumberOfBytes <= 24) return 12;
    else if (u8NumberOfBytes <= 32) return 13;
    else if (u8NumberOfBytes <= 48) return 14;
    else return 15;
}


/**
 * @brief       Decode the Data Length Code.
 *
 * @param[in]   u8Dlc   Data Length Code.
 *
 * @return      Number of bytes in a message.
 *
 * @details     Converts a Data Length Code into a number of message bytes.
 */
static uint8_t CANFD_DecodeDLC(uint8_t u8Dlc)
{
    if (u8Dlc <= 8) return u8Dlc;
    else if (u8Dlc == 9) return 12;
    else if (u8Dlc == 10) return 16;
    else if (u8Dlc == 11) return 20;
    else if (u8Dlc == 12) return 24;
    else if (u8Dlc == 13) return 32;
    else if (u8Dlc == 14) return 48;
    else return 64;
}


/**
 * @brief       Sets the CAN FD protocol timing characteristic.
 *
 * @param[in]   psCanfd     The pointer of the specified CANFD module.
 * @param[in]   psConfig    Pointer to the timing configuration structure.
 *
 * @return      None.
 *
 * @details     This function gives user settings to CAN bus timing characteristic.
 *              The function is for an experienced user. For less experienced users, call
 *              the CANFD_Open() and fill the baud rate field with a desired value.
 *              This provides the default timing characteristics to the module.
 */
static void CANFD_SetTimingConfig(CANFD_T *psCanfd, const CANFD_TIMEING_CONFIG_T *psConfig)
{
    if (psCanfd == (CANFD_T *)CANFD0)
    {
        /* Set CANFD0 clock divider number */
        CLK->CLKDIV5 = (CLK->CLKDIV5 & ~CLK_CLKDIV5_CANFD0DIV_Msk) | CLK_CLKDIV5_CANFD0(psConfig->u8PreDivider) ;
    }
    else if (psCanfd == (CANFD_T *)CANFD1)
    {
        /* Set CANFD1 clock divider number */
        CLK->CLKDIV5 = (CLK->CLKDIV5 & ~CLK_CLKDIV5_CANFD1DIV_Msk) | CLK_CLKDIV5_CANFD1(psConfig->u8PreDivider) ;
    }
    else if (psCanfd == (CANFD_T *)CANFD2)
    {
        /* Set CANFD2 clock divider number */
        CLK->CLKDIV5 = (CLK->CLKDIV5 & ~CLK_CLKDIV5_CANFD2DIV_Msk) | CLK_CLKDIV5_CANFD2(psConfig->u8PreDivider) ;
    }
    else if (psCanfd == (CANFD_T *)CANFD3)
    {
        /* Set CANFD3 clock divider number */
        CLK->CLKDIV5 = (CLK->CLKDIV5 & ~CLK_CLKDIV5_CANFD3DIV_Msk) | CLK_CLKDIV5_CANFD3(psConfig->u8PreDivider) ;
    }
    else
    {
        return;
    }

    /* configuration change enable */
    psCanfd->CCCR |= CANFD_CCCR_CCE_Msk;

    /* nominal bit rate */
    /* eSPL patch 0031 (ERR_CL_M46X_137): subtract 1 before masking; the vendor masked first, so a
       prescaler of 512 / 32 (register value 511 / 31) became -1 and set every bit of NBTP / DBTP.
       CANFD_CalculateTimingValues only returns values 1..field maximum + 1. */
    psCanfd->NBTP = ((((uint32_t)psConfig->u8NominalRJumpwidth - 1UL) & 0x7FUL) << CANFD_NBTP_NSJW_Pos) |                                /* eSPL patch 0031 */
                    ((((uint32_t)psConfig->u16NominalPrescaler - 1UL) & 0x1FFUL) << CANFD_NBTP_NBRP_Pos) |                               /* eSPL patch 0031 */
                    ((((uint32_t)psConfig->u8NominalPhaseSeg1 + psConfig->u8NominalPropSeg - 1UL) & 0xFFUL) << CANFD_NBTP_NTSEG1_Pos) | /* eSPL patch 0031 */
                    ((((uint32_t)psConfig->u8NominalPhaseSeg2 - 1UL) & 0x7FUL) << CANFD_NBTP_NTSEG2_Pos);                                /* eSPL patch 0031 */

    /* canfd->DBTP */
    if (psCanfd->CCCR & CANFD_CCCR_FDOE_Msk)
    {
        psCanfd->DBTP = ((((uint32_t)psConfig->u8DataPrescaler - 1UL) & 0x1FUL) << CANFD_DBTP_DBRP_Pos) |                                   /* eSPL patch 0031 */
                        ((((uint32_t)psConfig->u8DataPhaseSeg1 + psConfig->u8DataPropSeg - 1UL) & 0x1FUL) << CANFD_DBTP_DTSEG1_Pos) |      /* eSPL patch 0031 */
                        ((((uint32_t)psConfig->u8DataPhaseSeg2 - 1UL) & 0xFUL) << CANFD_DBTP_DTSEG2_Pos) |                                 /* eSPL patch 0031 */
                        ((((uint32_t)psConfig->u8DataRJumpwidth - 1UL) & 0xFUL) << CANFD_DBTP_DSJW_Pos);                                   /* eSPL patch 0031 */
    }
}


/**
 * @brief       Get the segment values.
 *
 * @param[in]   u32NominalBaudRate  The nominal speed in bps.
 * @param[in]   u32DataBaudRate     The data speed in bps.
 * @param[in]   u32Ntq              Number of nominal time quanta per bit.
 * @param[in]   u32Dtq              Number of data time quanta per bit.
 * @param[in]   psConfig            Passed is a configuration structure, on return the configuration is stored in the structure
 *
 * @return      None.
 *
 * @details     Calculates the segment values for a single bit time for nominal and data baudrates.
 */
static void CANFD_GetSegments(uint32_t u32NominalBaudRate, uint32_t u32DataBaudRate, uint32_t u32Ntq, uint32_t u32Dtq, CANFD_TIMEING_CONFIG_T *psConfig)
{
    /* Sample-point represented as an exact fraction (numerator / denominator):
     *   >= 1 Mbit/s  ->  3/4  = 75.0 %
     *   >= 800 kbit/s -> 4/5  = 80.0 %
     *   <  800 kbit/s -> 7/8  = 87.5 %
     * All three are representable exactly in both float and integer arithmetic,
     * so the truncated result (int)(tq * sp) == (tq * num) / den for tq in [9,20].
     */
    uint32_t u32SpNum, u32SpDen;
    int int32P1;

    /* get ideal sample point (nominal) as integer fraction */
    if (u32NominalBaudRate >= 1000000ul)      { u32SpNum = 3u; u32SpDen = 4u; } /* 75.0 % */
    else if (u32NominalBaudRate >= 800000ul)  { u32SpNum = 4u; u32SpDen = 5u; } /* 80.0 % */
    else                                      { u32SpNum = 7u; u32SpDen = 8u; } /* 87.5 % */

    /* distribute time quanta */
    int32P1 = (int)((u32Ntq * u32SpNum) / u32SpDen);
    /* can controller doesn't separate prop seg and phase seg 1 */
    psConfig->u8NominalPropSeg = 0;
    /* subtract one TQ for sync seg */
    psConfig->u8NominalPhaseSeg1 = int32P1 - 1;
    psConfig->u8NominalPhaseSeg2 = u32Ntq - int32P1;
    /* sjw is 20% of total TQ, rounded to nearest int */
    psConfig->u8NominalRJumpwidth = (u32Ntq + (5u - 1u)) / 5u;
    /* eSPL patch 0062 (ERR_CL_M46X_214): ISO 11898-1 needs SJW <= phase segment 2; at 87.5 % the
       20 % SJW was larger (500 kbit/s, 20 tq: TSEG2 3, SJW 4) */
    if (psConfig->u8NominalRJumpwidth > psConfig->u8NominalPhaseSeg2)            /* eSPL patch 0062 */
        psConfig->u8NominalRJumpwidth = psConfig->u8NominalPhaseSeg2;            /* eSPL patch 0062 */

    /* if using baud rate switching then distribute time quanta for data rate */
    if (u32Dtq > 0u)
    {
        /* get ideal sample point (data) as integer fraction */
        if (u32DataBaudRate >= 1000000ul)     { u32SpNum = 3u; u32SpDen = 4u; } /* 75.0 % */
        else if (u32DataBaudRate >= 800000ul) { u32SpNum = 4u; u32SpDen = 5u; } /* 80.0 % */
        else                                  { u32SpNum = 7u; u32SpDen = 8u; } /* 87.5 % */

        /* distribute time quanta */
        int32P1 = (int)((u32Dtq * u32SpNum) / u32SpDen);
        /* can controller doesn't separate prop seg and phase seg 1 */
        psConfig->u8DataPropSeg = 0;
        /* subtract one TQ for sync seg */
        psConfig->u8DataPhaseSeg1 = int32P1 - 1;
        psConfig->u8DataPhaseSeg2 = u32Dtq - int32P1;
        /* sjw is 20% of total TQ, rounded to nearest int */
        psConfig->u8DataRJumpwidth = (u32Dtq + (5u - 1u)) / 5u;
        if (psConfig->u8DataRJumpwidth > psConfig->u8DataPhaseSeg2)              /* eSPL patch 0062 (ERR_CL_M46X_214) */
            psConfig->u8DataRJumpwidth = psConfig->u8DataPhaseSeg2;              /* eSPL patch 0062 */
    }
    else
    {
        psConfig->u8DataPropSeg = 0;
        psConfig->u8DataPhaseSeg1 = 0;
        psConfig->u8DataPhaseSeg2 = 0;
        psConfig->u8DataRJumpwidth = 0;
    }
}


/**
 * @brief       Calculates the CAN controller timing values for specific baudrates.
 *
 * @param[in]   u32NominalBaudRate  The nominal speed in bps.
 * @param[in]   u32DataBaudRate     The data speed in bps. Zero to disable baudrate switching.
 * @param[in]   u32SourceClock_Hz   CAN FD Protocol Engine clock source frequency in Hz.
 * @param[in]   psConfig            Passed is a configuration structure, on return the configuration is stored in the structure
 *
 * @return      true if timing configuration found, false if failed to find configuration.
 *
 * @details     Calculates the CAN controller timing values for specific baudrates.
 */
static uint32_t CANFD_CalculateTimingValues(CANFD_T *psCanfd, uint32_t u32NominalBaudRate, uint32_t u32DataBaudRate, uint32_t u32SourceClock_Hz, CANFD_TIMEING_CONFIG_T *psConfig)
{
    int i32Nclk;
    int i32Nclk2;
    int i32Ntq;
    int i32Dclk;
    int i32Dclk2;
    int i32Dtq;

    /* observe baud rate maximums */
    if (u32NominalBaudRate > MAX_NOMINAL_BAUDRATE) u32NominalBaudRate = MAX_NOMINAL_BAUDRATE;
    /* eSPL patch 0062 (ERR_CL_M46X_216): no upper limit for the data rate; u32DataBaudRate x tq
       wrapped (e.g. 2^28 x 16 = 0: division by zero, or a small wrapped value taken as a solution).
       Above clock / MIN_TIME_QUANTA no timing exists. */
    if (((psCanfd->CCCR & CANFD_CCCR_FDOE_Msk) != 0UL) &&                             /* eSPL patch 0062 */
        (u32DataBaudRate > (u32SourceClock_Hz / MIN_TIME_QUANTA)))                     /* eSPL patch 0062 */
        return FALSE;                                                                  /* eSPL patch 0062 */

    for (i32Ntq = MAX_TIME_QUANTA; i32Ntq >= MIN_TIME_QUANTA; i32Ntq--)
    {
        i32Nclk = u32NominalBaudRate * i32Ntq;

        for (psConfig->u16NominalPrescaler = 0x001; psConfig->u16NominalPrescaler <= 0x200; (psConfig->u16NominalPrescaler)++)
        {
            /* eSPL patch 0010 (ERR_CL_M46X_130): Nclk * prescaler overflowed int (e.g. 10 MHz x 215);
               on the target the wrapped product could divide the clock and give a wrong timing.
               A product above the source clock has no solution: stop the prescaler loop there. */
            if (psConfig->u16NominalPrescaler > (u32SourceClock_Hz / (uint32_t)i32Nclk))   /* eSPL patch 0010 */
                break;                                                                       /* eSPL patch 0010 */
            i32Nclk2 = i32Nclk * psConfig->u16NominalPrescaler;

            if (((u32SourceClock_Hz / i32Nclk2) <= 5) && ((u32SourceClock_Hz % i32Nclk2) == 0))
            {
                psConfig->u8PreDivider = u32SourceClock_Hz / i32Nclk2;

                /* FD Operation? */
                if ( psCanfd->CCCR & CANFD_CCCR_FDOE_Msk )
                {
                    /* Exception case: Let u32DataBaudRate is same with u32NominalBaudRate. */
                    if (u32DataBaudRate == 0)
                        u32DataBaudRate = u32NominalBaudRate;

                    /* if baudrates are the same and the solution for nominal will work for
                       data, then use the nominal settings for both */
                    if ((u32DataBaudRate == u32NominalBaudRate) && (psConfig->u16NominalPrescaler <= 0x20))
                    {
                        i32Dtq = i32Ntq;
                        psConfig->u8DataPrescaler = (uint8_t)psConfig->u16NominalPrescaler;
                        CANFD_GetSegments(u32NominalBaudRate, u32DataBaudRate, i32Ntq, i32Dtq, psConfig);
                        return TRUE;
                    }

                    /* calculate data settings */
                    for (i32Dtq = MAX_TIME_QUANTA; i32Dtq >= MIN_TIME_QUANTA; i32Dtq--)
                    {
                        i32Dclk = u32DataBaudRate * i32Dtq;

                        for (psConfig->u8DataPrescaler = 0x01; psConfig->u8DataPrescaler <= 0x20; (psConfig->u8DataPrescaler)++)
                        {
                            if (psConfig->u8DataPrescaler > (u32SourceClock_Hz / (uint32_t)i32Dclk))   /* eSPL patch 0010 (ERR_CL_M46X_130) */
                                break;                                                                   /* eSPL patch 0010 */
                            i32Dclk2 = i32Dclk * psConfig->u8DataPrescaler;
                            if (u32SourceClock_Hz == ((uint32_t)i32Dclk2 * psConfig->u8PreDivider))
                            {
                                CANFD_GetSegments(u32NominalBaudRate, u32DataBaudRate, i32Ntq, i32Dtq, psConfig);
                                return TRUE;
                            }
                        }
                    }
                }
                else
                {
                    psConfig->u8DataPrescaler = 0;
                    CANFD_GetSegments(u32NominalBaudRate, 0, i32Ntq, 0, psConfig);
                    return TRUE;
                }
            }
        }
    }

    /* failed to find solution */
    return FALSE;
}


/**
 * @brief       Open TDC Function.
 *
 * @param[in]   psCanfd     The pointer to CAN FD module base address.
 * @param[in]   psCanfdStr  message ram setting and bit-time setting
 *
 * @return      None.
 *
 * @details     Open Transceiver Delay Compensation
 */
void CANFD_Open_TDC(CANFD_T *psCanfd, CANFD_FD_T *psCanfdStr)
{
    uint32_t u8TDCO;   /* eSPL patch 0031: mtq, up to 1024 before the range check */

    /* eSPL patch 0062 (ERR_CL_M46X_219): only with FD and bit rate switching; a data rate left in the
       structure of a classic / non-BRS node set TDC from the unwritten reset DBTP */
    if (psCanfdStr->sBtConfig.bFDEn && psCanfdStr->sBtConfig.bBitRateSwitch &&    /* eSPL patch 0062 */
        (psCanfdStr->sBtConfig.sDataBitRate.u32BitRate > 1000000))
    {
        u8TDCO = CANFD_GetTdcOffset(psCanfd);   /* eSPL patch 0031 (ERR_CL_M46X_096): mtq, vendor used DTSEG1 (tq - 1) */
        if (u8TDCO > CANFD_TDCO_MAX)            /* eSPL patch 0031: not representable, TDC stays off (CANFD_Open: CANFD_ERR_TIMING) */
            return;                             /* eSPL patch 0031 */
        psCanfd->TDCR = (psCanfd->TDCR & ~CANFD_TDCR_TDCO_Msk) | (u8TDCO << CANFD_TDCR_TDCO_Pos);
        psCanfd->TDCR = (psCanfd->TDCR & ~CANFD_TDCR_TDCF_Msk) | ((u8TDCO + 1) << CANFD_TDCR_TDCF_Pos);
        psCanfd->DBTP |= CANFD_DBTP_TDC_Msk;
    }
}


/**
 * @brief       Config message ram and Set bit-time.
 *
 * @param[in]   psCanfd     The pointer to CAN FD module base address.
 * @param[in]   psCanfdStr  message ram setting and bit-time setting
 *
 * @retval      CANFD_OK          Configured (eSPL patch 0010)
 * @retval      CANFD_ERR_TIMING  No exact bit timing for the clock, or nominal rate > 1 Mbit/s;
 *                                the module stays in INIT (off the bus) (eSPL patch 0010)
 * @retval      CANFD_ERR_UNLOCK  Write-protected registers could not be unlocked (eSPL patch 0010)
 * @retval      CANFD_ERR_PARAM   psCanfd is not CANFD0..3 (eSPL patch 0010); nominal rate 0 or the
 *                                element layout does not fit the message RAM (eSPL patch 0031)
 * @retval      CANFD_ERR_CLKSRC  CAN clock not from the external crystal (eSPL patch 0031)
 * @retval      CANFD_ERR_TIMEOUT INIT never read back (CAN clock not running) (eSPL patch 0031)
 *
 * @details     eSPL patch 0010 (ERR_CL_M46X_087): the vendor function returned void; without an
 *              exact timing solution it kept the reset bit timing and a nominal rate above
 *              1 Mbit/s was clamped silently.
 */
int32_t CANFD_Open(CANFD_T *psCanfd, CANFD_FD_T *psCanfdStr)
{
    uint32_t u32RegLockLevel = SYS_IsRegLocked();
    uint32_t u32CanFdClock = CANFD_GetSourceClock(psCanfd);

    /* eSPL patch 0031 (ERR_CL_M46X_137, 093): rate 0 divided by zero in the timing search; a
       layout above the 1 KB message RAM was cleared with memset past the RAM of the instance */
    if ((psCanfdStr->sBtConfig.sNormBitRate.u32BitRate == 0UL) || (CANFD_CheckRamLayout(psCanfdStr) == 0UL))   /* eSPL patch 0031 */
        return CANFD_ERR_PARAM;                                                                                 /* eSPL patch 0031 */
    /* eSPL patch 0031 (ERR_CL_M46X_136): no CAN on an RC clock; reported, never replaced silently */
    if (CANFD_IsCrystalClock(psCanfd) == 0UL)   /* eSPL patch 0031 */
        return CANFD_ERR_CLKSRC;                /* eSPL patch 0031 */

    if (u32RegLockLevel)
    {
        if (SYS_UnlockReg() != SYS_UNLOCK_OK)   /* eSPL patch 0010 */
        {
            return CANFD_ERR_UNLOCK;            /* eSPL patch 0010 */
        }
    }

    if (psCanfd == (CANFD_T *)CANFD0)
    {
        CLK_EnableModuleClock(CANFD0_MODULE);
        SYS_ResetModule(CANFD0_RST);
    }
    else if (psCanfd == (CANFD_T *)CANFD1)
    {
        CLK_EnableModuleClock(CANFD1_MODULE);
        SYS_ResetModule(CANFD1_RST);
    }
    else if (psCanfd == (CANFD_T *)CANFD2)
    {
        CLK_EnableModuleClock(CANFD2_MODULE);
        SYS_ResetModule(CANFD2_RST);
    }
    else if (psCanfd == (CANFD_T *)CANFD3)
    {
        CLK_EnableModuleClock(CANFD3_MODULE);
        SYS_ResetModule(CANFD3_RST);
    }
    else
    {
        if (u32RegLockLevel)
            SYS_LockReg();

        return CANFD_ERR_PARAM;   /* eSPL patch 0010 */
    }

    /* configuration change enable */
    psCanfd->CCCR = CANFD_CCCR_INIT_Msk;
    if (CANFD_WaitInit(psCanfd) != CANFD_OK)   /* eSPL patch 0031 (ERR_CL_M46X_138): CAN clock not running */
    {                                          /* eSPL patch 0031 */
        if (u32RegLockLevel)                   /* eSPL patch 0031 */
            SYS_LockReg();                     /* eSPL patch 0031 */
        return CANFD_ERR_TIMEOUT;              /* eSPL patch 0031 */
    }                                          /* eSPL patch 0031 */
    psCanfd->CCCR |= CANFD_CCCR_CCE_Msk;

    if (psCanfdStr->sBtConfig.bBitRateSwitch)
    {
        /* enable FD and baud-rate switching */
        psCanfd->CCCR |= CANFD_CCCR_BRSE_Msk;
    }

    if (psCanfdStr->sBtConfig.bFDEn)
    {
        /*FD Operation enabled*/
        psCanfd->CCCR |= CANFD_CCCR_FDOE_Msk;
    }

    /*Clear the Rx Fifo0 element setting */
    psCanfd->RXF0C = 0;
    /*Clear the Rx Fifo1 element setting */
    psCanfd->RXF1C = 0;

    /* calculate and apply timing */
    if ((psCanfdStr->sBtConfig.sNormBitRate.u32BitRate > MAX_NOMINAL_BAUDRATE) ||       /* eSPL patch 0010: no silent clamp */
        (CANFD_CalculateTimingValues(psCanfd, psCanfdStr->sBtConfig.sNormBitRate.u32BitRate, psCanfdStr->sBtConfig.sDataBitRate.u32BitRate,
                                     u32CanFdClock, &psCanfdStr->sBtConfig.sConfigBitTing) == FALSE))
    {
        if (u32RegLockLevel)          /* eSPL patch 0010: INIT stays set, node stays off the bus */
            SYS_LockReg();
        return CANFD_ERR_TIMING;      /* eSPL patch 0010 */
    }
    CANFD_SetTimingConfig(psCanfd, &psCanfdStr->sBtConfig.sConfigBitTing);

    /* eSPL patch 0031 (ERR_CL_M46X_096): data phase above 1 Mbit/s needs TDC; an SSP offset that
       does not fit TDCO would leave the data phase without delay compensation */
    if (psCanfdStr->sBtConfig.bFDEn && psCanfdStr->sBtConfig.bBitRateSwitch &&                                         /* eSPL patch 0062 (ERR_CL_M46X_219) */
        (psCanfdStr->sBtConfig.sDataBitRate.u32BitRate > 1000000UL) && (CANFD_GetTdcOffset(psCanfd) > CANFD_TDCO_MAX))   /* eSPL patch 0031 */
    {                                                                                                                     /* eSPL patch 0031 */
        if (u32RegLockLevel)                                                                                              /* eSPL patch 0031 */
            SYS_LockReg();                                                                                                /* eSPL patch 0031 */
        return CANFD_ERR_TIMING;                                                                                          /* eSPL patch 0031 */
    }                                                                                                                     /* eSPL patch 0031 */

    /* Open TDC function */
    CANFD_Open_TDC(psCanfd, psCanfdStr);
    psCanfd->TXESC = (7 << CANFD_TXESC_TBDS_Pos);
    psCanfd->RXESC = (psCanfd->RXESC & (~CANFD_RXESC_F1DS_Msk)) | (7 << CANFD_RXESC_F1DS_Pos);   /* eSPL patch 0046: plain RMW (vendor |=, same value) */

    if (u32RegLockLevel)
        SYS_LockReg();

    /* Configures the Standard ID Filter element */
    if (psCanfdStr->sElemSize.u32SIDFC != 0)
        CANFD_ConfigSIDFC(psCanfd, &psCanfdStr->sMRamStartAddr, &psCanfdStr->sElemSize);

    /*Configures the Extended ID Filter element */
    if (psCanfdStr->sElemSize.u32XIDFC != 0)
        CANFD_ConfigXIDFC(psCanfd, &psCanfdStr->sMRamStartAddr, &psCanfdStr->sElemSize);

    /*Configures the Tx Buffer element */
    if (psCanfdStr->sElemSize.u32TxBuf != 0)
        CANFD_InitTxDBuf(psCanfd, &psCanfdStr->sMRamStartAddr, &psCanfdStr->sElemSize, eCANFD_BYTE64);

    /*Configures the Rx Buffer element */
    if (psCanfdStr->sElemSize.u32RxBuf != 0)
        CANFD_InitRxDBuf(psCanfd, &psCanfdStr->sMRamStartAddr, &psCanfdStr->sElemSize, eCANFD_BYTE64);

    /*Configures the Rx Fifo0 element */
    if (psCanfdStr->sElemSize.u32RxFifo0 != 0)
        CANFD_InitRxFifo(psCanfd, 0, &psCanfdStr->sMRamStartAddr, &psCanfdStr->sElemSize, 0, eCANFD_BYTE64);

    /*Configures the Rx Fifo1 element */
    if (psCanfdStr->sElemSize.u32RxFifo1 != 0)
        CANFD_InitRxFifo(psCanfd, 1, &psCanfdStr->sMRamStartAddr, &psCanfdStr->sElemSize, 0, eCANFD_BYTE64);

    /*Configures the Tx Event FIFO element */
    if (psCanfdStr->sElemSize.u32TxEventFifo != 0)
        CANFD_InitTxEvntFifo(psCanfd, &psCanfdStr->sMRamStartAddr, &psCanfdStr->sElemSize, 0);

    /*Reject all Non-matching Frames Extended ID and Frames Standard ID,Reject all remote frames with 11-bit standard IDs and 29-bit extended IDs */
    CANFD_SetGFC(psCanfd, eCANFD_REJ_NON_MATCH_FRM, eCANFD_REJ_NON_MATCH_FRM, 1, 1);

    if (psCanfdStr->sBtConfig.bEnableLoopBack)
    {
        psCanfd->CCCR |= CANFD_CCCR_TEST_Msk;
        psCanfd->TEST |= CANFD_TEST_LBCK_Msk;
    }
    return CANFD_OK;   /* eSPL patch 0010 */
}


/**
 * @brief       Close the CAN FD Bus.
 *
 * @param[in]   psCanfd   The pointer to CANFD module base address.
 *
 * @return      None.
 *
 * @details     Disable the CAN FD clock and Interrupt.
 *              eSPL patch 0031 (ERR_CL_M46X_097): the vendor code gated the clock at once, also in
 *              the middle of a frame. Now: interrupt lines off, clock stop request (CCCR.CSR: the
 *              controller finishes the pending transfer, waits for bus idle, sets INIT and CSA),
 *              INIT forced if CSA does not come within CANFD_TIMEOUT polls, then the clock is gated.
 *              INIT keeps CANx_TXD recessive. Not called when the module clock is already off.
 */
void CANFD_Close(CANFD_T *psCanfd)
{
    uint32_t u32Module, u32CkenMsk;                 /* eSPL patch 0031 */
    uint32_t u32TimeOutCnt = CANFD_TIMEOUT;         /* eSPL patch 0031 */

    if (psCanfd == (CANFD_T *)CANFD0)
    {
        u32Module = CANFD0_MODULE;                  /* eSPL patch 0031 */
        u32CkenMsk = CLK_AHBCLK1_CANFD0CKEN_Msk;    /* eSPL patch 0031 */
    }
    else if (psCanfd == (CANFD_T *)CANFD1)
    {
        u32Module = CANFD1_MODULE;                  /* eSPL patch 0031 */
        u32CkenMsk = CLK_AHBCLK1_CANFD1CKEN_Msk;    /* eSPL patch 0031 */
    }
    else if (psCanfd == (CANFD_T *)CANFD2)
    {
        u32Module = CANFD2_MODULE;                  /* eSPL patch 0031 */
        u32CkenMsk = CLK_AHBCLK1_CANFD2CKEN_Msk;    /* eSPL patch 0031 */
    }
    else if (psCanfd == (CANFD_T *)CANFD3)
    {
        u32Module = CANFD3_MODULE;                  /* eSPL patch 0031 */
        u32CkenMsk = CLK_AHBCLK1_CANFD3CKEN_Msk;    /* eSPL patch 0031 */
    }
    else                                            /* eSPL patch 0031 */
    {                                               /* eSPL patch 0031 */
        return;                                     /* eSPL patch 0031 */
    }                                               /* eSPL patch 0031 */

    if ((CLK->AHBCLK1 & u32CkenMsk) != 0UL)         /* eSPL patch 0031: registers need the clock */
    {                                               /* eSPL patch 0031 */
        psCanfd->ILE = 0UL;                         /* eSPL patch 0031: both interrupt lines off */
        psCanfd->CCCR |= CANFD_CCCR_CSR_Msk;        /* eSPL patch 0031: clock stop request */
        while ((psCanfd->CCCR & CANFD_CCCR_CSA_Msk) == 0UL)   /* eSPL patch 0031 */
        {                                           /* eSPL patch 0031 */
            if (--u32TimeOutCnt == 0UL)             /* eSPL patch 0031 */
                break;                              /* eSPL patch 0031 */
        }                                           /* eSPL patch 0031 */
        psCanfd->CCCR |= CANFD_CCCR_INIT_Msk;       /* eSPL patch 0031: set by CSA already; forced after a time-out */
        (void)CANFD_WaitInit(psCanfd);              /* eSPL patch 0031 */
    }                                               /* eSPL patch 0031 */
    CLK_DisableModuleClock(u32Module);              /* eSPL patch 0031 */
}


/**
 * @brief       Get the element's address when read transmit buffer.
 *
 * @param[in]   psCanfd      The pointer of the specified CAN FD module.
 * @param[in]   u32Idx       The number of the transmit buffer element
 *
 * @return      Address of the element in transmit buffer.
 *
 * @details     The function is used to get the element's address when read transmit buffer.
 */
static uint32_t CANFD_GetTxEventFifoElementAddress(CANFD_T *psCanfd, uint32_t u32Idx)
{
    return (CANFD_ReadReg(&psCanfd->TXEFC) & CANFD_TXEFC_EFSA_Msk) + (u32Idx * 8U);
}

/**
 * @brief       Enables CAN FD interrupts according to provided mask .
 *
 * @param[in]   psCanfd          The pointer of the specified CAN FD module.
 * @param[in]   u32IntLine0      The Interrupt Line 0 type select.
 * @param[in]   u32IntLine1      The Interrupt Line 1 type select.
 *                              - \ref CANFD_IE_ARAE_Msk     : Access to Reserved Address Interrupt
 *                              - \ref CANFD_IE_PEDE_Msk     : Protocol Error in Data Phase Interrupt
 *                              - \ref CANFD_IE_PEAE_Msk     : Protocol Error in Arbitration Phase Interrupt
 *                              - \ref CANFD_IE_WDIE_Msk     : Watchdog Interrupt
 *                              - \ref CANFD_IE_BOE_Msk      : Bus_Off Status Interrupt
 *                              - \ref CANFD_IE_EWE_Msk      : Warning Status Interrupt
 *                              - \ref CANFD_IE_EPE_Msk      : Error Passive Interrupt
 *                              - \ref CANFD_IE_ELOE_Msk     : Error Logging Overflow Interrupt
 *                              - \ref CANFD_IE_BEUE_Msk     : Bit Error Uncorrected Interrupt
 *                              - \ref CANFD_IE_BECE_Msk     : Bit Error Corrected Interrupt
 *                              - \ref CANFD_IE_DRXE_Msk     : Message stored to Dedicated Rx Buffer Interrupt
 *                              - \ref CANFD_IE_TOOE_Msk     : Timeout Occurred Interrupt
 *                              - \ref CANFD_IE_MRAFE_Msk    : Message RAM Access Failure Interrupt
 *                              - \ref CANFD_IE_TSWE_Msk     : Timestamp Wraparound Interrupt
 *                              - \ref CANFD_IE_TEFLE_Msk    : Tx Event FIFO Event Lost Interrupt
 *                              - \ref CANFD_IE_TEFFE_Msk    : Tx Event FIFO Full Interrupt
 *                              - \ref CANFD_IE_TEFWE_Msk    : Tx Event FIFO Watermark Reached Interrupt
 *                              - \ref CANFD_IE_TEFNE_Msk    : Tx Event FIFO New Entry Interrupt
 *                              - \ref CANFD_IE_TFEE_Msk     : Tx FIFO Empty Interrupt
 *                              - \ref CANFD_IE_TCFE_Msk     : Transmission Cancellation Finished Interrupt
 *                              - \ref CANFD_IE_TCE_Msk      : Transmission Completed Interrupt
 *                              - \ref CANFD_IE_HPME_Msk     : High Priority Message Interrupt
 *                              - \ref CANFD_IE_RF1LE_Msk    : Rx FIFO 1 Message Lost Interrupt
 *                              - \ref CANFD_IE_RF1FE_Msk    : Rx FIFO 1 Full Interrupt
 *                              - \ref CANFD_IE_RF1WE_Msk    : Rx FIFO 1 Watermark Reached Interrupt
 *                              - \ref CANFD_IE_RF1NE_Msk    : Rx FIFO 1 New Message Interrupt
 *                              - \ref CANFD_IE_RF0LE_Msk    : Rx FIFO 0 Message Lost Interrupt
 *                              - \ref CANFD_IE_RF0FE_Msk    : Rx FIFO 0 Full Interrupt
 *                              - \ref CANFD_IE_RF0WE_Msk    : Rx FIFO 0 Watermark Reached Interrupt
 *                              - \ref CANFD_IE_RF0NE_Msk    : Rx FIFO 0 New Message Interrupt
 *
 * @param[in]   u32TXBTIE        Enable Tx Buffer Transmission 0-31 Interrupt.
 * @param[in]   u32TXBCIE        Enable Tx Buffer Cancellation Finished 0-31 Interrupt.
 * @return      None.
 *
 * @details     This macro enable specified CAN FD interrupt.
 */
void CANFD_EnableInt(CANFD_T *psCanfd, uint32_t u32IntLine0, uint32_t u32IntLine1, uint32_t u32TXBTIE, uint32_t u32TXBCIE)
{

    /* eSPL patch 0031 (ERR_CL_M46X_092): IE enables a source, ILS selects its line (0 = line 0).
       The vendor code set only ILS for u32IntLine1 (source stayed disabled). Line 0 sources get
       their ILS bit cleared, line 1 sources set; a source in both masks ends on line 1 (as before). */
    if (u32IntLine0 != 0)
    {
        /*Setting the CANFD0_IRQ0 Interrupt*/
        psCanfd->ILS = CANFD_ReadReg(&psCanfd->ILS) & ~u32IntLine0;   /* eSPL patch 0031 */
        psCanfd->IE = CANFD_ReadReg(&psCanfd->IE) | u32IntLine0;      /* eSPL patch 0031 */
        /* Enable CAN FD specified interrupt */
        psCanfd->ILE = CANFD_ReadReg(&psCanfd->ILE) | CANFD_ILE_ENT0_Msk; /* eSPL patch 0031 */
    }

    if (u32IntLine1 != 0)
    {
        /*Setting the CANFD0_IRQ1 Interrupt*/
        psCanfd->ILS = CANFD_ReadReg(&psCanfd->ILS) | u32IntLine1;    /* eSPL patch 0031 */
        psCanfd->IE = CANFD_ReadReg(&psCanfd->IE) | u32IntLine1;      /* eSPL patch 0031: vendor never set IE for line 1 */
        /* Enable CAN FD specified interrupt */
        psCanfd->ILE = CANFD_ReadReg(&psCanfd->ILE) | CANFD_ILE_ENT1_Msk; /* eSPL patch 0031 */
    }

    /*Setting the Tx Buffer Transmission Interrupt Enable*/
    psCanfd->TXBTIE = CANFD_ReadReg(&psCanfd->TXBTIE) | u32TXBTIE;

    /*Tx Buffer Cancellation Finished Interrupt Enable*/
    psCanfd->TXBCIE = CANFD_ReadReg(&psCanfd->TXBCIE) | u32TXBCIE;
}


/**
 * @brief       Disables CAN FD interrupts according to provided mask .
 *
 * @param[in]   psCanfd          The pointer of the specified CAN FD module.
 * @param[in]   u32IntLine0      The Interrupt Line 0 type select.
 * @param[in]   u32IntLine1      The Interrupt Line 1 type select.
 *                              - \ref CANFD_IE_ARAE_Msk     : Access to Reserved Address Interrupt
 *                              - \ref CANFD_IE_PEDE_Msk     : Protocol Error in Data Phase Interrupt
 *                              - \ref CANFD_IE_PEAE_Msk     : Protocol Error in Arbitration Phase Interrupt
 *                              - \ref CANFD_IE_WDIE_Msk     : Watchdog Interrupt
 *                              - \ref CANFD_IE_BOE_Msk      : Bus_Off Status Interrupt
 *                              - \ref CANFD_IE_EWE_Msk      : Warning Status Interrupt
 *                              - \ref CANFD_IE_EPE_Msk      : Error Passive Interrupt
 *                              - \ref CANFD_IE_ELOE_Msk     : Error Logging Overflow Interrupt
 *                              - \ref CANFD_IE_BEUE_Msk     : Bit Error Uncorrected Interrupt
 *                              - \ref CANFD_IE_BECE_Msk     : Bit Error Corrected Interrupt
 *                              - \ref CANFD_IE_DRXE_Msk     : Message stored to Dedicated Rx Buffer Interrupt
 *                              - \ref CANFD_IE_TOOE_Msk     : Timeout Occurred Interrupt
 *                              - \ref CANFD_IE_MRAFE_Msk    : Message RAM Access Failure Interrupt
 *                              - \ref CANFD_IE_TSWE_Msk     : Timestamp Wraparound Interrupt
 *                              - \ref CANFD_IE_TEFLE_Msk    : Tx Event FIFO Event Lost Interrupt
 *                              - \ref CANFD_IE_TEFFE_Msk    : Tx Event FIFO Full Interrupt
 *                              - \ref CANFD_IE_TEFWE_Msk    : Tx Event FIFO Watermark Reached Interrupt
 *                              - \ref CANFD_IE_TEFNE_Msk    : Tx Event FIFO New Entry Interrupt
 *                              - \ref CANFD_IE_TFEE_Msk     : Tx FIFO Empty Interrupt
 *                              - \ref CANFD_IE_TCFE_Msk     : Transmission Cancellation Finished Interrupt
 *                              - \ref CANFD_IE_TCE_Msk      : Transmission Completed Interrupt
 *                              - \ref CANFD_IE_HPME_Msk     : High Priority Message Interrupt
 *                              - \ref CANFD_IE_RF1LE_Msk    : Rx FIFO 1 Message Lost Interrupt
 *                              - \ref CANFD_IE_RF1FE_Msk    : Rx FIFO 1 Full Interrupt
 *                              - \ref CANFD_IE_RF1WE_Msk    : Rx FIFO 1 Watermark Reached Interrupt
 *                              - \ref CANFD_IE_RF1NE_Msk    : Rx FIFO 1 New Message Interrupt
 *                              - \ref CANFD_IE_RF0LE_Msk    : Rx FIFO 0 Message Lost Interrupt
 *                              - \ref CANFD_IE_RF0FE_Msk    : Rx FIFO 0 Full Interrupt
 *                              - \ref CANFD_IE_RF0WE_Msk    : Rx FIFO 0 Watermark Reached Interrupt
 *                              - \ref CANFD_IE_RF0NE_Msk    : Rx FIFO 0 New Message Interrupt
 *
 * @param[in]   u32TXBTIE        Disable Tx Buffer Transmission 0-31 Interrupt.
 * @param[in]   u32TXBCIE        Disable Tx Buffer Cancellation Finished 0-31 Interrupt.
 * @return      None.
 *
 * @details     This macro disable specified CAN FD interrupt.
 */
void CANFD_DisableInt(CANFD_T *psCanfd, uint32_t u32IntLine0, uint32_t u32IntLine1, uint32_t u32TXBTIE, uint32_t u32TXBCIE)
{
    uint32_t u32Ie, u32Ils;   /* eSPL patch 0031 */

    /* eSPL patch 0031 (ERR_CL_M46X_092): both masks disable their sources (clear IE). A line is
       switched off (ENTx) only when no enabled source is left on it. The vendor code moved line 1
       sources to line 0 (still enabled) and switched off all of line 0 for one source. */
    u32Ie = CANFD_ReadReg(&psCanfd->IE) & ~(u32IntLine0 | u32IntLine1);   /* eSPL patch 0031 */
    psCanfd->IE = u32Ie;                                  /* eSPL patch 0031 */
    u32Ils = CANFD_ReadReg(&psCanfd->ILS);                               /* eSPL patch 0031 */
    if ((u32IntLine0 != 0) && ((u32Ie & ~u32Ils) == 0UL)) /* eSPL patch 0031 */
    {
        /* Disable CAN FD specified interrupt */
        psCanfd->ILE = CANFD_ReadReg(&psCanfd->ILE) & ~CANFD_ILE_ENT0_Msk; /* eSPL patch 0031 */
    }

    if ((u32IntLine1 != 0) && ((u32Ie & u32Ils) == 0UL))  /* eSPL patch 0031 */
    {
        /* Disable CAN FD specified interrupt */
        psCanfd->ILE = CANFD_ReadReg(&psCanfd->ILE) & ~CANFD_ILE_ENT1_Msk; /* eSPL patch 0031 */
    }

    /*Setting the Tx Buffer Transmission Interrupt Disable*/
    psCanfd->TXBTIE = CANFD_ReadReg(&psCanfd->TXBTIE) & ~u32TXBTIE;

    /*Tx Buffer Cancellation Finished Interrupt Disable*/
    psCanfd->TXBCIE = CANFD_ReadReg(&psCanfd->TXBCIE) & ~u32TXBCIE;
}


/**
 * @brief       Copy Tx Message to  TX buffer and Request transmission.
 *
 * @param[in]   psCanfd         The pointer to CAN FD module base address.
 * @param[in]   u32TxBufIdx     The Message Buffer index.
 * @param[in]   psTxMsg         Message to be copied.
 *
 * @return      number of tx requests set: 0= Tx Message Buffer is currently in use.
 *                                         1= Write Tx Message Buffer Successfully.
 *
 * @details     Copy Tx Message to FIFO/Queue TX buffer and Request transmission.
 */
uint32_t CANFD_TransmitTxMsg(CANFD_T *psCanfd, uint32_t u32TxBufIdx, CANFD_FD_MSG_T *psTxMsg)
{
    uint32_t u32Success = 0;
    uint32_t u32TimeOutCnt = CANFD_TIMEOUT;

    /* write the message to the message buffer */
    u32Success = CANFD_TransmitDMsg(psCanfd, u32TxBufIdx, psTxMsg);

    if (u32Success == 1)
    {
        /* wait for completion */
        /* eSPL patch 0031 (ERR_CL_M46X_090): wait until the frame was sent (TXBTO) or the request
           ended without sending it (cancellation finished TXBCF, bus off). The vendor loop waited
           for TXBRP to become set (request pending): "sent" before sending, and a time-out when
           the frame went out before the first poll. TXBAR clears TXBTO / TXBCF of the buffer. */
        /* eSPL patch 0062 (ERR_CL_M46X_215): bus-off is seen as CCCR.INIT (the controller sets INIT
           when it enters bus-off); reading PSR clears LEC / DLEC and PXE / RFDF / RBRS / RESI, so the
           error code of the failed attempt was lost for the caller. A time-out or bus-off cancels the
           request (TXBCR): the vendor left it pending, the controller kept retrying and the buffer
           stayed busy for every later call. */
        uint32_t u32Bit = (1UL << u32TxBufIdx);   /* eSPL patch 0031 */
        while ((psCanfd->TXBTO & u32Bit) == 0UL)   /* eSPL patch 0031 */
        {
            if ((psCanfd->TXBCF & u32Bit) != 0UL)  /* eSPL patch 0062: cancelled, nothing pending */
            {                                     /* eSPL patch 0031 */
                u32Success = 0;                   /* eSPL patch 0031 */
                break;                            /* eSPL patch 0031 */
            }                                     /* eSPL patch 0031 */
            if (((psCanfd->CCCR & CANFD_CCCR_INIT_Msk) != 0UL) || (--u32TimeOutCnt == 0))   /* eSPL patch 0062 */
            {
                psCanfd->TXBCR = u32Bit;          /* eSPL patch 0062: cancel the pending request */
                u32Success = 0;
                break;
            }

        }
    }

    return u32Success;
}


/**
 * @brief       Writes a Tx Message to Transmit Message Buffer.
 *
 * @param[in]   psCanfd        The pointer of the specified CAN FD module.
 * @param[in]   u32TxBufIdx    The Message Buffer index.
 * @param[in]   psTxMsg        Pointer to CAN FD message frame to be sent.
 *
 * @return      1  Write Tx Message Buffer Successfully.
 *              0  Tx Message Buffer is currently in use.
 *
 * @details     This function writes a CANFD Message to the specified Transmit Message Buffer
 *              and changes the Message Buffer state to start CANFD Message transmit. After
 *              that the function returns immediately.
 */
uint32_t CANFD_TransmitDMsg(CANFD_T *psCanfd, uint32_t u32TxBufIdx, CANFD_FD_MSG_T *psTxMsg)
{
    CANFD_BUF_T *psTxBuffer;
    uint32_t u32Idx = 0, u32Success = 1;
    uint32_t u32Bytes, u32Word, u32B;   /* eSPL patch 0055 */
    uint32_t u32Txbc;   /* eSPL patch 0031 */

    if (u32TxBufIdx >= CANFD_MAX_TX_BUF_ELEMS) return 0;

    /* eSPL patch 0031 (ERR_CL_M46X_091): the index must lie in the configured Tx buffers
       (dedicated NDTB + FIFO/queue TFQS), otherwise the element is written into the Rx area of
       the message RAM; the length must fit the frame format (8 classic, 64 FD) */
    u32Txbc = CANFD_ReadReg(&psCanfd->TXBC);   /* eSPL patch 0031 */
    if (u32TxBufIdx >= (((u32Txbc & CANFD_TXBC_NDTB_Msk) >> CANFD_TXBC_NDTB_Pos) + ((u32Txbc & CANFD_TXBC_TFQS_Msk) >> CANFD_TXBC_TFQS_Pos)))   /* eSPL patch 0031 */
        return 0;                                                                                  /* eSPL patch 0031 */
    if (psTxMsg->u32DLC > (psTxMsg->bFDFormat ? CANFD_MAX_MESSAGE_BYTES : 8UL))                  /* eSPL patch 0031 */
        return 0;                                                                                  /* eSPL patch 0031 */

    /* transmission is pending in this message buffer */
    if (CANFD_ReadReg(&(psCanfd->TXBRP)) & (1UL << u32TxBufIdx)) return 0;

    /*Get the TX Buffer Start Address in the RAM*/
    psTxBuffer = (CANFD_BUF_T *)(CANFD_SRAM_BASE_ADDR(psCanfd) + (u32Txbc & 0xFFFF) + (u32TxBufIdx * sizeof(CANFD_BUF_T)));   /* eSPL patch 0062 (ERR_CL_M46X_218): TXBC read once */

    if (psTxMsg->eIdType == eCANFD_XID)
    {
        psTxBuffer->u32Id = TX_BUFFER_T0_ELEM_XTD_Msk | (psTxMsg->u32Id & 0x1FFFFFFF);
    }
    else
    {
        psTxBuffer->u32Id = (psTxMsg->u32Id & 0x7FF) << 18;
    }

    /* ESI bit in CAN FD format transmitted recessive */
    if (psTxMsg->bErrStaInd == 1)
    {
        psTxBuffer->u32Id |= TX_BUFFER_T0_ELEM_ESI_Msk;
    }

    if (psTxMsg->eFrmType == eCANFD_REMOTE_FRM)
    {
        psTxBuffer->u32Id |= TX_BUFFER_T0_ELEM_RTR_Msk;
    }

    psTxBuffer->u32Config = (CANFD_EncodeDLC(psTxMsg->u32DLC) << TX_BUFFER_T1_ELEM_DLC_Pos);

    if (psTxMsg->bFDFormat)
        psTxBuffer->u32Config |= TX_BUFFER_T1_ELEM_FDF_Msk;

    if (psTxMsg->bBitRateSwitch)
        psTxBuffer->u32Config |= TX_BUFFER_T1_ELEM_BRS_Msk;

    if (psTxMsg->bEvntFifoCon)
    {
        psTxBuffer->u32Config = (psTxBuffer->u32Config & (~TX_BUFFER_T1_ELEM_MM1_Msk));
        psTxBuffer->u32Config |= (psTxMsg->u8MsgMarker << TX_BUFFER_T1_ELEM_MM1_Pos);
        psTxBuffer->u32Config |= TX_BUFFER_T1_ELEM_EFC_Msk;
    }
    if (psTxMsg->bTimestampCaptured)
    {
        psTxBuffer->u32Config |= TX_BUFFER_T1_ELEM_TSCE_Msk;
    }

    /* eSPL patch 0055 (ERR_CL_M46X_162): the controller sends the DLC size (33 bytes -> 48); the vendor loop wrote
       only ceil(u32DLC / 4) words, so the rest of the element kept the previous frame. Every word up to the DLC
       size is written; bytes from u32DLC on get CANFD_PADDING_BYTE (also the caller's bytes after the length). */
    u32Bytes = CANFD_DecodeDLC(CANFD_EncodeDLC((uint8_t)psTxMsg->u32DLC));   /* eSPL patch 0055 */
    for (u32Idx = 0; u32Idx < (u32Bytes + 3U) / 4U; u32Idx++)                 /* eSPL patch 0055 */
    {
        /* eSPL patch 0062 (ERR_CL_M46X_218): a word wholly past u32DLC is padding only; the caller's
           (possibly uninitialised) word is not read */
        u32Word = ((u32Idx * 4U) < psTxMsg->u32DLC) ? psTxMsg->au32Data[u32Idx] : (0x01010101UL * (uint32_t)CANFD_PADDING_BYTE);   /* eSPL patch 0062 */
        for (u32B = 0; u32B < 4U; u32B++)                                    /* eSPL patch 0055 */
        {                                                                     /* eSPL patch 0055 */
            if ((u32Idx * 4U + u32B) >= psTxMsg->u32DLC)                     /* eSPL patch 0055 */
            {                                                                 /* eSPL patch 0055 */
                u32Word = (u32Word & ~(0xFFUL << (u32B * 8U))) | ((uint32_t)CANFD_PADDING_BYTE << (u32B * 8U));   /* eSPL patch 0055 */
            }                                                                 /* eSPL patch 0055 */
        }                                                                     /* eSPL patch 0055 */
        psTxBuffer->au32Data[u32Idx] = u32Word;                              /* eSPL patch 0055 */
    }

    /* eSPL patch 0031 (ERR_CL_M46X_091): no wait for bus idle (the controller arbitrates; on a
       loaded bus the vendor wait expired and the written frame was never requested); unsigned
       shift for index 31 */
    /* eSPL patch 0046 (ERR_CL_M46X_139): the element is written through a plain pointer; the barrier keeps
       the compiler (LTO) from moving those writes after the TXBAR request */
    __DMB();                                 /* eSPL patch 0046 */
    psCanfd->TXBAR = (1UL << u32TxBufIdx);   /* eSPL patch 0031 */

    return u32Success;
}


/**
 * @brief       Global Filter Configuration (GFC).
 *
 * @param[in]   psCanfd          The pointer to CAN FD module base address.
 * @param[in]   eNMStdFrm        Accept/Reject Non-Matching Standard(11-bits) Frames.
 * @param[in]   eEMExtFrm        Accept/Reject Non-Matching Extended(29-bits) Frames.
 * @param[in]   u32RejRmtStdFrm  Reject/Filter Remote Standard Frames.
 * @param[in]   u32RejRmtExtFrm  Reject/Filter Remote Extended Frames.
 *
 * @return      None.
 *
 * @details     Global Filter Configuration.
 */
void CANFD_SetGFC(CANFD_T *psCanfd, E_CANFD_ACC_NON_MATCH_FRM eNMStdFrm, E_CANFD_ACC_NON_MATCH_FRM eEMExtFrm, uint32_t u32RejRmtStdFrm, uint32_t u32RejRmtExtFrm)
{
    /* eSPL patch 0031 (ERR_CL_M46X_138): GFC is write protected (INIT and CCE). The vendor code
       wrote it in any mode; on a running node the write was ignored. Outside configuration mode
       the function now enters it (INIT read back, CCE), writes GFC and restores INIT / CCE: a
       running node leaves the bus for that time. If INIT never reads back (CAN clock off) GFC
       is not written. */
    uint32_t u32Cfg = CANFD_CCCR_INIT_Msk | CANFD_CCCR_CCE_Msk;   /* eSPL patch 0031 */
    uint32_t u32Cccr = psCanfd->CCCR;                             /* eSPL patch 0031 */

    if ((u32Cccr & u32Cfg) != u32Cfg)                             /* eSPL patch 0031 */
    {                                                             /* eSPL patch 0031 */
        psCanfd->CCCR = u32Cccr | CANFD_CCCR_INIT_Msk;            /* eSPL patch 0031 */
        if (CANFD_WaitInit(psCanfd) != CANFD_OK)                  /* eSPL patch 0031 */
            return;                                               /* eSPL patch 0031 */
        psCanfd->CCCR |= CANFD_CCCR_CCE_Msk;                      /* eSPL patch 0031 */
    }                                                             /* eSPL patch 0031 */
    psCanfd->GFC = (((uint32_t)eNMStdFrm << CANFD_GFC_ANFS_Pos) & CANFD_GFC_ANFS_Msk)   /* eSPL patch 0046 (ERR_CL_M46X_098): fields masked */
                   | (((uint32_t)eEMExtFrm << CANFD_GFC_ANFE_Pos) & CANFD_GFC_ANFE_Msk)   /* eSPL patch 0046 */
                   | ((u32RejRmtStdFrm << CANFD_GFC_RRFS_Pos) & CANFD_GFC_RRFS_Msk)       /* eSPL patch 0046 */
                   | ((u32RejRmtExtFrm << CANFD_GFC_RRFE_Pos) & CANFD_GFC_RRFE_Msk);      /* eSPL patch 0046 */
    if ((u32Cccr & u32Cfg) != u32Cfg)                             /* eSPL patch 0031: previous INIT / CCE back */
        psCanfd->CCCR = (psCanfd->CCCR & ~u32Cfg) | (u32Cccr & u32Cfg);   /* eSPL patch 0031 */
}


/**
 * @brief       Rx FIFO Configuration for RX_FIFO_0 and RX_FIFO_1.
 *
 * @param[in]   psCanfd          The pointer to CAN FD module base address.
 * @param[in]   u32RxFifoNum     0: RX FIFO_0, 1: RX_FIFO_1.
 * @param[in]   psRamConfig      Rx FIFO Size in number of configuration ram address.
 * @param[in]   psElemSize       Rx FIFO Size in number of Rx FIFO elements (element number (max. = 64)).
 * @param[in]   u32FifoWM        Watermark in number of Rx FIFO elements
 * @param[in]   eFifoSize        Maximum data field size that should be stored in this Rx FIFO
 *                               (configure BYTE64 if you are unsure, as this is the largest data field allowed in CAN FD)
 *
 * @return      None.
 *
 * @details     Rx FIFO Configuration for RX_FIFO_0 and RX_FIFO_1.
 */
static void CANFD_InitRxFifo(CANFD_T *psCanfd, uint32_t u32RxFifoNum, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize, uint32_t u32FifoWM, E_CANFD_DATA_FIELD_SIZE eFifoSize)
{
    uintptr_t u32Address;   /* eSPL patch 0062 (ERR_CL_M46X_223): full pointer width */
    uint32_t u32Size;

    /* ignore if index is too high */
    if (u32RxFifoNum >= CANFD_NUM_RX_FIFOS)return;   /* eSPL patch 0031 (ERR_CL_M46X_093): FIFO 0 / 1 only (vendor: > 2) */

    /* ignore if index is too high */
    if (psElemSize-> u32RxFifo0 > CANFD_MAX_RX_FIFO0_ELEMS) return;

    /* ignore if index is too high */
    if (psElemSize-> u32RxFifo1 > CANFD_MAX_RX_FIFO1_ELEMS) return;

    switch (u32RxFifoNum)
    {
    case 0:
        if (psElemSize-> u32RxFifo0)
        {
            /* set size of Rx FIFO 0, set offset, blocking mode */
            psCanfd->RXF0C = (psRamConfig->u32RXF0C_F0SA) | (psElemSize->u32RxFifo0 << CANFD_RXF0C_F0S_Pos)
                             | (u32FifoWM << CANFD_RXF0C_F0WM_Pos);
            psCanfd->RXESC = (psCanfd->RXESC & (~CANFD_RXESC_F0DS_Msk)) | (eFifoSize << CANFD_RXESC_F0DS_Pos);

            /*Get the RX FIFO 0 Start Address in the RAM*/
            u32Address = CANFD_SRAM_BASE_ADDR(psCanfd) + (psRamConfig->u32RXF0C_F0SA & CANFD_RXF0C_F0SA_Msk);
            u32Size = eFifoSize;

            if (u32Size < 5U)
            {
                u32Size += 4U;
            }
            else
            {
                u32Size = u32Size * 4U - 10U;
            }

            /*Clear the RX FIFO 0 Memory*/
            memset((uint32_t *)(u32Address), 0x00, (u32Size * 4 * psElemSize->u32RxFifo0));
        }
        else
        {
            psCanfd->RXF0C = 0;
        }

        break;

    case 1:
        if (psElemSize-> u32RxFifo1)
        {
            /* set size of Rx FIFO 1, set offset, blocking mode */
            psCanfd->RXF1C = (psRamConfig->u32RXF1C_F1SA) | (psElemSize->u32RxFifo1 << CANFD_RXF1C_F1S_Pos)
                             | (u32FifoWM << CANFD_RXF1C_F1WM_Pos);
            psCanfd->RXESC = (psCanfd->RXESC & (~CANFD_RXESC_F1DS_Msk)) | (eFifoSize << CANFD_RXESC_F1DS_Pos);

            /*Get the RX FIFO 1 Start Address in the RAM*/
            u32Address = CANFD_SRAM_BASE_ADDR(psCanfd) + (psRamConfig->u32RXF1C_F1SA & CANFD_RXF1C_F1SA_Msk);

            u32Size = eFifoSize;

            if (u32Size < 5U)
            {
                u32Size += 4U;
            }
            else
            {
                u32Size = u32Size * 4U - 10U;
            }

            /*Clear the RX FIFO 0 Memory*/
            memset((uint32_t *)(u32Address), 0x00, (u32Size * 4 * psElemSize->u32RxFifo1));
        }
        else
        {
            psCanfd->RXF1C = 0;
        }

        break;
    }
}


/**
 * @brief       Function configures the data structures used by a dedicated Rx Buffer.
 *
 * @param[in]   psCanfd          The pointer to CAN FD module base address.
 * @param[in]   psRamConfig      Tx buffer configuration ram address.
 * @param[in]   psElemSize       Tx buffer configuration element size.
 * @param[in]   eTxBufSize       Maximum data field size that should be stored in a dedicated Tx Buffer
 *                              (configure BYTE64 if you are unsure, as this is the largest data field allowed in CAN FD)largest data field allowed in CAN FD)
 *
 * @return      None.
 *
 * @details     Function configures the data structures used by a dedicated Rx Buffer.
 */
static void CANFD_InitTxDBuf(CANFD_T *psCanfd, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize, E_CANFD_DATA_FIELD_SIZE eTxBufSize)
{
    uintptr_t u32Address;   /* eSPL patch 0062 (ERR_CL_M46X_223): full pointer width */
    uint32_t u32Size;

    /*Setting the Tx Buffer Start Address*/
    psCanfd->TXBC = ((psElemSize->u32TxBuf & 0x3F) << CANFD_TXBC_NDTB_Pos) | (psRamConfig->u32TXBC_TBSA & CANFD_TXBC_TBSA_Msk);

    /*Get the TX Buffer Start Address in the RAM*/
    u32Address = CANFD_SRAM_BASE_ADDR(psCanfd) + (psRamConfig->u32TXBC_TBSA & CANFD_TXBC_TBSA_Msk);

    /*Setting the Tx Buffer Data Field Size*/
    psCanfd->TXESC = (psCanfd->TXESC & (~CANFD_TXESC_TBDS_Msk)) | (eTxBufSize <<  CANFD_TXESC_TBDS_Pos);

    /*Get the Buffer Data Field Size*/
    u32Size = eTxBufSize;

    if (u32Size < 5U)
    {
        u32Size += 4U;
    }
    else
    {
        u32Size = u32Size * 4U - 10U;
    }

    /*Clear the TX Buffer Memory*/
    memset((uint32_t *)(u32Address), 0x00, (u32Size * 4 * psElemSize->u32TxBuf));
}


/**
 * @brief       Function configures the data structures used by a dedicated Rx Buffer.
 *
 * @param[in]   psCanfd          The pointer to CAN FD module base address.
 * @param[in]   psRamConfig      Rx buffer configuration ram address.
 * @param[in]   psElemSize       Rx buffer configuration element size.
 * @param[in]   eRxBufSize       Maximum data field size that should be stored in a dedicated Rx Buffer
 *                              (configure BYTE64 if you are unsure, as this is the largest data field allowed in CAN FD)largest data field allowed in CAN FD)
 *
 * @return      None.
 *
 * @details     Function configures the data structures used by a dedicated Rx Buffer.
 */
static void CANFD_InitRxDBuf(CANFD_T *psCanfd, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize, E_CANFD_DATA_FIELD_SIZE eRxBufSize)
{
    uintptr_t u32Address;   /* eSPL patch 0062 (ERR_CL_M46X_223): full pointer width */
    uint32_t u32Size;

    /*Setting the Rx Buffer Start Address*/
    psCanfd->RXBC = (psRamConfig->u32RXBC_RBSA & CANFD_RXBC_RBSA_Msk);

    /*Get the RX Buffer Start Address in the RAM*/
    u32Address = CANFD_SRAM_BASE_ADDR(psCanfd) + (psRamConfig->u32RXBC_RBSA & CANFD_RXBC_RBSA_Msk);

    /*Setting the Rx Buffer Data Field Size*/
    psCanfd->RXESC = (psCanfd->RXESC & (~CANFD_RXESC_RBDS_Msk)) | (eRxBufSize <<  CANFD_RXESC_RBDS_Pos);
    /*Get the Buffer Data Field Size*/
    u32Size = eRxBufSize;

    if (u32Size < 5U)
    {
        u32Size += 4U;
    }
    else
    {
        u32Size = u32Size * 4U - 10U;
    }

    /*Clear the RX Buffer Memory*/
    memset((uint32_t *)(u32Address), 0x00, (u32Size * 4 * psElemSize->u32RxBuf));
}


/**
 * @brief       Configures the register SIDFC for the 11-bit Standard Message ID Filter elements.
 *
 * @param[in]   psCanfd           The pointer to CAN FD module base address.
 * @param[in]   psRamConfig       Standard ID filter configuration ram address
 * @param[in]   psElemSize        Standard ID filter configuration element size
 *
 * @return      None.
 *
 * @details     Function configures the data structures used by a dedicated Rx Buffer.
 */
static void CANFD_ConfigSIDFC(CANFD_T *psCanfd, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize)
{
    uintptr_t u32Address;   /* eSPL patch 0062 (ERR_CL_M46X_223): full pointer width */

    /*Setting the Filter List Standard Start Address and List Size  */
    psCanfd->SIDFC = ((psElemSize->u32SIDFC & 0xFF) << CANFD_SIDFC_LSS_Pos) | (psRamConfig->u32SIDFC_FLSSA & CANFD_SIDFC_FLSSA_Msk);

    /*Get the Filter List Standard Start Address in the RAM*/
    u32Address = CANFD_SRAM_BASE_ADDR(psCanfd) + (psRamConfig->u32SIDFC_FLSSA & CANFD_SIDFC_FLSSA_Msk);

    /*Clear the Filter List Memory*/
    memset((uint32_t *)(u32Address), 0x00, (psElemSize->u32SIDFC * sizeof(CANFD_STD_FILTER_T)));
}


/**
 * @brief       Configures the register XIDFC for the 29-bit Extended Message ID Filter elements.
 *
 * @param[in]   psCanfd           The pointer to CAN FD module base address.
 * @param[in]   psRamConfig       Extended ID filter configuration ram address
 * @param[in]   psElemSize        Extended ID filter configuration element size
 *
 * @return      None.
 *
 * @details     Configures the register XIDFC for the 29-bit Extended Message ID Filter elements.
 */
static void CANFD_ConfigXIDFC(CANFD_T *psCanfd, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize)
{
    uintptr_t u32Address;   /* eSPL patch 0062 (ERR_CL_M46X_223): full pointer width */

    /*Setting the Filter List Extended Start Address and List Size  */
    psCanfd->XIDFC = ((psElemSize->u32XIDFC & 0xFF) << CANFD_XIDFC_LSE_Pos) | (psRamConfig->u32XIDFC_FLESA & CANFD_XIDFC_FLESA_Msk);

    /*Get the Filter List Standard Start Address in the RAM*/
    u32Address = CANFD_SRAM_BASE_ADDR(psCanfd) + (psRamConfig->u32XIDFC_FLESA & CANFD_XIDFC_FLESA_Msk);

    /*Clear the Filter List Memory*/
    memset((uint32_t *)(u32Address), 0x00, (psElemSize->u32XIDFC * sizeof(CANFD_EXT_FILTER_T)));
}


/**
 * @brief       Writes a 11-bit Standard ID filter element in the Message RAM.
 *
 * @param[in]   psCanfd          The pointer to CAN FD module base address.
 * @param[in]   u32FltrIdx       Index at which the filter element should be written in the '11-bit Filter' section of Message RAM
 * @param[in]   u32Filter        Rx Individual filter value.
 *
 * @return      None.
 *
 * @details     Writes a 11-bit Standard ID filter element in the Message RAM.
 */
void CANFD_SetSIDFltr(CANFD_T *psCanfd, uint32_t u32FltrIdx, uint32_t u32Filter)
{
    CANFD_STD_FILTER_T *psFilter;

    /* ignore if index is too high */
    if (u32FltrIdx >= CANFD_MAX_11_BIT_FTR_ELEMS) return;
    /* eSPL patch 0031 (ERR_CL_M46X_093): only the configured list (SIDFC.LSS); an index above it
       overwrote the next region of the message RAM (Tx buffers). Ignored like the vendor limit. */
    if (u32FltrIdx >= ((CANFD_ReadReg(&psCanfd->SIDFC) & CANFD_SIDFC_LSS_Msk) >> CANFD_SIDFC_LSS_Pos)) return;   /* eSPL patch 0031 */

    /*Get the Filter List Configuration Address in the RAM*/
    psFilter = (CANFD_STD_FILTER_T *)(CANFD_SRAM_BASE_ADDR(psCanfd) + (psCanfd->SIDFC & CANFD_SIDFC_FLSSA_Msk) + (u32FltrIdx * sizeof(CANFD_STD_FILTER_T)));

    /*Wirted the Standard ID filter element to RAM */
    psFilter->VALUE = u32Filter;
}


/**
 * @brief       Writes a 29-bit extended id filter element in the Message RAM.
 *              Size of an Extended Id filter element is 2 words. So 2 words are written into the Message RAM for each filter element
 *
 * @param[in]   psCanfd         The pointer to CAN FD module base address.
 * @param[in]   u32FltrIdx      Index at which the filter element should be written in the '29-bit Filter' section of Message RAM.
 * @param[in]   u32FilterLow    Rx Individual filter low value.
 * @param[in]   u32FilterHigh   Rx Individual filter high value.
 *
 * @return      None.
 *
 * @details     Writes a 29-bit extended id filter element in the Message RAM.
 */
void CANFD_SetXIDFltr(CANFD_T *psCanfd, uint32_t u32FltrIdx, uint32_t u32FilterLow, uint32_t u32FilterHigh)
{
    CANFD_EXT_FILTER_T *psFilter;

    /* ignore if index is too high */
    if (u32FltrIdx >= CANFD_MAX_29_BIT_FTR_ELEMS) return;
    /* eSPL patch 0031 (ERR_CL_M46X_093): only the configured list (XIDFC.LSE) */
    if (u32FltrIdx >= ((CANFD_ReadReg(&psCanfd->XIDFC) & CANFD_XIDFC_LSE_Msk) >> CANFD_XIDFC_LSE_Pos)) return;   /* eSPL patch 0031 */

    /*Get the Filter List Configuration Address on RAM*/
    psFilter = (CANFD_EXT_FILTER_T *)(CANFD_SRAM_BASE_ADDR(psCanfd) + (psCanfd->XIDFC & CANFD_XIDFC_FLESA_Msk) + (u32FltrIdx * sizeof(CANFD_EXT_FILTER_T)));

    /*Wirted the Extended ID filter element to RAM */
    psFilter->LOWVALUE = u32FilterLow;
    psFilter->HIGHVALUE = u32FilterHigh;
}


/**
 * @brief       Reads a CAN FD Message from Receive Message Buffer.
 *
 * @param[in]   psCanfd     The pointer of the specified CAN FD module.
 * @param[in]   u8MbIdx     The CANFD Message Buffer index.
 * @param[in]   psMsgBuf    Pointer to CAN FD message frame structure for reception.
 *
 * @return       1:Rx Message Buffer is full and has been read successfully.
 *               0:Rx Message Buffer is empty.
 *
 * @details     This function reads a CAN message from a specified Receive Message Buffer.
 *              The function fills a receive CAN message frame structure with just received data
 *              and activates the Message Buffer again.The function returns immediately.
*/
uint32_t CANFD_ReadRxBufMsg(CANFD_T *psCanfd, uint8_t u8MbIdx, CANFD_FD_MSG_T *psMsgBuf)
{
    CANFD_BUF_T *psRxBuffer;
    uint32_t u32Success = 0;
    uint32_t newData = 0;

    if (u8MbIdx < CANFD_MAX_RX_BUF_ELEMS)
    {
        if (u8MbIdx < 32)
            newData = (CANFD_ReadReg(&psCanfd->NDAT1) >> u8MbIdx) & 1;
        else
            newData = (CANFD_ReadReg(&psCanfd->NDAT2) >> (u8MbIdx - 32)) & 1;

        /* new message is waiting to be read */
        if (newData)
        {
            /* get memory location of rx buffer */
            psRxBuffer = (CANFD_BUF_T *)(CANFD_SRAM_BASE_ADDR(psCanfd) + (CANFD_ReadReg(&psCanfd->RXBC) & 0xFFFF) + (u8MbIdx * sizeof(CANFD_BUF_T)));

            /* read the message */
            CANFD_CopyDBufToMsgBuf(psCanfd, psRxBuffer, psMsgBuf);
            psMsgBuf->sRxInfo.eRxBuf = eCANFD_RX_DBUF;      /* eSPL patch 0062 (ERR_CL_M46X_220): never filled by the vendor */
            psMsgBuf->sRxInfo.u32BufIdx = u8MbIdx;          /* eSPL patch 0062 */

            /* clear 'new data' flag */
            __DMB();   /* eSPL patch 0046 (ERR_CL_M46X_139): element read complete before the buffer is released */
            if (u8MbIdx < 32)
                psCanfd->NDAT1 = (1UL << u8MbIdx);          /* eSPL patch 0010 (ERR_CL_M46X_089): W1C, own bit only */
            else
                psCanfd->NDAT2 = (1UL << (u8MbIdx - 32));   /* eSPL patch 0010 (ERR_CL_M46X_089) */

            u32Success = 1;
        }
    }

    return u32Success;
}


/**
 * @brief       Reads a CAN FD Message from Rx FIFO.
 *
 * @param[in]   psCanfd     The pointer of the specified CANFD module.
 * @param[in]   u8FifoIdx   Number of the FIFO, 0 or 1.
 * @param[in]   psMsgBuf    Pointer to CANFD message frame structure for reception.
 *
 * @return      1           Read Message from Rx FIFO successfully.
 *              2           Rx FIFO is already overflowed and has been read successfully
 *              0           Rx FIFO is not enabled.
 *
 * @details     This function reads a CAN message from the CANFD build-in Rx FIFO.
 */
uint32_t CANFD_ReadRxFifoMsg(CANFD_T *psCanfd, uint8_t u8FifoIdx, CANFD_FD_MSG_T *psMsgBuf)
{
    CANFD_BUF_T *pRxBuffer;
    uint8_t GetIndex;
    uint32_t u32Success = 0;
    __I  uint32_t *pRXFS;
    __IO uint32_t *pRXFC, *pRXFA;
    uint8_t msgLostBit;

    /* check for valid FIFO number */
    if (u8FifoIdx < CANFD_NUM_RX_FIFOS)
    {
        if (u8FifoIdx == 0)
        {
            pRXFS = &(psCanfd->RXF0S);
            pRXFC = &(psCanfd->RXF0C);
            pRXFA = &(psCanfd->RXF0A);
            msgLostBit = 3;
        }
        else
        {
            pRXFS = &(psCanfd->RXF1S);
            pRXFC = &(psCanfd->RXF1C);
            pRXFA = &(psCanfd->RXF1A);
            msgLostBit = 7;
        }

        /* eSPL patch 0062 (ERR_CL_M46X_218): RXFS read once; fill level, get index and the lost flag
           come from one snapshot. The vendor read it again after the acknowledge, where an empty FIFO
           reads 0 and CANFD_ReadReg repeated the read 48 times. RFL stays set until IR.RFxL is cleared. */
        uint32_t u32Rxfs = CANFD_ReadReg(pRXFS);   /* eSPL patch 0062 */
        /* if FIFO is not empty */
        if ((u32Rxfs & 0x7F) > 0)                  /* eSPL patch 0062 */
        {
            GetIndex = (uint8_t)((u32Rxfs >> 8) & 0x3F);   /* eSPL patch 0062 */
            pRxBuffer = (CANFD_BUF_T *)(CANFD_SRAM_BASE_ADDR(psCanfd) + (CANFD_ReadReg(pRXFC) & 0xFFFF) + (GetIndex * sizeof(CANFD_BUF_T)));

            CANFD_CopyRxFifoToMsgBuf(psCanfd, pRxBuffer, psMsgBuf);
            psMsgBuf->sRxInfo.eRxBuf = (u8FifoIdx == 0U) ? eCANFD_RX_FIFO_0 : eCANFD_RX_FIFO_1;   /* eSPL patch 0062 (ERR_CL_M46X_220) */
            psMsgBuf->sRxInfo.u32BufIdx = GetIndex;                                                 /* eSPL patch 0062 */

            /* we got the message */
            __DMB();   /* eSPL patch 0046 (ERR_CL_M46X_139): element read complete before the acknowledge */
            *pRXFA = GetIndex;

            /* check for overflow */
            if (u32Rxfs & CANFD_RXFS_RFL)          /* eSPL patch 0062 */
            {
                /* clear overflow flag */
                psCanfd->IR = (1UL << msgLostBit);
                u32Success = 2;
            }
            else
            {
                u32Success = 1;
            }
        }
    }

    return u32Success;
}


/**
 * @brief       Copies a message from a dedicated Rx buffer into a message buffer.
 *
 * @param[in]   psRxBuf         Buffer to read from.
 * @param[in]   psMsgBuf        Location to store read message.
 *
 * @return      None.
 *
 * @details     Copies a message from a dedicated Rx buffer into a message buffer.
 */
void CANFD_CopyDBufToMsgBuf(CANFD_T *psCanfd, CANFD_BUF_T *psRxBuf, CANFD_FD_MSG_T *psMsgBuf)
{
    uint32_t u32Idx;

    if (psRxBuf->u32Id & RX_BUFFER_AND_FIFO_R0_ELEM_ESI_Msk)
        psMsgBuf->bErrStaInd = TRUE;
    else
        psMsgBuf->bErrStaInd = FALSE;

    /* if 29-bit ID */
    if (psRxBuf->u32Id & RX_BUFFER_AND_FIFO_R0_ELEM_XTD_Msk)
    {
        psMsgBuf->u32Id = (psRxBuf->u32Id & RX_BUFFER_AND_FIFO_R0_ELEM_ID_Msk);
        psMsgBuf->eIdType = eCANFD_XID;
    }
    /* if 11-bit ID */
    else
    {
        psMsgBuf->u32Id = (psRxBuf->u32Id  >> 18) & 0x7FF;
        psMsgBuf->eIdType = eCANFD_SID;
    }

    if (psRxBuf->u32Id  & RX_BUFFER_AND_FIFO_R0_ELEM_RTR_Msk)
        psMsgBuf->eFrmType = eCANFD_REMOTE_FRM;
    else
        psMsgBuf->eFrmType = eCANFD_DATA_FRM;

    /* eSPL patch 0031 (ERR_CL_M46X_094): vendor set bNonMatchingFrame TRUE in both branches and
       left u8FilterIndex stale for non-matching frames (FIDX not valid then: 0) */
    if (psRxBuf->u32Config & RX_BUFFER_AND_FIFO_R1_ELEM_ANMF_Msk)
    {
        psMsgBuf->bNonMatchingFrame = TRUE;
        psMsgBuf->u8FilterIndex = 0U;          /* eSPL patch 0031 */
    }
    else
    {
        psMsgBuf->bNonMatchingFrame = FALSE;   /* eSPL patch 0031 */
        psMsgBuf->u8FilterIndex = ((psRxBuf->u32Config & RX_BUFFER_AND_FIFO_R1_ELEM_FIDX_Msk) >> RX_BUFFER_AND_FIFO_R1_ELEM_FIDX_Pos);
    }

    if (psRxBuf->u32Config &  RX_BUFFER_AND_FIFO_R1_ELEM_FDF_Msk)
        psMsgBuf->bFDFormat = TRUE;
    else
        psMsgBuf->bFDFormat = FALSE;

    if (psRxBuf->u32Config &  RX_BUFFER_AND_FIFO_R1_ELEM_BRS_Msk)
        psMsgBuf->bBitRateSwitch = TRUE;
    else
        psMsgBuf->bBitRateSwitch = FALSE;

    if (psCanfd->TSCC & CANFD_TSCC_TSS_Msk)
    {
        psMsgBuf->bTimestampCaptured = TRUE;   /* eSPL patch 0031 (ERR_CL_M46X_094): vendor FALSE when captured */
        psMsgBuf->u16RxTimestamp = (psRxBuf->u32Config & RX_BUFFER_AND_FIFO_R1_ELEM_RXTS_Msk);
    }
    else                                       /* eSPL patch 0031 */
    {                                          /* eSPL patch 0031 */
        psMsgBuf->bTimestampCaptured = FALSE;  /* eSPL patch 0031 */
        psMsgBuf->u16RxTimestamp = 0U;         /* eSPL patch 0031 */
    }                                          /* eSPL patch 0031 */

    psMsgBuf->u32DLC = CANFD_DecodeDLC((psRxBuf->u32Config & RX_BUFFER_AND_FIFO_R1_ELEM_DLC_Msk) >> RX_BUFFER_AND_FIFO_R1_ELEM_DLC_Pos);
    /* eSPL patch 0031 (ERR_CL_M46X_094): classic frame (FDF = 0) with DLC 9..15 carries 8 bytes;
       the vendor decoded 12..64 and copied stale message RAM bytes */
    if ((psMsgBuf->bFDFormat == FALSE) && (psMsgBuf->u32DLC > 8U))   /* eSPL patch 0031 */
        psMsgBuf->u32DLC = 8U;                                        /* eSPL patch 0031 */

    for (u32Idx = 0 ; u32Idx < psMsgBuf->u32DLC ; u32Idx++)
    {
        psMsgBuf->au8Data[u32Idx] = psRxBuf->au8Data[u32Idx];
    }
}


/**
 * @brief       Get Rx FIFO water level.
 *
 * @param[in]   psCanfd         The pointer to CANFD module base address.
 * @param[in]   u32RxFifoNum    0: RX FIFO_0, 1: RX_FIFO_1
 *
 * @return      Rx FIFO water level.
 *
 * @details     Get Rx FIFO water level.
 */
uint32_t CANFD_GetRxFifoWaterLvl(CANFD_T *psCanfd, uint32_t u32RxFifoNum)
{
    uint32_t u32WaterLevel = 0;

    if (u32RxFifoNum == 0)
        u32WaterLevel = ((CANFD_ReadReg(&psCanfd->RXF0C) & CANFD_RXF0C_F0WM_Msk) >> CANFD_RXF0C_F0WM_Pos);
    else if (u32RxFifoNum == 1)   /* eSPL patch 0062 (ERR_CL_M46X_221): 2 and above answer 0 (vendor: FIFO 1) */
        u32WaterLevel = ((CANFD_ReadReg(&psCanfd->RXF1C) & CANFD_RXF1C_F1WM_Msk) >> CANFD_RXF1C_F1WM_Pos);

    return u32WaterLevel;
}


/**
 * @brief       Copies messages from FIFO into a message buffert.
 *
 * @param[in]   psCanfd         The pointer to CANFD module base address.
 * @param[in]   psRxBuf         Buffer to read from.
 * @param[in]   psMsgBuf        Location to store read message.
 *
 * @return      None.
 *
 * @details      Copies messages from FIFO into a message buffert.
 */
void CANFD_CopyRxFifoToMsgBuf(CANFD_T *psCanfd, CANFD_BUF_T *psRxBuf, CANFD_FD_MSG_T *psMsgBuf)
{
    /*Copies a message from a dedicated Rx FIFO into a message buffer*/
    CANFD_CopyDBufToMsgBuf(psCanfd, psRxBuf, psMsgBuf);
}


/**
 * @brief       Cancel a Tx buffer transmission request.
 *
 * @param[in]   psCanfd         The pointer to CANFD module base address.
 * @param[in]   u32TxBufIdx     Tx buffer index number
 *
 * @return      None.
 *
 * @details     Cancel a Tx buffer transmission request.
 */
void CANFD_TxBufCancelReq(CANFD_T *psCanfd, uint32_t u32TxBufIdx)
{
    if (u32TxBufIdx >= 32UL) return;   /* eSPL patch 0046 (ERR_CL_M46X_098): 32 Tx buffers, shift by 32 undefined */
    /* eSPL patch 0062 (ERR_CL_M46X_217): writing 0 to TXBCR has no effect; the vendor read-modify-write
       wrote back bits of cancellations that finished in between and cancelled a new request of
       that buffer */
    psCanfd->TXBCR = (0x1ul << u32TxBufIdx);   /* eSPL patch 0062 */
}


/**
 * @brief       Checks if a Tx buffer cancellation request has been finished or not.
 *
 * @param[in]   psCanfd         The pointer to CAN FD module base address.
 * @param[in]   u32TxBufIdx     Tx buffer index number
 *
 * @return      0: no cancellation request pending (finished, or never requested).
 *              1: cancellation request still pending.
 *
 * @details     Checks if a Tx buffer cancellation request has been finished or not.
 *              eSPL patch 0062 (ERR_CL_M46X_217): the vendor text said 1 = "cancellation fail"; TXBCR = 1
 *              means pending. Whether the frame was cancelled or went out before the cancellation
 *              is answered by TXBCF (CANFD_IR / register) and CANFD_IsTxBufTransmitOccur (TXBTO).
 *              An index of 32 or more answers 0 (no request can be pending for it).
 */
uint32_t CANFD_IsTxBufCancelFin(CANFD_T *psCanfd, uint32_t u32TxBufIdx)
{
    if (u32TxBufIdx >= 32UL) return 0UL;   /* eSPL patch 0046 (ERR_CL_M46X_098) */
    /* wait for completion */
    return ((psCanfd->TXBCR >> u32TxBufIdx) & 0x1UL);   /* eSPL patch 0062: plain read, 0 is the normal answer (no 48 reads) */
}


/**
 * @brief       Checks if a Tx buffer transmission has occurred or not.
 *
 * @param[in]   psCanfd         The pointer to CAN FD module base address.
 * @param[in]   u32TxBufIdx     Tx buffer index number
 *
 * @return     0: No transmission occurred.
 *             1: Transmission occurred
 *
 * @details     Checks if a Tx buffer transmission has occurred or not.
 */
uint32_t CANFD_IsTxBufTransmitOccur(CANFD_T *psCanfd, uint32_t u32TxBufIdx)
{
    if (u32TxBufIdx >= 32UL) return 0UL;   /* eSPL patch 0046 (ERR_CL_M46X_098) */
    return ((CANFD_ReadReg(&psCanfd->TXBTO) & (0x1ul << u32TxBufIdx)) >> u32TxBufIdx);
}


/**
 * @brief       Init Tx event fifo
 *
 * @param[in]   psCanfd          The pointer to CAN FD module base address.
 * @param[in]   psRamConfig      Tx Event Fifo configuration ram address.
 * @param[in]   psElemSize       Tx Event Fifo configuration element size
 * @param[in]   u32FifoWaterLvl  FIFO water level
 *
 * @return      None.
 *
 * @details     Init Tx event fifo.
 */
static void CANFD_InitTxEvntFifo(CANFD_T *psCanfd, CANFD_RAM_PART_T *psRamConfig, CANFD_ELEM_SIZE_T *psElemSize, uint32_t u32FifoWaterLvl)
{
    /* Set TX Event FIFO element size,watermark,start address. */
    psCanfd->TXEFC = (u32FifoWaterLvl << CANFD_TXEFC_EFWN_Pos) | (psElemSize->u32TxEventFifo << CANFD_TXEFC_EFS_Pos)
                     | (psRamConfig->u32TXEFC_EFSA & CANFD_TXEFC_EFSA_Msk);
}


/**
 * @brief       Get Tx event fifo water level
 *
 * @param[in]   psCanfd       The pointer to CANFD module base address.
 *
 * @return      Tx event fifo water level.
 *
 * @details     Get Tx event fifo water level.
 */
uint32_t CANFD_GetTxEvntFifoWaterLvl(CANFD_T *psCanfd)
{
    return ((CANFD_ReadReg(&psCanfd->TXEFC) & CANFD_TXEFC_EFWN_Msk) >> CANFD_TXEFC_EFWN_Pos);
}

/**
 * @brief       Read TX Event FIFO Massage
 *
 * @param[in]   psCanfd               The pointer to CAN FD module base address.
 * @param[in]   u8TxEvntIdx           Only range checked (below CANFD_MAX_TX_EVNT_FIFO_ELEMS); the element read
 *                                    is always the oldest one (TXEFS.EFGI) (eSPL patch 0062, ERR_CL_M46X_218)
 * @param[in]   psEventFifoMsgBuf     Tx Event Message struct
 *
 * @return      0: FIFO empty or u8TxEvntIdx out of range; 1: one element read; 2: one element read and
 *              an event was lost (TEFL, cleared).
 *
 * @details     Reads the oldest element of the Tx Event FIFO and acknowledges it.
 */

uint32_t CANFD_ReadTxFifoEventMsg(CANFD_T *psCanfd, uint8_t u8TxEvntIdx, CANFD_TX_EVNT_ELEM_T *psEventFifoMsgBuf)
{
    uint32_t u32Success = 0;

    /* check for valid FIFO number */
    if (u8TxEvntIdx < CANFD_MAX_TX_EVNT_FIFO_ELEMS)
    {
        /* eSPL patch 0062 (ERR_CL_M46X_218): TXEFS read once (fill level, get index, lost flag) */
        uint32_t u32Txefs = psCanfd->TXEFS;   /* eSPL patch 0062 */
        if (((u32Txefs >> CANFD_TXEFS_EFFL_Pos) & 0x3F) > 0)   /* eSPL patch 0062 */
        {
            uint8_t GetIndex;

            GetIndex = (uint8_t)((u32Txefs >> CANFD_TXEFS_EFGI_Pos) & 0x1F);   /* eSPL patch 0062 */
            CANFD_CopyTxEvntFifoToUsrBuf(psCanfd, GetIndex, psEventFifoMsgBuf);
            /* we got the message */
            __DMB();   /* eSPL patch 0046 (ERR_CL_M46X_139): element read complete before the acknowledge */
            psCanfd->TXEFA = GetIndex;

            /* check for overflow */
            if ((u32Txefs & CANFD_TXEFS_TEFL_Msk))   /* eSPL patch 0062 */
            {
                /* clear overflow flag */
                psCanfd->IR = CANFD_IR_TEFL_Msk;   /* eSPL patch 0010 (ERR_CL_M46X_088): W1C, the lost flag TEFL (vendor: RMW of TEFF) */
                u32Success = 2;
            }
            else
            {
                u32Success = 1;
            }
        }
    }

    return u32Success;
}

/**
 * @brief        Copy Event Elements from TX Event FIFO to user buffer
 *
 * @param[in]   psCanfd          The pointer to CAN FD module base address.
 * @param[in]   u32TxEvntNum     Tx Event FIFO number
 * @param[in]   psTxEvntElem     Tx Event Message struct
 *
 * @return      None.
 *
 * @details     Copy all Event Elements from TX Event FIFO to the Software Event List .
 */
void CANFD_CopyTxEvntFifoToUsrBuf(CANFD_T *psCanfd, uint32_t u32TxEvntNum, CANFD_TX_EVNT_ELEM_T *psTxEvntElem)
{
    uint32_t *pu32TxEvnt;

    /* eSPL patch 0062 (ERR_CL_M46X_218): public function, element number checked (vendor: any index read
       past the message RAM); out of range leaves *psTxEvntElem unchanged */
    if (u32TxEvntNum >= CANFD_MAX_TX_EVNT_FIFO_ELEMS)   /* eSPL patch 0062 */
        return;                                         /* eSPL patch 0062 */

    /*Get the Tx Event FIFO Address in the RAM*/
    pu32TxEvnt = (uint32_t *)(CANFD_SRAM_BASE_ADDR(psCanfd) + CANFD_GetTxEventFifoElementAddress(psCanfd, u32TxEvntNum));

    /*Get the Error State Indicator*/
    if ((pu32TxEvnt[0] & TX_FIFO_E0_EVENT_ESI_Msk) > 0)
        psTxEvntElem->bErrStaInd = TRUE; //Transmitting node is error passive
    else
        psTxEvntElem->bErrStaInd = FALSE;//Transmitting node is error active

    /*Get the Tx FIFO Identifier type and Identifier*/

    if ((pu32TxEvnt[0] & TX_FIFO_E0_EVENT_XTD_Msk) > 0)
    {
        psTxEvntElem->eIdType = eCANFD_XID;
        psTxEvntElem->u32Id = (pu32TxEvnt[0] & TX_FIFO_E0_EVENT_ID_Msk);// Extended ID
    }
    else
    {
        psTxEvntElem->eIdType = eCANFD_SID;
        psTxEvntElem->u32Id = (pu32TxEvnt[0] & TX_FIFO_E0_EVENT_ID_Msk) >> 18;// Standard ID
    }

    /*Get the Frame type*/
    if ((pu32TxEvnt[0] & TX_FIFO_E0_EVENT_RTR_Msk) > 0)
        psTxEvntElem->bRemote = TRUE; //Remote frame
    else
        psTxEvntElem->bRemote = FALSE; //Data frame

    /*Get the FD Format type*/
    if ((pu32TxEvnt[1] & TX_FIFO_E1_EVENT_FDF_Msk) > 0)   /* eSPL patch 0031 (ERR_CL_M46X_095): FDF is in E1 (vendor: E0, ID bits) */
        psTxEvntElem->bFDFormat = TRUE; //CAN FD frame format
    else
        psTxEvntElem->bFDFormat = FALSE; //Classical CAN frame format

    /*Get the Bit Rate Switch type*/
    if ((pu32TxEvnt[1] & TX_FIFO_E1_EVENT_BRS_Msk) > 0)   /* eSPL patch 0031 (ERR_CL_M46X_095): BRS is in E1 */
        psTxEvntElem->bBitRateSwitch = TRUE; //Frame transmitted with bit rate switching
    else
        psTxEvntElem->bBitRateSwitch = FALSE; //Frame transmitted without bit rate switching

    /*Get the Tx FIFO Data Length  */
    psTxEvntElem->u32DLC = CANFD_DecodeDLC((uint8_t)((pu32TxEvnt[1] & TX_FIFO_E1_EVENT_DLC_Msk) >> TX_FIFO_E1_EVENT_DLC_Pos));
    if ((psTxEvntElem->bFDFormat == FALSE) && (psTxEvntElem->u32DLC > 8U))   /* eSPL patch 0062: classic DLC 9..15 = 8 bytes (as 094) */
        psTxEvntElem->u32DLC = 8U;                                            /* eSPL patch 0062 */

    /*Get the Tx FIFO Timestamp  */
    psTxEvntElem->u32TxTs = (((pu32TxEvnt[1] & TX_FIFO_E1A_EVENT_TXTS_Msk) >> TX_FIFO_E1A_EVENT_TXTS_Pos));
    /*Get the Tx FIFO Message marker  */
    psTxEvntElem->u32MsgMarker = (((pu32TxEvnt[1] & TX_FIFO_E1_EVENT_MM_Msk) >> TX_FIFO_E1_EVENT_MM_Pos));
}


/**
 * @brief       Get CAN FD interrupts status.
 *
 * @param[in]   psCanfd         The pointer of the specified CAN FD module.
 * @param[in]   u32IntTypeFlag  Interrupt Type Flag, should be
 *                              - \ref CANFD_IR_ARA_Msk     : Access to Reserved Address interrupt Indicator
 *                              - \ref CANFD_IR_PED_Msk     : Protocol Error in Data Phase interrupt Indicator
 *                              - \ref CANFD_IR_PEA_Msk     : Protocol Error in Arbitration Phase interrupt Indicator
 *                              - \ref CANFD_IR_WDI_Msk     : Watchdog interrupt Indicator
 *                              - \ref CANFD_IR_BO_Msk      : Bus_Off Status interrupt Indicator
 *                              - \ref CANFD_IR_EW_Msk      : Warning Status interrupt Indicator
 *                              - \ref CANFD_IR_EP_Msk      : Error Passive interrupt Indicator
 *                              - \ref CANFD_IR_ELO_Msk     : Error Logging Overflow interrupt Indicator
 *                              - \ref CANFD_IR_DRX_Msk     : Message stored to Dedicated Rx Buffer interrupt Indicator
 *                              - \ref CANFD_IR_TOO_Msk     : Timeout Occurred interrupt Indicator
 *                              - \ref CANFD_IR_MRAF_Msk    : Message RAM Access Failure interrupt Indicator
 *                              - \ref CANFD_IR_TSW_Msk     : Timestamp Wraparound interrupt Indicator
 *                              - \ref CANFD_IR_TEFL_Msk    : Tx Event FIFO Event Lost interrupt Indicator
 *                              - \ref CANFD_IR_TEFF_Msk    : Tx Event FIFO Full Indicator
 *                              - \ref CANFD_IR_TEFW_Msk    : Tx Event FIFO Watermark Reached Interrupt Indicator
 *                              - \ref CANFD_IR_TEFN_Msk    : Tx Event FIFO New Entry Interrupt Indicator
 *                              - \ref CANFD_IR_TFE_Msk     : Tx FIFO Empty Interrupt Indicator
 *                              - \ref CANFD_IR_TCF_Msk     : Transmission Cancellation Finished Interrupt Indicator
 *                              - \ref CANFD_IR_TC_Msk      : Transmission Completed interrupt Indicator
 *                              - \ref CANFD_IR_HPM_Msk     : High Priority Message Interrupt Indicator
 *                              - \ref CANFD_IR_RF1L_Msk    : Rx FIFO 1 Message Lost Interrupt Indicator
 *                              - \ref CANFD_IR_RF1F_Msk    : Rx FIFO 1 Full Interrupt Indicator
 *                              - \ref CANFD_IR_RF1W_Msk    : Rx FIFO 1 Watermark Reached Interrupt Indicator
 *                              - \ref CANFD_IR_RF1N_Msk    : Rx FIFO 1 New Message Interrupt Indicator
 *                              - \ref CANFD_IR_RF0L_Msk    : Rx FIFO 0 Message Lost Interrupt Indicator
 *                              - \ref CANFD_IR_RF0F_Msk    : Rx FIFO 0 Full Interrupt Indicator
 *                              - \ref CANFD_IR_RF0W_Msk    : Rx FIFO 0 Watermark Reached Interrupt Indicator
 *                              - \ref CANFD_IR_RF0N_Msk    : Rx FIFO 0 New Message Interrupt Indicator
 *
 * @return      None.
 *
 * @details     This function gets all CAN FD interrupt status flags.
 */
uint32_t CANFD_GetStatusFlag(CANFD_T *psCanfd, uint32_t u32IntTypeFlag)
{
    return (CANFD_ReadReg(&psCanfd->IR) & u32IntTypeFlag);
}


/**
 * @brief       Clears the CAN FD module interrupt flags
 *
 * @param[in]   psCanfd           The pointer of the specified CANFD module.
 * @param[in]   u32InterruptFlag  The specified interrupt of CAN FD module
 *                               - \ref CANFD_IR_ARA_Msk     : Access to Reserved Address interrupt Indicator
 *                               - \ref CANFD_IR_PED_Msk     : Protocol Error in Data Phase interrupt Indicator
 *                               - \ref CANFD_IR_PEA_Msk     : Protocol Error in Arbitration Phase interrupt Indicator
 *                               - \ref CANFD_IR_WDI_Msk     : Watchdog interrupt Indicator
 *                               - \ref CANFD_IR_BO_Msk      : Bus_Off Status interrupt Indicator
 *                               - \ref CANFD_IR_EW_Msk      : Warning Status interrupt Indicator
 *                               - \ref CANFD_IR_EP_Msk      : Error Passive interrupt Indicator
 *                               - \ref CANFD_IR_ELO_Msk     : Error Logging Overflow interrupt Indicator
 *                               - \ref CANFD_IR_DRX_Msk     : Message stored to Dedicated Rx Buffer interrupt Indicator
 *                               - \ref CANFD_IR_TOO_Msk     : Timeout Occurred interrupt Indicator
 *                               - \ref CANFD_IR_MRAF_Msk    : Message RAM Access Failure interrupt Indicator
 *                               - \ref CANFD_IR_TSW_Msk     : Timestamp Wraparound interrupt Indicator
 *                               - \ref CANFD_IR_TEFL_Msk    : Tx Event FIFO Event Lost interrupt Indicator
 *                               - \ref CANFD_IR_TEFF_Msk    : Tx Event FIFO Full Indicator
 *                               - \ref CANFD_IR_TEFW_Msk    : Tx Event FIFO Watermark Reached Interrupt Indicator
 *                               - \ref CANFD_IR_TEFN_Msk    : Tx Event FIFO New Entry Interrupt Indicator
 *                               - \ref CANFD_IR_TFE_Msk     : Tx FIFO Empty Interrupt Indicator
 *                               - \ref CANFD_IR_TCF_Msk     : Transmission Cancellation Finished Interrupt Indicator
 *                               - \ref CANFD_IR_TC_Msk      : Transmission Completed interrupt Indicator
 *                               - \ref CANFD_IR_HPM_Msk     : High Priority Message Interrupt Indicator
 *                               - \ref CANFD_IR_RF1L_Msk    : Rx FIFO 1 Message Lost Interrupt Indicator
 *                               - \ref CANFD_IR_RF1F_Msk    : Rx FIFO 1 Full Interrupt Indicator
 *                               - \ref CANFD_IR_RF1W_Msk    : Rx FIFO 1 Watermark Reached Interrupt Indicator
 *                               - \ref CANFD_IR_RF1N_Msk    : Rx FIFO 1 New Message Interrupt Indicator
 *                               - \ref CANFD_IR_RF0L_Msk    : Rx FIFO 0 Message Lost Interrupt Indicator
 *                               - \ref CANFD_IR_RF0F_Msk    : Rx FIFO 0 Full Interrupt Indicator
 *                               - \ref CANFD_IR_RF0W_Msk    : Rx FIFO 0 Watermark Reached Interrupt Indicator
 *                               - \ref CANFD_IR_RF0N_Msk    : Rx FIFO 0 New Message Interrupt Indicator
 *
 * @return      None.
 *
 * @details     This function clears CAN FD interrupt status flags.
 */
void CANFD_ClearStatusFlag(CANFD_T *psCanfd, uint32_t u32InterruptFlag)
{
    /* Write 1 to clear status flag. */
    psCanfd->IR = u32InterruptFlag;   /* eSPL patch 0010 (ERR_CL_M46X_088): vendor RMW cleared every pending flag */
}


/**
 * @brief       Gets the CAN FD Bus Error Counter value.
 *
 * @param[in]   psCanfd        The pointer of the specified CAN FD module.
 * @param[in]   pu8TxErrBuf    TxErrBuf Buffer to store Tx Error Counter value.
 * @param[in]   pu8RxErrBuf    RxErrBuf Buffer to store Rx Error Counter value.
 *
 * @return      None.
 *
 * @details     This function gets the CAN FD Bus Error Counter value for both Tx and Rx direction.
 *              These values may be needed in the upper layer error handling.
 */
void CANFD_GetBusErrCount(CANFD_T *psCanfd, uint8_t *pu8TxErrBuf, uint8_t *pu8RxErrBuf)
{
    /* eSPL patch 0062 (ERR_CL_M46X_218): ECR read once and plainly: TEC and REC from one snapshot (the
       vendor read twice, a counter could change in between); a read clears ECR.CEL, now one read per
       call; an error-free bus (ECR = 0) no longer costs 2 x 48 reads in CANFD_ReadReg */
    uint32_t u32Ecr = psCanfd->ECR;   /* eSPL patch 0062 */

    if (pu8TxErrBuf)
    {
        *pu8TxErrBuf = (uint8_t)((u32Ecr & CANFD_ECR_TEC_Msk) >> CANFD_ECR_TEC_Pos);   /* eSPL patch 0031: mask, then shift */
    }

    if (pu8RxErrBuf)
    {
        /* eSPL patch 0031 (ERR_CL_M46X_095): REC_Msk is already shifted; the vendor shifted first
           and masked with bits 14:8, so REC was always 0 */
        *pu8RxErrBuf = (uint8_t)((u32Ecr & CANFD_ECR_REC_Msk) >> CANFD_ECR_REC_Pos);   /* eSPL patch 0031 */
    }
}


/**
 * @brief       CAN FD Run to the Normal Operation.
 *
 * @param[in]   psCanfd        The pointer of the specified CAN FD module.
 * @param[in]   u8Enable       TRUE or FALSE.
 *
 * @retval      CANFD_OK          CANFD operation OK.
 * @retval      CANFD_ERR_TIMEOUT CANFD operation abort due to timeout error.
 *
 * @details     This function is used to switch between the normal and initial modes.
 */
int32_t CANFD_RunToNormal(CANFD_T *psCanfd, uint8_t u8Enable)
{
    uint32_t u32TimeOutCnt = CANFD_TIMEOUT;

    if (u8Enable)
    {
        /* start operation */
        /* eSPL patch 0062 (ERR_CL_M46X_222): CSR cleared too; with a clock stop request left set the
           controller keeps INIT = 1 and the call always timed out */
        psCanfd->CCCR = CANFD_ReadReg(&psCanfd->CCCR) & ~(CANFD_CCCR_CCE_Msk | CANFD_CCCR_INIT_Msk | CANFD_CCCR_CSR_Msk);   /* eSPL patch 0062 */

        while (psCanfd->CCCR & CANFD_CCCR_INIT_Msk)
        {
            if (--u32TimeOutCnt == 0) return CANFD_ERR_TIMEOUT;
        }
    }
    else
    {
        /* init mode */
        psCanfd->CCCR = CANFD_ReadReg(&psCanfd->CCCR) | CANFD_CCCR_INIT_Msk;

        while (!(psCanfd->CCCR & CANFD_CCCR_INIT_Msk))
        {
            if (--u32TimeOutCnt == 0) return CANFD_ERR_TIMEOUT;
        }
    }

    return CANFD_OK;
}



/*@}*/ /* end of group CANFD_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group CANFD_Driver */

/*@}*/ /* end of group Standard_Driver */
