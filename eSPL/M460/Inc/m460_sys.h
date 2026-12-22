#ifndef M460_SYS_H
#define M460_SYS_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* SYS driver: register lock, reset flags, peripheral reset, pin function
 * (TRM M463/M467 Rev 1.03 section 6.2, Docs/v0.1_SYS_CONTRACT.md).
 *
 * Register lock (SYS_REGLCTL): the write-protected registers of SYS, CLK, FMC and others accept a
 * write only after the 0x59 / 0x16 / 0x88 sequence. The lock is ONE bit for the whole chip and
 * does not nest. Rule of this library (Docs/PROJECT_RULES.md R2): no driver opens or closes the
 * lock by itself. The application opens it with SYS_UnlockRegisters, calls the APIs that need it
 * (their Caller line says so) and closes it with SYS_LockRegisters. An API that needs the open
 * lock returns SPL_ERR_STATE when it is closed (FULL) and reads the written register back at
 * every level (SPL_ERR_HW when the write did not take effect).
 *
 * Caller duties: the unlock sequence is three writes; a write to any other register between them
 * (for example from an interrupt handler) aborts it, and SYS_UnlockRegisters then reports
 * SPL_ERR_HW. An interrupt handler that calls SYS_LockRegisters closes the lock under the thread:
 * keep lock ownership in one context.
 *
 * Check level: identifier, port / pin, function number, flag mask and pin ownership are checked at
 * every level. Only the NULL pointer is FULL only (caller duty at FAST).
 *
 * Concurrency: no static state. SYS_ResetPeripheral and SYS_SetPinFunction are read-modify-write
 * sequences on shared registers: thread-only, or serialised by the caller. */

/* Peripheral reset identifiers for SYS_ResetPeripheral: (register index << 8) | bit number.
 * Register index n = SYS_IPRSTn. SYS_IPRST0 is write-protected: only its module bits listed here
 * are offered, never the chip / CPU reset, and not PDMA0 / PDMA1 (16 channels with 16 owners). */
