/* SDH driver, see Inc/m460_sdh.h and Docs/v0.1_SDH_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_sdh.h"
#include "m460_priv.h"

/* SRAM bank 0..2 of the 512 Kbyte parts (M467HJ, M467KJ); a part with less SRAM needs its own end
 * here, its DMA would stop with SDH_ERROR_DMA only */
#define SDH_SRAM_FIRST 0x20000000U
#define SDH_SRAM_END 0x20080000U

/* Triggers of SDH_CTL: they clear themselves; a 0 written to a running one upsets the controller
 * (TRM 6.31.7), so a command is written only while all of them read 0, and the reset writes them
 * back as they are. */
#define SDH_TRIGGERS                                                                               \
    (SDH_CTL_COEN_Msk | SDH_CTL_RIEN_Msk | SDH_CTL_DIEN_Msk | SDH_CTL_DOEN_Msk |                   \
     SDH_CTL_R2EN_Msk | SDH_CTL_CLK74OEN_Msk | SDH_CTL_CLK8OEN_Msk | SDH_CTL_CTLRST_Msk)
#define SDH_CTL_KEEP SDH_CTL_DBW_Msk
#define SDH_CTL_START (0x00010000U | SDH_MARK_CLOCKS) /* one line, one block */

/* SDNWR, clocks before the data of a write, matters in a command only and is 1 there (the reset
 * value). Else it holds the state of the host: it is the only field that the chip takes together
 * with CTLRST while a command runs; TOUT, DMASA, BLEN and BLKCNT are locked then (HW-066). */
#define SDH_MARK_NONE 0U                                     /* ready, no command */
#define SDH_MARK_COMMAND ((uint32_t)1U << SDH_CTL_SDNWR_Pos) /* until its end was seen */
#define SDH_MARK_CLOCKS ((uint32_t)2U << SDH_CTL_SDNWR_Pos)  /* reset: clocks first */
#define SDH_MARK(sdh) ((sdh)->CTL & SDH_CTL_SDNWR_Msk)

#define SDH_ERROR_FLAGS (SDH_INTSTS_CRCIF_Msk | SDH_INTSTS_RTOIF_Msk | SDH_INTSTS_DITOIF_Msk)
#define SDH_COMMAND_FLAGS (SDH_INTSTS_BLKDIF_Msk | SDH_ERROR_FLAGS)
#define SDH_WRITE_ACCEPTED ((uint32_t)2U << SDH_INTSTS_CRCSTS_Pos)

/* Bits 9 and 11 of SDH_INTEN are reserved and read 1 after reset: kept. */
#define SDH_INTEN_START (0x0A00U | SDH_INTEN_CDSRC_Msk)
#define SDH_INTEN_SOURCES                                                                          \
    (SDH_INTERRUPT_DATA | SDH_INTERRUPT_CRC | SDH_INTERRUPT_CARD |                                 \
     SDH_INTERRUPT_RESPONSE_TIMEOUT | SDH_INTERRUPT_DATA_TIMEOUT)

#define SDH_RESPONSE_NUMBER(resp0) (((resp0) >> 24) & 0x3FU)

static SPL_Status SDH_Check(const SDH_T *sdh)
{
    uint32_t clock;

    if (sdh == SDH0)
    {
        clock = CLK_AHBCLK0_SDH0CKEN_Msk;
    }
    else if (sdh == SDH1)
    {
        clock = CLK_AHBCLK0_SDH1CKEN_Msk;
    }
    else
    {
        return SPL_ERR_PARAM;
    }
    return ((CLK->AHBCLK0 & clock) != 0U) ? SPL_OK : SPL_ERR_STATE;
}

/* 1: a command, clocks, a reset or a memory transfer are not finished. */
static uint32_t SDH_IsRunning(const SDH_T *sdh)
{
    return (((sdh->CTL & SDH_TRIGGERS) != 0U) || ((sdh->GCTL & SDH_GCTL_GCTLRST_Msk) != 0U) ||
            ((sdh->DMACTL & (SDH_DMACTL_DMARST_Msk | SDH_DMACTL_DMABUSY_Msk)) != 0U))
               ? 1U
               : 0U;
}

/* 1: SDH_HostInit was good. SDEN alone: the chip clears DMAEN at a refused memory access (TRM
 * SDH_DMACTL), and then SDH_StepCommand and SDH_AbortCommand have to work. */
