/* MDMA channels 0..15 (Docs/v0.4_MDMA_CONTRACT.md, RM0433 Rev 9 section 14).
 * No static state, no waits. Port origin: none (BDMA / DMA1/2 are other IPs); structure and test
 * method follow Src/stm32h7_bdma.c, the register logic is written for RM0433 section 14.
 * Every validation is SPL_REQUIRE (FULL only); result checks (TEIF, BUSY, flash size, DSI line) are
 * plain returns. Every read and every check happens before the first register, node or cache
 * maintenance write; on error nothing is written. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_mdma.h"
#include "stm32h7_cache.h"
#include "stm32h7_flash.h"
#include "stm32h7_mdma_mem.h"

#define MDMA_CACHE_LINE 32U /* CACHE_LINE_SIZE; buffer rule independent of the D-cache state */
#define MDMA_NODE_ALIGN 8U  /* LAR[2:0] = 0 */
#define MDMA_BURST_FIXED_AXI_MAX                                                                   \
    4U                        /* SBURST / DBURST <= 100 on the AXI port with a fixed pointer */
#define MDMA_SRC_LAST 29U     /* Table 106: TSEL 0..29 */
#define MDMA_GIF_ALL 0xFFFFU  /* GISR0 GIF0..GIF15 */
#define MDMA_CCR_IRQ_SHIFT 1U /* CCR TEIE .. TCIE sit one bit above the CISR flags */
#define MDMA_INC_ENUM_ISVALID(v) (((v) == 0U) || ((v) == 2U) || ((v) == 3U))

static MDMA_Channel_TypeDef *const mdma_chan[MDMA_CHANNEL_COUNT] = {
    MDMA_Channel0,  MDMA_Channel1,  MDMA_Channel2,  MDMA_Channel3,  MDMA_Channel4,  MDMA_Channel5,
    MDMA_Channel6,  MDMA_Channel7,  MDMA_Channel8,  MDMA_Channel9,  MDMA_Channel10, MDMA_Channel11,
    MDMA_Channel12, MDMA_Channel13, MDMA_Channel14, MDMA_Channel15,
};

static uint32_t Mdma_Index(const MDMA_Channel_TypeDef *channel)
{
    uint32_t i;

    for (i = 0U; i < MDMA_CHANNEL_COUNT; i++)
    {
        if (mdma_chan[i] == channel)
        {
            return i;
        }
    }
    return MDMA_CHANNEL_COUNT;
}

/* Pure helpers (Tools/pure_checks.txt): arithmetic or plain register reads, no side effect. */

/* MDMA clock: RCC_AHB3ENR.MDMAEN. */
static uint32_t Mdma_ClockOn(void)
{
    return ((RCC->AHB3ENR & RCC_AHB3ENR_MDMAEN) != 0U) ? 1U : 0U;
}

/* Channel flags (TEIF, CTCIF, BRTIF, BTIF, TCIF): reading CISR has no side effect. */
static uint32_t Mdma_Flags(const MDMA_Channel_TypeDef *channel)
{
    return channel->CISR & MDMA_FLAG_ALL;
}

/* [a, a + n) inside [base, base + len), overflow-free (n >= 1). */
static uint32_t Mdma_Fits(uint32_t base, uint32_t len, uint32_t a, uint32_t n)
{
    /* a < base wraps to a huge (a - base): no separate lower bound test */
    return ((n <= len) && ((a - base) <= (len - n))) ? 1U : 0U;
}

static uint32_t Mdma_Overlap(uint32_t a, uint32_t an, uint32_t b, uint32_t bn)
{
    /* both ranges validated inside one region: no wrap */
    return ((a < (b + bn)) && (b < (a + an))) ? 1U : 0U;
}

/* 1 when [a, a + n) is inside a D1 / D2 / D3 peripheral window and does not touch the MDMA block.
 */
static uint32_t Mdma_PeriphReach(uint32_t a, uint32_t n)
{
    uint32_t i;
    uint32_t ok = 0U;

    for (i = 0U; i < MDMA_PERIPH_WINDOW_COUNT; i++)
    {
        if (Mdma_Fits(mdma_periph_windows[i].base, mdma_periph_windows[i].size, a, n) != 0U)
        {
            ok = 1U;
        }
    }
    if ((ok != 0U) && (Mdma_Overlap(a, n, MDMA_BASE, MDMA_SELF_SIZE) != 0U))
    {
        ok = 0U;
    }
    return ok;
}

/* Region class of [a, a + n) (MDMA_CLS_*); MDMA_CLS_NONE when unreachable or crossing regions. */
static uint32_t Mdma_Class(uint32_t a, uint32_t n)
{
    uint32_t i;
    uint32_t cls = MDMA_CLS_NONE;

    for (i = 0U; i < MDMA_TCM_REGION_COUNT; i++)
    {
        if (Mdma_Fits(mdma_tcm_regions[i].base, mdma_tcm_regions[i].size, a, n) != 0U)
        {
            cls = MDMA_CLS_TCM;
        }
    }
    for (i = 0U; i < MDMA_RAM_REGION_COUNT; i++)
    {
        if (Mdma_Fits(mdma_ram_regions[i].base, mdma_ram_regions[i].size, a, n) != 0U)
        {
            cls = MDMA_CLS_RAM;
        }
    }
    if (Mdma_Fits(FLASH_BANK1_BASE, (FLASH_END - FLASH_BANK1_BASE) + 1U, a, n) != 0U)
    {
        cls = MDMA_CLS_FLASH;
    }
    if (Mdma_PeriphReach(a, n) != 0U)
    {
        cls = MDMA_CLS_PERIPH;
    }
    return cls;
}

