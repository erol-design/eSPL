#ifndef M460_I2C_H
#define M460_I2C_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* I2C driver, I2C0..I2C4 as master (TRM M463/M467 Rev 1.03 section 6.30,
 * Docs/v0.1_I2C_CONTRACT.md).
 *
 * Bring-up: module clock (CLK), both pins open-drain with pull-up resistors (GPIO, SYS), then
 *   I2C_StructInit -> I2C_Init
 * Transfer: I2C_MasterStart, then I2C_MasterStep until it no longer returns SPL_BUSY. One call of
 * I2C_MasterStep serves at most one event (one byte) and never waits; it may be polled by the
 * thread or called by the interrupt handler of the instance, but not by both.
 * Not in v0.1: slave, 10-bit addresses, SMBus functions, PDMA, two-level buffer.
 *
 * Hung bus (a slave without its stop condition keeps SDA low, or SCL is low): the transfer stays
 * SPL_BUSY. The caller bounds the polling, then takes the pins to GPIO open-drain, gives up to 9
 * clock pulses until SDA is high and a STOP, gives the pins back and calls I2C_Init. The same
 * sequence belongs before the first I2C_Init, because a reset can hit a slave inside a byte.
 *
 * Check level: instance, NULL and module clock checks are FULL only. Clock values, the address
 * range and the order of the calls are checked at every level.
 *
 * Interrupts: the driver does not touch the NVIC; the caller enables the line of the instance,
 * after the first I2C_MasterStart or with result set to another value than I2C_RESULT_RUNNING: a
 * transfer object of zeros reads as running.
 *
 * Concurrency: one context per instance at a time. Several users of one bus need a lock around the
 * whole transfer. */

#define I2C_BUS_HZ_MAX 1000000U
#define I2C_FILTER_MAX 15U
#define I2C_ADDRESS_MIN 0x08U /* below and above: reserved by the I2C specification */
#define I2C_ADDRESS_MAX 0x77U

/* Result of a transfer (I2C_TransferTypeDef.result). */
#define I2C_RESULT_RUNNING 0U
#define I2C_RESULT_DONE 1U
#define I2C_RESULT_NACK_ADDRESS 2U /* no slave answered, or it is busy (EEPROM write cycle) */
#define I2C_RESULT_NACK_DATA 3U    /* the slave refused byte number txDone */
#define I2C_RESULT_ARBITRATION 4U  /* another master won, or a line is disturbed */
#define I2C_RESULT_BUS_ERROR 5U    /* START or STOP at an illegal place */
#define I2C_RESULT_UNEXPECTED 6U   /* state of the chip does not fit this transfer */

typedef struct
{
    uint32_t clockHz;   /* PCLK of the instance: I2C0, 2, 4 on PCLK0, I2C1, 3 on PCLK1 */
    uint32_t busHz;     /* highest bus clock, 1..I2C_BUS_HZ_MAX; the real one is never above it */
    uint32_t filter;    /* 0..I2C_FILTER_MAX: spikes up to 3 + filter PCLK clocks are ignored */
    uint32_t interrupt; /* 1: an event that I2C_MasterStep must serve raises the interrupt */
} I2C_InitTypeDef;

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
    volatile uint32_t result; /* I2C_RESULT_* */
} I2C_TransferTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: 100 kHz, smallest filter, no interrupt. clockHz is 0 and must be set.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status I2C_StructInit(I2C_InitTypeDef *cfg);

