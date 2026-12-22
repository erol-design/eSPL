#ifndef M460_CLK_H
#define M460_CLK_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* CLK driver: oscillators, PLL, system clock, peripheral clocks
 * (TRM M463/M467 Rev 1.03 sections 6.3 and 6.5 FMC_CYCCTL, Docs/v0.1_CLK_CONTRACT.md).
 *
 * No waits and no static state. Starting an oscillator or the PLL returns at once; the caller
 * polls CLK_IsOscillatorReady / CLK_IsPLLReady with its own time bound. Frequencies are never
 * measured or remembered by the driver: the caller states them (crystal value, PLL result from
 * CLK_CalcPLLHz) and the driver checks them against the limits of the TRM.
 *
 * Register lock (Docs/PROJECT_RULES.md R2): CLK_PWRCTL, CLK_PLLCTL, CLK_CLKSEL0 and FMC_CYCCTL
 * are write-protected. The APIs that write them need the lock open (SYS_UnlockRegisters); with
 * the lock closed they return SPL_ERR_STATE (FULL) or SPL_ERR_HW from the read-back (every
 * level). They never open the lock themselves.
 *
 * Check level: PLL and system clock configurations (ranges and frequency limits), peripheral clock
 * identifiers, the UART clock fields and the flag mask are checked at every level. FULL only
 * (caller duty at FAST): NULL pointers, the open register lock, the running
 * UART (CLK_UartClockConfig), the fail detector of an oscillator that is turned off. At FAST
 * CLK_EnableOscillator and CLK_EnableFailDetector answer an unknown oscillator with SPL_ERR_HW or
 * SPL_ERR_STATE instead of SPL_ERR_PARAM, never with SPL_OK.
 *
 * Caller duties: SystemCoreClock and every time base derived from HCLK belong to the caller;
 * after CLK_SetSystemClock update them. CAN needs a crystal: do not run CAN from HIRC.
 *
 * Concurrency: thread-only. Every write is a read-modify-write on a shared clock register:
 * serialise against other writers of CLK registers. */

/* Oscillators (CLK_PWRCTL enable bit / CLK_STATUS stable bit). */
#define CLK_OSC_HXT 0U     /* 4..24 MHz crystal or external clock */
#define CLK_OSC_LXT 1U     /* 32.768 kHz crystal */
#define CLK_OSC_HIRC 2U    /* 12 MHz internal RC */
#define CLK_OSC_LIRC 3U    /* 10 kHz internal RC */
#define CLK_OSC_HIRC48M 4U /* 48 MHz internal RC */

/* Clock fail flags (CLK_CLKDSTS bits) of CLK_GetFailFlags / CLK_ClearFailFlags. */
#define CLK_FAIL_FLAGS_ALL (CLK_CLKDSTS_HXTFIF_Msk | CLK_CLKDSTS_LXTFIF_Msk)

/* PLL reference (CLK_PLLCTL.PLLSRC). */
#define CLK_PLL_REF_HXT 0U
#define CLK_PLL_REF_HIRC 1U

/* System clock source (CLK_CLKSEL0.HCLKSEL encoding; 4..6 are reserved). */
#define CLK_SYSCLK_HXT 0U
#define CLK_SYSCLK_LXT 1U
#define CLK_SYSCLK_PLL 2U
#define CLK_SYSCLK_LIRC 3U
#define CLK_SYSCLK_HIRC 7U

/* UART clock source (CLK_CLKSELn.UARTxSEL encoding). */
#define CLK_UART_CLOCK_HXT 0U
#define CLK_UART_CLOCK_PLL_DIV2 1U
#define CLK_UART_CLOCK_LXT 2U
#define CLK_UART_CLOCK_HIRC 3U

/* Limits (TRM 6.3 PLL formula constraints; datasheet operating frequency). */
#define CLK_HCLK_MAX_HZ 200000000U
#define CLK_PCLK_MAX_HZ 100000000U
#define CLK_HCLK_PL1_MAX_HZ 180000000U /* above this the power level must be PL0 */
#define CLK_PCLK_PL1_MAX_HZ 90000000U  /* PCLK0, PCLK1 above this need PL0 (TRM table 6.2-2) */

