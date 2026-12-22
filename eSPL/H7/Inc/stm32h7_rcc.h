#ifndef STM32H7_RCC_H
#define STM32H7_RCC_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* Reset and clock control (RM0433 Rev 9 section 8; Docs/v0.2_RCC_CONTRACT.md).
 *
 * No waits: oscillator, HSIDIV, PLL1 and SYSCLK changes are start + poll. hse_hz is the HSE
 * frequency the caller declares (0 = unknown -> SPL_ERR_STATE where HSE is needed; otherwise
 * 4..48 MHz crystal, 4..50 MHz bypass, DS12110 Tables 131 / 129).
 *
 * Delay and VOS rule: an API that raises sys_ck, the CPU, AXI/AHB or an APB clock returns
 * SPL_ERR_STATE without writing when the supply is not configured, when VOS (DS12110 Table 112 /
 * Table 137) or FLASH LATENCY/WRHIGHFREQ (RM0433 Table 17) is not enough, and SPL_BUSY during a
 * VOS transition. It never raises VOS or latency itself.
 * The rule (and the FLASH_SetLatency / PWR_StartVoltageScaling lowering checks) judges the exact clocks: they are
 * rounded up there, RCC_GetClocks rounds down (2026-12-21, M460-015 propagation).
 *
 * CSS race (RCC_CR read-modify-write): with HSECSSON = 1 an HSE failure between the read and the
 * write is only detected when HSE drives SYSCLK (SWS forced to HSI -> SPL_ERR_HW). Otherwise the
 * stale HSEON/PLL1ON may be written back. Caller duty: the CSS NMI handler calls
 * RCC_ClearHseCssFlag and records the event in application state; the application checks that
 * record after each clock configuration sequence (contract section CSS race, RCC-A8).
 *
 * Not in v0.2: PLL2/PLL3, PLL1 Q/R outputs, fractional N, kernel clock selection, MCO, RTC clock
 * selection, LSE CSS, reset flags.
 *
 * v0.3 (Docs/v0.3_RCC_KERNEL_CONTRACT.md): USART / UART / LPUART kernel clock selectors (RCCK-1..3)
 * and two rules on v0.2 APIs. RCCK-4: RCC_StopOsc(HSI / CSI / LSE) -> SPL_ERR_STATE while a USART
 * selector uses that oscillator and a member of the group has its bus clock on. RCCK-5 (user
 * decision 2026-11-12): RCC_SetHsiDiv, RCC_SetSysclkSource, RCC_SetD1Prescalers,
 * RCC_SetD2Prescalers, RCC_SetD3Prescaler (and PWR_StartVoltageScaling when lowering) return
 * SPL_ERR_STATE without writing when they would change the kernel clock of a running USART group
 * (bus clock on and CR1.UE = 1): disable the USART first, then re-init its BRR. These APIs read
 * USARTx->CR1 (never write it).
 *
 * v0.5 clock protection (every SPL_CHECK_LEVEL, plain SPL_ERR_STATE without a write): U-16
 * (provisional): RCC_SetSysclkSource, RCC_SetD1Prescalers, RCC_SetD2Prescalers and
 * RCC_SetD3Prescaler refuse while a running timer would see its clock change: TIM2..7 / TIM12..14
 * with CEN, TIM1 / 8 / 15 / 16 / 17 with MOE, an LPTIM whose kernel clock is PCLK with ENABLE (only
 * with the bus clock on). The changed divider decides the bus: CPRE or HPRE all, D2PPRE1 APB1 (and
 * LPTIM1), D2PPRE2 APB2, D3PPRE LPTIM2..5. U-3 (approved): a running HRTIM (HRTIMEN and some TxCEN
 * or OENR bit) also refuses RCC_SetSysclkSource, a CPRE change, a HPRE or D2PPRE2 change while
 * HRTIMSEL = 0, RCC_EnablePll1, RCC_DisablePll1 (PLL1 on),
 * RCC_DisablePeriphClock(RCC_PERIPH_HRTIM), RCC_AssertPeriphReset(RCC_PERIPH_HRTIM) and
 * PWR_StartVoltageScaling. RCC_SetHsiDiv and the other PLL / oscillator calls are not covered. */

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum
{
    RCC_OSC_HSI = 0U,
    RCC_OSC_CSI = 1U,
    RCC_OSC_HSI48 = 2U,
    RCC_OSC_HSE = 3U,
    RCC_OSC_LSI = 4U,
    RCC_OSC_LSE = 5U
} RCC_Osc;

/* RCC_BDCR.LSEDRV (RM0433 8.7.26). ES0392 2.2.15 (Y/W only) does not apply. */
typedef enum
{
    RCC_LSEDRV_LOW = 0U,
    RCC_LSEDRV_MEDLOW = 1U,
    RCC_LSEDRV_MEDHIGH = 2U,
    RCC_LSEDRV_HIGH = 3U
} RCC_LseDrive;

typedef enum
{
    RCC_PLLSRC_HSI = 0U,
    RCC_PLLSRC_CSI = 1U,
    RCC_PLLSRC_HSE = 2U
} RCC_PllSrc;

/* Integer mode only; Q and R outputs stay disabled in v0.2. m 1..63, n 4..512, p even 2..128. */
typedef struct
{
    RCC_PllSrc src;
    uint32_t m;
    uint32_t n;
    uint32_t p;
} RCC_Pll1Config;

typedef enum
{
    RCC_SYSCLK_HSI = 0U,
    RCC_SYSCLK_CSI = 1U,
    RCC_SYSCLK_HSE = 2U,
    RCC_SYSCLK_PLL1P = 3U
} RCC_SysclkSrc;

typedef struct
{
    uint32_t sysclk_hz;
    uint32_t cpu_hz;
    uint32_t hclk_hz; /* = AXI clock (rcc_aclk) */
    uint32_t pclk1_hz;
    uint32_t pclk2_hz;
    uint32_t pclk3_hz;
    uint32_t pclk4_hz;
    uint32_t tim_apb1_hz;
    uint32_t tim_apb2_hz;
    uint32_t pll1_p_hz; /* 0 when PLL1ON = 0 */
} RCC_ClocksTypeDef;

typedef enum
{
    RCC_BUS_AHB1 = 0U,
    RCC_BUS_AHB2 = 1U,
    RCC_BUS_AHB3 = 2U,
    RCC_BUS_AHB4 = 3U,
    RCC_BUS_APB1L = 4U,
    RCC_BUS_APB1H = 5U,
    RCC_BUS_APB2 = 6U,
    RCC_BUS_APB3 = 7U,
    RCC_BUS_APB4 = 8U
} RCC_Bus;

