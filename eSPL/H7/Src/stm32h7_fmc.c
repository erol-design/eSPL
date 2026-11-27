/* FMC driver, v0.9 (Docs/v0.9_FMC_CONTRACT.md). One instance. No static state, no waits. Classes (METHOD 1.12): argument
 * checks and the STATE answers on software bits (FMCEN, SDCLK, CCLKEN / BURSTEN, SDCMR.MODE, SDRTR.COUNT, SDTRx) are
 * SPL_REQUIRE (FULL only); the answers on hardware status (SDSR.MODESx, BMAP = 11) are plain returns. Every register write
 * happens only after all checks passed. Reserved bits are written back as read. ES0392 2.6.x: caller duties and notes
 * (stm32h7_fmc.h); the NAND controller (2.6.2) is out of scope. */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_fmc.h"

/* FMC_BCRx fields written by FMC_NORSRAM_Init (MBKEN written 0). All other bits of BCR2..4 except the global positions are
 * reserved ("kept at reset value": 30:26, 23:22, 10, 7; bit 7 resets to 1, HW-957). */
#define FMC_BCR_FIELDS                                                                                                       \
    (FMC_BCRx_MBKEN | FMC_BCRx_MUXEN | FMC_BCRx_MTYP | FMC_BCRx_MWID | FMC_BCRx_FACCEN | FMC_BCRx_BURSTEN |                \
     FMC_BCRx_WAITPOL | FMC_BCRx_WAITCFG | FMC_BCRx_WREN | FMC_BCRx_WAITEN | FMC_BCRx_EXTMOD | FMC_BCRx_ASYNCWAIT |       \
     FMC_BCRx_CPSIZE | FMC_BCRx_CBURSTRW)
/* Global bits: valid in FMC_BCR1 only, "don't care" in BCR2..4 (written 0 there). */
#define FMC_BCR1_GLOBAL (FMC_BCR1_FMCEN | FMC_BCR1_BMAP | FMC_BCR1_WFDIS | FMC_BCR1_CCLKEN)
/* FMC_BTRx fields (bits 31:30 reserved). */
#define FMC_BTR_FIELDS                                                                                                       \
    (FMC_BTRx_ADDSET | FMC_BTRx_ADDHLD | FMC_BTRx_DATAST | FMC_BTRx_BUSTURN | FMC_BTRx_CLKDIV | FMC_BTRx_DATLAT |          \
     FMC_BTRx_ACCMOD)
/* FMC_BWTRx fields (bits 31:30 and 27:20 reserved, 27:20 reset to 1). */
#define FMC_BWTR_FIELDS (FMC_BWTRx_ADDSET | FMC_BWTRx_ADDHLD | FMC_BWTRx_DATAST | FMC_BWTRx_BUSTURN | FMC_BWTRx_ACCMOD)
/* FMC_BWTRx field reset values (reset value 0x0FFF FFFF: ACCMOD 0, every timing field all ones). */
#define FMC_BWTR_FIELDS_RESET (FMC_BWTRx_ADDSET | FMC_BWTRx_ADDHLD | FMC_BWTRx_DATAST | FMC_BWTRx_BUSTURN)

/* FMC_SDCRx: per-bank fields and the fields that exist only in FMC_SDCR1 (read only in SDCR2). Bits 31:15 reserved. */
#define FMC_SDCR_BANK (FMC_SDCRx_NC | FMC_SDCRx_NR | FMC_SDCRx_MWID | FMC_SDCRx_NB | FMC_SDCRx_CAS | FMC_SDCRx_WP)
#define FMC_SDCR_COMMON (FMC_SDCRx_SDCLK | FMC_SDCRx_RBURST | FMC_SDCRx_RPIPE)
/* FMC_SDTRx: all fields; TRC and TRP exist only in FMC_SDTR1 ("don't care" in SDTR2). Bits 31:28 reserved. */
#define FMC_SDTR_FIELDS                                                                                                      \
    (FMC_SDTRx_TMRD | FMC_SDTRx_TXSR | FMC_SDTRx_TRAS | FMC_SDTRx_TRC | FMC_SDTRx_TWR | FMC_SDTRx_TRP | FMC_SDTRx_TRCD)
#define FMC_SDTR_COMMON (FMC_SDTRx_TRC | FMC_SDTRx_TRP)
/* FMC_SDCMR.MRD is 14 bits (RM0433 22.9.5 bits 22:9 MRD[13:0]); CMSIS FMC_SDCMR_MRD_Msk covers 13 bits only (HW-963). */
#define FMC_SDCMR_MRD_14 (0x3FFFUL << FMC_SDCMR_MRD_Pos)
/* FMC_SDCMR fields (bits 31:23 reserved). */
#define FMC_SDCMR_FIELDS (FMC_SDCMR_MODE | FMC_SDCMR_CTB2 | FMC_SDCMR_CTB1 | FMC_SDCMR_NRFS | FMC_SDCMR_MRD_14)

