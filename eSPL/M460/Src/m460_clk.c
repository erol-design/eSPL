/* CLK driver, see Inc/m460_clk.h and Docs/v0.1_CLK_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_clk.h"
#include "m460_priv.h"

/* CLK_PWRCTL bits that are plain read/write: everything except PDWKIF (bit 6, write-1-to-clear)
 * and the reserved bits. A read-modify-write keeps only these, so a pending PDWKIF is never
 * written back as 1 (Docs/REGISTER_SEMANTICS.csv). */
#define CLK_PWRCTL_RW_KEEP 0x80071CBFU

#define CLK_OSC_COUNT 5U
#define CLK_HCLKSEL_NONE 0xFFU
#define CLK_PLL_FREF_MIN_HZ 4000000U
#define CLK_PLL_FREF_MAX_HZ 8000000U
#define CLK_PLL_FVCO_MIN_HZ 200000000U
#define CLK_PLL_FVCO_MAX_HZ 500000000U
#define CLK_PLL_FOUT_MIN_HZ 50000000U
#define CLK_PLL_FOUT_MAX_HZ 500000000U
#define CLK_HXT_MIN_HZ 4000000U
#define CLK_HXT_MAX_HZ 24000000U
#define CLK_HIRC_HZ 12000000U
#define CLK_LXT_HZ 32768U
#define CLK_LIRC_HZ 10000U
#define CLK_FLASH_STEP_HZ 25000000U
#define CLK_FLASH_CYCLES_MAX 8U
#define CLK_UART_COUNT 10U

static uint32_t CLK_OscEnableMask(uint32_t osc)
{
    static const uint32_t mask[CLK_OSC_COUNT] = {CLK_PWRCTL_HXTEN_Msk, CLK_PWRCTL_LXTEN_Msk,
                                                 CLK_PWRCTL_HIRCEN_Msk, CLK_PWRCTL_LIRCEN_Msk,
                                                 CLK_PWRCTL_HIRC48MEN_Msk};
    return (osc < CLK_OSC_COUNT) ? mask[osc] : 0U;
}

static uint32_t CLK_OscStableMask(uint32_t osc)
{
    static const uint32_t mask[CLK_OSC_COUNT] = {CLK_STATUS_HXTSTB_Msk, CLK_STATUS_LXTSTB_Msk,
                                                 CLK_STATUS_HIRCSTB_Msk, CLK_STATUS_LIRCSTB_Msk,
                                                 CLK_STATUS_HIRC48MSTB_Msk};
    return (osc < CLK_OSC_COUNT) ? mask[osc] : 0U;
}

/* HCLKSEL code that selects the oscillator directly (HIRC48M cannot be the system clock). */
static uint32_t CLK_OscSysclkCode(uint32_t osc)
{
    static const uint8_t code[CLK_OSC_COUNT] = {CLK_SYSCLK_HXT, CLK_SYSCLK_LXT, CLK_SYSCLK_HIRC,
                                                CLK_SYSCLK_LIRC, CLK_HCLKSEL_NONE};
    return (osc < CLK_OSC_COUNT) ? (uint32_t)code[osc] : CLK_HCLKSEL_NONE;
}

/* CLK_STATUS stable flag of a system clock source; 0 for a reserved source code. */
static uint32_t CLK_SysclkStableMask(uint32_t source)
{
    uint32_t mask;
    switch (source)
    {
    case CLK_SYSCLK_HXT:
        mask = CLK_STATUS_HXTSTB_Msk;
        break;
    case CLK_SYSCLK_LXT:
        mask = CLK_STATUS_LXTSTB_Msk;
        break;
    case CLK_SYSCLK_PLL:
        mask = CLK_STATUS_PLLSTB_Msk;
        break;
    case CLK_SYSCLK_LIRC:
        mask = CLK_STATUS_LIRCSTB_Msk;
        break;
    case CLK_SYSCLK_HIRC:
        mask = CLK_STATUS_HIRCSTB_Msk;
        break;
    default:
        mask = 0U;
        break;
    }
    return mask;
}

static uint32_t CLK_CurrentSysclk(void)
{
    return (CLK->CLKSEL0 & CLK_CLKSEL0_HCLKSEL_Msk) >> CLK_CLKSEL0_HCLKSEL_Pos;
}

/* 1 while a system clock switch is pending (CLK_STATUS.CLKSFAIL, TRM 6.3): HCLKSEL then names
 * the target, the core still runs from the previous source, so HCLKSEL must not be trusted. */
static uint32_t CLK_SwitchPending(void)
{
    return ((CLK->STATUS & CLK_STATUS_CLKSFAIL_Msk) != 0U) ? 1U : 0U;
}

/* Kernel clock source (CLK_SOURCE_*) of an oscillator: HXT, LXT, HIRC, LIRC, HIRC48M. */
static uint32_t CLK_OscSource(uint32_t osc)
{
    static const uint8_t source[CLK_OSC_COUNT] = {CLK_SOURCE_HXT, CLK_SOURCE_LXT, CLK_SOURCE_HIRC,
                                                  CLK_SOURCE_LIRC, CLK_SOURCE_HIRC48M};
    return source[osc];
}

/* Fail detector enable bit of HXT / LXT, 0 for an oscillator without a detector. */
static uint32_t CLK_FailDetectorMask(uint32_t osc)
{
    uint32_t mask = 0U;

    if (osc == CLK_OSC_HXT)
    {
        mask = CLK_CLKDCTL_HXTFDEN_Msk;
    }
    else if (osc == CLK_OSC_LXT)
    {
        mask = CLK_CLKDCTL_LXTFDEN_Msk;
    }
    else
    {
        /* no detector */
    }
    return mask;
}

/* 1 when the PLL is running (PD = 0) from the given reference (CLK_PLL_REF_*). */
static uint32_t CLK_PllRunsFrom(uint32_t reference)
{
    uint32_t pllctl = CLK->PLLCTL;
    uint32_t ref = (pllctl & CLK_PLLCTL_PLLSRC_Msk) >> CLK_PLLCTL_PLLSRC_Pos;
    return (((pllctl & CLK_PLLCTL_PD_Msk) == 0U) && (ref == reference)) ? 1U : 0U;
}