/* Peripheral identifier: bus in bits 15:8, CMSIS bit position in bits 7:0. */
typedef uint32_t RCC_PeriphId;
#define RCC_PERIPH_ID(bus, pos) ((((uint32_t)(bus)) << 8U) | ((uint32_t)(pos)))
#define RCC_PERIPH_DMA1 RCC_PERIPH_ID(RCC_BUS_AHB1, RCC_AHB1ENR_DMA1EN_Pos)
#define RCC_PERIPH_DMA2 RCC_PERIPH_ID(RCC_BUS_AHB1, RCC_AHB1ENR_DMA2EN_Pos)
#define RCC_PERIPH_ADC12 RCC_PERIPH_ID(RCC_BUS_AHB1, RCC_AHB1ENR_ADC12EN_Pos)
#define RCC_PERIPH_ETH1MAC RCC_PERIPH_ID(RCC_BUS_AHB1, RCC_AHB1ENR_ETH1MACEN_Pos)
#define RCC_PERIPH_ETH1TX RCC_PERIPH_ID(RCC_BUS_AHB1, RCC_AHB1ENR_ETH1TXEN_Pos)
#define RCC_PERIPH_ETH1RX RCC_PERIPH_ID(RCC_BUS_AHB1, RCC_AHB1ENR_ETH1RXEN_Pos)
#define RCC_PERIPH_USB1OTGHS RCC_PERIPH_ID(RCC_BUS_AHB1, RCC_AHB1ENR_USB1OTGHSEN_Pos)
#define RCC_PERIPH_USB1OTGHSULPI RCC_PERIPH_ID(RCC_BUS_AHB1, RCC_AHB1ENR_USB1OTGHSULPIEN_Pos)
#define RCC_PERIPH_USB2OTGFS RCC_PERIPH_ID(RCC_BUS_AHB1, RCC_AHB1ENR_USB2OTGFSEN_Pos)
#define RCC_PERIPH_USB2OTGFSULPI RCC_PERIPH_ID(RCC_BUS_AHB1, RCC_AHB1ENR_USB2OTGFSULPIEN_Pos)
#define RCC_PERIPH_DCMI RCC_PERIPH_ID(RCC_BUS_AHB2, RCC_AHB2ENR_DCMIEN_Pos)
#define RCC_PERIPH_RNG RCC_PERIPH_ID(RCC_BUS_AHB2, RCC_AHB2ENR_RNGEN_Pos)
#define RCC_PERIPH_SDMMC2 RCC_PERIPH_ID(RCC_BUS_AHB2, RCC_AHB2ENR_SDMMC2EN_Pos)
#define RCC_PERIPH_SRAM1 RCC_PERIPH_ID(RCC_BUS_AHB2, RCC_AHB2ENR_SRAM1EN_Pos)
#define RCC_PERIPH_SRAM2 RCC_PERIPH_ID(RCC_BUS_AHB2, RCC_AHB2ENR_SRAM2EN_Pos)
#define RCC_PERIPH_SRAM3 RCC_PERIPH_ID(RCC_BUS_AHB2, RCC_AHB2ENR_SRAM3EN_Pos)
#define RCC_PERIPH_MDMA RCC_PERIPH_ID(RCC_BUS_AHB3, RCC_AHB3ENR_MDMAEN_Pos)
#define RCC_PERIPH_DMA2D RCC_PERIPH_ID(RCC_BUS_AHB3, RCC_AHB3ENR_DMA2DEN_Pos)
#define RCC_PERIPH_JPGDEC RCC_PERIPH_ID(RCC_BUS_AHB3, RCC_AHB3ENR_JPGDECEN_Pos)
#define RCC_PERIPH_FMC RCC_PERIPH_ID(RCC_BUS_AHB3, RCC_AHB3ENR_FMCEN_Pos)
#define RCC_PERIPH_QSPI RCC_PERIPH_ID(RCC_BUS_AHB3, RCC_AHB3ENR_QSPIEN_Pos)
#define RCC_PERIPH_SDMMC1 RCC_PERIPH_ID(RCC_BUS_AHB3, RCC_AHB3ENR_SDMMC1EN_Pos)
#define RCC_PERIPH_GPIOA RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_GPIOAEN_Pos)
#define RCC_PERIPH_GPIOB RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_GPIOBEN_Pos)
#define RCC_PERIPH_GPIOC RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_GPIOCEN_Pos)
#define RCC_PERIPH_GPIOD RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_GPIODEN_Pos)
#define RCC_PERIPH_GPIOE RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_GPIOEEN_Pos)
#define RCC_PERIPH_GPIOF RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_GPIOFEN_Pos)
#define RCC_PERIPH_GPIOG RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_GPIOGEN_Pos)
#define RCC_PERIPH_GPIOH RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_GPIOHEN_Pos)
#define RCC_PERIPH_GPIOI RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_GPIOIEN_Pos)
#define RCC_PERIPH_GPIOJ RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_GPIOJEN_Pos)
#define RCC_PERIPH_GPIOK RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_GPIOKEN_Pos)
#define RCC_PERIPH_CRC RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_CRCEN_Pos)
#define RCC_PERIPH_BDMA RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_BDMAEN_Pos)
#define RCC_PERIPH_ADC3 RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_ADC3EN_Pos)
#define RCC_PERIPH_HSEM RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_HSEMEN_Pos)
#define RCC_PERIPH_BKPRAM RCC_PERIPH_ID(RCC_BUS_AHB4, RCC_AHB4ENR_BKPRAMEN_Pos)
#define RCC_PERIPH_TIM2 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_TIM2EN_Pos)
#define RCC_PERIPH_TIM3 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_TIM3EN_Pos)
#define RCC_PERIPH_TIM4 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_TIM4EN_Pos)
#define RCC_PERIPH_TIM5 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_TIM5EN_Pos)
#define RCC_PERIPH_TIM6 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_TIM6EN_Pos)
#define RCC_PERIPH_TIM7 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_TIM7EN_Pos)
#define RCC_PERIPH_TIM12 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_TIM12EN_Pos)
#define RCC_PERIPH_TIM13 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_TIM13EN_Pos)
#define RCC_PERIPH_TIM14 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_TIM14EN_Pos)
#define RCC_PERIPH_LPTIM1 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_LPTIM1EN_Pos)
#define RCC_PERIPH_SPI2 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_SPI2EN_Pos)
#define RCC_PERIPH_SPI3 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_SPI3EN_Pos)
#define RCC_PERIPH_SPDIFRX RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_SPDIFRXEN_Pos)
#define RCC_PERIPH_USART2 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_USART2EN_Pos)
#define RCC_PERIPH_USART3 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_USART3EN_Pos)
#define RCC_PERIPH_UART4 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_UART4EN_Pos)
#define RCC_PERIPH_UART5 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_UART5EN_Pos)
#define RCC_PERIPH_I2C1 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_I2C1EN_Pos)
#define RCC_PERIPH_I2C2 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_I2C2EN_Pos)
#define RCC_PERIPH_I2C3 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_I2C3EN_Pos)
#define RCC_PERIPH_CEC RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_CECEN_Pos)
#define RCC_PERIPH_DAC12 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_DAC12EN_Pos)
#define RCC_PERIPH_UART7 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_UART7EN_Pos)
#define RCC_PERIPH_UART8 RCC_PERIPH_ID(RCC_BUS_APB1L, RCC_APB1LENR_UART8EN_Pos)
#define RCC_PERIPH_CRS RCC_PERIPH_ID(RCC_BUS_APB1H, RCC_APB1HENR_CRSEN_Pos)
#define RCC_PERIPH_SWPMI RCC_PERIPH_ID(RCC_BUS_APB1H, RCC_APB1HENR_SWPMIEN_Pos)
#define RCC_PERIPH_OPAMP RCC_PERIPH_ID(RCC_BUS_APB1H, RCC_APB1HENR_OPAMPEN_Pos)
#define RCC_PERIPH_MDIOS RCC_PERIPH_ID(RCC_BUS_APB1H, RCC_APB1HENR_MDIOSEN_Pos)
#define RCC_PERIPH_FDCAN RCC_PERIPH_ID(RCC_BUS_APB1H, RCC_APB1HENR_FDCANEN_Pos)
#define RCC_PERIPH_TIM1 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_TIM1EN_Pos)
#define RCC_PERIPH_TIM8 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_TIM8EN_Pos)
#define RCC_PERIPH_USART1 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_USART1EN_Pos)
#define RCC_PERIPH_USART6 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_USART6EN_Pos)
#define RCC_PERIPH_SPI1 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_SPI1EN_Pos)
#define RCC_PERIPH_SPI4 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_SPI4EN_Pos)
#define RCC_PERIPH_TIM15 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_TIM15EN_Pos)
#define RCC_PERIPH_TIM16 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_TIM16EN_Pos)
#define RCC_PERIPH_TIM17 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_TIM17EN_Pos)
#define RCC_PERIPH_SPI5 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_SPI5EN_Pos)
#define RCC_PERIPH_SAI1 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_SAI1EN_Pos)
#define RCC_PERIPH_SAI2 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_SAI2EN_Pos)
#define RCC_PERIPH_SAI3 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_SAI3EN_Pos)
#define RCC_PERIPH_DFSDM1 RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_DFSDM1EN_Pos)
#define RCC_PERIPH_HRTIM RCC_PERIPH_ID(RCC_BUS_APB2, RCC_APB2ENR_HRTIMEN_Pos)
#define RCC_PERIPH_LTDC RCC_PERIPH_ID(RCC_BUS_APB3, RCC_APB3ENR_LTDCEN_Pos)
#define RCC_PERIPH_WWDG1 RCC_PERIPH_ID(RCC_BUS_APB3, RCC_APB3ENR_WWDG1EN_Pos)
#define RCC_PERIPH_SYSCFG RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_SYSCFGEN_Pos)
#define RCC_PERIPH_LPUART1 RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_LPUART1EN_Pos)
#define RCC_PERIPH_SPI6 RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_SPI6EN_Pos)
#define RCC_PERIPH_I2C4 RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_I2C4EN_Pos)
#define RCC_PERIPH_LPTIM2 RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_LPTIM2EN_Pos)
#define RCC_PERIPH_LPTIM3 RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_LPTIM3EN_Pos)
#define RCC_PERIPH_LPTIM4 RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_LPTIM4EN_Pos)
#define RCC_PERIPH_LPTIM5 RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_LPTIM5EN_Pos)
#define RCC_PERIPH_COMP12 RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_COMP12EN_Pos)
#define RCC_PERIPH_VREF RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_VREFEN_Pos)
#define RCC_PERIPH_RTCAPB RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_RTCAPBEN_Pos)
#define RCC_PERIPH_SAI4 RCC_PERIPH_ID(RCC_BUS_APB4, RCC_APB4ENR_SAI4EN_Pos)

