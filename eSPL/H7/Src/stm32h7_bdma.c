/* BDMA channels + DMAMUX2 (Docs/v0.4_BDMA_CONTRACT.md, RM0433 Rev 9 sections 16 and 17).
 * No static state, no waits. Port origin: eSPL H7 Src/stm32h7_dma.c (v0.3, same structure); BDMA is
 * another IP (CCR / CNDTR / CPAR / CM0AR / CM1AR, ISR / IFCR 4 bits per channel, no FIFO), so the
 * register logic is written for RM0433 section 16, not copied.
 * Every validation is SPL_REQUIRE (FULL only); result checks (TEIF, BUSY) are plain returns. Every
 * read and every check happens before the first register or cache maintenance write; on error
 * nothing is written. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_bdma.h"
#include "stm32h7_cache.h"
#include "stm32h7_bdma_mem.h"

#define BDMA_CHANNEL_COUNT 8U
#define BDMA_NDT_MAX 65535U
#define BDMA_FLAG_WIDTH 4U  /* ISR / IFCR bits per channel (GIF, TCIF, HTIF, TEIF) */
#define BDMA_HALF_ALIGN 32U /* half boundary on a cache line */
#define BDMA_CACHE_LINE 32U /* CACHE_LINE_SIZE; buffer rule independent of the D-cache state */
#define BDMA_DIR_LAST 2U    /* BDMA_DIR_M2M */
#define BDMA_SIZE_LAST 2U   /* BDMA_SIZE_32 (11 is reserved) */
#define BDMA_PRIO_LAST 3U
#define BDMA_PART_LAST 4U          /* BDMA_PART_BUF1 */
#define BDMA_REQ_FIRST 9U          /* first peripheral request (1-8 request generator) */
#define BDMA_REQ_LAST 17U          /* last peripheral request (18-31 reserved) */
#define BDMA_MUX_REQ_ID_MASK 0x1FU /* DMAMUX2 DMAREQ_ID[4:0], RM0433 17.6.2 (CMSIS: 8) */
#define BDMA_CCR_COMPARE                                                                           \
    (BDMA_CCR_DIR | BDMA_CCR_PSIZE | BDMA_CCR_MSIZE | BDMA_CCR_MINC | BDMA_CCR_PINC |              \
     BDMA_CCR_CIRC | BDMA_CCR_MEM2MEM | BDMA_CCR_DBM) /* fields BDMA_ChannelFinish cross-checks */

/* BDMA channel n -> DMAMUX2 channel n (RM0433 17.3.3). */
static BDMA_Channel_TypeDef *const bdma_chan[BDMA_CHANNEL_COUNT] = {
    BDMA_Channel0, BDMA_Channel1, BDMA_Channel2, BDMA_Channel3,
    BDMA_Channel4, BDMA_Channel5, BDMA_Channel6, BDMA_Channel7,
};
static DMAMUX_Channel_TypeDef *const bdma_mux[BDMA_CHANNEL_COUNT] = {
    DMAMUX2_Channel0, DMAMUX2_Channel1, DMAMUX2_Channel2, DMAMUX2_Channel3,
    DMAMUX2_Channel4, DMAMUX2_Channel5, DMAMUX2_Channel6, DMAMUX2_Channel7,
};

static uint32_t Bdma_Index(const BDMA_Channel_TypeDef *channel)
{
    uint32_t i;

    for (i = 0U; i < BDMA_CHANNEL_COUNT; i++)
    {
        if (bdma_chan[i] == channel)
        {
            return i;
        }
    }
    return BDMA_CHANNEL_COUNT;
}

/* Pure helpers (Tools/pure_checks.txt): arithmetic or plain register reads, no side effect. */

/* BDMA and DMAMUX2 share RCC_AHB4ENR.BDMAEN (RM0433 8.7.43). */
static uint32_t Bdma_ClockOn(void)
{
    return ((RCC->AHB4ENR & RCC_AHB4ENR_BDMAEN) != 0U) ? 1U : 0U;
}