/* Peripheral clock identifiers: (register index << 8) | bit number. Register index 0 = CLK_AHBCLK0,
 * 1 = CLK_APBCLK0, 2 = CLK_APBCLK1, 3 = CLK_APBCLK2, 4 = CLK_AHBCLK1. CLK_PERIPH_WDT is the gate of
 * WDT and WWDT and is write-protected: register lock open, else SPL_ERR_HW. */
#define CLK_PERIPH_PDMA0 ((0U << 8) | 1U)
#define CLK_PERIPH_ISP ((0U << 8) | 2U)
#define CLK_PERIPH_EMAC0 ((0U << 8) | 5U)
#define CLK_PERIPH_CRC ((0U << 8) | 7U)
#define CLK_PERIPH_HSUSBD ((0U << 8) | 10U)
#define CLK_PERIPH_SPIM ((0U << 8) | 14U)
#define CLK_PERIPH_PDMA1 ((0U << 8) | 18U)
#define CLK_PERIPH_GPIOA ((0U << 8) | 24U)
#define CLK_PERIPH_GPIOB ((0U << 8) | 25U)
#define CLK_PERIPH_GPIOC ((0U << 8) | 26U)
#define CLK_PERIPH_GPIOD ((0U << 8) | 27U)
#define CLK_PERIPH_GPIOE ((0U << 8) | 28U)
#define CLK_PERIPH_GPIOF ((0U << 8) | 29U)
#define CLK_PERIPH_GPIOG ((0U << 8) | 30U)
#define CLK_PERIPH_GPIOH ((0U << 8) | 31U)
#define CLK_PERIPH_CANFD0 ((4U << 8) | 20U)
#define CLK_PERIPH_CANFD1 ((4U << 8) | 21U)
#define CLK_PERIPH_CANFD2 ((4U << 8) | 22U)
#define CLK_PERIPH_CANFD3 ((4U << 8) | 23U)
#define CLK_PERIPH_GPIOI ((4U << 8) | 24U)
#define CLK_PERIPH_GPIOJ ((4U << 8) | 25U)
#define CLK_PERIPH_WDT ((1U << 8) | 0U)
#define CLK_PERIPH_RTC ((1U << 8) | 1U)
#define CLK_PERIPH_TMR0 ((1U << 8) | 2U)
#define CLK_PERIPH_TMR1 ((1U << 8) | 3U)
#define CLK_PERIPH_TMR2 ((1U << 8) | 4U)
#define CLK_PERIPH_TMR3 ((1U << 8) | 5U)
#define CLK_PERIPH_I2C0 ((1U << 8) | 8U)
#define CLK_PERIPH_I2C1 ((1U << 8) | 9U)
#define CLK_PERIPH_I2C2 ((1U << 8) | 10U)
#define CLK_PERIPH_I2C3 ((1U << 8) | 11U)
#define CLK_PERIPH_QSPI0 ((1U << 8) | 12U)
#define CLK_PERIPH_SPI0 ((1U << 8) | 13U)
#define CLK_PERIPH_SPI1 ((1U << 8) | 14U)
#define CLK_PERIPH_SPI2 ((1U << 8) | 15U)
#define CLK_PERIPH_UART0 ((1U << 8) | 16U)
#define CLK_PERIPH_UART1 ((1U << 8) | 17U)
#define CLK_PERIPH_UART2 ((1U << 8) | 18U)
#define CLK_PERIPH_UART3 ((1U << 8) | 19U)
#define CLK_PERIPH_UART4 ((1U << 8) | 20U)
#define CLK_PERIPH_UART5 ((1U << 8) | 21U)
#define CLK_PERIPH_UART6 ((1U << 8) | 22U)
#define CLK_PERIPH_UART7 ((1U << 8) | 23U)
#define CLK_PERIPH_EADC0 ((1U << 8) | 28U)
#define CLK_PERIPH_I2C4 ((2U << 8) | 3U)
#define CLK_PERIPH_QSPI1 ((2U << 8) | 4U)
#define CLK_PERIPH_SPI3 ((2U << 8) | 6U)
#define CLK_PERIPH_SPI4 ((2U << 8) | 7U)
#define CLK_PERIPH_EQEI2 ((2U << 8) | 20U)
#define CLK_PERIPH_EQEI3 ((2U << 8) | 21U)
#define CLK_PERIPH_EQEI0 ((2U << 8) | 22U)
#define CLK_PERIPH_EQEI1 ((2U << 8) | 23U)
#define CLK_PERIPH_EADC1 ((2U << 8) | 31U)
#define CLK_PERIPH_EADC2 ((3U << 8) | 6U)
#define CLK_PERIPH_SPI5 ((3U << 8) | 8U)
#define CLK_PERIPH_SPI6 ((3U << 8) | 9U)
#define CLK_PERIPH_SPI7 ((3U << 8) | 10U)
#define CLK_PERIPH_SPI8 ((3U << 8) | 11U)
#define CLK_PERIPH_SPI9 ((3U << 8) | 12U)
#define CLK_PERIPH_SPI10 ((3U << 8) | 13U)
#define CLK_PERIPH_UART8 ((3U << 8) | 16U)
#define CLK_PERIPH_UART9 ((3U << 8) | 17U)
#define CLK_PERIPH_SDH0 ((0U << 8) | 6U)
#define CLK_PERIPH_SDH1 ((0U << 8) | 17U)
#define CLK_PERIPH_ACMP01 ((1U << 8) | 7U)
#define CLK_PERIPH_USBD ((1U << 8) | 27U)
#define CLK_PERIPH_I2S0 ((1U << 8) | 29U)
#define CLK_PERIPH_USCI0 ((2U << 8) | 8U)
#define CLK_PERIPH_PSIO ((2U << 8) | 10U)
#define CLK_PERIPH_DAC ((2U << 8) | 12U)
#define CLK_PERIPH_ECAP2 ((2U << 8) | 13U)
#define CLK_PERIPH_ECAP3 ((2U << 8) | 14U)
#define CLK_PERIPH_EPWM0 ((2U << 8) | 16U)
#define CLK_PERIPH_EPWM1 ((2U << 8) | 17U)
#define CLK_PERIPH_BPWM0 ((2U << 8) | 18U)
#define CLK_PERIPH_BPWM1 ((2U << 8) | 19U)
#define CLK_PERIPH_ECAP0 ((2U << 8) | 26U)
#define CLK_PERIPH_ECAP1 ((2U << 8) | 27U)
#define CLK_PERIPH_I2S1 ((2U << 8) | 29U)
#define CLK_PERIPH_ACMP23 ((3U << 8) | 7U)

