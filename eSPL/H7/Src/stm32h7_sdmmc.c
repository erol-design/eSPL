/* SDMMC driver, v0.10 (Docs/v0.10_SDMMC_CONTRACT.md). Two instances. No static state, no waits.
 * Classes (METHOD 1.12): the instance and argument checks and the STATE answers on software bits
 * (PWRCTRL, IDMAEN, DLENR) are SPL_REQUIRE (FULL only); the busy gate (CPSMACT, DPSMACT), the
 * stale-flag STATE answers and every answer of the two result functions are plain returns. RM0433
 * Rev 9 section 55. DTEN and FIFORST are never written (RM: DTEN must not start SD transfers; the
 * hardware manages the FIFO in IDMA mode). */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_sdmmc.h"

#define SDMMC_PWRCTRL_MASK 0x3UL
#define SDMMC_PWRCTRL_ON 0x3UL
#define SDMMC_CLKDIV_MAX 1023U
#define SDMMC_CLKCR_OWN_MASK                                                                       \
    (SDMMC_CLKCR_CLKDIV_Msk | SDMMC_CLKCR_PWRSAV_Msk | SDMMC_CLKCR_WIDBUS_Msk |                    \
     SDMMC_CLKCR_NEGEDGE_Msk | SDMMC_CLKCR_HWFC_EN_Msk)
#define SDMMC_INDEX_MAX 63U
#define SDMMC_RESP_MAX 3U
#define SDMMC_BLOCK_LOG2_MAX 14U
#define SDMMC_LENGTH_MAX 0x01FFFFFFUL

/* IDMA reach (RM0433 2.1.6 and the memory map; contract note 1). Inclusive limits. */
#define SDMMC_AXI_FIRST 0x24000000UL
#define SDMMC_AXI_LAST 0x2407FFFFUL
#define SDMMC_D2SRAM_FIRST 0x30000000UL /* SRAM1, SRAM2, SRAM3 */
#define SDMMC_D2SRAM_LAST 0x30047FFFUL
#define SDMMC_FLASH_FIRST 0x08000000UL
#define SDMMC_FLASH_LAST 0x081FFFFFUL
/* FMC banks (both BMAP layouts) and the QUADSPI bank: one window */
#define SDMMC_EXT_FIRST 0x60000000UL
#define SDMMC_EXT_LAST 0x9FFFFFFFUL
#define SDMMC_SDRAM_FIRST 0xC0000000UL
#define SDMMC_SDRAM_LAST 0xDFFFFFFFUL

/* PURE CHECK: instance address test. */
static uint32_t Sdmmc_Valid(const SDMMC_TypeDef *instance)
{
    return ((instance == SDMMC1) || (instance == SDMMC2)) ? 1U : 0U;
}

/* PURE CHECK: POWER.PWRCTRL = ON (a software bit: written by SDMMC_SetPowerState, cleared by the
 * RCC reset). */
static uint32_t Sdmmc_PowerOn(const SDMMC_TypeDef *instance)
{
    return ((instance->POWER & SDMMC_PWRCTRL_MASK) == SDMMC_PWRCTRL_ON) ? 1U : 0U;
}

/* PURE CHECK: CLKCR field ranges of a bus configuration (8-bit bus out of scope). */
static uint32_t Sdmmc_BusValid(const SDMMC_BusConfigTypeDef *cfg)
{
    return ((cfg->clk_div <= SDMMC_CLKDIV_MAX) && (cfg->bus_width <= (uint32_t)SDMMC_BUS_4BIT) &&
            (cfg->neg_edge <= 1U) && (cfg->power_save <= 1U) && (cfg->hw_flow <= 1U))
               ? 1U
               : 0U;
}

static uint32_t Sdmmc_BusWord(const SDMMC_BusConfigTypeDef *cfg)
{
    return (cfg->clk_div << SDMMC_CLKCR_CLKDIV_Pos) | (cfg->power_save << SDMMC_CLKCR_PWRSAV_Pos) |
           (cfg->bus_width << SDMMC_CLKCR_WIDBUS_Pos) | (cfg->neg_edge << SDMMC_CLKCR_NEGEDGE_Pos) |
           (cfg->hw_flow << SDMMC_CLKCR_HWFC_EN_Pos);
}