/* Channel flags (GIF, TCIF, HTIF, TEIF) of channel idx: reading ISR has no side effect. */
static uint32_t Bdma_Flags(uint32_t idx)
{
    return (BDMA->ISR >> (idx * BDMA_FLAG_WIDTH)) & BDMA_FLAG_ALL;
}

/* [a, a + n) inside [base, base + len), overflow-free (n >= 1). */
static uint32_t Bdma_Fits(uint32_t base, uint32_t len, uint32_t a, uint32_t n)
{
    return ((n <= len) && (a >= base) && ((a - base) <= (len - n))) ? 1U : 0U;
}

static uint32_t Bdma_Overlap(uint32_t a, uint32_t an, uint32_t b, uint32_t bn)
{
    /* both ranges validated inside one region: no wrap */
    return ((a < (b + bn)) && (b < (a + an))) ? 1U : 0U;
}

/* 1 when [a, a + n) is inside an APB4 / AHB4 window and does not touch the BDMA / DMAMUX2 blocks.
 */
static uint32_t Bdma_PeriphReach(uint32_t a, uint32_t n)
{
    uint32_t i;
    uint32_t ok = 0U;

    for (i = 0U; i < BDMA_PERIPH_WINDOW_COUNT; i++)
    {
        if (Bdma_Fits(bdma_periph_windows[i].base, bdma_periph_windows[i].size, a, n) != 0U)
        {
            ok = 1U;
        }
    }
    if ((ok != 0U) && (Bdma_Overlap(a, n, BDMA_BASE, BDMA_SELF_SIZE) != 0U))
    {
        ok = 0U;
    }
    return ok;
}

/* 1 for the nine peripheral requests of Table 128 (9..17). */
static uint32_t Bdma_ReqUsable(uint32_t req)
{
    return ((req >= BDMA_REQ_FIRST) && (req <= BDMA_REQ_LAST)) ? 1U : 0U;
}

/* 1 when the buffer does not touch the backup SRAM or RCC_AHB4ENR.BKPRAMEN is set. */
static uint32_t Bdma_BufClockOk(uint32_t addr, uint32_t size)
{
    uint32_t touches = Bdma_Fits(bdma_ram_regions[BDMA_RAM_REGION_BKP].base,
                                 bdma_ram_regions[BDMA_RAM_REGION_BKP].size, addr, size);

    return ((touches == 0U) || ((RCC->AHB4ENR & RCC_AHB4ENR_BKPRAMEN) != 0U)) ? 1U : 0U;
}

/* Every RAM buffer of cfg (memory 0, memory 1, M2M source) has its clock. cfg already validated. */
static uint32_t Bdma_CfgClockOk(const BDMA_ChannelConfig *cfg)
{
    uint32_t ok = Bdma_BufClockOk(cfg->mem_addr, cfg->mem_buf_size);

    if ((cfg->double_buffer != 0U) && (Bdma_BufClockOk(cfg->mem1_addr, cfg->mem1_buf_size) == 0U))
    {
        ok = 0U;
    }
    if ((cfg->dir == BDMA_DIR_M2M) &&
        (Bdma_BufClockOk(cfg->periph_addr, cfg->periph_buf_size) == 0U))
    {
        ok = 0U;
    }
    return ok;
}

/* Same non-zero request programmed on another DMAMUX2 channel whose BDMA channel runs
 * (RM0433 17.4.4 Caution). 1 = request free. The BDMA clock is on (checked by the caller). */
static uint32_t Bdma_RequestFree(uint32_t idx, uint32_t req)
{
    uint32_t j;
    uint32_t free_ = 1U;

    for (j = 0U; j < BDMA_CHANNEL_COUNT; j++)
    {
        if ((j != idx) && ((bdma_mux[j]->CCR & BDMA_MUX_REQ_ID_MASK) == req) &&
            ((bdma_chan[j]->CCR & BDMA_CCR_EN) != 0U))
        {
            free_ = 0U;
        }
    }
    return free_;
}