/* 1 when the PLL configuration meets every range and frequency constraint of TRM 6.3. */
static uint32_t CLK_PllConfigValid(const CLK_PLLInitTypeDef *cfg)
{
    uint64_t vcoTimesNr;
    uint64_t nr;
    uint64_t nrNo;

    if ((cfg->reference > CLK_PLL_REF_HIRC) || (cfg->inputDivider < 1U) ||
        (cfg->inputDivider > 32U) || (cfg->feedbackDivider < 2U) || (cfg->feedbackDivider > 513U) ||
        ((cfg->outputDivider != 1U) && (cfg->outputDivider != 2U) && (cfg->outputDivider != 4U)))
    {
        return 0U;
    }
    if ((cfg->reference == CLK_PLL_REF_HIRC) && (cfg->referenceHz != CLK_HIRC_HZ))
    {
        return 0U;
    }
    if ((cfg->referenceHz < CLK_HXT_MIN_HZ) || (cfg->referenceHz > CLK_HXT_MAX_HZ))
    {
        return 0U;
    }
    nr = cfg->inputDivider;
    nrNo = nr * cfg->outputDivider;
    vcoTimesNr = (uint64_t)cfg->referenceHz * 2U * cfg->feedbackDivider; /* FVCO * NR */
    if (((uint64_t)cfg->referenceHz < ((uint64_t)CLK_PLL_FREF_MIN_HZ * nr)) ||
        ((uint64_t)cfg->referenceHz > ((uint64_t)CLK_PLL_FREF_MAX_HZ * nr)))
    {
        return 0U;
    }
    if ((vcoTimesNr < ((uint64_t)CLK_PLL_FVCO_MIN_HZ * nr)) ||
        (vcoTimesNr > ((uint64_t)CLK_PLL_FVCO_MAX_HZ * nr)))
    {
        return 0U;
    }
    if ((vcoTimesNr < ((uint64_t)CLK_PLL_FOUT_MIN_HZ * nrNo)) ||
        (vcoTimesNr > ((uint64_t)CLK_PLL_FOUT_MAX_HZ * nrNo)))
    {
        return 0U;
    }
    return 1U;
}

static uint32_t CLK_PclkDividerCode(uint32_t divider)
{
    uint32_t code;
    switch (divider)
    {
    case 1U:
        code = 0U;
        break;
    case 2U:
        code = 1U;
        break;
    case 4U:
        code = 2U;
        break;
    case 8U:
        code = 3U;
        break;
    case 16U:
        code = 4U;
        break;
    default:
        code = 0xFFU; /* not a divider of the TRM */
        break;
    }
    return code;
}

/* 1 when the system clock configuration is inside every limit. */
static uint32_t CLK_SystemClockConfigValid(const CLK_SystemClockInitTypeDef *cfg)
{
    uint64_t hclkLimit;

    if ((CLK_SysclkStableMask(cfg->source) == 0U) || (cfg->sourceHz == 0U) ||
        (cfg->hclkDivider < 1U) || (cfg->hclkDivider > 16U) ||
        (CLK_PclkDividerCode(cfg->pclk0Divider) > 4U) ||
        (CLK_PclkDividerCode(cfg->pclk1Divider) > 4U))
    {
        return 0U;
    }
    hclkLimit = (uint64_t)CLK_HCLK_MAX_HZ * cfg->hclkDivider;
    if ((uint64_t)cfg->sourceHz > hclkLimit)
    {
        return 0U;
    }
    if (((uint64_t)cfg->sourceHz >
         ((uint64_t)CLK_PCLK_MAX_HZ * cfg->hclkDivider * cfg->pclk0Divider)) ||
        ((uint64_t)cfg->sourceHz >
         ((uint64_t)CLK_PCLK_MAX_HZ * cfg->hclkDivider * cfg->pclk1Divider)))
    {
        return 0U;
    }
    return 1U;
}

/* 1 when the selected source can have the stated frequency: the nominal value of HIRC, LXT and
 * LIRC, the range of HXT, for the PLL what CLK_PLLCTL makes of its reference. The flash access
 * cycles follow the stated value: one that is too low would run the flash too fast. */
static uint32_t CLK_SourceHzValid(const CLK_SystemClockInitTypeDef *cfg)
{
    uint32_t pllctl = CLK->PLLCTL;
    uint32_t outdiv = (pllctl & CLK_PLLCTL_OUTDIV_Msk) >> CLK_PLLCTL_OUTDIV_Pos;
    uint64_t nr = ((pllctl & CLK_PLLCTL_INDIV_Msk) >> CLK_PLLCTL_INDIV_Pos) + 1U;
    uint64_t low = CLK_HIRC_HZ; /* limits of the source, or of the PLL reference */
    uint64_t high = CLK_HIRC_HZ;
    uint64_t mul = 1U;
    uint64_t div = 1U;
    uint64_t stated;

    if (cfg->source == CLK_SYSCLK_HXT)
    {
        low = CLK_HXT_MIN_HZ;
        high = CLK_HXT_MAX_HZ;
    }
    else if (cfg->source == CLK_SYSCLK_LXT)
    {
        low = CLK_LXT_HZ;
        high = CLK_LXT_HZ;
    }
    else if (cfg->source == CLK_SYSCLK_LIRC)
    {
        low = CLK_LIRC_HZ;
        high = CLK_LIRC_HZ;
    }
    else if (cfg->source == CLK_SYSCLK_PLL)
    {
        if ((pllctl & CLK_PLLCTL_PLLSRC_Msk) == 0U)
        {
            /* crystal, not known: 4..24 MHz and 4..8 MHz after the input divider */
            low = CLK_PLL_FREF_MIN_HZ * nr;
            high = CLK_PLL_FREF_MAX_HZ * nr;
            high = (high > CLK_HXT_MAX_HZ) ? CLK_HXT_MAX_HZ : high;
        }
        mul = 2U * (uint64_t)((pllctl & CLK_PLLCTL_FBDIV_Msk) + 2U);
        /* OUTDIV: 00 = /1, 01 and 10 = /2, 11 = /4 */
        div = nr * ((outdiv == 0U) ? 1U : ((outdiv == 3U) ? 4U : 2U));
    }
    else
    {
        /* HIRC */
    }
    /* Compared without a division; a fraction may be stated rounded down or up. */
    stated = (uint64_t)cfg->sourceHz * div;
    return (((stated + div) > (low * mul)) && (stated < ((high * mul) + div))) ? 1U : 0U;
}