/* Level: PARAM[r] STATE[F] HW[r] */
SPL_Status RCC_StartOsc(RCC_Osc osc);
/* RCC_StopOsc(RCC_OSC_HSI48) refuses (STATE) while hsi48_ck is the kernel clock of a running RNG
 * (RNGSEL = HSI48, the reset selection; CCL-2 CLK-09, FULL only) or of a running USB OTG core
 * (USBSEL = HSI48; every level, plain if) and while the CRS counter is enabled (CRS bus clock on
 * and CRS_CR.CEN; FULL only) (Q-020 1h, header note corrected 2026-12-22: it said "not refused").
 * At FAST the RNG and CRS checks are compiled out: the RNG stops (with clock error detection off
 * RNG_TryRead returns SPL_WOULD_BLOCK forever, OPEN-RNG-B2) and the CRS loses its clock.
 * Q-020 1i: after the clear RCC_StopOsc(HSI / CSI / HSE / HSI48) and RCC_DisablePll1 read the ON
 * bit back, RCC_StopOsc(LSE) the BDCR.LSEON bit: a bit the hardware kept (the clock is the SYSCLK
 * or a PLL source, RM0433 8.7.2; backup domain write-protected) is SPL_ERR_HW, every level.
 * RCC_StopOsc(RCC_OSC_LSI) returns SPL_OK although the hardware keeps LSI on while an IWDG runs
 * (RM0433 8.5, hardware or software mode): the IWDG has no status register, so the driver cannot
 * see it (OPEN-WDG-B4). */
/* Q-020 1e (every level, plain SPL_ERR_STATE without a write): RCC_StopOsc(HSI / CSI / HSE) also
 * refuses while the oscillator clocks a running QUADSPI, FMC or SPI1/2/3 through per_ck (QSPISEL /
 * FMCSEL / SPI123SEL = per_ck and CKPERSEL = that oscillator) or a running SPI4/5 / SPI6 directly
 * (SPI45SEL / SPI6SEL = HSI / CSI / HSE). */
/* Level: PARAM[r] STATE[F,r] HW[r] */
SPL_Status RCC_StopOsc(RCC_Osc osc);
/* Level: PARAM[F,r] */
SPL_Status RCC_GetOscReady(RCC_Osc osc, uint32_t *ready);
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status RCC_SetHseBypass(uint32_t bypass);

/* LSE caller duties: ERRATA ES0392 2.2.31 (bypass + VBAT: VLSE_ext < min(VBOR0, VBAT)), 2.2.30
 * (LQFP: keep PC13 static while LSE runs), 2.2.25 (LSECSSD may be set by ESD; cleared only by a
 * backup domain reset). Only byte 0 of RCC_BDCR is written (RTCSEL is write-once, RCC-A7). */
/* Level: PARAM[F] STATE[F] */
SPL_Status RCC_SetLseConfig(uint32_t bypass, RCC_LseDrive drive);

/* Level: PARAM[F,r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RCC_SetHsiDiv(uint32_t div, uint32_t hse_hz);
/* Level: PARAM[F] */
SPL_Status RCC_GetHsiDivReady(uint32_t *ready);

/* Revision dependent (HW-002, rev V layout): status of DBGMCU_CheckRevision forwarded. */
/* Level: PARAM[F] */
SPL_Status RCC_SetHsiTrim(uint32_t trim);
/* Level: PARAM[F] */
SPL_Status RCC_GetHsiCalibration(uint32_t *cal, uint32_t *trim);
/* Level: PARAM[F] */
SPL_Status RCC_SetCsiTrim(uint32_t trim);
/* Level: PARAM[F] */
SPL_Status RCC_GetCsiCalibration(uint32_t *cal, uint32_t *trim);

/* ERRATA ES0392 2.2.21: P > 400 MHz on REV_ID 0x2007 -> SPL_ERR_UNSUPPORTED. P above the limit of
 * the current VOS -> SPL_ERR_STATE (raise VOS first). */
/* Level: PARAM[F] STATE[F] UNSUPPORTED[r] HW[r] BUSY[r] */
SPL_Status RCC_ConfigPll1(const RCC_Pll1Config *cfg, uint32_t hse_hz);
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[r] HW[r] BUSY[r] */
SPL_Status RCC_EnablePll1(uint32_t hse_hz);
/* STATE, every level, while PLL1 is on and pll1_q_ck is the kernel clock of a running FDCAN, SDMMC,
 * QUADSPI, FMC, USB OTG core or SPI1/2/3 (Q-020 1f). */
/* Level: STATE[F,r] HW[r] */
SPL_Status RCC_DisablePll1(void);
/* Level: PARAM[F] */
SPL_Status RCC_GetPll1Ready(uint32_t *ready);

/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RCC_SetSysclkSource(RCC_SysclkSrc src, uint32_t hse_hz);
/* Level: PARAM[F] HW[r] */
SPL_Status RCC_GetSysclkSource(RCC_SysclkSrc *src);

/* Dividers: cpre/hpre in {1,2,4,8,16,64,128,256,512}, ppre in {1,2,4,8,16}. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RCC_SetD1Prescalers(uint32_t cpre_div, uint32_t hpre_div, uint32_t ppre3_div,
                               uint32_t hse_hz);
/* Level: PARAM[F,r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RCC_SetD2Prescalers(uint32_t ppre1_div, uint32_t ppre2_div, uint32_t hse_hz);
/* Level: PARAM[F,r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RCC_SetD3Prescaler(uint32_t ppre4_div, uint32_t hse_hz);

/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RCC_GetClocks(uint32_t hse_hz, RCC_ClocksTypeDef *c);

/* Caller duties: do not gate D2 SRAM1..3 or GPIO clocks in use; DS12110 Table 112 note 6 (VOS3:
 * fPCLK <= 50 MHz with a peripheral enabled; reset gives 64 MHz); ES0392 2.2.24: keep BKPRAMEN = 1
 * when tamper is used. */
