/* SD memory card layer (sd_card.h). Command sequence: SD Physical Layer
 * Simplified Specification (initialization flow, CSD versions 1.0 / 2.0, card
 * status bits); SDMMC behaviour: RM0433 section 55 and
 * Docs/v0.10_SDMMC_CONTRACT.md. */
#include "sd_card.h"
#include "stm32h7_cache.h"
#include <stddef.h>

#define SD_BLOCK 512U
#define SD_BLOCK_LOG2 9U
#define SD_ID_HZ 400000U
#define SD_DATA_HZ_MAX 25000000U /* default speed */
#define SD_HS_HZ_MAX 50000000U   /* high speed (CMD6 function group 1 = 1) */
#define SD_SWITCH_LEN 64U        /* CMD6 status: 512 bits */
#define SD_SWITCH_LOG2 6U
#define SD_CSD_CCC_CLASS10 (1UL << 30U) /* csd[1] bit 30 = CSD bit 94: CCC class 10 (switch) */
#define SD_CMD_GUARD_MS                                                                            \
    100U                   /* CPSM ends itself after 64 SDMMC_CK without a response; this only     \
                              guards a stuck model */
#define SD_ACMD41_MS 1000U /* SD specification: initialization within 1 s */
#define SD_BUSY_MS 1000U   /* R1b busy and the wait for the transfer state after a write */
#define SD_READ_MS 100U    /* SD specification: read access time limit */
#define SD_WRITE_MS 500U   /* SD specification: write busy limit (SDXC) */
#define SD_CHECK_PATTERN 0x1AAU /* CMD8: 2.7-3.6 V and check pattern 0xAA */
#define SD_OCR_WINDOW 0x00FF8000UL
#define SD_OCR_HCS (1UL << 30U)
#define SD_OCR_READY (1UL << 31U)
#define SD_R1_ERRORS                                                                               \
    0xFDF98008UL /* OUT_OF_RANGE .. AKE_SEQ_ERROR error bits of the card status                    \
                  */
#define SD_R1_APP_CMD (1UL << 5U)
#define SD_R1_STATE(s) (((s) >> 9U) & 0xFU)
#define SD_STATE_TRAN 4U
#define SD_COUNT_MAX 0xFFFFU       /* blocks per transfer */
#define SD_LENGTH_MAX 0x01FFFFFFUL /* SDMMC DATALENGTH, 25 bits */
#define SD_CACHE_LINE 32U

_Static_assert(SD_SWITCH_LEN == (1U << SD_SWITCH_LOG2), "CMD6 / ACMD13 status length");
_Static_assert(((unsigned long)SD_COUNT_MAX * SD_BLOCK) <= SD_LENGTH_MAX,
               "SD_COUNT_MAX blocks must fit DATALENGTH");

static uint32_t Sd_Elapsed(const SD_Port *port, uint32_t t0)
{
    return port->now_ms() - t0; /* modulo 2^32: correct across a wrap */
}

static void Sd_WaitMs(const SD_Port *port, uint32_t ms)
{
    uint32_t t0 = port->now_ms();

    while (Sd_Elapsed(port, t0) < ms)
    {
    }
}

/* Sends one command and waits for its result. wait_busy: R1b. *resp: RESP1 (may
 * be NULL). */
static SD_Result Sd_Cmd(const SD_Port *port, SD_Card *card, uint32_t index, uint32_t arg,
                        SDMMC_RespKind kind, uint32_t wait_busy, SDMMC_CommandResultTypeDef *out)
{
    SDMMC_CommandTypeDef c;
    SPL_Status st;
    uint32_t t0;

    c.index = index;
    c.arg = arg;
    c.resp = (uint32_t)kind;
    c.trans = 0U;
    c.stop = (index == 12U) ? 1U : 0U;
    if (wait_busy != 0U)
    {
        /* busy timeout = SD_BUSY_MS (1 s of SDMMC_CK periods); while the DPSM is
         * active (CMD12 after a data error) DTIMER cannot be written (SPL_BUSY) and
         * keeps the data timeout of the transfer */
        st = SDMMC_SetDataTimeout(port->instance, card->bus_hz);
        if ((st != SPL_OK) && (st != SPL_BUSY))
        {
            return SD_ERR_DRIVER;
        }
    }
    if (SDMMC_SendCommand(port->instance, &c) != SPL_OK)
    {
        return SD_ERR_DRIVER;
    }
    t0 = port->now_ms();
    for (;;)
    {
        st = SDMMC_GetCommandResult(port->instance, kind, wait_busy, out);
        if (st != SPL_WOULD_BLOCK)
        {
            break;
        }
        if (Sd_Elapsed(port, t0) > ((wait_busy != 0U) ? SD_BUSY_MS : SD_CMD_GUARD_MS))
        {
            card->last_star = out->star;
            return SD_ERR_TIMEOUT;
        }
    }
    if (st == SPL_ERR_HW)
    {
        card->last_star = out->star;
        return SD_ERR_CMD;
    }
    if (st != SPL_OK)
    {
        card->last_star = out->star;
        return SD_ERR_DRIVER;
    }
    return SD_OK;
}