/* Kernel clocks (clock selector, and divider where one exists) of CLK_KernelClockConfig. UARTs:
 * CLK_UartClockConfig. Modules without a selector (PDMA, I2C, CRC, EQEI, EMAC, SPIM) run from
 * their bus clock. */
#define CLK_KERNEL_TMR0 0U
#define CLK_KERNEL_TMR1 1U
#define CLK_KERNEL_TMR2 2U
#define CLK_KERNEL_TMR3 3U
#define CLK_KERNEL_WDT 4U
#define CLK_KERNEL_WWDT 5U
#define CLK_KERNEL_SPI0 6U
#define CLK_KERNEL_SPI1 7U
#define CLK_KERNEL_SPI2 8U
#define CLK_KERNEL_SPI3 9U
#define CLK_KERNEL_SPI4 10U
#define CLK_KERNEL_SPI5 11U
#define CLK_KERNEL_SPI6 12U
#define CLK_KERNEL_SPI7 13U
#define CLK_KERNEL_SPI8 14U
#define CLK_KERNEL_SPI9 15U
#define CLK_KERNEL_SPI10 16U
#define CLK_KERNEL_QSPI0 17U
#define CLK_KERNEL_QSPI1 18U
#define CLK_KERNEL_CANFD0 19U
#define CLK_KERNEL_CANFD1 20U
#define CLK_KERNEL_CANFD2 21U
#define CLK_KERNEL_CANFD3 22U
#define CLK_KERNEL_EADC0 23U
#define CLK_KERNEL_EADC1 24U
#define CLK_KERNEL_EADC2 25U
#define CLK_KERNEL_EPWM0 26U
#define CLK_KERNEL_EPWM1 27U
#define CLK_KERNEL_BPWM0 28U
#define CLK_KERNEL_BPWM1 29U
#define CLK_KERNEL_SDH0 30U
#define CLK_KERNEL_SDH1 31U
#define CLK_KERNEL_I2S0 32U
#define CLK_KERNEL_I2S1 33U
#define CLK_KERNEL_PSIO 34U
#define CLK_KERNEL_USBD 35U

