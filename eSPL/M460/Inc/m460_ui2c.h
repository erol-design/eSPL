#ifndef M460_UI2C_H
#define M460_UI2C_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* USCI0 as I2C master (TRM M463/M467 Rev 1.03 sections 6.19 and 6.22, Docs/v0.1_UI2C_CONTRACT.md).
 *
 * One more I2C port on the universal serial interface, used like the I2C driver with these
 * differences: UI2C_MasterRestart; after UI2C_Disable every function but UI2C_Init and UI2C_Disable
 * answers STATE, so the result of a finished transfer is read before it (transfer->result stays);
 * at most 400 kHz; no input filter setting. The same
 * hardware is used by UUART and USPI: only one protocol at a time, Init refuses while another one
 * is active.
 *
 * Bring-up: module clock (CLK_PERIPH_USCI0), both pins open-drain with pull-up resistors (GPIO,
 * SYS: USCI0_CLK is SCL, USCI0_DAT0 is SDA), then UI2C_StructInit -> UI2C_Init.
 * Transfer: UI2C_MasterStart, then UI2C_MasterStep until it no longer returns SPL_BUSY. A transfer
 * that writes and then reads has one more call: after the last written byte UI2C_MasterStep returns
 * SPL_WOULD_BLOCK and SCL is held low; the caller lets half a bit of time pass (1.3 us at 400 kHz,
 * 4.7 us at 100 kHz) and calls UI2C_MasterRestart. The chip cannot time this itself: it releases
 * SCL as soon as a repeated START is requested. One call of
 * UI2C_MasterStep serves at most one event (one byte) and never waits; it may be polled by the
 * thread or called by USCI0_IRQHandler, but not by both.
 * Not in v0.1: slave, monitor mode, 10-bit addresses, general call, wake-up, the time-out counter.
 *
 * Hung bus (a slave without its stop condition keeps SDA low, or SCL is low): the transfer stays
 * SPL_BUSY. The caller bounds the polling, then takes the pins to GPIO open-drain, gives up to 9
 * clock pulses until SDA is high and a STOP, gives the pins back and calls UI2C_Init. The same
 * sequence belongs before the first UI2C_Init, because a reset can hit a slave inside a byte.
 *
 * Check level: instance, NULL and module clock checks are FULL only. Clock values, the address
 * range and the order of the calls are checked at every level.
 *
 * Interrupts: the driver does not touch the NVIC; the caller enables the USCI0 line.
 *
 * Pins: giving them the USCI function can set a false START flag, before or after UI2C_Init. It is
 * no transfer and is cleared by UI2C_MasterStart.
 *
 * Concurrency: one context at a time. Several users of one bus need a lock around the whole
 * transfer. */

#define UI2C_BUS_HZ_MAX 400000U /* fast mode, TRM 6.22.2 */
#define UI2C_ADDRESS_MIN 0x08U  /* below and above: reserved by the I2C specification */
#define UI2C_ADDRESS_MAX 0x77U

/* Result of a transfer (UI2C_TransferTypeDef.result). */
#define UI2C_RESULT_RUNNING 0U
#define UI2C_RESULT_DONE 1U
#define UI2C_RESULT_NACK_ADDRESS 2U /* no slave answered, or it is busy (EEPROM write cycle) */
#define UI2C_RESULT_NACK_DATA 3U    /* the slave refused byte number txDone */
#define UI2C_RESULT_ARBITRATION 4U  /* another master won, or a line is disturbed */
#define UI2C_RESULT_BUS_ERROR 5U    /* START or STOP at an illegal place */
#define UI2C_RESULT_UNEXPECTED 6U   /* event of the chip does not fit this transfer */

typedef struct
{
    uint32_t clockHz;   /* PCLK0 */
    uint32_t busHz;     /* highest bus clock, 1..UI2C_BUS_HZ_MAX; the real one is never above it */
    uint32_t interrupt; /* 1: an event that UI2C_MasterStep must serve raises the interrupt */
} UI2C_InitTypeDef;

/* One transfer: txLength bytes are written, then (after a repeated START) rxLength bytes read.
 * Either length may be 0; both 0 only asks whether the address answers. */
typedef struct
{
    const uint8_t *tx;
    uint8_t *rx;
    uint32_t txLength;
    uint32_t rxLength;
    uint32_t address; /* 7-bit address, not shifted */
    /* written by the driver */
    volatile uint32_t txDone; /* bytes the slave acknowledged */
    volatile uint32_t rxDone; /* bytes stored in rx */
    volatile uint32_t result; /* UI2C_RESULT_* */
    volatile uint32_t phase;  /* driver only: which event comes next */
} UI2C_TransferTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: 100 kHz, no interrupt. clockHz is 0 and must be set.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status UI2C_StructInit(UI2C_InitTypeDef *cfg);

