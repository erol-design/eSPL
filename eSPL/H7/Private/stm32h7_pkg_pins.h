#ifndef STM32H7_PKG_PINS_H
#define STM32H7_PKG_PINS_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* Package pin table shared by GPIO and SYSCFG (Docs/v0.2_GPIO_CONTRACT.md "Paket pin tablosu",
 * HW-009). Source: DS12110 Rev 11 Table 9 (LQFP144 column, notes 3 and 4), cross-checked with
 * Figure 7 (114/114 pins) and Table 2 (114 GPIOs). Package code from SYSCFG_PKGR.PKG[3:0]
 * (RM0433 Rev 9 section 12.3.11): only 0x2 ("TQFP144" in the RM, LQFP144 in the DS) is tabled in
 * v0.2; every other code is SPL_ERR_UNSUPPORTED for the GPIO/EXTI pin checks. Private header. */

#define PKG_PORT_COUNT 11U /* GPIOA..GPIOK, index = (base - GPIOA_BASE) / 0x400 */
#define PKG_PORT_STRIDE 0x400U
#define PKG_CODE_LQFP144 0x2U

typedef struct
{
    uint32_t pkg_code;                   /* SYSCFG_PKGR.PKG[3:0] */
    uint16_t pads[PKG_PORT_COUNT];       /* pins with their own pad */
    uint16_t via_switch[PKG_PORT_COUNT]; /* pins reachable only through Pxy_C (PMCR.PxySO = 0) */
} PKG_PinTableTypeDef;

/* LQFP144 masks (contract table). PC2/PC3: no own pad, only through PC2_C (pin 28) / PC3_C
 * (pin 29) with the analog switch closed; those pads are ANA / TT_a (VDDA, not 5 V tolerant) and
 * limited to 1 mA (ERRATA ES0392 2.2.26, documentation). */
#define PKG_LQFP144_FULL_PORT 0xFFFFU
#define PKG_LQFP144_GPIOC_PADS 0xFFF3U
#define PKG_LQFP144_GPIOC_VIA_SWITCH 0x000CU
#define PKG_LQFP144_GPIOH_PADS 0x0003U
#define PKG_NO_PINS 0x0000U

static const PKG_PinTableTypeDef pkg_pin_tables[1] = {
    {PKG_CODE_LQFP144,
     {PKG_LQFP144_FULL_PORT, PKG_LQFP144_FULL_PORT, PKG_LQFP144_GPIOC_PADS, PKG_LQFP144_FULL_PORT,
      PKG_LQFP144_FULL_PORT, PKG_LQFP144_FULL_PORT, PKG_LQFP144_FULL_PORT, PKG_LQFP144_GPIOH_PADS,
      PKG_NO_PINS, PKG_NO_PINS, PKG_NO_PINS},
     {PKG_NO_PINS, PKG_NO_PINS, PKG_LQFP144_GPIOC_VIA_SWITCH, PKG_NO_PINS, PKG_NO_PINS, PKG_NO_PINS,
      PKG_NO_PINS, PKG_NO_PINS, PKG_NO_PINS, PKG_NO_PINS, PKG_NO_PINS}}};

#define PKG_PORT_INVALID 0xFFU

/* Port index 0..10 for GPIOA..GPIOK, PKG_PORT_INVALID for any other pointer. No hardware access. */
static inline uint32_t PKG_PortIndex(const GPIO_TypeDef *port)
{
    uintptr_t a = (uintptr_t)port;
    uintptr_t off;

    if ((port == NULL) || (a < (uintptr_t)GPIOA_BASE))
    {
        return PKG_PORT_INVALID;
    }
    off = a - (uintptr_t)GPIOA_BASE;
    if (((off % PKG_PORT_STRIDE) != 0U) || ((off / PKG_PORT_STRIDE) >= PKG_PORT_COUNT))
    {
        return PKG_PORT_INVALID;
    }
    return (uint32_t)(off / PKG_PORT_STRIDE);
}

/* Reads SYSCFG_PKGR. SYSCFG clock off -> SPL_ERR_STATE; code not tabled -> SPL_ERR_UNSUPPORTED. */
static inline SPL_Status PKG_GetPinTable(const PKG_PinTableTypeDef **table)
{
    uint32_t code;
    size_t i;

    if ((RCC->APB4ENR & RCC_APB4ENR_SYSCFGEN) == 0U)
    {
        return SPL_ERR_STATE;
    }
    code = SYSCFG->PKGR & SYSCFG_PKGR_PKG;
    for (i = 0U; i < (sizeof(pkg_pin_tables) / sizeof(pkg_pin_tables[0])); i++)
    {
        if (pkg_pin_tables[i].pkg_code == code)
        {
            *table = &pkg_pin_tables[i];
            return SPL_OK;
        }
    }
    return SPL_ERR_UNSUPPORTED;
}

/* SYSCFG_PMCR switch-open bits that serve the given pins of a port (RM0433 12.3.1: PA0SO bit 24,
 * PA1SO 25, PC2SO 26, PC3SO 27). Pins without a Pxy_C pad map to no bit. */
static inline uint32_t PKG_SwitchBits(uint32_t port_index, uint32_t pins)
{
    uint32_t bits = 0U;

    if (port_index == 0U)
    {
        bits |= ((pins & 0x1U) != 0U) ? SYSCFG_PMCR_PA0SO : 0U;
        bits |= ((pins & 0x2U) != 0U) ? SYSCFG_PMCR_PA1SO : 0U;
    }
    else if (port_index == 2U)
    {
        bits |= ((pins & 0x4U) != 0U) ? SYSCFG_PMCR_PC2SO : 0U;
        bits |= ((pins & 0x8U) != 0U) ? SYSCFG_PMCR_PC3SO : 0U;
    }
    else
    {
        /* no Pxy_C pad on other ports */
    }
    return bits;
}

/* Package check of `pins` (bit mask) on a port. digital = 1: a pin reachable only through an open
 * Pxy_C switch is SPL_ERR_STATE (no pad). Order: table (STATE/UNSUPPORTED), membership (PARAM),
 * switch (STATE). */
static inline SPL_Status PKG_CheckPins(uint32_t port_index, uint32_t pins, uint8_t digital)
{
    const PKG_PinTableTypeDef *t = NULL;
    SPL_Status st = PKG_GetPinTable(&t);
    uint32_t allowed;
    uint32_t sw;

    if (st != SPL_OK)
    {
        return st;
    }
    allowed = (uint32_t)t->pads[port_index] | (uint32_t)t->via_switch[port_index];
    if ((pins & ~allowed) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    sw = PKG_SwitchBits(port_index, pins & (uint32_t)t->via_switch[port_index]);
    if ((digital != 0U) && ((SYSCFG->PMCR & sw) != 0U))
    {
        return SPL_ERR_STATE;
    }
    return SPL_OK;
}

#endif /* STM32H7_PKG_PINS_H */