/* Kernel clock source. Which one exists for which module: table at CLK_KernelClockConfig. */
#define CLK_SOURCE_HXT 0U
#define CLK_SOURCE_LXT 1U
#define CLK_SOURCE_LIRC 2U
#define CLK_SOURCE_HIRC 3U
#define CLK_SOURCE_HIRC48M 4U
#define CLK_SOURCE_PLL_DIV2 5U
#define CLK_SOURCE_BUS 6U /* PCLK0 / PCLK1 of the module; EADC: HCLK */
#define CLK_SOURCE_HCLK_DIV2048 7U
#define CLK_SOURCE_PIN 8U /* TMn pin */
#define CLK_SOURCE_HCLK 9U

/* PLL configuration. FOUT = referenceHz / inputDivider * 2 * feedbackDivider / outputDivider. */
typedef struct
{
    uint32_t reference;       /* CLK_PLL_REF_HXT or CLK_PLL_REF_HIRC */
    uint32_t referenceHz;     /* frequency of that reference, stated by the caller */
    uint32_t inputDivider;    /* NR: 1..32 */
    uint32_t feedbackDivider; /* NF: 2..513 */
    uint32_t outputDivider;   /* NO: 1, 2 or 4 */
} CLK_PLLInitTypeDef;

/* System clock configuration. HCLK = sourceHz / hclkDivider, PCLKn = HCLK / pclknDivider. */
typedef struct
{
    uint32_t source;       /* CLK_SYSCLK_* */
    uint32_t sourceHz;     /* frequency of that source, stated by the caller and checked */
    uint32_t hclkDivider;  /* 1..16 */
    uint32_t pclk0Divider; /* 1, 2, 4, 8 or 16 */
    uint32_t pclk1Divider; /* 1, 2, 4, 8 or 16 */
} CLK_SystemClockInitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Turns one oscillator on (CLK_PWRCTL enable bit) and reads the bit back. Does not wait for the
 * oscillator: poll CLK_IsOscillatorReady. Already on: SPL_OK. The pending power-down wake-up
 * flag PDWKIF (write-1-to-clear, same register) is never written as 1.
 * PARAM: osc > CLK_OSC_HIRC48M.
 * STATE: register lock closed.
 * HW: the enable bit does not read back as 1.
 * State on failure: PARAM / STATE: nothing written.
 * Caller: register lock open; HXT / LXT pins left in their crystal function; poll
 * CLK_IsOscillatorReady with a time bound before using the oscillator. */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status CLK_EnableOscillator(uint32_t osc);

/* Turns one oscillator off and reads the bit back.
 * PARAM: osc > CLK_OSC_HIRC48M.
 * STATE: register lock closed; the fail detector of the oscillator is on
 * (CLK_DisableFailDetector first); a system clock switch is pending (CLK_STATUS.CLKSFAIL: the
 * core may still run from this oscillator whatever HCLKSEL says); the oscillator is the selected
 * system clock source; the oscillator is the reference of the running PLL; HIRC while the HXT
 * fail detector is on, LIRC while the LXT fail detector is on (their fallback, TRM 6.3.3); a
 * module that CLK_KernelClockConfig or CLK_UartClockConfig can set up has its peripheral clock on
 * and selects this oscillator (WDT / WWDT: the WDT clock). All but the first two are checked at
 * every level: without them a clock stops.
 * HW: the enable bit does not read back as 0.
 * State on failure: PARAM / STATE: nothing written.
 * Caller: register lock open; at FAST the fail detector of the oscillator is off; a peripheral
 * whose clock selector this driver does not know (EMAC, HSUSBD, ...) is the caller's. */
/* Level: PARAM[r] STATE[F,r] HW[r] */
SPL_Status CLK_DisableOscillator(uint32_t osc);

/* *ready = 1 when the stable flag of the oscillator is set in CLK_STATUS, else 0. No side effect.
 * PARAM: osc > CLK_OSC_HIRC48M; ready is NULL.
 * Caller: none */
/* Level: PARAM[F,r] */
SPL_Status CLK_IsOscillatorReady(uint32_t osc, uint8_t *ready);