static uint32_t SDH_IsOn(const SDH_T *sdh)
{
    return ((sdh->GCTL & SDH_GCTL_SDEN_Msk) != 0U) ? 1U : 0U;
}

SPL_Status SDH_CommandStructInit(SDH_CommandTypeDef *command)
{
    SPL_REQUIRE(command != NULL, SPL_ERR_PARAM);
    command->argument = 0U;
    command->timeoutClocks = SDH_TOUT_TOUT_Msk & 0xFFFFFFU;
    command->buffer = NULL;
    command->blockSize = 512U;
    command->blockCount = 1U;
    command->command = 0U;
    command->response = SDH_RESPONSE_SHORT;
    command->data = SDH_DATA_NONE;
    command->answer[0] = 0U;
    command->answer[1] = 0U;
    command->answer[2] = 0U;
    command->answer[3] = 0U;
    command->errors = 0U;
    return SPL_OK;
}

static void SDH_ClearFlags(SDH_T *sdh)
{
    sdh->INTSTS = SDH_COMMAND_FLAGS;                                       /* write-1-to-clear */
    sdh->DMAINTSTS = SDH_DMAINTSTS_ABORTIF_Msk | SDH_DMAINTSTS_WEOTIF_Msk; /* write-1-to-clear */
    sdh->GINTSTS = SDH_GINTSTS_DTAIF_Msk;                                  /* write-1-to-clear */
    (void)sdh->INTSTS; /* read-back: the clear has reached the register (METHOD 1.7) */
}

SPL_Status SDH_HostInit(SDH_T *sdh)
{
    M460_REQUIRE_OK(SDH_Check(sdh));
    if (SDH_IsRunning(sdh) != 0U)
    {
        return SPL_BUSY;
    }
    sdh->INTEN = SDH_INTEN_START;
    sdh->DMAINTEN = 0U;
    sdh->GINTEN = 0U;
    sdh->GCTL = SDH_GCTL_SDEN_Msk;
    sdh->DMACTL = SDH_DMACTL_DMAEN_Msk;
    sdh->CTL = SDH_CTL_START;
    if ((sdh->CTL != SDH_CTL_START) || (sdh->GCTL != SDH_GCTL_SDEN_Msk) ||
        (sdh->DMACTL != SDH_DMACTL_DMAEN_Msk) || (sdh->INTEN != SDH_INTEN_START) ||
        (sdh->DMAINTEN != 0U) || (sdh->GINTEN != 0U))
    {
        sdh->DMACTL = 0U;
        sdh->GCTL = 0U; /* off: SDH_IsOn */
        return SPL_ERR_HW;
    }
    sdh->INTSTS = SDH_INTSTS_CDIF_Msk; /* write-1-to-clear */
    SDH_ClearFlags(sdh);
    return SPL_OK;
}

SPL_Status SDH_HostDisable(SDH_T *sdh)
{
    M460_REQUIRE_OK(SDH_Check(sdh));
    if (SDH_IsRunning(sdh) != 0U)
    {
        return SPL_BUSY;
    }
    sdh->INTEN = SDH_INTEN_START;
    sdh->DMAINTEN = 0U;
    sdh->GINTEN = 0U;
    sdh->INTSTS = SDH_INTSTS_CDIF_Msk; /* write-1-to-clear */
    SDH_ClearFlags(sdh);
    sdh->DMACTL = 0U;
    sdh->GCTL = 0U;
    return SPL_OK;
}

SPL_Status SDH_SetBusWidth(SDH_T *sdh, uint32_t lines)
{
    uint32_t control;

    M460_REQUIRE_OK(SDH_Check(sdh));
    if ((lines != 1U) && (lines != 4U))
    {
        return SPL_ERR_PARAM;
    }
    if (SDH_IsOn(sdh) == 0U)
    {
        return SPL_ERR_STATE;
    }
    if (SDH_IsRunning(sdh) != 0U)
    {
        return SPL_BUSY;
    }
    control = sdh->CTL & ~(uint32_t)SDH_CTL_DBW_Msk;
    sdh->CTL = control | ((lines == 4U) ? (uint32_t)SDH_CTL_DBW_Msk : 0U);
    return SPL_OK;
}

