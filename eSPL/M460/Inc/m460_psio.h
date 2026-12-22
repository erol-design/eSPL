#ifndef M460_PSIO_H
#define M460_PSIO_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* Programmable serial I/O driver (TRM M463/M467 Rev 1.03 section 6.32, Docs/v0.1_PSIO_CONTRACT.md).
 *
 * Four slot controllers count a sequence of up to eight slots, each 1..15 clocks long. Every one of
 * the eight pins follows one controller and has one action for each slot: drive a level, send the
 * next data bit, take an input bit. A part of the sequence, or all of it, can repeat. So protocols
 * without a module of their own (one wire buses, infrared, LED chains) run without the core.
 *
 * Bring-up: kernel clock (CLK_KERNEL_PSIO), CLK_PERIPH_PSIO clock, PSIO_PinConfig for each pin,
 * then SYS_SetPinFunction (the pin has its initial level at once), PSIO_SequenceConfig,
 * PSIO_WritePin for pins that send, PSIO_StartSequence.
 * After a change of the kernel clock divider wait for one clock of the old divider before the first
 * call: a sequence started earlier can be busy for ever without moving a pin (HW-082).
 * Run time: PSIO_GetState, or PSIO_FLAG_DONE with its interrupt (PSIO_IRQn).
 *
 * Data: one word of outWidth or inWidth bits for each run of as many data slots. With depth n the
 * buffer holds n words at bits 0, 8, 16, 24 (width up to 8) or 0, 16 (width up to 16) and is
 * written and read as a whole. A pin that has to send without data stops its controller and sets
 * PSIO_ERROR_UNDERFLOW; a full input buffer the same with PSIO_ERROR_OVERFLOW.
 *
 * A pin that drives goes high in a slot with an input action, whatever its rest levels are
 * (HW-060); without an action it keeps its level. So a pin cannot receive its own data, and a pin
 * that receives from another driver is switched to input or open-drain in that slot.
 *
 * Inputs reach the buffer 4 clocks late: the last word can come after the controller rests. After a
 * change from output to input inside a sequence the slot that reads must be at least 6 clocks long,
 * 8 with an answer of the other side (TRM Figure 6.32-8).
 *
 * Not in v0.1: PDMA.
 *
 * Check level: instance, NULL and module clock checks are FULL only. Numbers of pins, controllers
 * and slots, all settings, and "only while the controller rests" are checked at every level.
 *
 * Concurrency: one context for all functions, or the interrupt masked around them. PSIO_WritePin,
 * PSIO_ReadPin, PSIO_ReadPinErrors, PSIO_ClearPinErrors, PSIO_ReadLevels, PSIO_GetState,
 * PSIO_ReadFlags, PSIO_ClearFlags and PSIO_SetInterrupts may be called from the interrupt handler;
 * then the thread calls PSIO_SetInterrupts with the interrupt masked. */

#define PSIO_PIN_COUNT 8U
#define PSIO_CONTROLLER_COUNT 4U
#define PSIO_SLOT_COUNT 8U
#define PSIO_SLOT_NONE 8U

/* PSIO_PinTypeDef.mode, switchMode */
#define PSIO_IO_INPUT 0U
#define PSIO_IO_PUSH_PULL 1U
#define PSIO_IO_OPEN_DRAIN 2U
#define PSIO_IO_QUASI 3U

/* PSIO_PinTypeDef.initial, interval */
#define PSIO_REST_LOW 0U
#define PSIO_REST_HIGH 1U
#define PSIO_REST_KEEP 2U   /* last level */
#define PSIO_REST_TOGGLE 3U /* opposite of the last level */

/* PSIO_PinTypeDef.action */
#define PSIO_ACTION_NONE 0U
#define PSIO_ACTION_LOW 1U
#define PSIO_ACTION_HIGH 2U
#define PSIO_ACTION_SEND 3U /* next bit of the output data */
#define PSIO_ACTION_TOGGLE 4U
#define PSIO_ACTION_RECEIVE 5U       /* next bit of the input data */
#define PSIO_ACTION_SAMPLE 6U        /* level to the levels of PSIO_ReadLevels, at most 8 */
#define PSIO_ACTION_SAMPLE_UPDATE 7U /* the same, then all levels become readable */