/* Turns the clock fail detector of HXT or LXT on (CLK_CLKDCTL.HXTFDEN / LXTFDEN) and reads the
 * bit back. Only on an oscillator that already reports stable. Hardware behaviour (TRM 6.3, not
 * yet measured on the board): the HXT detector keeps HIRC running, the LXT detector keeps LIRC
 * running; when HXT stops while it feeds the core (directly or through the PLL) the hardware
 * switches the system clock to HIRC and sets the HXT fail flag. The fail interrupt enables and
 * the HXT frequency range detector are not offered in v0.1: poll CLK_GetFailFlags.
 * PARAM: osc is not CLK_OSC_HXT or CLK_OSC_LXT.
 * STATE: the oscillator is not stable (CLK_STATUS); its fail flag is still set (CLK_GetFailFlags,
 * CLK_ClearFailFlags first: an old flag would read as a new event). Checked at every level.
 * HW: the detector enable bit does not read back as 1.
 * State on failure: PARAM / STATE: nothing written.
 * Caller: no other context writes CLK_CLKDCTL during the call (read-modify-write); after a fail
 * flag: every HCLK-derived time base is wrong until the system clock is set up again. */
/* Level: PARAM[F] STATE[r] HW[r] */
SPL_Status CLK_EnableFailDetector(uint32_t osc);

/* Turns the clock fail detector of HXT or LXT off and reads the bit back.
 * PARAM: osc is not CLK_OSC_HXT or CLK_OSC_LXT.
 * HW: the detector enable bit does not read back as 0.
 * State on failure: PARAM: nothing written.
 * Caller: no other context writes CLK_CLKDCTL during the call (read-modify-write). */
/* Level: PARAM[r] HW[r] */
SPL_Status CLK_DisableFailDetector(uint32_t osc);

/* *flags = pending clock fail flags (CLK_CLKDSTS & CLK_FAIL_FLAGS_ALL). No side effect.
 * PARAM: flags is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status CLK_GetFailFlags(uint32_t *flags);

/* Clears the given clock fail flags: one direct write of the mask (write-1-to-clear, no
 * read-modify-write), then reads the flags back.
 * PARAM: flags is 0 or has a bit outside CLK_FAIL_FLAGS_ALL.
 * STATE: register lock closed (CLK_CLKDSTS flags are write-protected).
 * HW: a cleared flag reads back as 1: the oscillator is still failing (or, at FAST, the lock is
 * closed).
 * State on failure: PARAM / STATE: nothing written.
 * Caller: register lock open; clear only the flags that were read and handled. */
/* Level: PARAM[r] STATE[F] HW[r] */
SPL_Status CLK_ClearFailFlags(uint32_t flags);

/* *hz = PLL output frequency of the configuration. Pure calculation, no register access.
 * PARAM: cfg or hz is NULL; a field out of range; reference frequency / NR outside 4..8 MHz;
 * VCO frequency outside 200..500 MHz; output frequency outside 50..500 MHz (TRM 6.3 PLL
 * constraints).
 * Caller: none */
/* Level: PARAM[F,r] */
SPL_Status CLK_CalcPLLHz(const CLK_PLLInitTypeDef *cfg, uint32_t *hz);

/* Writes the PLL dividers and reference and starts the PLL (CLK_PLLCTL, one write: PD = 0,
 * BP = 0, OE = 0, stable counter chosen from referenceHz), then reads the register back.
 * Does not wait for lock: poll CLK_IsPLLReady. Starts a STOPPED PLL only: the stable flag does
 * not drop when a running PLL is rewritten (measured on the board), so it could not tell when
 * the new configuration has locked. After reset the PLL runs (192 MHz from HIRC) and is the
 * system clock: select another source, CLK_StopPLL, then CLK_StartPLL.
 * PARAM: as CLK_CalcPLLHz.
 * STATE: register lock closed; a system clock switch is pending (CLK_STATUS.CLKSFAIL); the PLL
 * is the selected system clock source (select another source first); the PLL is running
 * (CLK_StopPLL first); the reference oscillator is not stable; the reference is HIRC while a CAN
 * FD unit with its peripheral clock on selects PLL / 2 (CAN needs a crystal). The last five are
 * checked at every level.
 * HW: CLK_PLLCTL does not read back as written.
 * State on failure: PARAM / STATE: nothing written.
 * Caller: register lock open; referenceHz is the real reference frequency; poll CLK_IsPLLReady
 * with a time bound before selecting the PLL. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] */
