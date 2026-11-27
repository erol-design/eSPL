#ifndef STM32H7_GPIO_H
#define STM32H7_GPIO_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* GPIO driver (RM0433 Rev 9 section 11, Docs/v0.2_GPIO_CONTRACT.md).
 *
 * Ports GPIOA..GPIOK (AHB4, D3). The pins that exist depend on the package, read at run time from
 * SYSCFG_PKGR (HW-009); v0.2 knows LQFP144 only (other package codes: SPL_ERR_UNSUPPORTED).
 * LQFP144: A, B, D..G all 16 pins; C all except PC2/PC3 own pads; H pins 0..1; I, J, K none.
 * PC2/PC3 exist only through PC2_C/PC3_C with the analog switch closed (SYSCFG_PMCR.PCxSO = 0):
 * ERRATA ES0392 2.2.26 (documentation): current through a Pxy_C pin is limited to 1 mA when the
 * switch is closed; the pads are TT_a (supplied by VDDA, not 5 V tolerant).
 *
 * Caller duties: enable the port clock (RCC_AHB4ENR) and SYSCFG clock (RCC_APB4ENR.SYSCFGEN, for
 * the package read) and read them back (METHOD 1.7); the AF number must exist on the pin
 * (DS12110 Table 10); speed versus VDD/load. Reconfiguring the debug pins (PA13, PA14, PA15, PB3,
 * PB4) disconnects the debugger. With HSE/LSE in oscillator mode PH0/PH1, PC14/PC15 configuration
 * has no effect (RM0433 11.3.14). ERRATA ES0392 2.2.30 (caller): keep PC13 static while the LSE is
 * used. ERRATA ES0392 2.2.19 (caller): a pin whose DAC channel is connected to on-chip peripherals
 * only cannot be a GPIO/AF output.
 *
 * Concurrency: GPIO_Init/GPIO_Lock are thread-only, one owner per port. GPIO_Write is safe from any
 * context (single BSRR store). GPIO_Toggle reads ODR then writes BSRR once: not atomic against
 * another writer of the same pins. ODR is never written. */

#ifdef __cplusplus
extern "C"
{
#endif

#define GPIO_MODE_INPUT 0U
#define GPIO_MODE_OUTPUT 1U
#define GPIO_MODE_AF 2U
#define GPIO_MODE_ANALOG 3U

#define GPIO_OTYPE_PP 0U
#define GPIO_OTYPE_OD 1U

#define GPIO_SPEED_LOW 0U
#define GPIO_SPEED_MEDIUM 1U
#define GPIO_SPEED_HIGH 2U
#define GPIO_SPEED_VERY_HIGH 3U

#define GPIO_PULL_NONE 0U
#define GPIO_PULL_UP 1U
#define GPIO_PULL_DOWN 2U

#define GPIO_PIN_ALL 0xFFFFU

typedef struct
{
    uint32_t pins;          /* bit mask 0x0001..0xFFFF */
    uint32_t mode;          /* GPIO_MODE_* (MODER) */
    uint32_t otype;         /* GPIO_OTYPE_* (OTYPER) */
    uint32_t speed;         /* GPIO_SPEED_* (OSPEEDR) */
    uint32_t pull;          /* GPIO_PULL_* (PUPDR; 3 is Reserved) */
    uint32_t alternate;     /* 0..15, used only when mode == GPIO_MODE_AF */
    uint32_t initial_level; /* 0/1, applied through BSRR before MODER when mode == OUTPUT */
} GPIO_InitTypeDef;

/* pins 0 (caller must fill), INPUT, PP, LOW, no pull, AF0, level 0. */
/* Level: PARAM[F] */
SPL_Status GPIO_StructInit(GPIO_InitTypeDef *cfg);

/* Write order (RM0433 11.3.2): AFR (AF mode), OTYPER, PUPDR, OSPEEDR, BSRR (output mode),
 * MODER last. PARAM: bad port/field, pins 0 or > 0xFFFF, ANALOG + pull, pin not in package.
 * STATE: port or SYSCFG clock off, Pxy_C switch open (non-analog modes), selected pin locked.
 * UNSUPPORTED: package code not tabled. Reconfiguring an active pin passes through intermediate
 * states (contract: move it to input/analog first if that matters). */
/* Level: PARAM[F] STATE[F] */
SPL_Status GPIO_Init(GPIO_TypeDef *port, const GPIO_InitTypeDef *cfg);

/* Fast path: BSRR only; port clock and package are not checked (contract D-3). */
/* Level: PARAM[F] */
SPL_Status GPIO_Write(GPIO_TypeDef *port, uint32_t pins, uint8_t level);
/* Level: PARAM[F] */
SPL_Status GPIO_Toggle(GPIO_TypeDef *port, uint32_t pins);
/* Level: PARAM[F] */
SPL_Status GPIO_Read(GPIO_TypeDef *port, uint32_t pins, uint16_t *value);

/* LCKR key sequence (RM0433 11.4.8) with mandatory read-back: SPL_ERR_HW if LCKK or LCK[15:0] do
 * not read back as expected (sequence aborted). Already locked pins: SPL_OK without writing; new
 * pins after the first lock: SPL_ERR_STATE. Call with no other LCKR access in between
 * (conservative: interrupts masked, OPEN-GPIO-8). */
/* Level: PARAM[F] STATE[F,r] HW[r] */
SPL_Status GPIO_Lock(GPIO_TypeDef *port, uint32_t pins);

/* Package masks of a port: pins with own pads and pins reachable only through a Pxy_C switch. */
/* Level: PARAM[F] */
SPL_Status GPIO_GetPackagePins(GPIO_TypeDef *port, uint16_t *pads, uint16_t *via_switch);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_GPIO_H */