/* Finish cross-check: cfg belongs to this channel (addresses, direction and format fields; CNDTR
 * can only have counted down from cfg->count). Buffer sizes and a larger count cannot be checked.
 */
static uint32_t Bdma_Matches(const BDMA_Channel_TypeDef *channel, const BDMA_ChannelConfig *cfg,
                             uint32_t ccr_expected)
{
    uint32_t ok = ((channel->CM0AR == cfg->mem_addr) && (channel->CPAR == cfg->periph_addr) &&
                   ((channel->CCR & BDMA_CCR_COMPARE) == (ccr_expected & BDMA_CCR_COMPARE)) &&
                   ((channel->CNDTR & BDMA_CNDTR_NDT_Msk) <= cfg->count))
                      ? 1U
                      : 0U;

    if ((cfg->double_buffer != 0U) && (channel->CM1AR != cfg->mem1_addr))
    {
        ok = 0U;
    }
    return ok;
}

/* One memory buffer (rules of the contract "Bellek ve cevre birimi erisimi"): inside SRAM4 or
 * backup SRAM, covers the transfer, 32-byte aligned address and size. */
static SPL_Status Bdma_CheckMem(uint32_t addr, uint32_t size, uint32_t need)
{
    uint32_t i;
    uint32_t hit = 0U;

    SPL_REQUIRE(size >= need, SPL_ERR_PARAM); /* need >= 1: an empty buffer is rejected here */
    for (i = 0U; i < BDMA_RAM_REGION_COUNT; i++)
    {
        if (Bdma_Fits(bdma_ram_regions[i].base, bdma_ram_regions[i].size, addr, size) != 0U)
        {
            hit = 1U;
        }
    }
    SPL_REQUIRE(hit != 0U, SPL_ERR_PARAM); /* AXI SRAM, SRAM1..3, flash, TCM, external, crossing */
    SPL_REQUIRE((addr % BDMA_CACHE_LINE) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((size % BDMA_CACHE_LINE) == 0U,
                SPL_ERR_PARAM); /* line sharing; rule independent of the D-cache state */
    return SPL_OK;
}

/* Every PARAM rule of BDMA_ChannelStart (also used by BDMA_ChannelFinish). */
static SPL_Status Bdma_CheckConfig(const BDMA_ChannelConfig *cfg)
{
    uint32_t dir = (uint32_t)cfg->dir;
    uint32_t ps = (uint32_t)cfg->psize;
    uint32_t ms = (uint32_t)cfg->msize;
    uint32_t pb;
    uint32_t mb;
    uint32_t need;
    SPL_Status st;

    SPL_REQUIRE(dir <= BDMA_DIR_LAST, SPL_ERR_PARAM);
    SPL_REQUIRE(ps <= BDMA_SIZE_LAST, SPL_ERR_PARAM); /* PSIZE = 11 is reserved */
    SPL_REQUIRE(ms <= BDMA_SIZE_LAST, SPL_ERR_PARAM);
    SPL_REQUIRE((uint32_t)cfg->priority <= BDMA_PRIO_LAST, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->pinc <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->minc <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->circular <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->double_buffer <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->irq_mask & ~BDMA_FLAG_EVENTS) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->count != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->count <= BDMA_NDT_MAX,
                SPL_ERR_PARAM); /* NDT 0 serves no transaction (RM0433 16.6.4) */
    SPL_REQUIRE(!((dir == (uint32_t)BDMA_DIR_M2M) && (cfg->circular != 0U)),
                SPL_ERR_PARAM); /* MEM2MEM and CIRC not both high (16.4.5, 16.6.3) */
    SPL_REQUIRE(!((cfg->double_buffer != 0U) && (cfg->circular == 0U)),
                SPL_ERR_PARAM); /* DBM needs CIRC (16.6.3); with the M2M rule this also keeps DBM
                                   out of M2M */
    SPL_REQUIRE((dir == (uint32_t)BDMA_DIR_M2M) == (cfg->request == BDMA_REQ_NONE), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->request == BDMA_REQ_NONE) || (Bdma_ReqUsable(cfg->request) != 0U),
                SPL_ERR_PARAM); /* 1-8 request generator, 18-31 reserved, > 31 */
    pb = (uint32_t)1U << ps;
    mb = (uint32_t)1U << ms;
    SPL_REQUIRE((cfg->periph_addr % pb) == 0U, SPL_ERR_PARAM);
    /* Memory addresses are 32-byte aligned (Bdma_CheckMem), which implies the MSIZE alignment of
     * RM0433 16.4.3 Note. */
    need = (cfg->minc != 0U) ? (cfg->count * mb) : mb;
    st = Bdma_CheckMem(cfg->mem_addr, cfg->mem_buf_size, need);
    if (st != SPL_OK)
    {
        return st;
    }
    if (cfg->double_buffer != 0U)
    {
        st = Bdma_CheckMem(cfg->mem1_addr, cfg->mem1_buf_size, need);
        if (st != SPL_OK)
        {
            return st;
        }
        SPL_REQUIRE(Bdma_Overlap(cfg->mem_addr, cfg->mem_buf_size, cfg->mem1_addr,
                                 cfg->mem1_buf_size) == 0U,
                    SPL_ERR_PARAM); /* the two memories of a double buffer must differ */
    }
    else
    {
        SPL_REQUIRE((cfg->mem1_addr == 0U) && (cfg->mem1_buf_size == 0U),
                    SPL_ERR_PARAM); /* CM1AR is not used without DBM: no ignored field */
    }
    need = (cfg->pinc != 0U) ? (cfg->count * pb) : pb;
    if (dir == (uint32_t)BDMA_DIR_M2M)
    {
        st = Bdma_CheckMem(cfg->periph_addr, cfg->periph_buf_size, need);
        if (st != SPL_OK)
        {
            return st;
        }
        SPL_REQUIRE(Bdma_Overlap(cfg->periph_addr, cfg->periph_buf_size, cfg->mem_addr,
                                 cfg->mem_buf_size) == 0U,
                    SPL_ERR_PARAM); /* overlapping copy undefined (v0.3 review k-11) */
    }
    else
    {
        SPL_REQUIRE(cfg->periph_buf_size == 0U, SPL_ERR_PARAM);
        SPL_REQUIRE(Bdma_PeriphReach(cfg->periph_addr, need) != 0U,
                    SPL_ERR_PARAM); /* only D3 peripherals (APB4 / AHB4), not BDMA itself */
    }
    return SPL_OK;
}