/* PSIO_SequenceTypeDef.repeat */
#define PSIO_REPEAT_ENDLESS 63U /* until PSIO_StopSequence or a data error */

/* PSIO_StartSequence */
#define PSIO_START_NOW 0U
#define PSIO_START_FALLING                                                                         \
    1U /* edge of any pin of the controller, then the level 2 clocks long                          \
        */
#define PSIO_START_RISING 2U
#define PSIO_START_ANY_EDGE 3U

/* PSIO_GetState */
#define PSIO_STATE_RUNNING 1U
#define PSIO_STATE_ARMED 2U /* waits for an edge, also while and after it runs */
#define PSIO_STATE_INITIAL                                                                         \
    4U /* 1: the pins show their initial level, 0: the interval level after a run */

/* Flags and interrupts */
#define PSIO_FLAG_SLOT(event) ((uint32_t)1U << (event)) /* 0 and 1, see PSIO_SetSlotEvent */
#define PSIO_FLAG_ERROR 0x08U /* some pin has an error; PSIO_ClearPinErrors */
#define PSIO_FLAG_DONE(controller) ((uint32_t)1U << ((controller) + 4U))
#define PSIO_FLAGS_ALL 0xFBU

/* PSIO_ReadPinErrors */
#define PSIO_ERROR_OVERFLOW 1U  /* an input word was lost */
#define PSIO_ERROR_UNDERFLOW 2U /* no output word was there */
#define PSIO_ERROR_LEVELS 4U    /* PSIO_ReadLevels was not called in time */

typedef struct
{
    uint8_t ticks[PSIO_SLOT_COUNT]; /* 1..15 clocks; 0: not used, and no used slot behind it */
    uint32_t repeat;                /* 1..62: rounds more of firstSlot..lastSlot, 0: off, ENDLESS */
    uint32_t firstSlot;
    uint32_t lastSlot;
    uint32_t cyclic; /* 1: the whole sequence starts again at its end */
} PSIO_SequenceTypeDef;

typedef struct
{
    uint32_t controller;             /* 0..3 */
    uint32_t mode;                   /* PSIO_IO_* at rest and until the first switch of a run */
    uint32_t initial;                /* PSIO_REST_* before the first run and after PSIO_RestPins */
    uint32_t interval;               /* PSIO_REST_* after a run */
    uint8_t action[PSIO_SLOT_COUNT]; /* PSIO_ACTION_* in each slot */
    uint32_t switchSlot[2];          /* from this slot on switchMode; needs an action there; NONE.
                                        A later round (repeat, cyclic) does not go back to mode by
                                        itself (HW-073): switch back in its first slot */
    uint32_t switchMode[2];
    uint32_t outWidth; /* 1..32 bits */
    uint32_t outDepth; /* 1..4 words, 1..2 above 8 bits, 1 above 16 bits */
    uint32_t inWidth;
    uint32_t inDepth;
    uint32_t msbFirst; /* both directions */
} PSIO_PinTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* One slot of one clock, no repetition.
 * PARAM: cfg is NULL (FULL).
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status PSIO_SequenceStructInit(PSIO_SequenceTypeDef *cfg);

/* Controller 0, input, no action, low at rest, 8 bits, one word, LSB first.
 * PARAM: cfg is NULL (FULL).
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status PSIO_PinStructInit(PSIO_PinTypeDef *cfg);

/* Slots and repetition of a controller; the pins keep their level.
 * PARAM: psio is not PSIO, cfg is NULL (FULL); controller above 3; a length above 15, no first
 * slot, a gap between used slots; repetition of slots that are not used or in wrong order.
 * STATE: the module clock is off (FULL); the controller is armed.
 * BUSY: the controller runs.
 * HW: the setting does not read back.
 * State on failure: PARAM, STATE and BUSY write nothing. HW: the controller is not configured,
 * PSIO_StartSequence answers STATE for it.
 * Caller: none */
/* Level: PARAM[F,r] STATE[r] HW[r] BUSY[r] */
SPL_Status PSIO_SequenceConfig(PSIO_T *psio, uint32_t controller, const PSIO_SequenceTypeDef *cfg);