SPL_Status SDH_SendClocks(SDH_T *sdh, uint32_t clocks)
{
    uint32_t control;

    M460_REQUIRE_OK(SDH_Check(sdh));
    if ((clocks != 8U) && (clocks != 74U))
    {
        return SPL_ERR_PARAM;
    }
    if (SDH_IsOn(sdh) == 0U)
    {
        return SPL_ERR_STATE;
    }
    if (SDH_IsRunning(sdh) != 0U)
    {
        return SPL_BUSY;
    }
    control = sdh->CTL & ~SDH_TRIGGERS;
    if ((control & SDH_CTL_SDNWR_Msk) == SDH_MARK_CLOCKS)
    {
        control = (control & ~(uint32_t)SDH_CTL_SDNWR_Msk) | SDH_MARK_NONE;
    }
    sdh->CTL = control | ((clocks == 8U) ? SDH_CTL_CLK8OEN_Msk : SDH_CTL_CLK74OEN_Msk);
    return SPL_OK;
}

static SPL_Status SDH_CheckCommand(const SDH_CommandTypeDef *command)
{
    uint32_t bytes = (uint32_t)command->blockSize * command->blockCount;
    uint32_t start = (uint32_t)(uintptr_t)command->buffer;

    if ((command->command > 63U) || (command->response > SDH_RESPONSE_LONG) ||
        (command->data > SDH_DATA_WRITE) || (command->timeoutClocks == 0U) ||
        (command->timeoutClocks > 0xFFFFFFU))
    {
        return SPL_ERR_PARAM; /* 0 would switch the time-out off */
    }
    if (command->data == SDH_DATA_NONE)
    {
        return SPL_OK;
    }
    if ((command->response != SDH_RESPONSE_SHORT) || (bytes == 0U) || ((bytes & 3U) != 0U) ||
        (command->blockSize > SDH_BLOCK_SIZE_MAX))
    {
        return SPL_ERR_PARAM;
    }
    if (((start & 3U) != 0U) || (start < SDH_SRAM_FIRST) || (start >= SDH_SRAM_END) ||
        (bytes > (SDH_SRAM_END - start)))
    {
        return SPL_ERR_PARAM; /* the DMA would read or write something else */
    }
    return SPL_OK;
}

