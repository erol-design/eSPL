/* GPIO driver, see Inc/m460_gpio.h and Docs/v0.1_GPIO_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_gpio.h"
#include "m460_priv.h"

#define GPIO_PORT_STRIDE 0x40U

M460_STATIC_ASSERT((GPIOJ_BASE - GPIOA_BASE) == ((M460_PORT_COUNT - 1U) * GPIO_PORT_STRIDE),
                   gpio_port_block);
M460_STATIC_ASSERT(sizeof(GPIO_T) <= GPIO_PORT_STRIDE, gpio_port_stride);
#define GPIO_INVALID_PORT 0xFFU

/* Port index 0..9 of a GPIO_T pointer, GPIO_INVALID_PORT for any other pointer. Pure. */
static uint32_t GPIO_PortIndex(const GPIO_T *port)
{
    uintptr_t address = (uintptr_t)port;
    uintptr_t offset = address - (uintptr_t)GPIOA_BASE;

    if ((address < (uintptr_t)GPIOA_BASE) || ((offset % GPIO_PORT_STRIDE) != 0U) ||
        ((offset / GPIO_PORT_STRIDE) >= M460_PORT_COUNT))
    {
        return GPIO_INVALID_PORT;
    }
    return (uint32_t)(offset / GPIO_PORT_STRIDE);
}

/* 1 when pins is a non-empty set of pins that exist on the port (port may be invalid: 0). */
static uint32_t GPIO_PinsValid(const GPIO_T *port, uint32_t pins)
{
    uint32_t mask = M460_PortPinMask(GPIO_PortIndex(port));
    return ((pins != 0U) && ((pins & ~mask) == 0U)) ? 1U : 0U;
}

/* 1 when the clock of a valid port is on (GPIOA..H: CLK_AHBCLK0[24..31], I, J: CLK_AHBCLK1). */
static uint32_t GPIO_PortClockOn(const GPIO_T *port)
{
    uint32_t index = GPIO_PortIndex(port);
    uint32_t on;

    if (index < 8U)
    {
        on = CLK->AHBCLK0 & (1U << (24U + index));
    }
    else
    {
        on = CLK->AHBCLK1 & (1U << (24U + (index - 8U)));
    }
    return (on != 0U) ? 1U : 0U;
}

/* Spreads a 2-bit code over the 2-bit fields of the selected pins. */
static uint32_t GPIO_Spread2(uint32_t pins, uint32_t code)
{
    uint32_t value = 0U;
    uint32_t pin;

    for (pin = 0U; pin < 16U; pin++)
    {
        if ((pins & (1U << pin)) != 0U)
        {
            value |= code << (pin * 2U);
        }
    }
    return value;
}

SPL_Status GPIO_StructInit(GPIO_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->pins = 0U;
    cfg->role = GPIO_PIN_ROLE_INPUT;
    cfg->pull = GPIO_PULL_NONE;
    cfg->slew = GPIO_SLEW_NORMAL;
    cfg->level = 1U;
    return SPL_OK;
}

