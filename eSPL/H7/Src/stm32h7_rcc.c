/* Reset and clock control driver (Docs/v0.2_RCC_CONTRACT.md; v0.3 kernel clock extension and
 * rules RCCK-4 / RCCK-5: Docs/v0.3_RCC_KERNEL_CONTRACT.md). No static state, no waits. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_rcc.h"
#include "stm32h7_pwr.h"
#include "stm32h7_flash.h"
#include "stm32h7_dbgmcu.h"
#include "stm32h7_clk_limits.h"
#include "stm32h7_usart_kernel.h"
#include "stm32h7_rcc_up.h"
#include "stm32h7_hrtim_run.h"
#include "stm32h7_fdcan_run.h"
#include "stm32h7_adc_run.h"
#include "stm32h7_dac_run.h"
#include "stm32h7_comp_run.h"
#include "stm32h7_eth_run.h"
#include "stm32h7_vrefbuf_run.h"
#include "stm32h7_opamp_run.h"
#include "stm32h7_quadspi_run.h"
#include "stm32h7_fmc_run.h"
#include "stm32h7_sdmmc_run.h"
#include "stm32h7_usb_run.h"
#include "stm32h7_spi_run.h"

#define RCC_HSI_HZ CLK_MHZ(64U)
#define RCC_CSI_HZ CLK_MHZ(4U)
#define RCC_SYSCLK_RUNSTAR_MAX_HZ CLK_MHZ(64U) /* PLAN section 5 question 1 */
#define RCC_SW_HSI 0U
#define RCC_SW_CSI 1U
#define RCC_SW_HSE 2U
#define RCC_SW_PLL1 3U
#define RCC_PLLSRC_NONE 3U
#define RCC_BDCR_BYTE0_KEEP (RCC_BDCR_LSEBYP | RCC_BDCR_LSEDRV | RCC_BDCR_LSECSSON)
#define RCC_PLL23_MASK                                                                             \
    (RCC_PLLCFGR_PLL2FRACEN | RCC_PLLCFGR_PLL2VCOSEL | RCC_PLLCFGR_PLL2RGE |                       \
     RCC_PLLCFGR_PLL3FRACEN | RCC_PLLCFGR_PLL3VCOSEL | RCC_PLLCFGR_PLL3RGE | RCC_PLLCFGR_DIVP2EN | \
     RCC_PLLCFGR_DIVQ2EN | RCC_PLLCFGR_DIVR2EN | RCC_PLLCFGR_DIVP3EN | RCC_PLLCFGR_DIVQ3EN |       \
     RCC_PLLCFGR_DIVR3EN)
#define RCC_NBUS 9U

/* Valid clock-enable and reset bits per bus (CMSIS stm32h743xx.h v1.10.7; contract table). */
static const uint32_t rcc_en_valid[] = {
    RCC_AHB1ENR_DMA1EN | RCC_AHB1ENR_DMA2EN | RCC_AHB1ENR_ADC12EN | RCC_AHB1ENR_ETH1MACEN |
        RCC_AHB1ENR_ETH1TXEN | RCC_AHB1ENR_ETH1RXEN | RCC_AHB1ENR_USB1OTGHSEN |
        RCC_AHB1ENR_USB1OTGHSULPIEN | RCC_AHB1ENR_USB2OTGFSEN | RCC_AHB1ENR_USB2OTGFSULPIEN,
    RCC_AHB2ENR_DCMIEN | RCC_AHB2ENR_RNGEN | RCC_AHB2ENR_SDMMC2EN | RCC_AHB2ENR_SRAM1EN |
        RCC_AHB2ENR_SRAM2EN | RCC_AHB2ENR_SRAM3EN,
    RCC_AHB3ENR_MDMAEN | RCC_AHB3ENR_DMA2DEN | RCC_AHB3ENR_JPGDECEN | RCC_AHB3ENR_FMCEN |
        RCC_AHB3ENR_QSPIEN | RCC_AHB3ENR_SDMMC1EN,
    RCC_AHB4ENR_GPIOAEN | RCC_AHB4ENR_GPIOBEN | RCC_AHB4ENR_GPIOCEN | RCC_AHB4ENR_GPIODEN |
        RCC_AHB4ENR_GPIOEEN | RCC_AHB4ENR_GPIOFEN | RCC_AHB4ENR_GPIOGEN | RCC_AHB4ENR_GPIOHEN |
        RCC_AHB4ENR_GPIOIEN | RCC_AHB4ENR_GPIOJEN | RCC_AHB4ENR_GPIOKEN | RCC_AHB4ENR_CRCEN |
        RCC_AHB4ENR_BDMAEN | RCC_AHB4ENR_ADC3EN | RCC_AHB4ENR_HSEMEN | RCC_AHB4ENR_BKPRAMEN,
    RCC_APB1LENR_TIM2EN | RCC_APB1LENR_TIM3EN | RCC_APB1LENR_TIM4EN | RCC_APB1LENR_TIM5EN |
        RCC_APB1LENR_TIM6EN | RCC_APB1LENR_TIM7EN | RCC_APB1LENR_TIM12EN | RCC_APB1LENR_TIM13EN |
        RCC_APB1LENR_TIM14EN | RCC_APB1LENR_LPTIM1EN | RCC_APB1LENR_SPI2EN | RCC_APB1LENR_SPI3EN |
        RCC_APB1LENR_SPDIFRXEN | RCC_APB1LENR_USART2EN | RCC_APB1LENR_USART3EN |
        RCC_APB1LENR_UART4EN | RCC_APB1LENR_UART5EN | RCC_APB1LENR_I2C1EN | RCC_APB1LENR_I2C2EN |
        RCC_APB1LENR_I2C3EN | RCC_APB1LENR_CECEN | RCC_APB1LENR_DAC12EN | RCC_APB1LENR_UART7EN |
        RCC_APB1LENR_UART8EN,
    RCC_APB1HENR_CRSEN | RCC_APB1HENR_SWPMIEN | RCC_APB1HENR_OPAMPEN | RCC_APB1HENR_MDIOSEN |
        RCC_APB1HENR_FDCANEN,
    RCC_APB2ENR_TIM1EN | RCC_APB2ENR_TIM8EN | RCC_APB2ENR_USART1EN | RCC_APB2ENR_USART6EN |
        RCC_APB2ENR_SPI1EN | RCC_APB2ENR_SPI4EN | RCC_APB2ENR_TIM15EN | RCC_APB2ENR_TIM16EN |
        RCC_APB2ENR_TIM17EN | RCC_APB2ENR_SPI5EN | RCC_APB2ENR_SAI1EN | RCC_APB2ENR_SAI2EN |
        RCC_APB2ENR_SAI3EN | RCC_APB2ENR_DFSDM1EN | RCC_APB2ENR_HRTIMEN,
    RCC_APB3ENR_LTDCEN | RCC_APB3ENR_WWDG1EN,
    RCC_APB4ENR_SYSCFGEN | RCC_APB4ENR_LPUART1EN | RCC_APB4ENR_SPI6EN | RCC_APB4ENR_I2C4EN |
        RCC_APB4ENR_LPTIM2EN | RCC_APB4ENR_LPTIM3EN | RCC_APB4ENR_LPTIM4EN | RCC_APB4ENR_LPTIM5EN |
        RCC_APB4ENR_COMP12EN | RCC_APB4ENR_VREFEN | RCC_APB4ENR_RTCAPBEN | RCC_APB4ENR_SAI4EN};

static const uint32_t rcc_rst_valid[] = {
    RCC_AHB1RSTR_DMA1RST | RCC_AHB1RSTR_DMA2RST | RCC_AHB1RSTR_ADC12RST | RCC_AHB1RSTR_ETH1MACRST |
        RCC_AHB1RSTR_USB1OTGHSRST | RCC_AHB1RSTR_USB2OTGFSRST,
    RCC_AHB2RSTR_DCMIRST | RCC_AHB2RSTR_RNGRST | RCC_AHB2RSTR_SDMMC2RST,
    RCC_AHB3RSTR_MDMARST | RCC_AHB3RSTR_DMA2DRST | RCC_AHB3RSTR_JPGDECRST | RCC_AHB3RSTR_FMCRST |
        RCC_AHB3RSTR_QSPIRST | RCC_AHB3RSTR_SDMMC1RST,
    RCC_AHB4RSTR_GPIOARST | RCC_AHB4RSTR_GPIOBRST | RCC_AHB4RSTR_GPIOCRST | RCC_AHB4RSTR_GPIODRST |
        RCC_AHB4RSTR_GPIOERST | RCC_AHB4RSTR_GPIOFRST | RCC_AHB4RSTR_GPIOGRST |
        RCC_AHB4RSTR_GPIOHRST | RCC_AHB4RSTR_GPIOIRST | RCC_AHB4RSTR_GPIOJRST |
        RCC_AHB4RSTR_GPIOKRST | RCC_AHB4RSTR_CRCRST | RCC_AHB4RSTR_BDMARST | RCC_AHB4RSTR_ADC3RST |
        RCC_AHB4RSTR_HSEMRST,
    RCC_APB1LRSTR_TIM2RST | RCC_APB1LRSTR_TIM3RST | RCC_APB1LRSTR_TIM4RST | RCC_APB1LRSTR_TIM5RST |
        RCC_APB1LRSTR_TIM6RST | RCC_APB1LRSTR_TIM7RST | RCC_APB1LRSTR_TIM12RST |
        RCC_APB1LRSTR_TIM13RST | RCC_APB1LRSTR_TIM14RST | RCC_APB1LRSTR_LPTIM1RST |
        RCC_APB1LRSTR_SPI2RST | RCC_APB1LRSTR_SPI3RST | RCC_APB1LRSTR_SPDIFRXRST |
        RCC_APB1LRSTR_USART2RST | RCC_APB1LRSTR_USART3RST | RCC_APB1LRSTR_UART4RST |
        RCC_APB1LRSTR_UART5RST | RCC_APB1LRSTR_I2C1RST | RCC_APB1LRSTR_I2C2RST |
        RCC_APB1LRSTR_I2C3RST | RCC_APB1LRSTR_CECRST | RCC_APB1LRSTR_DAC12RST |
        RCC_APB1LRSTR_UART7RST | RCC_APB1LRSTR_UART8RST,
    RCC_APB1HRSTR_CRSRST | RCC_APB1HRSTR_SWPMIRST | RCC_APB1HRSTR_OPAMPRST |
        RCC_APB1HRSTR_MDIOSRST | RCC_APB1HRSTR_FDCANRST,
    RCC_APB2RSTR_TIM1RST | RCC_APB2RSTR_TIM8RST | RCC_APB2RSTR_USART1RST | RCC_APB2RSTR_USART6RST |
        RCC_APB2RSTR_SPI1RST | RCC_APB2RSTR_SPI4RST | RCC_APB2RSTR_TIM15RST |
        RCC_APB2RSTR_TIM16RST | RCC_APB2RSTR_TIM17RST | RCC_APB2RSTR_SPI5RST |
        RCC_APB2RSTR_SAI1RST | RCC_APB2RSTR_SAI2RST | RCC_APB2RSTR_SAI3RST |
        RCC_APB2RSTR_DFSDM1RST | RCC_APB2RSTR_HRTIMRST,
    RCC_APB3RSTR_LTDCRST,
    RCC_APB4RSTR_SYSCFGRST | RCC_APB4RSTR_LPUART1RST | RCC_APB4RSTR_SPI6RST | RCC_APB4RSTR_I2C4RST |
        RCC_APB4RSTR_LPTIM2RST | RCC_APB4RSTR_LPTIM3RST | RCC_APB4RSTR_LPTIM4RST |
        RCC_APB4RSTR_LPTIM5RST | RCC_APB4RSTR_COMP12RST | RCC_APB4RSTR_VREFRST |
        RCC_APB4RSTR_SAI4RST};

/* CCL-2 YAP-03: a missing initializer would silently mark a bus as having no valid bits. */
_Static_assert((sizeof(rcc_en_valid) / sizeof(rcc_en_valid[0])) == RCC_NBUS,
               "rcc_en_valid initializer count");
_Static_assert((sizeof(rcc_rst_valid) / sizeof(rcc_rst_valid[0])) == RCC_NBUS,
               "rcc_rst_valid initializer count");

/* Register image used to evaluate a configuration before writing it. */
typedef struct
{
    uint32_t cr;
    uint32_t cfgr;
    uint32_t d1cfgr;
    uint32_t d2cfgr;
    uint32_t d3cfgr;
    uint32_t pllckselr;
    uint32_t pllcfgr;
    uint32_t pll1divr;
    uint32_t pll1fracr;
} RCC_Image;

static void RCC_ReadImage(RCC_Image *r)
{
    r->cr = RCC->CR;
    r->cfgr = RCC->CFGR;
    r->d1cfgr = RCC->D1CFGR;
    r->d2cfgr = RCC->D2CFGR;
    r->d3cfgr = RCC->D3CFGR;
    r->pllckselr = RCC->PLLCKSELR;
    r->pllcfgr = RCC->PLLCFGR;
    r->pll1divr = RCC->PLL1DIVR;
    r->pll1fracr = RCC->PLL1FRACR;
}

static uint32_t RCC_Sws(uint32_t cfgr)
{
    return (cfgr & RCC_CFGR_SWS) >> RCC_CFGR_SWS_Pos;
}

/* D1CPRE / HPRE: 0xxx -> 1, 1000 -> 2 ... 1011 -> 16, 1100 -> 64 ... 1111 -> 512. */
static uint32_t RCC_DivAhb(uint32_t code)
{
    uint32_t div = 1U;

    if (code >= 12U)
    {
        div = (uint32_t)1U << (code - 6U);
    }
    else if (code >= 8U)
    {
        div = (uint32_t)1U << (code - 7U);
    }
    else
    {
        /* 0xxx: not divided */
    }
    return div;
}

/* DxPPRE: 0xx -> 1, 100 -> 2 ... 111 -> 16. */
static uint32_t RCC_DivApb(uint32_t code)
{
    return (code >= 4U) ? ((uint32_t)1U << (code - 3U)) : 1U;
}

static uint32_t RCC_EncAhb(uint32_t div, uint32_t *code)
{
    uint32_t c;

    for (c = 8U; c <= 15U; c++)
    {
        if (RCC_DivAhb(c) == div)
        {
            *code = c;
            return 1U;
        }
    }
    if (div == 1U)
    {
        *code = 0U;
        return 1U;
    }
    return 0U;
}

static uint32_t RCC_EncApb(uint32_t div, uint32_t *code)
{
    uint32_t c;

    for (c = 4U; c <= 7U; c++)
    {
        if (RCC_DivApb(c) == div)
        {
            *code = c;
            return 1U;
        }
    }
    if (div == 1U)
    {
        *code = 0U;
        return 1U;
    }
    return 0U;
}

/* hse_hz: 0 = unknown; otherwise 4..48 MHz (crystal) / 4..50 MHz (bypass). */
static SPL_Status RCC_CheckHseHz(uint32_t hse_hz, uint32_t cr)
{
    uint32_t max = ((cr & RCC_CR_HSEBYP) != 0U) ? CLK_MHZ(50U) : CLK_MHZ(48U);

    SPL_REQUIRE(!((hse_hz != 0U) && ((hse_hz < CLK_MHZ(4U)) || (hse_hz > max))), SPL_ERR_PARAM);
    return SPL_OK;
}

/* Frequency of HSI (0) / CSI (1) / HSE (2). chk_divf: HSIDIVF = 0 -> SPL_BUSY. */
static SPL_Status RCC_SourceHz(uint32_t src, uint32_t cr, uint32_t hse_hz, uint32_t chk_divf,
                               uint32_t *hz)
{
    if (src == 0U)
    {
        if ((chk_divf != 0U) && ((cr & RCC_CR_HSIDIVF) == 0U))
        {
            return SPL_BUSY; /* new HSIDIV not propagated yet (RM0433 8.7.2) */
        }
        *hz = RCC_HSI_HZ >> ((cr & RCC_CR_HSIDIV) >> RCC_CR_HSIDIV_Pos);
    }
    else if (src == 1U)
    {
        *hz = RCC_CSI_HZ;
    }
    else
    {
        SPL_REQUIRE(hse_hz != 0U, SPL_ERR_STATE);
        *hz = hse_hz;
    }
    return SPL_OK;
}

/* a / b, rounded down (up = 0) or up (up = 1); b > 0. Chained round-up divisions give the round-up of the exact
 * quotient (ceil(ceil(x / a) / b) = ceil(x / (a b))), so limit checks on up-rounded clocks are exact (M460-015). */
static uint64_t RCC_Quot(uint64_t a, uint64_t b, uint32_t up)
{
    return (up != 0U) ? ((a / b) + (((a % b) != 0U) ? 1U : 0U)) : (a / b);
}