/* Command with an R1 / R1b response: also checks the card status error bits. */
static SD_Result Sd_CmdR1(const SD_Port *port, SD_Card *card, uint32_t index, uint32_t arg,
                          uint32_t wait_busy)
{
    SDMMC_CommandResultTypeDef r = {0U, 0U, {0U, 0U, 0U, 0U}};
    SD_Result res = Sd_Cmd(port, card, index, arg, SDMMC_RESP_SHORT, wait_busy, &r);

    if (res != SD_OK)
    {
        return res;
    }
    card->last_status = r.resp[0];
    if ((r.respcmd != index) || ((r.resp[0] & SD_R1_ERRORS) != 0U))
    {
        return SD_ERR_CMD;
    }
    return SD_OK;
}

/* CMD55 then the application command. */
static SD_Result Sd_AppCmd(const SD_Port *port, SD_Card *card, uint32_t index, uint32_t arg,
                           SDMMC_RespKind kind, SDMMC_CommandResultTypeDef *out)
{
    SD_Result res = Sd_CmdR1(port, card, 55U, card->rca, 0U);

    if (res != SD_OK)
    {
        return res;
    }
    if ((card->last_status & SD_R1_APP_CMD) == 0U)
    {
        return SD_ERR_CMD;
    }
    return Sd_Cmd(port, card, index, arg, kind, 0U, out);
}

uint32_t SD_CsdBlocks(const uint32_t csd[4])
{
    uint32_t structure = csd[0] >> 30U;
    uint32_t blocks = 0U;

    if (structure == 0U)
    {
        /* CSD 1.0: C_SIZE [73:62], C_SIZE_MULT [49:47], READ_BL_LEN [83:80] */
        uint32_t c_size = ((csd[1] & 0x3FFU) << 2U) | (csd[2] >> 30U);
        uint32_t mult = (csd[2] >> 15U) & 0x7U;
        uint32_t bl_len = (csd[1] >> 16U) & 0xFU;
        uint32_t shift = mult + 2U + bl_len;

        if ((bl_len >= 9U) && (bl_len <= 11U))
        {
            blocks = (c_size + 1U) << (shift - SD_BLOCK_LOG2);
        }
    }
    else if (structure == 1U)
    {
        /* CSD 2.0: C_SIZE [69:48], capacity (C_SIZE + 1) x 512 KB */
        uint32_t c_size = ((csd[1] & 0x3FU) << 16U) | (csd[2] >> 16U);

        /* C_SIZE 0x3FFFFF would be 2^32 blocks (2 TB): saturate at the last 32-bit block number */
        blocks = (c_size >= 0x3FFFFFU) ? 0xFFFFFFFFU : ((c_size + 1U) << 10U);
    }
    else
    {
        blocks = 0U; /* CSD 3.0 (SDUC) and reserved */
    }
    return blocks;
}

static SD_Result Sd_Bus(const SD_Port *port, uint32_t hz, uint32_t width4, SD_Card *card)
{
    SDMMC_BusConfigTypeDef b;
    uint32_t div = 0U;
    uint32_t ck = 0U;

    if (SDMMC_CalcClockDiv(port->ker_hz, hz, &div, &ck) != SPL_OK)
    {
        return SD_ERR_PARAM;
    }
    b.clk_div = div;
    b.bus_width = (width4 != 0U) ? (uint32_t)SDMMC_BUS_4BIT : (uint32_t)SDMMC_BUS_1BIT;
    b.neg_edge = 0U;
    b.power_save = 0U;
    b.hw_flow = 1U; /* IDMA keeps up; flow control stops SDMMC_CK instead of an overrun */
    card->bus_hz = ck;
    return (SDMMC_SetBusConfig(port->instance, &b) == SPL_OK) ? SD_OK : SD_ERR_DRIVER;
}