/* 1 when the range does not touch the backup SRAM or RCC_AHB4ENR.BKPRAMEN is set. */
static uint32_t Mdma_BkpOk(uint32_t a, uint32_t n)
{
    uint32_t touches = Mdma_Overlap(a, n, mdma_ram_regions[MDMA_RAM_REGION_BKP].base,
                                    mdma_ram_regions[MDMA_RAM_REGION_BKP].size);

    return ((touches == 0U) || ((RCC->AHB4ENR & RCC_AHB4ENR_BKPRAMEN) != 0U)) ? 1U : 0U;
}

/* Hull of one side of a block: every address the data size, the pointer steps and the block repeat
 * updates can touch. dst = 0: source side, 1: destination side. Returns 1 with [*lo, *lo + *len)
 * inside the 32-bit address space, else 0. Not a condition helper (writes its outputs). */
static uint32_t Mdma_Hull(const MDMA_Block *b, uint32_t dst, uint32_t *lo, uint32_t *len)
{
    uint32_t sz = (dst != 0U) ? (uint32_t)b->dst_size : (uint32_t)b->src_size;
    uint32_t inc = (dst != 0U) ? (uint32_t)b->dst_inc : (uint32_t)b->src_inc;
    uint32_t incos = (dst != 0U) ? (uint32_t)b->dst_inc_size : (uint32_t)b->src_inc_size;
    uint32_t upd = (dst != 0U) ? b->dst_update : b->src_update;
    uint32_t sub = (dst != 0U) ? b->dst_update_sub : b->src_update_sub;
    uint32_t addr = (dst != 0U) ? b->dst_addr : b->src_addr;
    uint32_t items = ((dst != 0U) && (b->pack != 0U)) ? (b->block_bytes >> sz)
                                                      : (b->block_bytes >> (uint32_t)b->src_size);
    uint32_t stb = (inc == (uint32_t)MDMA_INC_FIXED) ? 0U : ((uint32_t)1U << incos);
    uint32_t szb = (uint32_t)1U << sz;
    int64_t step = (int64_t)stb;
    int64_t span = ((int64_t)items - 1) * step;
    int64_t adv = (int64_t)items * step;
    int64_t d =
        (inc == (uint32_t)MDMA_INC_UP) ? adv : ((inc == (uint32_t)MDMA_INC_DOWN) ? -adv : 0);
    int64_t s0 = (int64_t)addr;
    int64_t s1;
    int64_t l0;
    int64_t l1;
    int64_t h0;
    int64_t h1;
    int64_t l;
    int64_t h;

    d += (sub != 0U) ? -(int64_t)upd : (int64_t)upd;
    s1 = s0 + ((int64_t)b->repeat_count * d);
    l0 = (inc == (uint32_t)MDMA_INC_DOWN) ? (s0 - span) : s0;
    h0 = ((inc == (uint32_t)MDMA_INC_DOWN) ? s0 : (s0 + span)) + (int64_t)szb;
    l1 = (inc == (uint32_t)MDMA_INC_DOWN) ? (s1 - span) : s1;
    h1 = ((inc == (uint32_t)MDMA_INC_DOWN) ? s1 : (s1 + span)) + (int64_t)szb;
    l = (l0 < l1) ? l0 : l1;
    h = (h0 > h1) ? h0 : h1;
    if ((l < 0) || (h > (int64_t)0x100000000LL))
    {
        return 0U;
    }
    *lo = (uint32_t)l;
    *len = (uint32_t)h - (uint32_t)l;
    return 1U;
}

/* One side of a block (rules that need the region class). bus rules: RM0433 14.5.6 notes. */
static SPL_Status Mdma_CheckSide(uint32_t cls, uint32_t size, uint32_t inc, uint32_t incos,
                                 uint32_t burst, uint32_t buffer_bytes)
{
    uint32_t bbytes = ((uint32_t)1U << burst) << size;

    if (cls == MDMA_CLS_TCM)
    {
        SPL_REQUIRE(size != (uint32_t)MDMA_SIZE_64, SPL_ERR_PARAM); /* TEIF */
        SPL_REQUIRE(inc != (uint32_t)MDMA_INC_FIXED, SPL_ERR_PARAM);
        SPL_REQUIRE((burst == 0U) || (incos == size),
                    SPL_ERR_PARAM); /* TCM burst: increment size = data size (<= 32 bits above) */
    }
    else
    {
        SPL_REQUIRE(!((inc == (uint32_t)MDMA_INC_FIXED) && (burst > MDMA_BURST_FIXED_AXI_MAX)),
                    SPL_ERR_PARAM);
    }
    SPL_REQUIRE((burst == 0U) || (bbytes < buffer_bytes),
                SPL_ERR_PARAM); /* the burst must be shorter than the buffer */
    return SPL_OK;
}