#define SYS_RESET_EMAC0 ((0U << 8) | 5U)
#define SYS_RESET_CRC ((0U << 8) | 7U)
#define SYS_RESET_HSUSBD ((0U << 8) | 10U)
#define SYS_RESET_SPIM ((0U << 8) | 14U)
#define SYS_RESET_CANFD0 ((0U << 8) | 20U)
#define SYS_RESET_CANFD1 ((0U << 8) | 21U)
#define SYS_RESET_CANFD2 ((0U << 8) | 22U)
#define SYS_RESET_CANFD3 ((0U << 8) | 23U)
#define SYS_RESET_GPIO ((1U << 8) | 1U)
#define SYS_RESET_TMR0 ((1U << 8) | 2U)
#define SYS_RESET_TMR1 ((1U << 8) | 3U)
#define SYS_RESET_TMR2 ((1U << 8) | 4U)
#define SYS_RESET_TMR3 ((1U << 8) | 5U)
#define SYS_RESET_I2C0 ((1U << 8) | 8U)
#define SYS_RESET_I2C1 ((1U << 8) | 9U)
#define SYS_RESET_I2C2 ((1U << 8) | 10U)
#define SYS_RESET_I2C3 ((1U << 8) | 11U)
#define SYS_RESET_QSPI0 ((1U << 8) | 12U)
#define SYS_RESET_SPI0 ((1U << 8) | 13U)
#define SYS_RESET_SPI1 ((1U << 8) | 14U)
#define SYS_RESET_SPI2 ((1U << 8) | 15U)
#define SYS_RESET_UART0 ((1U << 8) | 16U)
#define SYS_RESET_UART1 ((1U << 8) | 17U)
#define SYS_RESET_UART2 ((1U << 8) | 18U)
#define SYS_RESET_UART3 ((1U << 8) | 19U)
#define SYS_RESET_UART4 ((1U << 8) | 20U)
#define SYS_RESET_UART5 ((1U << 8) | 21U)
#define SYS_RESET_UART6 ((1U << 8) | 22U)
#define SYS_RESET_UART7 ((1U << 8) | 23U)
#define SYS_RESET_EADC0 ((1U << 8) | 28U)
#define SYS_RESET_I2C4 ((2U << 8) | 3U)
#define SYS_RESET_QSPI1 ((2U << 8) | 4U)
#define SYS_RESET_SPI3 ((2U << 8) | 6U)
#define SYS_RESET_SPI4 ((2U << 8) | 7U)
#define SYS_RESET_EQEI2 ((2U << 8) | 20U)
#define SYS_RESET_EQEI3 ((2U << 8) | 21U)
#define SYS_RESET_EQEI0 ((2U << 8) | 22U)
#define SYS_RESET_EQEI1 ((2U << 8) | 23U)
#define SYS_RESET_EADC1 ((2U << 8) | 31U)
#define SYS_RESET_EADC2 ((3U << 8) | 6U)
#define SYS_RESET_SPI5 ((3U << 8) | 8U)
#define SYS_RESET_SPI6 ((3U << 8) | 9U)
#define SYS_RESET_SPI7 ((3U << 8) | 10U)
#define SYS_RESET_SPI8 ((3U << 8) | 11U)
#define SYS_RESET_SPI9 ((3U << 8) | 12U)
#define SYS_RESET_SPI10 ((3U << 8) | 13U)
#define SYS_RESET_UART8 ((3U << 8) | 16U)
#define SYS_RESET_UART9 ((3U << 8) | 17U)
#define SYS_RESET_SDH0 ((0U << 8) | 6U)
#define SYS_RESET_SDH1 ((0U << 8) | 17U)
#define SYS_RESET_ACMP01 ((1U << 8) | 7U)
#define SYS_RESET_USBD ((1U << 8) | 27U)
#define SYS_RESET_I2S0 ((1U << 8) | 29U)
#define SYS_RESET_USCI0 ((2U << 8) | 8U)
#define SYS_RESET_PSIO ((2U << 8) | 10U)
#define SYS_RESET_DAC ((2U << 8) | 12U)
#define SYS_RESET_ECAP2 ((2U << 8) | 13U)
#define SYS_RESET_ECAP3 ((2U << 8) | 14U)
#define SYS_RESET_EPWM0 ((2U << 8) | 16U)
#define SYS_RESET_EPWM1 ((2U << 8) | 17U)
#define SYS_RESET_BPWM0 ((2U << 8) | 18U)
#define SYS_RESET_BPWM1 ((2U << 8) | 19U)
#define SYS_RESET_ECAP0 ((2U << 8) | 26U)
#define SYS_RESET_ECAP1 ((2U << 8) | 27U)
#define SYS_RESET_I2S1 ((2U << 8) | 29U)
#define SYS_RESET_ACMP23 ((3U << 8) | 7U)

/* Port index for SYS_SetPinFunction / SYS_GetPinFunction. */
#define SYS_PORT_A 0U
#define SYS_PORT_B 1U
#define SYS_PORT_C 2U
#define SYS_PORT_D 3U
#define SYS_PORT_E 4U
#define SYS_PORT_F 5U
#define SYS_PORT_G 6U
#define SYS_PORT_H 7U
#define SYS_PORT_I 8U
#define SYS_PORT_J 9U

/* Pin function 0 is GPIO on every pin; 1..31 select a peripheral signal (datasheet pin table). */
#define SYS_PIN_FUNCTION_GPIO 0U
#define SYS_PIN_FUNCTION_MAX 31U

/* All reset source flags of SYS_RSTSTS (write-1-to-clear). */
#define SYS_RESET_FLAGS_ALL 0x000001FFU