static SD_Result Sd_HighSpeed(const SD_Port *port, SD_Card *card);

SD_Result SD_Init(const SD_Port *port, SD_Card *card)
{
    SDMMC_CommandResultTypeDef r = {0U, 0U, {0U, 0U, 0U, 0U}};
    SDMMC_BusConfigTypeDef b;
    SD_Result res;
    uint32_t v2;
    uint32_t blocks;
    uint32_t t0;
    uint32_t div = 0U;
    uint32_t ck = 0U;
    unsigned i;

    if ((port == NULL) || (card == NULL) || (port->now_ms == NULL) || (port->ker_hz == 0U) ||
        (port->data_hz == 0U) || (port->data_hz > SD_HS_HZ_MAX) ||
        ((port->data_hz > SD_DATA_HZ_MAX) &&
         ((port->work == NULL) || ((((uintptr_t)port->work) & 3U) != 0U))))
    {
        return SD_ERR_PARAM;
    }
    for (i = 0U; i < 4U; i++)
    {
        card->cid[i] = 0U;
        card->csd[i] = 0U;
    }
    card->rca = 0U;
    card->ocr = 0U;
    card->high_capacity = 0U;
    card->high_speed = 0U;
    card->blocks = 0U;
    card->last_star = 0U;
    card->last_status = 0U;
    if ((port->card_present != NULL) && (port->card_present() == 0U))
    {
        return SD_ERR_NO_CARD;
    }
    /* identification clock, 1 bit, then power on (RM 55.6.7: power-off 1 ms,
     * power-on, 74 SDMMC_CK) */
    if (SDMMC_CalcClockDiv(port->ker_hz, SD_ID_HZ, &div, &ck) != SPL_OK)
    {
        return SD_ERR_PARAM;
    }
    b.clk_div = div;
    b.bus_width = (uint32_t)SDMMC_BUS_1BIT;
    b.neg_edge = 0U;
    b.power_save = 0U;
    b.hw_flow = 0U;
    card->bus_hz = ck;
    if (SDMMC_Init(port->instance, &b) != SPL_OK)
    {
        return SD_ERR_DRIVER;
    }
    if ((port->instance->POWER & SDMMC_POWER_PWRCTRL) != SDMMC_POWER_PWRCTRL)
    {
        if (SDMMC_SetPowerState(port->instance, SDMMC_POWER_OFF) != SPL_OK)
        {
            return SD_ERR_DRIVER;
        }
        Sd_WaitMs(port, 2U);
        if (SDMMC_SetPowerState(port->instance, SDMMC_POWER_ON) != SPL_OK)
        {
            return SD_ERR_DRIVER;
        }
    }
    Sd_WaitMs(port, 2U); /* >= 74 cycles of 400 kHz (185 us) and the card power-up time */
    /* CMD0: GO_IDLE_STATE */
    res = Sd_Cmd(port, card, 0U, 0U, SDMMC_RESP_NONE, 0U, &r);
    if (res != SD_OK)
    {
        return (res == SD_ERR_CMD) ? SD_ERR_NO_CARD : res;
    }
    /* CMD8: SEND_IF_COND; no answer: version 1 card */
    res = Sd_Cmd(port, card, 8U, SD_CHECK_PATTERN, SDMMC_RESP_SHORT, 0U, &r);
    if (res == SD_OK)
    {
        if ((r.resp[0] & 0xFFFU) != SD_CHECK_PATTERN)
        {
            return SD_ERR_UNSUPPORTED;
        }
        v2 = 1U;
    }
    else if ((res == SD_ERR_CMD) && ((r.star & SDMMC_FLAG_CTIMEOUT) != 0U))
    {
        v2 = 0U;
    }
    else
    {
        return res;
    }
    /* ACMD41 until ready (1 s) */
    t0 = port->now_ms();
    for (;;)
    {
        res = Sd_AppCmd(port, card, 41U, SD_OCR_WINDOW | ((v2 != 0U) ? SD_OCR_HCS : 0U),
                        SDMMC_RESP_SHORT_NOCRC, &r);
        if (res != SD_OK)
        {
            return (res == SD_ERR_CMD) ? SD_ERR_NO_CARD : res;
        }
        card->ocr = r.resp[0];
        if ((card->ocr & SD_OCR_READY) != 0U)
        {
            break;
        }
        if (Sd_Elapsed(port, t0) > SD_ACMD41_MS)
        {
            return SD_ERR_TIMEOUT;
        }
    }
    if ((card->ocr & SD_OCR_WINDOW) == 0U)
    {
        return SD_ERR_UNSUPPORTED;
    }
    card->high_capacity = ((v2 != 0U) && ((card->ocr & SD_OCR_HCS) != 0U)) ? 1U : 0U;
    /* CMD2: ALL_SEND_CID (R2) */
    res = Sd_Cmd(port, card, 2U, 0U, SDMMC_RESP_LONG, 0U, &r);
    if (res != SD_OK)
    {
        return res;
    }
    for (i = 0U; i < 4U; i++)
    {
        card->cid[i] = r.resp[i];
    }
    /* CMD3: SEND_RELATIVE_ADDR (R6) */
    res = Sd_Cmd(port, card, 3U, 0U, SDMMC_RESP_SHORT, 0U, &r);
    if (res != SD_OK)
    {
        return res;
    }
    if ((r.respcmd != 3U) ||
        ((r.resp[0] & 0xE000U) != 0U)) /* R6 bits 15:13 = COM_CRC_ERROR, ILLEGAL_COMMAND, ERROR */
    {
        return SD_ERR_CMD;
    }
    card->rca = r.resp[0] & 0xFFFF0000UL;
    /* CMD9: SEND_CSD (R2) */
    res = Sd_Cmd(port, card, 9U, card->rca, SDMMC_RESP_LONG, 0U, &r);
    if (res != SD_OK)
    {
        return res;
    }
    for (i = 0U; i < 4U; i++)
    {
        card->csd[i] = r.resp[i];
    }
    blocks = SD_CsdBlocks(card->csd);
    if (blocks == 0U)
    {
        return SD_ERR_UNSUPPORTED;
    }
    /* CMD7: SELECT_CARD (R1b) */
    res = Sd_CmdR1(port, card, 7U, card->rca, 1U);
    if (res != SD_OK)
    {
        return res;
    }
    /* ACMD6: SET_BUS_WIDTH 4 bit */
    res = Sd_AppCmd(port, card, 6U, 2U, SDMMC_RESP_SHORT, &r);
    if (res != SD_OK)
    {
        return res;
    }
    if ((r.resp[0] & SD_R1_ERRORS) != 0U)
    {
        return SD_ERR_CMD;
    }
    if (card->high_capacity == 0U)
    {
        res = Sd_CmdR1(port, card, 16U, SD_BLOCK, 0U); /* SET_BLOCKLEN for byte-addressed cards */
        if (res != SD_OK)
        {
            return res;
        }
    }
    res = Sd_Bus(port, (port->data_hz > SD_DATA_HZ_MAX) ? SD_DATA_HZ_MAX : port->data_hz, 1U, card);
    if ((res == SD_OK) && (port->data_hz > SD_DATA_HZ_MAX))
    {
        res = Sd_HighSpeed(port, card);
        if ((res == SD_OK) && (card->high_speed != 0U))
        {
            res = Sd_Bus(port, port->data_hz, 1U, card);
        }
    }
    if (res == SD_OK)
    {
        card->blocks = blocks; /* only now: card->blocks != 0 means "usable card" (UYG-08) */
    }
    return res;
}

