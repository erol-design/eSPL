/* GPIO driver (Docs/v0.2_GPIO_CONTRACT.md). No static state, no waits. ODR is never written. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_gpio.h"
#include "stm32h7_pkg_pins.h"

#define GPIO_PIN_MASK 0xFFFFU

/* Spreads a 16-bit pin mask to a 2-bit-per-pin field mask (MODER, OSPEEDR, PUPDR). */
static uint32_t GPIO_Spread2(uint32_t pins)
{
    uint32_t out = 0U;
    uint32_t i;

    for (i = 0U; i < 16U; i++)
    {
        if ((pins & ((uint32_t)1U << i)) != 0U)
        {
            out |= (uint32_t)3U << (2U * i);
        }
    }
    return out;
}

/* Field value repeated in every selected 2-bit slot. */
static uint32_t GPIO_Fill2(uint32_t pins, uint32_t value)
{
    uint32_t out = 0U;
    uint32_t i;

    for (i = 0U; i < 16U; i++)
    {
        if ((pins & ((uint32_t)1U << i)) != 0U)
        {
            out |= value << (2U * i);
        }
    }
    return out;
}

static SPL_Status GPIO_CheckPortPins(const GPIO_TypeDef *port, uint32_t pins)
{
    SPL_REQUIRE(PKG_PortIndex(port) != PKG_PORT_INVALID, SPL_ERR_PARAM);
    SPL_REQUIRE(pins != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(pins <= GPIO_PIN_MASK, SPL_ERR_PARAM);
    return SPL_OK;
}

static uint8_t GPIO_PortClockOn(uint32_t idx)
{
    if (idx >= PKG_PORT_COUNT)
    {
        return 0U; /* unreachable: callers validate the port first (clang-tidy BitwiseShift) */
    }
    return ((RCC->AHB4ENR & ((uint32_t)RCC_AHB4ENR_GPIOAEN << idx)) != 0U) ? 1U : 0U;
}

SPL_Status GPIO_StructInit(GPIO_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->pins = 0U;
    cfg->mode = GPIO_MODE_INPUT;
    cfg->otype = GPIO_OTYPE_PP;
    cfg->speed = GPIO_SPEED_LOW;
    cfg->pull = GPIO_PULL_NONE;
    cfg->alternate = 0U;
    cfg->initial_level = 0U;
    return SPL_OK;
}

SPL_Status GPIO_Init(GPIO_TypeDef *port, const GPIO_InitTypeDef *cfg)
{
    uint32_t idx;
    uint32_t pins;
    uint32_t m2;
    uint32_t i;
    SPL_Status st;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    st = GPIO_CheckPortPins(port, cfg->pins);
    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(cfg->mode <= GPIO_MODE_ANALOG, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->otype <= GPIO_OTYPE_OD, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->speed <= GPIO_SPEED_VERY_HIGH, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->pull <= GPIO_PULL_DOWN, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->alternate <= 15U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->initial_level <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(!((cfg->mode == GPIO_MODE_ANALOG) && (cfg->pull != GPIO_PULL_NONE)),
                SPL_ERR_PARAM); /* RM0433 Table 94: analog + pull-up/pull-down is Reserved */
    idx = PKG_PortIndex(port);
    pins = cfg->pins;
    SPL_REQUIRE(GPIO_PortClockOn(idx) != 0U,
                SPL_ERR_STATE); /* port clock off: writes would be lost */
    st = PKG_CheckPins(idx, pins, (cfg->mode != GPIO_MODE_ANALOG) ? 1U : 0U);
    if (st != SPL_OK)
    {
        return st; /* STATE (SYSCFG clock, open Pxy_C switch), UNSUPPORTED, PARAM */
    }
    SPL_REQUIRE(
        !(((port->LCKR & GPIO_LCKR_LCKK) != 0U) && ((pins & (port->LCKR & GPIO_PIN_MASK)) != 0U)),
        SPL_ERR_STATE); /* locked until reset: a write would be silently ignored */

    /* RM0433 11.3.2 order: AFR, OTYPER/PUPDR/OSPEEDR, (BSRR), MODER last. */
    if (cfg->mode == GPIO_MODE_AF)
    {
        for (i = 0U; i < 16U; i++)
        {
            if ((pins & ((uint32_t)1U << i)) != 0U)
            {
                uint32_t sh = (i & 7U) * 4U;
                port->AFR[i >> 3U] =
                    (port->AFR[i >> 3U] & ~((uint32_t)0xFU << sh)) | (cfg->alternate << sh);
            }
        }
    }
    port->OTYPER = (port->OTYPER & ~pins) | ((cfg->otype != 0U) ? pins : 0U);
    m2 = GPIO_Spread2(pins);
    port->PUPDR = (port->PUPDR & ~m2) | GPIO_Fill2(pins, cfg->pull);
    port->OSPEEDR = (port->OSPEEDR & ~m2) | GPIO_Fill2(pins, cfg->speed);
    if (cfg->mode == GPIO_MODE_OUTPUT)
    {
        port->BSRR = (cfg->initial_level != 0U) ? pins : (pins << 16U);
    }
    port->MODER = (port->MODER & ~m2) | GPIO_Fill2(pins, cfg->mode);
    return SPL_OK;
}

SPL_Status GPIO_Write(GPIO_TypeDef *port, uint32_t pins, uint8_t level)
{
    SPL_Status st = GPIO_CheckPortPins(port, pins);

    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(level <= 1U, SPL_ERR_PARAM);
    port->BSRR = (level != 0U) ? pins : (pins << 16U);
    return SPL_OK;
}

SPL_Status GPIO_Toggle(GPIO_TypeDef *port, uint32_t pins)
{
    SPL_Status st = GPIO_CheckPortPins(port, pins);
    uint32_t odr;

    if (st != SPL_OK)
    {
        return st;
    }
    odr = port->ODR;
    port->BSRR = (~odr & pins) | ((odr & pins) << 16U); /* single store, ODR not written */
    return SPL_OK;
}

SPL_Status GPIO_Read(GPIO_TypeDef *port, uint32_t pins, uint16_t *value)
{
    SPL_Status st = GPIO_CheckPortPins(port, pins);

    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    *value = (uint16_t)(port->IDR & pins);
    return SPL_OK;
}

SPL_Status GPIO_Lock(GPIO_TypeDef *port, uint32_t pins)
{
    SPL_Status st = GPIO_CheckPortPins(port, pins);
    uint32_t idx;
    uint32_t lckr;

    if (st != SPL_OK)
    {
        return st;
    }
    idx = PKG_PortIndex(port);
    SPL_REQUIRE(GPIO_PortClockOn(idx) != 0U, SPL_ERR_STATE);
    st = PKG_CheckPins(idx, pins, 0U);
    if (st != SPL_OK)
    {
        return st;
    }
    lckr = port->LCKR;
    if ((lckr & GPIO_LCKR_LCKK) != 0U)
    {
        if ((pins & ~(lckr & GPIO_PIN_MASK)) == 0U)
        {
            return SPL_OK; /* already locked: idempotent, nothing written */
        }
        return SPL_ERR_STATE; /* LCK[15:0] writable only while LCKK = 0 (RM0433 11.4.8) */
    }
    /* RM0433 11.4.8 LOCK key sequence, 32-bit stores, LCK[15:0] constant. */
    port->LCKR = GPIO_LCKR_LCKK | pins;
    port->LCKR = pins;
    port->LCKR = GPIO_LCKR_LCKK | pins;
    (void)port->LCKR;
    lckr = port->LCKR; /* mandatory confirmation read (contract D-6) */
    if (((lckr & GPIO_LCKR_LCKK) == 0U) || ((lckr & GPIO_PIN_MASK) != pins))
    {
        return SPL_ERR_HW; /* sequence aborted */
    }
    return SPL_OK;
}

SPL_Status GPIO_GetPackagePins(GPIO_TypeDef *port, uint16_t *pads, uint16_t *via_switch)
{
    const PKG_PinTableTypeDef *t = NULL;
    uint32_t idx = PKG_PortIndex(port);
    SPL_Status st;

    SPL_REQUIRE(idx != PKG_PORT_INVALID, SPL_ERR_PARAM);
    SPL_REQUIRE(pads != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(via_switch != NULL, SPL_ERR_PARAM);
    st = PKG_GetPinTable(&t);
    if (st != SPL_OK)
    {
        return st;
    }
    *pads = t->pads[idx];
    *via_switch = t->via_switch[idx];
    return SPL_OK;
}