/* PURE CHECK: 1 when [first, last] lies inside [lo, hi]. */
static uint32_t Sdmmc_In(uint32_t first, uint32_t last, uint32_t lo, uint32_t hi)
{
    return ((first >= lo) && (last <= hi)) ? 1U : 0U;
}

/* PURE CHECK: 1 when the IDMA of instance reaches buf .. buf + length - 1 inside one region; flash
 * only as the source of a write (dir = 0). A write moves its last 1..3 bytes as a whole word
 * (RM 55.5.6): buf is word aligned and every region ends on a word boundary, so the rounded-up
 * range stays inside the same region (contract note 1). */
static uint32_t Sdmmc_Reach(const SDMMC_TypeDef *instance, const SDMMC_DataTypeDef *xfer)
{
    uint32_t first = (uint32_t)(uintptr_t)xfer->buf;
    uint32_t last = first + xfer->length - 1U; /* length >= 1 */
    uint32_t ok = 0U;

    if (last < first)
    {
        ok = 0U; /* wraps past 0xFFFFFFFF */
    }
    else if ((Sdmmc_In(first, last, SDMMC_AXI_FIRST, SDMMC_AXI_LAST) != 0U) ||
             (Sdmmc_In(first, last, SDMMC_EXT_FIRST, SDMMC_EXT_LAST) != 0U) ||
             (Sdmmc_In(first, last, SDMMC_SDRAM_FIRST, SDMMC_SDRAM_LAST) != 0U))
    {
        ok = 1U;
    }
    else if (Sdmmc_In(first, last, SDMMC_D2SRAM_FIRST, SDMMC_D2SRAM_LAST) != 0U)
    {
        ok = (instance == SDMMC2) ? 1U : 0U; /* SDMMC1 sits on the AXI matrix only */
    }
    else if (Sdmmc_In(first, last, SDMMC_FLASH_FIRST, SDMMC_FLASH_LAST) != 0U)
    {
        ok = (xfer->dir == 0U) ? 1U : 0U;
    }
    else
    {
        ok = 0U;
    }
    return ok;
}

/* PURE CHECK: field ranges of a data description (not the reach). */
static uint32_t Sdmmc_XferValid(const SDMMC_DataTypeDef *xfer)
{
    uint32_t ok = 0U;

    if ((xfer->buf != NULL) && ((((uintptr_t)xfer->buf) & 3U) == 0U) &&
        (xfer->block_log2 <= SDMMC_BLOCK_LOG2_MAX) && (xfer->length != 0U) &&
        (xfer->length <= SDMMC_LENGTH_MAX) && (xfer->dir <= 1U) && (xfer->multi <= 1U))
    {
        ok = ((xfer->length & ((1UL << xfer->block_log2) - 1U)) == 0U) ? 1U : 0U;
    }
    return ok;
}

static uint32_t Sdmmc_Busy(const SDMMC_TypeDef *instance)
{
    return ((instance->STA & (SDMMC_STATE_CPSMACT | SDMMC_STATE_DPSMACT)) != 0U) ? 1U : 0U;
}

SPL_Status SDMMC_Init(SDMMC_TypeDef *instance, const SDMMC_BusConfigTypeDef *cfg)
{
    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Sdmmc_BusValid(cfg) != 0U, SPL_ERR_PARAM);
    if (Sdmmc_Busy(instance) != 0U)
    {
        return SPL_BUSY;
    }
    instance->CLKCR = Sdmmc_BusWord(cfg);
    instance->MASK = 0U;
    instance->ICR = SDMMC_ALL_FLAGS;
    return SPL_OK;
}