/* Waits for the data result; on a data error stops the transfer with CMD12 and
 * consumes the result after the DPSM is idle. */
/* The data path did not end in time: drop what can be dropped and mark the card unusable
 * (card->blocks = 0, transfers then return SD_ERR_STATE). With the DPSM still active the IDMA
 * cannot be disabled (SDMMC_CancelData answers SPL_BUSY): only the RCC reset of the instance
 * ends it (RM Table 473), then SD_Init. */
static void Sd_Abandon(const SD_Port *port, SD_Card *card)
{
    (void)SDMMC_CancelData(port->instance);
    card->blocks = 0U;
}

static SD_Result Sd_DataEnd(const SD_Port *port, SD_Card *card, uint32_t multi, uint32_t ms)
{
    SDMMC_DataResultTypeDef d = {0U, 0U};
    SDMMC_CommandResultTypeDef r = {0U, 0U, {0U, 0U, 0U, 0U}};
    SPL_Status st;
    SD_Result res = SD_OK;
    uint32_t stop_sent = 0U;
    uint32_t t0 = port->now_ms();

    for (;;)
    {
        st = SDMMC_GetDataResult(port->instance, &d);
        if (st == SPL_OK)
        {
            break;
        }
        if (st == SPL_ERR_HW)
        {
            card->last_star = d.star;
            res = SD_ERR_DATA;
            if ((d.star & SDMMC_STATE_DPSMACT) == 0U)
            {
                break; /* consumed */
            }
            if (stop_sent == 0U)
            {
                /* moves the DPSM to idle (RM Table 473); once, then wait within the budget */
                (void)Sd_Cmd(port, card, 12U, 0U, SDMMC_RESP_SHORT, 1U, &r);
                stop_sent = 1U;
            }
        }
        else if (st != SPL_WOULD_BLOCK)
        {
            card->last_star = d.star;
            return SD_ERR_DRIVER;
        }
        else
        {
            /* still running */
        }
        if (Sd_Elapsed(port, t0) > ms)
        {
            card->last_star = d.star;
            Sd_Abandon(port, card);
            return SD_ERR_TIMEOUT; /* the hardware DTIMER should have ended it */
        }
    }
    if ((res == SD_OK) && (multi != 0U))
    {
        res = Sd_CmdR1(port, card, 12U, 0U, 1U); /* STOP_TRANSMISSION after DATAEND (DTMODE = 11) */
    }
    return res;
}