SPL_Status CLK_StartPLL(const CLK_PLLInitTypeDef *cfg);

/* Puts the PLL in power-down (CLK_PLLCTL.PD = 1) and reads the bit back.
 * STATE: register lock closed; a system clock switch is pending (CLK_STATUS.CLKSFAIL: the core
 * may still run from the PLL whatever HCLKSEL says); the PLL is the selected system clock
 * source; a module that CLK_KernelClockConfig or CLK_UartClockConfig can set up has its peripheral
 * clock on and selects PLL / 2. All but the first are checked at every level: without them a
 * clock stops.
 * HW: PD does not read back as 1.
 * State on failure: STATE: nothing written.
 * Caller: register lock open; a peripheral whose clock selector this driver does not know is the
 * caller's. */
/* Level: STATE[F,r] HW[r] */
SPL_Status CLK_StopPLL(void);

/* *ready = 1 when the PLL stable flag is set in CLK_STATUS, else 0. No side effect.
 * PARAM: ready is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status CLK_IsPLLReady(uint8_t *ready);

/* Switches the system clock: source, HCLK divider, PCLK0 / PCLK1 dividers and the flash access
 * cycles for the new HCLK. Write order keeps HCLK, PCLK and the flash timing inside their limits
 * at every intermediate step: flash cycles and PCLK dividers are first raised to the larger of
 * old and new, a larger HCLK divider is written before the source switch and a smaller one after
 * it, then the final PCLK dividers and flash cycles are written. Every write is read back.
 * PARAM: cfg is NULL; source not a CLK_SYSCLK_* value; hclkDivider not 1..16; a PCLK divider not
 * 1, 2, 4, 8 or 16; sourceHz is 0; HCLK above CLK_HCLK_MAX_HZ; a PCLK above CLK_PCLK_MAX_HZ;
 * the source cannot have the frequency sourceHz: HIRC is 12 000 000, LXT 32 768, LIRC 10 000
 * (nominal values), HXT 4 000 000 .. 24 000 000; the PLL is calculated from CLK_PLLCTL, exact from
 * HIRC. From HXT the crystal is not known: refused is what no crystal of the allowed range gives.
 * STATE: register lock closed; the source is not stable (CLK_STATUS); the PLL is the source and
 * is bypassed or its output is off (CLK_PLLCTL.BP, OE); HCLK above CLK_HCLK_PL1_MAX_HZ, or PCLK0
 * or PCLK1 above CLK_PCLK_PL1_MAX_HZ, while the power level is not PL0.
 * BUSY: a power level change is in progress (SYS_PLSTS.PLCBUSY).
 * HW: a register does not read back as written, or the clock switch failed (CLK_STATUS.CLKSFAIL).
 * State on failure: PARAM / STATE / BUSY: nothing written. HW: the switch stopped at the failed
 * step; flash cycles and PCLK dividers already written are the slower (safe) values. A refused
 * switch (CLKSFAIL) is withdrawn: HCLKSEL is written back to the previous source, so the
 * hardware does not switch later on its own.
 * Recovery: none inside the driver; read the registers, fix the cause (lock, source) and call
 * again.
 * Caller: register lock open; sourceHz is the nominal frequency for HIRC, LXT and LIRC (their
 * tolerance is inside the limits of the chip), the crystal frequency for HXT, the result of
 * CLK_CalcPLLHz for the PLL (a wrong crystal frequency inside the range is not seen; the limits of
 * a PLL that other software has set up are not checked); update
 * SystemCoreClock and every HCLK-derived time base afterwards; no interrupt handler depends on PCLK
 * timing during the call. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] BUSY[r] */
SPL_Status CLK_SetSystemClock(const CLK_SystemClockInitTypeDef *cfg);

/* Turns the clock of one peripheral on and reads the enable bit back before returning, so the
 * first register access of the peripheral is valid (METHOD 1.7).
 * PARAM: id is not one of the CLK_PERIPH_* identifiers.
 * HW: the enable bit does not read back as 1.
 * Caller: no other context writes the same clock enable register during the call
 * (read-modify-write, not atomic). */
/* Level: PARAM[r] HW[r] */
SPL_Status CLK_EnablePeripheralClock(uint32_t id);

