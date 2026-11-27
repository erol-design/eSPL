/* DMA1/DMA2 streams + DMAMUX1 (Docs/v0.3_DMA_CONTRACT.md, RM0433 Rev 9 sections 15 and 17).
 * No static state, no waits. Every PARAM/UNSUPPORTED/STATE check and every read happens before
 * the first register or cache maintenance write; on error nothing is written. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_dma.h"
#include "stm32h7_cache.h"
#include "stm32h7_flash.h"
#include "stm32h7_rcc.h"
#include "stm32h7_dma_mem.h"

#define DMA_STREAM_COUNT 16U
#define DMA_STREAMS_PER_CTRL 8U
#define DMA_NDT_MAX 65535U
#define DMA_REQ_ID_MAX 127U  /* DMAREQ_ID[6:0], RM0433 17.6.1 (CMSIS mask is 8 bits) */
#define DMA_FS_EMPTY 4U      /* FCR.FS = 100: FIFO empty (RM0433 15.5.10) */
#define DMA_HALF_ALIGN 32U   /* half boundary on a cache line */
#define DMA_CACHE_LINE 32U   /* CACHE_LINE_SIZE; buffer rule independent of the D-cache state */
#define DMA_DIR_RESERVED 3U  /* DIR = 11 */
#define DMA_FIFO_MAX 4U      /* DMA_FIFO_TH_FULL */
#define DMA_ENUM_SIZE_MAX 2U /* DMA_SIZE_32 */
#define DMA_PRIO_MAX 3U
#define DMA_PART_MAX 2U

/* Request classes (contract "DMAMUX1 istek kimlikleri"). */
#define DMA_CLASS_INVALID 0U /* request generator 1-8, reserved 54 and 116-127, > 127 */
#define DMA_CLASS_NONE 1U    /* 0: memory-to-memory only */
#define DMA_CLASS_OTHER 2U
#define DMA_CLASS_UART 3U   /* TRBUFF = 1 (ERRATA ES0392 2.20.4) */
#define DMA_CLASS_ABSENT 4U /* CRYP/HASH 76-78: not on H743 */

typedef struct
{
    DMA_Stream_TypeDef *stream;
    DMAMUX_Channel_TypeDef *mux;
} DMA_StreamMap;

/* DMA1 stream n -> DMAMUX1 channel n, DMA2 stream n -> channel 8 + n (RM0433 17.3.2). */
static const DMA_StreamMap dma_map[DMA_STREAM_COUNT] = {
    {DMA1_Stream0, DMAMUX1_Channel0},  {DMA1_Stream1, DMAMUX1_Channel1},
    {DMA1_Stream2, DMAMUX1_Channel2},  {DMA1_Stream3, DMAMUX1_Channel3},
    {DMA1_Stream4, DMAMUX1_Channel4},  {DMA1_Stream5, DMAMUX1_Channel5},
    {DMA1_Stream6, DMAMUX1_Channel6},  {DMA1_Stream7, DMAMUX1_Channel7},
    {DMA2_Stream0, DMAMUX1_Channel8},  {DMA2_Stream1, DMAMUX1_Channel9},
    {DMA2_Stream2, DMAMUX1_Channel10}, {DMA2_Stream3, DMAMUX1_Channel11},
    {DMA2_Stream4, DMAMUX1_Channel12}, {DMA2_Stream5, DMAMUX1_Channel13},
    {DMA2_Stream6, DMAMUX1_Channel14}, {DMA2_Stream7, DMAMUX1_Channel15},
};

/* Flag shift of stream n & 3 inside LISR/HISR (RM0433 15.5.1-15.5.4). */
static const uint32_t dma_flag_shift[4] = {0U, 6U, 16U, 22U};

/* Values derived from a validated configuration. */
typedef struct
{
    uint32_t cr; /* CR without EN */
    uint32_t fcr;
    uint32_t pbytes;  /* PSIZE in bytes */
    uint32_t mem_ram; /* memory-side buffer is in a RAM region */
    uint32_t par_ram; /* M2M source buffer is in a RAM region */
} DMA_Plan;