/* Takes USCI0 for the I2C protocol, also from a running or hung I2C transfer, and leaves it ready.
 * The divider is rounded so that the bus is not faster than busHz.
 * Write order: protocol off; protocol I2C; interrupts, wake-up, slave addresses off; format; clock;
 * protocol enabled; read-back; flags cleared; interrupts.
 * PARAM: ui2c is not UI2C0, cfg is NULL (FULL); busHz or interrupt out of range;
 * clockHz below 2 MHz, above 100 kHz of bus clock below 10 MHz (TRM 6.22.5); half a bit is longer
 * than 1024 clocks.
 * STATE: the module clock is off (FULL); USCI0 runs another protocol.
 * HW: a register does not read back.
 * State on failure: PARAM and STATE write nothing. HW: USCI0 without a protocol: every
 * function except UI2C_Init and UI2C_Disable answers STATE.
 * Caller: a transfer in progress is cut without STOP, its result stays UI2C_RESULT_RUNNING: do not
 * step it any further (it would take events of the next one); use UI2C_Disable for an orderly end.
 * Call again after a change of PCLK0. Pins open-drain. */
/* Level: PARAM[F,r] STATE[r] HW[r] */
SPL_Status UI2C_Init(UI2C_T *ui2c, const UI2C_InitTypeDef *cfg);

/* Interrupts off, protocol switched off.
 * PARAM: ui2c is not UI2C0.
 * STATE: the module clock is off (FULL); USCI0 runs another protocol: it is left alone.
 * BUSY: a transfer is in progress or its STOP is not finished, or another master uses the bus.
 * State on failure: nothing written.
 * Caller: bound the polling; on a hung bus use UI2C_Init first. */
/* Level: STATE[r] BUSY[r] */
SPL_Status UI2C_Disable(UI2C_T *ui2c);

/* Requests the START of a transfer and resets its results.
 * PARAM: ui2c is not UI2C0, transfer is NULL, a buffer is NULL with a length (FULL); address is not
 * UI2C_ADDRESS_MIN..UI2C_ADDRESS_MAX. A shifted 8-bit value outside that range is refused; one
 * inside it (0x40 for device 0x20) is a valid 7-bit address and is used as it is: the caller gives
 * the address not shifted.
 * STATE: the module clock is off (FULL); the I2C protocol is not active.
 * BUSY: the bus is in use or the last STOP is not finished; nothing written, call again. When it
 * stays: one more UI2C_MasterStep with the finished transfer, it serves an event that came during
 * the STOP and holds the bus; then UI2C_Init.
 * State on failure: transfer is not changed.
 * Caller: tx holds at least txLength bytes, rx at least rxLength: the driver cannot check it.
 * transfer and both buffers stay valid and untouched until the result is no longer
 * UI2C_RESULT_RUNNING; with the interrupt a __DMB() belongs between that and reading rx. */
/* Level: PARAM[F,r] STATE[r] BUSY[r] */
SPL_Status UI2C_MasterStart(UI2C_T *ui2c, UI2C_TransferTypeDef *transfer);

/* Repeated START after UI2C_MasterStep returned SPL_WOULD_BLOCK.
 * PARAM: ui2c is not UI2C0, transfer is NULL (FULL).
 * STATE: the module clock is off (FULL); the I2C protocol is not active; the transfer does not wait
 * for this call.
 * State on failure: nothing written.
 * Caller: SCL must have been low for the low time of the bus mode and the slave must have released
 * SDA, else the bus sees a STOP and the transfer gives no further event. With interrupts a timer
 * makes the call, not the handler that got SPL_WOULD_BLOCK; SMBus slaves allow 25 ms at most. */
/* Level: PARAM[F] STATE[r] */
SPL_Status UI2C_MasterRestart(UI2C_T *ui2c, UI2C_TransferTypeDef *transfer);

/* Serves the next event of the transfer, if there is one.
 * PARAM: ui2c is not UI2C0, transfer is NULL.
 * STATE: the module clock is off (FULL); the I2C protocol is not active; transfer was never given
 * to UI2C_MasterStart (an object of zeros): waiting events are cleared.
 * BUSY: the transfer is still running.
 * WOULD_BLOCK: every byte is written, SCL is held low: UI2C_MasterRestart is the next call.
 * HW: it ended with an error, see transfer->result, txDone and rxDone.
 * State on failure: after HW the STOP is requested (not after a lost arbitration, the bus belongs
 * to the other master); a new transfer can be started. Caller: bound the time: a hung bus gives no
 * event, and a spike on SDA while SCL is high can end the transfer without one (board, HW-071). In
 * an interrupt handler one call per interrupt, also after the end: late events do not change the
 * result, they are cleared, and after a lost arbitration or a bus error the bus is released. SPL_OK
 * means every byte was acknowledged and the STOP is requested; UI2C_MasterStart and UI2C_Disable
 * return SPL_BUSY until it is finished. */
/* Level: PARAM[F] STATE[r] HW[r] BUSY[r] WOULD_BLOCK[r] */
SPL_Status UI2C_MasterStep(UI2C_T *ui2c, UI2C_TransferTypeDef *transfer);

/* *busy = 1: a START was seen on the bus and no STOP yet (any master), or an own request waits.
 * PARAM: ui2c is not UI2C0, busy is NULL.
 * STATE: the module clock is off (FULL); the I2C protocol is not active.
 * Caller: none */
/* Level: PARAM[F] STATE[r] */
SPL_Status UI2C_IsBusy(UI2C_T *ui2c, uint8_t *busy);

#ifdef __cplusplus
}
#endif

#endif /* M460_UI2C_H */