#define FMC_FIELD4_MAX 15U
#define FMC_MRD_MAX 0x3FFFU
/* RM0433 22.7.4 "WAIT management": DATAST >= 4 fmc_ker_ck cycles + the longest NWAIT assertion time. */
#define FMC_ASYNC_WAIT_DATAST_MIN 4U
/* FMC_SDRTR: COUNT = refresh period / rows - 20 (RM safety margin of 20 SDCLK cycles). */
#define FMC_REFRESH_MARGIN 20U
/* RM SDRTR note: COUNT must not equal TWR + TRP + TRC + TRCD + 4 memory clock cycles. */
#define FMC_REFRESH_SUM_EXTRA 4U

/* Region bases (RM0433 22.6, Figure 98, Table 156). */
#define FMC_ADDR_0x6 0x60000000UL
#define FMC_ADDR_0x7 0x70000000UL
#define FMC_ADDR_0xC 0xC0000000UL
#define FMC_ADDR_0xD 0xD0000000UL
#define FMC_NORSRAM_STRIDE 0x04000000UL
#define FMC_BMAP_RESERVED 3U

/* BTCR[2(x-1)] = FMC_BCRx, BTCR[2(x-1)+1] = FMC_BTRx, BWTR[2(x-1)] = FMC_BWTRx (RM0433 22.7.6 offsets, CMSIS layout). */
static uint32_t Fmc_BcrIndex(uint32_t bank)
{
    return (bank - 1U) * 2U;
}

/* Compile-time check: the highest index fits CMSIS BTCR[] and BWTR[]. */
typedef char Fmc_BankIndexCheck[((((FMC_NORSRAM_BANK4 - 1U) * 2U) + 1U) <
                                  (sizeof(((FMC_Bank1_TypeDef *)0)->BTCR) / sizeof(((FMC_Bank1_TypeDef *)0)->BTCR[0]))) &&
                                         (((FMC_NORSRAM_BANK4 - 1U) * 2U) < (sizeof(((FMC_Bank1E_TypeDef *)0)->BWTR) /
                                                                            sizeof(((FMC_Bank1E_TypeDef *)0)->BWTR[0])))
                                     ? 1
                                     : -1];

/* PURE CHECK: FMC_BCR1.FMCEN read (plain register read). */
static uint8_t Fmc_Enabled(void)
{
    return (uint8_t)(((FMC_Bank1_R->BTCR[0] & FMC_BCR1_FMCEN) != 0U) ? 1U : 0U);
}

/* PURE CHECK: argument range. */
static uint8_t Fmc_Bool(uint8_t value)
{
    return (uint8_t)((value <= 1U) ? 1U : 0U);
}

/* PURE CHECK: NOR / PSRAM sub-bank number. */
static uint8_t Fmc_NorBankValid(uint32_t bank)
{
    return (uint8_t)(((bank >= FMC_NORSRAM_BANK1) && (bank <= FMC_NORSRAM_BANK4)) ? 1U : 0U);
}

/* PURE CHECK: FMC_BCRx field rules (contract table, RM0433 22.7.6). */
static uint8_t Fmc_InitValid(const FMC_NORSRAM_InitTypeDef *init)
{
    uint8_t ok = 1U;

    if ((init->mem_type > FMC_MEMTYPE_NOR) || (init->data_width > FMC_WIDTH_32))
    {
        ok = 0U;
    }
    /* CPSIZE: 000, 001, 010, 100 only (HW-958). */
    if ((init->cram_page != FMC_CRAM_PAGE_NONE) && (init->cram_page != FMC_CRAM_PAGE_128) &&
        (init->cram_page != FMC_CRAM_PAGE_256) && (init->cram_page != FMC_CRAM_PAGE_1024))
    {
        ok = 0U;
    }
    if ((Fmc_Bool(init->mux) == 0U) || (Fmc_Bool(init->flash_access) == 0U) || (Fmc_Bool(init->burst) == 0U) ||
        (Fmc_Bool(init->wait_polarity) == 0U) || (Fmc_Bool(init->wait_config) == 0U) ||
        (Fmc_Bool(init->write_enable) == 0U) || (Fmc_Bool(init->wait_enable) == 0U) ||
        (Fmc_Bool(init->extended_mode) == 0U) || (Fmc_Bool(init->async_wait) == 0U) || (Fmc_Bool(init->write_burst) == 0U))
    {
        ok = 0U;
    }
    /* MUXEN: "valid only with NOR and PSRAM memories". */
    if ((init->mux != 0U) && (init->mem_type == FMC_MEMTYPE_SRAM))
    {
        ok = 0U;
    }
    /* WAITCFG = 1: "not used for PSRAM". */
    if ((init->wait_config != 0U) && (init->mem_type == FMC_MEMTYPE_PSRAM))
    {
        ok = 0U;
    }
    /* BURSTEN: synchronous memories only (SRAM is asynchronous, Table 171). */
    if ((init->burst != 0U) && (init->mem_type == FMC_MEMTYPE_SRAM))
    {
        ok = 0U;
    }
    /* CBURSTRW and CPSIZE: PSRAM (CRAM) only. */
    if (((init->write_burst != 0U) || (init->cram_page != FMC_CRAM_PAGE_NONE)) && (init->mem_type != FMC_MEMTYPE_PSRAM))
    {
        ok = 0U;
    }
    return ok;
}