static uint32_t DMA_Index(const DMA_Stream_TypeDef *stream)
{
    uint32_t i;

    for (i = 0U; i < DMA_STREAM_COUNT; i++)
    {
        if (dma_map[i].stream == stream)
        {
            return i;
        }
    }
    return DMA_STREAM_COUNT;
}

static DMA_TypeDef *DMA_Ctrl(uint32_t idx)
{
    return (idx < DMA_STREAMS_PER_CTRL) ? DMA1 : DMA2;
}

static RCC_PeriphId DMA_Clock(uint32_t idx)
{
    return (idx < DMA_STREAMS_PER_CTRL) ? RCC_PERIPH_DMA1 : RCC_PERIPH_DMA2;
}

/* Stream flag status register (LISR for streams 0-3, HISR for 4-7). */
static volatile uint32_t *DMA_Isr(uint32_t idx)
{
    DMA_TypeDef *d = DMA_Ctrl(idx);
    return ((idx % DMA_STREAMS_PER_CTRL) < 4U) ? &d->LISR : &d->HISR;
}

static volatile uint32_t *DMA_Ifcr(uint32_t idx)
{
    DMA_TypeDef *d = DMA_Ctrl(idx);
    return ((idx % DMA_STREAMS_PER_CTRL) < 4U) ? &d->LIFCR : &d->HIFCR;
}

static uint32_t DMA_Shift(uint32_t idx)
{
    return dma_flag_shift[idx % 4U];
}

static uint32_t DMA_Flags(uint32_t idx)
{
    return (*DMA_Isr(idx) >> DMA_Shift(idx)) & DMA_FLAG_ALL;
}

static uint32_t DMA_ReqClass(uint32_t req)
{
    uint32_t c = DMA_CLASS_OTHER;

    if (req == DMA_REQ_NONE)
    {
        c = DMA_CLASS_NONE;
    }
    else if ((req <= 8U) || (req == 54U) || (req > 115U))
    {
        c = DMA_CLASS_INVALID;
    }
    else if ((req >= 76U) && (req <= 78U))
    {
        c = DMA_CLASS_ABSENT;
    }
    else if (((req >= DMA_REQ_USART1_RX) && (req <= DMA_REQ_USART3_TX)) ||
             ((req >= DMA_REQ_UART4_RX) && (req <= DMA_REQ_UART5_TX)) ||
             (req == DMA_REQ_USART6_RX) || (req == DMA_REQ_USART6_TX) ||
             ((req >= DMA_REQ_UART7_RX) && (req <= DMA_REQ_UART8_TX)))
    {
        c = DMA_CLASS_UART;
    }
    else
    {
        /* OTHER */
    }
    return c;
}

/* [a, a + n) inside [base, base + len), overflow-free (n >= 1). */
static uint32_t DMA_Fits(uint32_t base, uint32_t len, uint32_t a, uint32_t n)
{
    return ((n <= len) && (a >= base) && ((a - base) <= (len - n))) ? 1U : 0U;
}