/* CMD6 (SWITCH_FUNC) with a 64-byte status read into port->work. mode 0: check, 1: switch;
 * function group 1 (access mode) = 1 (high speed), the other groups unchanged (0xF). */
/* One short data read (CMD6 status, ACMD13 SD Status, ACMD51 SCR) of 2^log2 bytes into port->work.
 * An application command needs its CMD55 sent before. */
static SD_Result Sd_ReadReg(const SD_Port *port, SD_Card *card, uint32_t index, uint32_t arg,
                            uint32_t log2)
{
    SDMMC_DataTypeDef x;
    SDMMC_CommandTypeDef c;
    SDMMC_CommandResultTypeDef r = {0U, 0U, {0U, 0U, 0U, 0U}};
    SPL_Status s;
    SD_Result res;
    uint32_t t0;

    /* no dirty line of the status buffer may be evicted over the IDMA data (see Sd_Transfer) */
    if ((port->cache != 0U) && (CACHE_CleanDCacheByAddr(port->work, SD_SWITCH_LEN) != SPL_OK))
    {
        return SD_ERR_DRIVER;
    }
    __DSB();
    x.buf = port->work;
    x.length = 1U << log2;
    x.block_log2 = log2;
    x.dir = 1U;
    x.multi = 0U;
    x.timeout = (card->bus_hz / 1000U) * SD_READ_MS;
    if (SDMMC_PrepareData(port->instance, &x) != SPL_OK)
    {
        return SD_ERR_DRIVER;
    }
    c.index = index;
    c.arg = arg;
    c.resp = (uint32_t)SDMMC_RESP_SHORT;
    c.trans = 1U;
    c.stop = 0U;
    if (SDMMC_SendCommand(port->instance, &c) != SPL_OK)
    {
        /* nothing was started: the cancel only drops the prepared IDMA (DPSM idle, it cannot
         * answer SPL_BUSY here), the refusal itself is the reported error */
        (void)SDMMC_CancelData(port->instance);
        return SD_ERR_DRIVER;
    }
    t0 = port->now_ms();
    do
    {
        s = SDMMC_GetCommandResult(port->instance, SDMMC_RESP_SHORT, 0U, &r);
    } while ((s == SPL_WOULD_BLOCK) && (Sd_Elapsed(port, t0) <= SD_CMD_GUARD_MS));
    if ((s != SPL_OK) || ((r.resp[0] & SD_R1_ERRORS) != 0U))
    {
        SD_Result end;

        card->last_star = r.star;
        /* the command error is the reported result; Sd_DataEnd abandons the card itself on a
         * timeout, a refused cancel (DPSM still active) abandons it here (CCL-2 CC-03) */
        end = Sd_DataEnd(port, card, 0U, SD_CMD_GUARD_MS);
        if ((end != SD_ERR_TIMEOUT) && (SDMMC_CancelData(port->instance) != SPL_OK))
        {
            Sd_Abandon(port, card);
        }
        return ((s == SPL_WOULD_BLOCK) || (end == SD_ERR_TIMEOUT)) ? SD_ERR_TIMEOUT : SD_ERR_CMD;
    }
    res = Sd_DataEnd(port, card, 0U, SD_READ_MS);
    if ((res == SD_OK) && (port->cache != 0U) &&
        (CACHE_InvalidateDCacheByAddr(port->work, SD_SWITCH_LEN) != SPL_OK))
    {
        res = SD_ERR_DRIVER;
    }
    return res;
}

