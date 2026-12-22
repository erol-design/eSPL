#ifndef M460_GPIO_H
#define M460_GPIO_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* GPIO driver (TRM M463/M467 Rev 1.03 section 6.8, Docs/v0.1_GPIO_CONTRACT.md).
 *
 * Ports PA..PJ. Pins that exist: A, B, E, G, H 0..15; C, D 0..14; F 0..11; I 6..15; J 0..13.
 * The pin function (GPIO or a peripheral signal) is not part of this driver: SYS_SetPinFunction.
 *
 * Caller duties: enable the port clock (CLK_EnablePeripheralClock) before any call; the driver
 * checks it (FULL). Reconfiguring the debug pins PF0 / PF1 disconnects the debugger. PF2..PF5 are
 * crystal pins while HXT / LXT run. PF4..PF11: after a power-down with an RTC register written the
 * chip gives them to the RTC domain (RTC_LXTCTL.IOCTLSEL, see m460_rtc.h); GPIO_Init on them then
 * answers OK without effect.
 *
 * Check level: port, pins, level, role, pull, slew and trigger are checked at every level. FULL
 * only (caller duty at FAST): NULL cfg / output pointers, port clock on, Px_DATMSK.
 *
 * Concurrency: GPIO_Init, GPIO_Write, GPIO_Toggle and GPIO_InterruptConfig are read-modify-write
 * sequences on port registers: not atomic against another writer of the same port (thread and
 * interrupt handler sharing a port must be serialised by the caller). GPIO_WritePin is one store
 * to the pin data register: safe from any context. The output latch (Px_DOUT) is the source of
 * GPIO_Toggle, never the pin level. */

#define GPIO_PIN_ROLE_INPUT 0U      /* high impedance input */
#define GPIO_PIN_ROLE_PUSH_PULL 1U  /* push-pull output */
#define GPIO_PIN_ROLE_OPEN_DRAIN 2U /* open-drain output */
#define GPIO_PIN_ROLE_QUASI 3U      /* quasi-bidirectional */

#define GPIO_PULL_NONE 0U
#define GPIO_PULL_UP 1U
#define GPIO_PULL_DOWN 2U

#define GPIO_SLEW_NORMAL 0U
#define GPIO_SLEW_HIGH 1U
#define GPIO_SLEW_FAST 2U

#define GPIO_TRIGGER_NONE 0U    /* interrupt off, pending flag cleared */
#define GPIO_TRIGGER_FALLING 1U /* falling edge */
#define GPIO_TRIGGER_RISING 2U  /* rising edge */
#define GPIO_TRIGGER_BOTH 3U    /* both edges */
#define GPIO_TRIGGER_LOW 4U     /* low level */
#define GPIO_TRIGGER_HIGH 5U    /* high level */

/* Every member is used: fill the struct with GPIO_StructInit, then change the members needed. */
typedef struct
{
    uint32_t pins; /* bit n = pin n; at least one pin, only pins that exist on the port */
    uint8_t role;  /* GPIO_PIN_ROLE_* */
    uint8_t pull;  /* GPIO_PULL_* */
    uint8_t slew;  /* GPIO_SLEW_* */
    uint8_t level; /* 0 / 1: output latch written before the pin becomes an output */
} GPIO_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg with the reset-like configuration: no pins, input, no pull, normal slew, level 1.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status GPIO_StructInit(GPIO_InitTypeDef *cfg);

/* Configures the pins of one port. Write order: output latch (roles other than input), pull,
 * slew, digital input path on, role last, so an output pin drives the requested level from its
 * first moment. Not touched: interrupt, de-bounce, Schmitt trigger, write mask, pin function.
 * PARAM: port is not PA..PJ; cfg is NULL; pins is 0 or names a pin the port does not have;
 * role, pull, slew or level out of range.
 * STATE: port clock off; a selected pin is masked in Px_DATMSK (its latch write would be
 * ignored).
 * State on failure: nothing written.
 * Caller: port clock enabled; no other context writes the same port registers during the call
 * (read-modify-write); second call with other parameters simply reconfigures the pins. A pull-down
 * on an open-drain pin is accepted and has no effect (the output pulls low itself). */
/* Level: PARAM[F,r] STATE[F] */
SPL_Status GPIO_Init(GPIO_T *port, const GPIO_InitTypeDef *cfg);