/* Memory buffer rules 1-7 (contract). *ram = 1 for a RAM region. */
static SPL_Status DMA_CheckMem(uint32_t addr, uint32_t size, uint32_t need, uint32_t is_dst,
                               uint32_t *ram)
{
    uint32_t i;
    uint32_t total = 0U;
    uint32_t bank = 0U;
    SPL_Status st;

    SPL_REQUIRE(size != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(size >= need, SPL_ERR_PARAM);
    for (i = 0U; i < DMA_RAM_REGION_COUNT; i++)
    {
        if (DMA_Fits(dma_ram_regions[i].base, dma_ram_regions[i].size, addr, size) != 0U)
        {
            SPL_REQUIRE((addr % DMA_CACHE_LINE) == 0U, SPL_ERR_PARAM);
            SPL_REQUIRE((size % DMA_CACHE_LINE) == 0U,
                        SPL_ERR_PARAM); /* line sharing; rule independent of the D-cache state */
            *ram = 1U;
            return SPL_OK;
        }
    }
    SPL_REQUIRE(addr >= DMA_FLASH_WINDOW_BASE, SPL_ERR_PARAM);
    SPL_REQUIRE(addr <= DMA_FLASH_WINDOW_LAST,
                SPL_ERR_PARAM); /* TCM, reserved, external, crossing a RAM region boundary */
    SPL_REQUIRE(is_dst == 0U, SPL_ERR_PARAM); /* DMA cannot write flash */
    st = FLASH_GetSize(&total, &bank);
    if (st != SPL_OK)
    {
        return st; /* HW-006: unknown size is SPL_ERR_HW */
    }
    SPL_REQUIRE(!((DMA_Fits(FLASH_BANK1_BASE, bank, addr, size) == 0U) &&
                  (DMA_Fits(FLASH_BANK2_BASE, bank, addr, size) == 0U)),
                SPL_ERR_PARAM);
    *ram = 0U;
    return SPL_OK;
}

static uint32_t DMA_Overlap(uint32_t a, uint32_t an, uint32_t b, uint32_t bn)
{
    /* both ranges validated inside one region: no wrap */
    return ((a < (b + bn)) && (b < (a + an))) ? 1U : 0U;
}

/* Every PARAM / UNSUPPORTED / ERR_HW rule of DMA_StreamStart (also used by DMA_StreamFinish). */
static SPL_Status DMA_CheckConfig(const DMA_StreamConfig *cfg, DMA_Plan *p)
{
    uint32_t dir = (uint32_t)cfg->dir;
    uint32_t ps = (uint32_t)cfg->psize;
    uint32_t ms = (uint32_t)cfg->msize;
    uint32_t fifo = (uint32_t)cfg->fifo;
    uint32_t cls;
    uint32_t pb;
    uint32_t mb;
    uint32_t need;
    uint32_t ram = 0U;
    SPL_Status st;

    SPL_REQUIRE(dir < DMA_DIR_RESERVED, SPL_ERR_PARAM);
    SPL_REQUIRE(ps <= DMA_ENUM_SIZE_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(ms <= DMA_ENUM_SIZE_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((uint32_t)cfg->priority <= DMA_PRIO_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(fifo <= DMA_FIFO_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->pinc <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->minc <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->circular <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->irq_mask & ~DMA_FLAG_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->count != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->count <= DMA_NDT_MAX,
                SPL_ERR_PARAM); /* NDT 0 serves no transaction (RM0433 15.5.6) */
    SPL_REQUIRE(!((fifo == (uint32_t)DMA_FIFO_DIRECT) && (ms != ps)),
                SPL_ERR_PARAM); /* direct mode: no packing (15.3.12); HW force not relied on */
    SPL_REQUIRE(!((dir == (uint32_t)DMA_DIR_M2M) &&
                  ((fifo == (uint32_t)DMA_FIFO_DIRECT) || (cfg->circular != 0U))),
                SPL_ERR_PARAM); /* 15.3.8 Note, 15.3.14, Table 115 */
    pb = (uint32_t)1U << ps;
    mb = (uint32_t)1U << ms;
    SPL_REQUIRE(!((pb < mb) && ((cfg->count % (mb / pb)) != 0U)), SPL_ERR_PARAM); /* Table 113 */
    cls = DMA_ReqClass(cfg->request);
    SPL_REQUIRE(cls != DMA_CLASS_INVALID, SPL_ERR_PARAM);
    SPL_REQUIRE((dir == (uint32_t)DMA_DIR_M2M) == (cls == DMA_CLASS_NONE), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->periph_addr % pb) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->mem_addr % mb) == 0U, SPL_ERR_PARAM); /* 15.3.8 */
    need = (cfg->minc != 0U) ? (cfg->count * pb) : mb;
    st = DMA_CheckMem(cfg->mem_addr, cfg->mem_buf_size, need,
                      (dir == (uint32_t)DMA_DIR_M2P) ? 0U : 1U, &ram);
    if (st != SPL_OK)
    {
        return st;
    }
    p->mem_ram = ram;
    p->par_ram = 0U;
    need = (cfg->pinc != 0U) ? (cfg->count * pb) : pb;
    if (dir == (uint32_t)DMA_DIR_M2M)
    {
        st = DMA_CheckMem(cfg->periph_addr, cfg->periph_buf_size, need, 0U, &ram);
        if (st != SPL_OK)
        {
            return st;
        }
        SPL_REQUIRE(DMA_Overlap(cfg->periph_addr, cfg->periph_buf_size, cfg->mem_addr,
                                cfg->mem_buf_size) == 0U,
                    SPL_ERR_PARAM); /* overlapping copy undefined (review k-11) */
        p->par_ram = ram;
    }
    else if ((cfg->periph_buf_size != 0U) ||
             (DMA_Fits(PERIPH_BASE, DMA_PERIPH_WINDOW_SIZE, cfg->periph_addr, need) == 0U))
    {
        return SPL_ERR_PARAM;
    }
    else
    {
        /* peripheral register inside the window */
    }
    if (cls == DMA_CLASS_ABSENT)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    p->pbytes = pb;
    p->fcr = ((fifo == (uint32_t)DMA_FIFO_DIRECT)
                  ? 0U
                  : (DMA_SxFCR_DMDIS | ((fifo - 1U) << DMA_SxFCR_FTH_Pos))) |
             (((cfg->irq_mask & DMA_FLAG_FE) != 0U) ? DMA_SxFCR_FEIE : 0U);
    p->cr = ((uint32_t)cfg->priority << DMA_SxCR_PL_Pos) | (ms << DMA_SxCR_MSIZE_Pos) |
            (ps << DMA_SxCR_PSIZE_Pos) | ((cfg->minc != 0U) ? DMA_SxCR_MINC : 0U) |
            ((cfg->pinc != 0U) ? DMA_SxCR_PINC : 0U) |
            ((cfg->circular != 0U) ? DMA_SxCR_CIRC : 0U) | (dir << DMA_SxCR_DIR_Pos) |
            (((cfg->irq_mask & DMA_FLAG_TC) != 0U) ? DMA_SxCR_TCIE : 0U) |
            (((cfg->irq_mask & DMA_FLAG_HT) != 0U) ? DMA_SxCR_HTIE : 0U) |
            (((cfg->irq_mask & DMA_FLAG_TE) != 0U) ? DMA_SxCR_TEIE : 0U) |
            (((cfg->irq_mask & DMA_FLAG_DME) != 0U) ? DMA_SxCR_DMEIE : 0U) |
            /* ERRATA ES0392 2.20.4: TRBUFF = 1 only on streams serving U(S)ART requests */
            ((cls == DMA_CLASS_UART) ? DMA_SxCR_TRBUFF : 0U);
    return SPL_OK;
}

static SPL_Status DMA_ClockOn(uint32_t idx, uint32_t *on)
{
    return RCC_GetPeriphClock(DMA_Clock(idx), on);
}

/* STATE when a touched D2 SRAM bank is not enabled for the CPU (bank rule 8, review O-2). */
static SPL_Status DMA_CheckD2(uint32_t addr, uint32_t size)
{
    uint32_t i;
    uint32_t en = 0U;
    SPL_Status st;

    if (DMA_Fits(dma_ram_regions[DMA_RAM_REGION_D2].base, dma_ram_regions[DMA_RAM_REGION_D2].size,
                 addr, size) == 0U)
    {
        return SPL_OK;
    }
    for (i = 0U; i < DMA_D2_BANK_COUNT; i++)
    {
        if (DMA_Overlap(addr, size, dma_d2_banks[i].base, dma_d2_banks[i].size) != 0U)
        {
            st = RCC_GetPeriphClock(dma_d2_banks[i].clock, &en);
            if (st != SPL_OK)
            {
                return st;
            }
            SPL_REQUIRE(en != 0U, SPL_ERR_STATE);
        }
    }
    return SPL_OK;
}

static SPL_Status DMA_CheckBuffersState(const DMA_StreamConfig *cfg)
{
    SPL_Status st = DMA_CheckD2(cfg->mem_addr, cfg->mem_buf_size);

    if ((st == SPL_OK) && (cfg->dir == DMA_DIR_M2M))
    {
        st = DMA_CheckD2(cfg->periph_addr, cfg->periph_buf_size);
    }
    return st;
}

/* Same non-zero request programmed on another DMAMUX1 channel whose stream runs (17.4.4 Caution).
 * Streams of a controller with its clock off are skipped (cannot run, DMA-A6). */
static SPL_Status DMA_RequestBusy(uint32_t idx, uint32_t req, uint32_t *busy)
{
    uint32_t on[2] = {0U, 0U};
    uint32_t j;
    SPL_Status st = RCC_GetPeriphClock(RCC_PERIPH_DMA1, &on[0]);

    if (st == SPL_OK)
    {
        st = RCC_GetPeriphClock(RCC_PERIPH_DMA2, &on[1]);
    }
    if (st != SPL_OK)
    {
        return st;
    }
    *busy = 0U;
    for (j = 0U; j < DMA_STREAM_COUNT; j++)
    {
        if ((j != idx) && (on[j / DMA_STREAMS_PER_CTRL] != 0U) &&
            ((dma_map[j].mux->CCR & DMAMUX_CxCR_DMAREQ_ID_Msk) == req) &&
            ((dma_map[j].stream->CR & DMA_SxCR_EN) != 0U))
        {
            *busy = 1U;
        }
    }
    return SPL_OK;
}

SPL_Status DMA_StreamStart(DMA_Stream_TypeDef *stream, const DMA_StreamConfig *cfg)
{
    uint32_t idx = DMA_Index(stream);
    DMA_Plan p = {0U, 0U, 0U, 0U, 0U};
    uint32_t ic = 0U;
    uint32_t dc = 0U;
    uint32_t on = 0U;
    uint32_t busy = 0U;
    SPL_Status st;

    SPL_REQUIRE(idx < DMA_STREAM_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    st = DMA_CheckConfig(cfg, &p);
    if (st != SPL_OK)
    {
        return st;
    }
    st = DMA_ClockOn(idx, &on);
    if ((st == SPL_OK) && (on == 0U))
    {
        st = SPL_ERR_STATE;
    }
    if (st == SPL_OK)
    {
        st = DMA_CheckBuffersState(cfg);
    }
    if (st != SPL_OK)
    {
        return st;
    }
    /* Code review O-2 (provisional, onay bekliyor): EN is hardware-driven (a normal transfer clears
     * it by itself): in flight is a result, every level. Normal mode ends by itself: BUSY; a
     * circular ring never does: STATE (DMA_StreamStop), as in DMA_StreamFinish. */
    if ((stream->CR & DMA_SxCR_EN) != 0U)
    {
        return ((stream->CR & DMA_SxCR_CIRC) != 0U) ? SPL_ERR_STATE : SPL_BUSY;
    }
    /* Code review O-1: stale flags are set by hardware: result, every level (15.5.5 Note): not
     * cleared silently. */
    if (DMA_Flags(idx) != 0U)
    {
        return SPL_ERR_STATE;
    }
    if (cfg->request != DMA_REQ_NONE)
    {
        st = DMA_RequestBusy(idx, cfg->request, &busy);
        if (st != SPL_OK)
        {
            return st;
        }
        SPL_REQUIRE(busy == 0U, SPL_ERR_STATE);
    }
    st = CACHE_GetEnabled(&ic, &dc);
    if (st != SPL_OK)
    {
        return st;
    }
    if (dc != 0U)
    {
        /* CPU -> DMA hand-over: buffers DMA reads are cleaned, buffers DMA writes are cleaned and
         * invalidated (contract "Onbellek bakimi"). Maintenance ends with DSB + ISB. */
        if (cfg->dir == DMA_DIR_M2M)
        {
            if (p.par_ram != 0U)
            {
                st = CACHE_CleanDCacheByAddr((volatile void *)(uintptr_t)cfg->periph_addr,
                                             cfg->periph_buf_size);
            }
        }
        if ((st == SPL_OK) && (p.mem_ram != 0U))
        {
            if (cfg->dir == DMA_DIR_M2P)
            {
                st = CACHE_CleanDCacheByAddr((volatile void *)(uintptr_t)cfg->mem_addr,
                                             cfg->mem_buf_size);
            }
            else
            {
                st = CACHE_CleanInvalidateDCacheByAddr((volatile void *)(uintptr_t)cfg->mem_addr,
                                                       cfg->mem_buf_size);
            }
        }
        if (st != SPL_OK)
        {
            return st; /* internal invariant: pre-validated */
        }
    }
    /* RM0433 17.4.3 order: stream fully configured except EN, then DMAMUX, then EN (HW-NNN
     * candidate: 15.3.19 lists DMAMUX before FCR/CR). */
    stream->PAR = cfg->periph_addr;
    stream->M0AR = cfg->mem_addr;
    stream->NDTR = cfg->count;
    stream->FCR = p.fcr;
    stream->CR = p.cr;
    /* ERRATA ES0392 2.5.4: one full store, SE = 0 with SPOL = 00 */
    dma_map[idx].mux->CCR = cfg->request;
    __DMB();
    stream->CR = p.cr | DMA_SxCR_EN;
    return SPL_OK;
}

SPL_Status DMA_StreamStop(DMA_Stream_TypeDef *stream)
{
    uint32_t idx = DMA_Index(stream);
    uint32_t on = 0U;
    uint32_t r;
    SPL_Status st;

    SPL_REQUIRE(idx < DMA_STREAM_COUNT, SPL_ERR_PARAM);
    st = DMA_ClockOn(idx, &on);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(on != 0U, SPL_ERR_STATE);
    r = stream->CR;
    if ((r & DMA_SxCR_EN) == 0U)
    {
        return SPL_OK;
    }
    /* No W1C/trigger bit in CR; forced fields read back equal the values written at start. */
    stream->CR = r & ~DMA_SxCR_EN;
    /* METHOD 1.3 exception: BUSY after a write (EN drops when the current transfer ends). */
    return ((stream->CR & DMA_SxCR_EN) != 0U) ? SPL_BUSY : SPL_OK;
}

SPL_Status DMA_StreamGetStatus(DMA_Stream_TypeDef *stream, DMA_StreamStatus *st)
{
    uint32_t idx = DMA_Index(stream);
    uint32_t on = 0U;
    uint32_t flags;
    SPL_Status s;

    SPL_REQUIRE(idx < DMA_STREAM_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    s = DMA_ClockOn(idx, &on);
    if (s != SPL_OK)
    {
        return s;
    }
    SPL_REQUIRE(on != 0U, SPL_ERR_STATE);
    flags = DMA_Flags(idx);
    st->flags = flags;
    st->enabled = ((stream->CR & DMA_SxCR_EN) != 0U) ? 1U : 0U;
    st->remaining = stream->NDTR & DMA_SxNDT_Msk;
    st->fifo_status = (stream->FCR & DMA_SxFCR_FS_Msk) >> DMA_SxFCR_FS_Pos;
    return ((flags & DMA_FLAG_ERRORS) != 0U) ? SPL_ERR_HW : SPL_OK;
}

SPL_Status DMA_StreamClearFlags(DMA_Stream_TypeDef *stream, uint32_t flags)
{
    uint32_t idx = DMA_Index(stream);
    uint32_t on = 0U;
    SPL_Status st;

    SPL_REQUIRE(idx < DMA_STREAM_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((flags & ~DMA_FLAG_ALL) == 0U, SPL_ERR_PARAM);
    st = DMA_ClockOn(idx, &on);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(on != 0U, SPL_ERR_STATE);
    *DMA_Ifcr(idx) = flags << DMA_Shift(idx); /* clear port: one store, own bits only */
    (void)*DMA_Isr(idx);                      /* METHOD 1.7: side-effect-free read back */
    return SPL_OK;
}

SPL_Status DMA_StreamDeInit(DMA_Stream_TypeDef *stream)
{
    uint32_t idx = DMA_Index(stream);
    uint32_t on = 0U;
    uint32_t cr;
    uint32_t fcr;
    uint32_t dir;
    SPL_Status st;

    SPL_REQUIRE(idx < DMA_STREAM_COUNT, SPL_ERR_PARAM);
    st = DMA_ClockOn(idx, &on);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(on != 0U, SPL_ERR_STATE);
    cr = stream->CR;
    if ((cr & DMA_SxCR_EN) != 0U) /* code review O-2: hardware-driven bit, every level */
    {
        return ((cr & DMA_SxCR_CIRC) != 0U) ? SPL_ERR_STATE : SPL_BUSY;
    }
    fcr = stream->FCR;
    dir = (cr & DMA_SxCR_DIR_Msk) >> DMA_SxCR_DIR_Pos;
    if ((dir != (uint32_t)DMA_DIR_M2P) && ((fcr & DMA_SxFCR_DMDIS) != 0U) &&
        (((fcr & DMA_SxFCR_FS_Msk) >> DMA_SxFCR_FS_Pos) != DMA_FS_EMPTY))
    {
        return SPL_BUSY; /* FIFO flush still running after EN = 0 (RM0433 15.3.14, review K-1) */
    }
    stream->CR = 0U;
    stream->NDTR = 0U;
    stream->PAR = 0U;
    stream->M0AR = 0U;
    stream->M1AR = 0U;
    stream->FCR = DMA_SxFCR_FTH_0; /* writable part of the reset value 0x21 */
    dma_map[idx].mux->CCR = 0U;    /* ERRATA ES0392 2.5.4: one full store */
    *DMA_Ifcr(idx) = DMA_FLAG_ALL << DMA_Shift(idx);
    (void)*DMA_Isr(idx);
    return SPL_OK;
}

/* Finish cross-check: cfg belongs to this stream (address, direction and format fields; NDTR can
 * only have counted down from cfg->count). mem_buf_size and a larger count cannot be checked. */
static uint32_t DMA_Matches(const DMA_Stream_TypeDef *stream, const DMA_StreamConfig *cfg,
                            uint32_t cr_expected)
{
    const uint32_t mask = DMA_SxCR_DIR_Msk | DMA_SxCR_PSIZE_Msk | DMA_SxCR_MSIZE_Msk |
                          DMA_SxCR_MINC | DMA_SxCR_PINC | DMA_SxCR_CIRC;

    return ((stream->M0AR == cfg->mem_addr) && (stream->PAR == cfg->periph_addr) &&
            ((stream->CR & mask) == (cr_expected & mask)) &&
            ((stream->NDTR & DMA_SxNDT_Msk) <= cfg->count))
               ? 1U
               : 0U;
}

SPL_Status DMA_StreamFinish(DMA_Stream_TypeDef *stream, const DMA_StreamConfig *cfg, DMA_Part part)
{
    uint32_t idx = DMA_Index(stream);
    DMA_Plan p = {0U, 0U, 0U, 0U, 0U};
    uint32_t pt = (uint32_t)part;
    uint32_t total = 0U;
    uint32_t half = 0U;
    uint32_t on = 0U;
    uint32_t ic = 0U;
    uint32_t dc = 0U;
    uint32_t cr;
    uint32_t flags;
    uint32_t addr;
    uint32_t size;
    SPL_Status st;

    SPL_REQUIRE(idx < DMA_STREAM_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(pt <= DMA_PART_MAX, SPL_ERR_PARAM);
    st = DMA_CheckConfig(cfg, &p);
    if (st != SPL_OK)
    {
        return st;
    }
    if (pt != (uint32_t)DMA_PART_ALL)
    {
        total = cfg->count * p.pbytes;
        half = total / 2U;
        SPL_REQUIRE(cfg->dir == DMA_DIR_P2M, SPL_ERR_PARAM);
        SPL_REQUIRE(cfg->circular != 0U, SPL_ERR_PARAM);
        SPL_REQUIRE(cfg->minc != 0U, SPL_ERR_PARAM);
        SPL_REQUIRE(total == (2U * half), SPL_ERR_PARAM);
        SPL_REQUIRE((half % DMA_HALF_ALIGN) == 0U,
                    SPL_ERR_PARAM); /* review O-1: the halves cover every byte, on line bounds */
    }
    st = DMA_ClockOn(idx, &on);
    if ((st == SPL_OK) && (on == 0U))
    {
        st = SPL_ERR_STATE;
    }
    if (st == SPL_OK)
    {
        st = DMA_CheckBuffersState(cfg);
    }
    if (st != SPL_OK)
    {
        return st;
    }
    /* Cross-check (PARAM) needs the clock: done after the clock STATE check. */
    SPL_REQUIRE(DMA_Matches(stream, cfg, p.cr) != 0U, SPL_ERR_PARAM);
    cr = stream->CR;
    flags = DMA_Flags(idx);
    /* Result: a transfer error is a hardware event (RM0433 15.3.20: the faulty stream is disabled
     * by hardware, EN = 0 and no TCIF). The data is not valid: no maintenance, no BUSY, every
     * level. */
    if ((flags & DMA_FLAG_TE) != 0U)
    {
        return SPL_ERR_HW;
    }
    if ((cr & DMA_SxCR_EN) != 0U)
    {
        if (pt == (uint32_t)DMA_PART_ALL)
        {
            /* normal mode ends by itself; a circular ring never does (15.3.10) */
            return ((cr & DMA_SxCR_CIRC) != 0U) ? SPL_ERR_STATE : SPL_BUSY;
        }
        if (((pt == (uint32_t)DMA_PART_FIRST_HALF) && ((flags & DMA_FLAG_HT) == 0U)) ||
            ((pt == (uint32_t)DMA_PART_SECOND_HALF) && ((flags & DMA_FLAG_TC) == 0U)))
        {
            return SPL_BUSY;
        }
    }
    else if ((cfg->dir != DMA_DIR_M2P) && ((flags & DMA_FLAG_TC) == 0U))
    {
        return SPL_BUSY; /* EN = 0 but the FIFO flush has not set TCIF yet (RM0433 15.3.14, K-1) */
    }
    else
    {
        /* data in the destination (or M2P: DMA only read memory) */
    }
    if ((cfg->dir == DMA_DIR_M2P) || (p.mem_ram == 0U))
    {
        return SPL_OK;
    }
    st = CACHE_GetEnabled(&ic, &dc);
    if ((st != SPL_OK) || (dc == 0U))
    {
        return st;
    }
    addr = cfg->mem_addr;
    size = cfg->mem_buf_size;
    if (pt == (uint32_t)DMA_PART_FIRST_HALF)
    {
        size = half;
    }
    else if (pt == (uint32_t)DMA_PART_SECOND_HALF)
    {
        addr = cfg->mem_addr + half;
        size = half;
    }
    else
    {
        /* whole buffer, the range DMA_StreamStart cleaned and invalidated */
    }
    return CACHE_InvalidateDCacheByAddr((volatile void *)(uintptr_t)addr, size);
}