/* Level: PARAM[F] STATE[r] */
SPL_Status RCC_EnablePeriphClock(RCC_PeriphId id);
/* Level: PARAM[F] STATE[F,r] */
SPL_Status RCC_DisablePeriphClock(RCC_PeriphId id);
/* Level: PARAM[F] */
SPL_Status RCC_GetPeriphClock(RCC_PeriphId id, uint32_t *enabled);
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[F] */
SPL_Status RCC_AssertPeriphReset(RCC_PeriphId id);
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] */
SPL_Status RCC_ReleasePeriphReset(RCC_PeriphId id);

/* v0.4B RCC-22 / RCC-23 change (decision D-5 provisional): WWDG1EN is rs (set only, cleared by a
 * system reset only, RM0433 8.7.44). RCC_EnablePeriphClock(RCC_PERIPH_WWDG1) returns SPL_ERR_STATE
 * while RCC_GCR.WW1RSC = 0 (every level; call RCC_SetWwdgResetScope first) and is Irreversible
 * until a system reset; RCC_DisablePeriphClock(RCC_PERIPH_WWDG1) returns SPL_ERR_STATE (the bit
 * cannot be cleared; at FAST the call is accepted, the bit stays set). */

/* Reset cause flags of RCC_RSR (RM0433 8.7.39; RMVF, bit 16, is not a flag). */
#define RCC_RESET_FLAGS_ALL                                                                        \
    (RCC_RSR_LPWRRSTF | RCC_RSR_WWDG1RSTF | RCC_RSR_IWDG1RSTF | RCC_RSR_SFTRSTF |                  \
     RCC_RSR_PORRSTF | RCC_RSR_PINRSTF | RCC_RSR_BORRSTF | RCC_RSR_D2RSTF | RCC_RSR_D1RSTF |       \
     RCC_RSR_CPURSTF)

/* RCC-30: RCC_GCR = WW1RSC, then reads it back (HW: bit still 0). Irreversible until a system
 * reset; idempotent. Call before RCC_EnablePeriphClock(RCC_PERIPH_WWDG1) (ES0392 2.2.1: a watchdog
 * reset limited to the CPU can lock the AXI domain). */
/* Level: HW[r] */
SPL_Status RCC_SetWwdgResetScope(void);
/* RCC-31: *flags = RCC_RSR & RCC_RESET_FLAGS_ALL (raw, cumulative, RMVF masked; written on OK
 * only). PINRSTF alone does not mean the NRST pin: check IWDG1RSTF, WWDG1RSTF, SFTRSTF, PORRSTF,
 * BORRSTF, LPWRRSTF first (RM0433 Table 56). ES0392 2.2.23: a missing WWDG1RSTF does not rule out a
 * WWDG reset with VDD < 2.7 V at VOS0 / VOS1. Read the flags before RCC_ClearResetFlags;
 * ES0392 2.2.32 / 2.2.33 need BORRSTF read before it is cleared. PARAM: NULL. */
/* Level: PARAM[F] */
SPL_Status RCC_GetResetFlags(uint32_t *flags);
/* RCC-32: RCC_RSR = RMVF, RCC_RSR = 0, then reads RSR back (the last access, METHOD 1.7): HW when a
 * reset flag is still set (RMVF may need time to act, OPEN-10 / HW-054: a repeated call clears
 * again). Clears BORRSTF as well: read the flags first. Recovery: repeat the call. */
/* Level: HW[r] */
SPL_Status RCC_ClearResetFlags(void);

/* ---- v0.3: USART / UART / LPUART kernel clock (RCCK-1..3) ----
 * Selector groups (RM0433 8.7.21 / 8.7.22): USART16 = USART1, USART6 (D2CCIP2R USART16SEL);
 * USART234578 = USART2/3, UART4/5/7/8 (D2CCIP2R USART234578SEL, CMSIS name USART28SEL);
 * LPUART1 (D3CCIPR LPUART1SEL). Source codes are the field encodings. */
typedef enum
{
    RCC_UKER_USART16 = 0U,
    RCC_UKER_USART234578 = 1U,
    RCC_UKER_LPUART1 = 2U
} RCC_UsartKernel;

typedef enum
{
    RCC_UKSRC_PCLK = 0U,  /* rcc_pclk2 / rcc_pclk1 / rcc_pclk4 */
    RCC_UKSRC_PLL2Q = 1U, /* not selectable in v0.3 (SPL_ERR_UNSUPPORTED) */
    RCC_UKSRC_PLL3Q = 2U, /* not selectable in v0.3 (SPL_ERR_UNSUPPORTED) */
    RCC_UKSRC_HSI = 3U,   /* hsi_ker_ck = 64 MHz >> HSIDIV */
    RCC_UKSRC_CSI = 4U,   /* csi_ker_ck = 4 MHz */
    RCC_UKSRC_LSE = 5U    /* lse_ck = 32768 Hz */
} RCC_UsartKernelSrc;

/* RCCK-1. Check order: PARAM, UNSUPPORTED (PLL2Q/PLL3Q), same source -> OK, ERR_HW (current code
 * reserved), STATE (a clocked member has UE = 1; new or old source not ready), BUSY (HSIDIVF = 0,
 * VOS transition), STATE (new source above RM0433 Table 60 for the current VOS). Read-back
 * mismatch after the write -> SPL_ERR_HW. RM allows on-the-fly switching; the UE = 0 rule is a
 * deliberate stricter choice (contract K-3). */
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] HW[r] BUSY[r] */
SPL_Status RCC_SetUsartKernelSource(RCC_UsartKernel grp, RCC_UsartKernelSrc src);
/* RCCK-2. Reserved code 110/111 -> SPL_ERR_HW. */
/* Level: PARAM[F] HW[r] */
SPL_Status RCC_GetUsartKernelSource(RCC_UsartKernel grp, RCC_UsartKernelSrc *src);
/* RCCK-3. Kernel clock of a USART/UART/LPUART instance (value for USART_InitExTypeDef.kernel_hz).
 * Same name and signature as G0/G4, different behaviour: source off / not ready -> STATE, HSIDIVF
 * = 0 -> BUSY, PLL2Q/PLL3Q -> UNSUPPORTED, reserved code -> ERR_HW; PCLK forwards RCC_GetClocks. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RCC_GetUsartKernelClock(const USART_TypeDef *instance, uint32_t hse_hz,
                                   uint32_t *kernel_hz);

/* ---- v0.4B: RNG kernel clock (RCC-33..35, decision UD-1 provisional) ----
 * RCC_D2CCIP2R.RNGSEL (RM0433 8.7.21). Source codes are the field encodings. Only HSI48 is
 * selectable: PLL1Q (the SPL does not configure the PLL1 Q output), LSE and LSI (with the RNG clock
 * error detection on, fRNG must be above HCLK / 32, which a 32 kHz clock does not meet above about
 * 1.05 MHz HCLK) return SPL_ERR_UNSUPPORTED. The RM text names code 00 "hsi8_ck" while the clock
 * tree and Table 60 name hsi48_ck (HW-068); HSI48 is assumed. Provisional user decision UD-1. */
typedef enum
{
    RCC_RNGSRC_HSI48 = 0U, /* hsi48_ck, 48 MHz (RCC_StartOsc(RCC_OSC_HSI48) first) */
    RCC_RNGSRC_PLL1Q = 1U, /* not selectable (SPL_ERR_UNSUPPORTED) */
    RCC_RNGSRC_LSE = 2U,   /* not selectable (SPL_ERR_UNSUPPORTED) */
    RCC_RNGSRC_LSI = 3U    /* not selectable (SPL_ERR_UNSUPPORTED) */
} RCC_RngKernelSrc;