/* CCR value without EN (CT = 0: the first transfer targets memory 0). cfg already validated. */
static uint32_t Bdma_Ccr(const BDMA_ChannelConfig *cfg)
{
    uint32_t dir = (uint32_t)cfg->dir;

    return ((uint32_t)cfg->priority << BDMA_CCR_PL_Pos) |
           ((uint32_t)cfg->msize << BDMA_CCR_MSIZE_Pos) |
           ((uint32_t)cfg->psize << BDMA_CCR_PSIZE_Pos) | ((cfg->minc != 0U) ? BDMA_CCR_MINC : 0U) |
           ((cfg->pinc != 0U) ? BDMA_CCR_PINC : 0U) | ((cfg->circular != 0U) ? BDMA_CCR_CIRC : 0U) |
           ((dir == (uint32_t)BDMA_DIR_M2P) ? BDMA_CCR_DIR : 0U) |
           ((dir == (uint32_t)BDMA_DIR_M2M) ? BDMA_CCR_MEM2MEM : 0U) |
           ((cfg->double_buffer != 0U) ? BDMA_CCR_DBM : 0U) |
           (((cfg->irq_mask & BDMA_FLAG_TC) != 0U) ? BDMA_CCR_TCIE : 0U) |
           (((cfg->irq_mask & BDMA_FLAG_HT) != 0U) ? BDMA_CCR_HTIE : 0U) |
           (((cfg->irq_mask & BDMA_FLAG_TE) != 0U) ? BDMA_CCR_TEIE : 0U);
}