/* ADDSET minimum 1: muxed mode, mode D, mode 1 with PSRAM (ADDSET notes). */
static uint8_t Fmc_AddsetMin(const FMC_NORSRAM_InitTypeDef *init, uint8_t access_mode)
{
    uint8_t min = 0U;

    if (init->mux != 0U)
    {
        min = 1U;
    }
    if ((init->extended_mode != 0U) && (access_mode == FMC_ACCESS_MODE_D))
    {
        min = 1U;
    }
    if ((init->extended_mode == 0U) && (init->mem_type == FMC_MEMTYPE_PSRAM))
    {
        min = 1U;
    }
    return min;
}

/* Field ranges of one timing. is_write: FMC_BWTRx (no CLKDIV / DATLAT field: both must be 0). */
static uint8_t Fmc_TimingValid(const FMC_NORSRAM_TimingTypeDef *t, uint8_t addset_min, uint8_t is_write)
{
    uint8_t ok = 1U;

    if ((t->addr_setup > FMC_FIELD4_MAX) || (t->addr_setup < addset_min))
    {
        ok = 0U;
    }
    /* ADDHLD = 0000 and DATAST = 0 are reserved codes. */
    if ((t->addr_hold == 0U) || (t->addr_hold > FMC_FIELD4_MAX) || (t->data_setup == 0U))
    {
        ok = 0U;
    }
    if ((t->bus_turnaround > FMC_FIELD4_MAX) || (t->access_mode > FMC_ACCESS_MODE_D))
    {
        ok = 0U;
    }
    if (is_write != 0U)
    {
        if ((t->clk_div != 0U) || (t->data_latency != 0U))
        {
            ok = 0U;
        }
    }
    /* CLKDIV = 0000 is reserved (Table 166: clock divide ratio min 2, HW-962). */
    else if ((t->clk_div == 0U) || (t->clk_div > FMC_FIELD4_MAX) || (t->data_latency > FMC_FIELD4_MAX))
    {
        ok = 0U;
    }
    else
    {
        /* Read timing in range. */
    }
    return ok;
}

/* PURE CHECK: read and write timing rules (contract table). */
static uint8_t Fmc_TimingsValid(const FMC_NORSRAM_InitTypeDef *init, const FMC_NORSRAM_TimingTypeDef *timing,
                                const FMC_NORSRAM_TimingTypeDef *write_timing)
{
    uint8_t ok = Fmc_TimingValid(timing, Fmc_AddsetMin(init, timing->access_mode), 0U);

    /* "On PSRAMs the filled DATLAT must be set to 0". */
    if ((init->mem_type == FMC_MEMTYPE_PSRAM) && (timing->data_latency != 0U))
    {
        ok = 0U;
    }
    /* RM 22.7.4: NWAIT in asynchronous mode needs DATAST >= 4. */
    if ((init->async_wait != 0U) && (timing->data_setup < FMC_ASYNC_WAIT_DATAST_MIN))
    {
        ok = 0U;
    }
    if (init->extended_mode != 0U)
    {
        if ((write_timing == NULL) ||
            (Fmc_TimingValid(write_timing, Fmc_AddsetMin(init, write_timing->access_mode), 1U) == 0U) ||
            ((init->async_wait != 0U) && (write_timing->data_setup < FMC_ASYNC_WAIT_DATAST_MIN)))
        {
            ok = 0U;
        }
    }
    else if (write_timing != NULL)
    {
        ok = 0U;
    }
    else
    {
        /* EXTMOD = 0: BTRx gives the read and the write timing. */
    }
    return ok;
}

static uint32_t Fmc_BcrValue(const FMC_NORSRAM_InitTypeDef *init)
{
    uint32_t v = ((uint32_t)init->mux << FMC_BCRx_MUXEN_Pos);

    v |= ((uint32_t)init->mem_type << FMC_BCRx_MTYP_Pos);
    v |= ((uint32_t)init->data_width << FMC_BCRx_MWID_Pos);
    v |= ((uint32_t)init->flash_access << FMC_BCRx_FACCEN_Pos);
    v |= ((uint32_t)init->burst << FMC_BCRx_BURSTEN_Pos);
    v |= ((uint32_t)init->wait_polarity << FMC_BCRx_WAITPOL_Pos);
    v |= ((uint32_t)init->wait_config << FMC_BCRx_WAITCFG_Pos);
    v |= ((uint32_t)init->write_enable << FMC_BCRx_WREN_Pos);
    v |= ((uint32_t)init->wait_enable << FMC_BCRx_WAITEN_Pos);
    v |= ((uint32_t)init->extended_mode << FMC_BCRx_EXTMOD_Pos);
    v |= ((uint32_t)init->async_wait << FMC_BCRx_ASYNCWAIT_Pos);
    v |= ((uint32_t)init->cram_page << FMC_BCRx_CPSIZE_Pos);
    v |= ((uint32_t)init->write_burst << FMC_BCRx_CBURSTRW_Pos);
    return v;
}