/* RCC-33. Check order: PARAM (src > 3), UNSUPPORTED (not HSI48), same source -> OK (no write),
 * STATE (the RNG is clocked and RNGEN = 1: stricter than the RM, which allows switching on the fly;
 * new source HSI48 not on / not ready; old source absent: the mux would not switch, both inputs
 * must run, RM0433 "Clock switches and gating"). The write is a read-modify-write of RNGSEL only
 * (the other selectors of D2CCIP2R are kept); a read-back mismatch is SPL_ERR_HW. No Table 60 limit
 * check: HSI48 is far below the RNG limits. */
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] HW[r] */
SPL_Status RCC_SetRngKernelSource(RCC_RngKernelSrc src);
/* RCC-34. *src = RNGSEL (all four codes are valid). PARAM: NULL src. */
/* Level: PARAM[F] */
SPL_Status RCC_GetRngKernelSource(RCC_RngKernelSrc *src);
/* RCC-35. *hz = RNG kernel clock: 48 MHz (nominal, DS12110 HSI48) for RNGSEL = HSI48. STATE:
 * HSI48 off / not ready. UNSUPPORTED: RNGSEL = PLL1Q / LSE / LSI. PARAM: NULL hz. */
/* Level: PARAM[F] STATE[r] UNSUPPORTED[r] */
SPL_Status RCC_GetRngKernelClock(uint32_t *hz);

/* RCC-47. FDCAN kernel clock selector (RCC_D2CCIP1R.FDCANSEL: 00 HSE, 01 PLL1_Q, 10 PLL2_Q, 11 off;
 * HW-173). Check order: PARAM (src > 2), UNSUPPORTED (PLL2_Q: the SPL does not configure PLL2, U-6), same
 * source -> OK (no write), STATE (a running FDCAN: FDCANEN = 1 and CCCR.INIT = 0 on an instance, every
 * level; the new or the old source not ready: both mux inputs must run, RM0433 "Clock switches and
 * gating"), HW (the selector holds the reserved code 3 / a read-back mismatch). RMW of FDCANSEL only. After
 * a change the caller rewrites CcuInit and the bit timing (the time quantum clock changed). */
typedef enum
{
    RCC_FDCANSRC_HSE = 0U,
    RCC_FDCANSRC_PLL1Q = 1U,
    RCC_FDCANSRC_PLL2Q = 2U /* not selectable (SPL_ERR_UNSUPPORTED) */
} RCC_FdcanKernelSrc;

/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[F] HW[r] */
SPL_Status RCC_SetFdcanKernelSource(RCC_FdcanKernelSrc src);
/* RCC-48. *hz = the FDCAN kernel clock (fdcan_ker_ck): hse_hz for HSE (STATE: HSE not ready; PARAM: hse_hz
 * 0 or outside 4..48 / 50 MHz), the PLL1_Q output for PLL1_Q (integer mode; STATE: PLL1 not ready or Q
 * output off). STATE: FDCANSEL = 3 (off). UNSUPPORTED: PLL2_Q. PARAM: NULL hz. The FDCAN time quantum
 * clock is this value divided by the CCU divider (FDCAN_CcuClock). */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[r] BUSY[r] */
SPL_Status RCC_GetFdcanKernelClock(uint32_t hse_hz, uint32_t *hz);

/* RCC-49. ADC kernel clock selector (RCC_D3CCIPR.ADCSEL: 00 pll2_p, 01 pll3_r, 10 per_ck, 11 off; one selector for ADC1,
 * ADC2 and ADC3). Check order: PARAM (src > 2), UNSUPPORTED (pll2_p, pll3_r: the SPL does not configure PLL2 / PLL3,
 * U-6), same source -> OK (no write), HW (the selector holds the reserved code 3), STATE (a running ADC: bus clock on
 * and ADC_CR.ADEN = 1 on any ADC; per_ck not present: its CKPERSEL source is not ready), then the RMW of ADCSEL and a
 * read-back (HW). The reset selection pll2_p has no clock (PLL2 off): the old source is not tested (the first change
 * leaves it, HW-192). */
typedef enum
{
    RCC_ADCSRC_PLL2P = 0U, /* not selectable (SPL_ERR_UNSUPPORTED) */
    RCC_ADCSRC_PLL3R = 1U, /* not selectable (SPL_ERR_UNSUPPORTED) */
    RCC_ADCSRC_PER = 2U
} RCC_AdcKernelSrc;

/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[F] HW[r] */
SPL_Status RCC_SetAdcKernelSource(RCC_AdcKernelSrc src);
/* RCC-50. *hz = adc_ker_ck_input: the per_ck frequency for ADCSEL = per_ck (see RCC_GetPerKernelClock for its errors).
 * UNSUPPORTED: ADCSEL = pll2_p / pll3_r. STATE: ADCSEL = 11 (kernel clock off). PARAM: NULL hz. The ADC analog clock is
 * this value divided by CCR.PRESC and by 2 (revision V, RM Figure 136; ADC_CommonClockConfig). */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[r] BUSY[r] */
SPL_Status RCC_GetAdcKernelClock(uint32_t hse_hz, uint32_t *hz);

/* RCC-51. per_ck selector (RCC_D1CCIPR.CKPERSEL: 00 HSI, 01 CSI, 10 HSE, 11 off). PARAM (src > 2),
 * same source -> OK, HW (reserved code 3 selected), STATE (a running ADC, QUADSPI (QSPISEL =
 * per_ck), FMC (FMCSEL = per_ck) or SPI1/2/3 (SPI123SEL = per_ck) clocked by per_ck, every level,
 * Q-020 1g; the new or the old source not ready: both mux inputs must run), RMW of CKPERSEL with a
 * read-back (HW). */
typedef enum
{
    RCC_PERSRC_HSI = 0U,
    RCC_PERSRC_CSI = 1U,
    RCC_PERSRC_HSE = 2U
} RCC_PerKernelSrc;

/* Level: PARAM[F] STATE[F,r] HW[r] */
SPL_Status RCC_SetPerKernelSource(RCC_PerKernelSrc src);
/* RCC-52. *hz = per_ck: HSI after HSIDIV (BUSY while HSIDIV propagates), CSI 4 MHz, HSE hse_hz (STATE: hse_hz 0 or
 * HSE not ready; PARAM: outside 4..48 / 50 MHz). STATE: CKPERSEL = 11 or the source not ready. PARAM: NULL hz. */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status RCC_GetPerKernelClock(uint32_t hse_hz, uint32_t *hz);

/* RCC-58 (no API): RCC_DisablePeriphClock(RCC_PERIPH_QSPI) and RCC_AssertPeriphReset(RCC_PERIPH_QSPI) return SPL_ERR_STATE while a
 * QUADSPI runs (QSPIEN = 1 and QUADSPI_CR.EN = 1, memory-mapped mode included; the same clock enable feeds the DLYB). Stop the
 * QUADSPI first (QSPI_Abort, QSPI_AbortPoll, QSPI_Disable). Contract Docs/v0.8_QUADSPI_DLYB_CONTRACT.md.
 *
 * RCC-59. QUADSPI kernel clock selector (RCC_D1CCIPR.QSPISEL: 00 rcc_hclk3, 01 pll1_q_ck, 10 pll2_r_ck, 11 per_ck). Check order:
 * PARAM (src > 3), UNSUPPORTED (pll2_r_ck: the SPL does not configure PLL2, U-6), same source -> OK (no write), STATE (a running
 * QUADSPI: RCC-58 definition; the new or the old source not ready: both mux inputs must run, RM0433 "Clock switches and gating";
 * ERRATA ES0392 2.7.6: new source rcc_hclk3 while the QUADSPI bus clock is on and QUADSPI_CR.PRESCALER even = odd division factor), HW (read-back
 * mismatch). RMW of QSPISEL only. QSPI CLK = kernel clock / (PRESCALER + 1): the caller rewrites QSPI_Init settings that depend on it. */