/* Cacheable RAM hull: 32-byte aligned address and size, whatever the D-cache state. */
static SPL_Status Mdma_CheckHullCache(uint32_t cls, uint32_t lo, uint32_t len)
{
    if (cls == MDMA_CLS_RAM)
    {
        SPL_REQUIRE((lo % MDMA_CACHE_LINE) == 0U, SPL_ERR_PARAM);
        SPL_REQUIRE((len % MDMA_CACHE_LINE) == 0U, SPL_ERR_PARAM);
    }
    return SPL_OK;
}

/* Every PARAM / UNSUPPORTED / ERR_HW rule of one block (also used by MDMA_ChannelFinish). */
static SPL_Status Mdma_CheckBlock(const MDMA_Block *b)
{
    uint32_t ss = (uint32_t)b->src_size;
    uint32_t ds = (uint32_t)b->dst_size;
    uint32_t si = (uint32_t)b->src_inc;
    uint32_t di = (uint32_t)b->dst_inc;
    uint32_t sb = (uint32_t)1U << ss;
    uint32_t db = (uint32_t)1U << ds;
    uint32_t slo = 0U;
    uint32_t slen = 0U;
    uint32_t dlo = 0U;
    uint32_t dlen = 0U;
    uint32_t sok;
    uint32_t dok;
    uint32_t scls;
    uint32_t dcls;
    uint32_t total = 0U;
    uint32_t bank = 0U;
    SPL_Status st;

    SPL_REQUIRE(ss <= (uint32_t)MDMA_SIZE_64, SPL_ERR_PARAM);
    SPL_REQUIRE(ds <= (uint32_t)MDMA_SIZE_64, SPL_ERR_PARAM);
    SPL_REQUIRE(MDMA_INC_ENUM_ISVALID(si), SPL_ERR_PARAM); /* 01 is reserved */
    SPL_REQUIRE(MDMA_INC_ENUM_ISVALID(di), SPL_ERR_PARAM);
    SPL_REQUIRE((uint32_t)b->src_inc_size <= (uint32_t)MDMA_SIZE_64, SPL_ERR_PARAM);
    SPL_REQUIRE((uint32_t)b->dst_inc_size <= (uint32_t)MDMA_SIZE_64, SPL_ERR_PARAM);
    SPL_REQUIRE((uint32_t)b->trigger_mode <= (uint32_t)MDMA_TRG_ALL, SPL_ERR_PARAM);
    SPL_REQUIRE((uint32_t)b->request_mode <= (uint32_t)MDMA_REQ_SOFTWARE, SPL_ERR_PARAM);
    SPL_REQUIRE((uint32_t)b->pad <= (uint32_t)MDMA_PAD_LEFT, SPL_ERR_PARAM); /* 11 reserved */
    SPL_REQUIRE(b->src_update_sub <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(b->dst_update_sub <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(b->pack <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(b->bufferable_write <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(b->src_burst <= MDMA_BURST_LOG2_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(b->dst_burst <= MDMA_BURST_LOG2_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(b->block_bytes != 0U, SPL_ERR_PARAM); /* BNDT 0 serves no transaction */
    SPL_REQUIRE(b->block_bytes <= MDMA_BLOCK_BYTES_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(b->repeat_count <= MDMA_REPEAT_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(b->src_update <= MDMA_UPDATE_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(b->dst_update <= MDMA_UPDATE_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(b->buffer_bytes != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(b->buffer_bytes <= MDMA_BUFFER_BYTES_MAX, SPL_ERR_PARAM);
    /* request line / acknowledge */
    if (b->request_mode == MDMA_REQ_SOFTWARE)
    {
        SPL_REQUIRE(b->hw_source == 0U, SPL_ERR_PARAM);
        SPL_REQUIRE((b->ack_addr == 0U) && (b->ack_data == 0U),
                    SPL_ERR_PARAM); /* a software request is not acknowledged (RM 14.5.5 SWRQ) */
    }
    else
    {
        SPL_REQUIRE(b->hw_source <= MDMA_SRC_LAST, SPL_ERR_PARAM);
        SPL_REQUIRE((b->ack_addr != 0U) || (b->ack_data == 0U), SPL_ERR_PARAM);
        SPL_REQUIRE((b->ack_addr % 4U) == 0U, SPL_ERR_PARAM);
        SPL_REQUIRE((b->ack_addr == 0U) || (Mdma_PeriphReach(b->ack_addr, 4U) != 0U),
                    SPL_ERR_PARAM);
    }
    /* padding / packing */
    SPL_REQUIRE((b->pad == MDMA_PAD_RIGHT_ZERO) || ((b->pack == 0U) && (ss != ds)), SPL_ERR_PARAM);
    /* sizes: block and buffer are multiples of both data sizes (BSE, TLEN) */
    SPL_REQUIRE((b->block_bytes % sb) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((b->block_bytes % db) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((b->buffer_bytes % sb) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((b->buffer_bytes % db) == 0U, SPL_ERR_PARAM);
    /* pointer step and block repeat update */
    SPL_REQUIRE((si == (uint32_t)MDMA_INC_FIXED) ? ((uint32_t)b->src_inc_size == 0U)
                                                 : ((uint32_t)b->src_inc_size >= ss),
                SPL_ERR_PARAM);
    SPL_REQUIRE((di == (uint32_t)MDMA_INC_FIXED) ? ((uint32_t)b->dst_inc_size == 0U)
                                                 : ((uint32_t)b->dst_inc_size >= ds),
                SPL_ERR_PARAM);
    SPL_REQUIRE((si != (uint32_t)MDMA_INC_FIXED) || (b->src_update == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE((di != (uint32_t)MDMA_INC_FIXED) || (b->dst_update == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE((b->repeat_count != 0U) || ((b->src_update == 0U) && (b->dst_update == 0U)),
                SPL_ERR_PARAM);
    SPL_REQUIRE((b->src_update != 0U) || (b->src_update_sub == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE((b->dst_update != 0U) || (b->dst_update_sub == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE((b->src_update % sb) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((b->dst_update % db) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((b->src_addr % sb) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((b->dst_addr % db) == 0U, SPL_ERR_PARAM);
    /* reach: hull of every access inside one region */
    sok = Mdma_Hull(b, 0U, &slo, &slen);
    dok = Mdma_Hull(b, 1U, &dlo, &dlen);
    SPL_REQUIRE((sok != 0U) && (dok != 0U),
                SPL_ERR_PARAM); /* the repeat walks out of the address space */
    scls = Mdma_Class(slo, slen);
    dcls = Mdma_Class(dlo, dlen);
    SPL_REQUIRE(scls != MDMA_CLS_NONE, SPL_ERR_PARAM);
    SPL_REQUIRE((dcls != MDMA_CLS_NONE) && (dcls != MDMA_CLS_FLASH),
                SPL_ERR_PARAM); /* unreachable, crossing, or flash as destination */
    SPL_REQUIRE(Mdma_Overlap(slo, slen, dlo, dlen) == 0U,
                SPL_ERR_PARAM); /* overlapping copy undefined (v0.3 review k-11) */
    st = Mdma_CheckHullCache(scls, slo, slen);
    if (st != SPL_OK)
    {
        return st;
    }
    st = Mdma_CheckHullCache(dcls, dlo, dlen);
    if (st != SPL_OK)
    {
        return st;
    }
    st = Mdma_CheckSide(scls, ss, si, (uint32_t)b->src_inc_size, b->src_burst, b->buffer_bytes);
    if (st != SPL_OK)
    {
        return st;
    }
    st = Mdma_CheckSide(dcls, ds, di, (uint32_t)b->dst_inc_size, b->dst_burst, b->buffer_bytes);
    if (st != SPL_OK)
    {
        return st;
    }
    if (scls == MDMA_CLS_FLASH)
    {
        /* Result: the flash size is read from the device (HW-006); unknown size is SPL_ERR_HW. */
        st = FLASH_GetSize(&total, &bank);
        if (st != SPL_OK)
        {
            return st;
        }
        SPL_REQUIRE((Mdma_Fits(FLASH_BANK1_BASE, bank, slo, slen) != 0U) ||
                        (Mdma_Fits(FLASH_BANK2_BASE, bank, slo, slen) != 0U),
                    SPL_ERR_PARAM);
    }
    /* Structural SKU: DSI is not on the H743 (checked after every PARAM rule, every level). */
    if ((b->hw_source == MDMA_SRC_DSI_TE) || (b->hw_source == MDMA_SRC_DSI_ER))
    {
        return SPL_ERR_UNSUPPORTED;
    }
    return SPL_OK;
}

/* STATE when a RAM range touches a D2 SRAM bank whose clock is off, or the backup SRAM with
 * BKPRAMEN = 0 (RM0433 8.5.9, 8.7.43; same rule as DMA1/2 and BDMA). */
static SPL_Status Mdma_CheckClocks(uint32_t a, uint32_t n)
{
    uint32_t i;
    uint32_t en = 0U;

    SPL_REQUIRE(Mdma_BkpOk(a, n) != 0U, SPL_ERR_STATE);
    if (Mdma_Overlap(a, n, mdma_ram_regions[MDMA_RAM_REGION_D2].base,
                     mdma_ram_regions[MDMA_RAM_REGION_D2].size) == 0U)
    {
        return SPL_OK;
    }
    for (i = 0U; i < DMA_D2_BANK_COUNT; i++)
    {
        if (Mdma_Overlap(a, n, dma_d2_banks[i].base, dma_d2_banks[i].size) != 0U)
        {
            SPL_Status st = RCC_GetPeriphClock(dma_d2_banks[i].clock, &en);

            if (st != SPL_OK)
            {
                return st;
            }
            SPL_REQUIRE(en != 0U, SPL_ERR_STATE);
        }
    }
    return SPL_OK;
}

static SPL_Status Mdma_CheckBlockClocks(const MDMA_Block *b)
{
    uint32_t lo = 0U;
    uint32_t len = 0U;
    SPL_Status st;

    (void)Mdma_Hull(b, 0U, &lo, &len);
    st = Mdma_CheckClocks(lo, len);
    if (st != SPL_OK)
    {
        return st;
    }
    (void)Mdma_Hull(b, 1U, &lo, &len);
    return Mdma_CheckClocks(lo, len);
}

/* Cache hand-over of one block. mode 0 (Start): cached source hull cleaned, cached destination hull
 * cleaned + invalidated; mode 1 (Finish): destination hull invalidated. TCM, flash and peripherals
 * are not cached. Hulls are 32-byte aligned (validated). */
static SPL_Status Mdma_Maintain(const MDMA_Block *b, uint32_t mode)
{
    uint32_t lo = 0U;
    uint32_t len = 0U;
    SPL_Status st = SPL_OK;

    if (mode == 0U)
    {
        (void)Mdma_Hull(b, 0U, &lo, &len);
        if (Mdma_Class(lo, len) == MDMA_CLS_RAM)
        {
            st = CACHE_CleanDCacheByAddr((volatile void *)(uintptr_t)lo, len);
        }
    }
    if (st != SPL_OK)
    {
        return st;
    }
    (void)Mdma_Hull(b, 1U, &lo, &len);
    if (Mdma_Class(lo, len) == MDMA_CLS_RAM)
    {
        st = (mode == 0U) ? CACHE_CleanInvalidateDCacheByAddr((volatile void *)(uintptr_t)lo, len)
                          : CACHE_InvalidateDCacheByAddr((volatile void *)(uintptr_t)lo, len);
    }
    return st;
}

/* Register images of one block (arithmetic on a validated block). */
static uint32_t Mdma_Tcr(const MDMA_Block *b)
{
    return (b->bufferable_write << MDMA_CTCR_BWM_Pos) |
           ((uint32_t)b->request_mode << MDMA_CTCR_SWRM_Pos) |
           ((uint32_t)b->trigger_mode << MDMA_CTCR_TRGM_Pos) |
           ((uint32_t)b->pad << MDMA_CTCR_PAM_Pos) | (b->pack << MDMA_CTCR_PKE_Pos) |
           ((b->buffer_bytes - 1U) << MDMA_CTCR_TLEN_Pos) | (b->dst_burst << MDMA_CTCR_DBURST_Pos) |
           (b->src_burst << MDMA_CTCR_SBURST_Pos) |
           ((uint32_t)b->dst_inc_size << MDMA_CTCR_DINCOS_Pos) |
           ((uint32_t)b->src_inc_size << MDMA_CTCR_SINCOS_Pos) |
           ((uint32_t)b->dst_size << MDMA_CTCR_DSIZE_Pos) |
           ((uint32_t)b->src_size << MDMA_CTCR_SSIZE_Pos) |
           ((uint32_t)b->dst_inc << MDMA_CTCR_DINC_Pos) |
           ((uint32_t)b->src_inc << MDMA_CTCR_SINC_Pos);
}

static uint32_t Mdma_Bndtr(const MDMA_Block *b)
{
    return (b->repeat_count << MDMA_CBNDTR_BRC_Pos) | (b->dst_update_sub << MDMA_CBNDTR_BRDUM_Pos) |
           (b->src_update_sub << MDMA_CBNDTR_BRSUM_Pos) | b->block_bytes;
}

static uint32_t Mdma_Brur(const MDMA_Block *b)
{
    return (b->dst_update << MDMA_CBRUR_DUV_Pos) | (b->src_update << MDMA_CBRUR_SUV_Pos);
}

/* CTBR: SBUS / DBUS derived from the address class (TCM = AHB port), TSEL. */
static uint32_t Mdma_Tbr(const MDMA_Block *b)
{
    uint32_t lo = 0U;
    uint32_t len = 0U;
    uint32_t r = b->hw_source;

    (void)Mdma_Hull(b, 0U, &lo, &len);
    if (Mdma_Class(lo, len) == MDMA_CLS_TCM)
    {
        r |= MDMA_CTBR_SBUS;
    }
    (void)Mdma_Hull(b, 1U, &lo, &len);
    if (Mdma_Class(lo, len) == MDMA_CLS_TCM)
    {
        r |= MDMA_CTBR_DBUS;
    }
    return r;
}

static uint32_t Mdma_CcrOf(const MDMA_ChannelConfig *cfg)
{
    return ((uint32_t)cfg->priority << MDMA_CCR_PL_Pos) | (cfg->irq_mask << MDMA_CCR_IRQ_SHIFT) |
           ((cfg->swap_bytes != 0U) ? MDMA_CCR_BEX : 0U) |
           ((cfg->swap_halfwords != 0U) ? MDMA_CCR_HEX : 0U) |
           ((cfg->swap_words != 0U) ? MDMA_CCR_WEX : 0U);
}

/* Blocks of one list: block count, every block, trigger mode consistency, endianness exchange
 * versus destination size. Shared by Start and Finish. */
static SPL_Status Mdma_CheckList(const MDMA_Block *blocks, uint32_t count,
                                 const MDMA_ChannelConfig *cfg)
{
    uint32_t i;
    uint32_t has_all = 0U;

    for (i = 0U; i < count; i++)
    {
        SPL_Status st = Mdma_CheckBlock(&blocks[i]);

        if (st != SPL_OK)
        {
            return st;
        }
        if (blocks[i].trigger_mode == MDMA_TRG_ALL)
        {
            has_all = 1U;
        }
        if (cfg != NULL)
        {
            SPL_REQUIRE((cfg->swap_bytes == 0U) || ((uint32_t)blocks[i].dst_size >= 1U),
                        SPL_ERR_PARAM);
            SPL_REQUIRE((cfg->swap_halfwords == 0U) || ((uint32_t)blocks[i].dst_size >= 2U),
                        SPL_ERR_PARAM);
            SPL_REQUIRE((cfg->swap_words == 0U) || ((uint32_t)blocks[i].dst_size >= 3U),
                        SPL_ERR_PARAM);
        }
    }
    if (has_all != 0U)
    {
        /* RM0433 14.3.13: with TRGM = 11 every loaded block keeps TRGM and SWRM */
        for (i = 1U; i < count; i++)
        {
            SPL_REQUIRE((blocks[i].trigger_mode == blocks[0].trigger_mode) &&
                            (blocks[i].request_mode == blocks[0].request_mode),
                        SPL_ERR_PARAM);
        }
    }
    return SPL_OK;
}

/* Node array: AXI-reachable cached RAM (never TCM, flash or peripherals), 8-byte aligned,
 * and no destination hull inside it. */
static SPL_Status Mdma_CheckNodes(const MDMA_Block *blocks, uint32_t count, const MDMA_Node *nodes)
{
    uint32_t i;
    uint32_t a;
    uint32_t n;
    uint32_t lo = 0U;
    uint32_t len = 0U;

    if (count == 1U)
    {
        SPL_REQUIRE(nodes == NULL, SPL_ERR_PARAM); /* no ignored argument */
        return SPL_OK;
    }
    SPL_REQUIRE(nodes != NULL, SPL_ERR_PARAM);
    a = (uint32_t)(uintptr_t)nodes;
    n = (count - 1U) * (uint32_t)sizeof(MDMA_Node);
    SPL_REQUIRE((a % MDMA_NODE_ALIGN) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Mdma_Class(a, n) == MDMA_CLS_RAM, SPL_ERR_PARAM);
    for (i = 0U; i < count; i++)
    {
        (void)Mdma_Hull(&blocks[i], 1U, &lo, &len);
        SPL_REQUIRE(Mdma_Overlap(lo, len, a, n) == 0U, SPL_ERR_PARAM);
    }
    return SPL_OK;
}

/* Node image of block i (i >= 1) and its link. */
static void Mdma_BuildNode(MDMA_Node *node, const MDMA_Block *b, uint32_t next)
{
    node->ctcr = Mdma_Tcr(b);
    node->cbndtr = Mdma_Bndtr(b);
    node->csar = b->src_addr;
    node->cdar = b->dst_addr;
    node->cbrur = Mdma_Brur(b);
    node->clar = next;
    node->ctbr = Mdma_Tbr(b);
    node->reserved = 0U;
    node->cmar = b->ack_addr;
    node->cmdr = b->ack_data;
}

SPL_Status MDMA_ChannelStart(MDMA_Channel_TypeDef *channel, const MDMA_ChannelConfig *cfg,
                             const MDMA_Block *blocks, uint32_t block_count, MDMA_Node *nodes)
{
    uint32_t idx = Mdma_Index(channel);
    uint32_t i;
    uint32_t ccr;
    uint32_t ic = 0U;
    uint32_t dc = 0U;
    uint32_t lar = 0U;
    SPL_Status st;

    SPL_REQUIRE(idx < MDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(blocks != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(block_count >= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(block_count <= MDMA_BLOCKS_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((uint32_t)cfg->priority <= (uint32_t)MDMA_PRIO_VERY_HIGH, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->irq_mask & ~MDMA_FLAG_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->swap_bytes <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->swap_halfwords <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->swap_words <= 1U, SPL_ERR_PARAM);
    st = Mdma_CheckList(blocks, block_count, cfg);
    if (st != SPL_OK)
    {
        return st;
    }
    st = Mdma_CheckNodes(blocks, block_count, nodes);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(Mdma_ClockOn() != 0U, SPL_ERR_STATE);
    for (i = 0U; i < block_count; i++)
    {
        st = Mdma_CheckBlockClocks(&blocks[i]);
        if (st != SPL_OK)
        {
            return st;
        }
    }
    if (block_count > 1U)
    {
        st = Mdma_CheckClocks((uint32_t)(uintptr_t)nodes,
                              (block_count - 1U) * (uint32_t)sizeof(MDMA_Node));
        if (st != SPL_OK)
        {
            return st;
        }
    }
    /* Result: an unacknowledged transfer error must not vanish under a new transfer. */
    if ((Mdma_Flags(channel) & MDMA_FLAG_TE) != 0U)
    {
        return SPL_ERR_HW;
    }
    /* Code review O-2 (provisional, onay bekliyor): EN is cleared by hardware at the end of the
     * transfer (RM0433 14.5.5), so EN = 1 is work in flight: a result, BUSY, nothing written, every
     * level (METHOD 1.14; same class as MDMA_ChannelFinish and MDMA_ChannelSwRequest). */
    if ((channel->CCR & MDMA_CCR_EN) != 0U)
    {
        return SPL_BUSY;
    }
    /* Code review O-1: a flag is set by hardware: result, every level. A stale flag is not cleared
     * silently; an enable needs cleared flags (RM0433 14.4). */
    if (Mdma_Flags(channel) != 0U)
    {
        return SPL_ERR_STATE;
    }
    ccr = Mdma_CcrOf(cfg);
    st = CACHE_GetEnabled(&ic, &dc);
    if (st != SPL_OK)
    {
        return st;
    }
    /* Nodes (plain memory writes) before the maintenance that publishes them. */
    for (i = 1U; i < block_count; i++)
    {
        Mdma_BuildNode(&nodes[i - 1U], &blocks[i],
                       (i < (block_count - 1U)) ? (uint32_t)(uintptr_t)&nodes[i] : 0U);
    }
    if (dc != 0U)
    {
        for (i = 0U; (st == SPL_OK) && (i < block_count); i++)
        {
            st = Mdma_Maintain(&blocks[i], 0U);
        }
        if ((st == SPL_OK) && (block_count > 1U))
        {
            /* clean is non-destructive: the node lines are rounded out to whole cache lines */
            uint32_t a = (uint32_t)(uintptr_t)nodes;
            uint32_t lo = a - (a % MDMA_CACHE_LINE);
            uint32_t hi = a + ((block_count - 1U) * (uint32_t)sizeof(MDMA_Node));

            hi = hi + (MDMA_CACHE_LINE - 1U);
            hi = hi - (hi % MDMA_CACHE_LINE);
            st = CACHE_CleanDCacheByAddr((volatile void *)(uintptr_t)lo, hi - lo);
        }
        if (st != SPL_OK)
        {
            return st; /* internal invariant: pre-validated */
        }
    }
    if (block_count > 1U)
    {
        lar = (uint32_t)(uintptr_t)&nodes[0];
    }
    /* RM0433 14.5: configuration while EN = 0, EN last. CCR is written twice (configuration, then
     * EN), as for BDMA. */
    channel->CTCR = Mdma_Tcr(&blocks[0]);
    channel->CBNDTR = Mdma_Bndtr(&blocks[0]);
    channel->CSAR = blocks[0].src_addr;
    channel->CDAR = blocks[0].dst_addr;
    channel->CBRUR = Mdma_Brur(&blocks[0]);
    channel->CLAR = lar;
    channel->CTBR = Mdma_Tbr(&blocks[0]);
    channel->CMAR = blocks[0].ack_addr;
    channel->CMDR = blocks[0].ack_data;
    channel->CCR = ccr;
    __DMB();
    channel->CCR = ccr | MDMA_CCR_EN;
    return SPL_OK;
}

SPL_Status MDMA_ChannelSwRequest(MDMA_Channel_TypeDef *channel)
{
    uint32_t idx = Mdma_Index(channel);

    SPL_REQUIRE(idx < MDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(Mdma_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((channel->CTCR & MDMA_CTCR_SWRM) != 0U, SPL_ERR_STATE);
    /* Result: EN is dropped by hardware at the end of the transfer or at a transfer error between
     * Start and this call (RM0433 14.5.5): a hardware event, not a caller error. */
    if ((channel->CCR & MDMA_CCR_EN) == 0U)
    {
        return ((Mdma_Flags(channel) & MDMA_FLAG_TE) != 0U) ? SPL_ERR_HW : SPL_ERR_STATE;
    }
    /* Result: the previous request is still active (CRQA is cleared by hardware when served). */
    if ((channel->CISR & MDMA_CISR_CRQA) != 0U)
    {
        return SPL_BUSY;
    }
    /* SWRQ is write-only (trigger): never written back from a read of CCR (METHOD 1.4). The
     * half-word at CCR + 2 holds only SWRQ (bit 0); EN and the enables are not touched. */
    *(volatile uint16_t *)((uintptr_t)&channel->CCR + 2U) = (uint16_t)1U;
    return SPL_OK;
}

SPL_Status MDMA_ChannelStop(MDMA_Channel_TypeDef *channel)
{
    uint32_t idx = Mdma_Index(channel);
    uint32_t r;

    SPL_REQUIRE(idx < MDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(Mdma_ClockOn() != 0U, SPL_ERR_STATE);
    r = channel->CCR;
    if ((r & MDMA_CCR_EN) == 0U)
    {
        return SPL_OK;
    }
    /* SWRQ reads 0 (write-only); the protected fields are written back unchanged, EN cleared. */
    channel->CCR = r & ~MDMA_CCR_EN;
    /* METHOD 1.3 exception: the buffer in flight completes first, EN reads 0 when ready. */
    if ((channel->CCR & MDMA_CCR_EN) != 0U)
    {
        return SPL_BUSY;
    }
    /* RM0433 14.3.15: before reprogramming the channel wait for CTCIF (ongoing buffer and FIFO
     * flush complete). EN = 0 without CTCIF or TEIF is hardware progress: result, every level. */
    return ((Mdma_Flags(channel) & (MDMA_FLAG_CTC | MDMA_FLAG_TE)) == 0U) ? SPL_BUSY : SPL_OK;
}

SPL_Status MDMA_ChannelGetStatus(MDMA_Channel_TypeDef *channel, MDMA_ChannelStatus *st)
{
    uint32_t idx = Mdma_Index(channel);
    uint32_t flags;
    uint32_t isr;
    uint32_t bndtr;

    SPL_REQUIRE(idx < MDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Mdma_ClockOn() != 0U, SPL_ERR_STATE);
    isr = channel->CISR;
    flags = isr & MDMA_FLAG_ALL;
    bndtr = channel->CBNDTR;
    st->flags = flags;
    st->request_active = ((isr & MDMA_CISR_CRQA) != 0U) ? 1U : 0U;
    st->enabled = ((channel->CCR & MDMA_CCR_EN) != 0U) ? 1U : 0U;
    st->block_remaining = bndtr & MDMA_CBNDTR_BNDT_Msk;
    st->repeat_remaining = (bndtr & MDMA_CBNDTR_BRC_Msk) >> MDMA_CBNDTR_BRC_Pos;
    st->error = channel->CESR;
    return ((flags & MDMA_FLAG_TE) != 0U) ? SPL_ERR_HW : SPL_OK;
}

SPL_Status MDMA_ChannelClearFlags(MDMA_Channel_TypeDef *channel, uint32_t flags)
{
    uint32_t idx = Mdma_Index(channel);

    SPL_REQUIRE(idx < MDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((flags & ~MDMA_FLAG_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Mdma_ClockOn() != 0U, SPL_ERR_STATE);
    channel->CIFCR = flags; /* clear port: one store, own channel */
    (void)channel->CISR;    /* METHOD 1.7: side-effect-free read back */
    return SPL_OK;
}

SPL_Status MDMA_ChannelDeInit(MDMA_Channel_TypeDef *channel)
{
    uint32_t idx = Mdma_Index(channel);

    SPL_REQUIRE(idx < MDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(Mdma_ClockOn() != 0U, SPL_ERR_STATE);
    if ((channel->CCR & MDMA_CCR_EN) != 0U) /* code review O-2: hardware-driven bit, every level */
    {
        return SPL_BUSY; /* MDMA_ChannelStop, then wait for EN = 0 and CTCIF */
    }
    channel->CCR = 0U; /* enables off first, then the rest, then the flags */
    channel->CTCR = 0U;
    channel->CBNDTR = 0U;
    channel->CSAR = 0U;
    channel->CDAR = 0U;
    channel->CBRUR = 0U;
    channel->CLAR = 0U;
    channel->CTBR = 0U;
    channel->CMAR = 0U;
    channel->CMDR = 0U;
    channel->CIFCR = MDMA_FLAG_ALL;
    (void)channel->CISR;
    return SPL_OK;
}

SPL_Status MDMA_ChannelFinish(MDMA_Channel_TypeDef *channel, const MDMA_Block *blocks,
                              uint32_t block_count)
{
    uint32_t idx = Mdma_Index(channel);
    uint32_t i;
    uint32_t ic = 0U;
    uint32_t dc = 0U;
    SPL_Status st;

    SPL_REQUIRE(idx < MDMA_CHANNEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(blocks != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(block_count >= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(block_count <= MDMA_BLOCKS_MAX, SPL_ERR_PARAM);
    st = Mdma_CheckList(blocks, block_count, NULL);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(Mdma_ClockOn() != 0U, SPL_ERR_STATE);
    /* Code review D-4: the transfer error is read before the clock STATE checks, so a block clock
     * switched off after the error cannot hide it at FULL (FAST has no clock check). */
    /* Result: a transfer error is a hardware event, not a caller error (RM0433 14.5.5: hardware
     * clears EN at a transfer error). The data is not valid: no maintenance, no BUSY, no OK, at
     * every level (same as BDMA_ChannelFinish and DMA_StreamFinish). */
    if ((Mdma_Flags(channel) & MDMA_FLAG_TE) != 0U)
    {
        return SPL_ERR_HW;
    }
    for (i = 0U; i < block_count; i++)
    {
        st = Mdma_CheckBlockClocks(&blocks[i]);
        if (st != SPL_OK)
        {
            return st;
        }
    }
    /* Result: hardware progress. EN is cleared by hardware at the end of the transfer. */
    if ((channel->CCR & MDMA_CCR_EN) != 0U)
    {
        return SPL_BUSY;
    }
    /* EN = 0 without CTCIF: the buffer in flight or the FIFO flush is not done yet
     * (RM0433 14.3.14, 14.3.15) or no transfer was started: hardware progress, BUSY at every
     * level. */
    if ((Mdma_Flags(channel) & MDMA_FLAG_CTC) == 0U)
    {
        return SPL_BUSY;
    }
    st = CACHE_GetEnabled(&ic, &dc);
    if ((st != SPL_OK) || (dc == 0U))
    {
        return st;
    }
    for (i = 0U; (st == SPL_OK) && (i < block_count); i++)
    {
        st = Mdma_Maintain(&blocks[i], 1U);
    }
    return st;
}

SPL_Status MDMA_GetGlobalFlags(uint32_t *mask)
{
    SPL_REQUIRE(mask != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Mdma_ClockOn() != 0U, SPL_ERR_STATE);
    *mask = MDMA->GISR0 & MDMA_GIF_ALL;
    return SPL_OK;
}