/* Takes a pin into use and empties its input buffer. A word that still waits for the output stays
 * and is sent first (PSIO_WritePin: WOULD_BLOCK); only SYS_ResetPeripheral discards it (HW-060).
 * Write order: pin off; data format; slots; actions; controller, levels and modes with the enable.
 * PARAM: psio is not PSIO, cfg is NULL (FULL); pin above 7; a field outside its range; a change of
 * the mode in a slot without an action, or two in one slot; an action that the mode of its slot
 * cannot do: an input pin does not drive, a push-pull pin does not read. This covers the first
 * round only: whether later rounds come is a setting of the controller, and the mode stays switched
 * then (PSIO_PinTypeDef.switchSlot).
 * STATE: the module clock is off (FULL); the old or the new controller of the pin is armed.
 * BUSY: one of them runs.
 * HW: a register does not read back.
 * State on failure: PARAM, STATE and BUSY write nothing. HW: the pin is off, the data functions of
 * this pin answer STATE.
 * Caller: an output drives its initial level as soon as the pin function is selected. */
/* Level: PARAM[F,r] STATE[r] HW[r] BUSY[r] */
SPL_Status PSIO_PinConfig(PSIO_T *psio, uint32_t pin, const PSIO_PinTypeDef *cfg);

/* Takes a pin out of use.
 * PARAM: psio is not PSIO (FULL); pin above 7.
 * STATE: the module clock is off (FULL); the controller of the pin is armed.
 * BUSY: the controller of the pin runs.
 * State on failure: nothing written.
 * Caller: give the pin function back first, or the level of the pin is undefined. */
/* Level: PARAM[r] STATE[r] BUSY[r] */
SPL_Status PSIO_PinDisable(PSIO_T *psio, uint32_t pin);

/* Starts the controller, or arms it for an edge (PSIO_START_*). Clears its done flag.
 * PARAM: psio is not PSIO (FULL); controller above 3; unknown start.
 * STATE: the module clock is off (FULL); no PSIO_SequenceConfig; already armed.
 * BUSY: the controller runs.
 * State on failure: nothing written.
 * Caller: the data of pins that send is written, the data of the last run is read: the start
 * empties the input buffers. PSIO_ERROR_OVERFLOW and UNDERFLOW go with the start, PSIO_ERROR_LEVELS
 * stays until PSIO_ClearPinErrors. Open-drain and quasi pins see an edge only with a high rest
 * level. */
/* Level: PARAM[r] STATE[r] BUSY[r] */
SPL_Status PSIO_StartSequence(PSIO_T *psio, uint32_t controller, uint32_t start);

/* Not armed any more; a running sequence ends after its present round.
 * PARAM: psio is not PSIO (FULL); controller above 3.
 * STATE: the module clock is off (FULL).
 * Caller: finished when PSIO_STATE_RUNNING is 0. */
/* Level: PARAM[r] */
SPL_Status PSIO_StopSequence(PSIO_T *psio, uint32_t controller);

/* Pins of the controller to their initial level instead of the interval level.
 * PARAM: psio is not PSIO (FULL); controller above 3.
 * STATE: the module clock is off (FULL); the controller is armed.
 * BUSY: the controller runs.
 * Caller: 4 clocks of the module before the next PSIO_StartSequence. An earlier
 * start gives a wrong first round without an error (HW-060); the driver does not wait. */
/* Level: PARAM[r] STATE[r] BUSY[r] */
SPL_Status PSIO_RestPins(PSIO_T *psio, uint32_t controller);

/* *state = PSIO_STATE_*.
 * PARAM: psio is not PSIO, state is NULL (FULL); controller above 3.
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[F,r] */
SPL_Status PSIO_GetState(PSIO_T *psio, uint32_t controller, uint32_t *state);

/* Fills the output buffer of a pin (outDepth words).
 * PARAM: psio is not PSIO (FULL); pin above 7.
 * STATE: the module clock is off (FULL); the pin is not in use.
 * WOULD_BLOCK: the buffer is still full, nothing written.
 * Caller: the next words before the last bit of the present ones is out. */
/* Level: PARAM[r] STATE[r] WOULD_BLOCK[r] */
SPL_Status PSIO_WritePin(PSIO_T *psio, uint32_t pin, uint32_t data);