/* Stops whatever the controller does, writes the configuration and enables it. The divider is
 * rounded so that the bus is not faster than busHz.
 * PARAM: i2c is not I2C0..I2C4, cfg is NULL (FULL); busHz, filter or interrupt out of range; the
 * divider for clockHz and busHz is not 4..1023; the filter is as wide as half a bit.
 * STATE: the module clock is off.
 * HW: CTL0, CLKDIV or TOCTL does not read back, or an old event cannot be cleared. The wake-up flag
 * is cleared but not read back; the driver never enables the wake-up. After other software has used
 * it: SYS_ResetPeripheral first, the TRM warns of wrong data while that flag is set.
 * State on failure: PARAM and STATE write nothing. HW: the controller and its interrupt are off;
 * I2C_MasterStart, and I2C_MasterStep for a running transfer, answer STATE.
 * Caller: a transfer in progress is cut without STOP, its result stays I2C_RESULT_RUNNING: do not
 * step it any further; use I2C_Disable for an orderly end. Call again after a change of PCLK. Pins
 * open-drain. */
/* Level: PARAM[F,r] HW[r] */
SPL_Status I2C_Init(I2C_T *i2c, const I2C_InitTypeDef *cfg);

/* Switches the controller off.
 * PARAM: i2c is not I2C0..I2C4.
 * STATE: the module clock is off.
 * BUSY: a transfer is in progress or its STOP is not finished, or another master uses the bus;
 * nothing written, call again.
 * Caller: bound the polling. An event after the end of a transfer (arbitration lost at the STOP)
 * keeps the answer BUSY until one more I2C_MasterStep with the finished transfer has cleared it. On
 * a hung bus use I2C_Init. */
/* Level: BUSY[r] */
SPL_Status I2C_Disable(I2C_T *i2c);

/* Requests the START of a transfer and resets its results.
 * PARAM: i2c is not I2C0..I2C4, transfer is NULL, a buffer is NULL with a length (FULL); address is
 * not I2C_ADDRESS_MIN..I2C_ADDRESS_MAX. A shifted 8-bit value outside that range is refused; one
 * inside it (0x40 for device 0x20) is a valid 7-bit address and is used as it is: the caller gives
 * the address not shifted.
 * STATE: the module clock is off (FULL); I2C_Init missing.
 * BUSY: the bus is in use, the last STOP is not finished or an event came after the end
 * (I2C_Disable); nothing written, call again.
 * State on failure: transfer is not changed.
 * Caller: tx holds at least txLength bytes, rx at least rxLength: the driver cannot check it.
 * transfer and both buffers stay valid and untouched until the result is no longer
 * I2C_RESULT_RUNNING; with the interrupt a __DMB() belongs between that and reading rx. */
/* Level: PARAM[F,r] STATE[r] BUSY[r] */
SPL_Status I2C_MasterStart(I2C_T *i2c, I2C_TransferTypeDef *transfer);

/* Serves the next event of the transfer, if there is one.
 * PARAM: i2c is not I2C0..I2C4, transfer is NULL.
 * STATE: the module clock is off (FULL); the transfer is running and the controller is off.
 * BUSY: the transfer is still running.
 * HW: it ended with an error, see transfer->result, txDone and rxDone.
 * State on failure: after HW the STOP is requested (not after a lost arbitration, the bus belongs
 * to the other master; after a bus error the controller gives the bus up without a STOP); a new
 * transfer can be started.
 * Caller: bound the time: a hung bus gives no event, and a spike on SDA while SCL is high can end
 * the transfer without one (board, HW-071): after the time-out I2C_MasterStart works again. In an
 * interrupt handler one call per interrupt; events after the end are only cleared. SPL_OK means
 * every byte was acknowledged and the STOP is requested; I2C_MasterStart and I2C_Disable return
 * SPL_BUSY until it is finished. */
/* Level: PARAM[F] STATE[r] HW[r] BUSY[r] */
SPL_Status I2C_MasterStep(I2C_T *i2c, I2C_TransferTypeDef *transfer);

/* *busy = 1: a START was seen on the bus and no STOP yet (any master), or an own request waits.
 * PARAM: i2c is not I2C0..I2C4, busy is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status I2C_IsBusy(I2C_T *i2c, uint8_t *busy);

#ifdef __cplusplus
}
#endif

#endif /* M460_I2C_H */