typedef enum
{
    RCC_QSPISRC_HCLK3 = 0U,
    RCC_QSPISRC_PLL1Q = 1U,
    RCC_QSPISRC_PLL2R = 2U, /* not selectable (SPL_ERR_UNSUPPORTED) */
    RCC_QSPISRC_PER = 3U
} RCC_QspiKernelSrc;

/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[F] HW[r] */
SPL_Status RCC_SetQspiKernelSource(RCC_QspiKernelSrc src);
/* RCC-60. *hz = quadspi_ker_ck: the hclk for rcc_hclk3 (see RCC_GetClocks errors), the PLL1 Q output for pll1_q_ck (integer mode;
 * STATE: PLL1 not ready or Q output off), per_ck (see RCC_GetPerKernelClock). UNSUPPORTED: pll2_r_ck. PARAM: NULL hz. */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[r] HW[r] BUSY[r] */
SPL_Status RCC_GetQspiKernelClock(uint32_t hse_hz, uint32_t *hz);

/* ---- v0.9: FMC kernel clock (RCC-64..66, Docs/v0.9_FMC_CONTRACT.md) ----
 * RCC-64 (no API): RCC_DisablePeriphClock(RCC_PERIPH_FMC) and RCC_AssertPeriphReset(RCC_PERIPH_FMC) return SPL_ERR_STATE while the
 * FMC runs (FMC bus clock on and FMC_BCR1.FMCEN = 1: the SDRAM refresh and the memory windows would stop). Stop it first
 * (FMC_Disable; the SDRAM content is kept only through self-refresh).
 *
 * RCC-65. FMC kernel clock selector (RCC_D1CCIPR.FMCSEL: 00 rcc_hclk3, 01 pll1_q_ck, 10 pll2_r_ck, 11 per_ck). Check order:
 * PARAM (src > 3), UNSUPPORTED (pll2_r_ck: the SPL does not configure PLL2, U-6), same source -> OK (no write), STATE (a running
 * FMC: RCC-64 definition; the new or the old source not ready: both mux inputs must run), HW (read-back mismatch). RMW of FMCSEL
 * only. The fmc_ker_ck limit (300 / 250 / 200 / 133 MHz for VOS0..3) is not checked (caller). */
typedef enum
{
    RCC_FMCSRC_HCLK3 = 0U,
    RCC_FMCSRC_PLL1Q = 1U,
    RCC_FMCSRC_PLL2R = 2U, /* not selectable (SPL_ERR_UNSUPPORTED) */
    RCC_FMCSRC_PER = 3U
} RCC_FmcKernelSrc;

/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[F] HW[r] */
SPL_Status RCC_SetFmcKernelSource(RCC_FmcKernelSrc src);
/* RCC-66. *hz = fmc_ker_ck: the hclk for rcc_hclk3 (see RCC_GetClocks errors), the PLL1 Q output for pll1_q_ck (integer mode;
 * STATE: PLL1 not ready or Q output off), per_ck (see RCC_GetPerKernelClock). UNSUPPORTED: pll2_r_ck. PARAM: NULL hz.
 * SDCLK = hz / sdclk_period, FMC_CLK = hz / (CLKDIV + 1). */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[r] HW[r] BUSY[r] */
SPL_Status RCC_GetFmcKernelClock(uint32_t hse_hz, uint32_t *hz);

/* ---- v0.10: SDMMC kernel clock (RCC-67..69, Docs/v0.10_SDMMC_CONTRACT.md) ----
 * RCC-67 (no API): RCC_DisablePeriphClock(RCC_PERIPH_SDMMC1 / RCC_PERIPH_SDMMC2) returns SPL_ERR_STATE while that SDMMC runs (bus
 * clock on and STAR.CPSMACT, STAR.DPSMACT or IDMACTRLR.IDMAEN set: the CPSM / DPSM / IDMA would freeze). RCC_AssertPeriphReset is
 * NOT blocked: the reset is the only way out of a busy timeout and out of PWRCTRL = ON (RM0433 55.6.7, Table 473); it aborts a
 * transfer (caller decision) and also resets the DLYB of the instance.
 *
 * RCC-68. SDMMC kernel clock selector (RCC_D1CCIPR.SDMMCSEL: 0 pll1_q_ck, 1 pll2_r_ck; one selector for both instances). Check
 * order: PARAM (src > 1), UNSUPPORTED (pll2_r_ck: the SPL does not configure PLL2), same source -> OK (no write), STATE (a
 * running SDMMC1 or SDMMC2: RCC-67 definition; the new or the old source not ready: both mux inputs must run; an old pll2_r_ck
 * left by other code is ready when PLL2RDY = 1 and DIVR2EN = 1, read only), HW (read-back mismatch). RMW of SDMMCSEL only. The sdmmc_ker_ck limit (250 / 200 / 150 / 100 MHz
 * for VOS0..3) is not checked (caller). */
typedef enum
{
    RCC_SDMMCSRC_PLL1Q = 0U,
    RCC_SDMMCSRC_PLL2R = 1U /* not selectable (SPL_ERR_UNSUPPORTED) */
} RCC_SdmmcKernelSrc;

/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[F] HW[r] */
SPL_Status RCC_SetSdmmcKernelSource(RCC_SdmmcKernelSrc src);
/* RCC-69. *hz = sdmmc_ker_ck: the PLL1 Q output (integer mode; STATE: PLL1 not ready or Q output off). UNSUPPORTED: pll2_r_ck.
 * PARAM: NULL hz. SDMMC_CK = hz / (2 * CLKDIV) (CLKDIV = 0: hz). */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[r] BUSY[r] */
SPL_Status RCC_GetSdmmcKernelClock(uint32_t hse_hz, uint32_t *hz);

/* ---- v0.11: USB OTG kernel clock (RCC-61..63, Docs/v0.11_USB_CRS_CONTRACT.md) ----
 * RCC_D2CCIP2R.USBSEL (RM0433 8.7.21): one selector for both OTG cores. Source codes are the field encodings. The OTG core
 * needs 48 MHz (full speed); the usual source is HSI48 (RCC_StartOsc(RCC_OSC_HSI48) first, trimmed by the CRS). pll3_q_ck is
 * not selectable (the SPL does not configure PLL3). */
typedef enum
{
    RCC_USBSRC_OFF = 0U,   /* kernel clock disabled (reset) */
    RCC_USBSRC_PLL1Q = 1U, /* pll1_q_ck (the caller must make it 48 MHz) */
    RCC_USBSRC_PLL3Q = 2U, /* not selectable (SPL_ERR_UNSUPPORTED) */
    RCC_USBSRC_HSI48 = 3U  /* hsi48_ck, 48 MHz */
} RCC_UsbKernelSrc;

/* RCC-61. Check order: PARAM (src > 3), UNSUPPORTED (pll3_q_ck), same source -> OK (no write), STATE (a running OTG core: its bus
 * clock on and OTG_GCCFG.PWRDWN = 1 on an instance, every level; the new or the old source not ready: both mux inputs must run,
 * RM0433 "Clock switches and gating"; OFF has no input and counts as present), HW (a read-back mismatch). RMW of USBSEL only. */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[F] HW[r] */