SPL_Status SDH_StartCommand(SDH_T *sdh, const SDH_CommandTypeDef *command)
{
    uint32_t control;

    M460_REQUIRE_OK(SDH_Check(sdh));
    SPL_REQUIRE(command != NULL, SPL_ERR_PARAM);
    if (SDH_CheckCommand(command) != SPL_OK)
    {
        return SPL_ERR_PARAM;
    }
    if (SDH_IsOn(sdh) == 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((SDH_IsRunning(sdh) != 0U) || (SDH_MARK(sdh) == SDH_MARK_COMMAND))
    {
        return SPL_BUSY; /* the result of the last command would be lost unread */
    }
    if (SDH_MARK(sdh) == SDH_MARK_CLOCKS)
    {
        return SPL_ERR_STATE; /* the end of the last reset would cut it without a sign (HW-066) */
    }
    sdh->INTSTS = SDH_COMMAND_FLAGS;            /* write-1-to-clear */
    sdh->DMAINTSTS = SDH_DMAINTSTS_ABORTIF_Msk; /* write-1-to-clear */
    sdh->GINTSTS = SDH_GINTSTS_DTAIF_Msk;       /* write-1-to-clear */
    sdh->TOUT = command->timeoutClocks;
    sdh->CMDARG = command->argument;
    control = (sdh->CTL & SDH_CTL_KEEP) | ((uint32_t)command->command << SDH_CTL_CMDCODE_Pos) |
              ((uint32_t)1U << SDH_CTL_BLKCNT_Pos) | SDH_MARK_COMMAND | SDH_CTL_COEN_Msk;
    if (command->response == SDH_RESPONSE_LONG)
    {
        control |= SDH_CTL_R2EN_Msk;
    }
    else if (command->response != SDH_RESPONSE_NONE)
    {
        control |= SDH_CTL_RIEN_Msk;
    }
    else
    {
        /* no response */
    }
    if (command->data != SDH_DATA_NONE)
    {
        sdh->BLEN = (uint32_t)command->blockSize - 1U;
        sdh->DMASA = (uint32_t)(uintptr_t)command->buffer;
        control &= ~(uint32_t)SDH_CTL_BLKCNT_Msk;
        control |= (uint32_t)command->blockCount << SDH_CTL_BLKCNT_Pos;
        control |= (command->data == SDH_DATA_READ) ? SDH_CTL_DIEN_Msk : SDH_CTL_DOEN_Msk;
    }
    __DMB(); /* the data is in memory before the DMA starts */
    sdh->CTL = control;
    return SPL_OK;
}

/* Resets of the command engine, the DMA and the host (TRM 6.31.7: all three after a refused memory
 * access); they clear themselves, the settings stay. */
static void SDH_ResetEngines(SDH_T *sdh)
{
    uint32_t control = sdh->CTL; /* triggers that run stay 1 until the reset ends them (TRM CTL) */

    sdh->CTL = (control & ~(uint32_t)SDH_CTL_SDNWR_Msk) | SDH_MARK_CLOCKS | SDH_CTL_CTLRST_Msk;
    sdh->DMACTL = SDH_DMACTL_DMAEN_Msk | SDH_DMACTL_DMARST_Msk;
    sdh->GCTL = SDH_GCTL_SDEN_Msk | SDH_GCTL_GCTLRST_Msk;
    SDH_ClearFlags(sdh);
}

/* control: SDH_CTL read before the flags. The data time-out runs from the command on, so a response
 * that is still missing then is the cause (HW-059). */
static uint32_t SDH_Errors(const SDH_T *sdh, const SDH_CommandTypeDef *command, uint32_t control,
                           uint32_t flags)
{
    uint32_t errors = 0U;

    if (((flags & SDH_INTSTS_RTOIF_Msk) != 0U) ||
        (((flags & SDH_INTSTS_DITOIF_Msk) != 0U) && ((control & SDH_CTL_RIEN_Msk) != 0U)))
    {
        errors |= SDH_ERROR_RESPONSE_TIMEOUT;
    }
    else if ((flags & SDH_INTSTS_DITOIF_Msk) != 0U)
    {
        errors |= SDH_ERROR_DATA_TIMEOUT;
    }
    else
    {
        /* no time-out */
    }
    if (((flags & SDH_INTSTS_CRCIF_Msk) != 0U) && (command->response != SDH_RESPONSE_UNCHECKED))
    {
        if ((flags & SDH_INTSTS_CRC7_Msk) == 0U)
        {
            errors |= SDH_ERROR_RESPONSE_CRC;
        }
        else if (command->data == SDH_DATA_WRITE)
        {
            errors |= SDH_ERROR_WRITE_REFUSED;
        }
        else
        {
            errors |= SDH_ERROR_DATA_CRC;
        }
    }
    if (((sdh->DMAINTSTS & SDH_DMAINTSTS_ABORTIF_Msk) != 0U) ||
        ((sdh->GINTSTS & SDH_GINTSTS_DTAIF_Msk) != 0U))
    {
        errors |= SDH_ERROR_DMA;
    }
    return errors;
}

static uint32_t SDH_SwapBytes(uint32_t value)
{
    return (value << 24) | ((value << 8) & 0x00FF0000U) | ((value >> 8) & 0x0000FF00U) |
           (value >> 24);
}

SPL_Status SDH_StepCommand(SDH_T *sdh, SDH_CommandTypeDef *command)
{
    uint32_t control;
    uint32_t flags;
    uint32_t n;

    M460_REQUIRE_OK(SDH_Check(sdh));
    SPL_REQUIRE(command != NULL, SPL_ERR_PARAM);
    if ((SDH_IsOn(sdh) == 0U) || (SDH_MARK(sdh) != SDH_MARK_COMMAND))
    {
        /* ended or aborted: the registers are those of something else; off: the reset value of
         * SDNWR looks like a command */
        return SPL_ERR_STATE;
    }
    control = sdh->CTL;
    n = SDH_IsRunning(sdh); /* before the flags: a flag of the end is never missed */
    flags = sdh->INTSTS;
    command->errors = SDH_Errors(sdh, command, control, flags);
    if (command->errors != 0U)
    {
        SDH_ResetEngines(sdh);
        return SPL_ERR_HW;
    }
    if ((n != 0U) || ((command->data != SDH_DATA_NONE) && ((flags & SDH_INTSTS_BLKDIF_Msk) == 0U)))
    {
        return SPL_BUSY;
    }
    if (command->response == SDH_RESPONSE_LONG)
    {
        /* the first byte of the buffer is the header of the response */
        for (n = 0U; n < 4U; n++)
        {
            command->answer[n] =
                (SDH_SwapBytes(sdh->FB[n]) << 8) | (SDH_SwapBytes(sdh->FB[n + 1U]) >> 24);
        }
        command->answer[3] &= 0xFFFFFF00U;
    }
    else
    {
        command->answer[0] = (sdh->RESP0 << 8) | (sdh->RESP1 & SDH_RESP1_RESPTK1_Msk);
    }
    if ((command->response == SDH_RESPONSE_SHORT) &&
        (SDH_RESPONSE_NUMBER(sdh->RESP0) != command->command))
    {
        command->errors |= SDH_ERROR_RESPONSE_INDEX;
    }
    if ((command->data == SDH_DATA_WRITE) &&
        ((flags & SDH_INTSTS_CRCSTS_Msk) != SDH_WRITE_ACCEPTED))
    {
        command->errors |= SDH_ERROR_WRITE_REFUSED;
    }
    if (command->errors != 0U)
    {
        SDH_ResetEngines(sdh);
        return SPL_ERR_HW;
    }
    sdh->CTL = control & ~((uint32_t)SDH_CTL_SDNWR_Msk | SDH_TRIGGERS); /* SDH_MARK_NONE */
    sdh->INTSTS = SDH_COMMAND_FLAGS; /* write-1-to-clear; the CRC flag of an R3 response too */
    (void)sdh->INTSTS; /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status SDH_AbortCommand(SDH_T *sdh)
{
    M460_REQUIRE_OK(SDH_Check(sdh));
    if (SDH_IsOn(sdh) == 0U)
    {
        return SPL_ERR_STATE;
    }
    SDH_ResetEngines(sdh);
    return SPL_OK;
}

SPL_Status SDH_ReadStatus(SDH_T *sdh, uint32_t *status)
{
    uint32_t flags;
    uint32_t value;

    SPL_REQUIRE(status != NULL, SPL_ERR_PARAM);
    M460_REQUIRE_OK(SDH_Check(sdh));
    flags = sdh->INTSTS;
    value = ((flags & SDH_INTSTS_CDSTS_Msk) != 0U) ? SDH_STATUS_CARD_ABSENT : 0U;
    value |= ((flags & SDH_INTSTS_CDIF_Msk) != 0U) ? SDH_STATUS_CARD_CHANGED : 0U;
    value |= ((flags & SDH_INTSTS_DAT0STS_Msk) != 0U) ? SDH_STATUS_DAT0_HIGH : 0U;
    value |= (SDH_IsRunning(sdh) != 0U) ? SDH_STATUS_RUNNING : 0U;
    *status = value;
    return SPL_OK;
}

SPL_Status SDH_ClearCardEvent(SDH_T *sdh)
{
    M460_REQUIRE_OK(SDH_Check(sdh));
    sdh->INTSTS = SDH_INTSTS_CDIF_Msk; /* write-1-to-clear */
    (void)sdh->INTSTS; /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status SDH_SetInterrupts(SDH_T *sdh, uint32_t interrupts)
{
    uint32_t enable;
    uint32_t dma;

    M460_REQUIRE_OK(SDH_Check(sdh));
    if ((interrupts & ~SDH_INTERRUPT_ALL) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    if ((interrupts != 0U) && (SDH_IsOn(sdh) == 0U))
    {
        return SPL_ERR_STATE;
    }
    enable = SDH_INTEN_START | (interrupts & SDH_INTEN_SOURCES);
    dma = ((interrupts & SDH_INTERRUPT_DMA) != 0U) ? 1U : 0U;
    sdh->INTEN = enable;
    sdh->DMAINTEN = dma;
    sdh->GINTEN = dma;
    return ((sdh->INTEN == enable) && (sdh->DMAINTEN == dma) && (sdh->GINTEN == dma)) ? SPL_OK
                                                                                      : SPL_ERR_HW;
}