/* Sets (level 1) or clears (level 0) the output latch of the given pins (Px_DOUT).
 * PARAM: port is not PA..PJ; pins is 0 or names a pin the port does not have; level > 1.
 * STATE: port clock off; a selected pin is masked in Px_DATMSK.
 * State on failure: nothing written.
 * Caller: read-modify-write of Px_DOUT, not atomic: another context that writes pins of the same
 * port with GPIO_Write / GPIO_Toggle can lose its update; use GPIO_WritePin for a pin shared
 * with an interrupt handler. */
/* Level: PARAM[r] STATE[F] */
SPL_Status GPIO_Write(GPIO_T *port, uint32_t pins, uint32_t level);

/* Writes one pin through its pin data register: a single store, atomic.
 * PARAM: port is not PA..PJ; pin > 15 or not present on the port; level > 1.
 * STATE: port clock off; the pin is masked in Px_DATMSK. The hardware does not apply the mask to
 * the pin data register (measured on the board), so the driver refuses the write, as GPIO_Write
 * does.
 * Caller: at FAST the pin is not masked in Px_DATMSK (the write would go through). */
/* Level: PARAM[r] STATE[F] */
SPL_Status GPIO_WritePin(GPIO_T *port, uint32_t pin, uint32_t level);

/* Inverts the output latch of the given pins. The latch is read, never the pin level, so an
 * open-drain pin held low from outside still toggles its latch.
 * PARAM: port is not PA..PJ; pins is 0 or names a pin the port does not have.
 * STATE: port clock off; a selected pin is masked in Px_DATMSK.
 * State on failure: nothing written.
 * Caller: as GPIO_Write (read-modify-write of Px_DOUT, not atomic). */
/* Level: PARAM[r] STATE[F] */
SPL_Status GPIO_Toggle(GPIO_T *port, uint32_t pins);

/* *value = pin levels (Px_PIN) of the given pins, other bits 0. No side effect.
 * PARAM: port is not PA..PJ; pins is 0 or names a pin the port does not have; value is NULL.
 * STATE: port clock off.
 * Caller: a pin whose digital input path is off reads 0. */
/* Level: PARAM[F,r] STATE[F] */
SPL_Status GPIO_Read(GPIO_T *port, uint32_t pins, uint32_t *value);

/* Sets the interrupt trigger of the given pins. Order: interrupt enables of the pins off, trigger
 * type written, pending flags of the pins cleared and read back (a stale latched flag never fires
 * the new configuration), enables on. GPIO_TRIGGER_NONE stops after the clear: disabled pins
 * leave no pending flag behind. The NVIC line of the port is not touched.
 * PARAM: port is not PA..PJ; pins is 0 or names a pin the port does not have; trigger out of
 * range.
 * STATE: port clock off (FULL); a flag of the pins is still set after the clear (every level):
 * with Px_DBCTL.ICLKON = 0 the edge detector of a pin whose enables are off is stopped and its
 * flag cannot be cleared (TRM p. 580; reset value of DBCTL 0x20: ICLKON = 1).
 * State on failure: PARAM and port clock: nothing written. Flag not cleared: the enables of the
 * pins are off, the trigger type is written, nothing is enabled.
 * Caller: port clock enabled; NVIC enable / priority of the port interrupt; the port interrupt
 * handler is not running on these pins during the call (mask the NVIC line when reconfiguring a
 * live pin). The driver does not write ICLKON: an application that clears it for power sets it
 * again before this call. */
/* Level: PARAM[r] STATE[F,r] */
SPL_Status GPIO_InterruptConfig(GPIO_T *port, uint32_t pins, uint32_t trigger);

/* *flags = pending interrupt flags of the port (Px_INTSRC). No side effect: flags stay set
 * until GPIO_ClearInterruptFlags.
 * PARAM: port is not PA..PJ; flags is NULL.
 * STATE: port clock off.
 * Caller: none */
/* Level: PARAM[F,r] STATE[F] */
SPL_Status GPIO_GetInterruptFlags(GPIO_T *port, uint32_t *flags);

/* Clears the given pending flags: one direct write of the mask (write-1-to-clear register, no
 * read-modify-write: flags of other pins are not lost), then a read-back as ordering barrier so
 * the interrupt request is gone before the handler returns.
 * PARAM: port is not PA..PJ; pins is 0 or names a pin the port does not have.
 * STATE: port clock off.
 * Caller: clear only the flags that were read and handled. */
/* Level: PARAM[r] STATE[F] */
SPL_Status GPIO_ClearInterruptFlags(GPIO_T *port, uint32_t pins);

#ifdef __cplusplus
}
#endif

#endif /* M460_GPIO_H */