/* Turns the clock of one peripheral off and reads the enable bit back.
 * PARAM: id is not one of the CLK_PERIPH_* identifiers.
 * HW: the enable bit does not read back as 0.
 * Caller: the peripheral is idle (nothing in flight; the driver does not know the peripheral
 * state); no other context writes the same clock enable register during the call. */
/* Level: PARAM[r] HW[r] */
SPL_Status CLK_DisablePeripheralClock(uint32_t id);

/* *enabled = 1 when the clock enable bit of the peripheral is set, else 0. No side effect.
 * PARAM: id is not one of the CLK_PERIPH_* identifiers; enabled is NULL.
 * Caller: none */
/* Level: PARAM[F,r] */
SPL_Status CLK_IsPeripheralClockEnabled(uint32_t id, uint8_t *enabled);

/* Selects the clock source and divider of one UART (UARTxSEL, UARTxDIV) and reads both back.
 * UART clock = source frequency / divider.
 * PARAM: uartIndex > 9; source > CLK_UART_CLOCK_HIRC; divider not 1..16.
 * STATE: the clock of that UART is enabled (disable it first: the source of a running UART is
 * not changed); the selected source is not stable.
 * HW: a field does not read back as written.
 * State on failure: PARAM / STATE: nothing written.
 * Caller: no other context writes the same CLK_CLKSELn / CLK_CLKDIVn register during the call. */
/* Level: PARAM[r] STATE[F,r] HW[r] */
SPL_Status CLK_UartClockConfig(uint32_t uartIndex, uint32_t source, uint32_t divider);

/* Selects the kernel clock source and divider of one module and reads both back.
 *   TMR0..3       HXT, LXT, LIRC, HIRC, BUS (TMR0/1 PCLK0, TMR2/3 PCLK1), PIN    divider 1
 *   WDT           LXT, LIRC, HCLK_DIV2048                                        divider 1
 *   WWDT          LIRC, HCLK_DIV2048                                             divider 1
 *   SPI0..3       HXT, HIRC, HIRC48M, PLL_DIV2, BUS                              divider 1
 *   SPI4..10, QSPI0, QSPI1   HXT, HIRC, PLL_DIV2, BUS                            divider 1
 *   CANFD0..3     HXT, PLL_DIV2 with the PLL running from HXT (no RC source)     divider 1..16
 *   EADC0..2      PLL_DIV2, BUS (HCLK)                                           divider 1..256
 *   EPWM0/1, BPWM0/1   HCLK, BUS (unit 0 PCLK0, unit 1 PCLK1)                    divider 1
 *   SDH0, SDH1    HXT, PLL_DIV2, HCLK, HIRC                                      divider 1..256
 *   I2S0, I2S1    HXT, PLL_DIV2, BUS (PCLK0 / PCLK1), HIRC, HIRC48M              divider 1..16
 *   PSIO          HXT, LXT, LIRC, HIRC, PLL_DIV2, BUS (PCLK1)                    divider 1..256
 *   USBD          HIRC48M, PLL_DIV2; the result must be 48 MHz                   divider 1..16,
 *                 HIRC48M: 1 (the chip divides PLL_DIV2 only)
 * Not offered: PLLFN / 2 (no PLLFN API) and, for CANFD, HCLK and HIRC: CAN needs a crystal.
 * PARAM: kernel is not a CLK_KERNEL_* value; source does not exist for this module; divider out
 * of range.
 * STATE: register lock closed (WDT, WWDT, CANFD, EADC, SDH, USBD selectors are write-protected,
 * TRM p. 396); the peripheral clock of the module is on (not checked for WDT / WWDT); the source
 * is not stable;
 * CANFD: the PLL reference is HIRC. The last two are checked at every level. HW: the selector or
 * the divider does not read back as written (at FAST also the closed lock). State on failure: PARAM
 * / STATE: nothing written. HW: the divider is written only after the selector read back correctly.
 * Caller: register lock open for WDT, WWDT, CANFD, EADC, SDH, USBD; the watchdog is not running
 * when its clock changes; no other context writes the same CLK_CLKSELn / CLK_CLKDIVn register
 * during the call. */
/* Level: PARAM[r] STATE[F,r] HW[r] */
SPL_Status CLK_KernelClockConfig(uint32_t kernel, uint32_t source, uint32_t divider);

#ifdef __cplusplus
}
#endif

#endif /* M460_CLK_H */