SPL_Status RCC_SetUsbKernelSource(RCC_UsbKernelSrc src);
/* RCC-62. *src = USBSEL (all four codes are valid). PARAM: NULL src. */
/* Level: PARAM[F] */
SPL_Status RCC_GetUsbKernelSource(RCC_UsbKernelSrc *src);
/* RCC_StopOsc(RCC_OSC_HSI48) refuses (STATE) while USBSEL = HSI48 and an OTG core runs (every
 * level), the CRS counter is enabled or the RNG runs on it (FULL only); see RCC_StopOsc (Q-020 1h,
 * 2026-12-22: the old note said "not refused"). */
/* RCC-63. *hz = the USB OTG kernel clock: 48 MHz (nominal, DS12110) for HSI48 (STATE: HSI48 off /
 * not ready), the PLL1 Q output for pll1_q_ck (integer mode; STATE: PLL1 not ready or Q output off;
 * the value is NOT checked against 48 MHz). STATE: USBSEL = OFF. UNSUPPORTED: pll3_q_ck. PARAM:
 * NULL hz, hse_hz outside the range RCC_GetClocks accepts (PLL1Q only). */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[r] BUSY[r] */
SPL_Status RCC_GetUsbKernelClock(uint32_t hse_hz, uint32_t *hz);

/* ---- SPI kernel clock (RCC-70..72, Docs/v0.4_SPI_CONTRACT.md "RCC", decision K-1 revised 2026-11-30, AIDP Campaign 2
 * IMP-014) ----
 * Selector groups (RM0433 8.7.20 / 8.7.22): SPI123 = SPI1/2/3 (D2CCIP1R.SPI123SEL), SPI45 = SPI4/5 (D2CCIP1R.SPI45SEL),
 * SPI6 (D3CCIPR.SPI6SEL). The two field tables differ, so the source is a logical name mapped to the field code of the
 * group: SPI123SEL 000 pll1_q_ck, 001 pll2_p_ck, 010 pll3_p_ck, 011 I2S_CKIN, 100 per_ck; SPI45SEL / SPI6SEL 000 APB clock
 * (rcc_pclk2 / rcc_pclk4), 001 pll2_q_ck, 010 pll3_q_ck, 011 hsi_ker_ck, 100 csi_ker_ck, 101 hse_ck; other codes reserved
 * (kernel clock disabled). */
typedef enum
{
    RCC_SPIKER_SPI123 = 0U,
    RCC_SPIKER_SPI45 = 1U,
    RCC_SPIKER_SPI6 = 2U
} RCC_SpiKernel;

typedef enum
{
    RCC_SPIKSRC_PLL1Q = 0U,  /* SPI123 only */
    RCC_SPIKSRC_PER = 1U,    /* SPI123 only: per_ck (CKPERSEL) */
    RCC_SPIKSRC_PCLK = 2U,   /* SPI45 (rcc_pclk2) / SPI6 (rcc_pclk4) only */
    RCC_SPIKSRC_HSI = 3U,    /* SPI45 / SPI6 only: hsi_ker_ck = 64 MHz >> HSIDIV */
    RCC_SPIKSRC_CSI = 4U,    /* SPI45 / SPI6 only: csi_ker_ck = 4 MHz */
    RCC_SPIKSRC_HSE = 5U,    /* SPI45 / SPI6 only: hse_ck */
    RCC_SPIKSRC_PLL2 = 6U,   /* pll2_p_ck (SPI123) / pll2_q_ck (SPI45, SPI6): not selectable (SPL_ERR_UNSUPPORTED) */
    RCC_SPIKSRC_PLL3 = 7U,   /* pll3_p_ck (SPI123) / pll3_q_ck (SPI45, SPI6): not selectable (SPL_ERR_UNSUPPORTED) */
    RCC_SPIKSRC_I2SCKIN = 8U /* SPI123 only, external pin clock: not selectable (SPL_ERR_UNSUPPORTED) */
} RCC_SpiKernelSrc;

/* RCC-70. Check order: PARAM (grp > 2, src > 8, src not in the table of the group), UNSUPPORTED (PLL2, PLL3, I2S_CKIN: the SPL
 * configures neither PLL2 nor PLL3; the frequency of I2S_CKIN is unknown and a stopped I2S_CKIN would block the mux), same source
 * -> OK (no write), HW (the current code is reserved: no clock, the mux cannot switch), STATE (a running member of the group: bus
 * clock on and SPI_CR1.SPE = 1, every level; the new source not ready. The OLD source is not checked, unlike the other
 * selectors: RM0433 "Clock switches and gating" asks for a clock on both inputs, but the SPL PLL1 configuration leaves
 * pll1_q_ck, the SPI123SEL reset code, off and the H753 board switched from it to per_ck, HW-126), BUSY (hsi_ker_ck is the new or the old source and
 * HSIDIVF = 0; VOS transition when hsi_ker_ck is the new source), STATE (new hsi_ker_ck above RM0433 Table 60 for the current
 * VOS: SPI123 200 / 200 / 150 / 100 MHz, SPI45 / SPI6 125 / 100 / 75 / 50 MHz for VOS0..3). The ceiling of pll1_q_ck, per_ck
 * and hse_ck is not checked (caller: RCC_GetSpiKernelClock gives the value). RMW of the selector field only, read-back mismatch
 * -> HW. After a change the caller rewrites the SPI baud prescaler (SCK = kernel clock / (2 << MBR)). */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[F] HW[r] BUSY[r] */
SPL_Status RCC_SetSpiKernelSource(RCC_SpiKernel grp, RCC_SpiKernelSrc src);
/* RCC-71. *src = the logical source of the current field code. HW: reserved code. PARAM: grp > 2, NULL src. */
/* Level: PARAM[F] HW[r] */
SPL_Status RCC_GetSpiKernelSource(RCC_SpiKernel grp, RCC_SpiKernelSrc *src);
/* RCC-72. *hz = the kernel clock of an SPI instance (spi_ker_ck): pll1_q_ck (integer mode; STATE: PLL1 not ready or Q output
 * off), per_ck (see RCC_GetPerKernelClock), APB clock (RCC_GetClocks pclk2_hz / pclk4_hz), hsi_ker_ck (STATE: HSI off / not
 * ready; BUSY: HSIDIVF = 0), csi_ker_ck 4 MHz (STATE: CSI off / not ready), hse_ck = hse_hz (STATE: HSE off / not ready or
 * hse_hz = 0). UNSUPPORTED: PLL2, PLL3, I2S_CKIN. HW: reserved code. PARAM: instance not SPI1..6, NULL hz, hse_hz outside 4..48
 * / 50 MHz (checked for every source). *hz is written only on OK. */
/* Level: PARAM[F,r] STATE[F,r] UNSUPPORTED[r] HW[r] BUSY[r] */
SPL_Status RCC_GetSpiKernelClock(const SPI_TypeDef *instance, uint32_t hse_hz, uint32_t *hz);

/* Level: HW[r] */
SPL_Status RCC_EnableHseCss(void);
/* Level: PARAM[F] */
SPL_Status RCC_GetHseCssFlag(uint32_t *flag);
/* Level: - */
SPL_Status RCC_ClearHseCssFlag(void); /* NMI-safe single write */

/* ---- v0.5A: timer kernel clock, LPTIM kernel clock selector (Docs/v0.5_TIM_LPTIM_CONTRACT.md
 * RCC-39, 40, 42, 43) ---- */
typedef enum
{
    RCC_LPTIMKER_LPTIM1 = 0U,
    RCC_LPTIMKER_LPTIM2 = 1U,
    RCC_LPTIMKER_LPTIM345 = 2U
} RCC_LptimKernel;

/* Selector field values (LPTIM1SEL / LPTIM2SEL / LPTIM345SEL). Only PCLK, LSE and LSI are
 * selectable; PLL2P, PLL3R and per_ck are UNSUPPORTED (this library does not configure them). */