/* Takes the input buffer of a pin (inDepth words) and empties it.
 * PARAM: psio is not PSIO, data is NULL (FULL); pin above 7.
 * STATE: the module clock is off (FULL); the pin is not in use.
 * WOULD_BLOCK: the buffer is not full yet; *data is not changed.
 * Caller: before the next word is complete; after a run, WOULD_BLOCK for up to 4 clocks. A partly
 * filled buffer cannot be seen. */
/* Level: PARAM[F,r] STATE[r] WOULD_BLOCK[r] */
SPL_Status PSIO_ReadPin(PSIO_T *psio, uint32_t pin, uint32_t *data);

/* Levels taken by PSIO_ACTION_SAMPLE up to the last PSIO_ACTION_SAMPLE_UPDATE, the latest in bit 0.
 * PARAM: psio is not PSIO, levels is NULL (FULL); pin above 7.
 * STATE: the module clock is off (FULL); the pin is not in use.
 * WOULD_BLOCK: no update since the last call; *levels is not changed.
 * Caller: before the next update. */
/* Level: PARAM[F,r] STATE[r] WOULD_BLOCK[r] */
SPL_Status PSIO_ReadLevels(PSIO_T *psio, uint32_t pin, uint32_t *levels);

/* *errors = PSIO_ERROR_* of a pin; nothing is cleared.
 * PARAM: psio is not PSIO, errors is NULL (FULL); pin above 7.
 * STATE: the module clock is off (FULL).
 * Caller: an overflow or underflow has stopped the controller. */
/* Level: PARAM[F,r] */
SPL_Status PSIO_ReadPinErrors(PSIO_T *psio, uint32_t pin, uint32_t *errors);

/* Clears all errors of a pin. PSIO_FLAG_ERROR falls with the last error of all pins.
 * PARAM: psio is not PSIO (FULL); pin above 7.
 * STATE: the module clock is off (FULL).
 * Caller: the data of the cut run is incomplete. */
/* Level: PARAM[r] */
SPL_Status PSIO_ClearPinErrors(PSIO_T *psio, uint32_t pin);

/* Event 0 or 1: PSIO_FLAG_SLOT at the end of a slot of a controller, in every round.
 * PARAM: psio is not PSIO (FULL); event above 1; controller above 3; slot above PSIO_SLOT_NONE
 * (which switches the event off).
 * STATE: the module clock is off (FULL).
 * HW: the setting does not read back.
 * Caller: clears the flag before it waits for the event. */
/* Level: PARAM[r] HW[r] */
SPL_Status PSIO_SetSlotEvent(PSIO_T *psio, uint32_t event, uint32_t controller, uint32_t slot);

/* Enables the interrupts in the mask (PSIO_FLAG_*) and disables the others.
 * PARAM: psio is not PSIO (FULL); a bit outside PSIO_FLAGS_ALL.
 * STATE: the module clock is off (FULL).
 * HW: the setting does not read back.
 * Caller: enables PSIO_IRQn in the NVIC. A flag that waits gives an interrupt at once (DONE of a
 * run that was polled): PSIO_ClearFlags before. PSIO_IRQHandler serves the flags that are enabled
 * and clears them; PSIO_ReadFlags shows the others too. PSIO_FLAG_ERROR falls only by
 * PSIO_ClearPinErrors for every pin with an error: a handler that does not call it switches the
 * interrupt off here, or it comes again at once. The last input word can come 4 clocks of
 * the module after PSIO_FLAG_DONE: PSIO_ReadPin then answers WOULD_BLOCK. */
/* Level: PARAM[r] HW[r] */
SPL_Status PSIO_SetInterrupts(PSIO_T *psio, uint32_t flags);

/* *flags = PSIO_FLAG_*; nothing is cleared.
 * PARAM: psio is not PSIO, flags is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status PSIO_ReadFlags(PSIO_T *psio, uint32_t *flags);

/* Clears slot and done flags.
 * PARAM: psio is not PSIO (FULL); flags has a bit outside PSIO_FLAGS_ALL, or PSIO_FLAG_ERROR, which
 * follows the errors of the pins: PSIO_ClearPinErrors. 0 is allowed and clears nothing.
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[r] */
SPL_Status PSIO_ClearFlags(PSIO_T *psio, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* M460_PSIO_H */