SPL_Status GPIO_Init(GPIO_T *port, const GPIO_InitTypeDef *cfg)
{
    uint32_t fields;

    SPL_REQUIRE(GPIO_PortIndex(port) != GPIO_INVALID_PORT, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (GPIO_PinsValid(port, cfg->pins) == 0U)
    {
        return SPL_ERR_PARAM; /* not a port, or a pin it does not have */
    }
    if ((cfg->role > GPIO_PIN_ROLE_QUASI) || (cfg->pull > GPIO_PULL_DOWN) ||
        (cfg->slew > GPIO_SLEW_FAST))
    {
        return SPL_ERR_PARAM; /* would spill into the next pin field */
    }
    if (cfg->level > 1U)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(GPIO_PortClockOn(port) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((cfg->role == GPIO_PIN_ROLE_INPUT) || ((port->DATMSK & cfg->pins) == 0U),
                SPL_ERR_STATE); /* masked latch write would be ignored */

    fields = GPIO_Spread2(cfg->pins, 3U);
    /* 1. output latch first: the pin drives the requested level when it becomes an output */
    if (cfg->role != GPIO_PIN_ROLE_INPUT)
    {
        port->DOUT = (port->DOUT & ~cfg->pins) | ((cfg->level != 0U) ? cfg->pins : 0U);
    }
    /* 2. pull, slew, digital input path on (DINOFF bit n + 16 = 0) */
    port->PUSEL = (port->PUSEL & ~fields) | GPIO_Spread2(cfg->pins, cfg->pull);
    port->SLEWCTL = (port->SLEWCTL & ~fields) | GPIO_Spread2(cfg->pins, cfg->slew);
    port->DINOFF &= ~(cfg->pins << 16);
    /* 3. role last */
    port->MODE = (port->MODE & ~fields) | GPIO_Spread2(cfg->pins, cfg->role);
    return SPL_OK;
}

SPL_Status GPIO_Write(GPIO_T *port, uint32_t pins, uint32_t level)
{
    if (GPIO_PinsValid(port, pins) == 0U)
    {
        return SPL_ERR_PARAM; /* not a port, or a pin it does not have */
    }
    if (level > 1U)
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(GPIO_PortClockOn(port) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((port->DATMSK & pins) == 0U, SPL_ERR_STATE);
    port->DOUT = (port->DOUT & ~pins) | ((level != 0U) ? pins : 0U);
    return SPL_OK;
}

SPL_Status GPIO_WritePin(GPIO_T *port, uint32_t pin, uint32_t level)
{
    volatile uint32_t *pdio;

    if ((pin > 15U) || (GPIO_PinsValid(port, 1U << (pin & 15U)) == 0U))
    {
        return SPL_ERR_PARAM; /* port and pin form the register address */
    }
    if (level > 1U)
    {
        return SPL_ERR_PARAM; /* bit 0 decides: 2 would drive the pin low */
    }
    SPL_REQUIRE(GPIO_PortClockOn(port) != 0U, SPL_ERR_STATE);
    /* The hardware does not apply Px_DATMSK to the pin data register (board, HW-015). */
    SPL_REQUIRE((port->DATMSK & (1U << pin)) == 0U, SPL_ERR_STATE);
    pdio = (volatile uint32_t *)(GPIO_PIN_DATA_BASE + (GPIO_PortIndex(port) * GPIO_PORT_STRIDE) +
                                 (pin * 4U));
    *pdio = level; /* one store: atomic */
    return SPL_OK;
}

SPL_Status GPIO_Toggle(GPIO_T *port, uint32_t pins)
{
    if (GPIO_PinsValid(port, pins) == 0U)
    {
        return SPL_ERR_PARAM; /* not a port, or a pin it does not have */
    }
    SPL_REQUIRE(GPIO_PortClockOn(port) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((port->DATMSK & pins) == 0U, SPL_ERR_STATE);
    port->DOUT ^= pins; /* latch, not pin level */
    return SPL_OK;
}

SPL_Status GPIO_Read(GPIO_T *port, uint32_t pins, uint32_t *value)
{
    if (GPIO_PinsValid(port, pins) == 0U)
    {
        return SPL_ERR_PARAM; /* not a port, or a pin it does not have */
    }
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(GPIO_PortClockOn(port) != 0U, SPL_ERR_STATE);
    *value = port->PIN & pins;
    return SPL_OK;
}

SPL_Status GPIO_InterruptConfig(GPIO_T *port, uint32_t pins, uint32_t trigger)
{
    uint32_t enable = 0U;

    if (GPIO_PinsValid(port, pins) == 0U)
    {
        return SPL_ERR_PARAM; /* not a port, or a pin it does not have */
    }
    if (trigger > GPIO_TRIGGER_HIGH)
    {
        return SPL_ERR_PARAM; /* would leave the interrupt off and report success */
    }
    SPL_REQUIRE(GPIO_PortClockOn(port) != 0U, SPL_ERR_STATE);

    /* INTEN: bit n = falling edge / low level, bit n + 16 = rising edge / high level */
    if ((trigger == GPIO_TRIGGER_FALLING) || (trigger == GPIO_TRIGGER_BOTH) ||
        (trigger == GPIO_TRIGGER_LOW))
    {
        enable |= pins;
    }
    if ((trigger == GPIO_TRIGGER_RISING) || (trigger == GPIO_TRIGGER_BOTH) ||
        (trigger == GPIO_TRIGGER_HIGH))
    {
        enable |= pins << 16;
    }
    /* 1. off  2. type  3. clear stale pending flags  4. on */
    port->INTEN &= ~(pins | (pins << 16));
    if ((trigger == GPIO_TRIGGER_LOW) || (trigger == GPIO_TRIGGER_HIGH))
    {
        port->INTTYPE |= pins;
    }
    else
    {
        port->INTTYPE &= ~pins;
    }
    port->INTSRC = pins; /* write-1-to-clear: direct write */
    if ((port->INTSRC & pins) != 0U)
    {
        /* not cleared: Px_DBCTL.ICLKON = 0 stops the detector of a pin whose enables are off
         * (TRM p. 580); enabled now, the old flag would fire at once. The pins stay off. */
        return SPL_ERR_STATE;
    }
    if (enable != 0U)
    {
        port->INTEN |= enable;
    }
    return SPL_OK;
}

SPL_Status GPIO_GetInterruptFlags(GPIO_T *port, uint32_t *flags)
{
    if (GPIO_PortIndex(port) == GPIO_INVALID_PORT)
    {
        return SPL_ERR_PARAM; /* not a port: would read another register */
    }
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(GPIO_PortClockOn(port) != 0U, SPL_ERR_STATE);
    *flags = port->INTSRC & M460_PortPinMask(GPIO_PortIndex(port));
    return SPL_OK;
}

SPL_Status GPIO_ClearInterruptFlags(GPIO_T *port, uint32_t pins)
{
    if (GPIO_PinsValid(port, pins) == 0U)
    {
        return SPL_ERR_PARAM; /* not a port, or a pin it does not have */
    }
    SPL_REQUIRE(GPIO_PortClockOn(port) != 0U, SPL_ERR_STATE);
    port->INTSRC = pins; /* write-1-to-clear: direct write of the mask */
    (void)port->INTSRC;  /* read-back: request removed before the handler returns (METHOD 1.7) */
    return SPL_OK;
}