static SD_Result Sd_Switch(const SD_Port *port, SD_Card *card, uint32_t mode, const uint8_t **st)
{
    *st = (const uint8_t *)port->work;
    return Sd_ReadReg(port, card, 6U, (mode << 31U) | 0x00FFFFF1UL, SD_SWITCH_LOG2);
}

/* High speed (SD Physical Layer 4.3.10): only cards with command class 10; check (mode 0) that
 * function 1 of group 1 is supported (status bit 401: byte 13 bit 1), switch (mode 1) and confirm
 * that group 1 now selects function 1 (status bits 379:376: byte 16 low nibble). A card without
 * high speed stays at 25 MHz (card->high_speed = 0, no error). */
static SD_Result Sd_HighSpeed(const SD_Port *port, SD_Card *card)
{
    const uint8_t *st = NULL;
    SD_Result res;

    if ((card->csd[1] & SD_CSD_CCC_CLASS10) == 0U)
    {
        return SD_OK;
    }
    res = Sd_Switch(port, card, 0U, &st);
    if ((res != SD_OK) || ((st[13] & 0x02U) == 0U))
    {
        return res;
    }
    res = Sd_Switch(port, card, 1U, &st);
    if ((res == SD_OK) && ((st[16] & 0x0FU) == 1U))
    {
        card->high_speed = 1U;
        Sd_WaitMs(port, 1U); /* >= 8 SDMMC_CK before the clock change (SD Physical Layer) */
    }
    return res;
}