/* FMC_BTRx layout; FMC_BWTRx has the same positions without CLKDIV / DATLAT (both 0, checked). */
static uint32_t Fmc_TimingValue(const FMC_NORSRAM_TimingTypeDef *t)
{
    uint32_t v = ((uint32_t)t->addr_setup << FMC_BTRx_ADDSET_Pos);

    v |= ((uint32_t)t->addr_hold << FMC_BTRx_ADDHLD_Pos);
    v |= ((uint32_t)t->data_setup << FMC_BTRx_DATAST_Pos);
    v |= ((uint32_t)t->bus_turnaround << FMC_BTRx_BUSTURN_Pos);
    v |= ((uint32_t)t->clk_div << FMC_BTRx_CLKDIV_Pos);
    v |= ((uint32_t)t->data_latency << FMC_BTRx_DATLAT_Pos);
    v |= ((uint32_t)t->access_mode << FMC_BTRx_ACCMOD_Pos);
    return v;
}

/* PURE CHECK: SDRAM bank number. */
static uint8_t Fmc_SdramBankValid(uint32_t bank)
{
    return (uint8_t)(((bank == FMC_SDRAM_BANK1) || (bank == FMC_SDRAM_BANK2)) ? 1U : 0U);
}

/* PURE CHECK: FMC_SDCRx codes (RM0433 22.9.5; reserved codes refused). */
static uint8_t Fmc_SdramInitValid(const FMC_SDRAM_InitTypeDef *init)
{
    uint8_t ok = 1U;

    if ((init->column_bits > 3U) || (init->row_bits > 2U) || (init->data_width > FMC_WIDTH_32))
    {
        ok = 0U;
    }
    if ((init->cas_latency == 0U) || (init->cas_latency > 3U) || (init->sdclk_period < 2U) || (init->sdclk_period > 3U) ||
        (init->read_pipe > 2U))
    {
        ok = 0U;
    }
    if ((Fmc_Bool(init->internal_banks) == 0U) || (Fmc_Bool(init->write_protect) == 0U) ||
        (Fmc_Bool(init->read_burst) == 0U))
    {
        ok = 0U;
    }
    return ok;
}

/* RM TWR note "TWR >= TRAS - TRCD and TWR >= TRC - TRCD - TRP" (cycles). In register codes (cycles TWR = twr + 1,
 * TRAS = tras + 2, TRCD = trcd + 1, TRC = trc + 1, TRP = trp + 1; signed, the right-hand sides may be negative):
 * twr >= tras - trcd and twr + 2 >= trc - trcd - trp. */
static uint8_t Fmc_TwrOk(uint32_t twr, uint32_t tras, uint32_t trcd, uint32_t trc, uint32_t trp)
{
    uint8_t ok = 1U;

    if ((int32_t)twr < ((int32_t)tras - (int32_t)trcd))
    {
        ok = 0U;
    }
    if (((int32_t)twr + 2) < ((int32_t)trc - (int32_t)trcd - (int32_t)trp))
    {
        ok = 0U;
    }
    return ok;
}

/* PURE CHECK: FMC_SDTRx codes 0..15 and the TWR rule of the new timing. */
static uint8_t Fmc_SdramTimingValid(const FMC_SDRAM_TimingTypeDef *t)
{
    uint8_t ok = 1U;

    if ((t->load_to_active > FMC_FIELD4_MAX) || (t->exit_self_refresh > FMC_FIELD4_MAX) ||
        (t->self_refresh_time > FMC_FIELD4_MAX) || (t->row_cycle > FMC_FIELD4_MAX) || (t->write_recovery > FMC_FIELD4_MAX) ||
        (t->rp_delay > FMC_FIELD4_MAX) || (t->rcd_delay > FMC_FIELD4_MAX))
    {
        ok = 0U;
    }
    if (Fmc_TwrOk(t->write_recovery, t->self_refresh_time, t->rcd_delay, t->row_cycle, t->rp_delay) == 0U)
    {
        ok = 0U;
    }
    return ok;
}

static uint32_t Fmc_Field(uint32_t reg, uint32_t msk, uint32_t pos)
{
    return (reg & msk) >> pos;
}

/* PURE CHECK: TRC and TRP are common (FMC_SDTR1). Initializing one bank changes them (bank 2) or is changed by them
 * (bank 1): the other bank's TWR / TRAS / TRCD, as programmed, must still meet the TWR rule with the resulting TRC / TRP
 * (plain register reads; a bank at reset values always passes). */
static uint8_t Fmc_OtherBankTwrOk(uint32_t bank, const FMC_SDRAM_TimingTypeDef *t)
{
    uint32_t other = FMC_Bank5_6_R->SDTR[(bank == FMC_SDRAM_BANK1) ? 1U : 0U];

    return Fmc_TwrOk(Fmc_Field(other, FMC_SDTRx_TWR_Msk, FMC_SDTRx_TWR_Pos),
                     Fmc_Field(other, FMC_SDTRx_TRAS_Msk, FMC_SDTRx_TRAS_Pos),
                     Fmc_Field(other, FMC_SDTRx_TRCD_Msk, FMC_SDTRx_TRCD_Pos), (uint32_t)t->row_cycle, (uint32_t)t->rp_delay);
}