SPL_Status SDMMC_SetPowerState(SDMMC_TypeDef *instance, SDMMC_PowerState state)
{
    uint32_t st = (uint32_t)state;

    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((st == (uint32_t)SDMMC_POWER_OFF) || (st == (uint32_t)SDMMC_POWER_CYCLE) ||
                    (st == (uint32_t)SDMMC_POWER_ON),
                SPL_ERR_PARAM);
    SPL_REQUIRE(Sdmmc_PowerOn(instance) == 0U,
                SPL_ERR_STATE); /* ON is left only by the RCC reset (RM 55.6.7) */
    instance->POWER = st;
    return SPL_OK;
}

SPL_Status SDMMC_SetBusConfig(SDMMC_TypeDef *instance, const SDMMC_BusConfigTypeDef *cfg)
{
    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Sdmmc_BusValid(cfg) != 0U, SPL_ERR_PARAM);
    if (Sdmmc_Busy(instance) != 0U)
    {
        return SPL_BUSY;
    }
    instance->CLKCR = (instance->CLKCR & ~SDMMC_CLKCR_OWN_MASK) | Sdmmc_BusWord(cfg);
    return SPL_OK;
}

SPL_Status SDMMC_SendCommand(SDMMC_TypeDef *instance, const SDMMC_CommandTypeDef *cmd)
{
    uint32_t sta;

    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cmd != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((cmd->index <= SDMMC_INDEX_MAX) && (cmd->resp <= SDMMC_RESP_MAX) &&
                    (cmd->trans <= 1U) && (cmd->stop <= 1U),
                SPL_ERR_PARAM);
    SPL_REQUIRE((cmd->trans == 0U) || (cmd->stop == 0U), SPL_ERR_PARAM);
    sta = instance->STA;
    if (((sta & SDMMC_STATE_CPSMACT) != 0U) ||
        ((cmd->trans != 0U) && ((sta & SDMMC_STATE_DPSMACT) != 0U)))
    {
        return SPL_BUSY;
    }
    SPL_REQUIRE(Sdmmc_PowerOn(instance) != 0U, SPL_ERR_STATE);
    /* CMDTRANS needs a prepared transfer: with DLENR = 0 the hardware sends nothing and sets no
     * flag (RM 55.10.4) */
    SPL_REQUIRE((cmd->trans == 0U) ||
                    (((instance->IDMACTRL & SDMMC_IDMA_IDMAEN) != 0U) && (instance->DLEN != 0U)),
                SPL_ERR_STATE);
    if ((sta & SDMMC_CMD_FLAGS) != 0U)
    {
        return SPL_ERR_STATE; /* the result of the previous command is not consumed (D-3) */
    }
    instance->ARG = cmd->arg;
    instance->CMD = (cmd->index << SDMMC_CMD_CMDINDEX_Pos) |
                    (cmd->trans << SDMMC_CMD_CMDTRANS_Pos) | (cmd->stop << SDMMC_CMD_CMDSTOP_Pos) |
                    (cmd->resp << SDMMC_CMD_WAITRESP_Pos) | SDMMC_CMD_CPSMEN;
    (void)instance
        ->CMD; /* completes the write before any next CMDR / CLKCR write (7 hclk rule, HW-1001) */
    return SPL_OK;
}

static void Sdmmc_ReadResponse(const SDMMC_TypeDef *instance, SDMMC_CommandResultTypeDef *out)
{
    out->respcmd = instance->RESPCMD;
    out->resp[0] = instance->RESP1;
    out->resp[1] = instance->RESP2;
    out->resp[2] = instance->RESP3;
    out->resp[3] = instance->RESP4;
}