/* Flash access cycles for an HCLK frequency (TRM 6.5 FMC_CYCCTL: one cycle per 25 MHz, 1..8). */
static uint32_t CLK_FlashCycles(uint32_t sourceHz, uint32_t hclkDivider)
{
    /* rounded up from the exact HCLK sourceHz / hclkDivider: its fraction counts */
    uint64_t step = (uint64_t)CLK_FLASH_STEP_HZ * hclkDivider;
    uint32_t cycles = (uint32_t)(((uint64_t)sourceHz + (step - 1U)) / step);
    if (cycles < 1U)
    {
        cycles = 1U;
    }
    if (cycles > CLK_FLASH_CYCLES_MAX)
    {
        cycles = CLK_FLASH_CYCLES_MAX;
    }
    return cycles;
}

/* Enable bits offered per register index (Inc/m460_clk.h, CLK_PERIPH_*). */
static uint32_t CLK_PeriphBitsOffered(uint32_t reg)
{
    static const uint32_t mask[5] = {0xFF0644E6U, 0x38FFFFBFU, 0xACFF75D8U, 0x00033FC0U,
                                     0x03F00000U};
    return (reg < 5U) ? mask[reg] : 0U;
}

static uint32_t CLK_PeriphIdValid(uint32_t id)
{
    uint32_t bit = id & 0xFFU;
    return ((id <= 0x4FFU) && (bit < 32U) && ((CLK_PeriphBitsOffered(id >> 8) & (1U << bit)) != 0U))
               ? 1U
               : 0U;
}

/* Clock enable register of a valid identifier. */
static volatile uint32_t *CLK_PeriphRegister(uint32_t id)
{
    volatile uint32_t *reg;
    switch (id >> 8)
    {
    case 0U:
        reg = &CLK->AHBCLK0;
        break;
    case 1U:
        reg = &CLK->APBCLK0;
        break;
    case 2U:
        reg = &CLK->APBCLK1;
        break;
    case 3U:
        reg = &CLK->APBCLK2;
        break;
    default:
        reg = &CLK->AHBCLK1;
        break;
    }
    return reg;
}

typedef struct
{
    volatile uint32_t *sel;
    volatile uint32_t *div;
    uint8_t selPos;
    uint8_t divPos;
} CLK_UartClockSite;

/* Register sites of the clock source / divider of UART index 0..9 (TRM 6.23.4). */
static CLK_UartClockSite CLK_UartSite(uint32_t index)
{
    static const uint8_t selPos[CLK_UART_COUNT] = {24U, 26U, 24U, 26U, 28U,
                                                   30U, 20U, 22U, 20U, 22U};
    static const uint8_t divPos[CLK_UART_COUNT] = {8U, 12U, 0U, 4U, 8U, 12U, 16U, 20U, 16U, 20U};
    CLK_UartClockSite site;

    if (index < 2U)
    {
        site.sel = &CLK->CLKSEL1;
        site.div = &CLK->CLKDIV0;
    }
    else if (index < 8U)
    {
        site.sel = &CLK->CLKSEL3;
        site.div = &CLK->CLKDIV4;
    }
    else
    {
        site.sel = &CLK->CLKSEL2;
        site.div = &CLK->CLKDIV5;
    }
    site.selPos = selPos[index % CLK_UART_COUNT];
    site.divPos = divPos[index % CLK_UART_COUNT];
    return site;
}

static uint32_t CLK_UartSourceStableMask(uint32_t source)
{
    static const uint32_t mask[4] = {CLK_STATUS_HXTSTB_Msk, CLK_STATUS_PLLSTB_Msk,
                                     CLK_STATUS_LXTSTB_Msk, CLK_STATUS_HIRCSTB_Msk};
    return mask[source & 3U];
}

M460_STATIC_ASSERT(CLK_UART_CLOCK_HIRC == 3U, clk_uart_source_table);

static uint32_t CLK_SourceInUse(uint32_t source);
static uint32_t CLK_CanfdOnPll(void);