static SD_Result Sd_Transfer(const SD_Port *port, SD_Card *card, uint32_t lba, void *buf,
                             uint32_t count, uint32_t dir)
{
    SDMMC_DataTypeDef x;
    SDMMC_CommandTypeDef c;
    SDMMC_CommandResultTypeDef r = {0U, 0U, {0U, 0U, 0U, 0U}};
    SPL_Status st;
    SD_Result res;
    uint32_t multi = (count > 1U) ? 1U : 0U;
    uint32_t bytes;
    uint32_t t0;

    /* count <= 65535: DATALENGTH is 25 bits (65535 x 512 = 0x01FFFE00) */
    if ((port == NULL) || (card == NULL) || (buf == NULL) || (count == 0U) ||
        (count > SD_COUNT_MAX))
    {
        return SD_ERR_PARAM;
    }
    if (card->blocks == 0U)
    {
        return SD_ERR_STATE; /* not initialized, or abandoned after a timeout */
    }
    if ((lba >= card->blocks) || (count > (card->blocks - lba)))
    {
        return SD_ERR_PARAM;
    }
    if ((port->cache != 0U) && ((((uintptr_t)buf) & (SD_CACHE_LINE - 1U)) != 0U))
    {
        return SD_ERR_PARAM; /* cache maintenance needs whole lines: an unaligned buffer would
                                clean / invalidate its neighbours (CC-03) */
    }
    if ((port->card_present != NULL) && (port->card_present() == 0U))
    {
        return SD_ERR_NO_CARD;
    }
    bytes = count * SD_BLOCK;
    /* clean in both directions: a write needs the CPU data in memory; a read needs no dirty line
     * left in the buffer, which the cache could evict to memory while the IDMA writes there and so
     * overwrite the card data (the invalidate after the read cannot undo that) */
    if (port->cache != 0U)
    {
        if (CACHE_CleanDCacheByAddr(buf, bytes) != SPL_OK)
        {
            return SD_ERR_DRIVER;
        }
    }
    __DSB(); /* the CPU stores to buf are complete before the IDMA reads it (DMA-03) */
    if ((dir == 0U) && (multi != 0U) && (port->pre_erase != 0U))
    {
        SDMMC_CommandResultTypeDef e = {0U, 0U, {0U, 0U, 0U, 0U}};

        /* ACMD23: number of blocks to pre-erase (bits 22:0; count <= SD_COUNT_MAX fits). A hint
         * only: the write that follows still ends with CMD12 (SD Physical Layer 4.3.4) */
        res = Sd_AppCmd(port, card, 23U, count, SDMMC_RESP_SHORT, &e);
        if ((res == SD_OK) && ((e.resp[0] & SD_R1_ERRORS) != 0U))
        {
            card->last_status = e.resp[0];
            res = SD_ERR_CMD;
        }
        if (res != SD_OK)
        {
            return res;
        }
    }
    x.buf = buf;
    x.length = bytes;
    x.block_log2 = SD_BLOCK_LOG2;
    x.dir = dir;
    x.multi = multi;
    x.timeout = (card->bus_hz / 1000U) * ((dir != 0U) ? SD_READ_MS : SD_WRITE_MS);
    if (SDMMC_PrepareData(port->instance, &x) != SPL_OK)
    {
        return SD_ERR_DRIVER;
    }
    c.index = (dir != 0U) ? ((multi != 0U) ? 18U : 17U) : ((multi != 0U) ? 25U : 24U);
    c.arg = (card->high_capacity != 0U) ? lba : (lba * SD_BLOCK);
    c.resp = (uint32_t)SDMMC_RESP_SHORT;
    c.trans = 1U;
    c.stop = 0U;
    if (SDMMC_SendCommand(port->instance, &c) != SPL_OK)
    {
        /* nothing was started: the cancel only drops the prepared IDMA (DPSM idle, it cannot
         * answer SPL_BUSY here), the refusal itself is the reported error */
        (void)SDMMC_CancelData(port->instance);
        return SD_ERR_DRIVER;
    }
    t0 = port->now_ms();
    do
    {
        st = SDMMC_GetCommandResult(port->instance, SDMMC_RESP_SHORT, 0U, &r);
    } while ((st == SPL_WOULD_BLOCK) && (Sd_Elapsed(port, t0) <= SD_CMD_GUARD_MS));
    if ((st != SPL_OK) || ((r.resp[0] & SD_R1_ERRORS) != 0U))
    {
        SD_Result end;

        card->last_star = r.star;
        /* the response registers are valid only on SPL_OK / SPL_ERR_HW (CC-04) */
        card->last_status = ((st == SPL_OK) || (st == SPL_ERR_HW)) ? r.resp[0] : 0U;
        /* the DPSM may wait in Wait_R: CMD12 moves it to idle (RM Table 470 note
         * 1), then drop the IDMA */
        (void)Sd_Cmd(port, card, 12U, 0U, SDMMC_RESP_SHORT, 1U, &r);
        end = Sd_DataEnd(port, card, 0U, SD_CMD_GUARD_MS);
        if ((end != SD_ERR_TIMEOUT) && (SDMMC_CancelData(port->instance) != SPL_OK))
        {
            Sd_Abandon(port, card); /* IDMA still enabled: the instance needs a reset */
        }
        return ((st == SPL_WOULD_BLOCK) || (end == SD_ERR_TIMEOUT)) ? SD_ERR_TIMEOUT : SD_ERR_CMD;
    }
    res = Sd_DataEnd(port, card, multi, count * ((dir != 0U) ? SD_READ_MS : SD_WRITE_MS));
    if ((port->cache != 0U) && (dir != 0U))
    {
        /* after the IDMA wrote memory: no stale line can hide the data */
        if ((CACHE_InvalidateDCacheByAddr(buf, bytes) != SPL_OK) && (res == SD_OK))
        {
            res = SD_ERR_DRIVER;
        }
    }
    if ((res == SD_OK) && (dir == 0U))
    {
        uint32_t s = 0U;

        t0 = port->now_ms();
        do
        {
            res = SD_GetCardStatus(port, card, &s);
        } while ((res == SD_OK) && (SD_R1_STATE(s) != SD_STATE_TRAN) &&
                 (Sd_Elapsed(port, t0) <= SD_BUSY_MS));
        if ((res == SD_OK) && (SD_R1_STATE(s) != SD_STATE_TRAN))
        {
            res = SD_ERR_TIMEOUT;
        }
    }
    return res;
}