SPL_Status SDMMC_GetCommandResult(SDMMC_TypeDef *instance, SDMMC_RespKind resp_kind,
                                  uint32_t wait_busy, SDMMC_CommandResultTypeDef *out)
{
    uint32_t kind = (uint32_t)resp_kind;
    uint32_t sta;
    uint32_t clear = SDMMC_CMD_FLAGS;
    SPL_Status st;

    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(out != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((kind <= SDMMC_RESP_MAX) && (wait_busy <= 1U), SPL_ERR_PARAM);
    SPL_REQUIRE((wait_busy == 0U) || (kind == (uint32_t)SDMMC_RESP_SHORT), SPL_ERR_PARAM);
    sta = instance->STA;
    out->star = sta;
    if ((sta & (SDMMC_FLAG_CTIMEOUT | SDMMC_FLAG_CCRCFAIL)) != 0U)
    {
        st = SPL_ERR_HW;
    }
    else if ((kind == (uint32_t)SDMMC_RESP_NONE) && ((sta & SDMMC_FLAG_CMDSENT) != 0U))
    {
        st = SPL_OK;
    }
    else if ((kind != (uint32_t)SDMMC_RESP_NONE) && ((sta & SDMMC_FLAG_CMDREND) != 0U))
    {
        if ((wait_busy == 0U) || ((sta & SDMMC_FLAG_BUSYD0END) != 0U))
        {
            st = SPL_OK;
        }
        else if ((sta & SDMMC_FLAG_DTIMEOUT) != 0U)
        {
            st = SPL_ERR_HW; /* R1b busy timeout (RM 55.6.6) */
            clear |= SDMMC_FLAG_DTIMEOUT;
        }
        else if ((sta & SDMMC_STATE_BUSYD0) == 0U)
        {
            st = SPL_OK; /* not busy at the response end: BUSYD0END never comes */
        }
        else
        {
            return SPL_WOULD_BLOCK;
        }
    }
    else if ((sta & SDMMC_STATE_CPSMACT) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    else
    {
        return SPL_ERR_STATE; /* no command sent, or resp_kind does not match the command */
    }
    Sdmmc_ReadResponse(instance, out);
    instance->ICR = clear;
    return st;
}

SPL_Status SDMMC_PrepareData(SDMMC_TypeDef *instance, const SDMMC_DataTypeDef *xfer)
{
    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(xfer != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Sdmmc_XferValid(xfer) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Sdmmc_Reach(instance, xfer) != 0U, SPL_ERR_PARAM);
    if (Sdmmc_Busy(instance) != 0U)
    {
        return SPL_BUSY; /* DTIMER needs CPSMACT = 0 and DPSMACT = 0 */
    }
    SPL_REQUIRE(Sdmmc_PowerOn(instance) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((instance->IDMACTRL & SDMMC_IDMA_IDMAEN) == 0U, SPL_ERR_STATE);
    if ((instance->STA & SDMMC_DATA_FLAGS) != 0U)
    {
        return SPL_ERR_STATE; /* the result of the previous transfer is not consumed */
    }
    instance->DTIMER = xfer->timeout;
    instance->DLEN = xfer->length;
    instance->DCTRL = (xfer->dir << SDMMC_DCTRL_DTDIR_Pos) |
                      ((xfer->multi * 3U) << SDMMC_DCTRL_DTMODE_Pos) |
                      (xfer->block_log2 << SDMMC_DCTRL_DBLOCKSIZE_Pos);
    instance->IDMABASE0 = (uint32_t)(uintptr_t)xfer->buf;
    instance->IDMACTRL = SDMMC_IDMA_IDMAEN;
    return SPL_OK;
}

SPL_Status SDMMC_GetDataResult(SDMMC_TypeDef *instance, SDMMC_DataResultTypeDef *res)
{
    uint32_t sta;
    SPL_Status st;

    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(res != NULL, SPL_ERR_PARAM);
    sta = instance->STA;
    res->star = sta;
    if ((sta & SDMMC_DATA_ERRORS) != 0U)
    {
        st = SPL_ERR_HW; /* IDMATE first: it always comes with another flag (RM 55.5.7) */
    }
    else if ((sta & SDMMC_FLAG_DATAEND) != 0U)
    {
        st = SPL_OK;
    }
    else if ((instance->IDMACTRL & SDMMC_IDMA_IDMAEN) != 0U)
    {
        return SPL_WOULD_BLOCK; /* prepared; the DPSM starts at the command end (read) or the
                                   response end (write) */
    }
    else
    {
        return SPL_ERR_STATE; /* nothing prepared */
    }
    if ((sta & SDMMC_STATE_DPSMACT) != 0U)
    {
        /* the DPSM stays active after some errors (RM Table 473): report now, consume after CMD12
         */
        return (st == SPL_OK) ? SPL_WOULD_BLOCK : st;
    }
    res->count = instance->DLEN - instance->DCOUNT;
    instance->ICR = SDMMC_DATA_FLAGS;
    instance->IDMACTRL = 0U;
    return st;
}

SPL_Status SDMMC_GetStatus(SDMMC_TypeDef *instance, uint32_t *star)
{
    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(star != NULL, SPL_ERR_PARAM);
    *star = instance->STA;
    return SPL_OK;
}

SPL_Status SDMMC_ClearFlags(SDMMC_TypeDef *instance, uint32_t flags)
{
    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((flags != 0U) && ((flags & ~SDMMC_ALL_FLAGS) == 0U), SPL_ERR_PARAM);
    instance->ICR = flags;
    (void)instance->STA; /* read-back after the W1C write (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status SDMMC_InterruptConfig(SDMMC_TypeDef *instance, uint32_t mask, uint32_t enable)
{
    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((mask != 0U) && ((mask & ~SDMMC_IT_FLAGS) == 0U) && (enable <= 1U), SPL_ERR_PARAM);
    if (enable != 0U)
    {
        instance->MASK |= mask;
    }
    else
    {
        instance->MASK &= ~mask;
    }
    return SPL_OK;
}

SPL_Status SDMMC_CancelData(SDMMC_TypeDef *instance)
{
    uint32_t sta;

    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    sta = instance->STA;
    if ((sta & SDMMC_STATE_DPSMACT) != 0U)
    {
        return SPL_BUSY; /* IDMACTRLR is written only with DPSMACT = 0: send CMD12 first */
    }
    if (((instance->IDMACTRL & SDMMC_IDMA_IDMAEN) == 0U) && ((sta & SDMMC_DATA_FLAGS) == 0U))
    {
        return SPL_OK;
    }
    instance->IDMACTRL = 0U;
    instance->ICR = SDMMC_DATA_FLAGS;
    return SPL_OK;
}

SPL_Status SDMMC_CalcClockDiv(uint32_t ker_hz, uint32_t max_ck_hz, uint32_t *div, uint32_t *ck_hz)
{
    uint32_t d;
    uint32_t q;

    SPL_REQUIRE((div != NULL) && (ck_hz != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE((ker_hz != 0U) && (max_ck_hz != 0U), SPL_ERR_PARAM);
    if (ker_hz <= max_ck_hz)
    {
        *div = 0U;
        *ck_hz = ker_hz;
        return SPL_OK;
    }
    /* smallest d with ker <= max * 2d: d = ceil(ker / (2 max)); 64-bit: 2 * max may exceed 32 bits
     */
    q = (uint32_t)(((uint64_t)ker_hz + (2ULL * max_ck_hz) - 1ULL) / (2ULL * max_ck_hz));
    SPL_REQUIRE(q <= SDMMC_CLKDIV_MAX,
                SPL_ERR_PARAM); /* max_ck_hz below ker_hz / 2046: unreachable */
    d = q;
    *div = d;
    *ck_hz = ker_hz / (2U * d);
    return SPL_OK;
}

SPL_Status SDMMC_SetDataTimeout(SDMMC_TypeDef *instance, uint32_t timeout)
{
    SPL_REQUIRE(Sdmmc_Valid(instance) != 0U, SPL_ERR_PARAM);
    if (Sdmmc_Busy(instance) != 0U)
    {
        return SPL_BUSY; /* DTIMER needs CPSMACT = 0 and DPSMACT = 0 */
    }
    instance->DTIMER = timeout;
    return SPL_OK;
}