SPL_Status CLK_EnableOscillator(uint32_t osc)
{
    uint32_t bit;

    SPL_REQUIRE(osc < CLK_OSC_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    bit = CLK_OscEnableMask(osc);
    CLK->PWRCTL = (CLK->PWRCTL & CLK_PWRCTL_RW_KEEP) | bit;
    if ((CLK->PWRCTL & bit) == 0U)
    {
        return SPL_ERR_HW; /* enable bit not taken (lock closed at FAST, or hardware) */
    }
    return SPL_OK;
}

SPL_Status CLK_DisableOscillator(uint32_t osc)
{
    uint32_t bit;
    uint32_t keep;

    if (osc >= CLK_OSC_COUNT)
    {
        return SPL_ERR_PARAM; /* not an oscillator: success would be false */
    }
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((CLK->CLKDCTL & CLK_FailDetectorMask(osc)) == 0U, SPL_ERR_STATE);
    if (CLK_SwitchPending() != 0U)
    {
        return SPL_ERR_STATE; /* switch pending: this oscillator may still feed the core */
    }
    if (CLK_CurrentSysclk() == CLK_OscSysclkCode(osc))
    {
        return SPL_ERR_STATE; /* oscillator is the system clock: core clock would stop */
    }
    if (((osc == CLK_OSC_HXT) && (CLK_PllRunsFrom(CLK_PLL_REF_HXT) != 0U)) ||
        ((osc == CLK_OSC_HIRC) && (CLK_PllRunsFrom(CLK_PLL_REF_HIRC) != 0U)))
    {
        return SPL_ERR_STATE; /* oscillator is the reference of the running PLL */
    }
    if (((osc == CLK_OSC_HIRC) && ((CLK->CLKDCTL & CLK_CLKDCTL_HXTFDEN_Msk) != 0U)) ||
        ((osc == CLK_OSC_LIRC) && ((CLK->CLKDCTL & CLK_CLKDCTL_LXTFDEN_Msk) != 0U)))
    {
        return SPL_ERR_STATE; /* the fallback of a fail detector (TRM 6.3.3) */
    }
    if (CLK_SourceInUse(CLK_OscSource(osc)) != 0U)
    {
        return SPL_ERR_STATE; /* a module with its clock on runs from it (CCL-2 CLK-09) */
    }
    bit = CLK_OscEnableMask(osc);
    keep = CLK_PWRCTL_RW_KEEP ^ bit;
    CLK->PWRCTL = (CLK->PWRCTL & keep);
    if ((CLK->PWRCTL & bit) != 0U)
    {
        return SPL_ERR_HW; /* enable bit still set */
    }
    return SPL_OK;
}

SPL_Status CLK_IsOscillatorReady(uint32_t osc, uint8_t *ready)
{
    if (osc >= CLK_OSC_COUNT)
    {
        return SPL_ERR_PARAM; /* not an oscillator: success would be false */
    }
    SPL_REQUIRE(ready != NULL, SPL_ERR_PARAM);
    *ready = ((CLK->STATUS & CLK_OscStableMask(osc)) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status CLK_EnableFailDetector(uint32_t osc)
{
    uint32_t bit;

    SPL_REQUIRE(CLK_FailDetectorMask(osc) != 0U, SPL_ERR_PARAM);
    bit = CLK_FailDetectorMask(osc);
    if ((CLK->STATUS & CLK_OscStableMask(osc)) == 0U)
    {
        return SPL_ERR_STATE; /* oscillator not stable: the detector would fire at once */
    }
    if ((CLK->CLKDSTS & ((osc == CLK_OSC_HXT) ? CLK_CLKDSTS_HXTFIF_Msk : CLK_CLKDSTS_LXTFIF_Msk)) !=
        0U)
    {
        return SPL_ERR_STATE; /* an old fail flag would read as a new event: clear it first */
    }
    CLK->CLKDCTL |= bit;
    if ((CLK->CLKDCTL & bit) == 0U)
    {
        return SPL_ERR_HW; /* detector enable not taken */
    }
    return SPL_OK;
}

SPL_Status CLK_DisableFailDetector(uint32_t osc)
{
    uint32_t bit;

    bit = CLK_FailDetectorMask(osc);
    if (bit == 0U)
    {
        return SPL_ERR_PARAM; /* no detector on this oscillator */
    }
    CLK->CLKDCTL &= ~bit;
    if ((CLK->CLKDCTL & bit) != 0U)
    {
        return SPL_ERR_HW; /* detector enable still set */
    }
    return SPL_OK;
}

SPL_Status CLK_GetFailFlags(uint32_t *flags)
{
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = CLK->CLKDSTS & CLK_FAIL_FLAGS_ALL;
    return SPL_OK;
}

SPL_Status CLK_ClearFailFlags(uint32_t flags)
{
    if (flags == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen */
    }
    if ((flags & ~CLK_FAIL_FLAGS_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* reserved or other bit: never written */
    }
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    CLK->CLKDSTS = flags; /* write-1-to-clear: direct write of the mask */
    if ((CLK->CLKDSTS & flags) != 0U)
    {
        return SPL_ERR_HW; /* flag still set: clock still failing (or lock closed at FAST) */
    }
    return SPL_OK;
}

SPL_Status CLK_CalcPLLHz(const CLK_PLLInitTypeDef *cfg, uint32_t *hz)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    if (CLK_PllConfigValid(cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* divider wrap, division by 0 or frequency limit */
    }
    *hz = (uint32_t)(((uint64_t)cfg->referenceHz * 2U * cfg->feedbackDivider) /
                     ((uint64_t)cfg->inputDivider * cfg->outputDivider));
    return SPL_OK;
}

SPL_Status CLK_StartPLL(const CLK_PLLInitTypeDef *cfg)
{
    uint32_t value;
    uint32_t stable;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (CLK_PllConfigValid(cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* divider wrap, division by 0 or frequency limit */
    }
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    if (CLK_SwitchPending() != 0U)
    {
        return SPL_ERR_STATE; /* switch pending: the PLL may still feed the core (start) */
    }
    if (CLK_CurrentSysclk() == CLK_SYSCLK_PLL)
    {
        return SPL_ERR_STATE; /* PLL feeds the core: never rewritten while selected */
    }
    if ((CLK->PLLCTL & CLK_PLLCTL_PD_Msk) == 0U)
    {
        /* Board finding (M460_HwTest CLK-P): CLK_STATUS.PLLSTB stays 1 when CLK_PLLCTL is
           rewritten while the PLL runs, so CLK_IsPLLReady would report the OLD lock. */
        return SPL_ERR_STATE; /* PLL running: stop it first */
    }
    if ((cfg->reference == CLK_PLL_REF_HIRC) && (CLK_CanfdOnPll() != 0U))
    {
        return SPL_ERR_STATE; /* a running CAN FD unit would move to the RC oscillator */
    }
    stable = (cfg->reference == CLK_PLL_REF_HXT) ? CLK_STATUS_HXTSTB_Msk : CLK_STATUS_HIRCSTB_Msk;
    if ((CLK->STATUS & stable) == 0U)
    {
        return SPL_ERR_STATE; /* reference oscillator not stable */
    }
    /* OUTDIV: 00 = /1, 01 = /2, 11 = /4 (10 is a second /2 code, not used). */
    value = (cfg->feedbackDivider - 2U) | ((cfg->inputDivider - 1U) << CLK_PLLCTL_INDIV_Pos) |
            ((cfg->outputDivider - 1U) << CLK_PLLCTL_OUTDIV_Pos) |
            (cfg->reference << CLK_PLLCTL_PLLSRC_Pos);
    if (cfg->referenceHz > CLK_HIRC_HZ)
    {
        value |= CLK_PLLCTL_STBSEL_Msk; /* 2400 reference clocks for a reference above 12 MHz */
    }
    CLK->PLLCTL = value; /* PD = 0, BP = 0, OE = 0: PLL starts */
    if (CLK->PLLCTL != value)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status CLK_StopPLL(void)
{
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    if (CLK_SwitchPending() != 0U)
    {
        return SPL_ERR_STATE; /* switch pending: the PLL may still feed the core (stop) */
    }
    if (CLK_CurrentSysclk() == CLK_SYSCLK_PLL)
    {
        return SPL_ERR_STATE; /* PLL feeds the core: core clock would stop */
    }
    if (CLK_SourceInUse(CLK_SOURCE_PLL_DIV2) != 0U)
    {
        return SPL_ERR_STATE; /* a module with its clock on runs from it (CCL-2 CLK-09) */
    }
    CLK->PLLCTL |= CLK_PLLCTL_PD_Msk;
    if ((CLK->PLLCTL & CLK_PLLCTL_PD_Msk) == 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status CLK_IsPLLReady(uint8_t *ready)
{
    SPL_REQUIRE(ready != NULL, SPL_ERR_PARAM);
    *ready = ((CLK->STATUS & CLK_STATUS_PLLSTB_Msk) != 0U) ? 1U : 0U;
    return SPL_OK;
}

/* Writes the flash access cycles and reads them back. */
static SPL_Status CLK_WriteFlashCycles(uint32_t cycles)
{
    FMC->CYCCTL = cycles;
    if ((FMC->CYCCTL & FMC_CYCCTL_CYCLE_Msk) != cycles)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

/* Writes both PCLK divider codes and reads them back. */
static SPL_Status CLK_WritePclkDividers(uint32_t code0, uint32_t code1)
{
    uint32_t value = (code0 << CLK_PCLKDIV_APB0DIV_Pos) | (code1 << CLK_PCLKDIV_APB1DIV_Pos);
    CLK->PCLKDIV = value;
    if (CLK->PCLKDIV != value)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

/* Writes the HCLK divider field (divider - 1) and reads it back. */
static SPL_Status CLK_WriteHclkDivider(uint32_t code)
{
    CLK->CLKDIV0 = (CLK->CLKDIV0 & ~CLK_CLKDIV0_HCLKDIV_Msk) | code;
    if ((CLK->CLKDIV0 & CLK_CLKDIV0_HCLKDIV_Msk) != code)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

/* Selects the system clock source, reads the field back and checks the switch result. */
static SPL_Status CLK_WriteSysclkSource(uint32_t source)
{
    uint32_t previous = CLK_CurrentSysclk();

    CLK->CLKSEL0 = (CLK->CLKSEL0 & ~CLK_CLKSEL0_HCLKSEL_Msk) | source;
    if (CLK_CurrentSysclk() != source)
    {
        return SPL_ERR_HW;
    }
    if (CLK_SwitchPending() != 0U)
    {
        /* Withdraw the target: left in HCLKSEL, the hardware would switch on its own as soon as
           the target becomes stable, after this call has reported the failure. */
        CLK->CLKSEL0 = (CLK->CLKSEL0 & ~CLK_CLKSEL0_HCLKSEL_Msk) | previous;
        return SPL_ERR_HW; /* hardware refused the switch: target clock not stable */
    }
    return SPL_OK;
}

SPL_Status CLK_SetSystemClock(const CLK_SystemClockInitTypeDef *cfg)
{
    uint64_t source;
    uint32_t newCycles;
    uint32_t oldCycles;
    uint32_t newHdiv;
    uint32_t oldHdiv;
    uint32_t newP0;
    uint32_t newP1;
    uint32_t oldP0;
    uint32_t oldP1;
    uint32_t safeP0;
    uint32_t safeP1;
    uint32_t safeCycles;
    SPL_Status st = SPL_OK;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (CLK_SystemClockConfigValid(cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* reserved code, divider wrap or frequency limit */
    }
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    if ((SYS->PLSTS & SYS_PLSTS_PLCBUSY_Msk) != 0U)
    {
        return SPL_BUSY; /* power level change in progress */
    }
    if ((CLK->STATUS & CLK_SysclkStableMask(cfg->source)) == 0U)
    {
        return SPL_ERR_STATE; /* source not stable */
    }
    if ((cfg->source == CLK_SYSCLK_PLL) &&
        ((CLK->PLLCTL & (CLK_PLLCTL_BP_Msk | CLK_PLLCTL_OE_Msk)) != 0U))
    {
        return SPL_ERR_STATE; /* PLL output bypassed or fixed low */
    }
    if (CLK_SourceHzValid(cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* the source does not have this frequency */
    }
    /* exact HCLK and PCLK against the PL1 limits, multiplied out in 64 bit (no rounding) */
    source = cfg->sourceHz;
    if (((source > ((uint64_t)CLK_HCLK_PL1_MAX_HZ * cfg->hclkDivider)) ||
         (source > ((uint64_t)CLK_PCLK_PL1_MAX_HZ * cfg->hclkDivider * cfg->pclk0Divider)) ||
         (source > ((uint64_t)CLK_PCLK_PL1_MAX_HZ * cfg->hclkDivider * cfg->pclk1Divider))) &&
        ((SYS->PLSTS & SYS_PLSTS_PLSTATUS_Msk) != 0U))
    {
        return SPL_ERR_STATE; /* this HCLK or PCLK needs power level PL0 (TRM table 6.2-2) */
    }

    newCycles = CLK_FlashCycles(cfg->sourceHz, cfg->hclkDivider);
    oldCycles = FMC->CYCCTL & FMC_CYCCTL_CYCLE_Msk;
    newHdiv = cfg->hclkDivider - 1U;
    oldHdiv = CLK->CLKDIV0 & CLK_CLKDIV0_HCLKDIV_Msk;
    newP0 = CLK_PclkDividerCode(cfg->pclk0Divider);
    newP1 = CLK_PclkDividerCode(cfg->pclk1Divider);
    oldP0 = (CLK->PCLKDIV & CLK_PCLKDIV_APB0DIV_Msk) >> CLK_PCLKDIV_APB0DIV_Pos;
    oldP1 = (CLK->PCLKDIV & CLK_PCLKDIV_APB1DIV_Msk) >> CLK_PCLKDIV_APB1DIV_Pos;
    safeCycles = (newCycles > oldCycles) ? newCycles : oldCycles;
    safeP0 = (newP0 > oldP0) ? newP0 : oldP0;
    safeP1 = (newP1 > oldP1) ? newP1 : oldP1;

    /* 1. slow side first: flash cycles and PCLK dividers to the larger of old and new */
    if (safeCycles != oldCycles)
    {
        st = CLK_WriteFlashCycles(safeCycles);
    }
    if ((st == SPL_OK) && ((safeP0 != oldP0) || (safeP1 != oldP1)))
    {
        st = CLK_WritePclkDividers(safeP0, safeP1);
    }
    /* 2. a larger HCLK divider before the switch, a smaller one after it */
    if ((st == SPL_OK) && (newHdiv > oldHdiv))
    {
        st = CLK_WriteHclkDivider(newHdiv);
    }
    if (st == SPL_OK)
    {
        st = CLK_WriteSysclkSource(cfg->source);
    }
    if ((st == SPL_OK) && (newHdiv < oldHdiv))
    {
        st = CLK_WriteHclkDivider(newHdiv);
    }
    /* 3. final PCLK dividers and flash cycles */
    if ((st == SPL_OK) && ((safeP0 != newP0) || (safeP1 != newP1)))
    {
        st = CLK_WritePclkDividers(newP0, newP1);
    }
    if ((st == SPL_OK) && (safeCycles != newCycles))
    {
        st = CLK_WriteFlashCycles(newCycles);
    }
    return st;
}

SPL_Status CLK_EnablePeripheralClock(uint32_t id)
{
    volatile uint32_t *reg;
    uint32_t bit;

    if (CLK_PeriphIdValid(id) == 0U)
    {
        return SPL_ERR_PARAM; /* would address another clock register */
    }
    reg = CLK_PeriphRegister(id);
    bit = 1U << (id & 0xFFU);
    *reg |= bit;
    if ((*reg & bit) == 0U) /* read-back: clock is on before the first peripheral access */
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status CLK_DisablePeripheralClock(uint32_t id)
{
    volatile uint32_t *reg;
    uint32_t bit;

    if (CLK_PeriphIdValid(id) == 0U)
    {
        return SPL_ERR_PARAM; /* would address another clock register */
    }
    reg = CLK_PeriphRegister(id);
    bit = 1U << (id & 0xFFU);
    *reg &= ~bit;
    if ((*reg & bit) != 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status CLK_IsPeripheralClockEnabled(uint32_t id, uint8_t *enabled)
{
    if (CLK_PeriphIdValid(id) == 0U)
    {
        return SPL_ERR_PARAM; /* would address another clock register */
    }
    SPL_REQUIRE(enabled != NULL, SPL_ERR_PARAM);
    *enabled = ((*CLK_PeriphRegister(id) & (1U << (id & 0xFFU))) != 0U) ? 1U : 0U;
    return SPL_OK;
}

/* 1 when the clock of UART index 0..9 is enabled. Pure: read only. */
static uint32_t CLK_UartClockEnabled(uint32_t index)
{
    uint32_t id = (index < 8U) ? (CLK_PERIPH_UART0 + index) : (CLK_PERIPH_UART8 + (index - 8U));
    return ((*CLK_PeriphRegister(id) & (1U << (id & 0xFFU))) != 0U) ? 1U : 0U;
}

SPL_Status CLK_UartClockConfig(uint32_t uartIndex, uint32_t source, uint32_t divider)
{
    CLK_UartClockSite site;
    uint32_t divCode;

    if ((uartIndex >= CLK_UART_COUNT) || (source > CLK_UART_CLOCK_HIRC) || (divider < 1U) ||
        (divider > 16U))
    {
        return SPL_ERR_PARAM; /* would spill into the field of another UART */
    }
    SPL_REQUIRE(CLK_UartClockEnabled(uartIndex) == 0U, SPL_ERR_STATE);
    if ((CLK->STATUS & CLK_UartSourceStableMask(source)) == 0U)
    {
        return SPL_ERR_STATE; /* selected source not stable */
    }
    site = CLK_UartSite(uartIndex);
    divCode = divider - 1U;
    *site.div = (*site.div & ~(0xFU << site.divPos)) | (divCode << site.divPos);
    *site.sel = (*site.sel & ~(0x3U << site.selPos)) | (source << site.selPos);
    if ((((*site.div >> site.divPos) & 0xFU) != divCode) ||
        (((*site.sel >> site.selPos) & 0x3U) != source))
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

#define CLK_KERNEL_COUNT 36U
#define CLK_SOURCE_COUNT 10U
#define CLK_NO_SOURCE 0xFFU
#define CLK_NO_GATE 0xFFFFU /* gate shared by WDT and WWDT: not checked */
#define CLK_KIND_TMR 0U
#define CLK_KIND_WDT 1U
#define CLK_KIND_WWDT 2U
#define CLK_KIND_SPI 3U
#define CLK_KIND_SPI_HIGH 4U
#define CLK_KIND_QSPI 5U
#define CLK_KIND_CANFD 6U
#define CLK_KIND_EADC 7U
#define CLK_KIND_PWM 8U
#define CLK_KIND_SDH 9U
#define CLK_KIND_I2S 10U
#define CLK_KIND_PSIO 11U
#define CLK_KIND_USBD 12U
#define CLK_KIND_COUNT 13U

typedef struct
{
    uint8_t selReg; /* n of CLK_CLKSELn */
    uint8_t selPos;
    uint8_t divReg; /* n of CLK_CLKDIVn, with divBits 0: no divider */
    uint8_t divPos;
    uint8_t divBits;
    uint8_t kind;
    uint16_t gate; /* CLK_PERIPH_* */
} CLK_KernelSite;

static const CLK_KernelSite s_kernelSite[CLK_KERNEL_COUNT] = {
    {1U, 8U, 0U, 0U, 0U, CLK_KIND_TMR, CLK_PERIPH_TMR0},        /* TMR0 */
    {1U, 12U, 0U, 0U, 0U, CLK_KIND_TMR, CLK_PERIPH_TMR1},       /* TMR1 */
    {1U, 16U, 0U, 0U, 0U, CLK_KIND_TMR, CLK_PERIPH_TMR2},       /* TMR2 */
    {1U, 20U, 0U, 0U, 0U, CLK_KIND_TMR, CLK_PERIPH_TMR3},       /* TMR3 */
    {1U, 0U, 0U, 0U, 0U, CLK_KIND_WDT, CLK_NO_GATE},            /* WDT */
    {1U, 30U, 0U, 0U, 0U, CLK_KIND_WWDT, CLK_NO_GATE},          /* WWDT */
    {2U, 4U, 0U, 0U, 0U, CLK_KIND_SPI, CLK_PERIPH_SPI0},        /* SPI0 */
    {2U, 12U, 0U, 0U, 0U, CLK_KIND_SPI, CLK_PERIPH_SPI1},       /* SPI1 */
    {3U, 9U, 0U, 0U, 0U, CLK_KIND_SPI, CLK_PERIPH_SPI2},        /* SPI2 */
    {3U, 12U, 0U, 0U, 0U, CLK_KIND_SPI, CLK_PERIPH_SPI3},       /* SPI3 */
    {4U, 0U, 0U, 0U, 0U, CLK_KIND_SPI_HIGH, CLK_PERIPH_SPI4},   /* SPI4 */
    {4U, 4U, 0U, 0U, 0U, CLK_KIND_SPI_HIGH, CLK_PERIPH_SPI5},   /* SPI5 */
    {4U, 8U, 0U, 0U, 0U, CLK_KIND_SPI_HIGH, CLK_PERIPH_SPI6},   /* SPI6 */
    {4U, 12U, 0U, 0U, 0U, CLK_KIND_SPI_HIGH, CLK_PERIPH_SPI7},  /* SPI7 */
    {4U, 16U, 0U, 0U, 0U, CLK_KIND_SPI_HIGH, CLK_PERIPH_SPI8},  /* SPI8 */
    {4U, 20U, 0U, 0U, 0U, CLK_KIND_SPI_HIGH, CLK_PERIPH_SPI9},  /* SPI9 */
    {4U, 24U, 0U, 0U, 0U, CLK_KIND_SPI_HIGH, CLK_PERIPH_SPI10}, /* SPI10 */
    {2U, 2U, 0U, 0U, 0U, CLK_KIND_QSPI, CLK_PERIPH_QSPI0},      /* QSPI0 */
    {2U, 10U, 0U, 0U, 0U, CLK_KIND_QSPI, CLK_PERIPH_QSPI1},     /* QSPI1 */
    {0U, 24U, 5U, 0U, 4U, CLK_KIND_CANFD, CLK_PERIPH_CANFD0},   /* CANFD0 */
    {0U, 26U, 5U, 4U, 4U, CLK_KIND_CANFD, CLK_PERIPH_CANFD1},   /* CANFD1 */
    {0U, 28U, 5U, 8U, 4U, CLK_KIND_CANFD, CLK_PERIPH_CANFD2},   /* CANFD2 */
    {0U, 30U, 5U, 12U, 4U, CLK_KIND_CANFD, CLK_PERIPH_CANFD3},  /* CANFD3 */
    {0U, 10U, 0U, 16U, 8U, CLK_KIND_EADC, CLK_PERIPH_EADC0},    /* EADC0 */
    {0U, 12U, 2U, 24U, 8U, CLK_KIND_EADC, CLK_PERIPH_EADC1},    /* EADC1 */
    {0U, 14U, 5U, 24U, 8U, CLK_KIND_EADC, CLK_PERIPH_EADC2},    /* EADC2 */
    {2U, 0U, 0U, 0U, 0U, CLK_KIND_PWM, CLK_PERIPH_EPWM0},       /* EPWM0 */
    {2U, 1U, 0U, 0U, 0U, CLK_KIND_PWM, CLK_PERIPH_EPWM1},       /* EPWM1 */
    {2U, 8U, 0U, 0U, 0U, CLK_KIND_PWM, CLK_PERIPH_BPWM0},       /* BPWM0 */
    {2U, 9U, 0U, 0U, 0U, CLK_KIND_PWM, CLK_PERIPH_BPWM1},       /* BPWM1 */
    {0U, 20U, 0U, 24U, 8U, CLK_KIND_SDH, CLK_PERIPH_SDH0},      /* SDH0 */
    {0U, 22U, 3U, 24U, 8U, CLK_KIND_SDH, CLK_PERIPH_SDH1},      /* SDH1 */
    {3U, 16U, 2U, 0U, 4U, CLK_KIND_I2S, CLK_PERIPH_I2S0},       /* I2S0 */
    {2U, 16U, 2U, 4U, 4U, CLK_KIND_I2S, CLK_PERIPH_I2S1},       /* I2S1 */
    {2U, 28U, 1U, 24U, 8U, CLK_KIND_PSIO, CLK_PERIPH_PSIO},     /* PSIO */
    {0U, 8U, 0U, 4U, 4U, CLK_KIND_USBD, CLK_PERIPH_USBD} /* USBD */};

M460_STATIC_ASSERT(CLK_KERNEL_USBD == (CLK_KERNEL_COUNT - 1U), clk_kernel_table);
M460_STATIC_ASSERT(CLK_SOURCE_HCLK == (CLK_SOURCE_COUNT - 1U), clk_source_table);

/* Selector code of a source for one kind of module, CLK_NO_SOURCE when it does not exist.
 * Columns: HXT, LXT, LIRC, HIRC, HIRC48M, PLL / 2, bus clock, HCLK / 2048, pin, HCLK. */
static uint32_t CLK_KernelSourceCode(uint32_t kind, uint32_t source)
{
    static const uint8_t code[CLK_KIND_COUNT][CLK_SOURCE_COUNT] = {
        {0U, 1U, 5U, 7U, 0xFFU, 0xFFU, 2U, 0xFFU, 3U, 0xFFU},             /* TMR */
        {0xFFU, 1U, 3U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 2U, 0xFFU, 0xFFU},    /* WDT */
        {0xFFU, 0xFFU, 3U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 2U, 0xFFU, 0xFFU}, /* WWDT */
        {0U, 0xFFU, 0xFFU, 3U, 4U, 1U, 2U, 0xFFU, 0xFFU, 0xFFU},          /* SPI0..3 */
        {0U, 0xFFU, 0xFFU, 3U, 0xFFU, 1U, 2U, 0xFFU, 0xFFU, 0xFFU},       /* SPI4..10 */
        {0U, 0xFFU, 0xFFU, 3U, 0xFFU, 1U, 2U, 0xFFU, 0xFFU, 0xFFU},       /* QSPI */
        {0U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 1U, 0xFFU, 0xFFU, 0xFFU, 0xFFU}, /* CANFD */
        {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 1U, 2U, 0xFFU, 0xFFU, 0xFFU}, /* EADC */
        {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 1U, 0xFFU, 0xFFU, 0U}, /* EPWM, BPWM */
        {0U, 0xFFU, 0xFFU, 3U, 0xFFU, 1U, 0xFFU, 0xFFU, 0xFFU, 2U},       /* SDH */
        {0U, 0xFFU, 0xFFU, 3U, 4U, 1U, 2U, 0xFFU, 0xFFU, 0xFFU},          /* I2S */
        {0U, 1U, 4U, 5U, 0xFFU, 3U, 2U, 0xFFU, 0xFFU, 0xFFU},             /* PSIO */
        {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0U, 1U, 0xFFU, 0xFFU, 0xFFU, 0xFFU}  /* USBD */
    };
    return code[kind][source];
}

/* Width of the selector field, as a mask. */
static uint32_t CLK_KernelSelectMask(uint32_t kind)
{
    static const uint8_t mask[CLK_KIND_COUNT] = {7U, 3U, 3U, 7U, 7U, 3U, 3U,
                                                 3U, 1U, 3U, 7U, 7U, 1U};
    return mask[kind];
}

/* CLK_STATUS flag a source needs; 0: the source always runs or is outside the chip. */
static uint32_t CLK_KernelSourceStable(uint32_t source)
{
    static const uint32_t mask[CLK_SOURCE_COUNT] = {CLK_STATUS_HXTSTB_Msk,
                                                    CLK_STATUS_LXTSTB_Msk,
                                                    CLK_STATUS_LIRCSTB_Msk,
                                                    CLK_STATUS_HIRCSTB_Msk,
                                                    CLK_STATUS_HIRC48MSTB_Msk,
                                                    CLK_STATUS_PLLSTB_Msk,
                                                    0U,
                                                    0U,
                                                    0U,
                                                    0U};
    return ((CLK->STATUS & mask[source]) == mask[source]) ? 1U : 0U;
}

static volatile uint32_t *CLK_SelectRegister(uint32_t index)
{
    /* CLKSEL0..CLKSEL3 are consecutive, CLKSEL4 is apart */
    return (index < 4U) ? (&CLK->CLKSEL0 + index) : &CLK->CLKSEL4;
}

static volatile uint32_t *CLK_DividerRegister(uint32_t index)
{
    volatile uint32_t *reg;

    if (index < 4U)
    {
        reg = &CLK->CLKDIV0 + index; /* CLKDIV0..CLKDIV3 are consecutive */
    }
    else
    {
        reg = &CLK->CLKDIV5;
    }
    return reg;
}

/* 1 when the gate of the module is off, or is not checked. */
static uint32_t CLK_KernelGateOff(uint32_t gate)
{
    return ((gate == CLK_NO_GATE) || ((*CLK_PeriphRegister(gate) & (1U << (gate & 0xFFU))) == 0U))
               ? 1U
               : 0U;
}

/* Selector code of the UART clock for a source, CLK_NO_SOURCE when a UART cannot use it. */
static uint32_t CLK_UartSourceCode(uint32_t source)
{
    static const uint8_t code[CLK_SOURCE_COUNT] = {CLK_UART_CLOCK_HXT, CLK_UART_CLOCK_LXT,
                                                   CLK_NO_SOURCE,      CLK_UART_CLOCK_HIRC,
                                                   CLK_NO_SOURCE,      CLK_UART_CLOCK_PLL_DIV2,
                                                   CLK_NO_SOURCE,      CLK_NO_SOURCE,
                                                   CLK_NO_SOURCE,      CLK_NO_SOURCE};
    return code[source];
}

/* 1 when a module that the library can configure (CLK_KernelClockConfig, CLK_UartClockConfig)
 * has its clock on and selects the source. WDT and WWDT count with the WDT gate. Read only. */
static uint32_t CLK_SourceInUse(uint32_t source)
{
    const CLK_KernelSite *site;
    CLK_UartClockSite uart;
    uint32_t gate;
    uint32_t code;
    uint32_t n;

    for (n = 0U; n < CLK_KERNEL_COUNT; n++)
    {
        site = &s_kernelSite[n];
        code = CLK_KernelSourceCode(site->kind, source);
        gate = (site->gate == CLK_NO_GATE) ? CLK_PERIPH_WDT : site->gate;
        if ((code != CLK_NO_SOURCE) && (CLK_KernelGateOff(gate) == 0U) &&
            (((*CLK_SelectRegister(site->selReg) >> site->selPos) &
              CLK_KernelSelectMask(site->kind)) == code))
        {
            return 1U;
        }
    }
    code = CLK_UartSourceCode(source);
    for (n = 0U; (code != CLK_NO_SOURCE) && (n < CLK_UART_COUNT); n++)
    {
        uart = CLK_UartSite(n);
        if ((CLK_UartClockEnabled(n) != 0U) && (((*uart.sel >> uart.selPos) & 0x3U) == code))
        {
            return 1U;
        }
    }
    return 0U;
}

/* 1 when a CAN FD unit with its clock on selects PLL / 2. Read only. */
static uint32_t CLK_CanfdOnPll(void)
{
    const CLK_KernelSite *site;
    uint32_t n;

    for (n = CLK_KERNEL_CANFD0; n <= CLK_KERNEL_CANFD3; n++)
    {
        site = &s_kernelSite[n];
        if ((CLK_KernelGateOff(site->gate) == 0U) &&
            (((CLK->CLKSEL0 >> site->selPos) & 3U) ==
             CLK_KernelSourceCode(CLK_KIND_CANFD, CLK_SOURCE_PLL_DIV2)))
        {
            return 1U;
        }
    }
    return 0U;
}

SPL_Status CLK_KernelClockConfig(uint32_t kernel, uint32_t source, uint32_t divider)
{
    const CLK_KernelSite *site;
    volatile uint32_t *reg;
    uint32_t code;
    uint32_t mask;

    if ((kernel >= CLK_KERNEL_COUNT) || (source >= CLK_SOURCE_COUNT))
    {
        return SPL_ERR_PARAM; /* table index */
    }
    site = &s_kernelSite[kernel];
    code = CLK_KernelSourceCode(site->kind, source);
    if ((code == CLK_NO_SOURCE) || (((divider - 1U) >> site->divBits) != 0U))
    {
        return SPL_ERR_PARAM; /* reserved code, or a divider (also 0) that would spill */
    }
    SPL_REQUIRE(
        (M460_RegistersUnlocked() != 0U) ||
            ((site->selReg != 0U) && (site->kind != CLK_KIND_WDT) && (site->kind != CLK_KIND_WWDT)),
        SPL_ERR_STATE);
    SPL_REQUIRE(CLK_KernelGateOff(site->gate) != 0U, SPL_ERR_STATE);
    if (CLK_KernelSourceStable(source) == 0U)
    {
        return SPL_ERR_STATE; /* kernel source not stable */
    }
    if ((site->kind == CLK_KIND_CANFD) && (source == CLK_SOURCE_PLL_DIV2) &&
        ((CLK->PLLCTL & CLK_PLLCTL_PLLSRC_Msk) != 0U))
    {
        return SPL_ERR_STATE; /* PLL from the RC oscillator: out of the CAN tolerance */
    }
    if ((source == CLK_SOURCE_HIRC48M) && (site->kind == CLK_KIND_USBD) && (divider != 1U))
    {
        return SPL_ERR_PARAM; /* USBDIV divides PLL / 2 only: the request cannot be met */
    }
    mask = CLK_KernelSelectMask(site->kind);
    reg = CLK_SelectRegister(site->selReg);
    *reg = (*reg & ~(mask << site->selPos)) | (code << site->selPos);
    if (((*reg >> site->selPos) & mask) != code)
    {
        return SPL_ERR_HW; /* selector write refused */
    }
    if (site->divBits != 0U)
    {
        mask = (1U << site->divBits) - 1U;
        reg = CLK_DividerRegister(site->divReg);
        *reg = (*reg & ~(mask << site->divPos)) | ((divider - 1U) << site->divPos);
        if (((*reg >> site->divPos) & mask) != (divider - 1U))
        {
            return SPL_ERR_HW; /* divider write refused */
        }
    }
    return SPL_OK;
}