static uint32_t Fmc_SdcrBankValue(const FMC_SDRAM_InitTypeDef *init)
{
    uint32_t v = ((uint32_t)init->column_bits << FMC_SDCRx_NC_Pos);

    v |= ((uint32_t)init->row_bits << FMC_SDCRx_NR_Pos);
    v |= ((uint32_t)init->data_width << FMC_SDCRx_MWID_Pos);
    v |= ((uint32_t)init->internal_banks << FMC_SDCRx_NB_Pos);
    v |= ((uint32_t)init->cas_latency << FMC_SDCRx_CAS_Pos);
    v |= ((uint32_t)init->write_protect << FMC_SDCRx_WP_Pos);
    return v;
}

static uint32_t Fmc_SdcrCommonValue(const FMC_SDRAM_InitTypeDef *init)
{
    uint32_t v = ((uint32_t)init->sdclk_period << FMC_SDCRx_SDCLK_Pos);

    v |= ((uint32_t)init->read_burst << FMC_SDCRx_RBURST_Pos);
    v |= ((uint32_t)init->read_pipe << FMC_SDCRx_RPIPE_Pos);
    return v;
}

static uint32_t Fmc_SdtrValue(const FMC_SDRAM_TimingTypeDef *t)
{
    uint32_t v = ((uint32_t)t->load_to_active << FMC_SDTRx_TMRD_Pos);

    v |= ((uint32_t)t->exit_self_refresh << FMC_SDTRx_TXSR_Pos);
    v |= ((uint32_t)t->self_refresh_time << FMC_SDTRx_TRAS_Pos);
    v |= ((uint32_t)t->row_cycle << FMC_SDTRx_TRC_Pos);
    v |= ((uint32_t)t->write_recovery << FMC_SDTRx_TWR_Pos);
    v |= ((uint32_t)t->rp_delay << FMC_SDTRx_TRP_Pos);
    v |= ((uint32_t)t->rcd_delay << FMC_SDTRx_TRCD_Pos);
    return v;
}

/* PURE CHECK: one FMC_SDCMR command. */
static uint8_t Fmc_CmdValid(const FMC_SDRAM_CommandTypeDef *cmd)
{
    uint8_t ok = 1U;

    if ((cmd->mode > FMC_SDRAM_CMD_POWER_DOWN) || (cmd->auto_refresh_number > FMC_FIELD4_MAX) ||
        (cmd->mode_register > FMC_MRD_MAX))
    {
        ok = 0U;
    }
    /* RM SDCMR note: a command without a target bank is ignored. */
    if ((cmd->target == 0U) || (((uint32_t)cmd->target & ~(uint32_t)FMC_SDRAM_TARGET_BOTH) != 0U))
    {
        ok = 0U;
    }
    return ok;
}

/* PURE CHECK: FMC_SDCR1.SDCLK is 10 or 11 (00 disabled, 01 reserved): the SDRAM clock runs. */
static uint8_t Fmc_SdclkOn(void)
{
    uint32_t sdclk = (FMC_Bank5_6_R->SDCR[0] & FMC_SDCRx_SDCLK_Msk) >> FMC_SDCRx_SDCLK_Pos;

    return (uint8_t)((sdclk >= 2U) ? 1U : 0U);
}

/* PURE CHECK: FMC_SDRTR.COUNT read. */
static uint32_t Fmc_RefreshCount(void)
{
    return (FMC_Bank5_6_R->SDRTR & FMC_SDRTR_COUNT_Msk) >> FMC_SDRTR_COUNT_Pos;
}

/* TWR + TRP + TRC + TRCD + 4 SDCLK cycles of one SDRAM bank (TRP and TRC always from FMC_SDTR1). */
static uint32_t Fmc_RefreshSum(uint32_t sdtr, uint32_t sdtr1)
{
    uint32_t twr = ((sdtr & FMC_SDTRx_TWR_Msk) >> FMC_SDTRx_TWR_Pos) + 1U;
    uint32_t trcd = ((sdtr & FMC_SDTRx_TRCD_Msk) >> FMC_SDTRx_TRCD_Pos) + 1U;
    uint32_t trp = ((sdtr1 & FMC_SDTRx_TRP_Msk) >> FMC_SDTRx_TRP_Pos) + 1U;
    uint32_t trc = ((sdtr1 & FMC_SDTRx_TRC_Msk) >> FMC_SDTRx_TRC_Pos) + 1U;

    return twr + trp + trc + trcd + FMC_REFRESH_SUM_EXTRA;
}