/* EN = 1 on entry (code review O-2): a normal transfer still counting down ends by itself (BUSY);
 * a finished normal transfer (NDT = 0, EN stays 1) or a circular ring needs BDMA_ChannelStop
 * (STATE). */
static SPL_Status Bdma_RunningCode(const BDMA_Channel_TypeDef *channel)
{
    return (((channel->CCR & BDMA_CCR_CIRC) != 0U) || ((channel->CNDTR & BDMA_CNDTR_NDT_Msk) == 0U))
               ? SPL_ERR_STATE
               : SPL_BUSY;
}

SPL_Status BDMA_ChannelStart(BDMA_Channel_TypeDef *channel, const BDMA_ChannelConfig *cfg)
{
    uint32_t idx = Bdma_Index(channel);
    uint32_t ccr;
    uint32_t ic = 0U;
    uint32_t dc = 0U;
    SPL_Status st;

    SPL_REQUIRE(idx < BDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    st = Bdma_CheckConfig(cfg);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(Bdma_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Bdma_CfgClockOk(cfg) != 0U, SPL_ERR_STATE); /* backup SRAM clock */
    /* Result: an unacknowledged transfer error; EN cannot be set while TEIF is set (16.4.5). */
    if ((Bdma_Flags(idx) & BDMA_FLAG_TE) != 0U)
    {
        return SPL_ERR_HW;
    }
    /* Code review O-2 (provisional, onay bekliyor): EN is a hardware-driven bit, so this is a
     * result (plain check, every level). A normal transfer in progress ends by itself: BUSY. EN
     * stays 1 after the last transfer of a normal transfer (RM0433 16.4.5) and a circular ring
     * never ends: waiting does not help, so STATE (call BDMA_ChannelStop). */
    if ((channel->CCR & BDMA_CCR_EN) != 0U)
    {
        return Bdma_RunningCode(channel);
    }
    /* Code review O-1: a flag is set by hardware: result, every level. A stale TC / HT / GI flag is
     * not cleared silently (BDMA_ChannelClearFlags first). */
    if (Bdma_Flags(idx) != 0U)
    {
        return SPL_ERR_STATE;
    }
    SPL_REQUIRE((cfg->request == BDMA_REQ_NONE) || (Bdma_RequestFree(idx, cfg->request) != 0U),
                SPL_ERR_STATE);
    ccr = Bdma_Ccr(cfg);
    st = CACHE_GetEnabled(&ic, &dc);
    if (st != SPL_OK)
    {
        return st;
    }
    if (dc != 0U)
    {
        /* CPU -> DMA hand-over: buffers BDMA reads are cleaned, buffers BDMA writes are cleaned and
         * invalidated (contract "Onbellek bakimi"). Maintenance ends with DSB + ISB. */
        if (cfg->dir == BDMA_DIR_M2M)
        {
            st = CACHE_CleanDCacheByAddr((volatile void *)(uintptr_t)cfg->periph_addr,
                                         cfg->periph_buf_size);
        }
        if (st == SPL_OK)
        {
            st = (cfg->dir == BDMA_DIR_M2P)
                     ? CACHE_CleanDCacheByAddr((volatile void *)(uintptr_t)cfg->mem_addr,
                                               cfg->mem_buf_size)
                     : CACHE_CleanInvalidateDCacheByAddr((volatile void *)(uintptr_t)cfg->mem_addr,
                                                         cfg->mem_buf_size);
        }
        if ((st == SPL_OK) && (cfg->double_buffer != 0U))
        {
            st = (cfg->dir == BDMA_DIR_M2P)
                     ? CACHE_CleanDCacheByAddr((volatile void *)(uintptr_t)cfg->mem1_addr,
                                               cfg->mem1_buf_size)
                     : CACHE_CleanInvalidateDCacheByAddr((volatile void *)(uintptr_t)cfg->mem1_addr,
                                                         cfg->mem1_buf_size);
        }
        if (st != SPL_OK)
        {
            return st; /* internal invariant: pre-validated */
        }
    }
    /* RM0433 16.4.5 order (CPAR, CM0AR, CNDTR, CCR) and 17.4.3 (DMAMUX channel after the DMA
     * channel is configured, EN last). CCR is written twice: configuration with EN = 0, then EN = 1
     * (RM 16.4.5: "separated write accesses to the same BDMA_CCRx register"). */
    channel->CPAR = cfg->periph_addr;
    channel->CM0AR = cfg->mem_addr;
    if (cfg->double_buffer != 0U)
    {
        channel->CM1AR = cfg->mem1_addr;
    }
    channel->CNDTR = cfg->count;
    channel->CCR = ccr;
    /* ERRATA ES0392 2.5.4: one full store, SE = 0 with SPOL = 00 */
    bdma_mux[idx]->CCR = cfg->request;
    __DMB();
    channel->CCR = ccr | BDMA_CCR_EN;
    return SPL_OK;
}

SPL_Status BDMA_ChannelStop(BDMA_Channel_TypeDef *channel)
{
    uint32_t idx = Bdma_Index(channel);
    uint32_t r;

    SPL_REQUIRE(idx < BDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(Bdma_ClockOn() != 0U, SPL_ERR_STATE);
    r = channel->CCR;
    if ((r & BDMA_CCR_EN) == 0U)
    {
        return SPL_OK;
    }
    /* No W1C/trigger bit in CCR; CT is read-only while EN = 1, the other fields are written back
     * unchanged. */
    channel->CCR = r & ~BDMA_CCR_EN;
    /* METHOD 1.3 exception: BUSY after a write (EN reads 0 only when the channel is disabled). */
    return ((channel->CCR & BDMA_CCR_EN) != 0U) ? SPL_BUSY : SPL_OK;
}

SPL_Status BDMA_ChannelGetStatus(BDMA_Channel_TypeDef *channel, BDMA_ChannelStatus *st)
{
    uint32_t idx = Bdma_Index(channel);
    uint32_t flags;
    uint32_t ccr;

    SPL_REQUIRE(idx < BDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Bdma_ClockOn() != 0U, SPL_ERR_STATE);
    flags = Bdma_Flags(idx);
    ccr = channel->CCR;
    st->flags = flags;
    st->enabled = ((ccr & BDMA_CCR_EN) != 0U) ? 1U : 0U;
    st->remaining = channel->CNDTR & BDMA_CNDTR_NDT_Msk;
    st->target = ((ccr & BDMA_CCR_CT) != 0U) ? 1U : 0U;
    return ((flags & BDMA_FLAG_TE) != 0U) ? SPL_ERR_HW : SPL_OK;
}

SPL_Status BDMA_ChannelClearFlags(BDMA_Channel_TypeDef *channel, uint32_t flags)
{
    uint32_t idx = Bdma_Index(channel);

    SPL_REQUIRE(idx < BDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((flags & ~BDMA_FLAG_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Bdma_ClockOn() != 0U, SPL_ERR_STATE);
    /* ERRATA ES0392 2.4.1: CGIFx written while the channel is active can stop the automatic disable
     * at a transfer error and lose TEIF. */
    SPL_REQUIRE(!(((flags & BDMA_FLAG_GI) != 0U) && ((channel->CCR & BDMA_CCR_EN) != 0U)),
                SPL_ERR_STATE);
    BDMA->IFCR = flags << (idx * BDMA_FLAG_WIDTH); /* clear port: one store, own bits only */
    (void)BDMA->ISR;                               /* METHOD 1.7: side-effect-free read back */
    return SPL_OK;
}

SPL_Status BDMA_ChannelDeInit(BDMA_Channel_TypeDef *channel)
{
    uint32_t idx = Bdma_Index(channel);

    SPL_REQUIRE(idx < BDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(Bdma_ClockOn() != 0U, SPL_ERR_STATE);
    if ((channel->CCR & BDMA_CCR_EN) != 0U) /* code review O-2: hardware-driven bit, every level */
    {
        return Bdma_RunningCode(channel);
    }
    channel->CCR = 0U;
    channel->CNDTR = 0U;
    channel->CPAR = 0U;
    channel->CM0AR = 0U;
    channel->CM1AR = 0U;
    bdma_mux[idx]->CCR = 0U; /* ERRATA ES0392 2.5.4: one full store */
    /* EN = 0: the channel is inactive, so the CGIF clear of ES0392 2.4.1 cannot hit a live error */
    BDMA->IFCR = BDMA_FLAG_ALL << (idx * BDMA_FLAG_WIDTH);
    (void)BDMA->ISR;
    return SPL_OK;
}

SPL_Status BDMA_ChannelFinish(BDMA_Channel_TypeDef *channel, const BDMA_ChannelConfig *cfg,
                              BDMA_Part part)
{
    uint32_t idx = Bdma_Index(channel);
    uint32_t pt = (uint32_t)part;
    uint32_t mb;
    uint32_t half = 0U;
    uint32_t ic = 0U;
    uint32_t dc = 0U;
    uint32_t cr;
    uint32_t flags;
    uint32_t addr;
    uint32_t size;
    SPL_Status st;

    SPL_REQUIRE(idx < BDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(pt <= BDMA_PART_LAST, SPL_ERR_PARAM);
    st = Bdma_CheckConfig(cfg);
    if (st != SPL_OK)
    {
        return st;
    }
    mb = (uint32_t)1U << (uint32_t)cfg->msize;
    if ((pt == (uint32_t)BDMA_PART_FIRST_HALF) || (pt == (uint32_t)BDMA_PART_SECOND_HALF))
    {
        uint32_t total = cfg->count * mb;

        half = total / 2U;
        SPL_REQUIRE(cfg->dir == BDMA_DIR_P2M, SPL_ERR_PARAM);
        SPL_REQUIRE(cfg->circular != 0U, SPL_ERR_PARAM);
        SPL_REQUIRE(cfg->double_buffer == 0U, SPL_ERR_PARAM); /* double buffer: BUF0 / BUF1 */
        SPL_REQUIRE(cfg->minc != 0U, SPL_ERR_PARAM);
        SPL_REQUIRE(total == (2U * half), SPL_ERR_PARAM);
        SPL_REQUIRE((half % BDMA_HALF_ALIGN) == 0U,
                    SPL_ERR_PARAM); /* the halves cover every byte, on line bounds */
    }
    if ((pt == (uint32_t)BDMA_PART_BUF0) || (pt == (uint32_t)BDMA_PART_BUF1))
    {
        SPL_REQUIRE(cfg->dir == BDMA_DIR_P2M, SPL_ERR_PARAM);
        SPL_REQUIRE(cfg->double_buffer != 0U, SPL_ERR_PARAM);
    }
    SPL_REQUIRE(Bdma_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Bdma_CfgClockOk(cfg) != 0U, SPL_ERR_STATE);
    /* Cross-check (PARAM) needs the clock: done after the clock STATE check. */
    SPL_REQUIRE(Bdma_Matches(channel, cfg, Bdma_Ccr(cfg)) != 0U, SPL_ERR_PARAM);
    cr = channel->CCR;
    flags = Bdma_Flags(idx);
    /* Result: a transfer error is a hardware event, not a caller error (RM0433 16.4.7: the faulty
     * channel is disabled by hardware, so EN = 0 and no completion flag). The data is not valid:
     * no maintenance, no BUSY, at every level. */
    if ((flags & BDMA_FLAG_TE) != 0U)
    {
        return SPL_ERR_HW;
    }
    /* A circular ring never ends: "all" of it is a caller sequence error while running. */
    SPL_REQUIRE(!(((cr & BDMA_CCR_EN) != 0U) && (pt == (uint32_t)BDMA_PART_ALL) &&
                  ((cr & BDMA_CCR_CIRC) != 0U)),
                SPL_ERR_STATE);
    if ((cr & BDMA_CCR_EN) != 0U)
    {
        /* Result checks: hardware progress. After the last transfer of a normal transfer EN may
         * stay 1 (RM0433 16.4.5 names only the transfer error as a hardware clear), TCIF marks it.
         */
        if ((pt == (uint32_t)BDMA_PART_ALL) && ((flags & BDMA_FLAG_TC) == 0U))
        {
            return SPL_BUSY;
        }
        if (((pt == (uint32_t)BDMA_PART_FIRST_HALF) && ((flags & BDMA_FLAG_HT) == 0U)) ||
            ((pt == (uint32_t)BDMA_PART_SECOND_HALF) && ((flags & BDMA_FLAG_TC) == 0U)))
        {
            return SPL_BUSY;
        }
        if (((pt == (uint32_t)BDMA_PART_BUF0) || (pt == (uint32_t)BDMA_PART_BUF1)) &&
            (((flags & BDMA_FLAG_TC) == 0U) ||
             (((cr & BDMA_CCR_CT) != 0U) == (pt == (uint32_t)BDMA_PART_BUF1))))
        {
            return SPL_BUSY; /* no TCIF yet, or the channel is writing this very memory (CT) */
        }
    }
    else
    {
        /* Code review O-3 (provisional, onay bekliyor): EN = 0 is reached by BDMA_ChannelStop or a
         * transfer error only (a normal end leaves EN = 1), so it proves nothing about completion.
         * Evidence is required at every level: the flag of the part, or for a whole normal transfer
         * NDT = 0 (RM0433 16.6.4: kept at zero when the programmed amount is reached; weaker after
         * an abort, RM 16.4.5, open item BDMA-A15). Nothing will progress (BDMA has no FIFO to
         * flush), so STATE, not BUSY (METHOD 1.14). */
        uint32_t proof;

        if (pt == (uint32_t)BDMA_PART_ALL)
        {
            proof =
                (((flags & BDMA_FLAG_TC) != 0U) ||
                 (((cr & BDMA_CCR_CIRC) == 0U) && ((channel->CNDTR & BDMA_CNDTR_NDT_Msk) == 0U)))
                    ? 1U
                    : 0U;
        }
        else if (pt == (uint32_t)BDMA_PART_FIRST_HALF)
        {
            proof = ((flags & BDMA_FLAG_HT) != 0U) ? 1U : 0U;
        }
        else
        {
            proof = ((flags & BDMA_FLAG_TC) != 0U) ? 1U : 0U; /* second half, BUF0, BUF1 */
        }
        if (proof == 0U)
        {
            return SPL_ERR_STATE;
        }
    }
    if (cfg->dir == BDMA_DIR_M2P)
    {
        return SPL_OK; /* BDMA only read memory */
    }
    st = CACHE_GetEnabled(&ic, &dc);
    if ((st != SPL_OK) || (dc == 0U))
    {
        return st;
    }
    addr = cfg->mem_addr;
    size = cfg->mem_buf_size;
    if (pt == (uint32_t)BDMA_PART_SECOND_HALF)
    {
        addr = cfg->mem_addr + half;
        size = half;
    }
    else if (pt == (uint32_t)BDMA_PART_FIRST_HALF)
    {
        size = half;
    }
    else if (pt == (uint32_t)BDMA_PART_BUF1)
    {
        addr = cfg->mem1_addr;
        size = cfg->mem1_buf_size;
    }
    else
    {
        /* ALL / BUF0: memory 0 whole buffer, the range BDMA_ChannelStart cleaned and invalidated */
    }
    st = CACHE_InvalidateDCacheByAddr((volatile void *)(uintptr_t)addr, size);
    if ((st == SPL_OK) && (pt == (uint32_t)BDMA_PART_ALL) && (cfg->double_buffer != 0U))
    {
        st = CACHE_InvalidateDCacheByAddr((volatile void *)(uintptr_t)cfg->mem1_addr,
                                          cfg->mem1_buf_size);
    }
    return st;
}