/* PLL1 P (use_q = 0) or Q (use_q = 1) output of an image (integer mode only); up: round the output up. */
static SPL_Status RCC_Pll1Calc(const RCC_Image *r, uint32_t hse_hz, uint32_t chk_divf, uint32_t use_q, uint32_t up,
                               uint32_t *p_hz)
{
    uint32_t src = r->pllckselr & RCC_PLLCKSELR_PLLSRC;
    uint32_t m = (r->pllckselr & RCC_PLLCKSELR_DIVM1) >> RCC_PLLCKSELR_DIVM1_Pos;
    uint32_t n = ((r->pll1divr & RCC_PLL1DIVR_N1) >> RCC_PLL1DIVR_N1_Pos) + 1U;
    uint32_t p = (use_q != 0U) ? (((r->pll1divr & RCC_PLL1DIVR_Q1) >> RCC_PLL1DIVR_Q1_Pos) + 1U)
                               : (((r->pll1divr & RCC_PLL1DIVR_P1) >> RCC_PLL1DIVR_P1_Pos) + 1U);
    uint32_t src_hz = 0U;
    uint64_t q;
    SPL_Status st;

    SPL_REQUIRE((r->pllcfgr & RCC_PLLCFGR_PLL1FRACEN) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((r->pll1fracr & RCC_PLL1FRACR_FRACN1) == 0U,
                SPL_ERR_STATE); /* fractional N is not part of v0.2 */
    SPL_REQUIRE(src != RCC_PLLSRC_NONE, SPL_ERR_STATE);
    /* CCL-2: m comes from a register field (0 = PLL1 prescaler off): a plain check at every level,
     * the division below must never see 0 (FAST skips SPL_REQUIRE). */
    if (m == 0U)
    {
        return SPL_ERR_STATE;
    }
    st = RCC_SourceHz(src, r->cr, hse_hz, chk_divf, &src_hz);
    if (st != SPL_OK)
    {
        return st;
    }
    q = RCC_Quot((uint64_t)src_hz * n, (uint64_t)m * p, up);
    /* CCL-2 CC-10: register field extremes (for example 48 MHz, m = 1, n = 512, p = 1) exceed 32
     * bits; saturate so every limit check downstream rejects the value instead of seeing a
     * wrapped one. */
    *p_hz = (q > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)q;
    return SPL_OK;
}

/* PLL1 P (use_q = 0) or Q (use_q = 1) output of an image, rounded down. */
static SPL_Status RCC_Pll1Sel(const RCC_Image *r, uint32_t hse_hz, uint32_t chk_divf, uint32_t use_q,
                              uint32_t *p_hz)
{
    return RCC_Pll1Calc(r, hse_hz, chk_divf, use_q, 0U, p_hz);
}

/* Clock tree of an image with system clock switch code sw (RM0433 Figure 49, Table 57). up = 0: every clock rounded
 * down (RCC_GetClocks); up = 1: every clock rounded up, so a "<= limit" check and FLASH_CalcLatency judge the exact
 * frequency (M460-015 propagation, WORK_QUEUE Q-014; before, a clock a fraction of 1 Hz above a limit passed). */
static SPL_Status RCC_Calc(const RCC_Image *r, uint32_t sw, uint32_t hse_hz, uint32_t chk_divf, uint32_t up,
                           RCC_ClocksTypeDef *c)
{
    uint32_t pll = 0U;
    uint32_t sys = 0U;
    uint32_t pre1;
    uint32_t pre2;
    uint32_t timpre = ((r->cfgr & RCC_CFGR_TIMPRE) != 0U) ? 1U : 0U;
    SPL_Status st;

    if (sw > RCC_SW_PLL1)
    {
        return SPL_ERR_HW; /* reserved SWS */
    }
    if (((r->cr & RCC_CR_PLL1ON) != 0U) || (sw == RCC_SW_PLL1))
    {
        st = RCC_Pll1Calc(r, hse_hz, chk_divf, 0U, up, &pll);
        if (st != SPL_OK)
        {
            return st;
        }
    }
    if (sw == RCC_SW_PLL1)
    {
        sys = pll;
    }
    else
    {
        st = RCC_SourceHz(sw, r->cr, hse_hz, chk_divf, &sys);
        if (st != SPL_OK)
        {
            return st;
        }
    }
    c->sysclk_hz = sys;
    c->cpu_hz = (uint32_t)RCC_Quot(sys, RCC_DivAhb((r->d1cfgr & RCC_D1CFGR_D1CPRE) >> RCC_D1CFGR_D1CPRE_Pos), up);
    c->hclk_hz = (uint32_t)RCC_Quot(c->cpu_hz, RCC_DivAhb((r->d1cfgr & RCC_D1CFGR_HPRE) >> RCC_D1CFGR_HPRE_Pos), up);
    c->pclk3_hz =
        (uint32_t)RCC_Quot(c->hclk_hz, RCC_DivApb((r->d1cfgr & RCC_D1CFGR_D1PPRE) >> RCC_D1CFGR_D1PPRE_Pos), up);
    pre1 = RCC_DivApb((r->d2cfgr & RCC_D2CFGR_D2PPRE1) >> RCC_D2CFGR_D2PPRE1_Pos);
    pre2 = RCC_DivApb((r->d2cfgr & RCC_D2CFGR_D2PPRE2) >> RCC_D2CFGR_D2PPRE2_Pos);
    c->pclk1_hz = (uint32_t)RCC_Quot(c->hclk_hz, pre1, up);
    c->pclk2_hz = (uint32_t)RCC_Quot(c->hclk_hz, pre2, up);
    c->pclk4_hz = (uint32_t)RCC_Quot(c->hclk_hz, RCC_DivApb((r->d3cfgr & RCC_D3CFGR_D3PPRE) >> RCC_D3CFGR_D3PPRE_Pos), up);
    /* Table 57: TIMPRE = 0 -> hclk if prescaler <= 2 else 2 x pclk; TIMPRE = 1 -> hclk if <= 4
     * else 4 x pclk. */
    c->tim_apb1_hz = (pre1 <= ((timpre != 0U) ? 4U : 2U))
                         ? c->hclk_hz
                         : (c->pclk1_hz * ((timpre != 0U) ? 4U : 2U));
    c->tim_apb2_hz = (pre2 <= ((timpre != 0U) ? 4U : 2U))
                         ? c->hclk_hz
                         : (c->pclk2_hz * ((timpre != 0U) ? 4U : 2U));
    c->pll1_p_hz = ((r->cr & RCC_CR_PLL1ON) != 0U) ? pll : 0U;
    return SPL_OK;
}

/* Delay and VOS rule (contract section "Gecikme ve VOS kurali"). sys_vcol: new sys_ck is a
 * medium-VCO PLL1 output. sysclk_api: the call changes ck_sys (SCUEN and Run* rules always). */
static SPL_Status RCC_CheckRaise(const RCC_ClocksTypeDef *o, const RCC_ClocksTypeDef *n,
                                 uint32_t sys_vcol, uint32_t sysclk_api)
{
    uint32_t raise_sys = (n->sysclk_hz > o->sysclk_hz) ? 1U : 0U;
    uint32_t raise_cpu = (n->cpu_hz > o->cpu_hz) ? 1U : 0U;
    uint32_t raise_hclk = (n->hclk_hz > o->hclk_hz) ? 1U : 0U;
    uint32_t raise_p1 = (n->pclk1_hz > o->pclk1_hz) ? 1U : 0U;
    uint32_t raise_p2 = (n->pclk2_hz > o->pclk2_hz) ? 1U : 0U;
    uint32_t raise_p3 = (n->pclk3_hz > o->pclk3_hz) ? 1U : 0U;
    uint32_t raise_p4 = (n->pclk4_hz > o->pclk4_hz) ? 1U : 0U;
    uint32_t raise = raise_sys | raise_cpu | raise_hclk | raise_p1 | raise_p2 | raise_p3 | raise_p4;
    uint32_t cap_cpu;
    uint32_t cap_sys;
    uint32_t lat;
    uint32_t wrhf;
    uint32_t ws;
    uint32_t code;
    uint16_t rev = 0U;
    PWR_VosStatus vs;
    SPL_Status st;

    SPL_REQUIRE(!(((raise != 0U) || (sysclk_api != 0U)) && ((PWR->CR3 & PWR_CR3_SCUEN) != 0U)),
                SPL_ERR_STATE); /* rule 1: supply not configured (RM0433 6.4.2) */
    if ((sysclk_api != 0U) && ((PWR->CSR1 & PWR_CSR1_ACTVOSRDY) == 0U) &&
        (n->sysclk_hz > RCC_SYSCLK_RUNSTAR_MAX_HZ))
    {
        return SPL_BUSY; /* rule 5 (SCUEN = 0 here: transient) */
    }
    if (raise == 0U)
    {
        return SPL_OK;
    }
    st = PWR_GetVoltageScaling(&vs);
    if (st != SPL_OK)
    {
        return st;
    }
    if ((vs.vos_ready == 0U) || (vs.act_vos_ready == 0U))
    {
        return SPL_BUSY; /* rule 2 */
    }
    cap_cpu = ClkLim_Cpu(vs.vos);
    if (vs.vos == PWR_VOS0)
    {
        st = DBGMCU_GetRevision(&rev);
        if (st != SPL_OK)
        {
            return st;
        }
        if (rev == DBGMCU_REV_T)
        {
            cap_cpu = CLK_REV_T_MAX_HZ;
        }
    }
    cap_sys = cap_cpu;
    if ((sys_vcol != 0U) && (ClkLim_PllP(vs.vos, 1U) < cap_sys))
    {
        cap_sys = ClkLim_PllP(vs.vos, 1U);
    }
    SPL_REQUIRE(!((raise_sys != 0U) && (n->sysclk_hz > cap_sys)), SPL_ERR_STATE);
    SPL_REQUIRE(!((raise_cpu != 0U) && (n->cpu_hz > cap_cpu)), SPL_ERR_STATE);
    SPL_REQUIRE(!((raise_hclk != 0U) && (n->hclk_hz > ClkLim_Hclk(vs.vos))), SPL_ERR_STATE);
    SPL_REQUIRE(!((raise_p1 != 0U) && (n->pclk1_hz > ClkLim_Pclk(vs.vos))), SPL_ERR_STATE);
    SPL_REQUIRE(!((raise_p2 != 0U) && (n->pclk2_hz > ClkLim_Pclk(vs.vos))), SPL_ERR_STATE);
    SPL_REQUIRE(!((raise_p3 != 0U) && (n->pclk3_hz > ClkLim_Pclk(vs.vos))), SPL_ERR_STATE);
    SPL_REQUIRE(!((raise_p4 != 0U) && (n->pclk4_hz > ClkLim_Pclk(vs.vos))),
                SPL_ERR_STATE); /* rule 3: DS12110 Table 112 / Table 137 */
    if (raise_hclk != 0U)
    {
        st = FLASH_GetLatency(&lat, &wrhf);
        if (st != SPL_OK)
        {
            return st;
        }
        if ((FLASH_CalcLatency(n->hclk_hz, vs.vos, &ws, &code) != SPL_OK) || (lat < ws) ||
            (wrhf < code))
        {
            return SPL_ERR_STATE; /* rule 4: raise FLASH latency first (RM0433 4.3.8) */
        }
    }
    return SPL_OK;
}

/* CSS race detection (contract section "CSS yarisi", rule 1): armed when CSS is on and HSE
 * drives SYSCLK (directly or through PLL1) with no switch pending. */
static uint32_t RCC_CssArmed(void)
{
    uint32_t cfgr = RCC->CFGR;
    uint32_t sws = RCC_Sws(cfgr);
    uint32_t armed = 0U;

    if (((RCC->CR & RCC_CR_CSSHSEON) != 0U) && (sws == (cfgr & RCC_CFGR_SW)))
    {
        if ((sws == RCC_SW_HSE) ||
            ((sws == RCC_SW_PLL1) &&
             ((RCC->PLLCKSELR & RCC_PLLCKSELR_PLLSRC) == (uint32_t)RCC_PLLSRC_HSE)))
        {
            armed = 1U;
        }
    }
    return armed;
}

/* RCC_CR read-modify-write (no W1C or trigger bits), read back, CSS check. */
static SPL_Status RCC_WriteCr(uint32_t clear, uint32_t set)
{
    uint32_t armed = RCC_CssArmed();

    RCC->CR = (RCC->CR & ~clear) | set;
    (void)RCC->CR;
    if ((armed != 0U) && (RCC_Sws(RCC->CFGR) == RCC_SW_HSI))
    {
        return SPL_ERR_HW; /* HSE failed during the call: SYSCLK forced to HSI */
    }
    return SPL_OK;
}

/* Q-020 1i (M460 e11c163c propagation): clears an oscillator / PLL ON bit and reads it back. A bit
 * the hardware keeps set (RM0433 8.7.2: HSION, CSION, HSEON, PLL1ON cannot be cleared while the
 * clock is the SYSCLK or feeds it) is SPL_ERR_HW, every level. */
static SPL_Status RCC_ClearOn(uint32_t onbit)
{
    SPL_Status st = RCC_WriteCr(onbit, 0U);

    if (st != SPL_OK)
    {
        return st;
    }
    if ((RCC->CR & onbit) != 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

/* RCC_BDCR byte 0 only: RTCSEL (byte 1) is write-once and never touched (RCC-A7). */
static void RCC_WriteBdcrByte0(uint32_t value)
{
    *(volatile uint8_t *)&RCC->BDCR = (uint8_t)value;
    (void)RCC->BDCR;
}

static SPL_Status RCC_WriteCheck(volatile uint32_t *reg, uint32_t value)
{
    *reg = value;
    return (*reg == value) ? SPL_OK : SPL_ERR_HW;
}

/* PLL1 limits (contract section "PLL1 sinirlari"). Returns PARAM for an out-of-range frequency,
 * STATE when the reference is unknown. vco_num = src_hz * n (VCO = vco_num / m). */
static SPL_Status RCC_PllCheck(uint32_t src, uint32_t m, uint32_t n, uint32_t p, uint32_t cr,
                               uint32_t hse_hz, uint32_t *vcosel, uint32_t *rge, uint64_t *vco_num)
{
    uint64_t s;
    uint64_t mm = m;
    uint64_t mp = (uint64_t)m * p;
    uint32_t src_hz;

    if (src == (uint32_t)RCC_PLLSRC_HSI)
    {
        SPL_REQUIRE((cr & RCC_CR_HSIDIVF) != 0U,
                    SPL_ERR_STATE); /* HSIDIV propagating: reference unknown */
        src_hz = RCC_HSI_HZ >> ((cr & RCC_CR_HSIDIV) >> RCC_CR_HSIDIV_Pos);
    }
    else if (src == (uint32_t)RCC_PLLSRC_CSI)
    {
        src_hz = RCC_CSI_HZ;
    }
    else
    {
        SPL_REQUIRE(hse_hz != 0U, SPL_ERR_STATE);
        src_hz = hse_hz;
    }
    s = src_hz;
    SPL_REQUIRE(s >= CLK_MHZ64(1U) * mm, SPL_ERR_PARAM);
    SPL_REQUIRE(s <= CLK_MHZ64(16U) * mm, SPL_ERR_PARAM); /* ref1_ck 1..16 MHz */
    *vcosel = (s <= CLK_MHZ64(2U) * mm) ? 1U : 0U;
    if (*vcosel != 0U)
    {
        *rge = 0U;
    }
    else if (s <= CLK_MHZ64(4U) * mm)
    {
        *rge = 1U;
    }
    else if (s <= CLK_MHZ64(8U) * mm)
    {
        *rge = 2U;
    }
    else
    {
        *rge = 3U;
    }
    *vco_num = s * n;
    if (*vcosel != 0U)
    {
        SPL_REQUIRE(*vco_num >= CLK_MHZ64(150U) * mm, SPL_ERR_PARAM);
        SPL_REQUIRE(*vco_num <= CLK_MHZ64(420U) * mm, SPL_ERR_PARAM);
        SPL_REQUIRE((*vco_num * 100U) >= (uint64_t)117000000U * mp, SPL_ERR_PARAM);
        SPL_REQUIRE(*vco_num <= CLK_MHZ64(210U) * mp, SPL_ERR_PARAM); /* DS12110 Table 138 */
    }
    else
    {
        SPL_REQUIRE(*vco_num >= CLK_MHZ64(192U) * mm, SPL_ERR_PARAM);
        SPL_REQUIRE(*vco_num <= CLK_MHZ64(960U) * mm, SPL_ERR_PARAM);
        SPL_REQUIRE((*vco_num * 2U) >= CLK_MHZ64(3U) * mp, SPL_ERR_PARAM);
        SPL_REQUIRE(*vco_num <= CLK_MHZ64(480U) * mp, SPL_ERR_PARAM); /* DS12110 Table 137 */
    }
    return SPL_OK;
}

/* Revision and current-VOS checks on a valid PLL1 configuration (UNSUPPORTED, BUSY, STATE). */
static SPL_Status RCC_PllVosCheck(uint64_t vco_num, uint32_t m, uint32_t p, uint32_t vcosel)
{
    uint64_t mp = (uint64_t)m * p;
    uint16_t rev = 0U;
    PWR_VosStatus vs;
    SPL_Status st = DBGMCU_GetRevision(&rev);

    if (st != SPL_OK)
    {
        return st;
    }
    if ((rev == DBGMCU_REV_T) && (vco_num > CLK_MHZ64(CLK_REV_T_MAX_MHZ) * mp))
    {
        return SPL_ERR_UNSUPPORTED; /* ERRATA ES0392 2.2.21: rev T at most 400 MHz */
    }
    SPL_REQUIRE((PWR->CR3 & PWR_CR3_SCUEN) == 0U, SPL_ERR_STATE);
    st = PWR_GetVoltageScaling(&vs);
    if (st != SPL_OK)
    {
        return st;
    }
    if ((vs.vos_ready == 0U) || (vs.act_vos_ready == 0U))
    {
        return SPL_BUSY;
    }
    SPL_REQUIRE(vco_num <= (uint64_t)ClkLim_PllP(vs.vos, vcosel) * mp,
                SPL_ERR_STATE); /* P above the current VOS limit (DS12110 Table 137 note 2) */
    return SPL_OK;
}

SPL_Status RCC_StartOsc(RCC_Osc osc)
{
    switch (osc)
    {
    case RCC_OSC_HSI:
        return RCC_WriteCr(0U, RCC_CR_HSION);
    case RCC_OSC_CSI:
        return RCC_WriteCr(0U, RCC_CR_CSION);
    case RCC_OSC_HSI48:
        return RCC_WriteCr(0U, RCC_CR_HSI48ON);
    case RCC_OSC_HSE:
        return RCC_WriteCr(0U, RCC_CR_HSEON);
    case RCC_OSC_LSI:
        RCC->CSR = RCC_CSR_LSION;
        (void)RCC->CSR;
        return SPL_OK;
    case RCC_OSC_LSE:
        SPL_REQUIRE((PWR->CR1 & PWR_CR1_DBP) != 0U, SPL_ERR_STATE);
        RCC_WriteBdcrByte0((RCC->BDCR & RCC_BDCR_BYTE0_KEEP) | RCC_BDCR_LSEON);
        if ((RCC->BDCR & RCC_BDCR_LSEON) == 0U)
        {
            return SPL_ERR_HW; /* LSEON not taken (backup domain write-protected, DBP = 0) */
        }
        return SPL_OK;
    default:
        return SPL_ERR_PARAM;
    }
}

/* RCCK-4: 1 when a USART selector uses source code src and a member of that group is clocked. */
static uint32_t RCC_UsartKerUses(uint32_t src)
{
    uint32_t g;

    for (g = 0U; g < UKER_NGROUP; g++)
    {
        if ((UsartKer_Sel(g) == src) && (UsartKer_GroupClocked(g) != 0U))
        {
            return 1U;
        }
    }
    return 0U;
}

/* ---- v0.5A: LPTIM kernel clock selector (RCC-40, RCC-42, RCC-43) ---- */
#define LPKER_NGROUP 3U
#define LPKER_PCLK 0U
#define LPKER_PLL2P 1U
#define LPKER_PLL3R 2U
#define LPKER_LSE 3U
#define LPKER_LSI 4U
#define LPKER_PER 5U
#define LPKER_LSE_HZ 32768U
#define LPKER_LSI_HZ 32000U /* nominal (IWDG_LSI_NOMINAL_HZ); DS12110: 29.4 .. 33.6 kHz */

/* Selector field of a group: LPTIM1SEL (D2CCIP2R), LPTIM2SEL / LPTIM345SEL (D3CCIPR). */
static uint32_t LpKer_Sel(uint32_t g)
{
    uint32_t v;

    if (g == 0U)
    {
        v = (RCC->D2CCIP2R & RCC_D2CCIP2R_LPTIM1SEL_Msk) >> RCC_D2CCIP2R_LPTIM1SEL_Pos;
    }
    else if (g == 1U)
    {
        v = (RCC->D3CCIPR & RCC_D3CCIPR_LPTIM2SEL_Msk) >> RCC_D3CCIPR_LPTIM2SEL_Pos;
    }
    else
    {
        v = (RCC->D3CCIPR & RCC_D3CCIPR_LPTIM345SEL_Msk) >> RCC_D3CCIPR_LPTIM345SEL_Pos;
    }
    return v;
}

/* A member of the group has its bus clock on and LPTIM_CR.ENABLE = 1. A timer whose bus clock is
 * off is not read. */
static uint32_t LpKer_GroupRunning(uint32_t g)
{
    uint32_t run = 0U;

    if (g == 0U)
    {
        run = (((RCC->APB1LENR & RCC_APB1LENR_LPTIM1EN) != 0U) &&
               ((LPTIM1->CR & LPTIM_CR_ENABLE) != 0U))
                  ? 1U
                  : 0U;
    }
    else if (g == 1U)
    {
        run = (((RCC->APB4ENR & RCC_APB4ENR_LPTIM2EN) != 0U) &&
               ((LPTIM2->CR & LPTIM_CR_ENABLE) != 0U))
                  ? 1U
                  : 0U;
    }
    else
    {
        run = ((((RCC->APB4ENR & RCC_APB4ENR_LPTIM3EN) != 0U) &&
                ((LPTIM3->CR & LPTIM_CR_ENABLE) != 0U)) ||
               (((RCC->APB4ENR & RCC_APB4ENR_LPTIM4EN) != 0U) &&
                ((LPTIM4->CR & LPTIM_CR_ENABLE) != 0U)) ||
               (((RCC->APB4ENR & RCC_APB4ENR_LPTIM5EN) != 0U) &&
                ((LPTIM5->CR & LPTIM_CR_ENABLE) != 0U)))
                  ? 1U
                  : 0U;
    }
    return run;
}

/* Some running LPTIM group uses the oscillator `src` (LPKER_LSE / LPKER_LSI) as its kernel clock.
 */
static uint32_t RCC_LptimKerUses(uint32_t src)
{
    uint32_t g;

    for (g = 0U; g < LPKER_NGROUP; g++)
    {
        if ((LpKer_Sel(g) == src) && (LpKer_GroupRunning(g) != 0U))
        {
            return 1U;
        }
    }
    return 0U;
}

/* Source present: LSE needs LSEON + LSERDY, LSI needs LSION + LSIRDY; PCLK is always there. The
 * PLL2P / PLL3R / per_ck states are not tested (an old source in that state is accepted). */
static uint32_t LpKer_Ready(uint32_t code)
{
    uint32_t ok = 1U;

    if (code == LPKER_LSE)
    {
        ok =
            ((RCC->BDCR & (RCC_BDCR_LSEON | RCC_BDCR_LSERDY)) == (RCC_BDCR_LSEON | RCC_BDCR_LSERDY))
                ? 1U
                : 0U;
    }
    else if (code == LPKER_LSI)
    {
        ok = ((RCC->CSR & (RCC_CSR_LSION | RCC_CSR_LSIRDY)) == (RCC_CSR_LSION | RCC_CSR_LSIRDY))
                 ? 1U
                 : 0U;
    }
    else
    {
        /* PCLK and the unsupported codes */
    }
    return ok;
}

/* Group of an LPTIM instance (0: LPTIM1, 1: LPTIM2, 2: LPTIM3..5), 3 for anything else. */
static uint32_t LpKer_GroupOf(const LPTIM_TypeDef *l)
{
    uint32_t g = 3U;

    if (l == LPTIM1)
    {
        g = 0U;
    }
    else if (l == LPTIM2)
    {
        g = 1U;
    }
    else if ((l == LPTIM3) || (l == LPTIM4) || (l == LPTIM5))
    {
        g = 2U;
    }
    else
    {
        /* not an LPTIM */
    }
    return g;
}

/* Timer on the APB2 side (TIM1, TIM8, TIM15, TIM16, TIM17); the other instances are APB1; 2 for
 * none. */
static uint32_t TimKer_Group(const TIM_TypeDef *t)
{
    uint32_t g = 2U;

    if ((t == TIM1) || (t == TIM8) || (t == TIM15) || (t == TIM16) || (t == TIM17))
    {
        g = 1U;
    }
    else if ((t == TIM2) || (t == TIM3) || (t == TIM4) || (t == TIM5) || (t == TIM6) ||
             (t == TIM7) || (t == TIM12) || (t == TIM13) || (t == TIM14))
    {
        g = 0U;
    }
    else
    {
        /* not a timer */
    }
    return g;
}

/* LSE is the kernel clock of a USART or of a running LPTIM (one definition for RCC_StopOsc and
 * RCC_ResetBackupDomain). */
static uint32_t RCC_LseConsumers(void)
{
    return ((RCC_UsartKerUses(UKER_SRC_LSE) != 0U) || (RCC_LptimKerUses(LPKER_LSE) != 0U)) ? 1U
                                                                                           : 0U;
}

/* ---- U-16 (provisional) and HRTIM U-3: a running timer must not see its clock change ---- */
#define RCC_TG_APB1 1U /* TIM2..7, TIM12..14 and an LPTIM1 on PCLK1: pclk1 */
#define RCC_TG_APB2 2U /* TIM1, TIM8, TIM15..17: pclk2 */
#define RCC_TG_APB4 4U /* LPTIM2..5 on PCLK4: pclk4 */
#define RCC_TG_ALL 7U

/* A timer runs when its bus clock is on and CEN is set; TIM1 / 8 / 15 / 16 / 17 also run with MOE
 * set and CEN clear (their outputs are driven although the counter is stopped). */
static uint32_t RCC_TimerOn(const TIM_TypeDef *t, uint32_t enr, uint32_t bit, uint32_t adv)
{
    if ((enr & bit) == 0U)
    {
        return 0U;
    }
    if ((t->CR1 & TIM_CR1_CEN) != 0U)
    {
        return 1U;
    }
    return ((adv != 0U) && ((t->BDTR & TIM_BDTR_MOE) != 0U)) ? 1U : 0U;
}

/* Some timer of the bus groups runs (R: CEN / MOE change by hardware; G: an LPTIM on PCLK). */
static uint32_t RCC_TimersRunning(uint32_t groups)
{
    uint32_t e1 = RCC->APB1LENR;
    uint32_t e2 = RCC->APB2ENR;

    if ((groups & RCC_TG_APB1) != 0U)
    {
        if ((RCC_TimerOn(TIM2, e1, RCC_APB1LENR_TIM2EN, 0U) != 0U) ||
            (RCC_TimerOn(TIM3, e1, RCC_APB1LENR_TIM3EN, 0U) != 0U) ||
            (RCC_TimerOn(TIM4, e1, RCC_APB1LENR_TIM4EN, 0U) != 0U) ||
            (RCC_TimerOn(TIM5, e1, RCC_APB1LENR_TIM5EN, 0U) != 0U) ||
            (RCC_TimerOn(TIM6, e1, RCC_APB1LENR_TIM6EN, 0U) != 0U) ||
            (RCC_TimerOn(TIM7, e1, RCC_APB1LENR_TIM7EN, 0U) != 0U) ||
            (RCC_TimerOn(TIM12, e1, RCC_APB1LENR_TIM12EN, 0U) != 0U) ||
            (RCC_TimerOn(TIM13, e1, RCC_APB1LENR_TIM13EN, 0U) != 0U) ||
            (RCC_TimerOn(TIM14, e1, RCC_APB1LENR_TIM14EN, 0U) != 0U) ||
            ((LpKer_Sel(0U) == LPKER_PCLK) && (LpKer_GroupRunning(0U) != 0U)))
        {
            return 1U;
        }
    }
    if ((groups & RCC_TG_APB2) != 0U)
    {
        if ((RCC_TimerOn(TIM1, e2, RCC_APB2ENR_TIM1EN, 1U) != 0U) ||
            (RCC_TimerOn(TIM8, e2, RCC_APB2ENR_TIM8EN, 1U) != 0U) ||
            (RCC_TimerOn(TIM15, e2, RCC_APB2ENR_TIM15EN, 1U) != 0U) ||
            (RCC_TimerOn(TIM16, e2, RCC_APB2ENR_TIM16EN, 1U) != 0U) ||
            (RCC_TimerOn(TIM17, e2, RCC_APB2ENR_TIM17EN, 1U) != 0U))
        {
            return 1U;
        }
    }
    if ((groups & RCC_TG_APB4) != 0U)
    {
        if (((LpKer_Sel(1U) == LPKER_PCLK) && (LpKer_GroupRunning(1U) != 0U)) ||
            ((LpKer_Sel(2U) == LPKER_PCLK) && (LpKer_GroupRunning(2U) != 0U)))
        {
            return 1U;
        }
    }
    return 0U;
}

/* The divider write changes the clock of a running timer (U-16) or of a running HRTIM (U-3).
 * hclk follows CPRE and HPRE; pclk1 / pclk2 / pclk4 follow hclk and D2PPRE1 / D2PPRE2 / D3PPRE. The
 * HRTIM kernel clock is the timer clock (HRTIMSEL = 0: hclk, D2PPRE2) or the CPU clock (HRTIMSEL =
 * 1: CPRE only). D1PPRE (APB3) reaches none of them. */
static uint32_t RCC_DividerHitsTimers(const RCC_Image *o, const RCC_Image *n)
{
    uint32_t cpre = (((o->d1cfgr ^ n->d1cfgr) & RCC_D1CFGR_D1CPRE) != 0U) ? 1U : 0U;
    uint32_t hpre = (((o->d1cfgr ^ n->d1cfgr) & RCC_D1CFGR_HPRE) != 0U) ? 1U : 0U;
    uint32_t p1 = (((o->d2cfgr ^ n->d2cfgr) & RCC_D2CFGR_D2PPRE1) != 0U) ? 1U : 0U;
    uint32_t p2 = (((o->d2cfgr ^ n->d2cfgr) & RCC_D2CFGR_D2PPRE2) != 0U) ? 1U : 0U;
    uint32_t p4 = (((o->d3cfgr ^ n->d3cfgr) & RCC_D3CFGR_D3PPRE) != 0U) ? 1U : 0U;
    uint32_t groups = 0U;

    if ((cpre | hpre) != 0U)
    {
        groups = RCC_TG_ALL;
    }
    groups |= (p1 != 0U) ? RCC_TG_APB1 : 0U;
    groups |= (p2 != 0U) ? RCC_TG_APB2 : 0U;
    groups |= (p4 != 0U) ? RCC_TG_APB4 : 0U;
    if ((groups != 0U) && (RCC_TimersRunning(groups) != 0U))
    {
        return 1U;
    }
    if ((Fdcan_Running() != 0U) && ((cpre | hpre | p1) != 0U))
    {
        return 1U; /* the FDCAN bus clock (PCLK1) of a running FDCAN would change */
    }
    if ((Adc_Running() != 0U) && (hpre != 0U))
    {
        return 1U; /* HPRE sets rcc_hclk1 / rcc_hclk4 and the adc_sclk step of a running ADC */
    }
    if (Hrtim_Running() != 0U)
    {
        if (cpre != 0U)
        {
            return 1U;
        }
        if (((RCC->CFGR & RCC_CFGR_HRTIMSEL) == 0U) && ((hpre | p2) != 0U))
        {
            return 1U;
        }
    }
    return 0U;
}

static uint32_t RCC_RngRunning(void); /* defined with the RNG kernel clock code below */
static uint32_t RCC_AdcPerUses(uint32_t persrc); /* defined with the ADC kernel clock code below */
/* Q-020 1e / 1g: defined after the SPI kernel clock code */
static uint32_t RCC_PerCkUsers(void);
static uint32_t RCC_OscKerUses(uint32_t persrc, uint32_t spisrc);
static uint32_t RCC_Pll1qUsers(void); /* Q-020 1f: defined after the SPI kernel clock code */
static uint32_t RCC_Hsi48Users(void); /* Q-020 1h: defined after the USB kernel clock code */

SPL_Status RCC_StopOsc(RCC_Osc osc)
{
    uint32_t cfgr = RCC->CFGR;
    uint32_t sws = RCC_Sws(cfgr);
    uint32_t sw = cfgr & RCC_CFGR_SW;
    uint32_t pllsrc = RCC->PLLCKSELR & RCC_PLLCKSELR_PLLSRC;
    uint32_t anypll = RCC->CR & (RCC_CR_PLL1ON | RCC_CR_PLL2ON | RCC_CR_PLL3ON);
    uint32_t bdcr = RCC->BDCR;
    uint32_t rtcsel = (bdcr & RCC_BDCR_RTCSEL) >> RCC_BDCR_RTCSEL_Pos;
    uint32_t rtcen = bdcr & RCC_BDCR_RTCEN;
    uint32_t code;
    uint32_t onbit;

    switch (osc)
    {
    case RCC_OSC_HSI:
        code = RCC_SW_HSI;
        onbit = RCC_CR_HSION;
        SPL_REQUIRE(RCC_UsartKerUses(UKER_SRC_HSI) == 0U,
                    SPL_ERR_STATE); /* RCCK-4: HSI is a USART kernel clock */
        if (RCC_AdcPerUses((uint32_t)RCC_PERSRC_HSI) != 0U)
        {
            return SPL_ERR_STATE; /* HSI is per_ck of a running ADC */
        }
        if (RCC_OscKerUses((uint32_t)RCC_PERSRC_HSI, (uint32_t)RCC_SPIKSRC_HSI) != 0U)
        {
            return SPL_ERR_STATE; /* Q-020 1e: HSI clocks a running QUADSPI / FMC / SPI */
        }
        break;
    case RCC_OSC_CSI:
        code = RCC_SW_CSI;
        onbit = RCC_CR_CSION;
        SPL_REQUIRE(RCC_UsartKerUses(UKER_SRC_CSI) == 0U,
                    SPL_ERR_STATE); /* RCCK-4: CSI is a USART kernel clock */
        if (RCC_AdcPerUses((uint32_t)RCC_PERSRC_CSI) != 0U)
        {
            return SPL_ERR_STATE; /* CSI is per_ck of a running ADC */
        }
        if (RCC_OscKerUses((uint32_t)RCC_PERSRC_CSI, (uint32_t)RCC_SPIKSRC_CSI) != 0U)
        {
            return SPL_ERR_STATE; /* Q-020 1e: CSI clocks a running QUADSPI / FMC / SPI */
        }
        /* CCL-2 CLK-09: the I/O compensation cell runs from CSI (SYSCFG_CCCSR.EN, RM0433 11.3.11);
         * the SYSCFG registers are read only with the SYSCFG bus clock on. */
        SPL_REQUIRE(!(((RCC->APB4ENR & RCC_APB4ENR_SYSCFGEN) != 0U) &&
                      ((SYSCFG->CCCSR & SYSCFG_CCCSR_EN) != 0U)),
                    SPL_ERR_STATE);
        break;
    case RCC_OSC_HSE:
        code = RCC_SW_HSE;
        onbit = RCC_CR_HSEON;
        SPL_REQUIRE(!((rtcen != 0U) && (rtcsel == 3U)),
                    SPL_ERR_STATE); /* HSE/RTCPRE clocks the RTC */
        if ((Fdcan_Running() != 0U) &&
            (((RCC->D2CCIP1R & RCC_D2CCIP1R_FDCANSEL_Msk) >> RCC_D2CCIP1R_FDCANSEL_Pos) ==
             (uint32_t)RCC_FDCANSRC_HSE))
        {
            return SPL_ERR_STATE; /* HSE is the kernel clock of a running FDCAN */
        }
        if (RCC_AdcPerUses((uint32_t)RCC_PERSRC_HSE) != 0U)
        {
            return SPL_ERR_STATE; /* HSE is per_ck of a running ADC */
        }
        if (RCC_OscKerUses((uint32_t)RCC_PERSRC_HSE, (uint32_t)RCC_SPIKSRC_HSE) != 0U)
        {
            return SPL_ERR_STATE; /* Q-020 1e: HSE clocks a running QUADSPI / FMC / SPI */
        }
        break;
    case RCC_OSC_HSI48:
        /* CCL-2 CLK-09 / OPEN-I-3: HSI48 is the RNG kernel clock (the only selectable one) while
         * the RNG runs; stopping it would raise CECS / ERR_HW. */
        SPL_REQUIRE(!((RCC_RngRunning() != 0U) &&
                      (((RCC->D2CCIP2R & RCC_D2CCIP2R_RNGSEL_Msk) >> RCC_D2CCIP2R_RNGSEL_Pos) ==
                       (uint32_t)RCC_RNGSRC_HSI48)),
                    SPL_ERR_STATE);
        if (RCC_Hsi48Users() != 0U)
        {
            return SPL_ERR_STATE; /* Q-020 1h: hsi48_ck clocks a running USB OTG core */
        }
        /* Q-020 1h: the CRS counts on hsi48_ck and trims it (RM0433 9.3); CR read with its bus
         * clock on */
        SPL_REQUIRE(
            !(((RCC->APB1HENR & RCC_APB1HENR_CRSEN) != 0U) && ((CRS->CR & CRS_CR_CEN) != 0U)),
            SPL_ERR_STATE);
        return RCC_ClearOn(RCC_CR_HSI48ON);
    case RCC_OSC_LSI:
        SPL_REQUIRE(!((rtcen != 0U) && (rtcsel == 2U)), SPL_ERR_STATE);
        SPL_REQUIRE(RCC_LptimKerUses(LPKER_LSI) == 0U,
                    SPL_ERR_STATE); /* RCC-43: LSI clocks a running LPTIM */
        RCC->CSR = 0U;
        (void)RCC->CSR;
        return SPL_OK;
    case RCC_OSC_LSE:
        SPL_REQUIRE((PWR->CR1 & PWR_CR1_DBP) != 0U, SPL_ERR_STATE);
        SPL_REQUIRE(!((rtcen != 0U) && (rtcsel == 1U)), SPL_ERR_STATE);
        SPL_REQUIRE((bdcr & RCC_BDCR_LSECSSON) == 0U, SPL_ERR_STATE);
        SPL_REQUIRE(RCC_LseConsumers() == 0U,
                    SPL_ERR_STATE); /* RCCK-4 / RCC-43: LSE is a USART or LPTIM kernel clock */
        RCC_WriteBdcrByte0(bdcr & RCC_BDCR_BYTE0_KEEP);
        if ((RCC->BDCR & RCC_BDCR_LSEON) != 0U)
        {
            return SPL_ERR_HW; /* Q-020 1i: LSEON kept (backup domain write-protected, DBP = 0) */
        }
        return SPL_OK;
    default:
        return SPL_ERR_PARAM;
    }
    /* HSI / CSI / HSE (switch codes equal the PLLSRC codes). */
    SPL_REQUIRE(sws != code, SPL_ERR_STATE);
    SPL_REQUIRE(sw != code, SPL_ERR_STATE);
    SPL_REQUIRE(!((pllsrc == code) && (anypll != 0U)), SPL_ERR_STATE);
    return RCC_ClearOn(onbit);
}

SPL_Status RCC_GetOscReady(RCC_Osc osc, uint32_t *ready)
{
    uint32_t v;

    SPL_REQUIRE(ready != NULL, SPL_ERR_PARAM);
    switch (osc)
    {
    case RCC_OSC_HSI:
        v = RCC->CR & RCC_CR_HSIRDY;
        break;
    case RCC_OSC_CSI:
        v = RCC->CR & RCC_CR_CSIRDY;
        break;
    case RCC_OSC_HSI48:
        v = RCC->CR & RCC_CR_HSI48RDY;
        break;
    case RCC_OSC_HSE:
        v = RCC->CR & RCC_CR_HSERDY;
        break;
    case RCC_OSC_LSI:
        v = RCC->CSR & RCC_CSR_LSIRDY;
        break;
    case RCC_OSC_LSE:
        v = RCC->BDCR & RCC_BDCR_LSERDY;
        break;
    default:
        return SPL_ERR_PARAM;
    }
    *ready = (v != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status RCC_SetHseBypass(uint32_t bypass)
{
    SPL_REQUIRE(bypass <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((RCC->CR & (RCC_CR_HSEON | RCC_CR_HSERDY)) == 0U,
                SPL_ERR_STATE); /* HSEBYP only with HSE disabled (RM0433 8.7.2) */
    return RCC_WriteCr(RCC_CR_HSEBYP, (bypass != 0U) ? RCC_CR_HSEBYP : 0U);
}

SPL_Status RCC_SetLseConfig(uint32_t bypass, RCC_LseDrive drive)
{
    uint32_t bdcr;

    SPL_REQUIRE(bypass <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((uint32_t)drive <= (uint32_t)RCC_LSEDRV_HIGH, SPL_ERR_PARAM);
    SPL_REQUIRE((PWR->CR1 & PWR_CR1_DBP) != 0U, SPL_ERR_STATE);
    bdcr = RCC->BDCR;
    SPL_REQUIRE((bdcr & (RCC_BDCR_LSEON | RCC_BDCR_LSERDY)) == 0U, SPL_ERR_STATE);
    RCC_WriteBdcrByte0((bdcr & RCC_BDCR_LSECSSON) | ((bypass != 0U) ? RCC_BDCR_LSEBYP : 0U) |
                       ((uint32_t)drive << RCC_BDCR_LSEDRV_Pos));
    return SPL_OK;
}

SPL_Status RCC_SetHsiDiv(uint32_t div, uint32_t hse_hz)
{
    uint32_t code;
    RCC_Image r;
    RCC_ClocksTypeDef o;
    RCC_ClocksTypeDef n;
    SPL_Status st;

    switch (div)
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
    default:
        return SPL_ERR_PARAM;
    }
    RCC_ReadImage(&r);
    st = RCC_CheckHseHz(hse_hz, r.cr);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(!(((r.pllckselr & RCC_PLLCKSELR_PLLSRC) == (uint32_t)RCC_PLLSRC_HSI) &&
                  ((r.cr & (RCC_CR_PLL1ON | RCC_CR_PLL2ON | RCC_CR_PLL3ON)) != 0U)),
                SPL_ERR_STATE); /* hardware would ignore the new value */
    /* RCCK-5: hsi_ker_ck (and PCLK when SYSCLK = HSI) of a running USART group must not change. */
    SPL_REQUIRE(!((code != ((r.cr & RCC_CR_HSIDIV) >> RCC_CR_HSIDIV_Pos)) &&
                  ((UsartKer_RunningOn(UKER_SRC_HSI) != 0U) ||
                   ((RCC_Sws(r.cfgr) == RCC_SW_HSI) && (UsartKer_RunningOn(UKER_SRC_PCLK) != 0U)))),
                SPL_ERR_STATE); /* RCCK-5: running USART kernel clock would change */
    if (RCC_Sws(r.cfgr) == RCC_SW_HSI)
    {
        st = RCC_Calc(&r, RCC_SW_HSI, hse_hz, 1U, 1U, &o);
        if (st != SPL_OK)
        {
            return st;
        }
        r.cr = (r.cr & ~RCC_CR_HSIDIV) | (code << RCC_CR_HSIDIV_Pos) | RCC_CR_HSIDIVF;
        st = RCC_Calc(&r, RCC_SW_HSI, hse_hz, 0U, 1U, &n);
        if (st != SPL_OK)
        {
            return st;
        }
        st = RCC_CheckRaise(&o, &n, 0U, 1U);
        if (st != SPL_OK)
        {
            return st;
        }
    }
    return RCC_WriteCr(RCC_CR_HSIDIV, code << RCC_CR_HSIDIV_Pos);
}

SPL_Status RCC_GetHsiDivReady(uint32_t *ready)
{
    SPL_REQUIRE(ready != NULL, SPL_ERR_PARAM);
    *ready = ((RCC->CR & RCC_CR_HSIDIVF) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status RCC_SetHsiTrim(uint32_t trim)
{
    SPL_Status st;

    SPL_REQUIRE(trim <= 127U, SPL_ERR_PARAM);
    st = DBGMCU_CheckRevision(); /* HW-002: rev V layout */
    if (st != SPL_OK)
    {
        return st;
    }
    RCC->HSICFGR = trim << RCC_HSICFGR_HSITRIM_Pos;
    (void)RCC->HSICFGR;
    return SPL_OK;
}

SPL_Status RCC_GetHsiCalibration(uint32_t *cal, uint32_t *trim)
{
    uint32_t v;
    SPL_Status st;

    SPL_REQUIRE(cal != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(trim != NULL, SPL_ERR_PARAM);
    st = DBGMCU_CheckRevision();
    if (st != SPL_OK)
    {
        return st;
    }
    v = RCC->HSICFGR;
    *cal = (v & RCC_HSICFGR_HSICAL_Msk) >> RCC_HSICFGR_HSICAL_Pos;
    *trim = (v & RCC_HSICFGR_HSITRIM_Msk) >> RCC_HSICFGR_HSITRIM_Pos;
    return SPL_OK;
}

SPL_Status RCC_SetCsiTrim(uint32_t trim)
{
    SPL_Status st;

    SPL_REQUIRE(trim <= 63U, SPL_ERR_PARAM);
    st = DBGMCU_CheckRevision();
    if (st != SPL_OK)
    {
        return st;
    }
    RCC->CSICFGR = trim << RCC_CSICFGR_CSITRIM_Pos;
    (void)RCC->CSICFGR;
    return SPL_OK;
}

SPL_Status RCC_GetCsiCalibration(uint32_t *cal, uint32_t *trim)
{
    uint32_t v;
    SPL_Status st;

    SPL_REQUIRE(cal != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(trim != NULL, SPL_ERR_PARAM);
    st = DBGMCU_CheckRevision();
    if (st != SPL_OK)
    {
        return st;
    }
    v = RCC->CSICFGR;
    *cal = (v & RCC_CSICFGR_CSICAL_Msk) >> RCC_CSICFGR_CSICAL_Pos; /* CMSIS 8-bit mask (RCC-A6) */
    *trim = (v & RCC_CSICFGR_CSITRIM_Msk) >> RCC_CSICFGR_CSITRIM_Pos;
    return SPL_OK;
}

SPL_Status RCC_ConfigPll1(const RCC_Pll1Config *cfg, uint32_t hse_hz)
{
    uint32_t cr = RCC->CR;
    uint32_t vcosel = 0U;
    uint32_t rge = 0U;
    uint64_t vco_num = 0U;
    SPL_Status st;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((uint32_t)cfg->src <= (uint32_t)RCC_PLLSRC_HSE, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->m >= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->m <= 63U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->n >= 4U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->n <= 512U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->p >= 2U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->p <= 128U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->p & 1U) == 0U,
                SPL_ERR_PARAM); /* PLL1 DIVP: even dividers only (RM0433 8.7.13) */
    st = RCC_CheckHseHz(hse_hz, cr);
    if (st != SPL_OK)
    {
        return st;
    }
    st = RCC_PllCheck((uint32_t)cfg->src, cfg->m, cfg->n, cfg->p, cr, hse_hz, &vcosel, &rge,
                      &vco_num);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE((cr & (RCC_CR_PLL1ON | RCC_CR_PLL1RDY | RCC_CR_PLL2ON | RCC_CR_PLL2RDY |
                       RCC_CR_PLL3ON | RCC_CR_PLL3RDY)) == 0U,
                SPL_ERR_STATE); /* RM0433 8.7.11-8.7.13: PLL fields writable only when disabled */
    SPL_REQUIRE((RCC->PLLCFGR & RCC_PLLCFGR_PLL1FRACEN) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((RCC->PLL1FRACR & RCC_PLL1FRACR_FRACN1) == 0U,
                SPL_ERR_STATE); /* SH_REG may be non-zero: integer mode not guaranteed */
    st = RCC_PllVosCheck(vco_num, cfg->m, cfg->p, vcosel);
    if (st != SPL_OK)
    {
        return st;
    }
    /* RM0433 Figure 48 order: source + DIVM1, PLLCFGR, dividers. Unused Q: 0 (/1); unused R: 1
     * (/2, DIVR1 = 0 not allowed, RCC-A4). */
    st = RCC_WriteCheck(&RCC->PLLCKSELR,
                        (RCC->PLLCKSELR & (RCC_PLLCKSELR_DIVM2 | RCC_PLLCKSELR_DIVM3)) |
                            (cfg->m << RCC_PLLCKSELR_DIVM1_Pos) | (uint32_t)cfg->src);
    if (st != SPL_OK)
    {
        return st;
    }
    st = RCC_WriteCheck(&RCC->PLLCFGR, (RCC->PLLCFGR & RCC_PLL23_MASK) | RCC_PLLCFGR_DIVP1EN |
                                           (vcosel << RCC_PLLCFGR_PLL1VCOSEL_Pos) |
                                           (rge << RCC_PLLCFGR_PLL1RGE_Pos));
    if (st != SPL_OK)
    {
        return st;
    }
    return RCC_WriteCheck(&RCC->PLL1DIVR, ((cfg->n - 1U) << RCC_PLL1DIVR_N1_Pos) |
                                              ((cfg->p - 1U) << RCC_PLL1DIVR_P1_Pos) |
                                              ((uint32_t)0U << RCC_PLL1DIVR_Q1_Pos) |
                                              ((uint32_t)1U << RCC_PLL1DIVR_R1_Pos));
}

SPL_Status RCC_EnablePll1(uint32_t hse_hz)
{
    uint32_t cr = RCC->CR;
    uint32_t sel = RCC->PLLCKSELR;
    uint32_t cfgr = RCC->PLLCFGR;
    uint32_t div = RCC->PLL1DIVR;
    uint32_t src = sel & RCC_PLLCKSELR_PLLSRC;
    uint32_t m = (sel & RCC_PLLCKSELR_DIVM1) >> RCC_PLLCKSELR_DIVM1_Pos;
    uint32_t n = ((div & RCC_PLL1DIVR_N1) >> RCC_PLL1DIVR_N1_Pos) + 1U;
    uint32_t p = ((div & RCC_PLL1DIVR_P1) >> RCC_PLL1DIVR_P1_Pos) + 1U;
    uint32_t vcosel = 0U;
    uint32_t rge = 0U;
    uint32_t rdy;
    uint64_t vco_num = 0U;
    SPL_Status st;

    if ((cr & RCC_CR_PLL1ON) != 0U)
    {
        return SPL_OK;
    }
    if (Hrtim_Running() != 0U)
    {
        return SPL_ERR_STATE; /* U-3: a running HRTIM keeps its clock tree */
    }
    st = RCC_CheckHseHz(hse_hz, cr);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(src != RCC_PLLSRC_NONE, SPL_ERR_STATE);
    SPL_REQUIRE(m != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(n >= 4U, SPL_ERR_STATE);
    SPL_REQUIRE(p >= 2U, SPL_ERR_STATE);
    SPL_REQUIRE((p & 1U) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((cfgr & (RCC_PLLCFGR_DIVQ1EN | RCC_PLLCFGR_DIVR1EN)) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((cfgr & RCC_PLLCFGR_PLL1FRACEN) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((RCC->PLL1FRACR & RCC_PLL1FRACR_FRACN1) == 0U, SPL_ERR_STATE);
    st = RCC_PllCheck(src, m, n, p, cr, hse_hz, &vcosel, &rge, &vco_num);
    SPL_REQUIRE(st != SPL_ERR_PARAM,
                SPL_ERR_STATE); /* registers no longer describe a valid configuration */
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(((cfgr & RCC_PLLCFGR_PLL1VCOSEL) >> RCC_PLLCFGR_PLL1VCOSEL_Pos) == vcosel,
                SPL_ERR_STATE);
    SPL_REQUIRE(((cfgr & RCC_PLLCFGR_PLL1RGE) >> RCC_PLLCFGR_PLL1RGE_Pos) == rge, SPL_ERR_STATE);
    rdy = (src == (uint32_t)RCC_PLLSRC_HSI)   ? RCC_CR_HSIRDY
          : (src == (uint32_t)RCC_PLLSRC_CSI) ? RCC_CR_CSIRDY
                                              : RCC_CR_HSERDY;
    SPL_REQUIRE((cr & rdy) != 0U, SPL_ERR_STATE);
    st = RCC_PllVosCheck(vco_num, m, p, vcosel);
    if (st != SPL_OK)
    {
        return st;
    }
    return RCC_WriteCr(0U, RCC_CR_PLL1ON);
}

SPL_Status RCC_DisablePll1(void)
{
    uint32_t cfgr = RCC->CFGR;

    SPL_REQUIRE(RCC_Sws(cfgr) != RCC_SW_PLL1, SPL_ERR_STATE);
    SPL_REQUIRE((cfgr & RCC_CFGR_SW) != RCC_SW_PLL1, SPL_ERR_STATE);
    if (((RCC->CR & RCC_CR_PLL1ON) != 0U) && (Hrtim_Running() != 0U))
    {
        return SPL_ERR_STATE; /* U-3 */
    }
    if ((Fdcan_Running() != 0U) &&
        (((RCC->D2CCIP1R & RCC_D2CCIP1R_FDCANSEL_Msk) >> RCC_D2CCIP1R_FDCANSEL_Pos) ==
         (uint32_t)RCC_FDCANSRC_PLL1Q))
    {
        return SPL_ERR_STATE; /* PLL1_Q is the kernel clock of a running FDCAN */
    }
    if (((RCC->CR & RCC_CR_PLL1ON) != 0U) && (RCC_Pll1qUsers() != 0U))
    {
        return SPL_ERR_STATE; /* Q-020 1f: PLL1_Q clocks a running SDMMC / QUADSPI / FMC / USB /
                                 SPI123 */
    }
    return RCC_ClearOn(RCC_CR_PLL1ON);
}

SPL_Status RCC_GetPll1Ready(uint32_t *ready)
{
    SPL_REQUIRE(ready != NULL, SPL_ERR_PARAM);
    *ready = ((RCC->CR & RCC_CR_PLL1RDY) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status RCC_SetSysclkSource(RCC_SysclkSrc src, uint32_t hse_hz)
{
    RCC_Image r;
    RCC_ClocksTypeDef o;
    RCC_ClocksTypeDef n;
    uint32_t ready;
    uint32_t vcol;
    SPL_Status st;

    SPL_REQUIRE((uint32_t)src <= (uint32_t)RCC_SYSCLK_PLL1P, SPL_ERR_PARAM);
    RCC_ReadImage(&r);
    st = RCC_CheckHseHz(hse_hz, r.cr);
    if (st != SPL_OK)
    {
        return st;
    }
    if ((r.cfgr & RCC_CFGR_SW) == (uint32_t)src)
    {
        return SPL_OK;
    }
    switch (src)
    {
    case RCC_SYSCLK_HSI:
        ready = r.cr & RCC_CR_HSIRDY;
        break;
    case RCC_SYSCLK_CSI:
        ready = r.cr & RCC_CR_CSIRDY;
        break;
    case RCC_SYSCLK_HSE:
        ready = r.cr & RCC_CR_HSERDY;
        break;
    default:
        ready = ((r.cr & RCC_CR_PLL1RDY) != 0U) ? (r.pllcfgr & RCC_PLLCFGR_DIVP1EN) : 0U;
        break;
    }
    SPL_REQUIRE(ready != 0U,
                SPL_ERR_STATE); /* switching to a source that is not ready is never queued */
    SPL_REQUIRE(UsartKer_RunningOn(UKER_SRC_PCLK) == 0U,
                SPL_ERR_STATE); /* RCCK-5: PCLK kernel clock of a running USART would change */
    /* the same source has returned above: this is a real switch */
    if ((RCC_TimersRunning(RCC_TG_ALL) != 0U) || (Hrtim_Running() != 0U) || (Fdcan_Running() != 0U) ||
        (Adc_Running() != 0U))
    {
        return SPL_ERR_STATE; /* U-16 / U-3: the clock of a running timer, HRTIM, FDCAN or ADC would change */
    }
    st = RCC_Calc(&r, RCC_Sws(r.cfgr), hse_hz, 1U, 1U, &o);
    if (st != SPL_OK)
    {
        return st;
    }
    st = RCC_Calc(&r, (uint32_t)src, hse_hz, 1U, 1U, &n);
    if (st != SPL_OK)
    {
        return st;
    }
    vcol = ((src == RCC_SYSCLK_PLL1P) && ((r.pllcfgr & RCC_PLLCFGR_PLL1VCOSEL) != 0U)) ? 1U : 0U;
    st = RCC_CheckRaise(&o, &n, vcol, 1U);
    if (st != SPL_OK)
    {
        return st;
    }
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | (uint32_t)src;
    (void)RCC->CFGR;
    return SPL_OK;
}

SPL_Status RCC_GetSysclkSource(RCC_SysclkSrc *src)
{
    uint32_t sws;

    SPL_REQUIRE(src != NULL, SPL_ERR_PARAM);
    sws = RCC_Sws(RCC->CFGR);
    if (sws > RCC_SW_PLL1)
    {
        return SPL_ERR_HW;
    }
    *src = (RCC_SysclkSrc)sws;
    return SPL_OK;
}

/* RCCK-5 for RCC-18/19/20 (structural, no frequency needed, so it precedes the BUSY paths):
 * hclk = sys / (D1CPRE x HPRE) feeds every PCLK; pclk1 = hclk / D2PPRE1 (USART234578), pclk2 =
 * hclk / D2PPRE2 (USART16), pclk4 = hclk / D3PPRE (LPUART1) (RM0433 8.7.8-8.7.10, Figure 53).
 * Returns 1 when a running group with selector PCLK would get another divider. */
static uint32_t RCC_DividerHitsUsart(const RCC_Image *o, const RCC_Image *n)
{
    uint32_t ho = RCC_DivAhb((o->d1cfgr & RCC_D1CFGR_D1CPRE) >> RCC_D1CFGR_D1CPRE_Pos) *
                  RCC_DivAhb((o->d1cfgr & RCC_D1CFGR_HPRE) >> RCC_D1CFGR_HPRE_Pos);
    uint32_t hn = RCC_DivAhb((n->d1cfgr & RCC_D1CFGR_D1CPRE) >> RCC_D1CFGR_D1CPRE_Pos) *
                  RCC_DivAhb((n->d1cfgr & RCC_D1CFGR_HPRE) >> RCC_D1CFGR_HPRE_Pos);
    uint32_t chg[UKER_NGROUP];
    uint32_t g;

    chg[0] = (RCC_DivApb((o->d2cfgr & RCC_D2CFGR_D2PPRE2) >> RCC_D2CFGR_D2PPRE2_Pos) !=
              RCC_DivApb((n->d2cfgr & RCC_D2CFGR_D2PPRE2) >> RCC_D2CFGR_D2PPRE2_Pos))
                 ? 1U
                 : 0U;
    chg[1] = (RCC_DivApb((o->d2cfgr & RCC_D2CFGR_D2PPRE1) >> RCC_D2CFGR_D2PPRE1_Pos) !=
              RCC_DivApb((n->d2cfgr & RCC_D2CFGR_D2PPRE1) >> RCC_D2CFGR_D2PPRE1_Pos))
                 ? 1U
                 : 0U;
    chg[2] = (RCC_DivApb((o->d3cfgr & RCC_D3CFGR_D3PPRE) >> RCC_D3CFGR_D3PPRE_Pos) !=
              RCC_DivApb((n->d3cfgr & RCC_D3CFGR_D3PPRE) >> RCC_D3CFGR_D3PPRE_Pos))
                 ? 1U
                 : 0U;
    for (g = 0U; g < UKER_NGROUP; g++)
    {
        if (((ho != hn) || (chg[g] != 0U)) && (UsartKer_Sel(g) == UKER_SRC_PCLK) &&
            (UsartKer_GroupRunning(g) != 0U))
        {
            return 1U;
        }
    }
    return 0U;
}

/* Common path of the divider APIs: evaluate, check, write once, compare the read-back. */
static SPL_Status RCC_SetDividerReg(volatile uint32_t *reg, uint32_t value, uint32_t hse_hz)
{
    RCC_Image r;
    RCC_Image nr;
    RCC_ClocksTypeDef o;
    RCC_ClocksTypeDef n;
    uint32_t sws;
    SPL_Status st;

    RCC_ReadImage(&r);
    st = RCC_CheckHseHz(hse_hz, r.cr);
    if (st != SPL_OK)
    {
        return st;
    }
    sws = RCC_Sws(r.cfgr);
    nr = r;
    if (reg == &RCC->D1CFGR)
    {
        nr.d1cfgr = value;
    }
    else if (reg == &RCC->D2CFGR)
    {
        nr.d2cfgr = value;
    }
    else
    {
        nr.d3cfgr = value;
    }
    SPL_REQUIRE(RCC_DividerHitsUsart(&r, &nr) == 0U,
                SPL_ERR_STATE); /* RCCK-5: running USART PCLK kernel clock would change */
    if (RCC_DividerHitsTimers(&r, &nr) != 0U)
    {
        return SPL_ERR_STATE; /* U-16 / U-3: the clock of a running timer or HRTIM would change */
    }
    st = RCC_Calc(&r, sws, hse_hz, 1U, 1U, &o);
    if (st != SPL_OK)
    {
        return st;
    }
    st = RCC_Calc(&nr, sws, hse_hz, 1U, 1U, &n);
    if (st != SPL_OK)
    {
        return st;
    }
    st = RCC_CheckRaise(&o, &n, 0U, 0U);
    if (st != SPL_OK)
    {
        return st;
    }
    return RCC_WriteCheck(reg, value); /* mismatch -> SPL_ERR_HW (RCC-A13) */
}

SPL_Status RCC_SetD1Prescalers(uint32_t cpre_div, uint32_t hpre_div, uint32_t ppre3_div,
                               uint32_t hse_hz)
{
    uint32_t cpre;
    uint32_t hpre;
    uint32_t ppre;

    if ((RCC_EncAhb(cpre_div, &cpre) == 0U) || (RCC_EncAhb(hpre_div, &hpre) == 0U) ||
        (RCC_EncApb(ppre3_div, &ppre) == 0U))
    {
        return SPL_ERR_PARAM;
    }
    return RCC_SetDividerReg(&RCC->D1CFGR,
                             (cpre << RCC_D1CFGR_D1CPRE_Pos) | (ppre << RCC_D1CFGR_D1PPRE_Pos) |
                                 (hpre << RCC_D1CFGR_HPRE_Pos),
                             hse_hz);
}

SPL_Status RCC_SetD2Prescalers(uint32_t ppre1_div, uint32_t ppre2_div, uint32_t hse_hz)
{
    uint32_t p1;
    uint32_t p2;

    if ((RCC_EncApb(ppre1_div, &p1) == 0U) || (RCC_EncApb(ppre2_div, &p2) == 0U))
    {
        return SPL_ERR_PARAM;
    }
    return RCC_SetDividerReg(
        &RCC->D2CFGR, (p2 << RCC_D2CFGR_D2PPRE2_Pos) | (p1 << RCC_D2CFGR_D2PPRE1_Pos), hse_hz);
}

SPL_Status RCC_SetD3Prescaler(uint32_t ppre4_div, uint32_t hse_hz)
{
    uint32_t p4;

    if (RCC_EncApb(ppre4_div, &p4) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    return RCC_SetDividerReg(&RCC->D3CFGR, p4 << RCC_D3CFGR_D3PPRE_Pos, hse_hz);
}

SPL_Status RCC_GetClocks(uint32_t hse_hz, RCC_ClocksTypeDef *c)
{
    RCC_Image r;
    SPL_Status st;

    SPL_REQUIRE(c != NULL, SPL_ERR_PARAM);
    RCC_ReadImage(&r);
    st = RCC_CheckHseHz(hse_hz, r.cr);
    if (st != SPL_OK)
    {
        return st;
    }
    return RCC_Calc(&r, RCC_Sws(r.cfgr), hse_hz, 1U, 0U, c);
}

/* Private/stm32h7_rcc_up.h: RCC_GetClocks with every clock rounded up, for the FLASH and PWR limit checks. */
SPL_Status Rcc_GetClocksUp(uint32_t hse_hz, RCC_ClocksTypeDef *c)
{
    RCC_Image r;
    SPL_Status st;

    RCC_ReadImage(&r);
    st = RCC_CheckHseHz(hse_hz, r.cr);
    if (st != SPL_OK)
    {
        return st;
    }
    return RCC_Calc(&r, RCC_Sws(r.cfgr), hse_hz, 1U, 1U, c);
}

static volatile uint32_t *RCC_Enr(uint32_t bus)
{
    volatile uint32_t *const regs[RCC_NBUS] = {&RCC->AHB1ENR, &RCC->AHB2ENR,  &RCC->AHB3ENR,
                                               &RCC->AHB4ENR, &RCC->APB1LENR, &RCC->APB1HENR,
                                               &RCC->APB2ENR, &RCC->APB3ENR,  &RCC->APB4ENR};
    return regs[bus];
}

static volatile uint32_t *RCC_Rstr(uint32_t bus)
{
    volatile uint32_t *const regs[RCC_NBUS] = {&RCC->AHB1RSTR, &RCC->AHB2RSTR,  &RCC->AHB3RSTR,
                                               &RCC->AHB4RSTR, &RCC->APB1LRSTR, &RCC->APB1HRSTR,
                                               &RCC->APB2RSTR, &RCC->APB3RSTR,  &RCC->APB4RSTR};
    return regs[bus];
}

static SPL_Status RCC_CheckId(RCC_PeriphId id, uint32_t *bus, uint32_t *mask)
{
    uint32_t b = id >> 8U;
    uint32_t bit = id & 0xFFU;

    SPL_REQUIRE(b < RCC_NBUS, SPL_ERR_PARAM);
    SPL_REQUIRE(bit <= 31U, SPL_ERR_PARAM);
    SPL_REQUIRE((rcc_en_valid[b] & ((uint32_t)1U << bit)) != 0U, SPL_ERR_PARAM);
    *bus = b;
    *mask = (uint32_t)1U << bit;
    return SPL_OK;
}

SPL_Status RCC_EnablePeriphClock(RCC_PeriphId id)
{
    uint32_t bus = 0U;
    uint32_t mask = 0U;
    volatile uint32_t *reg;
    SPL_Status st = RCC_CheckId(id, &bus, &mask);

    if (st != SPL_OK)
    {
        return st;
    }
    /* K (every level): WWDG1EN is rs (cleared only by a system reset), so enabling the clock is
     * irreversible; RM0433 8.7.44 / 8.5.8 and ES0392 2.2.1 want WW1RSC = 1 first
     * (Docs/v0.4B_CRC_WDG_CONTRACT.md RCC-22, decision D-5 provisional). */
    if ((id == RCC_PERIPH_WWDG1) && ((RCC->GCR & RCC_GCR_WW1RSC) == 0U))
    {
        return SPL_ERR_STATE;
    }
    reg = RCC_Enr(bus);
    *reg |= mask; /* plain r/w register: RMW allowed */
    (void)*reg;   /* clock-enable read-back before first access (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status RCC_DisablePeriphClock(RCC_PeriphId id)
{
    uint32_t bus = 0U;
    uint32_t mask = 0U;
    volatile uint32_t *reg;
    SPL_Status st = RCC_CheckId(id, &bus, &mask);

    if (st != SPL_OK)
    {
        return st;
    }
    /* V: WWDG1EN is rs (RM0433 8.7.44): a clear would not take effect, so it is rejected instead of
     * returning a silent OK (RCC-23, decision D-5 provisional). */
    SPL_REQUIRE(id != RCC_PERIPH_WWDG1, SPL_ERR_STATE);
    if ((id == RCC_PERIPH_HRTIM) && (Hrtim_Running() != 0U))
    {
        return SPL_ERR_STATE; /* U-3: the outputs would freeze at the last RUN level */
    }
    if ((id == RCC_PERIPH_FDCAN) && (Fdcan_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the bus clock of a running FDCAN would stop */
    }
    if (((id == RCC_PERIPH_ADC12) && (Adc12_Running() != 0U)) || ((id == RCC_PERIPH_ADC3) && (Adc3_Running() != 0U)))
    {
        return SPL_ERR_STATE; /* the bus clock of a running ADC would stop */
    }
    if ((id == RCC_PERIPH_DAC12) && (Dac_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the bus clock of a running DAC would stop (RCC-53) */
    }
    if ((id == RCC_PERIPH_COMP12) && (Comp_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the bus clock of a running or locked COMP would stop (RCC-56) */
    }
    if ((id == RCC_PERIPH_VREF) && (Vrefbuf_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the bus clock of a running VREFBUF would stop (RCC-54) */
    }
    if (((id == RCC_PERIPH_ETH1MAC) || (id == RCC_PERIPH_ETH1TX) || (id == RCC_PERIPH_ETH1RX)) && (Eth_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the clocks of a running ETH would stop (RCC-57) */
    }
    if ((id == RCC_PERIPH_OPAMP) && (Opamp_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the bus clock of a running OPAMP would stop (RCC-55) */
    }
    if ((id == RCC_PERIPH_QSPI) && (Quadspi_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the clock of a running QUADSPI (and its DLYB) would stop (RCC-58) */
    }
    if ((id == RCC_PERIPH_FMC) && (Fmc_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the clocks of a running FMC would stop (SDRAM refresh, memory windows; RCC-64) */
    }
    if (((id == RCC_PERIPH_SDMMC1) && (Sdmmc1_Running() != 0U)) || ((id == RCC_PERIPH_SDMMC2) && (Sdmmc2_Running() != 0U)))
    {
        return SPL_ERR_STATE; /* the clock of a running SDMMC would freeze its CPSM / DPSM / IDMA (RCC-67; the reset is allowed) */
    }
    reg = RCC_Enr(bus);
    *reg &= ~mask;
    (void)*reg;
    return SPL_OK;
}

SPL_Status RCC_GetPeriphClock(RCC_PeriphId id, uint32_t *enabled)
{
    uint32_t bus = 0U;
    uint32_t mask = 0U;
    SPL_Status st = RCC_CheckId(id, &bus, &mask);

    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(enabled != NULL, SPL_ERR_PARAM);
    *enabled = ((*RCC_Enr(bus) & mask) != 0U) ? 1U : 0U;
    return SPL_OK;
}

static SPL_Status RCC_ResetPeriph(RCC_PeriphId id, uint32_t assert_reset)
{
    uint32_t bus = 0U;
    uint32_t mask = 0U;
    volatile uint32_t *reg;
    SPL_Status st = RCC_CheckId(id, &bus, &mask);

    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE((rcc_rst_valid[bus] & mask) != 0U,
                SPL_ERR_UNSUPPORTED); /* no reset bit for this clock */
    SPL_REQUIRE(!((assert_reset != 0U) && (id == RCC_PERIPH_SYSCFG) &&
                  ((SYSCFG->PWRCR & SYSCFG_PWRCR_ODEN) != 0U)),
                SPL_ERR_STATE); /* would clear ODEN (VOS0) at full speed */
    reg = RCC_Rstr(bus);
    if (assert_reset != 0U)
    {
        *reg |= mask;
    }
    else
    {
        *reg &= ~mask;
    }
    (void)*reg;
    return SPL_OK;
}

SPL_Status RCC_AssertPeriphReset(RCC_PeriphId id)
{
    if ((id == RCC_PERIPH_HRTIM) && (Hrtim_Running() != 0U))
    {
        return SPL_ERR_STATE; /* U-3: the HRTIM reset drops the outputs to IDLE */
    }
    if ((id == RCC_PERIPH_FDCAN) && (Fdcan_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the reset of a running FDCAN leaves the bus */
    }
    if (((id == RCC_PERIPH_ADC12) && (Adc12_Running() != 0U)) || ((id == RCC_PERIPH_ADC3) && (Adc3_Running() != 0U)))
    {
        return SPL_ERR_STATE; /* the reset of a running ADC drops its conversion */
    }
    if ((id == RCC_PERIPH_DAC12) && (Dac_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the reset of a running DAC drops the output (RCC-53) */
    }
    if ((id == RCC_PERIPH_COMP12) && (Comp_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the reset of a running or locked COMP drops its configuration (RCC-56) */
    }
    if ((id == RCC_PERIPH_VREF) && (Vrefbuf_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the reset of a running VREFBUF drops VREF+ (RCC-54) */
    }
    if ((id == RCC_PERIPH_ETH1MAC) && (Eth_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the reset of a running ETH drops the DMA state (RCC-57) */
    }
    if ((id == RCC_PERIPH_OPAMP) && (Opamp_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the reset of a running OPAMP drops the output (RCC-55) */
    }
    if ((id == RCC_PERIPH_QSPI) && (Quadspi_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the reset of a running QUADSPI drops the command and the DLYB (RCC-58) */
    }
    if ((id == RCC_PERIPH_FMC) && (Fmc_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the reset of a running FMC drops every bank configuration and the SDRAM refresh (RCC-64) */
    }
    return RCC_ResetPeriph(id, 1U);
}

SPL_Status RCC_ReleasePeriphReset(RCC_PeriphId id)
{
    return RCC_ResetPeriph(id, 0U);
}

SPL_Status RCC_EnableHseCss(void)
{
    return RCC_WriteCr(0U, RCC_CR_CSSHSEON); /* set only */
}

SPL_Status RCC_GetHseCssFlag(uint32_t *flag)
{
    SPL_REQUIRE(flag != NULL, SPL_ERR_PARAM);
    *flag = ((RCC->CIFR & RCC_CIFR_HSECSSF) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status RCC_ClearHseCssFlag(void)
{
    RCC->CICR = RCC_CICR_HSECSSC; /* clear port: only the requested bit */
    (void)RCC->CIFR;
    return SPL_OK;
}

/* ---- v0.3: USART / UART / LPUART kernel clock (Docs/v0.3_RCC_KERNEL_CONTRACT.md) ---- */

/* 1 when source code src is present (RM0433 "Clock switches and gating": both inputs must run).
 * PCLK is always present; PLL2Q / PLL3Q only as "old" source written outside the SPL. */
static uint32_t RCC_UkerPresent(uint32_t src)
{
    uint32_t cr = RCC->CR;
    uint32_t ok = 0U;

    switch (src)
    {
    case UKER_SRC_PCLK:
        ok = 1U;
        break;
    case UKER_SRC_HSI:
        ok = (((cr & RCC_CR_HSION) != 0U) && ((cr & RCC_CR_HSIRDY) != 0U)) ? 1U : 0U;
        break;
    case UKER_SRC_CSI:
        ok = (((cr & RCC_CR_CSION) != 0U) && ((cr & RCC_CR_CSIRDY) != 0U)) ? 1U : 0U;
        break;
    case UKER_SRC_LSE:
        ok =
            ((RCC->BDCR & (RCC_BDCR_LSEON | RCC_BDCR_LSERDY)) == (RCC_BDCR_LSEON | RCC_BDCR_LSERDY))
                ? 1U
                : 0U;
        break;
    case UKER_SRC_PLL2Q:
        ok = (((cr & RCC_CR_PLL2RDY) != 0U) && ((RCC->PLLCFGR & RCC_PLLCFGR_DIVQ2EN) != 0U)) ? 1U
                                                                                             : 0U;
        break;
    default: /* UKER_SRC_PLL3Q */
        ok = (((cr & RCC_CR_PLL3RDY) != 0U) && ((RCC->PLLCFGR & RCC_PLLCFGR_DIVQ3EN) != 0U)) ? 1U
                                                                                             : 0U;
        break;
    }
    return ok;
}

SPL_Status RCC_SetUsartKernelSource(RCC_UsartKernel grp, RCC_UsartKernelSrc src)
{
    uint32_t g = (uint32_t)grp;
    uint32_t s = (uint32_t)src;
    uint32_t cur;
    uint32_t hsi_hz;
    volatile uint32_t *reg;
    uint32_t msk;
    uint32_t pos;
    PWR_VosStatus vs;
    SPL_Status st;

    SPL_REQUIRE(g < UKER_NGROUP, SPL_ERR_PARAM);
    SPL_REQUIRE(s <= UKER_SRC_LSE, SPL_ERR_PARAM);
    SPL_REQUIRE(s != UKER_SRC_PLL2Q, SPL_ERR_UNSUPPORTED);
    SPL_REQUIRE(s != UKER_SRC_PLL3Q,
                SPL_ERR_UNSUPPORTED); /* K-1: PLL2/PLL3 are not configured by the SPL */
    cur = UsartKer_Sel(g);
    if (cur == s)
    {
        return SPL_OK;
    }
    if (cur > UKER_SRC_LSE)
    {
        return SPL_ERR_HW; /* reserved code: kernel clock disabled, switch cannot happen */
    }
    SPL_REQUIRE(UsartKer_GroupRunning(g) == 0U,
                SPL_ERR_STATE); /* STATE 1: a clocked member has UE = 1 (K-3) */
    SPL_REQUIRE(RCC_UkerPresent(s) != 0U, SPL_ERR_STATE); /* STATE 2: new source not ready */
    SPL_REQUIRE(RCC_UkerPresent(cur) != 0U,
                SPL_ERR_STATE); /* STATE 3: old source absent, the mux would not switch */
    if (((s == UKER_SRC_HSI) || (cur == UKER_SRC_HSI)) && ((RCC->CR & RCC_CR_HSIDIVF) == 0U))
    {
        return SPL_BUSY; /* HSIDIV propagating */
    }
    if (s == UKER_SRC_HSI)
    {
        st = PWR_GetVoltageScaling(&vs);
        if (st != SPL_OK)
        {
            return st;
        }
        if ((vs.vos_ready == 0U) || (vs.act_vos_ready == 0U))
        {
            return SPL_BUSY; /* VOS transition */
        }
        hsi_hz = UKER_HSI_HZ >> ((RCC->CR & RCC_CR_HSIDIV) >> RCC_CR_HSIDIV_Pos);
        SPL_REQUIRE(hsi_hz <= ClkLim_UsartKernel(vs.vos),
                    SPL_ERR_STATE); /* STATE 4: RM0433 Table 60 */
    }
    if (g == 0U)
    {
        reg = &RCC->D2CCIP2R;
        msk = RCC_D2CCIP2R_USART16SEL_Msk;
        pos = RCC_D2CCIP2R_USART16SEL_Pos;
    }
    else if (g == 1U)
    {
        reg = &RCC->D2CCIP2R;
        msk = RCC_D2CCIP2R_USART28SEL_Msk;
        pos = RCC_D2CCIP2R_USART28SEL_Pos;
    }
    else
    {
        reg = &RCC->D3CCIPR;
        msk = RCC_D3CCIPR_LPUART1SEL_Msk;
        pos = RCC_D3CCIPR_LPUART1SEL_Pos;
    }
    *reg = (*reg & ~msk) | (s << pos); /* plain rw register: RMW keeps the other selectors */
    return (((*reg & msk) >> pos) == s) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status RCC_GetUsartKernelSource(RCC_UsartKernel grp, RCC_UsartKernelSrc *src)
{
    uint32_t v;

    SPL_REQUIRE((uint32_t)grp < UKER_NGROUP, SPL_ERR_PARAM);
    SPL_REQUIRE(src != NULL, SPL_ERR_PARAM);
    v = UsartKer_Sel((uint32_t)grp);
    if (v > UKER_SRC_LSE)
    {
        return SPL_ERR_HW;
    }
    *src = (RCC_UsartKernelSrc)v;
    return SPL_OK;
}

SPL_Status RCC_GetUsartKernelClock(const USART_TypeDef *instance, uint32_t hse_hz,
                                   uint32_t *kernel_hz)
{
    uint32_t g;
    uint32_t sel;
    uint32_t hz = 0U;
    RCC_ClocksTypeDef c;
    SPL_Status st;

    SPL_REQUIRE(kernel_hz != NULL, SPL_ERR_PARAM);
    if ((instance == USART1) || (instance == USART6))
    {
        g = 0U;
    }
    else if ((instance == USART2) || (instance == USART3) || (instance == UART4) ||
             (instance == UART5) || (instance == UART7) || (instance == UART8))
    {
        g = 1U;
    }
    else if (instance == LPUART1)
    {
        g = 2U;
    }
    else
    {
        return SPL_ERR_PARAM;
    }
    st = RCC_CheckHseHz(hse_hz, RCC->CR); /* every source (review k-13) */
    if (st != SPL_OK)
    {
        return st;
    }
    sel = UsartKer_Sel(g);
    if (sel == UKER_SRC_PCLK)
    {
        st = RCC_GetClocks(hse_hz, &c);
        if (st != SPL_OK)
        {
            return st;
        }
    }
    st = UsartKer_Hz(g, sel, &c, &hz);
    if (st != SPL_OK)
    {
        return st;
    }
    *kernel_hz = hz;
    return SPL_OK;
}

/* v0.4B (Docs/v0.4B_RNG_RAMECC_CONTRACT.md RCC-33..35, decision UD-1 provisional): RNG kernel clock
 * selector (RCC_D2CCIP2R.RNGSEL). */
#define RCC_RNGSRC_COUNT 4U
#define RCC_HSI48_HZ CLK_MHZ(48U)

/* Pure helpers (Tools/pure_checks.txt): plain register reads, no side effect. */

/* 1 when the RNG is clocked and RNGEN = 1 (the RNG_CR read has no side effect). */
static uint32_t RCC_RngRunning(void)
{
    return (((RCC->AHB2ENR & RCC_AHB2ENR_RNGEN) != 0U) && ((RNG->CR & RNG_CR_RNGEN) != 0U)) ? 1U
                                                                                            : 0U;
}

/* 1 when RNGSEL code src is present (both mux inputs must run, RM0433 "Clock switches and gating").
 */
static uint32_t RCC_RngSrcPresent(uint32_t src)
{
    uint32_t ok;

    switch (src)
    {
    case (uint32_t)RCC_RNGSRC_HSI48:
        ok = (((RCC->CR & RCC_CR_HSI48ON) != 0U) && ((RCC->CR & RCC_CR_HSI48RDY) != 0U)) ? 1U : 0U;
        break;
    case (uint32_t)RCC_RNGSRC_PLL1Q:
        ok = (((RCC->CR & RCC_CR_PLL1RDY) != 0U) && ((RCC->PLLCFGR & RCC_PLLCFGR_DIVQ1EN) != 0U))
                 ? 1U
                 : 0U;
        break;
    case (uint32_t)RCC_RNGSRC_LSE:
        ok =
            ((RCC->BDCR & (RCC_BDCR_LSEON | RCC_BDCR_LSERDY)) == (RCC_BDCR_LSEON | RCC_BDCR_LSERDY))
                ? 1U
                : 0U;
        break;
    default: /* RCC_RNGSRC_LSI */
        ok = (((RCC->CSR & RCC_CSR_LSION) != 0U) && ((RCC->CSR & RCC_CSR_LSIRDY) != 0U)) ? 1U : 0U;
        break;
    }
    return ok;
}

SPL_Status RCC_SetRngKernelSource(RCC_RngKernelSrc src)
{
    uint32_t s = (uint32_t)src;
    uint32_t cur = (RCC->D2CCIP2R & RCC_D2CCIP2R_RNGSEL_Msk) >> RCC_D2CCIP2R_RNGSEL_Pos;

    SPL_REQUIRE(s < RCC_RNGSRC_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(s == (uint32_t)RCC_RNGSRC_HSI48, SPL_ERR_UNSUPPORTED);
    if (cur == s)
    {
        return SPL_OK;
    }
    SPL_REQUIRE(RCC_RngRunning() == 0U, SPL_ERR_STATE); /* stricter than the RM: RNGEN = 0 */
    SPL_REQUIRE(RCC_RngSrcPresent(s) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(RCC_RngSrcPresent(cur) != 0U, SPL_ERR_STATE);
    RCC->D2CCIP2R = (RCC->D2CCIP2R & ~RCC_D2CCIP2R_RNGSEL_Msk) | (s << RCC_D2CCIP2R_RNGSEL_Pos);
    if (((RCC->D2CCIP2R & RCC_D2CCIP2R_RNGSEL_Msk) >> RCC_D2CCIP2R_RNGSEL_Pos) != s)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status RCC_GetRngKernelSource(RCC_RngKernelSrc *src)
{
    uint32_t code;

    SPL_REQUIRE(src != NULL, SPL_ERR_PARAM);
    code = (RCC->D2CCIP2R & RCC_D2CCIP2R_RNGSEL_Msk) >> RCC_D2CCIP2R_RNGSEL_Pos;
    *src = (RCC_RngKernelSrc)code;
    return SPL_OK;
}

SPL_Status RCC_GetRngKernelClock(uint32_t *hz)
{
    uint32_t cur;

    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    cur = (RCC->D2CCIP2R & RCC_D2CCIP2R_RNGSEL_Msk) >> RCC_D2CCIP2R_RNGSEL_Pos;
    if (cur != (uint32_t)RCC_RNGSRC_HSI48)
    {
        return SPL_ERR_UNSUPPORTED; /* PLL1Q / LSE / LSI are not computed in v0.4B */
    }
    if (RCC_RngSrcPresent(cur) == 0U)
    {
        return SPL_ERR_STATE; /* HSI48 off or not ready */
    }
    *hz = RCC_HSI48_HZ;
    return SPL_OK;
}

/* v0.6 (Docs/v0.6_FDCAN_CONTRACT.md RCC-47 / RCC-48): FDCAN kernel clock selector (RCC_D2CCIP1R.FDCANSEL). */
#define RCC_FDCANSEL_COUNT 3U

static uint32_t RCC_FdcanSel(void)
{
    return (RCC->D2CCIP1R & RCC_D2CCIP1R_FDCANSEL_Msk) >> RCC_D2CCIP1R_FDCANSEL_Pos;
}

/* 1 when FDCANSEL code src is present (both mux inputs must run). */
static uint32_t RCC_FdcanSrcPresent(uint32_t src)
{
    uint32_t ok = 0U;

    if (src == (uint32_t)RCC_FDCANSRC_HSE)
    {
        ok = (((RCC->CR & RCC_CR_HSEON) != 0U) && ((RCC->CR & RCC_CR_HSERDY) != 0U)) ? 1U : 0U;
    }
    else if (src == (uint32_t)RCC_FDCANSRC_PLL1Q)
    {
        ok = (((RCC->CR & RCC_CR_PLL1RDY) != 0U) && ((RCC->PLLCFGR & RCC_PLLCFGR_DIVQ1EN) != 0U))
                 ? 1U
                 : 0U;
    }
    else
    {
        /* PLL2_Q: not configured by the SPL (an old selection written outside is not present) */
    }
    return ok;
}

SPL_Status RCC_SetFdcanKernelSource(RCC_FdcanKernelSrc src)
{
    uint32_t s = (uint32_t)src;
    uint32_t cur = RCC_FdcanSel();

    SPL_REQUIRE(s < RCC_FDCANSEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(s != (uint32_t)RCC_FDCANSRC_PLL2Q, SPL_ERR_UNSUPPORTED);
    if (cur == s)
    {
        return SPL_OK;
    }
    if (cur >= RCC_FDCANSEL_COUNT)
    {
        return SPL_ERR_HW; /* reserved code 3: the kernel clock is off, the switch cannot happen */
    }
    if (Fdcan_Running() != 0U)
    {
        return SPL_ERR_STATE; /* the kernel clock of a running FDCAN would change */
    }
    SPL_REQUIRE(RCC_FdcanSrcPresent(s) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(RCC_FdcanSrcPresent(cur) != 0U, SPL_ERR_STATE);
    RCC->D2CCIP1R = (RCC->D2CCIP1R & ~RCC_D2CCIP1R_FDCANSEL_Msk) | (s << RCC_D2CCIP1R_FDCANSEL_Pos);
    if (RCC_FdcanSel() != s)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status RCC_GetFdcanKernelClock(uint32_t hse_hz, uint32_t *hz)
{
    uint32_t cur;
    RCC_Image r;
    SPL_Status st;

    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    cur = RCC_FdcanSel();
    if (cur == (uint32_t)RCC_FDCANSRC_PLL2Q)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    if (cur >= RCC_FDCANSEL_COUNT)
    {
        return SPL_ERR_STATE; /* kernel clock off */
    }
    RCC_ReadImage(&r);
    if (cur == (uint32_t)RCC_FDCANSRC_HSE)
    {
        st = RCC_CheckHseHz(hse_hz, r.cr);
        if (st != SPL_OK)
        {
            return st;
        }
        if ((hse_hz == 0U) || (RCC_FdcanSrcPresent(cur) == 0U))
        {
            return SPL_ERR_STATE;
        }
        *hz = hse_hz;
        return SPL_OK;
    }
    if (RCC_FdcanSrcPresent(cur) == 0U)
    {
        return SPL_ERR_STATE; /* PLL1 not ready or its Q output off */
    }
    st = RCC_CheckHseHz(hse_hz, r.cr);
    if (st != SPL_OK)
    {
        return st;
    }
    return RCC_Pll1Sel(&r, hse_hz, 0U, 1U, hz);
}

/* v0.7 (Docs/v0.7_ADC_CONTRACT.md RCC-49..52): ADC kernel clock selector (RCC_D3CCIPR.ADCSEL) and per_ck selector
 * (RCC_D1CCIPR.CKPERSEL). */
#define RCC_ADCSEL_COUNT 3U
#define RCC_PERSEL_COUNT 3U

static uint32_t RCC_AdcSel(void)
{
    return (RCC->D3CCIPR & RCC_D3CCIPR_ADCSEL_Msk) >> RCC_D3CCIPR_ADCSEL_Pos;
}

static uint32_t RCC_PerSel(void)
{
    return (RCC->D1CCIPR & RCC_D1CCIPR_CKPERSEL_Msk) >> RCC_D1CCIPR_CKPERSEL_Pos;
}

/* 1 when CKPERSEL code src is present (oscillator on and ready). */
static uint32_t RCC_PerSrcPresent(uint32_t src)
{
    uint32_t cr = RCC->CR;
    uint32_t ok = 0U;

    if (src == (uint32_t)RCC_PERSRC_HSI)
    {
        ok = (((cr & RCC_CR_HSION) != 0U) && ((cr & RCC_CR_HSIRDY) != 0U)) ? 1U : 0U;
    }
    else if (src == (uint32_t)RCC_PERSRC_CSI)
    {
        ok = (((cr & RCC_CR_CSION) != 0U) && ((cr & RCC_CR_CSIRDY) != 0U)) ? 1U : 0U;
    }
    else if (src == (uint32_t)RCC_PERSRC_HSE)
    {
        ok = (((cr & RCC_CR_HSEON) != 0U) && ((cr & RCC_CR_HSERDY) != 0U)) ? 1U : 0U;
    }
    else
    {
        /* code 3: per_ck off */
    }
    return ok;
}

/* 1 when ADCSEL = per_ck, CKPERSEL = persrc and an ADC is running (the oscillator is its kernel clock). */
static uint32_t RCC_AdcPerUses(uint32_t persrc)
{
    return ((Adc_Running() != 0U) && (RCC_AdcSel() == (uint32_t)RCC_ADCSRC_PER) && (RCC_PerSel() == persrc)) ? 1U
                                                                                                                : 0U;
}

SPL_Status RCC_SetAdcKernelSource(RCC_AdcKernelSrc src)
{
    uint32_t s = (uint32_t)src;
    uint32_t cur = RCC_AdcSel();

    SPL_REQUIRE(s < RCC_ADCSEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(s == (uint32_t)RCC_ADCSRC_PER, SPL_ERR_UNSUPPORTED);
    if (cur == s)
    {
        return SPL_OK;
    }
    if (cur >= RCC_ADCSEL_COUNT)
    {
        return SPL_ERR_HW; /* reserved code 3: the kernel clock is off, the switch cannot happen */
    }
    if (Adc_Running() != 0U)
    {
        return SPL_ERR_STATE; /* the kernel clock of a running ADC would change */
    }
    SPL_REQUIRE(RCC_PerSrcPresent(RCC_PerSel()) != 0U, SPL_ERR_STATE); /* code 3: not present */
    RCC->D3CCIPR = (RCC->D3CCIPR & ~RCC_D3CCIPR_ADCSEL_Msk) | (s << RCC_D3CCIPR_ADCSEL_Pos);
    if (RCC_AdcSel() != s)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status RCC_GetAdcKernelClock(uint32_t hse_hz, uint32_t *hz)
{
    uint32_t cur;

    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    cur = RCC_AdcSel();
    if (cur >= RCC_ADCSEL_COUNT)
    {
        return SPL_ERR_STATE; /* kernel clock off */
    }
    if (cur != (uint32_t)RCC_ADCSRC_PER)
    {
        return SPL_ERR_UNSUPPORTED; /* pll2_p / pll3_r are not computed */
    }
    return RCC_GetPerKernelClock(hse_hz, hz);
}

SPL_Status RCC_SetPerKernelSource(RCC_PerKernelSrc src)
{
    uint32_t s = (uint32_t)src;
    uint32_t cur = RCC_PerSel();

    SPL_REQUIRE(s < RCC_PERSEL_COUNT, SPL_ERR_PARAM);
    if (cur == s)
    {
        return SPL_OK;
    }
    if (cur >= RCC_PERSEL_COUNT)
    {
        return SPL_ERR_HW; /* reserved code 3: per_ck is off */
    }
    if ((Adc_Running() != 0U) && (RCC_AdcSel() == (uint32_t)RCC_ADCSRC_PER))
    {
        return SPL_ERR_STATE; /* the kernel clock of a running ADC would change */
    }
    if (RCC_PerCkUsers() != 0U)
    {
        return SPL_ERR_STATE; /* Q-020 1g: kernel clock of a running QUADSPI / FMC / SPI123 */
    }
    SPL_REQUIRE(RCC_PerSrcPresent(s) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(RCC_PerSrcPresent(cur) != 0U, SPL_ERR_STATE);
    RCC->D1CCIPR = (RCC->D1CCIPR & ~RCC_D1CCIPR_CKPERSEL_Msk) | (s << RCC_D1CCIPR_CKPERSEL_Pos);
    if (RCC_PerSel() != s)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status RCC_GetPerKernelClock(uint32_t hse_hz, uint32_t *hz)
{
    uint32_t cur;
    uint32_t cr;
    SPL_Status st;

    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    cur = RCC_PerSel();
    if (cur >= RCC_PERSEL_COUNT)
    {
        return SPL_ERR_STATE; /* per_ck off */
    }
    cr = RCC->CR;
    st = RCC_CheckHseHz(hse_hz, cr);
    if (st != SPL_OK)
    {
        return st;
    }
    if (RCC_PerSrcPresent(cur) == 0U)
    {
        return SPL_ERR_STATE;
    }
    return RCC_SourceHz(cur, cr, hse_hz, 1U, hz);
}

/* v0.8 (Docs/v0.8_QUADSPI_DLYB_CONTRACT.md RCC-59 / RCC-60): QUADSPI kernel clock selector (RCC_D1CCIPR.QSPISEL). */
#define RCC_QSPISEL_COUNT 4U

static uint32_t RCC_QspiSel(void)
{
    return (RCC->D1CCIPR & RCC_D1CCIPR_QSPISEL_Msk) >> RCC_D1CCIPR_QSPISEL_Pos;
}

/* 1 when QSPISEL code src is present (both mux inputs must run). rcc_hclk3 always runs. */
static uint32_t RCC_QspiSrcPresent(uint32_t src)
{
    uint32_t ok = 0U;

    if (src == (uint32_t)RCC_QSPISRC_HCLK3)
    {
        ok = 1U;
    }
    else if (src == (uint32_t)RCC_QSPISRC_PLL1Q)
    {
        ok = (((RCC->CR & RCC_CR_PLL1RDY) != 0U) && ((RCC->PLLCFGR & RCC_PLLCFGR_DIVQ1EN) != 0U)) ? 1U : 0U;
    }
    else if (src == (uint32_t)RCC_QSPISRC_PER)
    {
        ok = RCC_PerSrcPresent(RCC_PerSel());
    }
    else
    {
        /* pll2_r_ck: not configured by the SPL (an old selection written outside is not present) */
    }
    return ok;
}

SPL_Status RCC_SetQspiKernelSource(RCC_QspiKernelSrc src)
{
    uint32_t s = (uint32_t)src;
    uint32_t cur = RCC_QspiSel();

    SPL_REQUIRE(s < RCC_QSPISEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(s != (uint32_t)RCC_QSPISRC_PLL2R, SPL_ERR_UNSUPPORTED);
    if (cur == s)
    {
        return SPL_OK;
    }
    if (Quadspi_Running() != 0U)
    {
        return SPL_ERR_STATE; /* the kernel clock of a running QUADSPI would change (RCC-59) */
    }
    SPL_REQUIRE(RCC_QspiSrcPresent(s) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(RCC_QspiSrcPresent(cur) != 0U, SPL_ERR_STATE);
    /* ERRATA ES0392 2.7.6: rcc_hclk3 with PRESCALER = 0 breaks the 50% duty cycle. */
    SPL_REQUIRE(!((s == (uint32_t)RCC_QSPISRC_HCLK3) && (Quadspi_PrescalerEven() != 0U)), SPL_ERR_STATE);
    RCC->D1CCIPR = (RCC->D1CCIPR & ~RCC_D1CCIPR_QSPISEL_Msk) | (s << RCC_D1CCIPR_QSPISEL_Pos);
    if (RCC_QspiSel() != s)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status RCC_GetQspiKernelClock(uint32_t hse_hz, uint32_t *hz)
{
    uint32_t cur;
    RCC_Image r;
    RCC_ClocksTypeDef c;
    SPL_Status st;

    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    cur = RCC_QspiSel();
    if (cur == (uint32_t)RCC_QSPISRC_PLL2R)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    if (cur == (uint32_t)RCC_QSPISRC_PER)
    {
        return RCC_GetPerKernelClock(hse_hz, hz);
    }
    if (cur == (uint32_t)RCC_QSPISRC_HCLK3)
    {
        st = RCC_GetClocks(hse_hz, &c);
        if (st != SPL_OK)
        {
            return st;
        }
        *hz = c.hclk_hz;
        return SPL_OK;
    }
    if (RCC_QspiSrcPresent(cur) == 0U)
    {
        return SPL_ERR_STATE; /* PLL1 not ready or its Q output off */
    }
    RCC_ReadImage(&r);
    st = RCC_CheckHseHz(hse_hz, r.cr);
    if (st != SPL_OK)
    {
        return st;
    }
    return RCC_Pll1Sel(&r, hse_hz, 0U, 1U, hz);
}

/* v0.9 (Docs/v0.9_FMC_CONTRACT.md RCC-65 / RCC-66): FMC kernel clock selector (RCC_D1CCIPR.FMCSEL). */
#define RCC_FMCSEL_COUNT 4U

static uint32_t RCC_FmcSel(void)
{
    return (RCC->D1CCIPR & RCC_D1CCIPR_FMCSEL_Msk) >> RCC_D1CCIPR_FMCSEL_Pos;
}

/* 1 when FMCSEL code src is present (both mux inputs must run). rcc_hclk3 always runs. */
static uint32_t RCC_FmcSrcPresent(uint32_t src)
{
    uint32_t ok = 0U;

    if (src == (uint32_t)RCC_FMCSRC_HCLK3)
    {
        ok = 1U;
    }
    else if (src == (uint32_t)RCC_FMCSRC_PLL1Q)
    {
        ok = (((RCC->CR & RCC_CR_PLL1RDY) != 0U) && ((RCC->PLLCFGR & RCC_PLLCFGR_DIVQ1EN) != 0U)) ? 1U : 0U;
    }
    else if (src == (uint32_t)RCC_FMCSRC_PER)
    {
        ok = RCC_PerSrcPresent(RCC_PerSel());
    }
    else
    {
        /* pll2_r_ck: not configured by the SPL (an old selection written outside is not present) */
    }
    return ok;
}

SPL_Status RCC_SetFmcKernelSource(RCC_FmcKernelSrc src)
{
    uint32_t s = (uint32_t)src;
    uint32_t cur = RCC_FmcSel();

    SPL_REQUIRE(s < RCC_FMCSEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(s != (uint32_t)RCC_FMCSRC_PLL2R, SPL_ERR_UNSUPPORTED);
    if (cur == s)
    {
        return SPL_OK;
    }
    if (Fmc_Running() != 0U)
    {
        return SPL_ERR_STATE; /* the kernel clock of a running FMC would change (RCC-65) */
    }
    SPL_REQUIRE(RCC_FmcSrcPresent(s) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(RCC_FmcSrcPresent(cur) != 0U, SPL_ERR_STATE);
    RCC->D1CCIPR = (RCC->D1CCIPR & ~RCC_D1CCIPR_FMCSEL_Msk) | (s << RCC_D1CCIPR_FMCSEL_Pos);
    if (RCC_FmcSel() != s)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status RCC_GetFmcKernelClock(uint32_t hse_hz, uint32_t *hz)
{
    uint32_t cur;
    RCC_Image r;
    RCC_ClocksTypeDef c;
    SPL_Status st;

    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    cur = RCC_FmcSel();
    if (cur == (uint32_t)RCC_FMCSRC_PLL2R)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    if (cur == (uint32_t)RCC_FMCSRC_PER)
    {
        return RCC_GetPerKernelClock(hse_hz, hz);
    }
    if (cur == (uint32_t)RCC_FMCSRC_HCLK3)
    {
        st = RCC_GetClocks(hse_hz, &c);
        if (st != SPL_OK)
        {
            return st;
        }
        *hz = c.hclk_hz;
        return SPL_OK;
    }
    if (RCC_FmcSrcPresent(cur) == 0U)
    {
        return SPL_ERR_STATE; /* PLL1 not ready or its Q output off */
    }
    RCC_ReadImage(&r);
    st = RCC_CheckHseHz(hse_hz, r.cr);
    if (st != SPL_OK)
    {
        return st;
    }
    return RCC_Pll1Sel(&r, hse_hz, 0U, 1U, hz);
}

/* v0.10 (Docs/v0.10_SDMMC_CONTRACT.md RCC-68 / RCC-69): SDMMC kernel clock selector (RCC_D1CCIPR.SDMMCSEL, both instances). */
static uint32_t RCC_SdmmcSel(void)
{
    return (RCC->D1CCIPR & RCC_D1CCIPR_SDMMCSEL_Msk) >> RCC_D1CCIPR_SDMMCSEL_Pos;
}

/* 1 when SDMMCSEL code src is present (both mux inputs must run). pll2_r_ck is never selected by the SPL but, as the OLD source
 * left by other code (a boot loader, a vendor demo), it is present when PLL2 is ready and its R output is on (read only). */
static uint32_t RCC_SdmmcSrcPresent(uint32_t src)
{
    uint32_t ok;

    if (src == (uint32_t)RCC_SDMMCSRC_PLL1Q)
    {
        ok = (((RCC->CR & RCC_CR_PLL1RDY) != 0U) && ((RCC->PLLCFGR & RCC_PLLCFGR_DIVQ1EN) != 0U)) ? 1U : 0U;
    }
    else
    {
        ok = (((RCC->CR & RCC_CR_PLL2RDY) != 0U) && ((RCC->PLLCFGR & RCC_PLLCFGR_DIVR2EN) != 0U)) ? 1U : 0U;
    }
    return ok;
}

SPL_Status RCC_SetSdmmcKernelSource(RCC_SdmmcKernelSrc src)
{
    uint32_t s = (uint32_t)src;
    uint32_t cur = RCC_SdmmcSel();

    SPL_REQUIRE(s <= (uint32_t)RCC_SDMMCSRC_PLL2R, SPL_ERR_PARAM);
    SPL_REQUIRE(s != (uint32_t)RCC_SDMMCSRC_PLL2R, SPL_ERR_UNSUPPORTED);
    if (cur == s)
    {
        return SPL_OK;
    }
    if ((Sdmmc1_Running() != 0U) || (Sdmmc2_Running() != 0U))
    {
        return SPL_ERR_STATE; /* the kernel clock of a running SDMMC would change (RCC-68) */
    }
    SPL_REQUIRE(RCC_SdmmcSrcPresent(s) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(RCC_SdmmcSrcPresent(cur) != 0U, SPL_ERR_STATE);
    RCC->D1CCIPR = (RCC->D1CCIPR & ~RCC_D1CCIPR_SDMMCSEL_Msk) | (s << RCC_D1CCIPR_SDMMCSEL_Pos);
    if (RCC_SdmmcSel() != s)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status RCC_GetSdmmcKernelClock(uint32_t hse_hz, uint32_t *hz)
{
    RCC_Image r;
    SPL_Status st;

    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    if (RCC_SdmmcSel() == (uint32_t)RCC_SDMMCSRC_PLL2R)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    if (RCC_SdmmcSrcPresent((uint32_t)RCC_SDMMCSRC_PLL1Q) == 0U)
    {
        return SPL_ERR_STATE; /* PLL1 not ready or its Q output off */
    }
    RCC_ReadImage(&r);
    st = RCC_CheckHseHz(hse_hz, r.cr);
    if (st != SPL_OK)
    {
        return st;
    }
    return RCC_Pll1Sel(&r, hse_hz, 0U, 1U, hz);
}

/* v0.4B (Docs/v0.4B_CRC_WDG_CONTRACT.md RCC-30..32, decision D-5 provisional): WWDG reset scope and
 * the reset cause flags. */
SPL_Status RCC_SetWwdgResetScope(void)
{
    /* RCC_GCR has no other writable bit; WW1RSC is set by software and cleared by a system reset
     * (Irreversible until then). */
    RCC->GCR = RCC_GCR_WW1RSC;
    if ((RCC->GCR & RCC_GCR_WW1RSC) == 0U)
    {
        return SPL_ERR_HW; /* R: the write was not accepted */
    }
    return SPL_OK;
}

SPL_Status RCC_GetResetFlags(uint32_t *flags)
{
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = RCC->RSR & RCC_RESET_FLAGS_ALL; /* plain read, RMVF masked out */
    return SPL_OK;
}

SPL_Status RCC_ClearResetFlags(void)
{
    /* RMVF is "set and reset by software" (RM0433 8.7.39): the second store clears RMVF again
     * (whether it is needed is OPEN-10 / HW-054). */
    RCC->RSR = RCC_RSR_RMVF;
    RCC->RSR = 0U;
    if ((RCC->RSR & RCC_RESET_FLAGS_ALL) != 0U)
    {
        return SPL_ERR_HW; /* R: a flag is still set; the last access is this read (METHOD 1.7) */
    }
    return SPL_OK;
}

SPL_Status RCC_GetTimerKernelClock(const TIM_TypeDef *tim, uint32_t hse_hz, uint32_t *hz)
{
    uint32_t g = TimKer_Group(tim);
    RCC_ClocksTypeDef c;
    SPL_Status st;

    SPL_REQUIRE(g < 2U, SPL_ERR_PARAM);
    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    st = RCC_GetClocks(hse_hz, &c);
    if (st != SPL_OK)
    {
        return st;
    }
    *hz = (g == 1U) ? c.tim_apb2_hz : c.tim_apb1_hz;
    return SPL_OK;
}

SPL_Status RCC_SetLptimKernelSource(RCC_LptimKernel grp, RCC_LptimKernelSrc src)
{
    uint32_t g = (uint32_t)grp;
    uint32_t s = (uint32_t)src;
    uint32_t cur;
    volatile uint32_t *reg;
    uint32_t msk;
    uint32_t pos;

    SPL_REQUIRE(g < LPKER_NGROUP, SPL_ERR_PARAM);
    SPL_REQUIRE(s <= LPKER_PER, SPL_ERR_PARAM);
    SPL_REQUIRE((s == LPKER_PCLK) || (s == LPKER_LSE) || (s == LPKER_LSI), SPL_ERR_UNSUPPORTED);
    cur = LpKer_Sel(g);
    if (cur == s)
    {
        return SPL_OK;
    }
    if (cur > LPKER_PER)
    {
        return SPL_ERR_HW; /* reserved code (110 / 111): the kernel clock is disabled */
    }
    SPL_REQUIRE(LpKer_GroupRunning(g) == 0U, SPL_ERR_STATE); /* a stricter choice than the RM */
    if ((LpKer_Ready(s) == 0U) || (LpKer_Ready(cur) == 0U))
    {
        return SPL_ERR_STATE; /* R: the new source, or an old LSE / LSI, is not there */
    }
    if (g == 0U)
    {
        reg = &RCC->D2CCIP2R;
        msk = RCC_D2CCIP2R_LPTIM1SEL_Msk;
        pos = RCC_D2CCIP2R_LPTIM1SEL_Pos;
    }
    else if (g == 1U)
    {
        reg = &RCC->D3CCIPR;
        msk = RCC_D3CCIPR_LPTIM2SEL_Msk;
        pos = RCC_D3CCIPR_LPTIM2SEL_Pos;
    }
    else
    {
        reg = &RCC->D3CCIPR;
        msk = RCC_D3CCIPR_LPTIM345SEL_Msk;
        pos = RCC_D3CCIPR_LPTIM345SEL_Pos;
    }
    *reg = (*reg & ~msk) | (s << pos); /* plain rw register: RMW keeps the other selectors */
    return (((*reg & msk) >> pos) == s) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status RCC_GetLptimKernelClock(const LPTIM_TypeDef *lptim, uint32_t hse_hz, uint32_t *hz,
                                   RCC_LptimKernelSrc *src)
{
    uint32_t g = LpKer_GroupOf(lptim);
    uint32_t sel;
    uint32_t out = 0U;
    RCC_ClocksTypeDef c;
    SPL_Status st;

    SPL_REQUIRE(g < LPKER_NGROUP, SPL_ERR_PARAM);
    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    st = RCC_CheckHseHz(hse_hz, RCC->CR); /* every source (RCCK-3 pattern) */
    if (st != SPL_OK)
    {
        return st;
    }
    sel = LpKer_Sel(g);
    if (sel > LPKER_PER)
    {
        return SPL_ERR_HW; /* reserved code: the kernel clock is disabled */
    }
    if (sel == LPKER_PCLK)
    {
        st = RCC_GetClocks(hse_hz, &c);
        if (st != SPL_OK)
        {
            return st;
        }
        out = (g == 0U) ? c.pclk1_hz : c.pclk4_hz;
    }
    else if (sel == LPKER_LSE)
    {
        if (LpKer_Ready(LPKER_LSE) == 0U)
        {
            return SPL_ERR_STATE;
        }
        out = LPKER_LSE_HZ;
    }
    else if (sel == LPKER_LSI)
    {
        if (LpKer_Ready(LPKER_LSI) == 0U)
        {
            return SPL_ERR_STATE;
        }
        out = LPKER_LSI_HZ;
    }
    else
    {
        return SPL_ERR_UNSUPPORTED; /* PLL2P, PLL3R, per_ck */
    }
    *hz = out;
    if (src != NULL)
    {
        *src = (RCC_LptimKernelSrc)sel;
    }
    return SPL_OK;
}

/* RCC-44: RTCSEL is write-once until a backup domain reset. The write is one byte store to byte 1
 * of RCC_BDCR (RTCEN, RTCSEL), so byte 0 (LSEON, LSEBYP, LSEDRV, LSECSSON) is never touched. */
SPL_Status RCC_SetRtcClockSource(RCC_RtcSrc src, uint32_t confirm)
{
    uint32_t s = (uint32_t)src;
    uint32_t bdcr = RCC->BDCR;
    uint32_t cur = (bdcr & RCC_BDCR_RTCSEL) >> RCC_BDCR_RTCSEL_Pos;
    uint32_t ready;

    /* irreversible-operation guards: every level (METHOD 1.11 class G) */
    if (confirm != RCC_RTC_SOURCE_CONFIRM)
    {
        return SPL_ERR_PARAM;
    }
    if ((s < 1U) || (s > 3U))
    {
        return SPL_ERR_PARAM;
    }
    if (s == 3U)
    {
        return SPL_ERR_UNSUPPORTED; /* HSE stops in Stop mode: the write-once right is kept */
    }
    /* same source already running: nothing is written and no health check is made */
    if ((cur == s) && ((bdcr & RCC_BDCR_RTCEN) != 0U))
    {
        return SPL_OK;
    }
    SPL_REQUIRE((PWR->CR1 & PWR_CR1_DBP) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!((cur != 0U) && (cur != s)), SPL_ERR_STATE); /* RCC_ResetBackupDomain first */
    if (s == 1U)
    {
        if ((bdcr & RCC_BDCR_LSEON) == 0U)
        {
            return SPL_ERR_STATE;
        }
        ready = bdcr & RCC_BDCR_LSERDY;
    }
    else
    {
        if ((RCC->CSR & RCC_CSR_LSION) == 0U)
        {
            return SPL_ERR_STATE; /* LSIRDY alone can come from the IWDG */
        }
        ready = RCC->CSR & RCC_CSR_LSIRDY;
    }
    if ((bdcr & RCC_BDCR_LSECSSD) != 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((cur == 0U) && ((bdcr & RCC_BDCR_LSECSSON) != 0U))
    {
        return SPL_ERR_STATE;
    }
    if (ready == 0U)
    {
        return SPL_BUSY;
    }
    *(volatile uint8_t *)((uintptr_t)&RCC->BDCR + 1U) = (uint8_t)(0x80U | s);
    bdcr = RCC->BDCR;
    if ((((bdcr & RCC_BDCR_RTCSEL) >> RCC_BDCR_RTCSEL_Pos) != s) || ((bdcr & RCC_BDCR_RTCEN) == 0U))
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status RCC_GetRtcClockSource(RCC_RtcSrc *src, uint32_t *enabled)
{
    uint32_t bdcr = RCC->BDCR;
    uint32_t code;

    SPL_REQUIRE((src != NULL) && (enabled != NULL), SPL_ERR_PARAM);
    code = (bdcr & RCC_BDCR_RTCSEL) >> RCC_BDCR_RTCSEL_Pos;
    *src = (RCC_RtcSrc)code;
    *enabled = ((bdcr & RCC_BDCR_RTCEN) != 0U) ? 1U : 0U;
    return SPL_OK;
}

/* RCC-46: ES0392 2.2.32 sequence, a full word store each time (the other bits must reset too). */
SPL_Status RCC_ResetBackupDomain(uint32_t key)
{
    uint32_t bdcr;

    if (key != RCC_BACKUP_RESET_KEY)
    {
        return SPL_ERR_PARAM;
    }
    if ((PWR->CR1 & PWR_CR1_DBP) == 0U)
    {
        return SPL_ERR_STATE; /* the BDRST store would be ignored and BDCR is already 0 */
    }
    SPL_REQUIRE(RCC_LseConsumers() == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((RCC->APB4ENR & RCC_APB4ENR_RTCAPBEN) != 0U, SPL_ERR_STATE);
    RCC->BDCR = RCC_BDCR_BDRST;
    (void)RCC->BDCR; /* the reset must last long enough */
    RCC->BDCR = 0U;
    bdcr = RCC->BDCR;
    if ((bdcr & ~RCC_BDCR_LSERDY) != 0U)
    {
        return SPL_ERR_HW; /* LSERDY falls after about 183 us: alone it is no error */
    }
    if (RTC->PRER != 0x007F00FFU)
    {
        return SPL_ERR_HW; /* the RTC registers did not reach their reset values */
    }
    return SPL_OK;
}

/* RCC-36: HRTIMSEL (RCC_CFGR bit 14) is not an on-the-fly field: it changes only while the HRTIM
 * bus clock is off. A plain RMW of this one bit. */
SPL_Status RCC_SetHrtimClockSource(RCC_HrtimClockSrc src)
{
    uint32_t want = ((uint32_t)src & 1U) << RCC_CFGR_HRTIMSEL_Pos;

    SPL_REQUIRE((uint32_t)src <= 1U, SPL_ERR_PARAM);
    if ((RCC->APB2ENR & RCC_APB2ENR_HRTIMEN) != 0U)
    {
        return SPL_ERR_STATE; /* G: a running HRTIM would change fHRTIM (dead time in ns) */
    }
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_HRTIMSEL) | want;
    if ((RCC->CFGR & RCC_CFGR_HRTIMSEL) != want)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status RCC_GetHrtimClockSource(RCC_HrtimClockSrc *src)
{
    uint32_t code;
    SPL_REQUIRE(src != NULL, SPL_ERR_PARAM);
    code = (RCC->CFGR & RCC_CFGR_HRTIMSEL) >> RCC_CFGR_HRTIMSEL_Pos;
    *src = (RCC_HrtimClockSrc)code;
    return SPL_OK;
}

SPL_Status RCC_GetHrtimKernelClock(uint32_t hse_hz, uint32_t *hz)
{
    RCC_ClocksTypeDef c;
    SPL_Status st;

    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    st = RCC_GetClocks(hse_hz, &c);
    if (st != SPL_OK)
    {
        return st;
    }
    *hz = ((RCC->CFGR & RCC_CFGR_HRTIMSEL) != 0U) ? c.cpu_hz : c.tim_apb2_hz;
    return SPL_OK;
}

/* v0.11 (Docs/v0.11_USB_CRS_CONTRACT.md RCC-61..63): USB OTG kernel clock selector (RCC_D2CCIP2R.USBSEL). */
#define RCC_USBSEL_COUNT 4U

static uint32_t RCC_UsbSel(void)
{
    return (RCC->D2CCIP2R & RCC_D2CCIP2R_USBSEL_Msk) >> RCC_D2CCIP2R_USBSEL_Pos;
}

/* 1 when USBSEL code src is present (both mux inputs must run); OFF has no input. */
static uint32_t RCC_UsbSrcPresent(uint32_t src)
{
    uint32_t ok;

    switch (src)
    {
    case (uint32_t)RCC_USBSRC_OFF:
        ok = 1U;
        break;
    case (uint32_t)RCC_USBSRC_PLL1Q:
        ok = (((RCC->CR & RCC_CR_PLL1RDY) != 0U) && ((RCC->PLLCFGR & RCC_PLLCFGR_DIVQ1EN) != 0U)) ? 1U : 0U;
        break;
    case (uint32_t)RCC_USBSRC_HSI48:
        ok = (((RCC->CR & RCC_CR_HSI48ON) != 0U) && ((RCC->CR & RCC_CR_HSI48RDY) != 0U)) ? 1U : 0U;
        break;
    default: /* RCC_USBSRC_PLL3Q: not configured by the SPL */
        ok = 0U;
        break;
    }
    return ok;
}

SPL_Status RCC_SetUsbKernelSource(RCC_UsbKernelSrc src)
{
    uint32_t s = (uint32_t)src;
    uint32_t cur = RCC_UsbSel();

    SPL_REQUIRE(s < RCC_USBSEL_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(s != (uint32_t)RCC_USBSRC_PLL3Q, SPL_ERR_UNSUPPORTED);
    if (cur == s)
    {
        return SPL_OK;
    }
    if (Usb_Running() != 0U)
    {
        return SPL_ERR_STATE; /* the kernel clock of a running OTG core would change */
    }
    SPL_REQUIRE(RCC_UsbSrcPresent(s) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(RCC_UsbSrcPresent(cur) != 0U, SPL_ERR_STATE);
    RCC->D2CCIP2R = (RCC->D2CCIP2R & ~RCC_D2CCIP2R_USBSEL_Msk) | (s << RCC_D2CCIP2R_USBSEL_Pos);
    if (RCC_UsbSel() != s)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status RCC_GetUsbKernelSource(RCC_UsbKernelSrc *src)
{
    SPL_REQUIRE(src != NULL, SPL_ERR_PARAM);
    *src = (RCC_UsbKernelSrc)RCC_UsbSel();
    return SPL_OK;
}

SPL_Status RCC_GetUsbKernelClock(uint32_t hse_hz, uint32_t *hz)
{
    uint32_t cur;
    RCC_Image r;
    SPL_Status st;

    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    cur = RCC_UsbSel();
    if (cur == (uint32_t)RCC_USBSRC_PLL3Q)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    if (cur == (uint32_t)RCC_USBSRC_OFF)
    {
        return SPL_ERR_STATE; /* kernel clock off */
    }
    if (RCC_UsbSrcPresent(cur) == 0U)
    {
        return SPL_ERR_STATE; /* HSI48 off / not ready, or PLL1 not ready / its Q output off */
    }
    if (cur == (uint32_t)RCC_USBSRC_HSI48)
    {
        *hz = RCC_HSI48_HZ;
        return SPL_OK;
    }
    RCC_ReadImage(&r);
    st = RCC_CheckHseHz(hse_hz, r.cr);
    if (st != SPL_OK)
    {
        return st;
    }
    return RCC_Pll1Sel(&r, hse_hz, 0U, 1U, hz);
}

/* SPI kernel clock selector (Docs/v0.4_SPI_CONTRACT.md "RCC", RCC-70..72; AIDP Campaign 2 IMP-014). */
#define RCC_SPIKER_NGROUP 3U
#define RCC_SPIKSRC_COUNT 9U
#define RCC_SPI_NOCODE 0xFFU

/* Field code of a logical source per group (RCC_SPI_NOCODE: not in the table of the group). Rows: SPI123, SPI45 / SPI6;
 * columns: PLL1Q, PER, PCLK, HSI, CSI, HSE, PLL2, PLL3, I2SCKIN. */
static const uint8_t rcc_spi_code[2][RCC_SPIKSRC_COUNT] = {
    {0U, 4U, RCC_SPI_NOCODE, RCC_SPI_NOCODE, RCC_SPI_NOCODE, RCC_SPI_NOCODE, 1U, 2U, 3U},
    {RCC_SPI_NOCODE, RCC_SPI_NOCODE, 0U, 3U, 4U, 5U, 1U, 2U, RCC_SPI_NOCODE}};

/* Pure helpers (Tools/pure_checks.txt): table lookups or plain register reads, no side effect. */

/* Logical source of a field code (RCC_SPIKSRC_COUNT: reserved code). */
static uint32_t RCC_SpiSrcOfCode(uint32_t grp, uint32_t code)
{
    uint32_t row = (grp == 0U) ? 0U : 1U;
    uint32_t i;

    for (i = 0U; i < RCC_SPIKSRC_COUNT; i++)
    {
        if ((uint32_t)rcc_spi_code[row][i] == code)
        {
            return i;
        }
    }
    return RCC_SPIKSRC_COUNT;
}

/* Current field code of a group (RM0433 8.7.20 SPI123SEL [14:12] / SPI45SEL [18:16], 8.7.22 SPI6SEL [30:28]). */
static uint32_t RCC_SpiSel(uint32_t grp)
{
    uint32_t v;

    if (grp == 0U)
    {
        v = (RCC->D2CCIP1R & RCC_D2CCIP1R_SPI123SEL_Msk) >> RCC_D2CCIP1R_SPI123SEL_Pos;
    }
    else if (grp == 1U)
    {
        v = (RCC->D2CCIP1R & RCC_D2CCIP1R_SPI45SEL_Msk) >> RCC_D2CCIP1R_SPI45SEL_Pos;
    }
    else
    {
        v = (RCC->D3CCIPR & RCC_D3CCIPR_SPI6SEL_Msk) >> RCC_D3CCIPR_SPI6SEL_Pos;
    }
    return v;
}

/* 1 when the selectable source src is running (the new input of the mux). The APB clock always runs; PLL2 / PLL3 /
 * I2S_CKIN are never selected or measured (UNSUPPORTED before this is called): 0. */
static uint32_t RCC_SpiSrcPresent(uint32_t src)
{
    uint32_t cr = RCC->CR;
    uint32_t ok;

    switch (src)
    {
    case (uint32_t)RCC_SPIKSRC_PLL1Q:
        ok = (((cr & RCC_CR_PLL1RDY) != 0U) && ((RCC->PLLCFGR & RCC_PLLCFGR_DIVQ1EN) != 0U)) ? 1U : 0U;
        break;
    case (uint32_t)RCC_SPIKSRC_PER:
        ok = RCC_PerSrcPresent(RCC_PerSel()); /* CKPERSEL = 11 (off): 0 */
        break;
    case (uint32_t)RCC_SPIKSRC_PCLK:
        ok = 1U;
        break;
    case (uint32_t)RCC_SPIKSRC_HSI:
        ok = (((cr & RCC_CR_HSION) != 0U) && ((cr & RCC_CR_HSIRDY) != 0U)) ? 1U : 0U;
        break;
    case (uint32_t)RCC_SPIKSRC_CSI:
        ok = (((cr & RCC_CR_CSION) != 0U) && ((cr & RCC_CR_CSIRDY) != 0U)) ? 1U : 0U;
        break;
    case (uint32_t)RCC_SPIKSRC_HSE:
        ok = (((cr & RCC_CR_HSEON) != 0U) && ((cr & RCC_CR_HSERDY) != 0U)) ? 1U : 0U;
        break;
    default: /* PLL2, PLL3, I2S_CKIN */
        ok = 0U;
        break;
    }
    return ok;
}

/* RM0433 Table 60 ceiling of the group for a VOS (SPI123 200 / 200 / 150 / 100, SPI45 / SPI6 125 / 100 / 75 / 50 MHz). */
static uint32_t ClkLim_SpiKernel(uint32_t grp, PWR_Vos vos)
{
    static const uint32_t lim[2][4] = {{CLK_MHZ(200U), CLK_MHZ(200U), CLK_MHZ(150U), CLK_MHZ(100U)},
                                       {CLK_MHZ(125U), CLK_MHZ(100U), CLK_MHZ(75U), CLK_MHZ(50U)}};
    return lim[(grp == 0U) ? 0U : 1U][(uint32_t)vos & 3U];
}

SPL_Status RCC_SetSpiKernelSource(RCC_SpiKernel grp, RCC_SpiKernelSrc src)
{
    uint32_t g = (uint32_t)grp;
    uint32_t s = (uint32_t)src;
    uint32_t code;
    uint32_t cur;
    uint32_t hsi_hz;
    volatile uint32_t *reg;
    uint32_t msk;
    uint32_t pos;
    PWR_VosStatus vs;
    SPL_Status st;

    SPL_REQUIRE(g < RCC_SPIKER_NGROUP, SPL_ERR_PARAM);
    SPL_REQUIRE(s < RCC_SPIKSRC_COUNT, SPL_ERR_PARAM);
    code = (uint32_t)rcc_spi_code[(g == 0U) ? 0U : 1U][(s < RCC_SPIKSRC_COUNT) ? s : 0U];
    SPL_REQUIRE(code != RCC_SPI_NOCODE, SPL_ERR_PARAM); /* not a source of this group */
    SPL_REQUIRE((s != (uint32_t)RCC_SPIKSRC_PLL2) && (s != (uint32_t)RCC_SPIKSRC_PLL3) &&
                    (s != (uint32_t)RCC_SPIKSRC_I2SCKIN),
                SPL_ERR_UNSUPPORTED); /* PLL2 / PLL3 not configured by the SPL; I2S_CKIN frequency unknown */
    if (RCC_SpiSel(g) == code)
    {
        return SPL_OK;
    }
    cur = RCC_SpiSrcOfCode(g, RCC_SpiSel(g));
    if (cur >= RCC_SPIKSRC_COUNT)
    {
        return SPL_ERR_HW; /* reserved code: kernel clock disabled, the mux cannot switch */
    }
    if (Spi_GroupRunning(g) != 0U)
    {
        return SPL_ERR_STATE; /* the kernel clock of a running SPI would change (RCC-70) */
    }
    /* Only the new input must run. RM0433 "Clock switches and gating" asks for both inputs; the SPL PLL1 configuration leaves
     * pll1_q_ck (the SPI123SEL reset code) off, and the H753 board switched away from it to per_ck (HW-126): the old input is
     * not checked (contract RCC-70). */
    SPL_REQUIRE(RCC_SpiSrcPresent(s) != 0U, SPL_ERR_STATE); /* new source not ready */
    if (((s == (uint32_t)RCC_SPIKSRC_HSI) || (cur == (uint32_t)RCC_SPIKSRC_HSI)) &&
        ((RCC->CR & RCC_CR_HSIDIVF) == 0U))
    {
        return SPL_BUSY; /* HSIDIV propagating */
    }
    if (s == (uint32_t)RCC_SPIKSRC_HSI)
    {
        st = PWR_GetVoltageScaling(&vs);
        if (st != SPL_OK)
        {
            return st;
        }
        if ((vs.vos_ready == 0U) || (vs.act_vos_ready == 0U))
        {
            return SPL_BUSY; /* VOS transition */
        }
        hsi_hz = RCC_HSI_HZ >> ((RCC->CR & RCC_CR_HSIDIV) >> RCC_CR_HSIDIV_Pos);
        SPL_REQUIRE(hsi_hz <= ClkLim_SpiKernel(g, vs.vos), SPL_ERR_STATE); /* RM0433 Table 60 */
    }
    if (g == 0U)
    {
        reg = &RCC->D2CCIP1R;
        msk = RCC_D2CCIP1R_SPI123SEL_Msk;
        pos = RCC_D2CCIP1R_SPI123SEL_Pos;
    }
    else if (g == 1U)
    {
        reg = &RCC->D2CCIP1R;
        msk = RCC_D2CCIP1R_SPI45SEL_Msk;
        pos = RCC_D2CCIP1R_SPI45SEL_Pos;
    }
    else
    {
        reg = &RCC->D3CCIPR;
        msk = RCC_D3CCIPR_SPI6SEL_Msk;
        pos = RCC_D3CCIPR_SPI6SEL_Pos;
    }
    *reg = (*reg & ~msk) | (code << pos); /* plain rw register: RMW keeps the other selectors */
    return (RCC_SpiSel(g) == code) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status RCC_GetSpiKernelSource(RCC_SpiKernel grp, RCC_SpiKernelSrc *src)
{
    uint32_t v;

    SPL_REQUIRE((uint32_t)grp < RCC_SPIKER_NGROUP, SPL_ERR_PARAM);
    SPL_REQUIRE(src != NULL, SPL_ERR_PARAM);
    v = RCC_SpiSrcOfCode((uint32_t)grp, RCC_SpiSel((uint32_t)grp));
    if (v >= RCC_SPIKSRC_COUNT)
    {
        return SPL_ERR_HW;
    }
    *src = (RCC_SpiKernelSrc)v;
    return SPL_OK;
}

SPL_Status RCC_GetSpiKernelClock(const SPI_TypeDef *instance, uint32_t hse_hz, uint32_t *hz)
{
    uint32_t g;
    uint32_t src;
    uint32_t v = 0U;
    uint32_t cr;
    RCC_Image r;
    RCC_ClocksTypeDef c;
    SPL_Status st;

    SPL_REQUIRE(hz != NULL, SPL_ERR_PARAM);
    if ((instance == SPI1) || (instance == SPI2) || (instance == SPI3))
    {
        g = 0U;
    }
    else if ((instance == SPI4) || (instance == SPI5))
    {
        g = 1U;
    }
    else if (instance == SPI6)
    {
        g = 2U;
    }
    else
    {
        return SPL_ERR_PARAM;
    }
    cr = RCC->CR;
    st = RCC_CheckHseHz(hse_hz, cr); /* every source (as RCCK-3) */
    if (st != SPL_OK)
    {
        return st;
    }
    src = RCC_SpiSrcOfCode(g, RCC_SpiSel(g));
    if (src >= RCC_SPIKSRC_COUNT)
    {
        return SPL_ERR_HW;
    }
    if ((src == (uint32_t)RCC_SPIKSRC_PLL2) || (src == (uint32_t)RCC_SPIKSRC_PLL3) ||
        (src == (uint32_t)RCC_SPIKSRC_I2SCKIN))
    {
        return SPL_ERR_UNSUPPORTED;
    }
    if (src == (uint32_t)RCC_SPIKSRC_PER)
    {
        return RCC_GetPerKernelClock(hse_hz, hz);
    }
    if (src == (uint32_t)RCC_SPIKSRC_PCLK)
    {
        st = RCC_GetClocks(hse_hz, &c);
        if (st != SPL_OK)
        {
            return st;
        }
        *hz = (g == 1U) ? c.pclk2_hz : c.pclk4_hz;
        return SPL_OK;
    }
    if (RCC_SpiSrcPresent(src) == 0U)
    {
        return SPL_ERR_STATE; /* the selected oscillator or the PLL1 Q output is not running */
    }
    if (src == (uint32_t)RCC_SPIKSRC_PLL1Q)
    {
        RCC_ReadImage(&r);
        return RCC_Pll1Sel(&r, hse_hz, 0U, 1U, hz);
    }
    if (src == (uint32_t)RCC_SPIKSRC_HSE)
    {
        if (hse_hz == 0U)
        {
            return SPL_ERR_STATE; /* the HSE frequency is not known */
        }
        *hz = hse_hz;
        return SPL_OK;
    }
    st = RCC_SourceHz((src == (uint32_t)RCC_SPIKSRC_HSI) ? 0U : 1U, cr, hse_hz, 1U, &v); /* HSI / CSI */
    if (st != SPL_OK)
    {
        return st;
    }
    *hz = v;
    return SPL_OK;
}

/* Q-020 1e / 1g (M460 e11c163c propagation): 1 when a running QUADSPI (QSPISEL = per_ck), FMC
 * (FMCSEL = per_ck) or SPI group (SPI123SEL = per_ck) takes its kernel clock from per_ck
 * (RM0433 8.7.19 / 8.7.20). The ADC is checked apart. */
static uint32_t RCC_PerCkUsers(void)
{
    uint32_t use = 0U;
    uint32_t g;

    if ((RCC_QspiSel() == (uint32_t)RCC_QSPISRC_PER) && (Quadspi_Running() != 0U))
    {
        use = 1U;
    }
    if ((RCC_FmcSel() == (uint32_t)RCC_FMCSRC_PER) && (Fmc_Running() != 0U))
    {
        use = 1U;
    }
    for (g = 0U; g < RCC_SPIKER_NGROUP; g++)
    {
        if ((RCC_SpiSrcOfCode(g, RCC_SpiSel(g)) == (uint32_t)RCC_SPIKSRC_PER) &&
            (Spi_GroupRunning(g) != 0U))
        {
            use = 1U;
        }
    }
    return use;
}

/* Q-020 1e: 1 when the oscillator (persrc = its CKPERSEL code, spisrc = its RCC_SpiKernelSrc)
 * clocks a running QUADSPI / FMC / SPI123 through per_ck, or a running SPI45 / SPI6 directly
 * (SPI45SEL / SPI6SEL = HSI / CSI / HSE, RM0433 8.7.20 / 8.7.22). */
static uint32_t RCC_OscKerUses(uint32_t persrc, uint32_t spisrc)
{
    uint32_t use = ((RCC_PerSel() == persrc) && (RCC_PerCkUsers() != 0U)) ? 1U : 0U;
    uint32_t g;

    for (g = 0U; g < RCC_SPIKER_NGROUP; g++)
    {
        if ((RCC_SpiSrcOfCode(g, RCC_SpiSel(g)) == spisrc) && (Spi_GroupRunning(g) != 0U))
        {
            use = 1U;
        }
    }
    return use;
}

/* Q-020 1f (M460 e11c163c propagation): 1 when pll1_q_ck is the kernel clock of a running SDMMC
 * (SDMMCSEL, both instances), QUADSPI (QSPISEL), FMC (FMCSEL), USB OTG core (USBSEL) or SPI group
 * SPI1/2/3 (SPI123SEL = pll1_q_ck, its reset code); RM0433 8.7.19 / 8.7.20 / 8.7.21. FDCAN and
 * HRTIM are checked apart. */
static uint32_t RCC_Pll1qUsers(void)
{
    uint32_t use = 0U;

    if ((RCC_SdmmcSel() == (uint32_t)RCC_SDMMCSRC_PLL1Q) &&
        ((Sdmmc1_Running() != 0U) || (Sdmmc2_Running() != 0U)))
    {
        use = 1U;
    }
    if ((RCC_QspiSel() == (uint32_t)RCC_QSPISRC_PLL1Q) && (Quadspi_Running() != 0U))
    {
        use = 1U;
    }
    if ((RCC_FmcSel() == (uint32_t)RCC_FMCSRC_PLL1Q) && (Fmc_Running() != 0U))
    {
        use = 1U;
    }
    if ((RCC_UsbSel() == (uint32_t)RCC_USBSRC_PLL1Q) && (Usb_Running() != 0U))
    {
        use = 1U;
    }
    if ((RCC_SpiSrcOfCode(0U, RCC_SpiSel(0U)) == (uint32_t)RCC_SPIKSRC_PLL1Q) &&
        (Spi_GroupRunning(0U) != 0U))
    {
        use = 1U;
    }
    return use;
}

/* Q-020 1h (M460 e11c163c propagation): 1 when hsi48_ck is the kernel clock of a running USB OTG
 * core (USBSEL = HSI48, RM0433 8.7.21). */
static uint32_t RCC_Hsi48Users(void)
{
    return ((RCC_UsbSel() == (uint32_t)RCC_USBSRC_HSI48) && (Usb_Running() != 0U)) ? 1U : 0U;
}