typedef enum
{
    RCC_LPSRC_PCLK = 0U, /* rcc_pclk1 (LPTIM1) / rcc_pclk4 (LPTIM2..5) */
    RCC_LPSRC_PLL2P = 1U,
    RCC_LPSRC_PLL3R = 2U,
    RCC_LPSRC_LSE = 3U,
    RCC_LPSRC_LSI = 4U,
    RCC_LPSRC_PER = 5U
} RCC_LptimKernelSrc;

/* RCC-39. *hz = the CK_INT frequency of a timer (before PSC; CKD and the dead time divider are the
 * caller's): APB1 group (TIM2..7, TIM12..14) tim_apb1_hz, APB2 group (TIM1, 8, 15, 16, 17)
 * tim_apb2_hz of RCC_GetClocks (TIMPRE and the D2PPRE ratios are read on every call). PARAM:
 * instance, hz NULL. The other errors are those of RCC_GetClocks. *hz is written only on OK. HRTIM
 * is not covered. */
/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RCC_GetTimerKernelClock(const TIM_TypeDef *tim, uint32_t hse_hz, uint32_t *hz);
/* RCC-40. Selects the kernel clock of an LPTIM group; the other selectors of the shared register
 * are kept. PARAM: group above 2, src above 5. UNSUPPORTED: PLL2P, PLL3R, per_ck. Same source: OK,
 * no write. ERR_HW: reserved current code (110 / 111), read back mismatch. STATE: a clocked member
 * of the group has LPTIM_CR.ENABLE = 1 (a stricter choice than the RM); the new or the old source
 * is LSE / LSI that is not ready (the old PLL2P / PLL3R / per_ck state cannot be tested and is
 * accepted). Caller: with PCLK the LPTIM kernel limit of RM Table 60 (VOS0..3: 125 / 100 / 75 / 50
 * MHz) against pclk1 / pclk4. */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[F] HW[r] */
SPL_Status RCC_SetLptimKernelSource(RCC_LptimKernel grp, RCC_LptimKernelSrc src);
/* RCC-42. *hz = the kernel clock of an LPTIM: PCLK pclk1_hz (LPTIM1) / pclk4_hz (LPTIM2..5), LSE
 * 32768, LSI 32000 (nominal; 29.4..33.6 kHz in DS12110: accuracy is the caller's). *src (may be
 * NULL) = the selector field value. PARAM: instance, hz NULL. ERR_HW: reserved code. UNSUPPORTED:
 * PLL2P, PLL3R, per_ck. STATE: LSE / LSI not ready, hse_hz not as declared. Outputs only on OK. */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[r] HW[r] BUSY[r] */
SPL_Status RCC_GetLptimKernelClock(const LPTIM_TypeDef *lptim, uint32_t hse_hz, uint32_t *hz,
                                   RCC_LptimKernelSrc *src);

/* RTCSEL codes (RCC_BDCR). NONE is an output only; HSE is refused (it stops in Stop mode). */
typedef enum
{
    RCC_RTCSRC_NONE = 0,
    RCC_RTCSRC_LSE = 1,
    RCC_RTCSRC_LSI = 2,
    RCC_RTCSRC_HSE = 3
} RCC_RtcSrc;

/* Keys of the two irreversible RTC clock calls. */
#define RCC_RTC_SOURCE_CONFIRM 0x52544353UL
#define RCC_BACKUP_RESET_KEY 0x42445354UL

/* RCC-44. RTC clock source: RTCSEL = src and RTCEN = 1, one byte store to byte 1 of RCC_BDCR
 * (byte 0 untouched), read back. IRREVERSIBLE until RCC_ResetBackupDomain (RTCSEL is write-once;
 * the reset erases the RTC and the backup registers). The key, the code and the oscillator checks
 * hold at every SPL_CHECK_LEVEL. PARAM: confirm not RCC_RTC_SOURCE_CONFIRM, src not LSE / LSI /
 * HSE. UNSUPPORTED: HSE. The same source already selected with RTCEN = 1: OK, nothing written and
 * no health check (a dead LSE is seen with RCC_GetOscReady). STATE: DBP = 0, another source
 * already selected (RCC_ResetBackupDomain first), the source oscillator not switched on by
 * software (LSEON / LSION; LSIRDY alone can come from the IWDG), LSECSSD = 1, LSECSSON = 1 while
 * RTCSEL = 00. BUSY: LSERDY / LSIRDY not set. ERR_HW: the read back differs. Not checked: the
 * crystal or the bypass signal (poll LSERDY with your own bound), LSI accuracy (ES0392 2.2.20), the
 * PC13 rules (ES0392 2.2.30 / 2.2.31). Thread only. */
/* Level: PARAM[r] STATE[F,r] UNSUPPORTED[r] HW[r] BUSY[r] */
SPL_Status RCC_SetRtcClockSource(RCC_RtcSrc src, uint32_t confirm);
/* RCC-45. *src = RTCSEL, *enabled = RTCEN. Written only on OK. PARAM: NULL. */
/* Level: PARAM[F] */
SPL_Status RCC_GetRtcClockSource(RCC_RtcSrc *src, uint32_t *enabled);
/* RCC-46. Backup domain reset (ES0392 2.2.32): BDCR = BDRST, a read, BDCR = 0 (full words), then
 * the result checks. IRREVERSIBLE: LSE off, RTCSEL = 00, RTCEN = 0, the RTC registers and the 32
 * backup registers, PWR_CR2 (BREN, MONEN) reset; the backup SRAM is kept. The key, DBP and the
 * result checks hold at every level. PARAM: key not RCC_BACKUP_RESET_KEY. STATE: DBP = 0; LSE is a
 * USART or running LPTIM kernel clock; RTCAPBEN = 0. ERR_HW: BDCR bits other than LSERDY remain, or
 * RTC_PRER is not at its reset value (RTC register access right after BDRST is not verified).
 * Caller: read the reset flags and the RTC signature before (ES0392 2.2.32 / 2.2.33: when to
 * reset), RCC_ClearResetFlags after, MONEN and BREN again if used, and no interrupt that touches
 * the RTC or PWR_CR2 during the three accesses. Thread only. */
/* Level: PARAM[r] STATE[F,r] HW[r] */
SPL_Status RCC_ResetBackupDomain(uint32_t key);

/* HRTIM kernel clock source (RCC_CFGR.HRTIMSEL). TIMER: the APB2 timer kernel clock (reset
 * default); CPU: the CPU clock (the only way to reach the full 400 / 480 MHz). */
typedef enum
{
    RCC_HRTIMSRC_TIMER = 0,
    RCC_HRTIMSRC_CPU = 1
} RCC_HrtimClockSrc;

/* RCC-36. HRTIMSEL = src (RMW of that bit only), read back. PARAM: src above 1. STATE (every
 * level): the HRTIM bus clock is on (the selector is not an on-the-fly field; a change under a
 * running HRTIM changes the dead time in ns and the PWM frequency). ERR_HW: read back differs.
 * Caller: HRTIMEN = 0, this call, then HRTIMEN = 1; the dead time and period values follow the new
 * fHRTIM (RCC_GetHrtimKernelClock). */
/* Level: PARAM[F] STATE[r] HW[r] */
SPL_Status RCC_SetHrtimClockSource(RCC_HrtimClockSrc src);
/* RCC-37. *src = HRTIMSEL. PARAM: NULL. Written only on OK. */
/* Level: PARAM[F] */
SPL_Status RCC_GetHrtimClockSource(RCC_HrtimClockSrc *src);
/* RCC-38. *hz = fHRTIM: HRTIMSEL = 0 the APB2 timer kernel clock, 1 the CPU clock (one
 * calculation: RCC_GetClocks, whose errors are passed on). PARAM: hz NULL. Written only on OK. */
/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status RCC_GetHrtimKernelClock(uint32_t hse_hz, uint32_t *hz);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_RCC_H */