#ifdef __cplusplus
extern "C"
{
#endif

/* Opens the register lock: writes 0x59, 0x16, 0x88 to SYS_REGLCTL and reads the state back.
 * Already open: nothing written, result SPL_OK (a key write while the lock is open has no use and
 * a single stray key byte must not land between the protected writes of another caller).
 * HW: the lock is still closed after the sequence (sequence interrupted by another register
 * write, or the chip refused it).
 * State on failure: lock closed; no other register touched.
 * Recovery: call again with the interfering interrupt masked.
 * Caller: no write to any register between the three sequence writes (mask the interrupts that
 * write registers); close the lock with SYS_LockRegisters when the protected writes are done. */
/* Level: HW[r] */
SPL_Status SYS_UnlockRegisters(void);

/* Closes the register lock (writes 0 to SYS_REGLCTL) and reads the state back.
 * HW: the lock is still open after the write.
 * Caller: none */
/* Level: HW[r] */
SPL_Status SYS_LockRegisters(void);

/* *locked = 1 while the write-protected registers refuse writes, else 0. No side effect.
 * PARAM: locked is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status SYS_IsRegistersLocked(uint8_t *locked);

/* *flags = reset source flags of SYS_RSTSTS (SYS_RSTSTS_*_Msk bits). No side effect: the flags
 * stay set until SYS_ClearResetFlags.
 * PARAM: flags is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status SYS_GetResetFlags(uint32_t *flags);

/* Clears the given reset source flags: one direct write of the mask (write-1-to-clear register,
 * no read-modify-write), then a read-back of SYS_RSTSTS as ordering barrier.
 * PARAM: flags is 0 or has a bit outside SYS_RESET_FLAGS_ALL.
 * Caller: read the flags with SYS_GetResetFlags first; a cleared flag cannot be read again. */
/* Level: PARAM[r] */
SPL_Status SYS_ClearResetFlags(uint32_t flags);

/* Pulses the reset bit of one peripheral (set, then clear) and checks that it reads 1 after the
 * set and 0 after the clear.
 * The peripheral registers return to their reset values. DESTRUCTIVE for that peripheral.
 * PARAM: id is not one of the SYS_RESET_* identifiers.
 * STATE: register lock closed for an identifier of SYS_IPRST0 (register index 0: EMAC0, CRC,
 * HSUSBD, SPIM, SDH0, SDH1, CANFD0..CANFD3).
 * HW: the reset bit did not read 1 after the set write (no reset was made; at FAST also the closed
 * lock), or still reads 1 after the clear write.
 * State on failure: STATE: nothing written. HW: the peripheral may be held in reset (bit set).
 * Recovery: call again; a second SPL_ERR_HW is a hardware fault.
 * Caller: register lock open for the SYS_IPRST0 identifiers; the peripheral is idle (nothing in
 * flight); no other context writes the same SYS_IPRSTn register during the call (read-modify-write,
 * not atomic). */
/* Level: PARAM[r] STATE[F] HW[r] */
SPL_Status SYS_ResetPeripheral(uint32_t id);

/* Selects the function of one pin (SYS_GPx_MFPn, 5-bit field) and reads the field back.
 * A pin that already carries another peripheral function is not taken over silently: release it
 * first with SYS_PIN_FUNCTION_GPIO. Writing the function the pin already has is SPL_OK.
 * PARAM: port > SYS_PORT_J; pin > 15 or not present on that port; function > 31.
 * STATE: the pin currently has a function other than GPIO and other than the requested one
 * (checked at every level).
 * HW: the field does not read back as written.
 * State on failure: PARAM / STATE: nothing written. HW: field content as the chip left it.
 * Caller: the function number exists on that pin (datasheet pin table; not checked); no other
 * context writes the same SYS_GPx_MFPn register during the call (read-modify-write). */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status SYS_SetPinFunction(uint32_t port, uint32_t pin, uint32_t function);

/* *function = current function number of the pin (0 = GPIO). No side effect.
 * PARAM: port > SYS_PORT_J; pin > 15 or not present on that port; function is NULL.
 * Caller: none */
/* Level: PARAM[F,r] */
SPL_Status SYS_GetPinFunction(uint32_t port, uint32_t pin, uint32_t *function);

#ifdef __cplusplus
}
#endif

#endif /* M460_SYS_H */