/* PURE CHECK: count equals the forbidden sum of SDTR1 or SDTR2 (RM SDRTR note; plain register reads). */
static uint8_t Fmc_RefreshSumHit(uint32_t count)
{
    uint32_t sdtr1 = FMC_Bank5_6_R->SDTR[0];
    uint32_t sdtr2 = FMC_Bank5_6_R->SDTR[1];

    return (uint8_t)(((count == Fmc_RefreshSum(sdtr1, sdtr1)) || (count == Fmc_RefreshSum(sdtr2, sdtr1))) ? 1U : 0U);
}

/* The SDRAM refresh runs: COUNT programmed and the SDRAM clock on. */
static uint8_t Fmc_RefreshRuns(void)
{
    return (uint8_t)(((Fmc_RefreshCount() != 0U) && (Fmc_SdclkOn() != 0U)) ? 1U : 0U);
}

/* At least one SDRAM bank is in self-refresh (FMC_SDSR.MODESx = 01). */
static uint8_t Fmc_AnySelfRefresh(uint32_t sdsr)
{
    uint32_t m1 = (sdsr & FMC_SDSR_MODES1_Msk) >> FMC_SDSR_MODES1_Pos;
    uint32_t m2 = (sdsr & FMC_SDSR_MODES2_Msk) >> FMC_SDSR_MODES2_Pos;

    return (uint8_t)(((m1 == FMC_SDRAM_MODES_SELF_REFRESH) || (m2 == FMC_SDRAM_MODES_SELF_REFRESH)) ? 1U : 0U);
}

/* ---- Global ---- */

SPL_Status FMC_ConfigGlobal(const FMC_GlobalTypeDef *cfg)
{
    uint32_t bcr1;
    uint32_t v;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->bank_map <= FMC_BANKMAP_SDRAM2, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_Bool(cfg->write_fifo_disable) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_Bool(cfg->continuous_clock) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_Enabled() == 0U, SPL_ERR_STATE); /* RM 22.1: configuration only while the FMC is disabled */
    bcr1 = FMC_Bank1_R->BTCR[0];
    v = ((uint32_t)cfg->bank_map << FMC_BCR1_BMAP_Pos);
    v |= ((uint32_t)cfg->write_fifo_disable << FMC_BCR1_WFDIS_Pos);
    v |= ((uint32_t)cfg->continuous_clock << FMC_BCR1_CCLKEN_Pos);
    FMC_Bank1_R->BTCR[0] = (bcr1 & ~(FMC_BCR1_BMAP | FMC_BCR1_WFDIS | FMC_BCR1_CCLKEN)) | v;
    return SPL_OK;
}

SPL_Status FMC_Enable(void)
{
    uint32_t bcr1 = FMC_Bank1_R->BTCR[0];

    /* RM CCLKEN note: the continuous clock needs sub-bank 1 in synchronous mode. */
    SPL_REQUIRE(!(((bcr1 & FMC_BCR1_CCLKEN) != 0U) && ((bcr1 & (FMC_BCRx_BURSTEN | FMC_BCRx_CBURSTRW)) == 0U)),
                SPL_ERR_STATE);
    if ((bcr1 & FMC_BCR1_FMCEN) == 0U)
    {
        FMC_Bank1_R->BTCR[0] = bcr1 | FMC_BCR1_FMCEN;
    }
    return SPL_OK;
}

SPL_Status FMC_Disable(void)
{
    uint32_t bcr1 = FMC_Bank1_R->BTCR[0];

    if ((bcr1 & FMC_BCR1_FMCEN) == 0U)
    {
        return SPL_OK;
    }
    if ((Fmc_RefreshRuns() != 0U) && (Fmc_AnySelfRefresh(FMC_Bank5_6_R->SDSR) == 0U))
    {
        return SPL_ERR_STATE; /* the SDRAM refresh would stop with the FMC (RM 22.1: self-refresh first) */
    }
    FMC_Bank1_R->BTCR[0] = bcr1 & ~FMC_BCR1_FMCEN;
    return SPL_OK;
}

SPL_Status FMC_GetBankAddress(uint32_t region, uint32_t *address)
{
    uint32_t bmap;
    uint32_t base;

    SPL_REQUIRE(region <= FMC_REGION_SDRAM2, SPL_ERR_PARAM);
    SPL_REQUIRE(address != NULL, SPL_ERR_PARAM);
    bmap = (FMC_Bank1_R->BTCR[0] & FMC_BCR1_BMAP_Msk) >> FMC_BCR1_BMAP_Pos;
    if (bmap == FMC_BMAP_RESERVED)
    {
        return SPL_ERR_STATE; /* BMAP = 11 is reserved: no defined map */
    }
    if (region <= FMC_REGION_NORSRAM4)
    {
        base = (bmap == FMC_BANKMAP_SWAP) ? FMC_ADDR_0xC : FMC_ADDR_0x6;
        base += region * FMC_NORSRAM_STRIDE;
    }
    else if (region == FMC_REGION_SDRAM1)
    {
        base = (bmap == FMC_BANKMAP_SWAP) ? FMC_ADDR_0x6 : FMC_ADDR_0xC;
    }
    else
    {
        /* SDRAM bank 2: 0x7000 0000 with BMAP 01 and 10 (HW-956). */
        base = (bmap == FMC_BANKMAP_DEFAULT) ? FMC_ADDR_0xD : FMC_ADDR_0x7;
    }
    *address = base;
    return SPL_OK;
}