SD_Result SD_ReadBlocks(const SD_Port *port, SD_Card *card, uint32_t lba, void *buf, uint32_t count)
{
    return Sd_Transfer(port, card, lba, buf, count, 1U);
}

SD_Result SD_WriteBlocks(const SD_Port *port, SD_Card *card, uint32_t lba, const void *buf,
                         uint32_t count)
{
    /* the IDMA only reads buf on a write: the cast drops const for the shared
     * transfer path */
    return Sd_Transfer(port, card, lba, (void *)(uintptr_t)buf, count, 0U);
}

SD_Result SD_ReadInfo(const SD_Port *port, SD_Card *card, SD_Info *info)
{
    const uint8_t *b;
    SD_Result res;

    if ((port == NULL) || (card == NULL) || (info == NULL) || (port->work == NULL) ||
        ((((uintptr_t)port->work) & 3U) != 0U))
    {
        return SD_ERR_PARAM;
    }
    if (card->blocks == 0U)
    {
        return SD_ERR_STATE;
    }
    b = (const uint8_t *)port->work;
    /* ACMD13 SD_STATUS (512 bits, MSB first): byte 0 bits 7:6 DAT_BUS_WIDTH, byte 8 SPEED_CLASS,
     * byte 10 bits 7:4 AU_SIZE, byte 14 bits 7:4 UHS_SPEED_GRADE, byte 15 VIDEO_SPEED_CLASS */
    res = Sd_CmdR1(port, card, 55U, card->rca, 0U);
    if (res == SD_OK)
    {
        res = Sd_ReadReg(port, card, 13U, 0U, SD_SWITCH_LOG2);
    }
    if (res != SD_OK)
    {
        return res;
    }
    info->bus_width = (uint32_t)b[0] >> 6U;
    info->speed_class = b[8];
    info->au_size = (uint32_t)b[10] >> 4U;
    info->uhs_grade = (uint32_t)b[14] >> 4U;
    info->video_class = b[15];
    /* ACMD51 SCR (64 bits): byte 0 bits 3:0 SD_SPEC, byte 1 bits 3:0 SD_BUS_WIDTHS, byte 2 bit 7
     * SD_SPEC3, bit 2 SD_SPEC4, bits 1:0 + byte 3 bits 7:6 SD_SPECX */
    res = Sd_CmdR1(port, card, 55U, card->rca, 0U);
    if (res == SD_OK)
    {
        res = Sd_ReadReg(port, card, 51U, 0U, 3U);
    }
    if (res != SD_OK)
    {
        return res;
    }
    info->sd_spec = (uint32_t)b[0] & 0x0FU;
    info->bus_widths = (uint32_t)b[1] & 0x0FU;
    info->sd_spec3 = ((uint32_t)b[2] >> 7U) & 1U;
    info->sd_spec4 = ((uint32_t)b[2] >> 2U) & 1U;
    info->sd_specx = (((uint32_t)b[2] & 3U) << 2U) | ((uint32_t)b[3] >> 6U);
    return SD_OK;
}

SD_Result SD_GetCardStatus(const SD_Port *port, SD_Card *card, uint32_t *status)
{
    SD_Result res;

    if ((port == NULL) || (card == NULL) || (status == NULL))
    {
        return SD_ERR_PARAM;
    }
    if (card->blocks == 0U)
    {
        return SD_ERR_STATE; /* no initialized card (CCL-2 UYG-08) */
    }
    res = Sd_CmdR1(port, card, 13U, card->rca, 0U);
    *status = card->last_status;
    return res;
}