/* ---- NOR / PSRAM / SRAM ---- */

SPL_Status FMC_NORSRAM_Init(uint32_t bank, const FMC_NORSRAM_InitTypeDef *init, const FMC_NORSRAM_TimingTypeDef *timing,
                            const FMC_NORSRAM_TimingTypeDef *write_timing)
{
    uint32_t idx;
    uint32_t bcr;
    uint32_t keep;
    uint32_t bwtr;

    SPL_REQUIRE(Fmc_NorBankValid(bank) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(init != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(timing != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_InitValid(init) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_TimingsValid(init, timing, write_timing) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_Enabled() == 0U, SPL_ERR_STATE); /* RM 22.1 */
    idx = Fmc_BcrIndex(bank);
    FMC_Bank1_R->BTCR[idx + 1U] = (FMC_Bank1_R->BTCR[idx + 1U] & ~FMC_BTR_FIELDS) | Fmc_TimingValue(timing);
    bwtr = FMC_Bank1E_R->BWTR[idx] & ~FMC_BWTR_FIELDS;
    if (init->extended_mode != 0U)
    {
        bwtr |= Fmc_TimingValue(write_timing);
    }
    else
    {
        bwtr |= FMC_BWTR_FIELDS_RESET;
    }
    FMC_Bank1E_R->BWTR[idx] = bwtr;
    bcr = FMC_Bank1_R->BTCR[idx];
    /* Sub-bank 1 keeps the global bits; in BCR2..4 their positions are written 0. MBKEN is written 0. */
    keep = (bank == FMC_NORSRAM_BANK1) ? ~(uint32_t)FMC_BCR_FIELDS : ~(uint32_t)(FMC_BCR_FIELDS | FMC_BCR1_GLOBAL);
    FMC_Bank1_R->BTCR[idx] = (bcr & keep) | Fmc_BcrValue(init);
    return SPL_OK;
}

static SPL_Status Fmc_NorSetEnable(uint32_t bank, uint32_t enable)
{
    uint32_t idx;
    uint32_t bcr;

    SPL_REQUIRE(Fmc_NorBankValid(bank) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_Enabled() == 0U, SPL_ERR_STATE); /* RM 22.1: MBKEN is not changeable on the fly */
    idx = Fmc_BcrIndex(bank);
    bcr = FMC_Bank1_R->BTCR[idx];
    if (((bcr & FMC_BCRx_MBKEN) != 0U) != (enable != 0U))
    {
        FMC_Bank1_R->BTCR[idx] = (enable != 0U) ? (bcr | FMC_BCRx_MBKEN) : (bcr & ~FMC_BCRx_MBKEN);
    }
    return SPL_OK;
}

SPL_Status FMC_NORSRAM_Enable(uint32_t bank)
{
    return Fmc_NorSetEnable(bank, 1U);
}

SPL_Status FMC_NORSRAM_Disable(uint32_t bank)
{
    return Fmc_NorSetEnable(bank, 0U);
}

/* ---- SDRAM ---- */

SPL_Status FMC_SDRAM_Init(uint32_t bank, const FMC_SDRAM_InitTypeDef *init, const FMC_SDRAM_TimingTypeDef *timing)
{
    uint32_t cr;
    uint32_t common;
    uint32_t tr;

    SPL_REQUIRE(Fmc_SdramBankValid(bank) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(init != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(timing != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_SdramInitValid(init) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_SdramTimingValid(timing) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_Enabled() == 0U, SPL_ERR_STATE); /* RM 22.1 */
    SPL_REQUIRE(Fmc_OtherBankTwrOk(bank, timing) != 0U, SPL_ERR_STATE); /* common TRC / TRP vs the other bank */
    cr = Fmc_SdcrBankValue(init);
    common = Fmc_SdcrCommonValue(init);
    tr = Fmc_SdtrValue(timing);
    if (bank == FMC_SDRAM_BANK1)
    {
        FMC_Bank5_6_R->SDCR[0] = (FMC_Bank5_6_R->SDCR[0] & ~(FMC_SDCR_BANK | FMC_SDCR_COMMON)) | cr | common;
        FMC_Bank5_6_R->SDTR[0] = (FMC_Bank5_6_R->SDTR[0] & ~FMC_SDTR_FIELDS) | tr;
    }
    else
    {
        /* SDCLK, RBURST, RPIPE exist in SDCR1 only; TRC, TRP in SDTR1 only (RM 22.9.3 steps 1-2). */
        FMC_Bank5_6_R->SDCR[0] = (FMC_Bank5_6_R->SDCR[0] & ~FMC_SDCR_COMMON) | common;
        FMC_Bank5_6_R->SDCR[1] = (FMC_Bank5_6_R->SDCR[1] & ~(FMC_SDCR_BANK | FMC_SDCR_COMMON)) | cr;
        FMC_Bank5_6_R->SDTR[0] = (FMC_Bank5_6_R->SDTR[0] & ~FMC_SDTR_COMMON) | (tr & FMC_SDTR_COMMON);
        FMC_Bank5_6_R->SDTR[1] = (FMC_Bank5_6_R->SDTR[1] & ~FMC_SDTR_FIELDS) | tr;
    }
    return SPL_OK;
}

SPL_Status FMC_SDRAM_SendCommand(const FMC_SDRAM_CommandTypeDef *cmd)
{
    uint32_t v;

    SPL_REQUIRE(cmd != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_CmdValid(cmd) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Fmc_Enabled() != 0U, SPL_ERR_STATE); /* HW-953: no command while the FMC is disabled */
    SPL_REQUIRE(Fmc_SdclkOn() != 0U, SPL_ERR_STATE); /* SDCLK off: FMC_SDRAM_Init first */
    v = ((uint32_t)cmd->mode << FMC_SDCMR_MODE_Pos) | (uint32_t)cmd->target;
    if (cmd->mode == FMC_SDRAM_CMD_AUTO_REFRESH)
    {
        v |= ((uint32_t)cmd->auto_refresh_number << FMC_SDCMR_NRFS_Pos);
    }
    if (cmd->mode == FMC_SDRAM_CMD_LOAD_MODE)
    {
        v |= ((uint32_t)cmd->mode_register << FMC_SDCMR_MRD_Pos);
    }
    FMC_Bank5_6_R->SDCMR = (FMC_Bank5_6_R->SDCMR & ~FMC_SDCMR_FIELDS) | v;
    return SPL_OK;
}

SPL_Status FMC_SDRAM_SetRefreshCount(uint32_t count)
{
    uint32_t r;

    SPL_REQUIRE(count >= FMC_SDRAM_REFRESH_COUNT_MIN, SPL_ERR_PARAM);
    SPL_REQUIRE(count <= FMC_SDRAM_REFRESH_COUNT_MAX, SPL_ERR_PARAM);
    /* RM: "must not be reprogrammed after the initialization procedure": once COUNT is set, only with the FMC disabled. */
    SPL_REQUIRE(!((Fmc_Enabled() != 0U) && (Fmc_RefreshCount() != 0U)), SPL_ERR_STATE);
    SPL_REQUIRE(Fmc_RefreshSumHit(count) == 0U, SPL_ERR_STATE);
    r = FMC_Bank5_6_R->SDRTR & ~(FMC_SDRTR_COUNT | FMC_SDRTR_CRE);
    FMC_Bank5_6_R->SDRTR = r | (count << FMC_SDRTR_COUNT_Pos);
    return SPL_OK;
}

SPL_Status FMC_SDRAM_CalcRefreshCount(uint32_t sdclk_hz, uint32_t refresh_ms, uint32_t rows, uint32_t *count)
{
    uint64_t cycles;

    SPL_REQUIRE(count != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(sdclk_hz != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(refresh_ms != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(rows != 0U, SPL_ERR_PARAM);
    /* SDCLK cycles per row refresh, rounded down (a shorter interval is the safe side). */
    cycles = ((uint64_t)sdclk_hz * (uint64_t)refresh_ms) / ((uint64_t)1000U * (uint64_t)rows);
    /* Value-producing check (CHECK_LEVEL.md H-A4, FLASH_CalcLatency precedent): plain return at every level; it also keeps
     * the subtraction below from wrapping. */
    if ((cycles < ((uint64_t)FMC_SDRAM_REFRESH_COUNT_MIN + FMC_REFRESH_MARGIN)) ||
        (cycles > ((uint64_t)FMC_SDRAM_REFRESH_COUNT_MAX + FMC_REFRESH_MARGIN)))
    {
        return SPL_ERR_PARAM;
    }
    *count = (uint32_t)(cycles - FMC_REFRESH_MARGIN);
    return SPL_OK;
}

SPL_Status FMC_SDRAM_ClearRefreshError(void)
{
    FMC_Bank5_6_R->SDRTR = FMC_Bank5_6_R->SDRTR | FMC_SDRTR_CRE;
    (void)FMC_Bank5_6_R->SDSR;
    return SPL_OK;
}

SPL_Status FMC_SDRAM_ITConfig(uint8_t enable)
{
    uint32_t r;

    SPL_REQUIRE(Fmc_Bool(enable) != 0U, SPL_ERR_PARAM);
    r = FMC_Bank5_6_R->SDRTR & ~(FMC_SDRTR_REIE | FMC_SDRTR_CRE);
    if (enable != 0U)
    {
        r |= FMC_SDRTR_REIE;
    }
    FMC_Bank5_6_R->SDRTR = r;
    return SPL_OK;
}

SPL_Status FMC_SDRAM_GetStatus(uint32_t *status)
{
    SPL_REQUIRE(status != NULL, SPL_ERR_PARAM);
    *status = FMC_Bank5_6_R->SDSR & (FMC_SDSR_RE | FMC_SDSR_MODES1 | FMC_SDSR_MODES2);
    return SPL_OK;
}
